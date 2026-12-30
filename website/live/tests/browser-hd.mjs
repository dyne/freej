import { strict as assert } from 'node:assert'
import { createHash } from 'node:crypto'
import { generatorPixels } from './generator-reference.mjs'

const seed = 0xff011548
export const hdCases = [[1280, 720], [1920, 1080]].flatMap(([width, height]) =>
  [false, true].map(composite => ({ width, height, composite,
    source: `function scene(f) {
      const generator = f.source(${seed});
      return ${composite
        ? 'f.blend("add", f.solid(0x0d1d35ff), generator, 255, [4, 8, f.width - 12, f.height - 16])'
        : 'generator'};
    }` })))

export async function exerciseHdDelivery(playerURL, cases, renderer, capture) {
  const { renderFreejFrames } = await import(playerURL)
  const canvas = Object.assign(document.createElement('canvas'), { width: 320, height: 192 })
  const outputs = []
  async function digest(pixels) {
    return [...new Uint8Array(await crypto.subtle.digest('SHA-256', pixels))]
      .map(byte => byte.toString(16).padStart(2, '0')).join('')
  }
  for (const { width, height, source } of cases) {
    let logical, size
    const progress = await renderFreejFrames({ text: source }, { canvas, width, height, hd: true, renderer,
      frames: 1, fps: 30, frameStatsLimit: 1,
      present: pixels => pixels.fill(0),
      async write(pixels) { size = pixels.length; logical = await digest(pixels) }
    })
    const display = await digest(canvas.getContext('2d').getImageData(0, 0, width, height).data)
    outputs.push({ width: canvas.width, height: canvas.height, logical, display, size, progress,
      png: capture ? canvas.toDataURL('image/png').split(',')[1] : undefined })
  }
  return outputs
}

export function verifyHdDelivery(outputs, renderer) {
  assert.equal(outputs.length, hdCases.length)
  for (let i = 0; i < outputs.length; ++i) {
    const { width, height, composite } = hdCases[i]
    const expected = generatorPixels({ width, height, solid: false, value: seed, phase: 0 })
    if (composite) for (let y = 8; y < height - 8; ++y) {
      for (let x = 4; x < width - 8; ++x) {
        const at = (y * width + x) * 4
        expected[at] = Math.min(expected[at] + 13, 255)
        expected[at + 1] = Math.min(expected[at + 1] + 29, 255)
        expected[at + 2] = Math.min(expected[at + 2] + 53, 255)
      }
    }
    const hash = createHash('sha256').update(expected).digest('hex')
    const result = outputs[i]
    assert.deepEqual([result.width, result.height, result.size], [width, height, width * height * 4])
    assert.equal(result.logical, hash)
    assert.equal(result.display, hash)
    const { progress } = result
    assert.deepEqual([progress.completed, progress.displayed, progress.presented, progress.written], [1, 1, 1, 1])
    assert.equal(progress.renderer.selected, renderer)
    const counts = progress.frameStats.totals
    assert.equal(counts.scene_calls, 1)
    assert.equal(counts.generation_passes, renderer === 'webgl2' ? (composite ? 2 : 1) : 0)
    assert.equal(counts.composition_passes, Number(renderer === 'webgl2' && composite))
    assert.equal(counts.fallbacks, 0)
    assert(progress.memory.host.hostPeakBytes <= progress.memory.host.hostBudgetBytes)
    if (renderer === 'webgl2')
      assert(progress.memory.device.devicePeakBytes <= progress.memory.device.deviceBudgetBytes)
  }
}

