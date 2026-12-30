// Evaluated by the CLI browser harness. Faults wrap real worker WebGL calls,
// while the shipped worker receives its normal playback protocol.
export async function exerciseRecovery(playerURL, install) {
  const { openWorker, dispose } = install(playerURL)
  const actors = []
  const source = `
    let calls = 0, getters = 0;
    function scene(frame, seconds) {
      const step = Math.round(seconds * 60);
      if (++calls !== step || frame.pointerEvents.length !== 1 || frame.pointerEvents[0].x !== step)
        throw Error("duplicate scene evaluation or pointer delivery");
      const base = frame.vector(g => g.clear(0x102000ff + (step % 200) * 256));
      const history = frame.filter(base, "delay0r", { get p1() {
        if (++getters !== step) throw Error("duplicate parameter evaluation");
        return 0.035;
      } });
      const mark = frame.vector(g => {
        g.color(0x65ef807f); g.fillRect(step % 8, 2, 3, 5);
      });
      const bright = frame.color("native:brightness", history, { amount: 0.125 });
      const contrast = frame.color("native:contrast", bright, { amount: 1.25 });
      const grade = frame.color("native:saturation", contrast, { amount: 0.75 });
      const keyed = frame.color("native:chroma-key", mark, {
        key: [0.35, 0.85, 0.45], threshold: 0.05, softness: 0.1
      });
      const moving = frame.transition("native:crossfade", grade, keyed, {duration: 2});
      return frame.over(base, frame.over(moving, keyed, 0.75));
    }
  `
  const context = new OffscreenCanvas(8, 8).getContext('2d')
  const frames = []
  const stages = [
    ['before-upload', 'webgl2-context-lost'],
    ['between-passes', 'webgl2-context-lost'],
    ['before-publication', 'webgl2-context-lost'],
    ['draw-error', 'webgl2-draw'],
    ['fence-timeout', 'webgl2-timeout']
  ]
  const client = (name, options) => {
    const worker = openWorker(options)
    const queued = [], waiting = []
    let failure
    worker.onmessage = ({ data }) => {
      const i = waiting.findIndex(entry => entry.match(data))
      if (i < 0) queued.push(data)
      else waiting.splice(i, 1)[0].resolve(data)
    }
    worker.onerror = event => {
      failure = Error(name + ': ' + event.message)
      for (const entry of waiting.splice(0)) entry.reject(failure)
    }
    function receive(type, frameId) {
      const match = data => (data.type === type || data.type === 'error') &&
        (frameId === undefined || frameId === data.frameId)
      const index = queued.findIndex(match)
      if (index >= 0) return Promise.resolve(queued.splice(index, 1)[0])
      if (failure) return Promise.reject(failure)
      return new Promise((resolve, reject) => waiting.push({ match, resolve, reject }))
    }
    const request = (data, reply) => {
      const result = receive(reply, data.frameId)
      worker.postMessage(data)
      return result
    }
    const actor = { worker, request, receive, close() {
      worker.terminate()
      for (const data of queued) data.bitmap?.close()
      for (const entry of waiting.splice(0)) entry.reject(Error('The browser probe closed the worker'))
    } }
    actors.push(actor)
    return actor
  }
  const selected = (actor, width = 8, renderer = 'webgl2') =>
    actor.request({ type: 'select-renderer', renderer, width, height: 8 }, 'renderer')
  const load = actor => actor.request({ type: 'load', source, width: 8, height: 8, frameStats: true }, 'ready')
  const next = (actor, frameId, outputs) => actor.request({ type: 'frame', frameId, seconds: frameId / 60, outputs,
    pointerEvents: [{ type: 'click', x: frameId, y: 1 }] }, 'frame')
  const arm = (actor, fault) => actor.request({ type: 'test-arm', fault }, 'test-armed')

  function pixels(frame, hold = false) {
    if (frame.type !== 'frame') throw Error(frame.message)
    if (!frame.bitmap) return frame.pixels
    try {
      context.globalCompositeOperation = 'copy'
      context.drawImage(frame.bitmap, 0, 0)
      return context.getImageData(0, 0, 8, 8).data
    } finally { if (!hold) frame.bitmap.close() }
  }
  function compare(frame, oracle, hold = false) {
    const bytes = pixels(frame, hold)
    const expected = pixels(oracle)
    if (bytes?.length !== expected?.length || bytes?.length !== 8 * 8 * 4)
      throw Error(`Recovered frame ${frame.frameId} has incorrect byte extent`)
    const first = expected.findIndex((value, i) => value !== bytes[i])
    if (first >= 0) throw Error(`Recovered frame ${frame.frameId} mismatch at byte ${first}`)
    return Array.from(bytes.subarray(0, 4))
  }
  const deadline = Promise.withResolvers()
  const timer = setTimeout(() => deadline.reject(Error('Recovery browser fixture timed out')), 15000)
  async function run() {
    const gpu = client('recovering worker')
    const cpu = client('CPU reference')
    const peer = client('second player', { allowReadback: true })
    const peerCpu = client('second player CPU reference')
    const limited = client('low limits', { maxTexture: 4 })
    const selections = await Promise.all([selected(gpu), selected(peer), selected(limited), selected(limited, 8, 'auto')])
    for (const actor of [gpu, cpu, peer, peerCpu]) {
      const ready = await load(actor)
      if (ready.type !== 'ready') throw Error(ready.message)
    }
    let id = 1
    const held = await next(gpu, id)
    if (!held.bitmap) throw Error('The initial frame did not use WebGL')
    try {
      const initial = compare(held, await next(cpu, id), true)
      const initialBytes = pixels(held, true).slice()
      let supported = true
      for (const [fault, code] of stages) {
        const armed = await arm(gpu, fault)
        if (fault.includes('pass') || fault.includes('upload') || fault.includes('publication')) {
          if (!armed.lossSupported) { supported = false; continue }
        }
        ++id
        const requests = [next(gpu, id), next(cpu, id)]
        if (fault === 'before-upload') requests.push(next(peer, 1))
        const [recovered, expected, other] = await Promise.all(requests)
        const pixel = compare(recovered, expected)
        if (recovered.recovery?.code !== code || recovered.bitmap || recovered.test.evaluations !== id)
          throw Error(`Wrong recovery from ${fault}: ${JSON.stringify(recovered.recovery)}`)
        let isolated
        if (other) {
          isolated = { pixel: compare(other, await next(peerCpu, 1)), recovery: other.recovery,
            resources: other.resources, evaluations: other.test.evaluations }
        }
        if (code === 'webgl2-context-lost') {
          await gpu.receive('test-lost')
          gpu.worker.postMessage({ type: 'test-restore' })
          await gpu.receive('test-restored')
        }
        const heldDrain = []
        const drainFrames = fault === 'fence-timeout' ? 4 : Number(fault === 'draw-error')
        let drain
        if (drainFrames) {
          await arm(gpu, 'drain-hold')
          for (let i = 0; i < drainFrames; ++i) {
            ++id
            const draining = await next(gpu, id)
            const pixel = compare(draining, await next(cpu, id))
            const { counts, resources, test } = draining
            if (draining.recovery?.code !== 'webgl2-draining' || draining.bitmap ||
                counts.scene_calls !== 1 || counts.plugin_updates !== 1 || counts.fallbacks !== 1 ||
                counts.draw_passes !== 0 || counts.upload_calls !== 0 || counts.download_calls !== 0 ||
                test.evaluations !== id || test.fences !== 1 || test.allocations !== recovered.test.allocations ||
                !resources.retiredFence || resources.pendingFence || resources.epoch !== recovered.resources.epoch ||
                resources.textureBytes !== recovered.resources.textureBytes)
              throw Error('A stalled fence did not preserve the retired epoch after ' + fault)
            heldDrain.push({ pixel, counts: draining.counts, resources: draining.resources, test: draining.test })
          }
          await arm(gpu, null)
          // Wait for the real retired fence without consuming another scene tick.
          // A fast driver may already have signalled it when the hold is lifted.
          drain = await gpu.request({ type: 'test-drain', finish: false }, 'test-drained')
          if (drain.signalCount !== 1) throw Error('Retired fence did not signal after ' + fault)
        }
        ++id
        const restored = await next(gpu, id)
        if (!restored.bitmap || restored.recovery || restored.resources.pendingFence ||
            restored.resources.retiredFence || restored.test.fences)
          throw Error('Restored worker did not resume device presentation after ' + fault + ': ' +
            JSON.stringify({ recovery: restored.recovery, resources: restored.resources }))
        const restoredPixel = compare(restored, await next(cpu, id))
        frames.push({ fault, recovered: { pixel, counts: recovered.counts, resources: recovered.resources, test: recovered.test },
          restored: { pixel: restoredPixel, counts: restored.counts, resources: restored.resources, test: restored.test },
          isolated, heldDrain, drain })
      }

      const steady = []
      for (let i = 0; i < 240; ++i) {
        ++id
        const result = await next(gpu, id)
        if (!result.bitmap || result.recovery || result.counts.scene_calls !== 1)
          throw Error('The steady loop left the device route')
        result.bitmap.close()
        steady.push({ bytes: result.resources.textureBytes, pending: result.resources.pendingFence,
          textures: result.test.textures, fences: result.test.fences, allocations: result.test.allocations })
      }
      const heldBytes = pixels(held, true)
      if (initialBytes.some((value, i) => value !== heldBytes[i]))
        throw Error('A held consumer observed pixels from a later frame')
      const stillHeld = Array.from(heldBytes.subarray(0, 4))
      // Shutdown while a real fence is outstanding. A duplicate request for
      // that tick cannot enter the scene or satisfy another frame.
      await arm(gpu, 'hold-fence')
      const pendingId = ++id
      gpu.worker.postMessage({ type: 'frame', frameId: pendingId, seconds: pendingId / 60,
        pointerEvents: [{ type: 'click', x: pendingId, y: 1 }] })
      await gpu.receive('test-fence-held')
      gpu.worker.postMessage({ type: 'frame', frameId: pendingId, seconds: pendingId / 60, pointerEvents: [] })
      const owned = { display: true, ownedPixels: true }
      const [writer, reference] = await Promise.all([next(peer, 2, owned), next(peerCpu, 2, owned)])
      writer.bitmap?.close()
      if (!writer.bitmap || writer.recovery || !writer.pixels || !reference.pixels ||
          writer.pixels.length !== reference.pixels.length ||
          writer.pixels.some((byte, i) => byte !== reference.pixels[i]))
        throw Error('A stalled peer changed or delayed the indexed writer observation: ' + JSON.stringify(writer.recovery))
      const peerObservation = { counts: writer.counts, evaluations: writer.test.evaluations, resources: writer.resources,
        rgba: Uint8Array.from(writer.pixels).toBase64(), cpuRgba: Uint8Array.from(reference.pixels).toBase64() }
      const receipts = await Promise.all([
        gpu.request({ type: 'close' }, 'closed'), peer.request({ type: 'close' }, 'closed')
      ])
      return { supported, selections, frames, initial, stillHeld, steady, receipts, pendingId, peerObservation }
    } finally { held.bitmap?.close() }
  }
  try { return await Promise.race([run(), deadline.promise]) }
  finally {
    clearTimeout(timer)
    for (const actor of actors) actor.close()
    dispose()
  }
}

