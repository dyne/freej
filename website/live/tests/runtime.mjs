import { strict as assert } from 'node:assert'
import { execFileSync } from 'node:child_process'
import { readFile, writeFile } from 'node:fs/promises'
import { join, resolve } from 'node:path'
import { WASI } from 'node:wasi'
import { pathToFileURL } from 'node:url'
import { test } from 'node:test'
import { cpuReferences, deliveryScene, sha256, verifyDeliveryFrame, verifyReferenceFrame } from './cpu-reference.mjs'
import { expectTraffic } from './frame-traffic.mjs'
import { createFrameStats } from '../frame-stats.mjs'
import { testNativeColor } from './color-reference.mjs'
import { testNativeTransition } from './transition-reference.mjs'
import { testNativeGenerator } from './generator-reference.mjs'
import { testNativeGaussian } from './gaussian-reference.mjs'
import { testNativeConvolution } from './convolution-reference.mjs'
import { testNativeGlow } from './glow-reference.mjs'
import { proceduralPixels, proceduralTicks } from './procedural-reference.mjs'

const root = resolve(process.argv[2])
const { createSceneRuntime } = await import(pathToFileURL(join(root, 'scene-runtime.mjs')))
const module = await WebAssembly.compile(await readFile(join(root, 'freej-web.wasm')))
const makeRuntime = async options =>
  createSceneRuntime(module, new WASI({ version: 'preview1', args: [], env: {} }), options)

test('audited frei0r registry identifies only the pinned providers', async () => {
  const wasi = new WASI({ version: 'preview1', args: [], env: {} })
  const instance = await WebAssembly.instantiate(module, wasi.getImportObject())
  wasi.initialize(instance)
  const wasm = instance.exports
  assert.equal(typeof wasm.freej_effect_audit, 'function', 'the reactor must expose its provider audit')
  const start = wasm.freej_effect_audit()
  const bytes = new Uint8Array(wasm.memory.buffer)
  const audit = JSON.parse(new TextDecoder().decode(bytes.subarray(start, bytes.indexOf(0, start))))
  assert.deepEqual(audit, [
    { id: 'invert0r', status: 'eligible' },
    { id: 'sobel', status: 'eligible' }
  ])
})

test('frei0r slots keep dispatching controls and invisible temporal effects', async () => {
  const host = await makeRuntime({ frameStatsLimit: 5 })
  host.load(`
function scene(frame, time) {
  const base = frame.vector(g => {
    g.color(0x203040ff);
    g.fillRect(0, 0, 8, 8);
  });
  const candidate = frame.filter(base, time < 2 ? "invert0r" : "sobel");
  const brightness = frame.filter(candidate, "brightness", { p1: time === 1 ? 1 : 0.5 });
  const temporal = frame.filter(brightness, "delay0r", { p1: 0.25 });
  return frame.over(brightness, temporal, 0);
}
`, 8, 8)
  try {
    const pixel = time => Array.from(host.frame(time).slice(0, 4))
    assert.deepEqual(pixel(0), [223, 207, 191, 255])
    assert.deepEqual(pixel(1), [255, 255, 255, 255])
    assert.deepEqual(pixel(2), [32, 48, 64, 255])
    assert.deepEqual(pixel(3), [32, 48, 64, 255])
    assert.deepEqual(pixel(0), [223, 207, 191, 255])
    assert.deepEqual(host.frameStats().frames.map(frame => frame.counts.plugin_updates), [3, 3, 3, 3, 3])
  } finally { host.close() }
})

testNativeColor(test, makeRuntime, () => readFile(join(root, 'examples/color.js'), 'utf8'))
testNativeTransition(test, makeRuntime)
testNativeGenerator(test, makeRuntime)
testNativeGaussian(test, makeRuntime)
testNativeConvolution(test, makeRuntime)
testNativeGlow(test, makeRuntime)

const runtime = await makeRuntime()
const effects = runtime.effects()
assert.deepEqual(effects, JSON.parse(await readFile(join(root, 'effects.json'), 'utf8')))
assert.equal(effects.length, 172)
for (const kind of ['generator', 'filter', 'mixer2', 'mixer3'])
  assert(effects.some(effect => effect.kind === kind), kind)

