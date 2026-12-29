import assert from 'node:assert/strict'
import { readFile } from 'node:fs/promises'
import test from 'node:test'
import { createFreejPlayer } from '../player.mjs'

function install(t, name, value) {
  const descriptor = Object.getOwnPropertyDescriptor(globalThis, name)
  Object.defineProperty(globalThis, name, { value, writable: true, configurable: true })
  t.after(() => {
    if (descriptor) Object.defineProperty(globalThis, name, descriptor)
    else delete globalThis[name]
  })
}

test('importing the player needs neither DOM nor WebGL', () => {
  assert.equal(typeof document, 'undefined')
  assert.equal(typeof OffscreenCanvas, 'undefined')
  assert.equal(typeof createFreejPlayer, 'function')
})

test('renderer option is independent of playback and validates before binding', () => {
  const canvas = { width: 8, height: 8, getContext() { assert.fail('Unexpected binding') } }
  assert.throws(() => createFreejPlayer(canvas, { text: '' }, { renderer: 'gpu', fps: 12 }),
    /Renderer must be cpu, webgl2, or auto/)
})

test('select before binding a caller canvas that already has a 2D context', async t => {
  const workers = []
  install(t, 'Worker', class {
    messages = []
    constructor() { workers.push(this) }
    postMessage(data) { this.messages.push(data) }
    terminate() { this.closed = true }
  })
  let acquisitions = 0
  const existing = {}
  const canvas = { width: 8, height: 8, getContext(type) {
    assert.equal(type, '2d')
    acquisitions++
    return existing
  } }
  const player = createFreejPlayer(canvas, { text: 'scene 1' }, { renderer: 'webgl2' })
  t.after(player.stop)
  assert.equal(acquisitions, 0)
  player.play()
  assert.equal(acquisitions, 0)
  const [first] = workers
  assert.deepEqual(first.messages, [{ type: 'select-renderer', renderer: 'webgl2', width: 8, height: 8 }])
  first.onmessage({ data: { type: 'renderer', selected: 'webgl2', probeDraws: 1 } })
  await Promise.resolve()
  assert.equal(acquisitions, 1)
  assert.equal(first.messages[1].source, 'scene 1')
  assert.equal(player.rendererStatus().selected, 'webgl2')
  player.stop()
  assert.equal(first.closed, true)
  player.play()
  const second = workers[1]
  assert.deepEqual(first.messages[0], second.messages[0])
  const replacement = createFreejPlayer(canvas, { text: 'scene 2' }, { renderer: 'webgl2' })
  t.after(replacement.stop)
  player.stop()
  // An old selection cannot bind the caller or start the old scene.
  second.onmessage({ data: { type: 'renderer', selected: 'webgl2', probeDraws: 1 } })
  assert.equal(second.messages.length, 1)
  assert.equal(acquisitions, 1)
  replacement.play()
  const third = workers[2]
  assert.deepEqual(third.messages[0], first.messages[0])
  third.onmessage({ data: { type: 'renderer', selected: 'webgl2', probeDraws: 1 } })
  await Promise.resolve()
  assert.equal(third.messages[1].source, 'scene 2')
})

test('completed setup is counted even when playback stops before its first frame', t => {
  let worker
  install(t, 'Worker', class {
    constructor() { worker = this }
    postMessage() {}
    terminate() {}
  })
  const canvas = { width: 8, height: 8, getContext: () => ({}) }
  const cases = [
    { requested: 'auto', selected: 'cpu', fallback: true, code: 'webgl2-unavailable', textureBytes: 0 },
    { requested: 'auto', selected: 'cpu', fallback: false, code: 'webgl2-unqualified', textureBytes: 0 },
    { requested: 'webgl2', selected: 'webgl2', fallback: false, textureBytes: 256 }
  ]
  for (const { requested, selected, fallback, code, textureBytes } of cases) {
    const player = createFreejPlayer(canvas, { text: '' }, { renderer: requested, frameStatsLimit: 1 })
    t.after(player.stop)
    player.play()
    player.pause()
    worker.onmessage({ data: { type: 'renderer', selected, fallback, code } })
    worker.onmessage({ data: { type: 'ready', textureBytes } })
    player.stop()
    const snapshot = player.frameStats()
    assert.equal(snapshot.observed_frames, 0)
    assert.equal(snapshot.totals.fallbacks, Number(fallback))
    assert.equal(snapshot.totals.texture_bytes, textureBytes)
    assert.equal(snapshot.totals.upload_bytes, 0)
  }
})

