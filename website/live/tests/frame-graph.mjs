import assert from 'node:assert/strict'
import { readFile } from 'node:fs/promises'
import { join } from 'node:path'
import test from 'node:test'
import { pathToFileURL } from 'node:url'
import { WASI } from 'node:wasi'
import { frameGraph } from '../frame-graph.mjs'
import { createSceneRuntime } from '../scene-runtime.mjs'
import { gaussianPixels, gaussianWeights } from './gaussian-reference.mjs'
import { convolutionPixels, kernels } from './convolution-reference.mjs'
import { glowDefaults, glowFixturePixels, glowPixels } from './glow-reference.mjs'

const module = await WebAssembly.compile(await readFile(process.env.FREEJ_TEST_WASM))
const size = 8
const firstPixel = pixels => Array.from(pixels.subarray(0, 4))

test('audited invert0r and Sobel substitute only in a recorded graph', async () => {
  for (const [provider, mode] of [['invert0r', 0], ['sobel', 1]]) {
    const source = `
function scene(frame, time) {
  return frame.filter(frame.source(time > 1 ? 0x40102030 : 0x00102030), "${provider}");
}`
    const eager = await open(source)
    const recorded = await open(source)
    const disabled = await open(source, module,
      (engine, host) => createSceneRuntime(engine, host, { substituteAuditedEffects: false }))
    try {
      for (const seconds of [0, 0, 0.125, 2]) {
        const expected = eager.frame(seconds)
        frameGraph.get(recorded)(seconds, [], (graph, _bgra, pixels) => {
          assert.deepEqual(graph.nodes[1], { kind: 'audited-filter', source: 1, mode })
          assert.deepEqual(pixels(), expected)
          assert.deepEqual(pixels(), expected)
        })
        frameGraph.get(disabled)(seconds, [], (graph, _bgra, pixels) => {
          assert.equal(graph.nodes[1].kind, 'source')
          assert.deepEqual(pixels(), expected)
        })
      }
    } finally { eager.close(); recorded.close(); disabled.close() }
  }
})

for (const provider of ['invert0r', 'sobel']) {
  test(`reentrant ${provider} preserves eager filter inputs and recovery`, async () => {
    const source = `
let calls = 0;
function scene(frame, time) {
  const red = frame.vector(g => g.clear(0xff0000ff));
  const blue = frame.vector(g => g.clear(0x0000ffff));
  const key = [0.6, 0.2, 0.3];
  Object.defineProperty(key, 0, { get() {
    if (calls++ !== time) throw Error("repeated or missing control getter");
    frame.filter(blue, "${provider}");
    return 0.6;
  } });
  const keyed = frame.filter(red, "bluescreen0r", { p1: key });
  return frame.over(keyed, frame.filter(keyed, "${provider}"), 0);
}`
    const eager = await open(source)
    const recorded = await open(source, module,
      (engine, host) => createSceneRuntime(engine, host, { frameStatsLimit: 2 }))
    try {
      for (const time of [0, 1]) {
        const expected = eager.frame(time)
        // The nested update historically restages the outer filter's input.
        assert.deepEqual(firstPixel(expected), [0, 0, 255, 255])
        let kinds
        const recover = frameGraph.get(recorded)(time, [], graph => {
          kinds = graph.nodes.map(node => node.kind)
        })
        assert.deepEqual(recover(), expected)
        assert.deepEqual(kinds, ['source', 'source', 'source', 'source', 'audited-filter', 'over'])
        assert.equal(recorded.frameStats().latest.counts.plugin_updates, 2)
      }
    } finally { eager.close(); recorded.close() }
  })
}

const temporal = `
let evaluations = 0, order = [];
function scene(frame, seconds) {
  const second = seconds > 0;
  if (++evaluations !== (second ? 2 : 1)) throw Error("duplicate evaluation");
  if (frame.pointerEvents.length !== Number(second)) throw Error("incorrect pointer delivery");
  order.push(seconds);
  const a = frame.vector(g => {
    order.push("first");
    g.clear(second ? 0x00ff00ff : 0xff0000ff);
  });
  const b = frame.vector(g => {
    order.push("second");
    g.color(second ? 0xffff00ff : 0x0000ffff);
    g.fillRect(4, 0, 4, 8);
  });
  const prefilter = frame.over(a, b, 0.5);
  const first = frame.filter(prefilter, 'delay0r', { get p1() { order.push("controls 1"); return 1; } });
  const other = frame.filter(b, 'delay0r', { get p1() { order.push("controls 2"); return 1; } });
  const expected = [0, "first", "second", "controls 1", "controls 2"];
  if (second) expected.push(0.25, "first", "second", "controls 1", "controls 2");
  if (JSON.stringify(order) !== JSON.stringify(expected)) throw Error("incorrect callback order");
  return second ? frame.over(first, other) : frame.over(a, a, 0.499999999);
}
`
const ticks = [[0, []], [0.25, [{ type: 'click', x: 2, y: 1 }]]]

