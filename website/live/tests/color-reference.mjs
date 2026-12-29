import { strict as assert } from 'node:assert'

const swatches = [
  [51, 102, 153, 85], [54, 102, 153, 85], [60, 102, 153, 85], [204, 45, 9, 85],
  [99, 66, 33, 0], [0, 255, 0, 255], [3, 6, 252, 255], [255, 255, 255, 255]
]

const cases = [
  ['brightness neutral', '"native:brightness"', '{}'],
  ['brightness minimum', '"native:brightness"', '{amount: -1}'],
  ['brightness maximum', '"native:brightness"', '{amount: 1}'],
  ['brightness negative rounding', '"native:brightness"', '{amount: -0.5}'],
  ['contrast neutral', '"native:contrast"', '{}'],
  ['contrast minimum', '"native:contrast"', '{amount: 0}'],
  ['contrast maximum', '"native:contrast"', '{amount: 2}'],
  ['saturation neutral', '"native:saturation"', '{}'],
  ['saturation minimum', '"native:saturation"', '{amount: 0}'],
  ['saturation maximum', '"native:saturation"', '{amount: 2}'],
  ['chroma key default', '"native:chroma-key"', '{}'],
  ['chroma key hard edge', '"native:chroma-key"', '{key: [51/255, 102/255, 153/255], threshold: 3/255}'],
  ['chroma key soft edge', '"native:chroma-key"', '{key: [51/255, 102/255, 153/255], threshold: 3/255, softness: 10/255}'],
  ['chroma key maximum threshold', '"native:chroma-key"', '{threshold: 1, softness: 1}']
]

// Fixed straight-RGBA expectations include retained hidden RGB and a partially
// transparent key edge. Each row repeats so a whole frame can be compared.
const expectedRows = [
  swatches,
  swatches.map(([, , , a]) => [0, 0, 0, a]),
  swatches.map(([, , , a]) => [255, 255, 255, a]),
  [[0, 0, 26, 85], [0, 0, 26, 85], [0, 0, 26, 85], [77, 0, 0, 85],
    [0, 0, 0, 0], [0, 128, 0, 255], [0, 0, 125, 255], [128, 128, 128, 255]],
  swatches,
  swatches.map(([, , , a]) => [128, 128, 128, a]),
  [[0, 76, 178, 85], [0, 76, 178, 85], [0, 76, 178, 85], [255, 0, 0, 85],
    [70, 4, 0, 0], [0, 255, 0, 255], [0, 0, 255, 255], [255, 255, 255, 255]],
  swatches,
  [92, 93, 95, 89, 72, 149, 33, 255].map((luma, i) => [luma, luma, luma, swatches[i][3]]),
  [[10, 112, 214, 85], [15, 111, 213, 85], [25, 109, 211, 85], [255, 1, 0, 85],
    [126, 60, 0, 0], [0, 255, 0, 255], [0, 0, 255, 255], [255, 255, 255, 255]],
  swatches.map(([r, g, b, a], i) => [r, g, b, i === 5 ? 0 : a]),
  swatches.map(([r, g, b, a], i) => [r, g, b, i < 2 ? 0 : a]),
  swatches.map(([r, g, b, a], i) => [r, g, b, i < 2 ? 0 : i === 2 ? 51 : a]),
  swatches.map(([r, g, b]) => [r, g, b, 0])
]

const sourceLayers = `
  const a = frame.vector(g => {
    const swatches = ${JSON.stringify(swatches)};
    for (let x = 0; x < swatches.length; ++x) {
      const [r, g0, b, a] = swatches[x];
      g.color(((r << 24) | (g0 << 16) | (b << 8) | (x === 4 ? 85 : a)) >>> 0);
      g.fillRect(x, 0, 1, 8);
    }
  });
  const mask = frame.vector(g => { g.color(0x00000055); g.fillRect(4, 0, 1, 8); });
  const input = frame.blend("subtract", a, mask);
`

export const colorCases = cases.map(([name], index) => ({
  name,
  status: index,
  expected: Uint8Array.from(Array.from({ length: 8 }, () => expectedRows[index].flat()).flat())
}))

export const colorSource = `
function scene(frame, seconds) {
${sourceLayers}
  if (typeof __freejColor !== "undefined") throw Error("raw color hook escaped");
  switch (seconds) {
${cases.map(([, mode, controls], i) => `    case ${i}: return frame.color(${mode}, input, ${controls});`).join('\n')}
    default: return input;
  }
}
`

export function verifyColorExample(bytes) {
  const pixel = (x, y) => Array.from(bytes.slice((y * 320 + x) * 4, (y * 320 + x + 1) * 4))
  assert.equal(bytes.length, 320 * 192 * 4)
  assert.deepEqual(pixel(4, 4), [25, 41, 64, 255])
  assert.deepEqual(pixel(4, 160), [48, 75, 101, 255])
  assert.deepEqual(pixel(160, 96), [255, 100, 47, 255])
}

