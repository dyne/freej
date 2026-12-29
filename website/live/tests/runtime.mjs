import { strict as assert } from 'node:assert'
import { execFileSync } from 'node:child_process'
import { readFile } from 'node:fs/promises'
import { join, resolve } from 'node:path'
import { WASI } from 'node:wasi'
import { pathToFileURL } from 'node:url'
import { test } from 'node:test'

const root = resolve(process.argv[2])
const { createSceneRuntime } = await import(pathToFileURL(join(root, 'scene-runtime.mjs')))
const module = await WebAssembly.compile(await readFile(join(root, 'freej-web.wasm')))
const makeRuntime = async () => createSceneRuntime(module, new WASI({ version: 'preview1', args: [], env: {} }))

const runtime = await makeRuntime()
const effects = runtime.effects()
assert.deepEqual(effects, JSON.parse(await readFile(join(root, 'effects.json'), 'utf8')))
assert.equal(effects.length, 172)
for (const kind of ['generator', 'filter', 'mixer2', 'mixer3'])
  assert(effects.some(effect => effect.kind === kind), kind)

runtime.load(`
function scene(frame, time) {
  const bg = frame.generator('onecol0r', { p1: [1, 0, 0] });
  const ink = frame.vector(g => {
    g.color(0x20b0a080);
    g.fillRect(0, 0, 8, 8);
  });
  const moving = time >= 1 ? frame.filter(bg, 'builtin:invert0r') : bg;
  return time >= 2 ? frame.mix('xfade0r', [bg, moving], {p1: 1}) : frame.over(moving, ink);
}
`, 16, 16)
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

test('render and live sequences publish every index once with independent display and recording', async () => {
  const host = await makeRuntime()
  host.load('function scene(frame,t){return frame.vector(g => g.clear((1 + Math.round(t*60))*256+255))}', 8, 8)
  for (const mode of ['render', 'live']) {
    const indices = [], displayed = []
    const count = await host.renderFrames({ mode, frames: 4, fps: 60,
      present(pixels, i) {
        assert.throws(() => host.frame(0), /already running/)
        displayed.push(pixels[2])
        pixels.fill(0)
      },
      async write(pixels, i, t) {
        assert.equal(t, i / 60)
        assert.equal(pixels[2], i + 1)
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