async function open(source, engine = module, factory = createSceneRuntime, host) {
  const runtime = await factory(engine, host)
  runtime.load(source, size, size)
  return runtime
}

test('recorded bridge preserves eager ordered stateful calls and exact CPU frames', async () => {
  const eager = await open(temporal)
  const recorded = await open(temporal)
  const prior = process.env.FREEJ_TEST_PREVIOUS_PACKAGE
  let baseline
  if (prior) {
    const api = await import(pathToFileURL(join(prior, 'scene-runtime.mjs')))
    const reference = await WebAssembly.compile(await readFile(join(prior, 'freej-web.wasm')))
    baseline = await open(temporal, reference, api.createSceneRuntime,
      new WASI({ version: 'preview1', args: [], env: {} }))
  }
  try {
    const result = []
    for (const [seconds, pointer] of ticks) {
      const expected = eager.frame(seconds, pointer)
      if (baseline) assert.deepEqual(expected, baseline.frame(seconds, pointer))
      frameGraph.get(recorded)(seconds, pointer, (graph, bgra, pixels) => {
        assert.deepEqual([graph.width, graph.height, graph.nodes.length, graph.output], [8, 8, 6, 6])
        assert.deepEqual(graph.nodes.slice(0, 5).map(node => node.kind), Array(5).fill('source'))
        assert.deepEqual(graph.nodes[5], seconds
          ? { kind: 'over', background: 4, foreground: 5, opacity: 1 }
          : { kind: 'over', background: 1, foreground: 1, opacity: 0.499999999 })
        assert.deepEqual(firstPixel(bgra(3)), seconds ? [0, 255, 0, 255] : [0, 0, 255, 255])
        assert.throws(() => bgra(6), /Expected a CPU source/)
        assert.deepEqual(pixels(), expected)
        assert.deepEqual(pixels(), expected)
        result.push(Array.from(expected.subarray(4 * 4, 5 * 4)))
      })
    }
    // Both delay instances must retain the inputs of their unused first tick.
    // The branch at x=4 distinguishes the two effect slots.
    assert.deepEqual(result, [[255, 0, 0, 255], [0, 0, 255, 255]])
  } finally { eager.close(); recorded.close(); baseline?.close() }
})

test('eliding unused delay updates changes the next tick despite unchanged getters', async () => {
  const elided = temporal
    .replace("const first = frame.filter(prefilter, 'delay0r', { get p1() { order.push(\"controls 1\"); return 1; } });",
      'const first = second ? frame.filter(prefilter, "delay0r", { get p1() { order.push("controls 1"); return 1; } }) : order.push("controls 1");')
    .replace("const other = frame.filter(b, 'delay0r', { get p1() { order.push(\"controls 2\"); return 1; } });",
      'const other = second ? frame.filter(b, "delay0r", { get p1() { order.push("controls 2"); return 1; } }) : order.push("controls 2");')
  const runtime = await open(elided)
  try {
    assert.deepEqual(firstPixel(runtime.frame(...ticks[0])), [255, 0, 0, 255])
    assert.deepEqual(firstPixel(runtime.frame(...ticks[1])), [0, 255, 0, 255])
  } finally { runtime.close() }
})

test('two reads of a mutated SVG pin distinct source revisions with shared graph operands', async () => {
  const runtime = await open(`
const svg = new SvgAsset('<svg xmlns="http://www.w3.org/2000/svg" width="8" height="8"><rect id="rect" width="8" height="8" fill="red"/></svg>');
function scene(frame) {
  const rect = svg.byId("rect");
  rect.setFill("#ff0000");
  const before = frame.svg(svg);
  rect.setFill("#0000ff");
  const after = frame.svg(svg);
  const branch = frame.over(before, after, 0.5);
  return frame.over(branch, before, 0);
}
`)
  try {
    frameGraph.get(runtime)(0, [], (graph, bgra, pixels) => {
      assert.equal(graph.output, 4)
      assert.deepEqual(graph.nodes.slice(2), [
        { kind: 'over', background: 1, foreground: 2, opacity: 0.5 },
        { kind: 'over', background: 3, foreground: 1, opacity: 0 }
      ])
      assert.deepEqual(firstPixel(bgra(1)), [0, 0, 255, 255])
      assert.deepEqual(firstPixel(bgra(2)), [255, 0, 0, 255])
      assert.deepEqual(firstPixel(pixels()), [127, 0, 128, 255])
      assert.deepEqual(firstPixel(bgra(1)), [0, 0, 255, 255])
    })
  } finally { runtime.close() }
})

