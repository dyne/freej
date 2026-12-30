import assert from 'node:assert/strict'

// Keep the direct cases in the same order as the native spatial driver.
const times = [0, 0.255999999, 0.256, 0.256, 0.257, 0.000999999, 0.001, 0]
const phases = [0, 255, 0, 0, 1, 0, 1, 0]
const values = [0, 0xffffffff, 0x00105a33, 0x3f123400]
export const generatorCases = [false, true].flatMap(solid =>
  values.flatMap(value => times.map((seconds, i) => ({ solid, value, seconds, phase: phases[i] }))))
export const generatorScene = `
function scene(frame) {
  const { solid, value } = frame.pointerEvents[0];
  return solid ? frame.solid(value) : frame.source(value);
}
`

export function generatorPixels({ solid, value, phase, width = 16, height = 16 }) {
  const channel = shift => Math.floor(value / 2 ** shift) % 256
  const pixels = new Uint8ClampedArray(width * height * 4)
  let at = 0
  for (let y = 0; y < height; ++y) {
    for (let x = 0; x < width; ++x) {
      pixels.set(solid
        ? [channel(24), channel(16), channel(8), channel(0)]
        : [(x + phase + channel(0)) % 256, (y + phase + channel(8)) % 256,
          (Math.floor(x / 8) + Math.floor(y / 8) + phase + channel(16)) % 2 * 255, channel(24)], at)
      at += 4
    }
  }
  return pixels
}

export const pluginSource = `
let sceneCalls = 0;
function scene(frame) {
  if (typeof __freejGenerate !== "undefined") throw Error("raw generation hook escaped");
  const { call, show } = frame.pointerEvents[0];
  if (++sceneCalls !== call) throw Error("scene evaluated twice");
  const color = frame.generator("builtin:onecol0r", {p1: [1, 0, 0]});
  const solid = frame.solid(0x407abc00);
  return show ? color : solid;
}
`

export function testNativeGenerator(test, makeRuntime) {
  test('native checker and solid preserve all bytes at wrap, hold, seek and restart', async () => {
    const runtime = await makeRuntime()
    try {
      runtime.load(generatorScene, 16, 16)
      for (const fixture of generatorCases) {
        const rgba = runtime.frame(fixture.seconds, [fixture])
        assert.deepEqual(rgba, generatorPixels(fixture), JSON.stringify(fixture))
      }
      const fixture = generatorCases[17]
      const expected = generatorPixels(fixture)
      assert.notDeepEqual(generatorPixels({ ...fixture, phase: 0 }), expected)
      assert.notDeepEqual(expected.reverse(), runtime.frame(fixture.seconds, [fixture]))
      const hidden = generatorCases.at(-1)
      assert.notDeepEqual(generatorPixels({ ...hidden, value: 0x3f1234ff }),
        runtime.frame(hidden.seconds, [hidden]), 'changing the alpha byte must be detected')
    } finally { runtime.close() }
  })

  test('native generator controls reject invalid values without changing frei0r dispatch', async () => {
    const runtime = await makeRuntime({ frameStatsLimit: 16 })
    try {
      runtime.load(pluginSource, 16, 16)
      for (let call = 1; call <= 3; ++call) {
        const show = call === 2
        const pixels = runtime.frame(0.256, [{call, show}])
        assert.deepEqual([...pixels.subarray(0, 4)], show ? [255, 0, 0, 255] : [64, 122, 188, 0])
        assert.equal(runtime.frameStats().latest.counts.plugin_updates, 1)
      }
      runtime.close()
      runtime.load(generatorScene, 16, 16)
      for (const value of [-1, 1.5, '2', 0x100000000, null]) {
        assert.throws(() => runtime.frame(0, [{value, solid: false}]), /unsigned 32-bit/)
        assert.throws(() => runtime.frame(0, [{value, solid: true}]), /unsigned 32-bit/)
      }
      assert.throws(() => runtime.frame(-0.1, [{value: 0, solid: false}]), /native source clock/)
      assert.throws(() => runtime.frame(1e10, [{value: 0, solid: false}]), /native source clock/)
      assert.deepEqual(runtime.frame(-0.1, [{value: 0, solid: true}]), new Uint8ClampedArray(1024))
    } finally { runtime.close() }
  })
}
