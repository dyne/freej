import { createSceneRuntime } from './scene-runtime.mjs'
import { frameGraph } from './frame-graph.mjs'
import { probeWebglPresenter } from './webgl-present.mjs'
import { planHdCanvas } from './canvas-budget.mjs'
import { createWebglSelection } from './renderer-policy.mjs'

let runtime
let measure = false
let presenter
let automaticPresentation = false
let loaded = false
let loading = false
let latestFrame = 0
let pending
let frameBytes = 0
let recoveryPixels
let displayRecoveryPixels
let hdPresentation
const lifetime = new AbortController()
const selection = createWebglSelection()

function selectRenderer({ renderer, width, height, hd }) {
  if (renderer === 'cpu') return selection.select(renderer)
  let probe
  try {
    const plan = hd === true ? planHdCanvas(width, height) : undefined
    probe = probeWebglPresenter(width, height, plan)
  } catch (error) {
    return selection.select(renderer, { probe: { ready: false, code: error.code, message: error.message } })
  }
  const decision = selection.select(renderer, { probe: { ready: true } })
  if (decision.selected === 'webgl2') {
    presenter = probe
    automaticPresentation = renderer === 'auto'
    hdPresentation = hd === true ? { width, height } : undefined
  } else probe.close()
  return decision
}