test('invalid handles, arity, opacity, controls, user throws and node limits fail synchronously', async () => {
  const source = `
let oldHandle, oldFrame, invalidCallReturned;
function scene(frame, time) {
  if (invalidCallReturned) throw Error("validation was deferred");
  if (time === 1) return oldHandle;
  const a = frame.vector(g => g.clear(0x123456ff));
  if (time === 0) { oldFrame = frame; oldHandle = a; return a; }
  if (time === 2) return frame.over({}, a);
  if (time === 3) oldFrame.over(oldHandle, oldHandle);
  if (time === 4) return frame.over(1, a);
  if (time === 5) return frame.mix("blend", [a], {});
  if (time === 6) frame.over(a, a, NaN);
  if (time === 7) throw Error("user scene threw");
  if (time === 8) frame.filter(a, "delay0r", { get p1() { throw Error("control threw"); } });
  if (time === 9) {
    let b = a;
    for (let i = 0; i < 16; ++i) b = frame.over(b, a);
  }
  if (time === 10) {
    const inputs = [{}, a];
    inputs.map = () => [1, 1];
    return frame.mix("blend", inputs, {});
  }
  if (time === 11) {
    if (typeof __freejOver !== "undefined" || typeof __freejEffect !== "undefined" ||
        typeof __freejBlend !== "undefined" || typeof __freejRender !== "undefined")
      throw Error("raw layer hooks escaped");
    return a;
  }
  invalidCallReturned = true;
  return a;
}
`
  const runtime = await open(source)
  const next = frameGraph.get(runtime)
  let frames = 0
  const consume = () => { frames++ }
  try {
    next(0, [], consume)
    for (const [time, error] of [
      [1, /current frame/], [2, /current frame/], [3, /current frame/],
      [4, /current frame/], [5, /wrong number of input layers/],
      [6, /invalid layer or opacity/], [7, /user scene threw/], [8, /control threw/],
      [9, /too many layers and effects/], [10, /unknown input layer/]
    ]) assert.throws(() => next(time, [], consume), error)
    assert.equal(frames, 1)
    next(11, [], consume)
    assert.equal(frames, 2)
  } finally { runtime.close() }
})

test('built-in linear blends match exact WASI bytes, clipping, alpha and operand order', async () => {
  const runtime = await open(`
function scene(frame, mode) {
  const source = frame.vector(g => g.clear(0xc80a05ff));
  const destination = frame.vector(g => g.clear(0x64dc04ff));
  const blend = ["add", "subtract", "difference", "multiply"][mode % 4];
  if (mode === 4) return frame.blend("subtract", destination, source);
  if (mode === 5) return frame.blend("difference", source, source);
  if (mode === 6) return frame.blend("add", source, destination, 255, [2147483647, 0, 2147483647, 8]);
  if (mode === 7) return frame.blend("subtract", source, destination, -0, [-0, 0, 8, 8]);
  return frame.blend(blend, source, destination, 128, [-2, 2, 5, 3]);
}
`)
  const next = frameGraph.get(runtime)
  const expected = [[178, 225, 7, 255], [100, 110, 2, 127], [100, 215, 2, 127], [178, 238, 12, 255]]
  try {
    for (const [mode, pixel] of expected.entries()) {
      const eager = runtime.frame(mode)
      next(mode, [], (graph, _bgra, pixels) => {
        assert.deepEqual(graph.nodes[2], { kind: 'blend', background: 2, foreground: 1,
          mode: [3, 4, 6, 7][mode], opacity: 128, clip: [0, 2, 3, 5] })
        const rgba = pixels()
        assert.deepEqual(rgba, eager)
        assert.deepEqual(firstPixel(rgba.subarray(8 * 2 * 4)), pixel)
        assert.deepEqual(firstPixel(rgba.subarray((8 * 2 + 3) * 4)), [100, 220, 4, 255])
        assert.deepEqual(firstPixel(rgba), [100, 220, 4, 255])
      })
    }
    assert.deepEqual(firstPixel(runtime.frame(4)), [0, 210, 0, 0])
    assert.deepEqual(firstPixel(runtime.frame(5)), [0, 0, 0, 0])
    assert.deepEqual(firstPixel(runtime.frame(6)), [100, 220, 4, 255])
    assert.deepEqual(firstPixel(runtime.frame(7)), [100, 220, 4, 255])
  } finally { runtime.close() }
})