export function installRecoveryWorker(playerURL) {
  const workerURL = new URL('./worker.mjs', new URL(playerURL, location.href))
  const WorkerClass = globalThis.Worker
  const urls = []

  function bootstrap(options) {
    const production = self.onmessage
    const send = self.postMessage.bind(self)
    let context, extension, fault = options.fault, currentFrame = 0, fired = false
    const limits = options.maxTexture
    let evaluations = 0, materializations = 0, closedBitmaps = 0, allocations = 0, waits = 0
    let frameBytes = 0, submitted = false, transferReservations = 0
    let frameUploads = 0, frameDraws = 0, failedLinks = 0
    const tracked = { textures: new Set(), programs: new Set(), framebuffers: new Set(), fences: new Set() }
    const gl = WebGL2RenderingContext.prototype
    const Clamped = Uint8ClampedArray
    globalThis.Uint8ClampedArray = new Proxy(Clamped, {
      construct(target, args, newTarget) {
        if (context && typeof args[0] === 'number' && args[0] === frameBytes) {
          if (submitted) throw Error('A recovery transfer buffer was allocated after WebGL submission')
          transferReservations++
        }
        return Reflect.construct(target, args, newTarget)
      }
    })
    const slicePixels = Clamped.prototype.slice
    Clamped.prototype.slice = function (...args) {
      if (context && submitted && this.byteLength === frameBytes)
        throw Error('A recovery transfer buffer was sliced after WebGL submission')
      return slicePixels.apply(this, args)
    }

    const getContext = OffscreenCanvas.prototype.getContext
    OffscreenCanvas.prototype.getContext = function (...args) {
      const result = getContext.apply(this, args)
      if (args[0] === 'webgl2' && result) {
        context = result
        extension = result.getExtension('WEBGL_lose_context')
        this.addEventListener('webglcontextlost', () => send({ type: 'test-lost' }))
        this.addEventListener('webglcontextrestored', () => send({ type: 'test-restored' }))
      }
      return result
    }
    const getParameter = gl.getParameter
    gl.getParameter = function (name) {
      if (options.rejectByteReadback && name === this.IMPLEMENTATION_COLOR_READ_TYPE) return this.UNSIGNED_INT
      return limits && name === this.MAX_TEXTURE_SIZE ? limits : getParameter.call(this, name)
    }
    for (const [create, remove, set] of [
      ['createTexture', 'deleteTexture', tracked.textures], ['createProgram', 'deleteProgram', tracked.programs],
      ['createFramebuffer', 'deleteFramebuffer', tracked.framebuffers], ['fenceSync', 'deleteSync', tracked.fences]
    ]) {
      const make = gl[create], drop = gl[remove]
      gl[create] = function (...args) {
        if (create === 'createTexture' && fire('allocation')) return null
        const resource = make.apply(this, args)
        if (resource) {
          set.add(resource)
          if (create === 'createTexture') allocations++
        }
        return resource
      }
      gl[remove] = function (resource) { set.delete(resource); return drop.call(this, resource) }
    }
    const instantiate = WebAssembly.instantiate
    WebAssembly.instantiate = async (...args) => {
      const { exports } = await instantiate(...args)
      return { exports: { ...exports, freej_frame_graph(...input) {
        evaluations++
        if (options.disableAuditedEffects) input[2] = 0
        return exports.freej_frame_graph(...input)
      }, freej_frame_pixels() {
        materializations++
        return exports.freej_frame_pixels()
      } } }
    }
    function fire(name) {
      if (currentFrame && fault === name && !fired) { fired = true; return true }
      return false
    }
    const upload = gl.texSubImage2D
    gl.texSubImage2D = function (...args) {
      if (currentFrame) { submitted = true; frameUploads++ }
      if (fire('before-upload')) extension.loseContext()
      return upload.apply(this, args)
    }
    const draw = gl.drawArrays
    gl.drawArrays = function (mode, first, count) {
      if (fire('draw-error')) return draw.call(this, mode, first, -1)
      const value = draw.call(this, mode, first, count)
      if (currentFrame) frameDraws++
      if (getParameter.call(this, this.DRAW_FRAMEBUFFER_BINDING) && fire('between-passes')) extension.loseContext()
      return value
    }
    const shaderSource = gl.shaderSource
    gl.shaderSource = function (shader, source) {
      if (source.includes('uniform uvec3 solidPhaseValue;') && fire('generator-link')) {
        // Keep the fragment shader valid on its own and introduce an active
        // input missing from the paired vertex shader so the real link fails.
        source = source.replace('uniform uvec3 solidPhaseValue;',
          'uniform uvec3 solidPhaseValue;\nin vec2 missingGeneratorVarying;')
          .replace('uint phase = solidPhaseValue.y;',
            'uint phase = solidPhaseValue.y + uint(missingGeneratorVarying.x);')
      }
      return shaderSource.call(this, shader, source)
    }
    const linkProgram = gl.linkProgram
    gl.linkProgram = function (program) {
      linkProgram.call(this, program)
      if (currentFrame && !this.getProgramParameter(program, this.LINK_STATUS)) failedLinks++
    }
    const takeBitmap = OffscreenCanvas.prototype.transferToImageBitmap
    OffscreenCanvas.prototype.transferToImageBitmap = function () {
      const bitmap = takeBitmap.call(this)
      if (fire('before-publication')) extension.loseContext()
      return bitmap
    }
    const releaseBitmap = ImageBitmap.prototype.close
    ImageBitmap.prototype.close = function () { closedBitmaps++; return releaseBitmap.call(this) }
    const wait = gl.clientWaitSync
    gl.clientWaitSync = function (...args) {
      if (currentFrame) submitted = true
      if (currentFrame && ['fence-timeout', 'hold-fence', 'drain-hold'].includes(fault)) {
        if (++waits === 1 && fault === 'hold-fence') send({ type: 'test-fence-held' })
        return this.TIMEOUT_EXPIRED
      }
      return wait.apply(this, args)
    }
    let readbacks = 0
    const readPixels = gl.readPixels
    gl.readPixels = function (...args) {
      if (!options.allowReadback) throw Error('The playback worker read back a framebuffer')
      readbacks++
      return readPixels.apply(this, args)
    }

    self.onmessage = async event => {
      const { data } = event
      if (data.type === 'test-arm') {
        fault = data.fault
        fired = false
        waits = 0
        send({ type: 'test-armed', lossSupported: Boolean(extension) })
      } else if (data.type === 'test-restore') {
        if (context?.isContextLost()) extension.restoreContext()
      } else if (data.type === 'test-drain') {
        // A retired fence can still report TIMEOUT_EXPIRED after finish()
        // until this worker returns to the event loop.
        if (data.finish !== false) context.finish()
        const deadline = performance.now() + 2000
        let signalCount = 0
        for (const fence of tracked.fences) {
          while (tracked.fences.has(fence)) {
            const status = wait.call(context, fence, 0, 0)
            if (status === context.ALREADY_SIGNALED || status === context.CONDITION_SATISFIED) {
              signalCount++
              break
            }
            if (status !== context.TIMEOUT_EXPIRED || performance.now() >= deadline) {
              send({ type: 'error', message: 'Test WebGL fence did not finish draining' })
              return
            }
            await new Promise(resolve => setTimeout(resolve, 10))
          }
        }
        send({ type: 'test-drained', signalCount })
      } else {
        if (data.type === 'load') frameBytes = data.width * data.height * 4
        if (data.type === 'frame') {
          currentFrame = data.frameId; submitted = false; frameUploads = frameDraws = 0
        }
        return production(event)
      }
    }
    self.postMessage = (data, ...args) => {
      if (data.type === 'frame' || data.type === 'closed') {
        data.test = { evaluations, materializations, closedBitmaps, allocations, waits, transferReservations, readbacks,
          textures: tracked.textures.size, programs: tracked.programs.size,
          framebuffers: tracked.framebuffers.size, fences: tracked.fences.size, frameUploads, frameDraws, failedLinks }
        if (fired || fault === 'fence-timeout') fault = null
      }
      send(data, ...args)
    }
  }

  function openWorker(options = {}) {
    const source = 'import ' + JSON.stringify(workerURL.href) + ';\n' +
      '(' + bootstrap + ')(' + JSON.stringify(options) + ');'
    const url = URL.createObjectURL(new Blob([source], { type: 'text/javascript' }))
    urls.push(url)
    return new WorkerClass(url, { type: 'module' })
  }
  return { openWorker, dispose: () => { for (const url of urls) URL.revokeObjectURL(url) } }
}

