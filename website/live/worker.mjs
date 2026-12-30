import { createSceneRuntime } from './scene-runtime.mjs'
import { frameGraph } from './frame-graph.mjs'
import { probeWebglPresenter } from './webgl-present.mjs'

let runtime
let measure = false
let presenter
let loaded = false
let loading = false
let latestFrame = 0
let pending
let frameBytes = 0
let recoveryPixels
let displayRecoveryPixels
const lifetime = new AbortController()

function selectRenderer({ renderer, width, height }) {
  let probe
  try {
    probe = probeWebglPresenter(width, height)
  } catch (error) {
    const fallback = renderer === 'auto'
    return { selected: fallback ? 'cpu' : null, fallback,
      code: error.code ?? 'webgl2-probe', message: error.message, probeDraws: 0 }
  }
  if (renderer === 'auto') {
    probe.close()
    return { selected: 'cpu', code: 'webgl2-unqualified',
      message: 'WebGL 2 is available but has not qualified for automatic selection.', probeDraws: 1 }
  }
  presenter = probe
  return { selected: 'webgl2', probeDraws: 1 }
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
      runtime.load(data.source, data.width, data.height)
      frameBytes = data.width * data.height * 4
      const textureBytes = presenter?.resize(data.width, data.height)
      loading = false
      loaded = true
      const ready = { type: 'ready' }
      if (measure && textureBytes) ready.textureBytes = textureBytes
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
        } else pixels = runtime.frame(data.seconds, data.pointerEvents)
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
        if (presenter) message.resources = presenter.resources()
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
    const message = { type: 'error', code: error.code, message: error.message }
    if (data.type === 'frame') {
      message.frameId = data.frameId
      if (measure && error.code !== 'frame-busy' && error.code !== 'frame-outputs') message.counts = frameCounts()
    }
    self.postMessage(message)
  }
}