test('native color records quantized unary nodes and replays one evaluated revision', async () => {
  const runtime = await open(`
let calls = 0;
function scene(frame, time) {
  if (++calls !== time + 1) throw Error("duplicate scene evaluation");
  const a = frame.vector(g => g.clear(0x336699ff));
  const b = frame.color("native:brightness", a, {amount: -0.5});
  const c = frame.color("native:chroma-key", b, {key: [0, 0, 26/255], threshold: 1/255, softness: 2/255});
  return time === 0 ? c : frame.filter(c, "invert0r");
}
`)
  try {
    const next = frameGraph.get(runtime)
    const first = next(0, [], (graph, bgra, pixels) => {
      assert.deepEqual(graph.nodes.slice(1), [
        { kind: 'color', source: 1, controls: [0, -127, 0, 0, 0, 255, 0] },
        { kind: 'color', source: 2, controls: [3, 0, 1, 2, 0, 0, 26] }
      ])
      assert.deepEqual(firstPixel(bgra(1)), [153, 102, 51, 255])
      assert.throws(() => bgra(2), /CPU source/)
      assert.deepEqual(firstPixel(pixels()), [0, 0, 26, 0])
    })
    assert.deepEqual(firstPixel(first()), [0, 0, 26, 0])
    next(1, [], (graph, bgra, pixels) => {
      assert.equal(graph.nodes[graph.output - 2].kind, 'color')
      assert.deepEqual(graph.nodes[graph.output - 1], { kind: 'audited-filter', source: 3, mode: 0 })
      assert.deepEqual(firstPixel(pixels()), [255, 255, 229, 0])
    })
    assert.throws(() => first(), /stale|revision|outside/i)
  } finally { runtime.close() }
})

test('native transitions preserve layer reuse and integer progress in recorded and recovered graphs', async () => {
  const runtime = await open(`
let calls = 0;
const clocks = [100e-9, 101e-9, 109e-9, 116e-9, 117e-9, 118e-9, 109e-9, 109e-9];
function scene(frame, time) {
  if (time !== clocks[calls++]) throw Error("duplicate or misordered evaluation");
  const a = frame.vector(g => g.clear(0x224466ff));
  const b = frame.vector(g => g.clear(0xcc6600ff));
  const keyed = frame.color("native:chroma-key", a, {threshold: 1});
  const options = {start: 101e-9, duration: 16e-9, matte: b};
  const result = frame.transition("native:luma-matte", keyed, b, options);
  const alias = frame.transition("native:crossfade", result, result, {start: 101e-9, duration: 16e-9});
  return frame.over(alias, keyed);
}
`)
  try {
    const next = frameGraph.get(runtime)
    for (const [ns, progress, pixel] of [[100, 0, [34, 68, 102, 0]], [101, 0, [34, 68, 102, 0]],
      [109, 32768, [204, 102, 0, 255]], [116, 61440, [204, 102, 0, 255]], [117, 65536, [204, 102, 0, 255]],
      [118, 65536, [204, 102, 0, 255]], [109, 32768, [204, 102, 0, 255]], [109, 32768, [204, 102, 0, 255]]]) {
      const recover = next(ns / 1e9, [], (graph, bgra, rgba) => {
        assert.deepEqual(graph.nodes.slice(3, 5), [
          { kind: 'transition', first: 3, second: 2, matte: 2, mode: 5, progress },
          { kind: 'transition', first: 4, second: 4, matte: 0, mode: 0, progress }
        ])
        assert.equal(graph.nodes[2].kind, 'color')
        assert.throws(() => bgra(4), /CPU source/)
        assert.deepEqual(firstPixel(rgba()), pixel)
      })
      assert.deepEqual(firstPixel(recover()), pixel)
      assert.throws(recover, /no longer current/)
    }
  } finally { runtime.close() }
})

test('transition bridge rejects malformed source and matte bindings before consumption', async t => {
  const instantiate = WebAssembly.instantiate
  let malformed
  t.mock.method(WebAssembly, 'instantiate', async (...args) => {
    const { exports } = await instantiate(...args)
    return { exports: { ...exports, freej_frame_graph(...input) {
      const offset = exports.freej_frame_graph(...input)
      if (malformed && offset) {
        const [word, value] = malformed
        new DataView(exports.memory.buffer).setUint32(offset + word * 4, value, true)
      }
      return offset
    } } }
  })
  const runtime = await open(`
function scene(frame, time) {
  const a = frame.vector(g => g.clear(0x224466ff));
  const b = frame.vector(g => g.clear(0xcc8800ff));
  const m = frame.vector(g => g.clear(0x808080ff));
  if (time === 3) return frame.transition("native:luma-matte", a, b);
  if (time === 4) return frame.transition("native:crossfade", a, b);
  return frame.transition("native:luma-matte", a, b, {matte: m});
}
`)
  const next = frameGraph.get(runtime)
  let published = 0
  const publish = () => { published++ }
  try {
    // The fourth node begins at word 32. Change the private bytes directly,
    // including corruption that would otherwise read from a different extent.
    for (const corruption of [[0, 4], [33, 0], [33, 4], [34, 5], [35, 0], [35, 4],
      [36, 6], [37, 65537], [38, 1], [39, 1], [40, 1], [25, 4]]) {
      malformed = corruption
      assert.throws(() => next(0, [], publish), /Invalid WASI frame graph descriptor/)
    }
    malformed = [35, 1]
    assert.throws(() => next(4, [], publish), /Invalid WASI frame graph descriptor/)
    malformed = undefined
    assert.throws(() => next(3, [], publish), /wrong number of input layers/)
    assert.equal(published, 0)
    next(0, [], publish)
    assert.equal(published, 1)
  } finally { runtime.close() }
})