test('a blocked worker reports rejection without binding the canvas', t => {
  const canvas = { width: 8, height: 8, getContext() { assert.fail('Unexpected binding') } }
  const errors = []
  install(t, 'Worker', class {
    constructor() { throw new Error('Blocked by policy') }
  })
  for (const renderer of ['webgl2', 'auto']) {
    const player = createFreejPlayer(canvas, { text: '' }, { renderer, onError: error => errors.push(error) })
    player.play()
    assert.deepEqual(player.rendererStatus(), { requested: renderer, selected: null, state: 'rejected',
      code: 'worker-unavailable', message: 'FreeJ worker could not start.' })
  }
  assert.deepEqual(errors.map(error => error.code), ['worker-unavailable', 'worker-unavailable'])
})

test('an asynchronous worker startup error is reported once and releases the worker', t => {
  let worker
  install(t, 'Worker', class {
    constructor() { worker = this }
    postMessage() {}
    terminate() { this.closed = true }
  })
  const canvas = { width: 8, height: 8, getContext() { assert.fail('Unexpected binding') } }
  const errors = []
  const player = createFreejPlayer(canvas, { text: '' }, { renderer: 'webgl2', onError: e => errors.push(e) })
  player.play()
  worker.onerror({ message: 'Blocked module worker' })
  worker.onerror({ message: 'Old worker error' })
  assert.equal(worker.closed, true)
  assert.deepEqual(errors.map(error => error.code), ['worker-unavailable'])
  assert.equal(player.rendererStatus().selected, null)
})

test('forced probe rejection stops without starting the scene or using CPU', t => {
  let worker
  install(t, 'Worker', class {
    messages = []
    constructor() { worker = this }
    postMessage(data) { this.messages.push(data) }
    terminate() { this.closed = true }
  })
  const canvas = { width: 8, height: 8, getContext() { assert.fail('Unexpected binding') } }
  const errors = []
  const player = createFreejPlayer(canvas, { text: '' }, { renderer: 'webgl2', onError: e => errors.push(e) })
  player.play()
  worker.onmessage({ data: { type: 'renderer', selected: null, code: 'webgl2-unavailable', message: 'Unavailable' } })
  assert.deepEqual(worker.messages.map(({ type }) => type), ['select-renderer'])
  assert.equal(worker.closed, true)
  assert.equal(player.rendererStatus().state, 'rejected')
  assert.deepEqual(errors.map(error => error.code), ['webgl2-unavailable'])
})

async function workerMessages(t) {
  const messages = []
  const worker = { postMessage(data) { messages.push(data) } }
  install(t, 'self', worker)
  await import('../worker.mjs?' + encodeURIComponent(t.name))
  return { messages, send: data => worker.onmessage({ data }) }
}

function mockOffscreen(t, failure) {
  const calls = { canvases: 0, draws: 0, closedBitmaps: 0, lost: 0 }
  let canvas
  const gl = {
    get drawingBufferWidth() { return canvas.width },
    get drawingBufferHeight() { return canvas.height },
    createProgram: () => ({}), createTexture: () => ({}), createShader: () => ({}),
    createFramebuffer: () => ({}), getUniformLocation: () => ({}), isContextLost: () => false,
    getError: () => gl.NO_ERROR,
    getParameter: name => name === gl.MAX_TEXTURE_SIZE ? (failure === 'webgl2-limits' ? 4 : 2048) : [2048, 2048],
    getShaderParameter: () => failure !== 'webgl2-shader',
    getProgramParameter: () => true,
    checkFramebufferStatus: () => failure === 'webgl2-format' ? 0 : gl.FRAMEBUFFER_COMPLETE,
    getExtension: () => ({ loseContext() { calls.lost++ } }),
    drawArrays() { calls.draws++ }
  }
  for (const name of ('MAX_TEXTURE_SIZE MAX_VIEWPORT_DIMS VERTEX_SHADER FRAGMENT_SHADER COMPILE_STATUS LINK_STATUS ' +
      'TEXTURE0 TEXTURE_2D TEXTURE_MIN_FILTER TEXTURE_MAG_FILTER NEAREST TEXTURE_WRAP_S TEXTURE_WRAP_T CLAMP_TO_EDGE ' +
      'UNPACK_ALIGNMENT UNPACK_FLIP_Y_WEBGL UNPACK_PREMULTIPLY_ALPHA_WEBGL UNPACK_COLORSPACE_CONVERSION_WEBGL NONE ' +
      'BLEND DITHER RGBA8UI RGBA_INTEGER UNSIGNED_BYTE FRAMEBUFFER FRAMEBUFFER_COMPLETE COLOR_ATTACHMENT0 TRIANGLE_STRIP NO_ERROR').split(' '))
    gl[name] = Symbol(name)
  for (const name of ('deleteTexture deleteProgram shaderSource compileShader attachShader deleteShader linkProgram ' +
      'useProgram uniform1i activeTexture bindTexture texParameteri pixelStorei disable viewport texStorage2D ' +
      'bindFramebuffer framebufferTexture2D deleteFramebuffer texSubImage2D').split(' ')) gl[name] = () => {}
  install(t, 'OffscreenCanvas', class {
    constructor(width, height) { Object.assign(this, { width, height }); canvas = this; calls.canvases++ }
    getContext(type) {
      assert.equal(type, 'webgl2')
      return failure === 'webgl2-unavailable' ? null : gl
    }
    transferToImageBitmap() {
      return { width: this.width, height: this.height, close() { calls.closedBitmaps++ } }
    }
  })
  return calls
}

