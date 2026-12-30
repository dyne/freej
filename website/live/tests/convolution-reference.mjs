import assert from 'node:assert/strict'

const identity = [0, 0, 0, 0, 256, 0, 0, 0, 0]
export const kernels = [
  { name: 'identity', weights: identity, bias: 0 },
  { name: 'sharpen', weights: [0, -256, 0, -256, 1280, -256, 0, -256, 0], bias: 0, preset: 'sharpen' },
  { name: 'edge', weights: [-256, -256, -256, -256, 2048, -256, -256, -256, -256], bias: 0, preset: 'edge' },
  { name: 'asymmetric', weights: [-105, 261, 0, 142, -185, 0, 73, 99, -13], bias: -1093 },
  { name: 'half', weights: identity.map(value => value / 2), bias: 128 },
  { name: 'negative', weights: identity.map(value => -value), bias: -128 },
  { name: 'upper-bound', weights: [32767, 0, 0, 0, 0, 0, 0, 0, 0], bias: 2139127934 },
  { name: 'lower-bound', weights: [-32768, 0, 0, 0, 0, 0, 0, 0, 0], bias: -2139127679 }
]

export const convolutionScene = `
let rendered = 0;
function scene(frame) {
  const { fixture, kernel, frameId } = frame.pointerEvents[0];
  if (++rendered !== frameId && frameId !== undefined) throw Error("convolution evaluation repeated");
  if (typeof __freejConvolve !== "undefined") throw Error("raw convolution hook escaped");
  const input = fixture === "noise" ? frame.vector(g => {
    g.clear(0);
    for (let y = 0; y < frame.height; ++y) {
      for (let x = 0; x < frame.width; ++x) {
        const r = (x * 71 + y * 13) & 255, b = (x * 43 + y * 19) & 255, green = (x * 17 + y * 97) & 255;
        g.color((r * 0x1000000 + green * 0x10000 + b * 256 + 255) >>> 0);
        g.fillRect(x, y, 1, 1);
      }
    }
  }) : frame.source(fixture === "hidden" ? 0x00105a33 : 0x7f105a33);
  return frame.convolve(input, kernel.preset ?? { weights: kernel.weights, bias: kernel.bias });
}
`

export const convolutionFixtures = ['noise', 'checker', 'hidden'].flatMap(fixture =>
  kernels.map(kernel => ({ fixture, kernel })))

export function convolutionPixels(width, height, { fixture, kernel }, control = '') {
  function pixel(x, y) {
    return fixture === 'noise'
      ? [(x * 71 + y * 13) & 255, (x * 17 + y * 97) & 255, (x * 43 + y * 19) & 255, 255]
      : [(x + 51) & 255, (y + 90) & 255, (((x >> 3) + (y >> 3)) % 2) * 255, fixture === 'hidden' ? 0 : 127]
  }
  const limit = (number, range) => Math.min(range - 1, Math.max(0, number))
  const output = new Uint8Array(width * height * 4)
  for (let y = 0; y < height; ++y) {
    for (let x = 0; x < width; ++x) {
      const offset = (y * width + x) * 4
      const taps = kernel.weights.map((_, i) => pixel(
        limit(x + i % 3 - 1, width), limit(y + Math.floor(i / 3) - 1, height)))
      for (let c = 0; c < 3; ++c) {
        const total = kernel.weights.reduce((sum, weight, i) =>
          sum + weight * taps[control === 'reversed' ? 8 - i : i][c], kernel.bias)
        const rounded = control === 'truncate' ? Math.trunc(total / 256) : Math.floor(total / 256 + 0.5)
        output[offset + c] = limit(rounded, 256)
      }
      output[offset + 3] = pixel(x, y)[3]
    }
  }
  return output
}

export function testNativeConvolution(test, makeRuntime) {
  test('native convolution matches bounded signed kernels on three input patterns', async () => {
    const runtime = await makeRuntime()
    try {
      runtime.load(convolutionScene, 8, 24)
      for (const fixture of convolutionFixtures)
        assert.deepEqual(new Uint8Array(runtime.frame(0, [fixture])), convolutionPixels(8, 24, fixture),
          `${fixture.fixture} ${fixture.kernel.name}`)
    } finally { runtime.close() }
  })

  test('native convolution rejects unsafe controls before narrowing', async () => {
    const runtime = await makeRuntime()
    try {
      runtime.load(`
function scene(frame, time) {
  const id = frame.source();
  const weights = [0,0,0,0,256,0,0,0,0];
  const cases = [
    { weights, bias: 2147483647 }, { weights, bias: -2147483648 },
    { weights, bias: 4294967296 }, { weights, bias: 0.5 },
    { weights: weights.slice(1) }, { weights: [65536,0,0,0,0,0,0,0,0] },
    { weights: [-32769,0,0,0,0,0,0,0,0] }, { weights: ["1",0,0,0,0,0,0,0,0] },
    "unknown", "sharpen\\0", { weights, arbitrary: true }
  ];
  return frame.convolve(id, time === cases.length ? "sharpen" : cases[time]);
}
`, 8, 8)
      for (let i = 0; i < 11; ++i) assert.throws(() => runtime.frame(i), /convolution/i, `case ${i}`)
      assert.equal(runtime.frame(11).length, 256)
    } finally { runtime.close() }
  })
}