test('Gaussian records resident dependencies and recovers the same spatial graph', async () => {
  const runtime = await open(`
let calls = 0;
function scene(frame, time) {
  if (++calls !== time + 1) throw Error("duplicate evaluation");
  const a = frame.source(0x00105a33);
  if (frame.blur(a, 0) !== a) throw Error("zero radius must alias its input");
  const blurred = frame.blur(a, 5);
  const unchanged = frame.color("native:brightness", blurred);
  if (time === 1) return frame.blur(unchanged, 3);
  return unchanged;
}
`)
  try {
    const next = frameGraph.get(runtime)
    const expected = gaussianPixels(8, 8, { fixture: 'checker', radius: 5 })
    const recorded = next(0, [], (graph, bgra) => {
      assert.equal(graph.output, 3)
      assert.deepEqual(graph.nodes[1], { kind: 'gaussian', source: 1, radius: 5, weights: gaussianWeights(5) })
      assert.equal(graph.nodes[2].kind, 'color')
      assert.throws(() => bgra(2), /CPU source/)
    })
    assert.deepEqual(new Uint8Array(recorded()), expected)
    const control = await open(`
function scene(frame) {
  return frame.blur(frame.blur(frame.source(0x00105a33), 5), 3);
}
`)
    try {
      const nested = next(1, [], (graph, bgra) => {
        assert.deepEqual(graph.nodes[3], { kind: 'gaussian', source: 3, radius: 3, weights: gaussianWeights(3) })
        assert.throws(() => bgra(4), /CPU source/)
      })
      assert.deepEqual(nested(), control.frame(1))
    } finally { control.close() }
  } finally { runtime.close() }
})

test('Gaussian bridge rejects malformed offsets, radius and Q14 weights', async t => {
  const instantiate = WebAssembly.instantiate
  let corrupt
  t.mock.method(WebAssembly, 'instantiate', async (...args) => {
    const { exports } = await instantiate(...args)
    return { exports: { ...exports, freej_frame_graph(...input) {
      const offset = exports.freej_frame_graph(...input)
      if (corrupt) {
        const [word, value] = corrupt
        new DataView(exports.memory.buffer).setUint32(offset + word * 4, value, true)
      }
      return offset
    } } }
  })
  const runtime = await open('function scene(frame) { return frame.blur(frame.source(), 1); }')
  try {
    const next = frameGraph.get(runtime)
    const invalid = [[0, 5], [15, 0], [15, 2], [16, 0], [16, 9], [17, 0], [18, 1], [21, 65536], [22, 1]]
    for (corrupt of invalid) {
      assert.throws(() => next(0, [], () => assert.fail('invalid Gaussian graph consumed')),
        /Invalid WASI frame graph descriptor/)
    }
    corrupt = null
    next(0, [], graph => assert.equal(graph.nodes[1].radius, 1))
  } finally { runtime.close() }
})

test('convolution bridge preserves signed Q8 controls and rejects forged bounds', async t => {
  const instantiate = WebAssembly.instantiate
  let corrupt
  t.mock.method(WebAssembly, 'instantiate', async (...args) => {
    const { exports } = await instantiate(...args)
    return { exports: { ...exports, freej_frame_graph(...input) {
      const offset = exports.freej_frame_graph(...input)
      if (corrupt) {
        const [word, value] = corrupt
        new DataView(exports.memory.buffer).setUint32(offset + word * 4, value, true)
      }
      return offset
    } } }
  })
  const kernel = kernels[3]
  const runtime = await open(`
function scene(frame) {
  return frame.convolve(frame.source(0x00105a33), { weights: ${JSON.stringify(kernel.weights)}, bias: ${kernel.bias} });
}
`)
  try {
    const next = frameGraph.get(runtime)
    const consume = () => assert.fail('invalid convolution descriptor consumed')
    for (corrupt of [[0, 6], [15, 0], [15, 2], [16, 0x7fffffff], [16, 0x80000000], [21, 65536], [22, 1]])
      assert.throws(() => next(0, [], consume), /Invalid WASI frame graph descriptor/)
    corrupt = null
    const recover = next(0, [], (graph, bgra) => {
      assert.deepEqual(graph.nodes[1], { kind: 'convolution', source: 1, bias: kernel.bias, weights: kernel.weights })
      assert.throws(() => bgra(2), /CPU source/)
    })
    assert.deepEqual(new Uint8Array(recover()), convolutionPixels(8, 8, { fixture: 'hidden', kernel }))
  } finally { runtime.close() }
})

