import { strict as assert } from 'node:assert'
import { readFile } from 'node:fs/promises'
import { join, resolve } from 'node:path'
import { test } from 'node:test'
import { pathToFileURL } from 'node:url'
import { WASI } from 'node:wasi'
import { planCanvasMemory, planHdCanvas } from '../canvas-budget.mjs'
import { fitsCanvasDevice } from '../webgl-compose.mjs'
import { frameGraph } from '../frame-graph.mjs'
import { createSceneRuntime as createSourceRuntime } from '../scene-runtime.mjs'

const root = resolve(process.argv[2])
const { createSceneRuntime, hdSceneSourceLimit } = await import(pathToFileURL(join(root, 'scene-runtime.mjs')))
const wasmBytes = await readFile(join(root, 'freej-web.wasm'))
const module = await WebAssembly.compile(wasmBytes)
const host = () => new WASI({ version: 'preview1', args: [], env: {} })
const runtime = () => createSceneRuntime(module, host())
const solid = 'function scene(f) { return f.solid(0x102030ff) }'
const hd = { hd: true }

async function observeRuntime() {
  const wasi = host()
  let memory
  const scene = await createSceneRuntime(module, {
    getImportObject: () => wasi.getImportObject(),
    initialize(instance) { wasi.initialize(instance); memory = instance.exports.memory }
  })
  return { scene, wasmBytes: () => memory.buffer.byteLength }
}

test('checked HD host and device ledgers fit exactly and refuse one byte less', () => {
  for (const [width, height] of [[1280, 720], [1920, 1080]]) {
    const plan = planHdCanvas(width, height)
    assert.equal(plan.frameBytes, width * height * 4)
    assert.equal(plan.arenaBytes, 18 * plan.frameBytes + (2 << 20))
    assert.equal(planHdCanvas(width, height, { hostBytes: plan.hostRequired }).hostRequired, plan.hostRequired)
    assert.throws(() => planHdCanvas(width, height, { hostBytes: plan.hostRequired - 1 }), /host memory/)
    assert.equal(plan.deviceBytes - plan.textureBudget, 4 * plan.frameBytes)
    assert.equal(planHdCanvas(width, height, { deviceBytes: plan.deviceRequired }).textureBudget, plan.frameBytes)
    assert.throws(() => planHdCanvas(width, height, { deviceBytes: plan.deviceRequired - 1 }), /device memory/)
  }
  assert.throws(() => planHdCanvas(3840, 2160), /1280.*1920/)
  assert.throws(() => planHdCanvas(1281, 720), /1280.*1920/)
  assert.throws(() => planCanvasMemory(Number.MAX_SAFE_INTEGER, 2), /WASM32/)
  const synthetic = planCanvasMemory(3840, 2160)
  assert(synthetic.hostRequired > (256 << 20))
  assert(synthetic.deviceRequired > (64 << 20))
})

test('HD requires the texture, viewport and framebuffer extents independently', () => {
  const limits = [8192, [8192, 8192], 8192]
  const gl = { MAX_TEXTURE_SIZE: 0, MAX_VIEWPORT_DIMS: 1, MAX_RENDERBUFFER_SIZE: 2,
    getParameter: index => limits[index] }
  assert(fitsCanvasDevice(gl, 1920, 1080, true))
  for (const [index, limit] of [[0, 1919], [1, [8192, 1079]], [2, 1919]]) {
    const saved = limits[index]
    limits[index] = limit
    assert(!fitsCanvasDevice(gl, 1920, 1080, true))
    limits[index] = saved
  }
})

// Keep the delivered reactor and replace only the single linear memory's
// declared maximum. This lets the real WASI allocator see a failed grow.
function constrainMemory(bytes, maxPages) {
  let offset = 8
  const read = () => {
    let value = 0, shift = 0, byte
    do { byte = bytes[offset++]; value += (byte & 127) * 2 ** shift; shift += 7 } while (byte & 128)
    return value
  }
  const encode = value => {
    const octets = []
    while (value > 127) { octets.push((value & 127) | 128); value >>>= 7 }
    return [...octets, value]
  }
  while (offset < bytes.length) {
    const start = offset
    const section = bytes[offset++]
    const length = read()
    const end = offset + length
    if (section !== 5) { offset = end; continue }
    assert.equal(read(), 1)
    assert.equal(read(), 0)
    const minPages = read()
    assert(minPages <= maxPages && offset === end)
    const memory = [1, 1, ...encode(minPages), ...encode(maxPages)]
    return Buffer.concat([bytes.subarray(0, start), Buffer.from([5, ...encode(memory.length), ...memory]),
      bytes.subarray(end)])
  }
  assert.fail('No reactor linear memory section')
}