const references = await cpuReferences(name => readFile(join(root, 'examples', name), 'utf8'))
runtime.load(references.find(fixture => fixture.name === 'mixed').source, 16, 16)
const first = runtime.frame(0)
assert.deepEqual([...first.slice(0, 4)], [143, 88, 80, 255])
const pixel = (frame, x, y) => [...frame.slice((y * 16 + x) * 4, (y * 16 + x) * 4 + 4)]
assert.deepEqual(pixel(first, 15, 15), [255, 0, 0, 255])
assert.deepEqual(pixel(runtime.frame(1), 15, 15), [0, 255, 255, 255])
assert.deepEqual(pixel(runtime.frame(2), 15, 15), [0, 254, 254, 254])
assert.deepEqual(runtime.frame(0), first)

const bad = await makeRuntime()
assert.throws(() => bad.load('throw Error("scene failed to load")', 16, 16), /scene failed to load/)
const stale = await makeRuntime()
stale.load(`
let previous;
function scene(frame, time) {
  if (time) return previous;
  previous = frame.vector(g => g.fillRect(0, 0, 4, 4));
  return previous;
}
`, 16, 16)
stale.frame(0)
assert.throws(() => stale.frame(1), /layer from the current frame/)

const interactive = await makeRuntime()
interactive.load(`
function scene(frame) {
  const [down, click] = frame.pointerEvents;
  return frame.vector(g => {
    if (!down) return;
    if (down.type !== "pointerdown" || down.pointerType !== "touch" ||
        down.pointerId !== 3 || down.button !== 0 || down.buttons !== 1 ||
        click.type !== "click" || click.x !== 4.5 || click.y !== 8)
      throw Error("Unexpected pointer input");
    g.color(0xff0000ff);
    g.fillRect(click.x - 0.5, click.y, 3, 3);
  });
}
`, 16, 16)
const pointerFrame = interactive.frame(0, [
  { type: 'pointerdown', x: 4.5, y: 8, pointerType: 'touch', pointerId: 3, button: 0, buttons: 1 },
  { type: 'click', x: 4.5, y: 8, pointerType: 'touch', pointerId: 3, button: 0, buttons: 0 }
])
assert.deepEqual(pixel(pointerFrame, 5, 9), [255, 0, 0, 255])
assert.deepEqual(pixel(interactive.frame(1), 5, 9), [0, 0, 0, 0])

const emblem = await makeRuntime()
emblem.load(await readFile(join(root, 'examples/liquid-emblem.js'), 'utf8'), 160, 120)
const opening = emblem.frame(1.7)
assert.notDeepEqual(emblem.frame(4.5), opening)
assert.deepEqual(emblem.frame(10.7), opening)
console.log('PASS WASI scene API, 172 effects, parameters, compositing, filter changes, pointer input and emblem loop')

for (const fixture of references) {
  test(`CPU reference: ${fixture.name}`, async () => {
    for (let repeat = 0; repeat < 2; ++repeat) {
      const host = await makeRuntime()
      try {
        host.load(fixture.source, fixture.width, fixture.height)
        for (const [index, [seconds, pointerEvents]] of fixture.ticks.entries()) {
          const bytes = host.frame(seconds, pointerEvents)
          verifyReferenceFrame(fixture, index, bytes.length, sha256(bytes))
        }
      } finally {
        host.close()
      }
    }
  })
}

test('CPU reference detects isolated channel, alpha, row order and timestamp corruption', async () => {
  const fixture = references.find(fixture => fixture.name === 'mixed')
  const host = await makeRuntime()
  host.load(fixture.source, fixture.width, fixture.height)
  let bytes
  try { bytes = host.frame(0) } finally { host.close() }
  const checkFrame = candidate => verifyReferenceFrame(fixture, 0, candidate.length, sha256(candidate))
  checkFrame(bytes)
  const red = bytes.slice()
  red[0] ^= 1
  assert.throws(() => checkFrame(red), /SHA-256/, 'one red bit must fail')
  const alpha = bytes.slice()
  alpha[3] ^= 1
  assert.throws(() => checkFrame(alpha), /SHA-256/, 'one alpha bit must fail')
  const upsideDown = new Uint8ClampedArray(bytes.length)
  const stride = fixture.width * 4
  for (let y = 0; y < fixture.height; ++y)
    upsideDown.set(bytes.subarray(y * stride, (y + 1) * stride), (fixture.height - 1 - y) * stride)
  assert.throws(() => checkFrame(upsideDown), /SHA-256/, 'reversed rows must fail')

  host.load(deliveryScene, 8, 8)
  try {
    await host.renderFrames({ frames: 2, fps: 60, write(pixels, index, seconds) {
      verifyDeliveryFrame(pixels, index, seconds, index)
      assert.throws(() => verifyDeliveryFrame(pixels, index, seconds + 1 / 60, index),
        /delivery timestamp/, 'one shifted timestamp must fail')
    } })
  } finally { host.close() }
})

