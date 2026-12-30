// Evaluated by the CLI browser harness on the packaged website's origin.
export async function exerciseHdBudget(workerPath) {
  const url = new URL(workerPath, location.href)
  const dimensions = { width: 1920, height: 1080, hd: true }
  const constrained = URL.createObjectURL(new Blob([`
    import ${JSON.stringify(url.href)};
    const gl = WebGL2RenderingContext.prototype;
    const getParameter = gl.getParameter;
    gl.getParameter = function(pname) {
      return pname === this.MAX_RENDERBUFFER_SIZE ? 1024 : getParameter.call(this, pname);
    };
  `], { type: 'text/javascript' }))
  const workers = []
  async function send(worker, message) {
    const pending = Promise.withResolvers()
    const timer = setTimeout(() => pending.reject(Error('HD worker message timed out: ' + message.type)), 8000)
    worker.onmessage = ({ data }) => pending.resolve(data)
    worker.onerror = error => pending.reject(Error(error.message))
    worker.postMessage(message)
    try { return await pending.promise } finally { clearTimeout(timer) }
  }
  function worker(script) {
    const instance = new Worker(script, { type: 'module' })
    workers.push(instance)
    return instance
  }
  const command = 'function scene(f, t) { const seed = f.pointerEvents[0]?.x ?? 0;'
    + 'const inputs = Array.from({length: t ? 8 : 2}, (_, i) => f.source(seed + i + 1));'
    + 'return inputs.reduce((a, b) => f.over(a, b, 0.5)); }'
  try {
    const refused = await send(worker(constrained), { type: 'select-renderer', renderer: 'webgl2', ...dimensions })
    const gpu = worker(url), cpu = worker(url)
    const selected = await send(gpu, { type: 'select-renderer', renderer: 'webgl2', ...dimensions })
    const load = { type: 'load', source: command, frameStats: true, ...dimensions }
    const [gpuReady, cpuReady] = await Promise.all([send(gpu, load), send(cpu, load)])
    if (gpuReady.type !== 'ready' || cpuReady.type !== 'ready')
      throw Error(JSON.stringify({ gpuReady, cpuReady }))
    const frames = []
    for (const seconds of [0, 1, 0]) {
      const request = { type: 'frame', frameId: frames.length + 1, seconds,
        pointerEvents: [{ type: 'pointermove', x: frames.length, y: 1, pointerId: 1, pointerType: 'mouse' }],
        outputs: { display: true, ownedPixels: true } }
      const samples = await Promise.all([send(gpu, request), send(cpu, request)])
      try {
        frames.push(await Promise.all(samples.map(async sample => {
          if (sample.type !== 'frame') throw Error(JSON.stringify(sample))
          const hash = [...new Uint8Array(await crypto.subtle.digest('SHA-256', sample.pixels))]
            .map(byte => byte.toString(16).padStart(2, '0')).join('')
          return { hash, counts: sample.counts, memory: sample.memory,
            bitmap: sample.bitmap && [sample.bitmap.width, sample.bitmap.height] }
        })))
      } finally { for (const sample of samples) sample.bitmap?.close() }
    }
    return { selected, refused, gpuReady: gpuReady.memory, cpuReady: cpuReady.memory, frames }
  } finally {
    for (const instance of workers) instance.terminate()
    URL.revokeObjectURL(constrained)
  }
}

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
  const OriginalWorker = globalThis.Worker
  globalThis.Worker = class extends OriginalWorker {
    postMessage(data, ...transfer) {
      // Reports and policy conditions are not inputs to the packaged worker.
      if (data.type === 'select-renderer' && data.renderer === 'auto')
        data = { ...data, environment: { gpuEnabled: false }, report: { version: 1 } }
      return super.postMessage(data, ...transfer)
    }
  }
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
  } finally {
    globalThis.Worker = OriginalWorker
    clearTimeout(timer)
    player.stop()
  }
}

