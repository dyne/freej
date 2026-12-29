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
    recoveryPixels = null
    self.postMessage({ type: 'closed', resources: presenter?.resources() })
    return
  }

  const gpu = { upload_calls: 0, upload_bytes: 0, draw_passes: 0, composition_passes: 0,
    texture_bytes: 0, texture_peak_bytes: 0, fallbacks: 0 }
  function frameCounts() {
    const counts = runtime?.frameStats().latest?.counts
    if (counts && presenter) Object.assign(counts, gpu)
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
      latestFrame = frameId
      if (!loaded || pending) throw Object.assign(new Error('The worker cannot accept this frame.'), { code: 'frame-busy' })
      pending = frameId
      let bitmap
      try {
        let pixels, recovery
        if (presenter) {
          // Keep the transfer target ready before GPU submission, replacing it
          // only after a recovered frame transfers ownership to the player.
          recoveryPixels ??= new Uint8ClampedArray(frameBytes)
          let ticket, failure
          const recover = frameGraph.get(runtime)(data.seconds, data.pointerEvents, (graph, bgra, materialize) => {
            try { ticket = presenter.submit(graph, bgra, materialize, gpu) }
            catch (error) { failure = error }
          })
          if (ticket) {
            try { bitmap = await presenter.publish(ticket, signal) }
            catch (error) { failure = error }
          }
          signal.throwIfAborted()
          if (failure) {
            pixels = recover(recoveryPixels)
            gpu.fallbacks = 1
            recovery = { code: failure.code ?? 'webgl2-frame', message: failure.message }
          }
        } else pixels = runtime.frame(data.seconds, data.pointerEvents)
        const message = { type: 'frame', frameId }
        if (measure) message.counts = frameCounts()
        if (presenter) message.resources = presenter.resources()
        if (recovery) message.recovery = recovery
        if (bitmap) {
          self.postMessage({ ...message, bitmap }, [bitmap])
          bitmap = null // Ownership transferred to the receiving player.
        } else {
          self.postMessage({ ...message, pixels }, [pixels.buffer])
          if (pixels === recoveryPixels) recoveryPixels = null
        }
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
      if (measure && error.code !== 'frame-busy') message.counts = frameCounts()
    }
    self.postMessage(message)
  }
}