const svgFixture = await readFile(new URL('../../../tests/svg/renderer-contract.svg', import.meta.url), 'utf8')
const sample = (image, width, x, y) => [...image.slice((y * width + x) * 4, (y * width + x) * 4 + 4)]

test('retained native SVG fixture in the WASI frame graph', async () => {
  const svgRuntime = await makeRuntime()
  svgRuntime.load(`
const art = new SvgAsset(${JSON.stringify(svgFixture)});
const bolt = art.byId("bolt");
const rest = bolt.localMatrix();
const washer = art.byId("washer");
const [left, right] = art.queryAll(".sibling");
const same = (value, expected) => JSON.stringify(value) === JSON.stringify(expected);
if (art.root.id !== "fixture" || bolt.kind !== "g" || washer.parent !== bolt ||
    bolt.children.length !== 3 || bolt.children[1] !== left || bolt.children[2] !== right ||
    left === right || left.id !== null || art.query(".sibling") !== left ||
    art.byId("missing") !== null || art.queryAll(".missing").length)
  throw Error("retained SVG part identity or authored order");
if (!same(rest, {a:1,b:0,c:0,d:1,e:4,f:3}) ||
    !same(washer.bounds(), {x:0,y:0,width:12,height:12}) ||
    !same(washer.bounds("parent"), {x:1,y:1,width:12,height:12}) ||
    !same(washer.bounds("global"), {x:22,y:16,width:24,height:24}) ||
    !same(washer.globalMatrix(), {a:2,b:0,c:0,d:2,e:22,f:16}))
  throw Error("native SVG bounds and matrix spaces");
const point = art.viewportPoint(17, 44);
if (!same(point, {x:34,y:28}) || art.hitTest(point.x, point.y) !== washer ||
    art.hitTestPixels(17, 44) !== washer || art.viewportPoint(17, 29) !== null ||
    art.hitTest(124, 22) !== art.byId("alphaTop"))
  throw Error("native SVG viewport conversion and bounding-box picks");
const isolated = washer.renderElement(24, 12, "stretch");
if (isolated.width !== 24 || isolated.height !== 12 || isolated.stride !== 96 ||
    isolated.alpha !== "straight" || isolated.pixels.length !== 24 * 12 * 4 ||
    isolated.pixels.slice(104, 108).join() !== "32,64,96,255" ||
    isolated.pixels.slice(624, 628).join() !== "0,0,0,0")
  throw Error("native SVG isolated washer and retained hole");
if (washer.getAttribute("fill-rule") !== "evenodd" || !washer.supportsAttribute("d"))
  throw Error("retained SVG path attributes");

function scene(frame, time) {
  if (art.stats().parses !== 1 || bolt !== art.byId("bolt"))
    throw Error("SVG asset was parsed again or lost part identity");
  bolt.setMatrix(rest.a, rest.b, rest.c, rest.d, rest.e + (time >= 1 ? 85 : 0), rest.f);
  const foreground = frame.svg(art);
  const rasters = art.stats().frameRasters;
  frame.svg(art);
  if (art.stats().frameRasters !== rasters) throw Error("unchanged SVG raster was not reused");
  if (time === 0) return foreground;
  const bg = frame.generator("onecol0r", {p1: [1, 0, 0]});
  const composite = frame.over(bg, foreground);
  return time === 2 ? frame.filter(composite, "invert0r") : composite;
}
`, 120, 120)
  const first = svgRuntime.frame(0)
  const moved = svgRuntime.frame(1)
  const filtered = svgRuntime.frame(2)
  assert.deepEqual(sample(first, 120, 12, 9), [0, 0, 0, 0])
  assert.deepEqual(sample(first, 120, 12, 39), [32, 64, 96, 255])
  assert.deepEqual(sample(first, 120, 17, 44), [0, 0, 0, 0])
  assert.deepEqual(sample(first, 120, 41, 44), [32, 64, 96, 255])
  const alpha = sample(first, 120, 55, 41)
  assert.deepEqual(alpha.slice(0, 3), [255, 0, 0])
  assert(alpha[3] === 127 || alpha[3] === 128)
  assert.deepEqual(sample(moved, 120, 12, 39), [255, 0, 0, 255])
  assert.deepEqual(sample(moved, 120, 97, 39), [32, 64, 96, 255])
  assert.deepEqual(sample(moved, 120, 102, 44), [255, 0, 0, 255])
  assert.deepEqual(sample(filtered, 120, 97, 39), [223, 191, 159, 255])
  assert.deepEqual(svgRuntime.frame(1), moved)
  assert.deepEqual(svgRuntime.frame(0), first)
})