test('glow bridge validates packed controls and recovers hidden source bytes', async t => {
  const instantiate = WebAssembly.instantiate
  let corrupt
  t.mock.method(WebAssembly, 'instantiate', async (...args) => {
    const { exports } = await instantiate(...args)
    return { exports: { ...exports, freej_frame_graph(...input) {
      const offset = exports.freej_frame_graph(...input)
      if (corrupt) {
        const [word, value] = corrupt
        new DataView(exports.memory.buffer).setUint32(offset + word * 4, value, true)
      }
      return offset
    } } }
  })
  const runtime = await open('function scene(frame) { return frame.glow(frame.solid(0xff9aff00)); }')
  try {
    const next = frameGraph.get(runtime)
    const consume = () => assert.fail('invalid glow descriptor consumed')
    for (corrupt of [[0, 7], [15, 0], [15, 2], [16, 0xff30c009], [16, 0x0030c004],
      [17, 0x1000000], [18, 0], [22, 65536]])
      assert.throws(() => next(0, [], consume), /Invalid WASI frame graph descriptor/)
    corrupt = null
    const recover = next(0, [], (graph, bgra) => {
      assert.deepEqual(graph.nodes[1], { kind: 'glow', source: 1, ...glowDefaults, weights: gaussianWeights(4) })
      assert.throws(() => bgra(2), /CPU source/)
    })
    assert.deepEqual(new Uint8Array(recover()), glowPixels(glowFixturePixels(8, 8, 'hidden'), 8, 8, {}))
  } finally { runtime.close() }
})

test('procedural bridge preserves graph identity across substituted filters', async () => {
  const runtime = await open(`
function scene(frame, time) {
  const a = frame.source(0xff001045);
  const b = frame.solid(0x407abc00);
  const filtered = frame.filter(a, "invert0r");
  return time === 0.256 ? a : time === 0.257 ? filtered : b;
}
`)
  try {
    const next = frameGraph.get(runtime)
    for (const [seconds, output, phase, first] of [
      [0.256, 1, 0, [69, 16, 0, 255]], [0.257, 3, 1, [185, 238, 0, 255]], [0, 2, 0, [64, 122, 188, 0]]
    ]) {
      const recover = next(seconds, [], (graph, bgra, rgba) => {
        assert.equal(graph.output, output)
        assert.deepEqual(graph.nodes.slice(0, 2), [
          {kind: 'generate', solid: false, value: 0xff001045, phase},
          {kind: 'generate', solid: true, value: 0x407abc00, phase: 0}
        ])
        assert.deepEqual(graph.nodes[2], { kind: 'audited-filter', source: 1, mode: 0 })
        assert.throws(() => bgra(1), /CPU source/)
        assert.throws(() => bgra(2), /CPU source/)
        assert.deepEqual(firstPixel(rgba()), first)
      })
      assert.deepEqual(firstPixel(recover()), first)
    }
  } finally { runtime.close() }
})

test('built-in blends reject unsupported modes and controls synchronously before publication', async () => {
  const runtime = await open(`
let incorrectlyReturned = false;
function scene(frame, index) {
  if (incorrectlyReturned) throw Error("blend validation was deferred");
  const input = frame.vector(g => g.clear(0x123456ff));
  if (index === 0) frame.blend("REDMASK", input, input);
  if (index === 1) frame.blend("SDL", input, input);
  if (index === 2) frame.blend("add", input, input, 128.5);
  if (index === 3) frame.blend("add", input, input, 256);
  if (index === 4) frame.blend("add", input, input, 255, [0, 0, -1, 8]);
  if (index === 5) {
    const clip = [0, 0, 8, 8];
    Object.defineProperty(clip, 2, { get() { throw Error("clip evaluation failed"); } });
    frame.blend("add", input, input, 255, clip);
  }
  if (index === 6) return frame.blend("add", input, input, 0);
  if (index === 7) frame.blend("add\\0suffix", input, input);
  incorrectlyReturned = true;
  return input;
}
`)
  const next = frameGraph.get(runtime)
  let published = 0
  const consume = () => { published++ }
  try {
    for (const [index, error] of [/unsupported layer blend/, /unsupported layer blend/,
      /integer byte/, /integer byte/, /invalid blend clip/, /clip evaluation failed/, null,
      /unsupported layer blend/].entries()) {
      if (!error) continue
      assert.throws(() => next(index, [], consume), error)
    }
    assert.equal(published, 0)
    next(6, [], consume)
    assert.equal(published, 1)
  } finally { runtime.close() }
})

