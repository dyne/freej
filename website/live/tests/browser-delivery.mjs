export function indexedScene(fps) {
  return `
let calls = 0;
function scene(frame, seconds) {
  const index = calls++;
  if (seconds !== index / ${fps}) throw Error("wrong tick or repeated evaluation");
  const base = frame.vector(g => {
    g.clear(0x102000ff + ((index % 200) + 1) * 256);
    g.color(0xff621fff); g.fillRect(0, 0, 2, 1);
    g.color(0x2170b9ff); g.fillRect(4, 6, 4, 2);
  });
  const ink = frame.vector(g => {
    g.clear(0);
    g.color(0xc254a17f); g.fillRect(index % 7, 2, 3, 4);
  });
  return frame.over(frame.over(base, ink, 0.499999999), ink, 0.75);
}`
}

export async function exerciseIndexedDelivery(playerURL, source, renderer) {
  const { renderFreejFrames } = await import(playerURL)
  if (typeof renderFreejFrames !== 'function') throw Error('Packaged indexed browser delivery is unavailable')
  const panel = document.createElement('section')
  panel.id = 'indexed-delivery-fixture'
  Object.assign(panel.style, { position: 'fixed', inset: '12px auto auto 12px', padding: '12px',
    background: '#fff', color: '#131b29', zIndex: '1000', border: 'solid 1px #131b29',
    maxWidth: 'calc(100% - 24px)' })
  const canvas = Object.assign(document.createElement('canvas'), { width: 8, height: 8 })
  Object.assign(canvas.style, { width: '160px', height: '132px', imageRendering: 'pixelated' })
  const controls = document.createElement('label')
  const toggle = Object.assign(document.createElement('input'), { type: 'checkbox', checked: true })
  controls.append(toggle, ' Preview')
  toggle.addEventListener('change', () => { canvas.hidden = !toggle.checked })
  const status = document.createElement('output')
  panel.append(canvas, document.createElement('br'), controls, document.createElement('br'), status)
  document.body.append(panel)
  const options = { canvas, fps: 60, frames: 4, renderer, frameStatsLimit: 4 }
  const OriginalWorker = globalThis.Worker
  let requests = [], receipts = []
  globalThis.Worker = class extends OriginalWorker {
    constructor(...args) {
      super(...args)
      this.addEventListener('message', ({ data }) => {
        if (data.type === 'frame') receipts.push({
          id: data.frameId, bitmap: Boolean(data.bitmap), pixels: Boolean(data.pixels),
          displayPixels: Boolean(data.displayPixels)
        })
      })
    }
    postMessage(data, ...transfer) {
      if (data.type === 'frame') requests.push({ id: data.frameId, seconds: data.seconds, ...data.outputs })
      return super.postMessage(data, ...transfer)
    }
  }
  const takeReceipts = () => ({ requested: requests.splice(0), received: receipts.splice(0) })
  const scene = { text: source }
  const delay = ms => new Promise(resolve => setTimeout(resolve, ms))
  const previewPixels = () => [...canvas.getContext('2d').getImageData(0, 0, canvas.width, canvas.height).data]
  try {
    const modes = []
    for (const mode of ['render', 'live']) {
      const callbacks = [], logical = [], preview = []
      const gate = Promise.withResolvers()
      const held = Promise.withResolvers()
      const sequence = renderFreejFrames(scene, { ...options, mode,
        present(pixels, index, seconds) {
          callbacks.push(['present', index, seconds])
          pixels.fill(255)
          structuredClone(pixels, { transfer: [pixels.buffer] })
        },
        async write(pixels, index, seconds) {
          callbacks.push(['write', index, seconds])
          logical.push([...pixels])
          preview.push(previewPixels())
          if (index === 0) {
            toggle.click()
            status.value = 'Recording paused at the writer'
            held.resolve()
            await gate.promise
          } else if (index === 1) toggle.click()
        }
      })
      let heldRequests
      try {
        await Promise.race([held.promise, sequence.then(() => { throw Error('Writer did not reach its gate') })])
        await delay(35)
        heldRequests = requests.map(request => request.id)
      } finally {
        gate.resolve()
        await sequence
      }
      modes.push({ mode, callbacks, logical, preview, heldRequests, ...takeReceipts(), progress: await sequence })
    }
    const originalFailure = new Error('test writer failed')
    const originalAbort = new Error('test cancelled after present')
    const controller = new AbortController()
    const interrupted = []
    for (const cause of [originalFailure, originalAbort]) {
      const callbacks = []
      const abort = cause === originalAbort
      try {
        await renderFreejFrames(scene, { ...options, signal: abort ? controller.signal : undefined,
          present(_pixels, i) {
            callbacks.push(['present', i])
            if (abort && i === 1) controller.abort(cause)
          },
          write(_pixels, i) {
            callbacks.push(['write', i])
            if (!abort && i === 2) throw cause
          }
        })
        throw Error('The interrupted sequence resolved')
      } catch (error) {
        if (error.cause !== cause) throw error
        interrupted.push({ callbacks, ...takeReceipts(), message: error.message, progress: error.progress })
      }
    }
    const writerAbort = new AbortController()
    const reason = new Error('test cancelled at the held writer')
    const reached = Promise.withResolvers()
    const release = Promise.withResolvers()
    const sequence = renderFreejFrames(scene, { width: 8, height: 8, fps: 60, frames: 3,
      signal: writerAbort.signal, async write() {
        reached.resolve()
        await release.promise
      } })
    let settled = false
    const ending = sequence.then(() => {
      settled = true
      throw Error('The writer-only sequence resolved after abort')
    }, error => {
      settled = true
      if (error.cause !== reason) throw error
      return error.progress
    })
    try {
      await Promise.race([reached.promise, ending])
      writerAbort.abort(reason)
      await delay(35)
      if (settled) throw Error('The sequence released a pending writer')
    } finally { release.resolve() }
    const heldAbort = { ...takeReceipts(), progress: await ending }
    const restarted = await renderFreejFrames(scene, { ...options, frames: 1 })
    const restart = takeReceipts()
    status.value = `Recording complete · ${modes[1].progress.written} frames`
    return { modes, interrupted, heldAbort, restarted, restart }
  } finally { globalThis.Worker = OriginalWorker }
}