test('HD initialization is fallible and leaves the reactor reusable', async () => {
  const wasi = host()
  const instance = await WebAssembly.instantiate(module, wasi.getImportObject())
  wasi.initialize(instance)
  const wasm = instance.exports
  const { arenaBytes, linearBudget } = planHdCanvas(1920, 1080)
  const baseline = wasm.memory.buffer.byteLength
  assert.equal(wasm.freej_init(1920, 1080), 0)
  assert.equal(wasm.freej_init_hd(1919, 1080, arenaBytes, linearBudget), 0)
  assert.equal(wasm.freej_init_hd(1920, 1080, arenaBytes - 1, linearBudget), 0)
  assert.equal(wasm.memory.buffer.byteLength, baseline)
  assert.equal(wasm.freej_init_hd(1920, 1080, arenaBytes, linearBudget), 1)
  wasm.freej_close()
  assert.equal(wasm.freej_init(8, 8), 1)
  wasm.freej_close()
})

test('a constrained WASM allocator refuses HD before it can enter the scene', async () => {
  // 64 MiB can fit neither arena nor headroom. 96 MiB can fit the 720p
  // arena alone, and must still fail before initializing SpiderMonkey.
  for (const mib of [64, 96]) {
    const capped = await WebAssembly.compile(constrainMemory(wasmBytes, mib * 16))
    const scene = await createSceneRuntime(capped, host())
    assert.throws(() => scene.load('throw Error("scene ran")', 1280, 720, hd), /could not reserve HD WASM memory/)
    scene.load(solid, 8, 8)
    assert.equal(scene.frame(0).length, 256)
    scene.close()
  }
})

test('HD script and frame allocations cannot cross the actual WASM ceiling', async () => {
  const { scene, wasmBytes } = await observeRuntime()
  const width = 1920, height = 1080
  const plan = planHdCanvas(width, height)
  const allocate = 'globalThis.held = new Uint8Array(64 * 1024 * 1024)'
  const usage = () => wasmBytes() + plan.outputBytes + plan.stagingBytes
  for (const hostBytes of [plan.hostRequired, plan.hostBytes]) {
    const options = { ...hd, hostBytes }
    assert.throws(() => scene.load(allocate + '; ' + solid, width, height, options), /HD.*memory budget/)
    assert(usage() <= hostBytes, `load grew to ${usage()} from budget ${hostBytes}`)
    scene.load(`function scene(f, t) { if (t) ${allocate}; return f.solid(0x102030ff) }`,
      width, height, options)
    try {
      assert.deepEqual([...scene.frame(0).subarray(0, 4)], [16, 32, 48, 255])
      assert.throws(() => scene.frame(1), /HD.*memory budget/)
      assert(usage() <= hostBytes, `frame grew to ${usage()} from budget ${hostBytes}`)
      assert.deepEqual([...scene.frame(0).subarray(0, 4)], [16, 32, 48, 255])
    } finally { scene.close() }
  }
  scene.load(solid, 8, 8)
  assert.equal(scene.frame(0).length, 256)
  scene.close()
})

test('HD refuses a reduced budget below prior linear high water without scene evaluation', async () => {
  const { scene, wasmBytes } = await observeRuntime()
  const old = 48 * 1024 * 1024
  scene.load(`const retained = new Uint8Array(${old}); ` + solid, 8, 8)
  scene.close()
  for (let i = 0; i < 2; ++i) {
    scene.load(solid, 1920, 1080, hd)
    scene.close()
  }
  const plan = planHdCanvas(1280, 720)
  const before = wasmBytes()
  assert(before + plan.outputBytes + plan.stagingBytes > plan.hostRequired)
  assert.throws(() => scene.load('throw Error("scene ran")', 1280, 720, { ...hd, hostBytes: plan.hostRequired }),
    /HD.*memory budget/)
  assert.equal(wasmBytes(), before)
  scene.load(solid, 1280, 720, { ...hd, hostBytes: before + plan.outputBytes + plan.stagingBytes })
  assert.equal(scene.frame(0).length, 1280 * 720 * 4)
  assert.equal(wasmBytes(), before)
  scene.close()
})

