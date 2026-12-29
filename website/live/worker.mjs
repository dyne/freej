import { createSceneRuntime } from './scene-runtime.mjs'

let runtime
let measure = false
self.onmessage = async ({ data }) => {
  try {
    if (data.type === 'load') {
      const response = await fetch(new URL('./freej-web.wasm', import.meta.url))
      if (!response.ok) throw new Error('Could not load FreeJ WASI (' + response.status + ').')
      const wasmMime = response.headers.get('content-type')?.split(';', 1)[0] === 'application/wasm'
      const module = wasmMime ? await WebAssembly.compileStreaming(response)
                             : await WebAssembly.compile(await response.arrayBuffer())
      measure = data.frameStats === true
      runtime = await createSceneRuntime(module, undefined, { frameStatsLimit: measure ? 1 : 0 })
      runtime.load(data.source, data.width, data.height)
      self.postMessage({ type: 'ready' })
    } else if (data.type === 'frame') {
      const pixels = runtime.frame(data.seconds, data.pointerEvents)
      const message = { type: 'frame', pixels }
      if (measure) message.counts = runtime.frameStats().latest.counts
      self.postMessage(message, [pixels.buffer])
    }
  } catch (error) {
    const message = { type: 'error', message: error.message }
    if (measure && data.type === 'frame') message.counts = runtime?.frameStats().latest?.counts
    self.postMessage(message)
  }
}
