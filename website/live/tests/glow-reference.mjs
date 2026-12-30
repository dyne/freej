import assert from 'node:assert/strict'
import { gaussianWeights } from './gaussian-reference.mjs'

export const glowDefaults = { radius: 4, threshold: 192, spread: 48, gain: 255, color: 0xffb05b }
export const glowFixtures = [
  { fixture: 'impulse', controls: { radius: 1 } },
  { fixture: 'impulse', controls: { radius: 8 } },
  { fixture: 'border', controls: {} },
  { fixture: 'border', controls: { radius: 8, spread: 0 } },
  { fixture: 'overlap', controls: { radius: 4, color: 0x49d7ff, gain: 173 } },
  { fixture: 'overlap', controls: { radius: 0 } },
  { fixture: 'overlap', controls: { gain: 0 } },
  { fixture: 'hidden', controls: {} }
]

export const glowFixtureScene = `
let rendered = 0;
function scene(frame) {
  const { fixture, controls, frameId } = frame.pointerEvents[0];
  if (++rendered !== frameId && frameId !== undefined) throw Error("glow evaluated twice");
  if (typeof __freejGlow !== "undefined") throw Error("raw glow hook escaped");
  let input;
  if (fixture === "hidden") input = frame.solid(0xff9aff00);
  else input = frame.vector(g => {
    g.clear(0);
    g.color(fixture === "border" ? 0xb08040ff : fixture === "overlap" ? 0xffffff80 : 0xffffffff);
    if (fixture === "border") g.fillRect(0, 0, 2, frame.height);
    else if (fixture === "overlap") g.fillRect(1, 1, 4, 4);
    else g.fillRect(frame.width / 2, frame.height / 2, 1, 1);
  });
  if (fixture === "overlap") input = frame.over(input, frame.vector(g => {
    g.clear(0); g.color(0x00ffff80); g.fillRect(3, 3, 4, 4);
  }));
  const result = frame.glow(input, controls);
  if (controls.gain === 0 && result !== input) throw Error("zero glow did not alias its input");
  return result;
}
`

export function over(under, over) {
  if (over[3] === 0) return under
  if (over[3] === 255 || under[3] === 0) return over
  const foreground = over[3] * 255
  const background = under[3] * (255 - over[3])
  const alpha = foreground + background
  return [...over.slice(0, 3).map((value, i) => Math.round((value * foreground + under[i] * background) / alpha)),
    Math.round(alpha / 255)]
}

export function glowFixturePixels(width, height, fixture) {
  const pixels = []
  for (let y = 0; y < height; ++y) {
    for (let x = 0; x < width; ++x) {
      let rgba = [0, 0, 0, 0]
      if (fixture === 'hidden') rgba = [255, 154, 255, 0]
      else if (fixture === 'border' && x < 2) rgba = [176, 128, 64, 255]
      else if (fixture === 'impulse' && x === width / 2 && y === height / 2) rgba = [255, 255, 255, 255]
      else if (fixture === 'overlap') {
        if (x >= 1 && x < 5 && y >= 1 && y < 5) rgba = [255, 255, 255, 128]
        if (x >= 3 && x < 7 && y >= 3 && y < 7) rgba = over(rgba, [0, 255, 255, 128])
      }
      pixels.push(...rgba)
    }
  }
  return Uint8Array.from(pixels)
}

export function glowPixels(source, width, height, controls, mutation) {
  const { radius, threshold, spread, gain, color } = { ...glowDefaults, ...controls }
  const tint = [color >> 16, (color >> 8) & 255, color & 255]
  let mask = Array.from({ length: width * height }, (_, i) => {
    const peak = Math.max(...source.subarray(i * 4, i * 4 + 3))
    const opacity = mutation === 'hidden' ? 255 : source[i * 4 + 3]
    if (peak >= threshold) return opacity
    return spread ? Math.round(opacity * Math.max(0, peak + spread - threshold) / spread) : 0
  })
  const weights = gaussianWeights(radius)
  const clamp = (pixel, extent) => Math.min(extent - 1, Math.max(0, pixel))
  for (const [dx, dy] of [[1, 0], [0, 1]]) {
    mask = mask.map((_, i) => {
      const x = i % width, y = Math.floor(i / width)
      let value = 0
      for (let d = -radius; d <= radius; ++d) {
        const sx = x + d * dx, sy = y + d * dy
        if (mutation === 'edge' && (sx < 0 || sx >= width || sy < 0 || sy >= height)) continue
        value += weights[Math.abs(d)] * mask[clamp(sy, height) * width + clamp(sx, width)]
      }
      return Math.round(value / 16384)
    })
  }
  return Uint8Array.from(mask.flatMap((coverage, i) => {
    const alpha = Math.round(coverage * gain / 255)
    const input = [...source.subarray(i * 4, i * 4 + 4)]
    return alpha === 0 ? input : over([...tint, alpha], input)
  }))
}

export function testNativeGlow(test, makeRuntime) {
  test('native glow matches independently composed mask, axes and colored halo', async () => {
    const runtime = await makeRuntime()
    try {
      runtime.load(glowFixtureScene, 16, 16)
      for (const { fixture, controls } of glowFixtures) {
        const input = glowFixturePixels(16, 16, fixture)
        const expected = glowPixels(input, 16, 16, controls)
        assert.deepEqual(new Uint8Array(runtime.frame(0, [{ fixture, controls }])), expected, fixture)
      }
    } finally { runtime.close() }
  })

  test('native glow rejects invalid radius, threshold, spread, gain and color', async () => {
    const runtime = await makeRuntime()
    try {
      runtime.load(`
function scene(frame, time) {
  const input = frame.source();
  const cases = [{radius:9}, {threshold:-1}, {spread:256}, {gain:0.5}, {color:0x1000000},
    {gain:"0"}, {threshold:Infinity}, {radius:-1, gain:0}, {gain:0, custom:true}];
  return frame.glow(input, time === cases.length ? {gain:0} : cases[time]);
}
`, 8, 8)
      for (let i = 0; i < 9; ++i) assert.throws(() => runtime.frame(i), /native glow/i, `case ${i}`)
      assert.equal(runtime.frame(9).length, 256)
    } finally { runtime.close() }
  })
}