test('large scene opcode strings fail without a native allocation trap', async () => {
  const scene = await runtime()
  scene.load(`function scene(f, t) {
    const layer = f.solid(0x102030ff);
    if (!t) return layer;
    globalThis.held = new Uint8Array(28 * 1024 * 1024);
    return f.color("x".repeat(12 * 1024 * 1024), layer)
  }`, 1920, 1080, hd)
  try {
    assert.throws(() => scene.frame(1), /unsupported native color operation/)
    assert(scene.memoryUsage().hostPeakBytes <= scene.memoryUsage().hostBudgetBytes)
    assert.deepEqual([...scene.frame(0).subarray(0, 4)], [16, 32, 48, 255])
  } finally { scene.close() }
})

test('HD sends only bounded pointer records before scene evaluation', async () => {
  const scene = await runtime()
  scene.load(`let calls = 0;
    function scene(f) {
      const event = f.pointerEvents[0];
      if (++calls !== 1 || f.pointerEvents.length !== 256 || event.x !== 1.5 ||
          event.type !== 'click' || event.pointerType !== 'touch' || event.buttons !== 1)
        throw Error('pointer order or shape changed')
      return f.solid(0x102030ff)
    }`, 1280, 720, hd)
  const event = { type: 'click', x: 1.5, y: 8, pointerType: 'touch', buttons: 1 }
  let read = false
  try {
    assert.throws(() => scene.frame(0, Array(257).fill(event)), /HD pointer/)
    assert.throws(() => scene.frame(0, [{ ...event, type: 'x'.repeat(2 ** 22) }]), /HD pointer/)
    assert.throws(() => scene.frame(0, [{ ...event, y: Infinity }]), /HD pointer/)
    assert.throws(() => scene.frame(0, [{ ...event, get x() { read = true; return 0 } }]), /HD pointer/)
    assert.equal(read, false)
    const payload = { ...event, toJSON() { assert.fail('caller serialization hook ran') } }
    assert.deepEqual([...scene.frame(0, Array(256).fill(payload)).subarray(0, 4)], [16, 32, 48, 255])
  } finally { scene.close() }
})

test('HD recovery bounds maximum nodes, stale layer handles and unknown-cost providers', async () => {
  const scene = await runtime()
  assert.throws(() => scene.load(solid, 1280, 720), /1024/)
  scene.load(`let old;
    function scene(f, t) {
      if (t === 2) return f.blur(old, 1)
      if (t === 3) return f.generator('test_pat')
      if (t === 4) return new SvgAsset('<svg/>')
      let a = f.solid(0x102030ff)
      for (let i = 0; i < (t === 1 ? 16 : 15); ++i) a = f.blur(a, 1)
      old = a
      return a
    }`, 1280, 720, hd)
  try {
    assert.deepEqual([...scene.frame(0).subarray(0, 4)], [16, 32, 48, 255])
    assert.throws(() => scene.frame(1), /too many layers/)
    assert.throws(() => scene.frame(2), /current frame/)
    assert.throws(() => scene.frame(3), /HD.*frei0r|frei0r.*HD/)
    assert.throws(() => scene.frame(4), /HD.*SVG|SVG.*HD/)
    assert.deepEqual([...scene.frame(5).subarray(-4)], [16, 32, 48, 255])
  } finally { scene.close() }
})