self.onmessage = async ({ data }) => {
  const { signal } = lifetime
  if (signal.aborted) return
  if (data.type === 'close') {
    lifetime.abort()
    presenter?.close()
    runtime?.close()
    recoveryPixels = displayRecoveryPixels = null
    self.postMessage({ type: 'closed', resources: presenter?.resources() })
    return
  }

  const gpu = { upload_calls: 0, upload_bytes: 0, draw_passes: 0, composition_passes: 0, color_passes: 0,
    transition_passes: 0, generation_passes: 0, spatial_passes: 0, svg_placement_passes: 0, download_calls: 0, download_bytes: 0,
    texture_bytes: 0, texture_peak_bytes: 0, fallbacks: 0 }
  const displayCopy = { display_copy_calls: 0, display_copy_bytes: 0 }
  function frameCounts() {
    const counts = runtime?.frameStats().latest?.counts
    if (counts) Object.assign(counts, gpu, displayCopy)
    return counts
  }
  try {
    if (data.type === 'select-renderer') {
      if (presenter || loading || loaded) throw new Error('The worker already selected or loaded a renderer.')
      self.postMessage({ type: 'renderer', ...selectRenderer(data) })
    } else if (data.type === 'load') {
      if (loading || loaded) throw new Error('The worker already owns a scene.')
      loading = true
      const hd = data.hd === true
      const plan = hd ? planHdCanvas(data.width, data.height) : undefined
      if (presenter && (hd !== Boolean(hdPresentation) ||
          (hd && (data.width !== hdPresentation.width || data.height !== hdPresentation.height))))
        throw new Error('The loaded canvas differs from the selected HD renderer extent.')
      let textureBytes
      if (plan && presenter) {
        recoveryPixels = new Uint8ClampedArray(plan.frameBytes)
        displayRecoveryPixels = new Uint8ClampedArray(plan.frameBytes)
        textureBytes = presenter.resize(data.width, data.height)
      }
      const wasmURL = typeof FREEJ_WASM_URL === 'undefined' ? './freej-web.wasm' : FREEJ_WASM_URL
      const response = await fetch(new URL(wasmURL, import.meta.url), { signal })
      if (!response.ok) throw new Error('Could not load FreeJ WASI (' + response.status + ').')
      const wasmMime = response.headers.get('content-type')?.split(';', 1)[0] === 'application/wasm'
      const module = wasmMime ? await WebAssembly.compileStreaming(response)
                             : await WebAssembly.compile(await response.arrayBuffer())
      signal.throwIfAborted()
      measure = data.frameStats === true
      const scene = await createSceneRuntime(module, undefined, { frameStatsLimit: measure ? 1 : 0 })
      if (signal.aborted) { scene.close(); return }
      runtime = scene
      runtime.load(data.source, data.width, data.height, { hd })
      frameBytes = data.width * data.height * 4
      if (!plan) textureBytes = presenter?.resize(data.width, data.height)
      loading = false
      loaded = true
      const ready = { type: 'ready' }
      if (measure && textureBytes) ready.textureBytes = textureBytes
      if (plan) ready.memory = { host: runtime.memoryUsage(), device: presenter?.resources() ?? null }
      self.postMessage(ready)
    } else if (data.type === 'frame') {
      const frameId = data.frameId
      if (!Number.isSafeInteger(frameId) || frameId <= latestFrame) return
      const legacy = data.outputs === undefined
      const { display, ownedPixels } = legacy ? { display: true, ownedPixels: false } : data.outputs ?? {}
      if (typeof display !== 'boolean' || typeof ownedPixels !== 'boolean' || (!display && !ownedPixels))
        throw Object.assign(new Error('Select at least one frame output.'), { code: 'frame-outputs' })
      latestFrame = frameId
      if (!loaded || pending) throw Object.assign(new Error('The worker cannot accept this frame.'), { code: 'frame-busy' })
      pending = frameId
      let bitmap
      try {
        let pixels, recovery
        let displayCopyTarget
        if (runtime.memoryUsage() && !presenter && display && ownedPixels)
          displayCopyTarget = new Uint8ClampedArray(frameBytes)
        if (presenter && display) {
          // Keep the transfer target ready before GPU submission, replacing it
          // only after a recovered frame transfers ownership to the player.
          recoveryPixels ??= new Uint8ClampedArray(frameBytes)
          if (ownedPixels) displayRecoveryPixels ??= new Uint8ClampedArray(frameBytes)
          let ticket, failure
          const observation = ownedPixels ? recoveryPixels : undefined
          const recover = frameGraph.get(runtime)(data.seconds, data.pointerEvents, (graph, bgra, materialize) => {
            try { ticket = presenter.submit(graph, bgra, materialize, gpu, observation) }
            catch (error) { failure = error }
          })
          if (ticket) {
            try { bitmap = await presenter.publish(ticket, signal) }
            catch (error) { failure = error }
          }
          signal.throwIfAborted()
          if (ownedPixels || failure)
            pixels = ticket?.observed ? observation : recover(recoveryPixels)
          if (failure) {
            gpu.fallbacks = 1
            recovery = { code: failure.code ?? 'webgl2-frame', message: failure.message }
          }
        } else {
          if (hdPresentation) recoveryPixels = displayRecoveryPixels = null
          pixels = runtime.frame(data.seconds, data.pointerEvents)
        }
        const message = { type: 'frame', frameId }
        const transfers = []
        if (bitmap) {
          message.bitmap = bitmap
          transfers.push(bitmap)
        } else if (!legacy && display) {
          if (!ownedPixels) message.displayPixels = pixels
          else {
            if (presenter) {
              displayRecoveryPixels.set(pixels)
              message.displayPixels = displayRecoveryPixels
            } else if (displayCopyTarget) {
              displayCopyTarget.set(pixels)
              message.displayPixels = displayCopyTarget
            } else message.displayPixels = pixels.slice()
            displayCopy.display_copy_calls++
            displayCopy.display_copy_bytes += frameBytes
          }
          transfers.push(message.displayPixels.buffer)
        }
        if (ownedPixels || (legacy && !bitmap)) {
          message.pixels = pixels
          transfers.push(pixels.buffer)
        }
        if (measure) message.counts = frameCounts()
        if (recovery && automaticPresentation) {
          // The current recovery and writer copies own their bytes. Retire
          // this presenter before another frame can submit GPU work.
          selection.disableAutomation()
          presenter.close()
          message.resources = presenter.resources()
          presenter = undefined
          automaticPresentation = false
          hdPresentation = undefined
          recoveryPixels = displayRecoveryPixels = null
          message.rendererFallback = { selected: 'cpu', fallback: true, code: 'webgl2-session-disabled',
            message: 'Automatic WebGL 2 is disabled for this session after a rendering failure.' }
        } else if (presenter) message.resources = presenter.resources()
        const memory = runtime.memoryUsage()
        if (memory) message.memory = { host: memory, device: message.resources ?? null }
        if (recovery) message.recovery = recovery
        self.postMessage(message, transfers)
        bitmap = null // Ownership transferred to the receiving player.
        if (pixels === recoveryPixels) recoveryPixels = null
        if (message.displayPixels === displayRecoveryPixels) displayRecoveryPixels = null
      } finally {
        bitmap?.close()
        pending = null
      }
    }
  } catch (error) {
    if (signal.aborted) return
    if (data.type === 'load') {
      runtime?.close()
      presenter?.close()
      recoveryPixels = displayRecoveryPixels = null
    }
    const message = { type: 'error', code: error.code, message: error.message }
    if (data.type === 'frame') {
      message.frameId = data.frameId
      if (measure && error.code !== 'frame-busy' && error.code !== 'frame-outputs') message.counts = frameCounts()
    }
    self.postMessage(message)
  }
}