test('retained SVG holds unpack once per raster and preserve previously published pixels', async () => {
  const host = await makeRuntime({ frameStatsLimit: 303 })
  const xml = '<svg width="8" height="8"><rect id="paint" width="8" height="8" fill="#204060"/></svg>'
  host.load(`
const art = new SvgAsset(${JSON.stringify(xml)});
const paint = art.byId("paint");
function scene(frame, time) {
  const a = frame.svg(art);
  if (time === 300) paint.setFill("#e06020");
  return frame.over(a, frame.svg(art), time === 300 ? 0.5 : 1);
}
`, 8, 8)
  try {
    const first = host.frame(0)
    for (let i = 1; i < 300; i++) assert.deepEqual(host.frame(i), first)
    assert.deepEqual(sample(host.frame(300), 8, 0, 0), [128, 80, 64, 255])
    assert.deepEqual(sample(host.frame(301), 8, 0, 0), [224, 96, 32, 255])
    assert.deepEqual(sample(first, 8, 0, 0), [32, 64, 96, 255])
    const { totals, frames } = host.frameStats()
    assert.equal(totals.svg_rasters, 2)
    assert.equal(totals.svg_unpacks, 2)
    assert.deepEqual(frames.slice(298).map(({ counts }) => [counts.svg_rasters, counts.svg_unpacks]),
      [[0, 0], [0, 0], [1, 1], [0, 0]])
  } finally { host.close() }
})

test('SVG post-raster placement and hit testing use the same nearest source texel', async () => {
  const host = await makeRuntime({ frameStatsLimit: 16 })
  const setup = `
const art = new SvgAsset('<svg width="8" height="8"><rect id="a" width="4" height="8" fill="#204060"/><rect id="b" x="4" width="4" height="8" fill="#e06020"/></svg>');
const [offset] = new Float64Array([1]);
const options = { x: offset, y: -1, width: 5, height: 6, rotate: 90, flipX: true, opacity: 128,
  crop: [2, 0, 5, 5] };
function scene(frame, time) {
  const p = time === 1 ? {...options, width: 0} : options;
  if (time === 2) {
    if (art.hitTestPlaced(1, 0, options) !== null || art.hitTestPlaced(2, 0, options)?.id !== "b" ||
        art.hitTestPlaced(4, 2, options)?.id !== "a" || art.hitTestPlaced(5, 2, options) !== null ||
        art.hitTestPlaced(2, 0, {...options, width: 0}) !== null)
      throw Error("incorrect inverse SVG pick");
  }
  if (time === 3) return frame.svg(art, {...options, rotate: 17});
  return frame.svg(art, p);
}`
  host.load(setup, 8, 8)
  try {
    const placed = host.frame(0)
    for (let y = 0; y < 8; ++y) for (let x = 0; x < 8; ++x) {
      const expected = x >= 2 && x < 5 && y < 5
        ? y < 2 ? [224, 96, 32, 128] : [32, 64, 96, 128]
        : [0, 0, 0, 0]
      assert.deepEqual(sample(placed, 8, x, y), expected, `placed pixel ${x},${y}`)
    }
    assert.deepEqual(host.frame(1), new Uint8ClampedArray(8 * 8 * 4))
    assert.deepEqual(host.frame(2), placed)
    assert.throws(() => host.frame(3), /SVG raster placement/)
    assert.equal(host.frameStats().totals.svg_rasters, 1)
    assert.equal(host.frameStats().totals.svg_unpacks, 1)
  } finally { host.close() }
})