export async function showRecoveredPlayer(playerURL, install) {
  const { createFreejPlayer } = await import(playerURL)
  const { openWorker, dispose } = install(playerURL)
  const original = globalThis.Worker
  const panel = document.createElement('section')
  Object.assign(panel.style, { position: 'fixed', inset: '12px auto auto 12px', padding: '12px', background: 'white',
    color: '#131b29', zIndex: '1000', border: 'solid 1px #131b29', width: 'min(320px, 85vw)' })
  const canvas = Object.assign(document.createElement('canvas'), { width: 8, height: 8 })
  Object.assign(canvas.style, { width: '160px', height: '160px', imageRendering: 'pixelated', display: 'block' })
  const status = document.createElement('output')
  panel.append(canvas, status)
  document.body.append(panel)
  let actor, peerWorker, received, closed, peerClosed, frames = 0
  const lost = Promise.withResolvers(), restored = Promise.withResolvers(), failed = Promise.withResolvers()
  globalThis.Worker = class {
    constructor() {
      if (actor) {
        peerWorker = openWorker()
        peerWorker.addEventListener('message', ({ data }) => {
          if (data.type === 'closed') peerClosed?.resolve(data.resources)
        })
        return peerWorker
      }
      actor = openWorker({ fault: 'before-publication' })
      actor.addEventListener('message', ({ data }) => {
        if (data.type === 'test-lost') lost.resolve()
        if (data.type === 'test-restored') restored.resolve()
        if (data.type === 'closed') closed?.resolve(data.resources)
      })
      return actor
    }
  }
  const player = createFreejPlayer(canvas, { text: `
    let frameIndex = 0;
    function scene(frame) {
      const base = frame.vector(g => g.clear(++frameIndex === 1 ? 0x112233ff : 0x2a8862ff));
      const ink = frame.vector(g => { g.color(0xffb451ff); g.fillRect(2, 2, 4, 4); });
      const bright = frame.color("native:brightness", base, { amount: 16 / 255 });
      return frame.over(frame.over(bright, ink, 0.5), ink, 0.5);
    }
  ` }, { renderer: 'webgl2', frameStatsLimit: 2, onError: failed.reject, onFrame() {
    frames++
    player.pause()
    const observation = player.rendererStatus()
    status.textContent = observation.recovery ? 'Frame recovered on CPU after WebGL context loss' : 'WebGL 2 restored';
    const pixel = Array.from(canvas.getContext('2d').getImageData(0, 0, 1, 1).data)
    received.resolve({ frames, pixel, status: observation, counts: player.frameStats().latest.counts })
  } })
  const peerCanvas = Object.assign(document.createElement('canvas'), { width: 8, height: 8 })
  const peerFrame = Promise.withResolvers()
  const peer = createFreejPlayer(peerCanvas, {
    text: 'function scene(frame) { return frame.vector(g => g.clear(0x7432a2ff)); }'
  }, { renderer: 'webgl2', onError: peerFrame.reject, onFrame() {
    peer.pause()
    peerFrame.resolve({ pixel: Array.from(peerCanvas.getContext('2d').getImageData(0, 0, 1, 1).data),
      status: peer.rendererStatus() })
  } })
  async function step() {
    received = Promise.withResolvers()
    player.play()
    return Promise.race([received.promise, failed.promise])
  }
  try {
    const mainFrame = step()
    peer.play()
    const [first, other] = await Promise.all([mainFrame, peerFrame.promise])
    await lost.promise
    globalThis.freejFinishRecovery = async () => {
      actor.postMessage({ type: 'test-restore' })
      await restored.promise
      return step()
    }
    globalThis.freejCloseRecovery = async () => {
      closed = Promise.withResolvers()
      peerClosed = Promise.withResolvers()
      player.stop()
      peer.stop()
      const [resources, peerResources] = await Promise.all([closed.promise, peerClosed.promise])
      panel.remove()
      dispose()
      delete globalThis.freejFinishRecovery
      delete globalThis.freejCloseRecovery
      return { resources, peerResources }
    }
    return { ...first, peer: other }
  } finally { globalThis.Worker = original }
}

export async function verifyPlayerResize(playerURL) {
  const { createFreejPlayer } = await import(playerURL)
  const canvas = Object.assign(document.createElement('canvas'), { width: 8, height: 8 })
  let received, frames = 0
  const player = createFreejPlayer(canvas, { text: `
    function scene(frame) {
      return frame.vector(g => g.clear(frame.width === 8 ? 0x213345ff : 0x87a9cbff));
    }
  ` }, { renderer: 'webgl2', frameStatsLimit: 3, onError(error) {
    received.resolve({ error: error.code, frames })
  }, onFrame() {
    player.pause()
    received.resolve({ frames: ++frames, size: [canvas.width, canvas.height],
      pixel: Array.from(canvas.getContext('2d').getImageData(0, 0, 1, 1).data) })
  } })
  function step() {
    received = Promise.withResolvers()
    player.play()
    return received.promise
  }
  try {
    const original = await step()
    canvas.width = 16
    const resized = await step()
    const restarted = await step()
    return { original, resized, restarted }
  } finally { player.stop() }
}