test('a mixer reads two aliases and evaluates indexed input getters before control getters', async () => {
  const runtime = await open(`
function scene(frame) {
  const order = [];
  const a = frame.vector(g => g.clear(0x123456ff));
  const inputs = [
    { get handle() { order.push(0); return a; } },
    { get handle() { order.push(1); return a; } }
  ];
  const aliases = [];
  for (let i = 0; i < inputs.length; i++)
    Object.defineProperty(aliases, i, { get() { return inputs[i].handle; } });
  return frame.mix("blend", aliases, { get p1() {
    if (String(order) !== "0,1") throw Error("wrong input getter order");
    order.push(2);
    return 0.5;
  } });
}
`)
  try {
    frameGraph.get(runtime)(0, [], (graph, bgra, pixels) => {
      assert.equal(graph.nodes.length, 2)
      assert.deepEqual(bgra(1), bgra(2))
      assert.deepEqual(firstPixel(pixels()), [0x12, 0x34, 0x56, 0xff])
    })
  } finally { runtime.close() }
})

test('graph borrows resolve current memory after growth and reject use after release', async t => {
  const instantiate = WebAssembly.instantiate
  let memory, oldBuffer, evaluations = 0, materializations = 0
  t.mock.method(WebAssembly, 'instantiate', async (...args) => {
    const { exports } = await instantiate(...args)
    memory = exports.memory
    const grow = offset => {
      oldBuffer = memory.buffer
      memory.grow(1)
      return offset
    }
    return { exports: { ...exports,
      freej_frame_graph(...input) {
        evaluations++
        return grow(exports.freej_frame_graph(...input))
      },
      freej_frame_pixels() {
        materializations++
        return grow(exports.freej_frame_pixels())
      }
    } }
  })
  const runtime = await open('function scene(frame) { return frame.vector(g => g.clear(0x123456ff)); }')
  let savedSource, savedPixels
  const next = frameGraph.get(runtime)
  try {
    const recover = next(0, [], (graph, bgra, pixels) => {
      assert.equal(oldBuffer.byteLength, 0)
      const source = bgra(graph.output)
      assert.equal(source.buffer, memory.buffer)
      assert.deepEqual(firstPixel(source), [0x56, 0x34, 0x12, 0xff])
      assert.throws(() => runtime.frame(1), /still borrowed/)
      assert.throws(() => runtime.close(), /still borrowed/)
      const rgba = pixels()
      assert.equal(source.buffer.byteLength, 0)
      assert.equal(rgba.buffer, memory.buffer)
      assert.deepEqual(firstPixel(rgba), [0x12, 0x34, 0x56, 0xff])
      memory.grow(1)
      assert.equal(rgba.byteLength, 0)
      assert.deepEqual(firstPixel(pixels()), [0x12, 0x34, 0x56, 0xff])
      assert.equal(bgra(graph.output).buffer, memory.buffer)
      savedSource = bgra
      savedPixels = pixels
    })
    assert.deepEqual(firstPixel(recover()), [0x12, 0x34, 0x56, 0xff])
    assert.equal(evaluations, 1)
    assert.equal(materializations, 1)
    assert.throws(() => savedSource(1), /outside its callback/)
    assert.throws(() => savedPixels(), /outside its callback/)
    assert.throws(() => next(1, [], async () => {}), /complete synchronously/)
    assert.deepEqual(firstPixel(runtime.frame(2)), [0x12, 0x34, 0x56, 0xff])
  } finally { runtime.close() }
})

test('asynchronous CPU recovery owns one current evaluated revision', async () => {
  const runtime = await open(`
let calls = 0;
function scene(frame) {
  const bg = frame.vector(g => g.clear(0x102030ff + (++calls << 8)));
  return frame.over(bg, bg, 0.499999999);
}
`)
  const record = frameGraph.get(runtime)
  try {
    const recover = record(0, [], () => {})
    await Promise.resolve()
    const owned = recover()
    assert.deepEqual(firstPixel(owned), [16, 32, 49, 255])
    assert.throws(recover, /no longer current/)
    const stale = record(1, [], () => {})
    assert.deepEqual(firstPixel(runtime.frame(2)), [16, 32, 51, 255])
    assert.throws(stale, /no longer current/)
    assert.deepEqual(firstPixel(owned), [16, 32, 49, 255])
    const closed = record(3, [], () => {})
    runtime.close()
    assert.throws(closed, /no longer current/)
  } finally { runtime.close() }
})