test('SVG placed picks keep fractional viewport and crop edges at double precision', async () => {
  const host = await makeRuntime()
  host.load(`
const art = new SvgAsset('<svg width="8" height="8"><rect id="a" width="4" height="8" fill="#204060"/><rect id="b" x="4" width="4" height="8" fill="#e06020"/></svg>');
const cases = [[3.99999999, 2, "a"], [4, 2, "b"], [7.99999999, 7.99999999, "b"],
  [8, 2, null], [-1e-50, 2, null], [3.99999999, 6.99999999, "a", true],
  [4, 2, null, true], [2, 7, null, true]];
function scene(frame, time) {
  const [x, y, expected, clipped] = cases[time];
  const placement = clipped ? {crop:[0, 0, 4, 7]} : {};
  const hit = art.hitTestPlaced(x, y, placement)?.id ?? null;
  if (hit !== expected) throw Error("pick at " + x + "," + y + ": expected " + expected + ", got " + hit);
  return frame.svg(art, placement);
}`, 8, 8)
  try {
    const first = host.frame(0)
    assert.deepEqual(sample(first, 8, 3, 2), [32, 64, 96, 255])
    assert.deepEqual(sample(first, 8, 4, 2), [224, 96, 32, 255])
    for (let i = 1; i < 8; ++i) {
      const pixels = host.frame(i)
      if (i >= 5) assert.deepEqual(sample(pixels, 8, 4, 2), [0, 0, 0, 0])
    }
  } finally { host.close() }
})

test('WASI SVG bytes, edits, resource and frame handle limits, and teardown', async () => {
  const svgRuntime = await makeRuntime()
  const bytes = [...new TextEncoder().encode('<svg width="8" height="8"><path id="é" d="M0 0H8V8H0Z"/></svg>')]
  svgRuntime.load(`
const art = new SvgAsset(new Uint8Array(${JSON.stringify(bytes)}));
const part = art.byId("é");
const rejects = (action, message) => {
  try { action(); } catch (error) {
    if (message.test(String(error))) return;
    throw error;
  }
  throw Error("Expected " + message);
};
rejects(() => new SvgAsset("<broken>"), /could not parse/);
rejects(() => new SvgAsset(new Uint8Array(2 * 1024 * 1024)), /2 MiB/);
const duplicates = new SvgAsset('<svg><g id="same"/><g id="same"/></svg>');
rejects(() => duplicates.byId("same"), /ambiguous SVG id/);
rejects(() => part.setAttributes({fill: "red", id: "renamed"}), /SVG edit was rejected/);
if (art.byId("é") !== part || part.getAttribute("fill") !== null)
  throw Error("rejected SVG edit left a partial update");
part.setAttributes({fill: "#ff0000", opacity: 0.5});
part.setFill("#204060");
let previous;
function scene(frame, time) {
  if (time === 1) return frame.svg(previous);
  if (time === 2) return frame.svg(part);
  if (time === 3) return frame.svg(Object.create(SvgAsset.prototype));
  if (time === 4) return frame.over(previous, frame.svg(art));
  if (time === 5) { for (let i = 0; i < 17; ++i) frame.svg(art); }
  if (time === 6) {
    for (let i = 0; i < 15; ++i) new SvgAsset("<svg/>");
  }
  previous = frame.svg(art);
  return previous;
}
`, 8, 8)
  const rgba = sample(svgRuntime.frame(0), 8, 3, 3)
  assert(rgba[0] >= 31 && rgba[0] <= 33 && rgba[1] >= 63 && rgba[1] <= 65 &&
    rgba[2] >= 95 && rgba[2] <= 97 && (rgba[3] === 127 || rgba[3] === 128))
  for (const time of [1, 2, 3])
    assert.throws(() => svgRuntime.frame(time), /SVG asset from this scene/)
  assert.throws(() => svgRuntime.frame(4), /layer from the current frame/)
  assert.throws(() => svgRuntime.frame(5), /too many layers and effects/)
  assert.throws(() => svgRuntime.frame(6), /too many SVG assets/)
  svgRuntime.close()
  assert.throws(() => svgRuntime.frame(0), /Load a scene/)
  svgRuntime.load(`
const art = new SvgAsset('<svg width="8" height="8"><rect width="8" height="8" fill="blue"/></svg>');
function scene(frame) { return frame.svg(art); }
`, 8, 8)
  assert.deepEqual(sample(svgRuntime.frame(0), 8, 3, 3), [0, 0, 255, 255])
  svgRuntime.close()
})

