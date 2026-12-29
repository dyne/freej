// The odd-size cases have the same ordering and independent input generator
// as tests/gpu/transition.py. The harness writes raw RGBA for native comparison.
export async function exerciseIntegerTransitions(moduleURL, mutationURL) {
  const { createWebglCompositor } = await import(moduleURL)
  const mutation = await import(mutationURL)
  const gl = new OffscreenCanvas(2, 2).getContext('webgl2')
  if (!gl) throw Error('Transition fixtures require WebGL 2')
  const countsFor = () => ({draw_passes: 0, composition_passes: 0, color_passes: 0,
    transition_passes: 0, upload_calls: 0, upload_bytes: 0, texture_bytes: 0, texture_peak_bytes: 0,
    download_calls: 0, download_bytes: 0})

  function image(width, ident) {
    const data = new Uint8Array(width * 7 * 4)
    for (let y = 0; y < 7; ++y) for (let x = 0; x < width; ++x) {
      const byte = channel => (x * 37 + y * 71 + ident * 59 + channel * 43) % 256
      const at = (y * width + x) * 4
      const gray = [128, 127, 129][x % 5]
      if (ident === 2 && gray !== undefined) data.set([gray, gray, gray, 0], at)
      else data.set([byte(0), byte(1), byte(2), x % 4 === 0 || ident === 2 ? 0 : byte(3)], at)
    }
    return data
  }
  function draw(engine, width, reverse, mode, progress, repeated = false, missing = false) {
    const a = image(width, Number(reverse)), b = image(width, 1 - reverse), mask = image(width, 2)
    const layers = repeated ? [a] : mode === 5 ? [a, b, mask] : [a, b]
    const output = layers.length + 1
    const nodes = layers.map(() => ({kind: 'source'}))
    nodes.push({kind: 'transition', first: 1, second: repeated ? 1 : 2,
      matte: mode === 5 ? missing ? output + 1 : 3 : 0, mode, progress})
    const counts = countsFor(), rgba = new Uint8Array(a.length)
    let error
    try {
      const texture = engine.render({width, height: 7, output, nodes}, id => layers[id - 1], counts)
      if (!engine.readRgba(texture, rgba, counts)) throw Error('Integer transition readback unavailable')
    } catch (issue) { error = {code: issue.code, message: issue.message} }
    return {rgba, counts, error}
  }
  function oracle(width, reverse, mode, progress, repeated = false) {
    const a = image(width, Number(reverse)), b = repeated ? a : image(width, 1 - reverse)
    const matte = image(width, 2), expected = new Uint8Array(a.length)
    for (let y = 0; y < 7; ++y) for (let x = 0; x < width; ++x) {
      const at = (y * width + x) * 4
      const luma = Math.floor((77 * matte[at + 2] + 150 * matte[at + 1] + 29 * matte[at] + 128) / 256)
      const along = [0, x, width - x - 1, y, 6 - y][mode]
      const chooseSecond = mode === 5 ? luma * 256 <= progress : along * 65536 < progress * (mode < 3 ? width : 7)
      for (const [channel, c] of [2, 1, 0, 3].entries()) {
        const first = a[at + c], second = b[at + c]
        expected[at + channel] = progress === 0 ? first : progress === 65536 ? second
          : mode === 0 ? Math.floor((first * (65536 - progress) + second * progress + 32768) / 65536)
            : chooseSecond ? second : first
      }
    }
    return expected
  }
  const mismatch = (actual, expected) => actual.findIndex((byte, i) => byte !== expected[i])
  const captures = [], raw = new Uint8Array([1, 17, 31].reduce((n, w) => n + w * 7 * 4 * 144, 0))
  const surface = createWebglCompositor(gl)
  let offset = 0, repeated, missing
  try {
    for (const width of [1, 17, 31]) {
      surface.resize(width, 7)
      for (const reverse of [false, true])
        for (let mode = 0; mode < 6; ++mode)
          for (const tick of [-1, 0, 1, 7, 8, 9, 15, 16, 17, 8, 8, 0]) {
            const progress = Math.max(0, Math.min(tick, 16)) * 4096
            const {rgba, counts, error} = draw(surface, width, reverse, mode, progress)
            if (error) throw Error(JSON.stringify(error))
            captures.push({width, height: 7, reverse, kind: mode, tick, progress, offset, bytes: rgba.length,
              mismatch: mismatch(rgba, oracle(width, reverse, mode, progress)), counts})
            raw.set(rgba, offset)
            offset += rgba.length
          }
    }
    const aliased = draw(surface, 31, false, 0, 32600, true)
    repeated = {counts: aliased.counts, error: aliased.error,
      mismatch: mismatch(aliased.rgba, oracle(31, false, 0, 32600, true))}
    const absent = draw(surface, 31, false, 5, 32768, false, true)
    missing = {counts: absent.counts, error: absent.error}
  } finally { surface.close() }

  const control = mutation.createWebglCompositor(gl)
  let reversedChannels
  try {
    control.resize(31, 7)
    const actual = draw(control, 31, false, 5, 32768)
    if (actual.error) throw Error(JSON.stringify(actual.error))
    reversedChannels = mismatch(actual.rgba, oracle(31, false, 5, 32768))
  } finally { control.close() }

  const originalUniform = gl.getUniformLocation
  gl.getUniformLocation = function (program, name) {
    return name === 'matteTexture' ? null : originalUniform.call(this, program, name)
  }
  let unboundUniform
  const absentProgram = createWebglCompositor(gl)
  try {
    absentProgram.resize(31, 7)
    const actual = draw(absentProgram, 31, false, 5, 32768)
    unboundUniform = {counts: actual.counts, error: actual.error}
  } finally {
    absentProgram.close()
    gl.getUniformLocation = originalUniform
  }
  return {captures, raw: raw.toBase64(), repeated, missing, reversedChannels, unboundUniform}
}