const invalid = [
  ['unknown or unqualified ID', '"brightness"', '{}', /unsupported native color operation/],
  ['unsupported operation arity', '"native:crossfade"', '{}', /unsupported native color operation/],
  ['embedded NUL in ID', '"native:brightness\\0extra"', '{}', /unsupported native color operation/],
  ['wrong option for color correction', '"native:brightness"', '{threshold: 0}', /invalid native color controls/],
  ['NaN', '"native:brightness"', '{amount: NaN}', /invalid native color controls/],
  ['infinity', '"native:saturation"', '{amount: Infinity}', /invalid native color controls/],
  ['amount outside range', '"native:contrast"', '{amount: 2.01}', /invalid native color controls/],
  ['numeric string', '"native:brightness"', '{amount: "0"}', /invalid native color controls/],
  ['null controls', '"native:brightness"', 'null', /expected native color controls/],
  ['array controls', '"native:brightness"', '[]', /expected native color controls/],
  ['chroma key shape', '"native:chroma-key"', '{key: [0, 1]}', /invalid native color controls/],
  ['chroma key NaN', '"native:chroma-key"', '{key: [NaN, 1, 0]}', /invalid native color controls/],
  ['chroma key range', '"native:chroma-key"', '{key: [0, 1, -0.01]}', /invalid native color controls/],
  ['negative threshold', '"native:chroma-key"', '{threshold: -0.01}', /invalid native color controls/],
  ['softness range', '"native:chroma-key"', '{softness: 1.01}', /invalid native color controls/],
  ['embedded NUL in option', '"native:brightness"', '{"amount\\0extra": 0}', /invalid native color controls/]
]

export function testNativeColor(test, makeRuntime, loadExample) {
  test('native color matches exact CPU swatches', async () => {
    const runtime = await makeRuntime()
    try {
      runtime.load(colorSource, 8, 8)
      for (const { name, status, expected } of colorCases)
        assert.deepEqual(new Uint8Array(runtime.frame(status)), expected, name)
    } finally { runtime.close() }
  })

  test('native color validates controls and current-frame handles', async () => {
    const runtime = await makeRuntime()
    try {
      runtime.load(`
let previous;
let defaults = Object.create(null);
function scene(frame, seconds) {
  const input = frame.vector(g => { g.color(0x336699ff); g.fillRect(0, 0, 8, 8); });
  if (seconds === 0) { previous = input; return frame.color("native:brightness", input, defaults); }
  if (seconds === 1) return frame.color("native:brightness", previous);
  if (seconds === 2) return frame.color("native:contrast", 1);
  if (seconds === 3) {
    for (let i = 0; i < 15; ++i) frame.color("native:brightness", input);
    return frame.color("native:brightness", input);
  }
  switch (seconds) {
${invalid.map(([, mode, controls], i) => `    case ${i + 4}: return frame.color(${mode}, input, ${controls});`).join('\n')}
  }
}
`, 8, 8)
      const reference = runtime.frame(0)
      for (const time of [1, 2]) assert.throws(() => runtime.frame(time), /current frame/)
      assert.throws(() => runtime.frame(3), /too many layers and effects/)
      invalid.forEach(([name, , , error], i) => assert.throws(() => runtime.frame(i + 4), error, name))
      assert.deepEqual(runtime.frame(0), reference)
    } finally { runtime.close() }
  })

  test('frei0r lookup and input order survive similarly named native color modes', async () => {
    const runtime = await makeRuntime()
    try {
      runtime.load(`
function scene(frame, time) {
  const a = frame.vector(g => { g.color(0x336699ff); g.fillRect(0, 0, 8, 8); });
  const b = frame.vector(g => { g.color(0x07d04aff); g.fillRect(0, 0, 8, 8); });
  if (time === 0) return frame.filter(a, "brightness", { p1: 0 });
  if (time === 1) return frame.filter(a, "builtin:brightness", { p1: 0 });
  if (time === 2) return frame.mix("saturation", [a, b]);
  if (time === 3) return frame.color("native:brightness", a);
  return frame.filter(a, "native:brightness");
}
`, 8, 8)
      const rows = [[0, 0, 0, 255], [0, 0, 0, 255], [5, 79, 153, 255], [51, 102, 153, 255]]
      rows.forEach((rgba, time) => assert.deepEqual([...runtime.frame(time)], Array.from({ length: 64 }, () => rgba).flat()))
      assert.throws(() => runtime.frame(4), /unknown frei0r effect/)
    } finally { runtime.close() }
  })

  test('packaged native color and key scene renders without a DOM', async () => {
    const runtime = await makeRuntime()
    try {
      runtime.load(await loadExample(), 320, 192)
      const pixels = runtime.frame(0)
      verifyColorExample(pixels)
      const unkeyed = runtime.frame(0, [{ type: 'click', x: 160, y: 96 }])
      assert.deepEqual(Array.from(unkeyed.slice(0, 4)), [0, 255, 0, 255])
      assert.deepEqual(runtime.frame(0, [{ type: 'click', x: 160, y: 96 }]), pixels)
    } finally { runtime.close() }
  })
}