test('packaged SVG example renders and picks without external artwork', async () => {
  const svgRuntime = await makeRuntime()
  svgRuntime.load(await readFile(join(root, 'examples/retained-svg.js'), 'utf8'), 320, 192)
  const first = svgRuntime.frame(0)
  const quarter = svgRuntime.frame(0.5)
  assert.deepEqual(sample(first, 320, 150, 96), [243, 184, 75, 255])
  assert.deepEqual(sample(quarter, 320, 150, 96), [0, 0, 0, 0])
  assert.deepEqual(sample(quarter, 320, 96, 150), [243, 184, 75, 255])
  for (const image of [first, quarter]) {
    assert.deepEqual(sample(image, 320, 96, 96), [0, 0, 0, 0])
    assert.deepEqual(sample(image, 320, 122, 96), [57, 192, 185, 255])
    assert.deepEqual(sample(image, 320, 268, 96), [98, 113, 217, 255])
  }
  assert.deepEqual(svgRuntime.frame(0, [{ type: 'click', x: 268, y: 8 }]), first)
  const recolored = svgRuntime.frame(0, [{ type: 'click', x: 268, y: 96 }])
  assert.deepEqual(sample(recolored, 320, 268, 96), [242, 119, 107, 255])
  assert.deepEqual(sample(recolored, 320, 96, 96), [0, 0, 0, 0])
  assert.deepEqual(svgRuntime.frame(0, [{ type: 'click', x: 268, y: 96 }]), first)
  svgRuntime.close()
})

test('native and WASI vector commands share pixels, dash validation and target lifetime', async () => {
  const host = await makeRuntime()
  const fixture = await readFile(new URL('./vector-parity.js', import.meta.url), 'utf8')
  host.load(fixture + `
let retained;
function scene(frame, t) {
  if (t === 1) retained.clear();
  const layer = frame.vector(g => {
    retained = g;
    if (t === 2) g.setLineDash(4);
    if (t === 3) g.setLineDash([1,,2]);
    if (t === 4) g.setLineDash(Array(33).fill(1));
    if (t === 5) return {get then() { g.clear(); }};
    paintParity(g);
  });
  return layer;
}`, 8, 8)
  const verify = new Function(fixture + ';return verifyParity')()
  verify(host.frame(0))
  for (const t of [1, 5]) assert.throws(() => host.frame(t), /outside its callback/)
  for (const t of [2, 3, 4]) assert.throws(() => host.frame(t), /invalid VectorLayer/)
  verify(host.frame(0))
  host.close()
})

test('public frame pixels remain owned through WASM growth and transfer', async t => {
  const instantiate = WebAssembly.instantiate
  let memory
  t.mock.method(WebAssembly, 'instantiate', async (...args) => {
    const instance = await instantiate(...args)
    memory = instance.exports.memory
    return instance
  })
  const host = await makeRuntime({ frameStatsLimit: 2 })
  host.load(deliveryScene, 8, 8)
  try {
    const first = host.frame(0)
    const oldMemory = memory.buffer
    memory.grow(1)
    assert.equal(oldMemory.byteLength, 0)
    const second = host.frame(1 / 60)
    verifyDeliveryFrame(first, 0, 0, 0)
    verifyDeliveryFrame(second, 1, 1 / 60, 1)
    first.fill(255)
    structuredClone(first, { transfer: [first.buffer] })
    assert.equal(first.byteLength, 0)
    verifyDeliveryFrame(second, 1, 1 / 60, 1)
    expectTraffic(host.frameStats().totals,
      { scene_calls: 2, wasm_output_copy_calls: 2, wasm_output_copy_bytes: 512 })
  } finally { host.close() }
})