export async function exerciseIndexedRollback(playerURL, install, source) {
  const { renderFreejFrames } = await import(playerURL)
  const { openWorker, dispose } = install(playerURL)
  const WorkerClass = globalThis.Worker
  const frames = 6
  const fps = 30

  async function run(mode, renderer, fault) {
    const canvas = new OffscreenCanvas(8, 8)
    const requests = [], receipts = [], callbacks = [], recording = [], preview = []
    let staleClosed = 0, heldRequests
    globalThis.Worker = class {
      constructor() {
        const worker = openWorker({ allowReadback: true, fault })
        const post = worker.postMessage.bind(worker)
        worker.postMessage = data => {
          if (data.type === 'frame') {
            requests.push([data.frameId, data.seconds, data.outputs])
            if (data.frameId === 2) {
              // Deliver the previous revision while the next request is pending.
              worker.dispatchEvent(new MessageEvent('message', { data: {
                type: 'frame', frameId: 1, bitmap: { close() { staleClosed++ } }
              } }))
            }
          }
          post(data)
        }
        worker.addEventListener('message', ({ data }) => {
          if (data.type === 'frame' && data.counts) receipts.push({
            frame: data.frameId, code: data.recovery?.code, sceneCalls: data.counts.scene_calls,
            fallbacks: data.counts.fallbacks, drawPasses: data.counts.draw_passes,
            textures: data.resources?.textureBytes ?? 0, allocations: data.test.allocations
          })
        })
        return worker
      }
    }
    const controller = new AbortController()
    const timeout = setTimeout(() => controller.abort(new Error('Indexed rollback fixture timed out')), 8000)
    try {
      const progress = await renderFreejFrames({ text: source }, {
        canvas, frames, fps, mode, renderer, signal: controller.signal, frameStatsLimit: frames,
        present(pixels, index, seconds) {
          callbacks.push(['present', index, seconds])
          preview.push([...pixels])
          pixels.fill(255)
        },
        async write(pixels, index, seconds) {
          callbacks.push(['write', index, seconds])
          recording.push([...pixels])
          if (index === 0) {
            // Hold the writer across two display callbacks. Admission must
            // stay on this revision until the writer promise resolves.
            await new Promise(resolve => requestAnimationFrame(() => requestAnimationFrame(resolve)))
            heldRequests = requests.map(([id]) => id)
          }
        }
      })
      return { mode, renderer, fault, requests, receipts, callbacks, recording, preview,
        heldRequests, staleClosed, progress }
    } finally { clearTimeout(timeout) }
  }

  try {
    const cases = []
    for (const mode of ['render', 'live']) {
      cases.push(await run(mode, 'cpu'))
      for (const fault of ['allocation', 'draw-error', 'before-publication'])
        cases.push(await run(mode, 'webgl2', fault))
    }
    cases.push(await run('render', 'auto'))
    cases.push(await run('render', 'webgl2'))
    return { frames, fps, cases }
  } finally { globalThis.Worker = WorkerClass; dispose() }
}

export async function captureIndexedStream(playerURL, url, source, frames, fps, mode) {
  const { renderFreejFrames } = await import(playerURL)
  const canvas = new OffscreenCanvas(320, 192)
  return renderFreejFrames({ text: source }, {
    canvas, frames, fps, mode, renderer: 'webgl2', frameStatsLimit: 1,
    async write(bytes, index, seconds) {
      const response = await fetch(url, { method: 'POST', body: bytes,
        headers: { 'X-Frame-Index': String(index), 'X-Scene-Seconds': String(seconds) } })
      if (!response.ok) throw Error(await response.text())
    }
  })
}
