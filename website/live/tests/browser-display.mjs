// Evaluated by the CLI browser harness on the packaged website's origin.
export async function exerciseAutomaticSelection(url) {
  const { createFreejPlayer } = await import(url)
  const canvas = Object.assign(document.createElement('canvas'), { width: 8, height: 8 })
  const errors = Promise.withResolvers()
  let observed = Promise.withResolvers(), frames = 0
  const player = createFreejPlayer(canvas, {
    text: 'function scene(frame) { return frame.vector(g => g.clear(0x123401ff)); }'
  }, { renderer: 'auto', fps: 60, frameStatsLimit: 4, onError: errors.reject,
    onFrame() {
      if (++frames === 2) { player.pause(); observed.resolve() }
    } })
  const timer = setTimeout(() => errors.reject(Error('Automatic renderer counters timed out')), 8000)
  try {
    player.play()
    await Promise.race([observed.promise, errors.promise])
    const first = player.frameStats()
    const firstSelection = player.rendererStatus()
    player.stop()
    observed = Promise.withResolvers()
    frames = 0
    player.play()
    await Promise.race([observed.promise, errors.promise])
    return { first, firstSelection, restarted: player.frameStats(), secondSelection: player.rendererStatus() }
  } finally { clearTimeout(timer); player.stop() }
}