test('render and live sequences publish every index once with independent display and recording', async () => {
  const host = await makeRuntime()
  host.load(deliveryScene, 8, 8)
  for (const mode of ['render', 'live']) {
    const indices = [], displayed = []
    const count = await host.renderFrames({ mode, frames: 4, fps: 60,
      present(pixels, i, t) {
        assert.throws(() => host.frame(0), /already running/)
        verifyDeliveryFrame(pixels, i, t, displayed.length)
        displayed.push(pixels[2])
        pixels.fill(0)
      },
      async write(pixels, i, t) {
        verifyDeliveryFrame(pixels, i, t, indices.length)
        if (!i) await new Promise(resolve => setTimeout(resolve, 40))
        indices.push(i)
      }
    })
    assert.deepEqual(displayed, [1, 2, 3, 4])
    assert.deepEqual(indices, [0, 1, 2, 3])
    assert.equal(count, 4)
  }
  const opts = {frames: 2, fps: 30}
  await assert.rejects(host.renderFrames(opts), /write or present/)
  await assert.rejects(host.renderFrames({...opts, write() { throw Error('disk full') }}), /disk full/)
  const controller = new AbortController()
  await assert.rejects(host.renderFrames({...opts, signal: controller.signal,
    present() { controller.abort() }, write() { assert.fail() }}), /abort/i)
  assert.equal(await host.renderFrames({...opts, write() {}}), 2)
  assert.equal(await host.renderFrames({...opts, present() {}}), 2)
  host.close()
})

test('the Node sequence example streams only the requested RGBA pictures', async () => {
  const host = await makeRuntime()
  const scene = join(root, 'examples/scene.js')
  host.load(await readFile(scene, 'utf8'), 320, 192)
  const expected = Buffer.concat([0, 1, 2].map(i => Buffer.from(host.frame(i / 30))))
  for (const mode of ['render', 'live']) {
    const bytes = execFileSync(process.execPath, [join(root, 'examples/render-node.mjs'), scene,
      '--frames', '3', '30', mode], {timeout: 15000})
    assert.deepEqual(bytes, expected)
  }
  host.close()
})

test('packaged procedural sources replay exact pure and Cairo frames under holds and seeks', async () => {
  const host = await makeRuntime({frameStatsLimit: proceduralTicks.length})
  const scene = join(root, 'examples/procedural.js')
  const source = await readFile(scene, 'utf8')
  try {
    host.load(source, 32, 16)
    let raster = false
    for (const [seconds, toggle] of proceduralTicks) {
      if (toggle) raster = !raster
      const input = toggle ? [{ type: 'click', x: 16, y: 8 }] : []
      assert.deepEqual(new Uint8Array(host.frame(seconds, input)), proceduralPixels(seconds, raster))
      assert.equal(host.frameStats().latest.counts.scene_calls, 1)
      assert.equal(host.frameStats().latest.counts.plugin_updates, 0)
    }
    assert.notDeepEqual(proceduralPixels(1.75, true), proceduralPixels(1.75, false))
    assert.notDeepEqual(proceduralPixels(1.75, true), proceduralPixels(1.875, true))
    assert.notDeepEqual(proceduralPixels(0.25, false), proceduralPixels(0, false))
  } finally { host.close() }

  for (const mode of ['render', 'live']) {
    const bytes = execFileSync(process.execPath, [join(root, 'examples/render-node.mjs'), scene,
      '--frames', '3', '4', mode], {timeout: 15000})
    assert.deepEqual(bytes, Buffer.concat([0, .25, .5].map(t => proceduralPixels(t, false, 320, 192))))
  }
})