export async function exerciseHdAdmission(playerURL, constrainDevice) {
  const { createFreejPlayer, renderFreejFrames } = await import(playerURL)
  const canvas = Object.assign(document.createElement('canvas'), { width: 320, height: 192 })
  const valid = { text: 'function scene(f) { return f.solid(0x102030ff) }' }
  let sourceReads = 0
  const sentinel = { get text() { sourceReads++; return valid.text } }
  const options = { frames: 1, fps: 30, canvas }
  const received = []
  async function reject(operation) {
    try { await operation(); return null }
    catch ({ code, message }) { return { code, message } }
  }
  for (const [width, height, hd] of [[1280, 720, false], [1281, 720, true], [720, 1280, true], [3840, 2160, true]])
    received.push(await reject(() => renderFreejFrames(sentinel, { ...options, width, height, hd })))
  received.push(await reject(() => createFreejPlayer(canvas, sentinel, { width: 1920, height: 1079, hd: true })))
  const rejectedSizeReads = sourceReads
  const sizeAfter = [canvas.width, canvas.height]
  const maxDefault = await renderFreejFrames(valid, { frames: 1, fps: 30, width: 1024, height: 1024, write(pixels) {
    if (pixels.length !== 1024 ** 2 * 4) throw Error('Default extent changed')
  } })
  let writerBytes
  const writer = await renderFreejFrames(valid, {
    frames: 1, fps: 30, width: 1920, height: 1080, hd: true,
    write(pixels) { writerBytes = { length: pixels.length, first: [...pixels.subarray(0, 4)] } }
  })
  let refused, fallback, rejectedDeviceReads, deviceExtent
  if (constrainDevice) {
    const RealWorker = globalThis.Worker
    const urls = []
    globalThis.Worker = class extends RealWorker {
      constructor(url, options) {
        const fixture = URL.createObjectURL(new Blob([`
          import ${JSON.stringify(url.href)};
          const gl = WebGL2RenderingContext.prototype;
          const getParameter = gl.getParameter;
          gl.getParameter = function(pname) {
            return pname === this.MAX_RENDERBUFFER_SIZE ? 1024 : getParameter.call(this, pname);
          };
        `], { type: 'text/javascript' }))
        urls.push(fixture)
        super(fixture, options)
      }
    }
    try {
      const hd = { ...options, width: 1280, height: 720, hd: true }
      refused = await reject(() => renderFreejFrames(sentinel, { ...hd, renderer: 'webgl2' }))
      rejectedDeviceReads = sourceReads
      deviceExtent = [canvas.width, canvas.height]
      let bytes
      const progress = await renderFreejFrames(valid, { ...hd, renderer: 'auto', write(pixels) {
        bytes = { length: pixels.length, first: [...pixels.subarray(0, 4)], last: [...pixels.subarray(-4)] }
      } })
      fallback = { extent: [canvas.width, canvas.height], renderer: progress.renderer, bytes }
    } finally {
      globalThis.Worker = RealWorker
      for (const url of urls) URL.revokeObjectURL(url)
    }
  }
  return { received, rejectedSizeReads, sizeAfter, maxDefault: maxDefault.completed,
    refused, fallback, rejectedDeviceReads, deviceExtent, writerBytes, writerDisplays: writer.displayed }
}

export function verifyHdAdmission(evidence, constrainDevice) {
  assert.match(evidence.received[0].message, /1024/)
  for (const failure of evidence.received.slice(1)) assert.equal(failure.code, 'canvas-hd-size')
  assert.equal(evidence.rejectedSizeReads, 0)
  assert.deepEqual(evidence.sizeAfter, [320, 192])
  assert.equal(evidence.maxDefault, 1)
  assert.deepEqual(evidence.writerBytes, { length: 1920 * 1080 * 4, first: [16, 32, 48, 255] })
  assert.equal(evidence.writerDisplays, 0)
  if (constrainDevice) {
    assert.equal(evidence.refused.code, 'webgl2-limits')
    assert.equal(evidence.rejectedDeviceReads, 0)
    assert.deepEqual(evidence.deviceExtent, [320, 192])
    assert.deepEqual(evidence.fallback.extent, [1280, 720])
    assert.equal(evidence.fallback.renderer.selected, 'cpu')
    assert.equal(evidence.fallback.renderer.fallback, true)
    assert.deepEqual(evidence.fallback.bytes, { length: 1280 * 720 * 4,
      first: [16, 32, 48, 255], last: [16, 32, 48, 255] })
  }
}

export async function exerciseHdLifetimes(playerURL, renderer) {
  const { createFreejPlayer } = await import(playerURL)
  const RealWorker = globalThis.Worker
  const clients = []
  globalThis.Worker = class extends RealWorker {
    terminated = Promise.withResolvers()
    constructor(url, options) {
      super(url, options)
      clients.push(this)
      this.addEventListener('message', ({ data }) => {
        if (data.type === 'closed') this.closeReceipt = data.resources
      })
    }
    terminate() {
      super.terminate()
      this.terminated.resolve()
    }
  }
  const canvas = Object.assign(document.createElement('canvas'), { width: 320, height: 192 })
  const entries = []
  try {
    for (const [width, height] of [[1280, 720], [1920, 1080], [1280, 720], [1920, 1080]]) {
      const displayed = Promise.withResolvers()
      const player = createFreejPlayer(canvas, { text: 'function scene(f) { return f.source(0xff011548) }' },
        { hd: true, width, height, renderer, onFrame: displayed.resolve, onError: displayed.reject })
      const timer = setTimeout(() => displayed.reject(Error('HD player timed out')), 8000)
      try {
        player.play()
        await displayed.promise
        const loaded = player.memoryUsage()
        player.stop()
        const client = clients.at(-1)
        await client.terminated.promise
        entries.push({ loaded, idle: player.memoryUsage(), released: client.closeReceipt ?? null,
          canvasBytes: canvas.width * canvas.height * 4 })
      } finally { clearTimeout(timer); player.stop() }
    }
  } finally { globalThis.Worker = RealWorker }
  return entries
}

