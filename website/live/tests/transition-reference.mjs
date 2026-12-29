import { strict as assert } from 'node:assert'

const first = '0x246ca5ff'
const second = '0xcc3912ff'
const pixels = [[36, 108, 165, 0], [204, 57, 18, 0], [120, 83, 92, 0], [194, 60, 27, 0]]
const ink = `
  const full = value => frame.vector(g => {
    g.color(value); g.fillRect(0, 0, frame.width, frame.height);
  });
  const hidden = layer => frame.color("native:chroma-key", layer, { threshold: 1 });
  const a = hidden(full(${first}));
  const b = hidden(full(${second}));
`

export function testNativeTransition(test, makeRuntime) {
  const checkFrame = (runtime, seconds, expected, label) => {
    const bytes = runtime.frame(seconds)
    assert.equal(bytes.length, 16 * 8 * 4)
    assert.deepEqual([...bytes], Array.from({ length: 16 * 8 }, () => pixels[expected]).flat(), label)
  }

  test('native transition uses the supplied clock for clamps, holds and seeks', async () => {
    const runtime = await makeRuntime()
    try {
      runtime.load(`
function scene(frame) {
  if (typeof __freejTransition !== "undefined") throw Error("raw transition hook escaped");
${ink}
  return frame.transition("native:crossfade", a, b, {start: 101e-9, duration: 16e-9});
}
`, 16, 8)
      for (const [tick, expected] of [[100, 0], [101, 0], [109, 2], [116, 3], [117, 1],
        [118, 1], [109, 2], [109, 2], [101, 0]])
        checkFrame(runtime, tick / 1e9, expected, `supplied tick ${tick}`)
    } finally { runtime.close() }
  })

  test('native transition floors progress after rounding browser seconds to a nanosecond', async () => {
    const runtime = await makeRuntime()
    try {
      runtime.load(`
function scene(frame, time) {
${ink}
  const matte = full(0x808080ff);
  const duration = time < 18e-9 ? 18e-9 : 65537e-9;
  return frame.transition("native:luma-matte", a, b, {duration, matte});
}
`, 16, 8)
      for (const [seconds, expected] of [[8e-9, 0], [8.49e-9, 0], [8.5e-9, 1],
        [9e-9, 1], [17e-9, 1], [32768e-9, 0], [32769e-9, 1], [65537e-9, 1], [0, 0]])
        checkFrame(runtime, seconds, expected, `halfway luma threshold at ${seconds}s`)
    } finally { runtime.close() }
  })

  test('native transition handles reversed sources, explicit long origins and default timing', async () => {
    const runtime = await makeRuntime()
    try {
      runtime.load(`
function scene(frame, time) {
${ink}
  if (time < 10) return frame.transition("native:crossfade", b, a);
  return frame.transition("native:crossfade", a, b, {start: 4294967296, duration: 2});
}
`, 16, 8)
      for (const [seconds, expected] of [[0, 1], [0.5, 2], [1, 0],
        [4294967295, 0], [4294967296, 0], [4294967297, 2], [4294967298, 1], [9e9, 1]])
        checkFrame(runtime, seconds, expected, `transition at ${seconds}s`)
    } finally { runtime.close() }
  })

  test('native transitions validate controls and all layer handles before publishing', async () => {
    const runtime = await makeRuntime()
    const invalid = [
      ['"crossfade", a, b', /unsupported native transition operation/],
      ['"native:crossfade\\0extra", a, b', /unsupported native transition operation/],
      ['"native:crossfade", 1, b', /current frame/],
      ['"native:crossfade", a, previous', /current frame/],
      ['"native:luma-matte", a, b', /wrong number of input layers/],
      ['"native:luma-matte", a, b, {matte: {}}', /current frame/],
      ['"native:crossfade", a, b, {matte: a}', /wrong number of input layers/],
      ['"native:crossfade", a, b, {duration: 0}', /invalid native transition clock/],
      ['"native:crossfade", a, b, {duration: 0.49e-9}', /invalid native transition clock/],
      ['"native:crossfade", a, b, {duration: Infinity}', /invalid native transition clock/],
      ['"native:crossfade", a, b, {start: NaN}', /invalid native transition clock/],
      ['"native:crossfade", a, b, {start: -1}', /invalid native transition clock/],
      ['"native:crossfade", a, b, {start: 9223372036.854776}', /invalid native transition clock/],
      ['"native:crossfade", a, b, {start: "0"}', /invalid native transition clock/],
      ['"native:crossfade", a, b, {seconds: 1}', /invalid native transition controls/],
      ['"native:crossfade", a, b, []', /expected native transition controls/],
      ['"native:crossfade", a, b', /invalid native transition clock/, -1],
      ['"native:crossfade", a, b', /invalid native transition clock/, 1e10]
    ]
    try {
      runtime.load(`
let previous;
function scene(frame, time) {
${ink}
  switch (time) {
    case 0: previous = b; return frame.transition("native:crossfade", a, b);
${invalid.map(([args, , tick], i) => `    case ${tick ?? i + 1}: return frame.transition(${args});`).join('\n')}
    default: return frame.transition("native:crossfade", a, b);
  }
}
`, 16, 8)
      const retained = runtime.frame(0)
      for (const [i, [, error, tick]] of invalid.entries())
        assert.throws(() => runtime.frame(tick ?? i + 1), error)
      checkFrame(runtime, 0, 0, 'recovered after rejected frames')
      assert.deepEqual(runtime.frame(0), retained)
    } finally { runtime.close() }
  })

  test('native transition follows indexed seconds and dense WASI layouts', async () => {
    const runtime = await makeRuntime()
    const source = `
function scene(frame) {
${ink}
  return frame.transition("native:crossfade", a, b);
}
`
    try {
      assert.throws(() => runtime.load(source, 17, 7), /multiples of 8/)
      runtime.load(source, 16, 8)
      for (const mode of ['live', 'render']) {
        const samples = []
        await runtime.renderFrames({ frames: 3, fps: 2, mode, write(bytes, index, seconds) {
          samples.push([index, seconds, [...bytes.slice(0, 4)]])
        } })
        assert.deepEqual(samples, [[0, 0, pixels[0]], [1, 0.5, pixels[2]], [2, 1, pixels[1]]])
      }
    } finally { runtime.close() }
  })
}