test('frame counters separate held delivery, indexed writer and monitor-off copies', async () => {
  const host = await makeRuntime({ frameStatsLimit: 2 })
  const plain = await makeRuntime()
  host.load(deliveryScene, 8, 8)
  plain.load(deliveryScene, 8, 8)
  const started = host.frameStats()
  expectTraffic(started.totals, {})
  assert.deepEqual(started.frames, [])
  assert.equal(plain.frameStats(), null)
  assert.throws(() => host.frame(NaN), /finite scene time/)
  assert.equal(host.frameStats().observed_frames, 0)
  const frameCopy = { scene_calls: 1, wasm_output_copy_calls: 1, wasm_output_copy_bytes: 256 }
  const displayCopy = { display_copy_calls: 1, display_copy_bytes: 256,
    display_delivery_calls: 1, display_delivery_bytes: 256 }
  const writer = { writer_calls: 1, writer_bytes: 256 }
  const gate = Promise.withResolvers()
  const reached = Promise.withResolvers()
  const writes = []
  const sequence = host.renderFrames({ frames: 3, fps: 60,
    present(pixels, index, seconds) {
      verifyDeliveryFrame(pixels, index, seconds, writes.length)
      pixels.fill(0)
      if (index === 0) {
        reached.resolve()
        return gate.promise
      }
    },
    write(pixels, index, seconds) {
      verifyDeliveryFrame(pixels, index, seconds, writes.length)
      writes.push(pixels)
    } })
  let deadline
  let held
  try {
    await Promise.race([
      reached.promise,
      sequence.then(() => assert.fail('sequence finished without reaching the gate')),
      new Promise((_, reject) => {
        deadline = setTimeout(() => reject(Error('display never reached its hold gate')), 5000)
      })
    ])
    held = host.frameStats()
    assert.equal(held.observed_frames, 1)
    assert.deepEqual(held.frames, [])
    assert.deepEqual(writes, [])
    assert.deepEqual(held.pending.map(({ id, index, seconds }) => [id, index, seconds]), [[0, 0, 0]])
    expectTraffic(held.pending[0].counts, { ...frameCopy, ...displayCopy })
    expectTraffic(held.totals, { ...frameCopy, ...displayCopy })
    const snapshot = host.frameStats()
    snapshot.totals.scene_calls = 100
    assert.equal(host.frameStats().totals.scene_calls, 1)
  } finally {
    clearTimeout(deadline)
    gate.resolve()
    await sequence
  }
  const measured = host.frameStats()
  assert.deepEqual(measured.pending, [])
  assert.equal(measured.observed_frames, 3)
  assert.equal(measured.omitted_frames, 1)
  assert.equal(measured.overflow, false)
  assert.deepEqual(measured.frames.map(({ id, index, seconds, outcome }) => [id, index, seconds, outcome]),
    [[0, 0, 0, 'completed'], [1, 1, 1 / 60, 'completed']])
  assert.equal(measured.latest.id, 2)
  const perFrame = { ...frameCopy, ...displayCopy, ...writer }
  expectTraffic(measured.latest.counts, perFrame)
  expectTraffic(measured.totals, Object.fromEntries(Object.entries(perFrame).map(([key, count]) => [key, count * 3])))
  const plainWrites = []
  await plain.renderFrames({ frames: 3, fps: 60, write(pixels) { plainWrites.push(pixels) } })
  assert.deepEqual(writes, plainWrites)

  const observedOff = []
  await host.renderFrames({ frames: 3, fps: 60, write(pixels) { observedOff.push(pixels) } })
  assert.deepEqual(observedOff, plainWrites)
  assert.equal(host.frameStats().latest.id, 5)
  expectTraffic(host.frameStats().latest.counts, { ...frameCopy, ...writer })
  assert.equal(host.frameStats().totals.display_copy_calls, 3)
  assert.equal(host.frameStats().totals.wasm_output_copy_bytes, 6 * 256)
  assert.equal(host.frameStats().totals.writer_bytes, 6 * 256)
  const writerOnly = host.frameStats()
  const pointer = [{ type: 'click', x: 2, y: 1 }]
  assert.deepEqual(host.frame(0, pointer), plain.frame(0, pointer))
  expectTraffic(host.frameStats().latest.counts, { ...frameCopy, wasm_input_copy_calls: 1,
    wasm_input_copy_bytes: new TextEncoder().encode(JSON.stringify(pointer)).length })
  if (process.env.FREEJ_WASI_FRAME_STATS) {
    await writeFile(process.env.FREEJ_WASI_FRAME_STATS, JSON.stringify({
      started, held, dualOutput: measured, writerOnly, withPointer: host.frameStats()
    }, null, 2) + '\n')
  }
  host.close()
  plain.close()
})

test('frame counter arithmetic saturates without wrapping or confusing zero work', () => {
  const stats = createFrameStats(1, 'test')
  const first = stats.begin(null, 0)
  stats.payload(first, 'wasm_output_copy', Number.MAX_SAFE_INTEGER)
  stats.payload(first, 'wasm_output_copy', 1)
  stats.finish(first, 'completed')
  const second = stats.begin(null, 1)
  stats.finish(second, 'completed')
  const observed = stats.snapshot()
  assert.equal(observed.totals.wasm_output_copy_bytes, Number.MAX_SAFE_INTEGER)
  assert.equal(observed.totals.wasm_output_copy_calls, 2)
  assert.equal(observed.frames[0].overflow, true)
  assert.equal(observed.overflow, true)
  assert.equal(observed.latest.overflow, false)
  assert.equal(observed.omitted_frames, 1)
  expectTraffic(observed.latest.counts, {})
})
