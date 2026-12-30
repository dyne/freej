import { ConsoleStdout, File, OpenFile, WASI } from '@bjorn3/browser_wasi_shim'
import { createFrameStats } from './frame-stats.mjs'
import { frameGraph, readFrameGraph } from './frame-graph.mjs'
import { frameView } from './frame-view.mjs'
import { renderIndexedFrames, validateFrameSequence } from './frame-sequence.mjs'
import { sceneInputLimit, validateCanvasExtent } from './canvas-budget.mjs'
import { hdPointerEvents } from './pointer-events.mjs'

// The same scene contract runs in a browser worker and in Node's WASI host.
const shell = String.raw`
(() => {
  const ops = Object.freeze(globalThis.__freejVectorApi());
  const installRender = globalThis.__freejInstallRender;
  const renderVector = globalThis.__freejVector;
  const renderEffect = globalThis.__freejEffect;
  const renderOver = globalThis.__freejOver;
  const renderBlend = globalThis.__freejBlend;
  const renderColor = globalThis.__freejColor;
  const renderTransition = globalThis.__freejTransition;
  const renderGenerate = globalThis.__freejGenerate;
  const renderBlur = globalThis.__freejBlur;
  const renderConvolution = globalThis.__freejConvolve;
  const renderExactFilter = globalThis.__freejExactFilter;
  const renderGlow = globalThis.__freejGlow;
  delete globalThis.__freejVectorApi;
  delete globalThis.__freejInstallRender;
  delete globalThis.__freejVector;
  delete globalThis.__freejEffect;
  delete globalThis.__freejOver;
  delete globalThis.__freejBlend;
  delete globalThis.__freejColor;
  delete globalThis.__freejTransition;
  delete globalThis.__freejGenerate;
  delete globalThis.__freejBlur;
  delete globalThis.__freejConvolve;
  delete globalThis.__freejExactFilter;
  delete globalThis.__freejGlow;
  const createSvg = globalThis.__freejSvgCreate;
  const accessSvg = globalThis.__freejSvgAccess;
  const renderSvg = globalThis.__freejSvgNode;
  delete globalThis.__freejSvgCreate;
  delete globalThis.__freejSvgAccess;
  delete globalThis.__freejSvgNode;

  const assets = new WeakMap();
  const parts = new WeakMap();
  const assetRecord = asset => {
    const record = assets.get(asset);
    if (!record) throw TypeError("Expected an SVG asset from this scene");
    return record;
  };
  const readAsset = (asset, op, ...args) => accessSvg(assetRecord(asset).id, null, op, ...args);
  const partRecord = part => {
    const record = parts.get(part);
    if (!record) throw TypeError("Expected an SVG part from this scene");
    return record;
  };
  const readPart = (part, op, ...args) => {
    const { owner, slot } = partRecord(part);
    return accessSvg(owner.id, slot, op, ...args);
  };
  const selectPart = (owner, slot) => {
    if (slot === null) return null;
    if (!owner.parts.has(slot)) {
      const part = Object.freeze(Object.create(SvgPart.prototype));
      parts.set(part, { owner, slot });
      owner.parts.set(slot, part);
    }
    return owner.parts.get(slot);
  };
  const selectFromAsset = (asset, op, ...args) => {
    const owner = assetRecord(asset);
    return selectPart(owner, accessSvg(owner.id, null, op, ...args));
  };
  const attributeValue = value => {
    if (typeof value === "string" || Number.isFinite(value)) return String(value);
    throw TypeError("Expected an SVG attribute string or finite number");
  };

  class SvgPart {
    get parent() { return selectPart(partRecord(this).owner, readPart(this, "parent")); }
    get children() { return readPart(this, "children").map(slot => selectPart(partRecord(this).owner, slot)); }
    get kind() { return readPart(this, "kind"); }
    get id() { return readPart(this, "id"); }
    get data() { return readPart(this, "data"); }
    set data(value) { readPart(this, "setData", value); }
    getAttribute(name) { return readPart(this, "getAttribute", name); }
    hasAttribute(name) { return readPart(this, "hasAttribute", name); }
    supportsAttribute(name) { return readPart(this, "supportsAttribute", name); }
    setAttribute(name, value) { return readPart(this, "setAttribute", name, attributeValue(value)); }
    setAttributes(map) {
      if (!map || ![null, Object.prototype].includes(Object.getPrototypeOf(map)))
        throw TypeError("Expected an SVG attribute map");
      return readPart(this, "setAttributes",
        Object.entries(map).map(([name, value]) => [name, attributeValue(value)]));
    }
    setFill(paint) { return readPart(this, "setFill", paint); }
    setStroke(paint) { return readPart(this, "setStroke", paint); }
    setStrokeWidth(width) { return readPart(this, "setStrokeWidth", width); }
    setOpacity(opacity) { return readPart(this, "setOpacity", opacity); }
    setVisible(visible) { return readPart(this, "setVisible", visible); }
    localMatrix() { return readPart(this, "localMatrix"); }
    authoredMatrix() { return readPart(this, "authoredMatrix"); }
    parentMatrix() { return readPart(this, "parentMatrix"); }
    globalMatrix() { return readPart(this, "globalMatrix"); }
    setMatrix(a, b, c, d, e, f) { return readPart(this, "setMatrix", a, b, c, d, e, f); }
    translate(x, y) { return readPart(this, "translate", x, y); }
    rotate(degrees, cx = 0, cy = 0) { return readPart(this, "rotate", degrees, cx, cy); }
    scale(x, y) { return readPart(this, "scale", x, y); }
    shear(x, y) { return readPart(this, "shear", x, y); }
    resetToAuthoredTransform() { return readPart(this, "resetToAuthoredTransform"); }
    bounds(space = "element") { return readPart(this, "bounds", space); }
    renderElement(width, height, fit = "contain") { return readPart(this, "renderElement", width, height, fit); }
  }

  globalThis.SvgAsset = class SvgAsset {
    constructor(xml) { assets.set(this, { id: createSvg(xml), parts: new Map() }); }
    get root() { return selectFromAsset(this, "root"); }
    byId(id) { return selectFromAsset(this, "byId", id); }
    query(selector) { return selectFromAsset(this, "query", selector); }
    queryAll(selector) {
      const owner = assetRecord(this);
      return accessSvg(owner.id, null, "queryAll", selector).map(slot => selectPart(owner, slot));
    }
    applyStyleSheet(css) { return readAsset(this, "applyStyleSheet", css); }
    viewportPoint(x, y) { return readAsset(this, "viewportPoint", x, y); }
    hitTest(x, y) { return selectFromAsset(this, "hitTest", x, y); }
    hitTestPixels(x, y) { return selectFromAsset(this, "hitTestPixels", x, y); }
    hitTestPlaced(x, y, placement) { return selectFromAsset(this, "hitTestPlaced", x, y, placement); }
    stats() { return readAsset(this, "stats"); }
  };

const LayerMap = WeakMap;
const layerGet = Function.call.bind(LayerMap.prototype.get);
const layerSet = Function.call.bind(LayerMap.prototype.set);
const freeze = Object.freeze;
const { entries, getPrototypeOf, prototype: objectPrototype } = Object;
installRender(function(time, width, height, input) {
  const layers = new LayerMap();
  let live = true;
  const requireFrame = () => {
    if (!live) throw Error("Expected a layer from the current frame");
  };
  const layer = id => {
    const handle = freeze({});
    layerSet(layers, handle, id);
    return handle;
  };
  const resolveLayer = handle => live ? layerGet(layers, handle) : undefined;
  const layerId = handle => {
    requireFrame();
    const id = resolveLayer(handle);
    if (id === undefined) throw Error("Expected a layer from the current frame");
    return id;
  };
  const effect = (id, inputs, controls) => {
    requireFrame();
    return layer(renderEffect(id.startsWith("builtin:") ? id.slice(8) : id,
      inputs.map(handle => { layerId(handle); return handle; }), Object.entries(controls), resolveLayer));
  };
  const frame = freeze({
    width, height,
    pointerEvents: input === undefined ? [] : JSON.parse(input),
    vector(draw) {
      requireFrame();
      const commands = [];
      let active = true;
      const g = Object.fromEntries(ops.map(name => [name, (...args) => {
        if (!active) throw Error("drawing target is outside its callback");
        if (commands.length === ops.limit) throw Error("too many vector commands");
        commands.push([name, ...args]);
      }]));
      let result;
      try { result = draw(g); } finally { active = false; }
      if (result && typeof result.then === "function") throw Error("vector callbacks must be synchronous");
      return layer(renderVector(commands));
    },
    svg(asset, placement) {
      requireFrame();
      return layer(renderSvg(assetRecord(asset).id, placement));
    },
    generator(id, controls = {}) { return effect(id, [], controls); },
    source(seed = 0xff000000) {
      requireFrame();
      return layer(renderGenerate(false, seed));
    },
    solid(rgba) {
      requireFrame();
      return layer(renderGenerate(true, rgba));
    },
    blur(input, radius = 0) {
      const id = renderBlur(layerId(input), radius);
      return radius === 0 ? input : layer(id);
    },
    convolve(input, controls = {}) {
      const id = layerId(input);
      if (typeof controls === "string")
        return layer(renderConvolution(id, controls, undefined, 0));
      const prototype = controls && typeof controls === "object" ? getPrototypeOf(controls) : undefined;
      if (prototype !== objectPrototype && prototype !== null)
        throw TypeError("expected convolution preset or controls object");
      let weights, bias = 0;
      for (const [key, value] of entries(controls)) {
        if (key === "weights") weights = value;
        else if (key === "bias") bias = value;
        else throw TypeError("invalid native convolution control");
      }
      return layer(renderConvolution(id, undefined, weights, bias));
    },
    invert(input) { return layer(renderExactFilter(layerId(input), false)); },
    sobel(input) { return layer(renderExactFilter(layerId(input), true)); },
    glow(input, controls = {}) {
      const id = layerId(input);
      const prototype = controls && typeof controls === "object" ? getPrototypeOf(controls) : undefined;
      if (prototype !== objectPrototype && prototype !== null)
        throw TypeError("expected native glow controls object");
      const fields = ["radius", "threshold", "spread", "gain", "color"];
      const values = [undefined, undefined, undefined, undefined, undefined];
      for (const [key, value] of entries(controls)) {
        const index = fields.indexOf(key);
        if (index < 0 || value === undefined) throw TypeError("invalid native glow control");
        values[index] = value;
      }
      const output = renderGlow(id, ...values);
      return output === id ? input : layer(output);
    },
    filter(input, id, controls = {}) { return effect(id, [input], controls); },
    mix(id, layers, controls = {}) { return effect(id, layers, controls); },
    over(background, foreground, opacity = 1) {
      return layer(renderOver(layerId(background), layerId(foreground), opacity));
    },
    blend(mode, source, destination, opacity = 255, clip) {
      return layer(renderBlend(mode, layerId(source), layerId(destination), opacity, clip));
    },
    color(mode, input, controls = {}) {
      const id = layerId(input);
      const prototype = controls && typeof controls === "object" ? getPrototypeOf(controls) : undefined;
      if (prototype !== objectPrototype && prototype !== null)
        throw TypeError("expected native color controls object");
      return layer(renderColor(mode, id, entries(controls)));
    },
    transition(mode, first, second, controls = {}) {
      const a = layerId(first), b = layerId(second);
      const prototype = controls && typeof controls === "object" ? getPrototypeOf(controls) : undefined;
      if (prototype !== objectPrototype && prototype !== null)
        throw TypeError("expected native transition controls object");
      let start = 0, duration = 1, matte;
      for (const [name, value] of entries(controls)) {
        if (name === "start") start = value;
        else if (name === "duration") duration = value;
        else if (name === "matte") matte = layerId(value);
        else throw TypeError("invalid native transition controls");
      }
      return layer(renderTransition(mode, a, b, matte, start, duration));
    }
  });
  try { return layerId(globalThis.scene(frame, time)); } finally { live = false; }
});
})();
`