export async function exerciseWorkerDisplay(url) {
  const { createFreejPlayer } = await import(url)
  const RealWorker = globalThis.Worker
  const workerURL = new URL('./worker.mjs', new URL(url, location.href))
  const blobURLs = []
  const workerBootstrap = `
    const instantiate = WebAssembly.instantiate;
    let memory;
    WebAssembly.instantiate = async (...args) => {
      const instance = await instantiate(...args);
      memory = instance.exports.memory;
      return instance;
    };
    const sample = { upload: null, uploads: 0, draws: 0, allocations: 0, readbacks: 0, shaderCompiles: 0, links: 0 };
    const gl = WebGL2RenderingContext.prototype;
    const compileShader = gl.compileShader;
    gl.compileShader = function (shader) {
      compileShader.call(this, shader);
      if (this.getShaderParameter(shader, this.COMPILE_STATUS)) sample.shaderCompiles++;
    };
    const linkProgram = gl.linkProgram;
    gl.linkProgram = function (program) {
      linkProgram.call(this, program);
      if (this.getProgramParameter(program, this.LINK_STATUS)) sample.links++;
    };
    const texSubImage2D = gl.texSubImage2D;
    gl.texSubImage2D = function (...args) {
      const pixels = args[8];
      sample.uploads++;
      sample.upload = { wasmView: pixels.buffer === memory?.buffer,
        bytes: pixels.byteLength, firstPixel: Array.from(pixels.subarray(0, 4)) };
      return texSubImage2D.apply(this, args);
    };
    const texImage2D = gl.texImage2D;
    gl.texImage2D = function (...args) { sample.allocations++; return texImage2D.apply(this, args); };
    const drawArrays = gl.drawArrays;
    gl.drawArrays = function (...args) { sample.draws++; return drawArrays.apply(this, args); };
    gl.readPixels = function () { sample.readbacks++; throw Error('Unexpected explicit worker readback'); };
    const send = self.postMessage.bind(self);
    self.postMessage = (data, ...args) => {
      if (data.type === 'frame') data.testGl = sample;
      send(data, ...args);
    };
  `

  const clients = [], bitmaps = [], snapshots = []
  let gate, release
  globalThis.Worker = class extends RealWorker {
    constructor(url, options) {
      if (url.pathname !== workerURL.pathname || url.origin !== workerURL.origin) throw Error('Unexpected worker URL')
      const testWorker = URL.createObjectURL(new Blob([
        'import ' + JSON.stringify(url.href) + ';\n', workerBootstrap
      ], { type: 'text/javascript' }))
      blobURLs.push(testWorker)
      super(testWorker, options)
      clients.push(this)
    }
    set onmessage(handler) {
      super.onmessage = event => {
        const { data } = event
        if (data.type !== 'frame') return handler(event)
        this.lastFrame = data.testGl
        if (data.bitmap) bitmaps.push(data.bitmap)
        if (gate && data.bitmap) {
          release = () => {
            release = undefined
            handler(event)
          }
          gate.resolve()
          gate = undefined
        } else handler(event)
      }
    }
    terminate() {
      this.terminated = true
      return super.terminate()
    }
  }

  const source = `
    let frameIndex = 0;
    function scene(frame) {
      const index = frameIndex++ % 3;
      if (index === 0) return frame.vector(g => g.clear(0xff00ffff));
      if (index === 2) {
        const color = frame.vector(g => g.clear(0x1870aaff));
        return frame.filter(color, 'transparency', { p1: 0 });
      }
      return frame.vector(g => {
        g.color(0xff0000ff); g.fillRect(0, 0, 2, 2);
        g.color(0x00ff00ff); g.fillRect(frame.width - 2, 0, 2, 2);
        g.color(0x0000ffff); g.fillRect(0, frame.height - 2, 2, 2);
        g.color(0xffff00ff); g.fillRect(frame.width - 2, frame.height - 2, 2, 2);
        g.color(0x1271cb7f); g.fillRect(3, 3, 2, 2);
      });
    }`
  const canvases = [], players = []
  const deadline = Promise.withResolvers()
  const timer = setTimeout(() => deadline.reject(Error('Browser display fixture timed out')), 15000)
  const wait = promise => Promise.race([promise, deadline.promise])
  const create = (size, background) => {
    const canvas = Object.assign(document.createElement('canvas'), { width: size, height: size })
    Object.assign(canvas.style, { width: '120px', height: '120px', background })
    document.body.append(canvas)
    canvases.push(canvas)
    return canvas
  }
  const capture = (context, size) => context.getImageData(0, 0, size, size).data
  async function digest(pixels) {
    return Array.from(new Uint8Array(await crypto.subtle.digest('SHA-256', pixels)),
      byte => byte.toString(16).padStart(2, '0')).join('')
  }
  function mismatch(expected, actual, size) {
    const index = expected.findIndex((value, i) => value !== actual[i])
    return index === -1 ? null : { pixel: Math.floor(index / 4), size, channel: index % 4,
      cpu: expected[index], webgl2: actual[index] }
  }
  function callerState(context) {
    return { transform: Array.from(context.getTransform().toFloat64Array()), alpha: context.globalAlpha,
      composite: context.globalCompositeOperation, filter: context.filter, shadowColor: context.shadowColor,
      blur: context.shadowBlur, offset: context.shadowOffsetX, smoothing: context.imageSmoothingEnabled }
  }
  function markerPixels(bytes, size) {
    return [[0, 0], [size - 1, 0], [0, size - 1], [size - 1, size - 1], [3, 3], [2, 2]].map(([x, y]) => {
      const offset = (y * size + x) * 4
      return Array.from(bytes.subarray(offset, offset + 4))
    })
  }
  async function drawFixture(size, renderer) {
    const canvas = create(size, renderer === 'cpu' ? 'transparent' : '#f2c469')
    const context = canvas.getContext('2d')
    context.translate(1, 3)
    context.globalAlpha = 0.25
    context.globalCompositeOperation = 'xor'
    context.filter = 'invert(1)'
    context.shadowColor = 'red'
    context.shadowBlur = 4
    context.shadowOffsetX = 12
    const before = callerState(context)
    const errors = Promise.withResolvers()
    let receipt
    const player = createFreejPlayer(canvas, { text: source }, { renderer, frameStatsLimit: 3,
      onFrame() { player.pause(); receipt.resolve() },
      onError: errors.reject })
    players.push(player)
    const pixelFrames = []
    try {
      for (let frame = 0; frame < 3; frame++) {
        receipt = Promise.withResolvers()
        player.play()
        await wait(Promise.race([receipt.promise, errors.promise]))
        const pixels = capture(context, size)
        const opaque = new OffscreenCanvas(size, size).getContext('2d')
        opaque.fillStyle = '#f2c469'
        opaque.fillRect(0, 0, size, size)
        opaque.drawImage(canvas, 0, 0)
        pixelFrames.push({ pixels, opaque: capture(opaque, size), gl: clients.at(-1).lastFrame })
      }
      return { pixelFrames, before, after: callerState(context),
        logical: [canvas.width, canvas.height], css: [canvas.offsetWidth, canvas.offsetHeight],
        status: player.rendererStatus(), stats: player.frameStats() }
    } finally { player.stop(); canvas.remove() }
  }

  async function lifecycle() {
    const canvas = create(8, '#f2c469')
    const context = canvas.getContext('2d')
    const errors = Promise.withResolvers()
    let event = Promise.withResolvers(), completeAt = 1
    const times = []
    const player = createFreejPlayer(canvas, { text: source }, { renderer: 'webgl2', frameStatsLimit: 16,
      fps: 60, duration: 0.11, loop: true,
      onFrame(seconds) {
        times.push(seconds)
        if (times.length === completeAt) { player.pause(); event.resolve() }
      },
      onError: errors.reject })
    players.push(player)
    const settle = promise => wait(Promise.race([promise, errors.promise]))
    const nextGap = async () => {
      gate = Promise.withResolvers()
      const held = gate.promise
      player.play()
      await settle(held)
    }
    await nextGap()
    const firstHeld = player.frameStats().pending.length
    player.pause()
    release()
    const afterPause = { frames: times.length, pixel: Array.from(capture(context, 8).subarray(0, 4)),
      latest: player.frameStats().latest, closed: bitmaps.at(-1).width === 0 }

    player.play()
    await settle(event.promise)
    const resumed = Array.from(capture(context, 8).subarray(0, 4))
    await nextGap()
    const secondHeld = player.frameStats().pending.length
    const old = bitmaps.at(-1)
    player.stop()

    const waiting = Promise.withResolvers()
    const replacement = createFreejPlayer(canvas, {
      text: 'function scene(frame) { return frame.vector(g => g.clear(0x182940ff)); }'
    }, { renderer: 'webgl2', onFrame() { replacement.pause(); waiting.resolve() }, onError: errors.reject })
    players.push(replacement)
    replacement.play()
    await settle(waiting.promise)
    release()
    const afterStop = { oldClosed: old.width === 0, oldWorkerTerminated: clients.at(-2).terminated === true,
      frames: times.length, pixel: Array.from(capture(context, 8).subarray(0, 4)),
      latest: player.frameStats().latest }
    replacement.stop()

    event = Promise.withResolvers()
    completeAt = 1
    times.length = 0
    player.play()
    await settle(event.promise)
    const replay = { pixel: Array.from(capture(context, 8).subarray(0, 4)), seconds: times[0],
      textureBytes: player.frameStats().latest.counts.texture_bytes, totalTextureBytes: player.frameStats().totals.texture_bytes }

    event = Promise.withResolvers()
    completeAt = 12
    player.play()
    await settle(event.promise)
    const loop = times.slice()
    player.stop()
    canvas.remove()
    return { firstHeld, secondHeld, afterPause, resumed, afterStop, replay, loop }
  }

  async function failedPresentation() {
    const canvas = create(8, 'transparent')
    const context = canvas.getContext('2d')
    const returned = Promise.withResolvers()
    let frames = 0
    context.drawImage = () => { throw Error('injected 2D presentation failure') }
    const player = createFreejPlayer(canvas, { text: source }, { renderer: 'webgl2', frameStatsLimit: 1,
      onFrame() { frames++ }, onError: returned.resolve })
    players.push(player)
    player.play()
    const error = await wait(returned.promise)
    const failed = { code: error.code, cause: error.cause.message, frames, stats: player.frameStats(),
      closed: bitmaps.at(-1).width === 0, workerTerminated: clients.at(-1).terminated === true }
    canvas.remove()
    return failed
  }

  try {
    for (const size of [8, 1024]) {
      const cpu = await drawFixture(size, 'cpu')
      const gpu = await drawFixture(size, 'webgl2')
      const frames = []
      for (const [index, frame] of cpu.pixelFrames.entries()) {
        const gl = gpu.pixelFrames[index]
        frames.push({ difference: mismatch(frame.pixels, gl.pixels, size),
          opaqueDifference: mismatch(frame.opaque, gl.opaque, size), presentedSha256: await digest(frame.pixels),
          opaqueSha256: await digest(frame.opaque), markers: markerPixels(gl.pixels, size), gl: gl.gl })
      }
      delete cpu.pixelFrames
      delete gpu.pixelFrames
      snapshots.push({ size, cpu, gpu, frames })
    }
    const playback = await lifecycle()
    const failed = await failedPresentation()
    return { snapshots, playback, failed, bitmaps: { total: bitmaps.length,
      unclosed: bitmaps.filter(bitmap => bitmap.width !== 0).length } }
  } finally {
    clearTimeout(timer)
    for (const player of players) player.stop()
    release?.()
    for (const bitmap of bitmaps) if (bitmap.width !== 0) bitmap.close()
    for (const canvas of canvases) canvas.remove()
    globalThis.Worker = RealWorker
    for (const url of blobURLs) URL.revokeObjectURL(url)
  }
}