test('a full-size 16-node graph recovers without growing WASM memory after submission', async t => {
  const instantiate = WebAssembly.instantiate
  let memory
  t.mock.method(WebAssembly, 'instantiate', async (...args) => {
    const instance = await instantiate(...args)
    memory = instance.exports.memory
    return instance
  })
  const runtime = await createSceneRuntime(module)
  runtime.load(`
let sceneCalls = 0;
function scene(frame) {
  if (++sceneCalls !== 1) throw Error("recovery evaluated the scene again");
  const source = frame.vector(g => g.clear(0x443322ff));
  let output = source;
  for (let i = 0; i < 15; ++i) output = frame.over(output, source, 0.125);
  return output;
}
`, 1024, 1024)
  try {
    const destination = new Uint8ClampedArray(1024 ** 2 * 4)
    let submitted, submittedBytes
    const recover = frameGraph.get(runtime)(0, [], graph => {
      assert.equal(graph.nodes.length, 16)
      submitted = memory.buffer
      submittedBytes = submitted.byteLength
    })
    const output = recover(destination)
    assert.equal(memory.buffer.byteLength, submittedBytes, 'CPU recovery must fit in the submitted memory extent')
    assert.ok(memory.buffer === submitted, 'CPU recovery must retain the submitted memory buffer')
    assert.ok(output === destination, 'CPU recovery must reuse the prepared transfer buffer')
    assert.equal(output.length, 1024 ** 2 * 4)
    assert.deepEqual(firstPixel(output), [68, 51, 34, 255])
    assert.deepEqual(firstPixel(output.subarray(output.length - 4)), [68, 51, 34, 255])
  } finally { runtime.close() }
})

test('malformed descriptors are rejected before invoking the renderer', async t => {
  const instantiate = WebAssembly.instantiate
  let mutate
  t.mock.method(WebAssembly, 'instantiate', async (...args) => {
    const { exports } = await instantiate(...args)
    return { exports: { ...exports, freej_frame_graph(...input) {
      const offset = exports.freej_frame_graph(...input)
      return mutate?.(new DataView(exports.memory.buffer), offset) ?? offset
    } } }
  })
  const runtime = await open(`
function scene(frame, seconds) {
  if (seconds === 5) return frame.source(0xffffffff);
  if (seconds === 6) return frame.solid(0xffffffff);
  const a = frame.vector(g => g.clear(0x123456ff));
  const b = frame.vector(g => g.clear(0xff0000ff));
  if (seconds >= 4) return frame.color('native:chroma-key', b, { key: [1, 0, 0] });
  return seconds >= 3 ? frame.blend('add', b, a, 128, [1, 1, 5, 5]) : frame.over(a, b, 0.5);
}
`)
  const next = frameGraph.get(runtime)
  let draws = 0
  const draw = () => { draws++ }
  const word = (field, value) => (memory, offset) => memory.setUint32(offset + field * 4, value, true)
  try {
    next(0, [], draw)
    for (const corruption of [
      () => -4, (_, offset) => offset + 1, memory => memory.byteLength - 4,
      word(0, 1), word(1, 0), word(1, 17), word(2, 1024), word(3, 0), word(4, 4),
      word(5, 9), word(6, 0xfffffff0), word(7, 255), word(8, 1),
      (memory, offset) => memory.setUint32(offset + 24, offset + 20, true),
      (memory, offset) => memory.setUint32(offset + 60, memory.getUint32(offset + 24, true), true),
      word(24, 3), word(25, 0),
      (memory, offset) => memory.setFloat64(offset + 104, NaN, true)
    ]) {
      mutate = corruption
      assert.throws(() => next(1, [], draw), /Invalid WASI frame graph descriptor/)
    }
    assert.equal(draws, 1)
    mutate = undefined
    next(2, [], draw)
    assert.equal(draws, 2)
    for (const corruption of [word(23, 8), word(26, 256), word(27, 1),
      word(28, 7), word(30, 9), word(31, 0)]) {
      mutate = corruption
      assert.throws(() => next(3, [], draw), /Invalid WASI frame graph descriptor/)
    }
    assert.equal(draws, 2)
    mutate = undefined
    next(3, [], draw)
    assert.equal(draws, 3)
    for (const corruption of [word(0, 2), word(24, 0), word(24, 3), word(25, 4),
      word(26, 256), word(27, 256), word(28, 256), word(29, 256), word(30, 256), word(31, 256)]) {
      mutate = corruption
      assert.throws(() => next(4, [], draw), /Invalid WASI frame graph descriptor/)
    }
    assert.equal(draws, 3)
    mutate = undefined
    next(4, [], draw)
    assert.equal(draws, 4)
    for (const time of [5, 6]) {
      for (const corruption of [word(7, time === 5 ? 256 : 1), word(8, 1), word(9, 1),
        word(10, 1), word(11, 1), word(12, 1), word(13, 1)]) {
        mutate = corruption
        assert.throws(() => next(time, [], draw), /Invalid WASI frame graph descriptor/)
      }
    }
    assert.equal(draws, 4)
  } finally { runtime.close() }
})