export async function exerciseWorkerDisplay(url, demoURL) {
  const { createFreejPlayer } = await import(url)
  const RealWorker = globalThis.Worker
  const workerURL = new URL('./worker.mjs', new URL(url, location.href))
  const blobURLs = []
  let corruptGraph = false
  const workerBootstrap = `
    const instantiate = WebAssembly.instantiate;
    let memory;
    WebAssembly.instantiate = async (...args) => {
      const instance = await instantiate(...args);
      const exports = instance.exports;
      memory = exports.memory;
      return { exports: { ...exports,
        freej_frame_graph(...input) {
          const offset = exports.freej_frame_graph(...input);
          if (offset) {
            const header = new DataView(memory.buffer, offset);
            sample.graphFrames++;
            sample.graph = { version: header.getUint32(0, true), nodes: header.getUint32(4, true) };
            if (corruptGraph) header.setUint32(0, 0, true);
          }
          return offset;
        },
        freej_frame_pixels() {
          sample.materializations++;
          return exports.freej_frame_pixels();
        }
      } };
    };
    const sample = { upload: null, uploads: 0, draws: 0, compositionDraws: 0, allocations: 0, readbacks: 0,
      shaderCompiles: 0, links: 0, graph: null, graphFrames: 0, materializations: 0, feedback: 0, integerTargets: true,
      fences: 0, releasedFences: 0 };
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
    const texStorage2D = gl.texStorage2D;
    gl.texStorage2D = function (...args) {
      sample.allocations++;
      sample.integerTargets &&= args[2] === this.RGBA8UI;
      return texStorage2D.apply(this, args);
    };
    const drawArrays = gl.drawArrays;
    const fenceSync = gl.fenceSync;
    gl.fenceSync = function (...args) { sample.fences++; return fenceSync.apply(this, args); };
    const deleteSync = gl.deleteSync;
    gl.deleteSync = function (...args) { sample.releasedFences++; return deleteSync.apply(this, args); };
    gl.drawArrays = function (...args) {
      sample.draws++;
      if (this.getParameter(this.DRAW_FRAMEBUFFER_BINDING)) {
        sample.compositionDraws++;
        const target = this.getFramebufferAttachmentParameter(this.DRAW_FRAMEBUFFER,
          this.COLOR_ATTACHMENT0, this.FRAMEBUFFER_ATTACHMENT_OBJECT_NAME);
        const previous = this.getParameter(this.ACTIVE_TEXTURE);
        for (const binding of [this.TEXTURE0, this.TEXTURE1]) {
          this.activeTexture(binding);
          if (target === this.getParameter(this.TEXTURE_BINDING_2D)) sample.feedback++;
        }
        this.activeTexture(previous);
      }
      return drawArrays.apply(this, args);
    };
    gl.readPixels = function () { sample.readbacks++; throw Error('Unexpected explicit worker readback'); };
    const send = self.postMessage.bind(self);
    self.postMessage = (data, ...args) => {
      if (data.type === 'frame' || data.type === 'error') data.testGl = sample;
      send(data, ...args);
    };
  `

  const clients = [], bitmaps = [], snapshots = []
  let gate, release
  globalThis.Worker = class extends RealWorker {
    shutdown = Promise.withResolvers()
    constructor(url, options) {
      if (url.pathname !== workerURL.pathname || url.origin !== workerURL.origin) throw Error('Unexpected worker URL')
      const testWorker = URL.createObjectURL(new Blob([
        'import ' + JSON.stringify(url.href) + ';\nconst corruptGraph = ' + corruptGraph + ';\n', workerBootstrap
      ], { type: 'text/javascript' }))
      blobURLs.push(testWorker)
      super(testWorker, options)
      clients.push(this)
    }
    postMessage(data, ...args) {
      if (data.type === 'close') this.shutdownRequested = true
      return super.postMessage(data, ...args)
    }
    set onmessage(handler) {
      super.onmessage = event => {
        const { data } = event
        if (data.type === 'closed') {
          handler(event)
          this.shutdown.resolve(data.resources)
          return
        }
        if (data.type === 'error') this.lastError = data.testGl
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
      const markers = frame.vector(g => {
        g.color(0xff0000ff); g.fillRect(0, 0, 2, 2);
        g.color(0x00ff00ff); g.fillRect(frame.width - 2, 0, 2, 2);
        g.color(0x0000ffff); g.fillRect(0, frame.height - 2, 2, 2);
        g.color(0xffff00ff); g.fillRect(frame.width - 2, frame.height - 2, 2, 2);
        g.color(0x1271cb7f); g.fillRect(3, 3, 2, 2);
      });
      return frame.over(markers, markers, 0);
    }`
  const canvases = [], players = []
  const deadline = Promise.withResolvers()
  const timer = setTimeout(() => deadline.reject(Error('Browser display fixture timed out')), 18000)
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
  async function drawFixture(size, renderer, script = source, ticks = 3) {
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
    const player = createFreejPlayer(canvas, { text: script }, { renderer, frameStatsLimit: ticks,
      onFrame() { player.pause(); receipt.resolve() },
      onError: errors.reject })
    players.push(player)
    const pixelFrames = []
    try {
      for (let frame = 0; frame < ticks; frame++) {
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

  async function compare(size, script) {
    const cpu = await drawFixture(size, 'cpu', script)
    const gpu = await drawFixture(size, 'webgl2', script)
    const frames = []
    for (const [index, frame] of cpu.pixelFrames.entries()) {
      const observed = gpu.pixelFrames[index]
      frames.push({ difference: mismatch(frame.pixels, observed.pixels, size),
        opaqueDifference: mismatch(frame.opaque, observed.opaque, size), presentedSha256: await digest(frame.pixels),
        opaqueSha256: await digest(frame.opaque), markers: markerPixels(observed.pixels, size), gl: observed.gl })
    }
    delete cpu.pixelFrames
    delete gpu.pixelFrames
    return { size, cpu, gpu, frames }
  }

  async function demo() {
    const scene = await (await fetch(demoURL)).text()
    const expression = 'return frame.over(background, filtered)'
    if (scene.split(expression).length !== 2) throw Error('Could not locate the packaged demo composition')
    const controlled = script => script.replace('function scene(', 'function show(') + `
      let demoTick = 0;
      function scene(frame) { return show(frame, [0.25, 1.25, 1.75][demoTick++]); }
    `
    const original = controlled(scene)
    const chain = controlled(scene.replace(expression,
      'return frame.over(frame.over(background, filtered, 0.499999999), filtered, 0.625)'))
    return { original: await compare(160, original), chain: await compare(160, chain) }
  }

  async function mixedSources() {
    return compare(8, `
      const svg = new SvgAsset('<svg xmlns="http://www.w3.org/2000/svg" width="8" height="8"><rect id="paper" width="8" height="8" fill="#24ab60"/></svg>');
      let tick = 0;
      function scene(frame) {
        svg.byId("paper").setFill(tick++ % 2 ? "#1282a2" : "#24ab60");
        const art = frame.svg(svg);
        const ink = frame.vector(g => {
          g.color(0xff00217f); g.fillRect(0, 0, 4, 4);
          g.color(0x5782ff8f); g.fillRect(4, 4, 4, 4);
        });
        const filtered = frame.filter(ink, "brightness", { p1: 0.75 });
        const shared = frame.over(art, filtered, 0.72);
        const branch = frame.over(shared, ink, 0.5);
        return frame.over(branch, shared, 0.31);
      }
    `)
  }

  async function linearModes() {
    return compare(8, `
      let tick = 0;
      function scene(frame) {
        const background = frame.vector(g => g.clear(0x24ab60ff));
        const paint = frame.vector(g => {
          g.color(0xff0021ff); g.fillRect(0, 0, 4, 4);
          g.color(0x5782ff8f); g.fillRect(4, 4, 4, 4);
        });
        const hidden = frame.filter(paint, "transparency", { p1: 0 });
        const added = frame.blend("add", hidden, background, 128, [tick++, -2, 6, 8]);
        const subtracted = frame.blend("subtract", added, background, 128);
        const difference = frame.blend("difference", subtracted, paint);
        const multiplied = frame.blend("multiply", paint, difference, 128);
        return frame.over(multiplied, paint, 0.25);
      }
    `)
  }

  async function budgetFallback() {
    const { pixelFrames: [frame], stats } = await drawFixture(1024, 'webgl2', `
      let evaluations = 0;
      function scene(frame) {
        if (++evaluations !== 1) throw Error("The CPU fallback evaluated the scene twice");
        const inputs = [];
        for (let i = 0; i < 8; ++i) inputs.push(frame.vector(g => g.clear(0x123400ff + (i << 8))));
        const modes = ["add", "subtract", "difference", "multiply", "add", "subtract", "difference"];
        const blended = inputs.reduce((a, b, i) => frame.blend(modes[i - 1], b, a));
        return frame.over(blended, inputs[7], 0);
      }
    `, 1)
    return { pixel: Array.from(frame.pixels.subarray(0, 4)), gl: frame.gl, counts: stats.latest.counts }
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
    if (clients.at(-2).shutdownRequested) await settle(clients.at(-2).shutdown.promise)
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
    if (clients.at(-1).shutdownRequested) await wait(clients.at(-1).shutdown.promise)
    const failed = { code: error.code, cause: error.cause.message, frames, stats: player.frameStats(),
      closed: bitmaps.at(-1).width === 0, workerTerminated: clients.at(-1).terminated === true }
    canvas.remove()
    return failed
  }

  async function rejectedGraph() {
    const canvas = create(8, 'transparent')
    const returned = Promise.withResolvers()
    let frames = 0
    const player = createFreejPlayer(canvas, { text: source }, { renderer: 'webgl2', frameStatsLimit: 1,
      onFrame() { frames++; returned.resolve(Error('A malformed frame graph was presented')) },
      onError: returned.resolve })
    players.push(player)
    corruptGraph = true
    try {
      player.play()
      const error = await wait(returned.promise)
      const fixture = document.createElement('div')
      fixture.id = 'invalid-frame-graph'
      const status = document.createElement('output')
      status.textContent = error.message
      fixture.append(canvas, status)
      document.body.append(fixture)
      return { message: error.message, frames, stats: player.frameStats(), gl: clients.at(-1).lastError,
        pixel: Array.from(canvas.getContext('2d').getImageData(0, 0, 1, 1).data) }
    } finally { corruptGraph = false }
  }

  try {
    for (const size of [8, 1024]) snapshots.push(await compare(size))
    const demos = await demo()
    const mixed = await mixedSources()
    const linear = await linearModes()
    const fallback = await budgetFallback()
    const playback = await lifecycle()
    const failed = await failedPresentation()
    const rejected = await rejectedGraph()
    return { snapshots, demos, mixed, linear, fallback, playback, failed, rejected, bitmaps: { total: bitmaps.length,
      unclosed: bitmaps.filter(bitmap => bitmap.width !== 0).length } }
  } finally {
    clearTimeout(timer)
    for (const player of players) player.stop()
    release?.()
    for (const bitmap of bitmaps) if (bitmap.width !== 0) bitmap.close()
    for (const canvas of canvases) if (!canvas.closest('#invalid-frame-graph')) canvas.remove()
    globalThis.Worker = RealWorker
    for (const url of blobURLs) URL.revokeObjectURL(url)
  }
}
