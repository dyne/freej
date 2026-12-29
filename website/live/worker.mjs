import { createSceneRuntime } from './scene-runtime.mjs'
import { frameView } from './frame-view.mjs'
import { probeWebglPresenter } from './webgl-present.mjs'

let runtime
let measure = false
let presenter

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
  let uploadBytes = 0, drawPasses = 0
  function frameCounts() {
    const counts = runtime?.frameStats().latest?.counts
    if (counts && uploadBytes) {
      counts.upload_calls++
      counts.upload_bytes += uploadBytes
      counts.draw_passes += drawPasses
    }
    return counts
  }
  try {
    if (data.type === 'select-renderer') {
      self.postMessage({ type: 'renderer', ...selectRenderer(data) })
    } else if (data.type === 'load') {
      const wasmURL = typeof FREEJ_WASM_URL === 'undefined' ? './freej-web.wasm' : FREEJ_WASM_URL
      const response = await fetch(new URL(wasmURL, import.meta.url))
      if (!response.ok) throw new Error('Could not load FreeJ WASI (' + response.status + ').')
      const wasmMime = response.headers.get('content-type')?.split(';', 1)[0] === 'application/wasm'
      const module = wasmMime ? await WebAssembly.compileStreaming(response)
                             : await WebAssembly.compile(await response.arrayBuffer())
      measure = data.frameStats === true
      runtime = await createSceneRuntime(module, undefined, { frameStatsLimit: measure ? 1 : 0 })
      runtime.load(data.source, data.width, data.height)
      const textureBytes = presenter?.resize(data.width, data.height)
      const ready = { type: 'ready' }
      if (measure && textureBytes) ready.textureBytes = textureBytes
      self.postMessage(ready)
    } else if (data.type === 'frame') {
      const message = { type: 'frame' }
      if (presenter) {
        frameView.get(runtime)(data.seconds, data.pointerEvents, view => {
          presenter.upload(view)
          uploadBytes = view.byteLength
        })
        presenter.draw()
        drawPasses++
        const bitmap = presenter.takeBitmap()
        try {
          if (measure) message.counts = frameCounts()
          self.postMessage({ ...message, bitmap }, [bitmap])
        } catch (error) {
          bitmap.close()
          throw error
        }
      } else {
        const pixels = runtime.frame(data.seconds, data.pointerEvents)
        if (measure) message.counts = frameCounts()
        self.postMessage({ ...message, pixels }, [pixels.buffer])
      }
    }
  } catch (error) {
    const message = { type: 'error', code: error.code, message: error.message }
    if (measure && data.type === 'frame') message.counts = frameCounts()
    self.postMessage(message)
  }
}