// Use the shipped player, worker, WASM and packaged scene in the same page.
// The canvas read below checks opaque presentation separately from owned RGBA.
export async function exerciseTransitionSequence(playerURL, sceneURL, renderer) {
  const {renderFreejFrames} = await import(playerURL)
  const scene = {url: sceneURL}
  const canvas = (width, height) => Object.assign(document.createElement('canvas'), {width, height})
  const digest = async bytes =>
    new Uint8Array(await crypto.subtle.digest('SHA-256', bytes)).toHex()
  const width = 320, height = 192
  const demo = []
  for (const mode of ['live', 'render']) {
    const outputs = [], target = canvas(width, height)
    const result = await renderFreejFrames(scene, {renderer, canvas: target, mode, frames: 6, fps: 4, frameStatsLimit: 6,
      async write(bytes, index, seconds) { outputs.push({index, seconds, sha256: await digest(bytes)}) }})
    const displayed = target.getContext('2d').getImageData(0, 0, width, height).data
    demo.push({mode, outputs, displayed: await digest(displayed), result})
  }
  const preview = await renderFreejFrames(scene, {renderer, canvas: canvas(width, height), frames: 3, fps: 4, frameStatsLimit: 3})
  const source = `function scene(frame) {
    const a = frame.vector(g => g.clear(0x246ca5ff));
    const b = frame.vector(g => g.clear(0xcc3912ff));
    return frame.transition("native:crossfade", a, b);
  }`
  const exact = []
  const short = await renderFreejFrames({text: source}, {renderer, canvas: canvas(16, 8), frames: 3, fps: 2, frameStatsLimit: 3,
    write(bytes) { exact.push(new Uint8Array(bytes.buffer, bytes.byteOffset, bytes.byteLength).toBase64()) }})
  const masked = []
  const matteSource = source.replace('return frame.transition("native:crossfade", a, b);',
    'const gray = frame.vector(g => g.clear(0x808080ff)); return frame.transition("native:luma-matte", a, b, {matte: gray});')
  const matte = await renderFreejFrames({text: matteSource}, {renderer, canvas: canvas(16, 8), frames: 3, fps: 2, frameStatsLimit: 3,
    write(bytes) { masked.push(new Uint8Array(bytes.buffer, bytes.byteOffset, bytes.byteLength).toBase64()) }})
  const invalidSource = source.replace('scene(frame)', 'scene(frame,time)').replace('return frame.transition',
    'if (time) return frame.transition("native:luma-matte", a, b); return frame.transition')
  let written = 0, error
  try {
    await renderFreejFrames({text: invalidSource}, {renderer, canvas: canvas(16, 8), frames: 2, fps: 1, frameStatsLimit: 2,
      write() { written++ }})
  } catch (issue) { error = {message: issue.message, progress: issue.progress} }
  return {demo, preview, short, matte, exact, masked, written, error}
}

// Hold the actual worker load, forward its normal protocol, and count only
// click events handed to the scene when the first frame is requested.
export function installTransitionPlaybackProbe() {
  const NativeWorker = globalThis.Worker
  const probe = window.transitionPlaybackProbe = {loading: false, clicks: [], worker: null}
  let gate = true
  globalThis.Worker = class extends NativeWorker {
    constructor(...args) {
      super(...args)
      probe.worker = this
    }

    postMessage(data, ...transfer) {
      if (gate && data.type === 'load') {
        probe.loading = true
        probe.release = () => {
          gate = false
          super.postMessage(data, ...transfer)
        }
        return
      }
      if (data.type === 'frame')
        probe.clicks.push(...data.pointerEvents.filter(event => event.type === 'click'))
      super.postMessage(data, ...transfer)
    }
  }
  probe.fail = () => probe.worker.onerror(new ErrorEvent('error', {message: 'Transition worker failed'}))
  probe.restore = () => { globalThis.Worker = NativeWorker }
}