for (const code of ['offscreen-unavailable', 'webgl2-unavailable', 'webgl2-shader', 'webgl2-format', 'webgl2-limits']) {
  test('worker forced rejection and automatic CPU selection for ' + code, async t => {
    const calls = code === 'offscreen-unavailable' ? null : mockOffscreen(t, code)
    const { send, messages } = await workerMessages(t)
    for (const renderer of ['webgl2', 'auto'])
      await send({ type: 'select-renderer', renderer, width: 8, height: 8 })
    assert.deepEqual(messages.map(({ type, selected, code, probeDraws }) => [type, selected, code, probeDraws]),
      [['renderer', null, code, 0], ['renderer', 'cpu', code, 0]])
    assert.ok(messages.every(({ message }) => message.length > 0))
    if (calls) assert.equal(calls.draws, 0)
  })
}

test('a capable probe remains unqualified for auto and closes its private resources', async t => {
  const calls = mockOffscreen(t)
  const { send, messages } = await workerMessages(t)
  await send({ type: 'select-renderer', renderer: 'auto', width: 8, height: 8 })
  assert.deepEqual({ ...messages[0], message: undefined }, { type: 'renderer', selected: 'cpu',
    code: 'webgl2-unqualified', message: undefined, probeDraws: 1 })
  assert.deepEqual(calls, { canvases: 1, draws: 1, closedBitmaps: 1, lost: 1 })
})

test('CPU worker load and render never request WebGL', async t => {
  const wasm = await readFile(process.env.FREEJ_TEST_WASM)
  install(t, 'fetch', async () => new Response(wasm, { headers: { 'content-type': 'application/wasm' } }))
  const calls = mockOffscreen(t)
  const { send, messages } = await workerMessages(t)
  const source = 'function scene(frame) { return frame.vector(g => g.clear(0x123401ff)); }'
  await send({ type: 'load', source, width: 8, height: 8 })
  await send({ type: 'frame', frameId: 1, seconds: 0, pointerEvents: [] })
  assert.deepEqual(messages.map(({ type }) => type), ['ready', 'frame'])
  assert.deepEqual(Array.from(messages[1].pixels.slice(0, 4)), [18, 52, 1, 255])
  assert.equal(calls.canvases, 0)
})

function playerHarness(t, { renderer = 'cpu', lostContext = false } = {}) {
  const workers = [], drawn = [], callbacks = [], errors = [], frames = []
  let player
  t.after(() => player?.stop())
  install(t, 'Worker', class {
    messages = []
    constructor() { workers.push(this) }
    postMessage(data) { this.messages.push(data) }
    terminate() { this.closed = true }
    reply(data) { this.onmessage({ data }) }
  })
  install(t, 'requestAnimationFrame', callback => callbacks.push(callback))
  install(t, 'cancelAnimationFrame', () => { callbacks.length = 0 })
  install(t, 'ImageData', class { constructor(bytes) { this.bytes = bytes } })
  const canvas = { width: 8, height: 8, getContext: () => ({
    isContextLost: () => lostContext,
    putImageData: image => { if (!lostContext) drawn.push(image.bytes[0]) }
  }) }
  player = createFreejPlayer(canvas, { text: '' }, { renderer, frameStatsLimit: 4,
    onError: error => errors.push(error), onFrame: seconds => frames.push(seconds) })
  return { player, canvas, workers, drawn, errors, frames, tick: time => callbacks.shift()(time) }
}

