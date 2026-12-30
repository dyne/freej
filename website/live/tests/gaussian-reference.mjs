import assert from 'node:assert/strict'

export const gaussianScene = `
let rendered = 0;
function scene(frame) {
  const { radius, fixture, frameId } = frame.pointerEvents[0];
  if (++rendered !== frameId && frameId !== undefined) throw Error("Gaussian evaluation repeated");
  if (typeof __freejBlur !== "undefined") throw Error("raw Gaussian hook escaped");
  let input;
  if (fixture === "checker") input = frame.source(0x00105a33);
  else input = frame.vector(g => {
    g.clear(0);
    g.color(0xf00f81ff);
    g.fillRect(fixture === "corner" ? 0 : frame.width / 2,
      fixture === "corner" ? 0 : frame.height / 2, 1, 1);
  });
  return frame.blur(input, radius);
}
`

export function gaussianFixtures() {
  return ['checker', 'corner', 'impulse'].flatMap(fixture =>
    Array.from({ length: 9 }, (_, radius) => ({ fixture, radius })))
}

export function gaussianWeights(radius) {
  const sigma = Math.max(radius / 2, 0.5)
  const weights = Array.from({ length: 9 }, (_, d) =>
    d <= radius ? Math.exp(-(d ** 2) / (2 * sigma ** 2)) : 0)
  const sum = values => values.reduce((total, value, i) => total + (i ? 2 * value : value), 0)
  const scale = 16384 / sum(weights)
  const rounded = weights.map(weight => Math.round(scale * weight))
  rounded[0] += 16384 - sum(rounded)
  return rounded
}

export function gaussianPixels(width, height, { fixture, radius }, deferRounding = false) {
  const bytes = new Uint8Array(width * height * 4)
  for (let y = 0; y < height; ++y) {
    for (let x = 0; x < width; ++x) {
      if (fixture === 'checker') {
        bytes.set([(x + 0x33) % 256, (y + 0x5a) % 256, ((x >> 3) + (y >> 3)) % 2 * 255, 0],
          (y * width + x) * 4)
      } else if (x === (fixture === 'corner' ? 0 : width / 2) &&
                 y === (fixture === 'corner' ? 0 : height / 2)) {
        bytes.set([240, 15, 129, 255], (y * width + x) * 4)
      }
    }
  }
  const scale = 16384
  const weights = gaussianWeights(radius)
  const clamp = (value, limit) => Math.min(limit - 1, Math.max(0, value))
  function axis(input, vertical) {
    const output = new Float64Array(input.length)
    for (let y = 0; y < height; ++y) {
      for (let x = 0; x < width; ++x) {
        for (let channel = 0; channel < 4; ++channel) {
          let sum = 0
          for (let d = -radius; d <= radius; ++d) {
            const sx = vertical ? x : clamp(x + d, width)
            const sy = vertical ? clamp(y + d, height) : y
            sum += input[(sy * width + sx) * 4 + channel] * weights[Math.abs(d)]
          }
          const value = sum / scale
          output[(y * width + x) * 4 + channel] = deferRounding && !vertical ? value : Math.round(value)
        }
      }
    }
    return output
  }
  return Uint8Array.from(axis(axis(bytes, false), true))
}

export function testNativeGaussian(test, makeRuntime) {
  test('native Gaussian matches both independently rounded axes', async () => {
    let distinguishesRounding = false
    for (const [width, height] of [[8, 8], [24, 8], [8, 24]]) {
      const runtime = await makeRuntime()
      try {
        runtime.load(gaussianScene, width, height)
        for (const fixture of gaussianFixtures()) {
          const expected = gaussianPixels(width, height, fixture)
          const deferred = gaussianPixels(width, height, fixture, true)
          distinguishesRounding ||= expected.some((value, i) => value !== deferred[i])
          const frame = runtime.frame(0, [fixture])
          assert.deepEqual(new Uint8Array(frame), expected,
            `${width}x${height} ${fixture.fixture} radius ${fixture.radius}`)
        }
      } finally { runtime.close() }
    }
    assert.ok(distinguishesRounding)
  })

  test('native Gaussian aliases zero and rejects invalid radii and stale layers', async () => {
    const runtime = await makeRuntime()
    try {
      runtime.load(`
let former;
function scene(frame, time) {
  const input = frame.solid(0x1069eb00);
  if (time === 1) return frame.blur(input, 9);
  if (time === 2) return frame.blur(former, 1);
  if (time === 3) return frame.blur(input, 1.5);
  if (time === 4) return frame.blur(input, "1");
  former = input;
  for (let i = 0; i < 16; ++i) frame.blur(input, 0);
  return frame.blur(input);
}
`, 8, 8)
      assert.deepEqual(Array.from(runtime.frame(0).subarray(0, 4)), [16, 105, 235, 0])
      assert.throws(() => runtime.frame(1), /Gaussian radius/)
      assert.throws(() => runtime.frame(2), /current frame/)
      assert.throws(() => runtime.frame(3), /Gaussian radius/)
      assert.throws(() => runtime.frame(4), /Gaussian radius/)
      assert.deepEqual(Array.from(runtime.frame(5).subarray(0, 4)), [16, 105, 235, 0])
    } finally { runtime.close() }
  })
}