const decoder = new TextDecoder()
const encoder = new TextEncoder()
const sourceCheck = '\n;if (typeof globalThis.scene !== "function") throw Error("Define a scene(frame, seconds) function");'
export const hdSceneSourceLimit = sceneInputLimit - encoder.encode(shell + '\n' + sourceCheck).length

function encodeScript(source, hd) {
  if (!hd) return encoder.encode(shell + '\n' + source + sourceCheck)
  if (source.length > hdSceneSourceLimit)
    throw new RangeError('Scene source exceeds the 2 MiB limit.')
  const script = shell + '\n' + source + sourceCheck
  const buffer = new Uint8Array(sceneInputLimit)
  const { read, written } = encoder.encodeInto(script, buffer)
  if (read !== script.length) throw new RangeError('Scene source exceeds the 2 MiB limit.')
  return buffer.subarray(0, written)
}

export async function createSceneRuntime(module, host, { frameStatsLimit = 0, substituteAuditedEffects = true } = {}) {
  const stats = createFrameStats(frameStatsLimit, 'wasi-cpu')
  const wasi = host ?? new WASI([], [], [
    new OpenFile(new File(new Uint8Array())),
    ConsoleStdout.lineBuffered(console.log),
    ConsoleStdout.lineBuffered(console.error)
  ])
  const instance = await WebAssembly.instantiate(module, wasi.getImportObject?.() ?? {
    wasi_snapshot_preview1: wasi.wasiImport
  })
  wasi.initialize(instance)
  const wasm = instance.exports
  let size = 0
  let extent
  let running = false
  let borrowed = false
  let graphRevision
  let memoryPlan
  let hostPeakBytes = 0

  function checkHostMemory() {
    if (!memoryPlan) return
    hostPeakBytes = Math.max(hostPeakBytes,
      wasm.memory.buffer.byteLength + memoryPlan.outputBytes + memoryPlan.stagingBytes)
    if (hostPeakBytes > memoryPlan.hostBytes)
      throw Object.assign(new RangeError('The HD canvas exceeds its host memory budget.'), { code: 'canvas-host-memory' })
  }

  function requireUnborrowed() {
    if (borrowed) throw new Error('The current frame is still borrowed.')
  }

  function evaluateFrame(seconds, pointerEvents = [], sample, record = false) {
    if (memoryPlan) pointerEvents = hdPointerEvents(pointerEvents)
    graphRevision = record ? {} : null
    const withInput = pointerEvents.length > 0
    if (withInput) {
      const input = encoder.encode(JSON.stringify(pointerEvents))
      const address = wasm.freej_source(input.length)
      if (!address) throw new RangeError('Pointer input exceeds the 2 MiB limit.')
      new Uint8Array(wasm.memory.buffer, address, input.length).set(input)
      stats?.payload(sample, 'wasm_input_copy', input.length)
    }
    stats?.add(sample, 'scene_calls')
    const offset = record ? wasm.freej_frame_graph(seconds, Number(withInput), Number(substituteAuditedEffects))
      : withInput ? wasm.freej_frame_input(seconds) : wasm.freej_frame(seconds)
    checkHostMemory()
    stats?.add(sample, 'plugin_updates', wasm.freej_plugin_updates())
    stats?.add(sample, 'svg_rasters', wasm.freej_svg_rasters?.() ?? 0)
    stats?.add(sample, 'svg_unpacks', wasm.freej_svg_unpacks?.() ?? 0)
    if (!offset) throw new Error(text(wasm.freej_error()))
    return offset
  }

  function drawFrame(seconds, pointerEvents, sample) {
    const offset = evaluateFrame(seconds, pointerEvents, sample)
    // Scene evaluation may grow linear memory.
    return new Uint8ClampedArray(wasm.memory.buffer, offset, size)
  }

  function copyFrame(view, sample, destination) {
    if (destination === undefined) destination = view.slice()
    else destination.set(view)
    stats?.payload(sample, 'wasm_output_copy', destination.byteLength)
    return destination
  }

  function singleFrame(seconds, pointerEvents, consume, record = false) {
    requireUnborrowed()
    if (running) throw new Error('A frame sequence is already running.')
    if (!size) throw new Error('Load a scene before drawing.')
    if (!Number.isFinite(seconds)) throw new TypeError('Expected a finite scene time.')
    const sample = stats?.begin(null, seconds)
    let outcome = 'failed'
    try {
      const frame = record ? evaluateFrame(seconds, pointerEvents, sample, true)
        : drawFrame(seconds, pointerEvents, sample)
      borrowed = true
      const result = consume(frame, sample)
      outcome = 'completed'
      return result
    } finally {
      borrowed = false
      stats?.finish(sample, outcome)
    }
  }

  function text(offset) {
    const bytes = new Uint8Array(wasm.memory.buffer)
    return decoder.decode(bytes.subarray(offset, bytes.indexOf(0, offset)))
  }

  const runtime = {
    effects() {
      requireUnborrowed()
      return JSON.parse(text(wasm.freej_inventory()))
    },
    load(source, width, height, { hd = false, hostBytes } = {}) {
      requireUnborrowed()
      const plan = validateCanvasExtent(width, height, hd, { hostBytes })
      if (size) throw new Error('Close the current scene before loading.')
      if (typeof source !== 'string') throw new TypeError('Expected JavaScript scene source.')
      memoryPlan = plan
      hostPeakBytes = 0
      try {
        checkHostMemory()
        const script = encodeScript(source, Boolean(plan))
        const initialized = plan ? wasm.freej_init_hd(width, height, plan.arenaBytes, plan.linearBudget)
          : wasm.freej_init(width, height)
        if (!initialized) throw new Error(text(wasm.freej_error()))
        // Build the bounded, linked inventory before scene-side allocations.
        // effects() can then read it even when an HD scene fills its budget.
        if (plan) wasm.freej_inventory()
        checkHostMemory()
        const offset = wasm.freej_source(script.length)
        if (!offset) throw new RangeError('Scene source exceeds the 2 MiB limit.')
        new Uint8Array(wasm.memory.buffer, offset, script.length).set(script)
        if (!wasm.freej_load()) throw new Error(text(wasm.freej_error()))
        checkHostMemory()
      } catch (error) {
        wasm.freej_close()
        memoryPlan = undefined
        throw error
      }
      extent = { width, height }
      size = width * height * 4
    },
    frame(seconds, pointerEvents = []) {
      const destination = memoryPlan ? new Uint8ClampedArray(size) : undefined
      return singleFrame(seconds, pointerEvents, (view, sample) => copyFrame(view, sample, destination))
    },
    memoryUsage() {
      return memoryPlan ? { hostBudgetBytes: memoryPlan.hostBytes, hostPeakBytes,
        wasmBytes: wasm.memory.buffer.byteLength, arenaBytes: memoryPlan.arenaBytes,
        outputAllowanceBytes: memoryPlan.outputBytes, stagingAllowanceBytes: memoryPlan.stagingBytes } : null
    },
    frameStats() { return stats?.snapshot() ?? null },
    async renderFrames({ frames, fps, mode = 'render', write, present, signal }) {
      requireUnborrowed()
      if (!size) throw new Error('Load a scene before drawing.')
      if (running) throw new Error('A frame sequence is already running.')
      validateFrameSequence({ frames, fps, mode, write, present })
      running = true
      try {
        return await renderIndexedFrames({ frames, fps, mode, signal }, async (index, seconds) => {
          // Await both consumers before advancing. A display can modify or
          // transfer its pixels without changing the recording.
          const sample = stats?.begin(index, seconds)
          let outcome = 'failed'
          try {
            const destination = memoryPlan ? new Uint8ClampedArray(size) : undefined
            const displayTarget = memoryPlan && present && write ? new Uint8ClampedArray(size) : undefined
            const pixels = copyFrame(drawFrame(seconds, undefined, sample), sample, destination)
            if (present) {
              if (displayTarget) displayTarget.set(pixels)
              const display = displayTarget ?? (write ? pixels.slice() : pixels)
              if (write) stats?.payload(sample, 'display_copy', display.byteLength)
              stats?.payload(sample, 'display_delivery', display.byteLength)
              await present(display, index, seconds)
            }
            signal?.throwIfAborted()
            if (write) {
              stats?.payload(sample, 'writer', pixels.byteLength)
              await write(pixels, index, seconds)
            }
            outcome = 'completed'
          } finally { stats?.finish(sample, outcome) }
        })
      } finally {
        running = false
      }
    },
    close() {
      requireUnborrowed()
      if (running) throw new Error('Abort the frame sequence before closing.')
      wasm.freej_close()
      size = 0
      memoryPlan = undefined
      graphRevision = null
    }
  }
  frameView.set(runtime, (seconds, pointerEvents, upload) => {
    singleFrame(seconds, pointerEvents, pixels => {
      if (upload(pixels) !== undefined)
        throw new TypeError('The frame upload must complete synchronously without returning a value.')
    })
  })
  frameGraph.set(runtime, (seconds, pointerEvents, consume) => {
    return singleFrame(seconds, pointerEvents, (offset, sample) => {
      const graph = readFrameGraph(wasm.memory.buffer, offset, extent.width, extent.height)
      const revision = graphRevision
      let active = true, address
      function requireGraph() {
        if (!active) throw new Error('The frame graph is outside its callback.')
      }
      const bgra = id => {
        requireGraph()
        const node = graph.nodes[id - 1]
        if (node?.kind !== 'source') throw new RangeError('Expected a CPU source from the frame graph.')
        return new Uint8Array(wasm.memory.buffer, node.offset, node.length)
      }
      function materialized() {
        if (!address) {
          address = wasm.freej_frame_pixels()
          if (!address) throw new Error(text(wasm.freej_error()))
        }
        return new Uint8ClampedArray(wasm.memory.buffer, address, size)
      }
      const pixels = () => {
        requireGraph()
        return materialized()
      }
      try {
        if (consume(graph, bgra, pixels) !== undefined)
          throw new TypeError('The frame graph consumer must complete synchronously without returning a value.')
      } finally { active = false }
      // The worker may finish the device submission asynchronously. Recovery
      // borrows no memory and can only materialize the still-current tick.
      return destination => {
        requireUnborrowed()
        if (graphRevision !== revision) throw new Error('The retained frame revision is no longer current.')
        if (memoryPlan && destination === undefined)
          throw new RangeError('HD recovery requires a reserved output buffer.')
        if (destination !== undefined && (!(destination instanceof Uint8ClampedArray) || destination.byteLength !== size))
          throw new RangeError('CPU recovery needs an output buffer of the frame extent.')
        graphRevision = null
        return copyFrame(materialized(), sample, destination)
      }
    }, true)
  })
  return runtime
}