export function verifyHdLifetimes(entries, renderer) {
  assert.equal(entries.length, 4)
  for (const [i, entry] of entries.entries()) {
    assert.equal(entry.idle, null)
    assert.equal(entry.canvasBytes, i % 2 ? 1920 * 1080 * 4 : 1280 * 720 * 4)
    assert(entry.loaded.host.hostPeakBytes <= entry.loaded.host.hostBudgetBytes)
    if (renderer === 'webgl2') {
      assert(entry.loaded.device.textureBytes > 0)
      assert.equal(entry.released.textureBytes, 0)
      assert.equal(entry.released.pendingFence, false)
      assert.equal(entry.released.retiredFence, false)
    }
  }
  for (const i of [0, 1]) assert.deepEqual(entries[i].loaded, entries[i + 2].loaded)
}

export async function verifyHdDemo({ visit, evaluate, until, screenshot, call, renderer }) {
  const demo = 'freej-live/examples/hd.html?renderer=' + renderer
  await visit(demo, '#play')
  const element = id => `document.querySelector(${JSON.stringify('#' + id)})`
  const click = id => evaluate(`${element(id)}.click()`)
  const status = () => evaluate(`${element('status')}.textContent`)
  const canvas = element('output')
  const pixel = (x, y) => evaluate(`${canvas}.getContext('2d').getImageData(${x},${y},1,1).data[0]`)
  const label = renderer === 'webgl2' ? 'WebGL 2' : 'CPU'
  const entries = []
  for (const [width, height] of [[1280, 720], [1920, 1080]]) {
    await evaluate(`${element('width')}.value = ${width}; ${element('height')}.value = ${height}`)
    await click('play')
    await until(async () => await status() === `Playing on ${label} at ${width} × ${height}`)
    const layout = await evaluate(`(() => {
      const canvas = ${canvas}, rect = canvas.getBoundingClientRect();
      return { x: rect.x, y: rect.y, cssWidth: rect.width, cssHeight: rect.height,
        width: canvas.width, height: canvas.height, dpr: devicePixelRatio,
        scroll: document.documentElement.scrollWidth, contentWidth: document.documentElement.clientWidth,
        viewport: innerWidth, visibleHeight: innerHeight,
        statusBottom: ${element('status')}.getBoundingClientRect().bottom, canvasBottom: rect.bottom };
    })()`)
    assert.deepEqual([layout.width, layout.height], [width, height])
    assert(layout.cssWidth < width && layout.cssHeight < height)
    assert.equal(layout.scroll, layout.contentWidth)
    assert(layout.statusBottom < layout.visibleHeight)
    if (layout.visibleHeight >= 800) assert(layout.canvasBottom <= layout.visibleHeight)
    const center = [width / 2, height / 2]
    assert.equal(await pixel(...center), 255)
    await evaluate(`${canvas}.addEventListener('click', event => {
      globalThis.hdClick = [event.clientX, event.clientY];
    }, { once: true })`)
    const x = layout.x + layout.cssWidth * 0.22, y = layout.y + layout.cssHeight * 0.38
    for (const type of ['mousePressed', 'mouseReleased'])
      await call('Input.dispatchMouseEvent', { type, x, y, button: 'left', clickCount: 1 })
    const [clientX, clientY] = await evaluate('globalThis.hdClick')
    const logicalX = (clientX - layout.x) * width / layout.cssWidth
    const logicalY = (clientY - layout.y) * height / layout.cssHeight
    const target = [Math.round(logicalX), Math.round(logicalY)]
    await until(async () => await pixel(...target) === 255 && await pixel(...center) !== 255)
    const size = Math.round(height / 12)
    const left = Math.round(logicalX - size / 2), top = Math.round(logicalY - size / 2)
    const samples = [[left - 1, target[1]], [left, target[1]], [left + size - 1, target[1]], [left + size, target[1]],
      [target[0], top - 1], [target[0], top], [target[0], top + size - 1], [target[0], top + size]]
    const edges = await Promise.all(samples.map(point => pixel(...point)))
    assert.deepEqual(edges.map(red => red === 255), [false, true, true, false, false, true, true, false])
    await screenshot(`hd-${height}-player`)
    await click('pause')
    assert.equal(await status(), 'Paused')
    const paused = await pixel(0, 0)
    await new Promise(resolve => setTimeout(resolve, 150))
    assert.equal(await pixel(0, 0), paused)
    await screenshot(`hd-${height}-paused`)
    await click('play')
    await until(async () => await status() === `Playing on ${label} at ${width} × ${height}` && await pixel(0, 0) !== paused)
    assert.equal(await pixel(...target), 255)
    await click('stop')
    await click('play')
    await until(async () => await pixel(...center) === 255 && await pixel(...target) !== 255)
    await screenshot(`hd-${height}-restarted`)
    await click('stop')
    entries.push({ layout, target, center, edges })
  }
  await evaluate(`${element('width')}.value = '1281'; ${element('height')}.value = '720'`)
  await click('play')
  const error = await status()
  assert.match(error, /1280.*1920/)
  assert.deepEqual(await evaluate(`[${canvas}.width, ${canvas}.height]`), [1920, 1080])
  assert(await evaluate(`${element('status')}.getBoundingClientRect().bottom <= innerHeight`))
  await screenshot('hd-size-error')
  return { renderer, entries, error }
}