test('HD graph recovery has no pixel allocation or WASM growth and rejects stale views', async () => {
  const wasi = host()
  let memory
  const scene = await createSourceRuntime(module, {
    getImportObject: () => wasi.getImportObject(),
    initialize(instance) { wasi.initialize(instance); memory = instance.exports.memory }
  })
  scene.load('function scene(f) { return f.blur(f.solid(0x102030ff), 1) }', 1280, 720, hd)
  try {
    const next = frameGraph.get(scene)
    const destination = new Uint8ClampedArray(1280 * 720 * 4)
    let stale
    const recover = next(0, [], (graph, bgra, pixels) => {
      assert.equal(graph.width, 1280)
      const buffer = memory.buffer
      assert.deepEqual([...pixels().subarray(0, 4)], [16, 32, 48, 255])
      assert.equal(memory.buffer, buffer)
      stale = bgra
    })
    assert.throws(() => stale(1), /outside its callback/)
    assert.throws(() => recover(), /reserved output/)
    const previous = memory.buffer
    // Simulate independent growth after the borrowed callback returned.
    memory.grow(1)
    assert.equal(previous.byteLength, 0)
    const current = memory.buffer
    assert.equal(recover(destination), destination)
    assert.deepEqual([...destination.subarray(-4)], [16, 32, 48, 255])
    assert.equal(memory.buffer, current)
    assert.throws(() => recover(destination), /no longer current/)
    const discarded = next(1, [], () => {})
    scene.frame(2)
    assert.throws(() => discarded(destination), /no longer current/)
  } finally { scene.close() }
})

test('a slow HD writer holds one frame and repeated extent changes reuse WASM', { timeout: 10000 }, async () => {
  const scene = await runtime()
  let release
  const held = new Promise(resolve => { release = resolve })
  const seen = []
  for (let resize = 0; resize < 8; ++resize) {
    const [width, height] = resize % 2 ? [1280, 720] : [1920, 1080]
    scene.load(solid, width, height, hd)
    try {
      const pixels = scene.frame(0)
      assert.equal(pixels.length, width * height * 4)
      const { wasmBytes, hostPeakBytes, hostBudgetBytes } = scene.memoryUsage()
      assert(hostPeakBytes <= hostBudgetBytes)
      seen.push(wasmBytes)
      if (seen.length !== 1) continue
      let enter
      const entered = new Promise(resolve => { enter = resolve })
      const indices = []
      const sequence = scene.renderFrames({ frames: 2, fps: 30, present: display => display.fill(0),
        async write(frame, index) {
          indices.push(index)
          assert.deepEqual([...frame.subarray(0, 4)], [16, 32, 48, 255])
          if (!index) { enter(); await held }
        } })
      try {
        await Promise.race([entered, sequence.then(() => assert.fail('writer skipped'))])
        assert.deepEqual(indices, [0])
        assert.throws(() => scene.frame(0), /sequence/)
      } finally { release(); await sequence }
      assert.deepEqual(indices, [0, 1])
    } finally { scene.close() }
  }
  // The allocator can add pages on the first round trip. Later alternation
  // must reuse those pages because WebAssembly cannot shrink linear memory.
  assert(seen.slice(3).every(bytes => bytes === seen[2]), seen.join(', '))
})

test('one WASM instance can grow from 720p to 1080p and alternate at either start extent', async () => {
  const suffix = '\n' + solid
  const remaining = hdSceneSourceLimit - 2 - suffix.length
  const largest = '//' + '🚀'.repeat(Math.floor(remaining / 4)) + ' '.repeat(remaining % 4) + suffix
  assert.equal(new TextEncoder().encode(largest).length, hdSceneSourceLimit)
  for (const first of [720, 1080]) {
    for (const source of [solid, largest]) {
      const { scene, wasmBytes } = await observeRuntime()
      const sizes = []
      for (let i = 0; i < 8; ++i) {
        const height = i % 2 ? 1800 - first : first
        const width = height === 720 ? 1280 : 1920
        const { hostRequired } = planHdCanvas(width, height)
        const options = height === 1080 || i === 0 ? { ...hd, hostBytes: hostRequired } : hd
        const before = wasmBytes()
        assert.throws(() => scene.load(largest + ' ', width, height, options), /source exceeds.*limit/)
        assert.equal(wasmBytes(), before)
        scene.load(source, width, height, options)
        try {
          const pixels = scene.frame(0)
          assert.equal(pixels.length, width * height * 4)
          assert.deepEqual([...pixels.subarray(-4)], [16, 32, 48, 255])
          const { hostPeakBytes, hostBudgetBytes } = scene.memoryUsage()
          assert(hostPeakBytes <= hostBudgetBytes)
          sizes.push(wasmBytes())
        } finally { scene.close() }
      }
      assert(sizes.slice(4).every(bytes => bytes === sizes[3]), sizes.join(', '))
    }
  }
})