test('a late duplicate cannot consume another pending frame or report its error', async t => {
  const { player, workers, drawn, errors, tick } = playerHarness(t)
  player.play()
  await Promise.resolve()
  const [worker] = workers
  worker.reply({ type: 'ready' })
  tick(0)
  const one = worker.messages.at(-1).frameId
  worker.reply({ type: 'frame', frameId: one, pixels: new Uint8ClampedArray([1]), counts: {} })
  tick(100)
  const two = worker.messages.at(-1).frameId
  assert.notEqual(one, two)
  let closed = 0
  worker.reply({ type: 'frame', frameId: one, bitmap: { close() { closed++ } } })
  worker.reply({ type: 'error', frameId: one, message: 'A delayed old error' })
  assert.equal(closed, 1)
  assert.equal(player.frameStats().pending.length, 1)
  worker.reply({ type: 'frame', frameId: two, pixels: new Uint8ClampedArray([2]), counts: {} })
  assert.deepEqual(errors, [])
  assert.deepEqual(drawn, [1, 2])
  assert.deepEqual(player.frameStats().frames.map(sample => sample.outcome), ['completed', 'completed'])
})

test('a backing-size change rejects a pending frame and restart uses the new extent', async t => {
  const { player, canvas, workers, drawn, errors, tick } = playerHarness(t)
  player.play()
  await Promise.resolve()
  const [worker] = workers
  worker.reply({ type: 'ready' })
  tick(0)
  const one = worker.messages.at(-1).frameId
  canvas.width = 16
  let closed = 0
  worker.reply({ type: 'frame', frameId: one, bitmap: { close() { closed++ } }, counts: {} })
  assert.deepEqual(errors.map(error => error.code), ['canvas-resized'])
  assert.equal(closed, 1)
  assert.equal(worker.closed, true)
  assert.equal(player.frameStats().latest.outcome, 'failed')
  assert.deepEqual(drawn, [])
  player.play()
  await Promise.resolve()
  assert.deepEqual(workers[1].messages.map(({ type, width, height }) => [type, width, height]), [['load', 16, 8]])
  workers[1].reply({ type: 'ready' })
  tick(100)
  const next = workers[1].messages.at(-1).frameId
  workers[1].reply({ type: 'frame', frameId: next, pixels: new Uint8ClampedArray([2]), counts: {} })
  assert.deepEqual(drawn, [2])
})

test('a missing worker reply times out once and a later frame is released', async t => {
  t.mock.timers.enable({ apis: ['setTimeout'] })
  const { player, workers, drawn, errors, tick } = playerHarness(t)
  player.play()
  await Promise.resolve()
  const [worker] = workers
  worker.reply({ type: 'ready' })
  tick(0)
  const one = worker.messages.at(-1).frameId
  t.mock.timers.tick(10000)
  let closed = 0
  worker.reply({ type: 'frame', frameId: one, bitmap: { close() { closed++ } } })
  assert.equal(closed, 1)
  assert.equal(worker.closed, true)
  assert.deepEqual(errors.map(error => error.code), ['frame-timeout'])
  assert.deepEqual(drawn, [])
  assert.equal(player.frameStats().latest.outcome, 'failed')
})

test('a lost receiving 2D context reports one canvas-present error for either frame route', async t => {
  for (const route of ['cpu-recovery', 'bitmap']) await t.test(route, async inner => {
    const { player, workers, drawn, errors, frames, tick } = playerHarness(inner,
      { renderer: 'webgl2', lostContext: true })
    player.play()
    const [worker] = workers
    worker.reply({ type: 'renderer', selected: 'webgl2' })
    await Promise.resolve()
    worker.reply({ type: 'ready' })
    tick(0)
    const frameId = worker.messages.at(-1).frameId
    let released = 0
    const output = route === 'bitmap' ? { bitmap: { close() { released++ } } }
      : { pixels: new Uint8ClampedArray(256), recovery: { code: 'webgl2-context-lost' } }
    worker.reply({ type: 'frame', frameId, ...output, counts: {}, resources: { epoch: 2 } })
    worker.reply({ type: 'error', frameId, message: 'A late worker error' })
    assert.deepEqual(errors.map(error => error.code), ['canvas-present'])
    assert.deepEqual(frames, [])
    assert.deepEqual(drawn, [])
    assert.equal(released, Number(route === 'bitmap'))
    assert.equal(player.frameStats().latest.outcome, 'failed')
    assert.equal(player.frameStats().latest.counts.present_calls, 0)
    worker.reply({ type: 'closed' })
  })
})
