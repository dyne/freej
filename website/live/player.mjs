import { createFrameStats } from './frame-stats.mjs'
import { renderIndexedFrames, validateFrameSequence } from './frame-sequence.mjs'
import { maxPointerEvents, pointerActions, pointerTypes } from './pointer-events.mjs'
import { validateCanvasExtent } from './canvas-budget.mjs'
import { sceneSource } from './scene-source.mjs'

const frameTimeoutMs = 10000
const closeTimeoutMs = 250
const workerFrameCounts = Symbol('worker frame counts')
const workerURL = new URL(typeof FREEJ_WORKER_URL === 'undefined' ? './worker.mjs' : FREEJ_WORKER_URL,
  import.meta.url)

function startWorker() {
  if (typeof location === 'undefined' || workerURL.origin === location.origin)
    return new Worker(workerURL, { type: 'module' })
  // A worker's entry point must be local. Import the hosted module so its
  // import.meta.url still resolves the matching Wasm file on the same CDN.
  const entry = URL.createObjectURL(new Blob(['import ' + JSON.stringify(workerURL.href)],
    { type: 'text/javascript' }))
  try { return new Worker(entry, { type: 'module' }) }
  finally { URL.revokeObjectURL(entry) }
}

function validateRenderer(renderer) {
  if (!['cpu', 'webgl2', 'auto'].includes(renderer))
    throw new TypeError('Renderer must be cpu, webgl2, or auto.')
}

function bindCanvas(canvas) {
  const context = canvas.getContext('2d')
  if (!context) throw Object.assign(new Error('A 2D canvas is required.'), { code: 'canvas-2d-unavailable' })
  return context
}

function requireLiveCanvas(context) {
  if (context.isContextLost?.()) throw new Error('The receiving 2D context is lost.')
}

function adoptCanvasExtent(canvas, context, width, height) {
  requireLiveCanvas(context)
  if (canvas.width !== width) canvas.width = width
  if (canvas.height !== height) canvas.height = height
  requireLiveCanvas(context)
  if (canvas.width !== width || canvas.height !== height)
    throw Object.assign(new Error('The receiving canvas cannot fit the HD extent.'), { code: 'canvas-hd-size' })
}

function paintBitmap(context, bitmap) {
  context.save()
  try {
    context.resetTransform()
    context.globalAlpha = 1
    context.globalCompositeOperation = 'copy'
    context.filter = 'none'
    context.shadowColor = 'transparent'
    context.shadowBlur = 0
    context.shadowOffsetX = 0
    context.shadowOffsetY = 0
    context.imageSmoothingEnabled = false
    context.drawImage(bitmap, 0, 0)
  } finally { context.restore() }
}

/** Create a stopped player for a scene element, {text}, or same-origin {url}. */
export function createFreejPlayer(canvas, scene, {
  fps = 25, duration, loop = false, pointer = false, frameStatsLimit = 0, renderer = 'cpu',
  hd = false, width: requestedWidth, height: requestedHeight,
  onFrame = () => {}, onEnded = () => {}, onError = console.error
} = {}) {
  validateRenderer(renderer)
  const hdWidth = requestedWidth === undefined ? canvas.width : requestedWidth
  const hdHeight = requestedHeight === undefined ? canvas.height : requestedHeight
  const hdPlan = hd === true || requestedWidth !== undefined || requestedHeight !== undefined
    ? validateCanvasExtent(hdWidth, hdHeight, hd) : null
  const stats = createFrameStats(frameStatsLimit,
    renderer === 'webgl2' ? 'webgl2-presentation-worker' : 'canvas2d-cpu-worker')
  let context
  function bindPresenter() {
    context ??= bindCanvas(canvas)
  }
  if (renderer === 'cpu') bindPresenter()
  if (!Number.isFinite(fps) || fps < 1 || fps > 60) throw new RangeError('FPS must be between 1 and 60.')
  if (duration !== undefined && (!Number.isFinite(duration) || duration <= 0))
    throw new RangeError('Duration must be a positive number of seconds.')
  const pointerEvents = []
  const interval = 1000 / fps
  let session
  let playing = false
  let request = null
  let position = 0
  let previousTick
  let nextFrame
  let frameVersion = 0
  let rendererStatus = { requested: renderer, selected: null, state: 'idle' }

  function rendererRejected(error) {
    rendererStatus = { requested: renderer, selected: null, state: 'rejected',
      code: error.code, message: error.message }
  }

  function setLoop(enabled) {
    if (typeof enabled !== 'boolean') throw new TypeError('Expected a boolean loop setting.')
    if (enabled && duration === undefined) throw new RangeError('Looping requires a duration.')
    loop = enabled
  }
  setLoop(loop)

  function sendPointer({ type, x, y, pointerId = 0, pointerType = '', button = -1, buttons = 0 }) {
    if (!pointerActions.includes(type) || !Number.isFinite(x) || !Number.isFinite(y) ||
        !Number.isInteger(pointerId) || !pointerTypes.includes(pointerType) ||
        !Number.isInteger(button) || !Number.isInteger(buttons) || buttons < 0)
      throw new TypeError('Expected a pointer action with canvas coordinates.')
    if (!playing) return false
    const event = { type, x, y, pointerId, pointerType, button, buttons }
    const last = pointerEvents.at(-1)
    if (type === 'pointermove' && last?.type === type && last.pointerId === pointerId) {
      pointerEvents[pointerEvents.length - 1] = event
    } else {
      if (pointerEvents.length === maxPointerEvents) pointerEvents.shift()
      pointerEvents.push(event)
    }
    return true
  }

  function capturePointer(event) {
    if (!session || event.type === 'click' && !event.detail) return
    const rect = canvas.getBoundingClientRect()
    const { width, height } = session
    if (!rect.width || !rect.height) return
    sendPointer({
      type: event.type,
      x: (event.clientX - rect.left) * width / rect.width,
      y: (event.clientY - rect.top) * height / rect.height,
      pointerId: event.pointerId,
      pointerType: event.pointerType,
      button: event.button,
      buttons: event.buttons
    })
  }

  function schedule() {
    if (playing && session?.ready && request === null) request = requestAnimationFrame(tick)
  }

  function tick(now) {
    request = null
    const active = session
    if (!playing || !active?.ready) return
    if (canvasResized(active)) { active.fail(resizedError()); return }
    const elapsed = now - (previousTick ?? now)
    previousTick = now
    position += elapsed / 1000
    const atEnd = duration !== undefined && !loop && position >= duration
    if (atEnd) position = duration
    else if (loop) position %= duration
    nextFrame ??= now
    if (!active.pending && (atEnd || now + 1 >= nextFrame)) {
      nextFrame += interval * (Math.floor((now + 1 - nextFrame) / interval) + 1)
      const frameId = ++active.frameId
      active.pending = { frameId, atEnd, seconds: position, version: frameVersion,
        sample: stats?.begin(null, position, active.setupCounts),
        timer: setTimeout(() => {
          if (active.pending?.frameId === frameId)
            active.fail(Object.assign(new Error('The FreeJ worker frame timed out.'), { code: 'frame-timeout' }))
        }, frameTimeoutMs) }
      active.setupCounts = null
      try {
        active.worker.postMessage({ type: 'frame', frameId, seconds: position, pointerEvents: pointerEvents.splice(0) })
      } catch (error) {
        active.fail(error)
        return
      }
    }
    schedule()
  }

  function pause() {
    if (!playing) return
    playing = false
    frameVersion++
    if (request !== null) cancelAnimationFrame(request)
    request = null
    previousTick = undefined
    nextFrame = undefined
  }

  function stop() {
    pause()
    if (session) {
      const active = session
      session = undefined
      if (active.pending) {
        clearTimeout(active.pending.timer)
        stats?.finish(active.pending.sample, 'cancelled')
        active.pending = null
      }
      active.abort.abort()
      if (active.ready && active.webgl) {
        active.closeTimer = setTimeout(active.terminate, closeTimeoutMs)
        try { active.worker.postMessage({ type: 'close' }) }
        catch { active.terminate() }
      } else active.terminate()
    }
    position = 0
    pointerEvents.length = 0
  }

  function canvasResized(active) {
    return canvas.width !== active.width || canvas.height !== active.height
  }
  function resizedError() {
    return Object.assign(new Error('The FreeJ canvas extent changed; start playback again at the new size.'),
      { code: 'canvas-resized' })
  }

  function startSession() {
    const initialWidth = canvas.width, initialHeight = canvas.height
    const width = hdPlan ? hdWidth : initialWidth, height = hdPlan ? hdHeight : initialHeight
    const worker = startWorker()
    const abort = new AbortController()
    const active = { worker, abort, ready: false, webgl: false, pending: null, frameId: 0,
      width, height, setupCounts: stats ? {} : null, fail, terminate }
    session = active
    let terminated = false
    function terminate() {
      if (terminated) return
      terminated = true
      clearTimeout(active.closeTimer)
      worker.terminate()
    }
    function countSetup(name, amount) {
      if (!stats || !amount) return
      active.setupCounts[name] = amount
      stats.add(null, name, amount)
    }
    function fail(error, counts) {
      if (abort.signal.aborted) return
      if (active.pending) {
        const { sample, timer } = active.pending
        clearTimeout(timer)
        if (counts) stats?.merge(sample, counts)
        stats?.finish(sample, 'failed')
        active.pending = null
      }
      stop()
      onError(error)
    }
    worker.onmessage = ({ data }) => {
      if (abort.signal.aborted) {
        data.bitmap?.close()
        if (data.type === 'closed') active.terminate()
        return
      }
      if (data.type === 'renderer') {
        if (data.selected === null) {
          const error = Object.assign(new Error(data.message), { code: data.code })
          rendererRejected(error)
          fail(error)
          return
        }
        try {
          bindPresenter()
        } catch (error) {
          rendererRejected(error)
          fail(error)
          return
        }
        rendererStatus = { requested: renderer, state: 'selected',
          selected: data.selected, code: data.code, message: data.message,
          probeDraws: data.probeDraws,
          ...(data.selected === 'webgl2' ? { opaqueBrowserCopies: 'unknown' } : {}) }
        active.webgl = data.selected === 'webgl2'
        if (data.fallback) countSetup('fallbacks', 1)
        loadScene()
      } else if (data.type === 'ready') {
        if (active.ready) return
        if (hdPlan) {
          try {
            if (canvas.width !== initialWidth || canvas.height !== initialHeight) throw resizedError()
            adoptCanvasExtent(canvas, context, width, height)
          } catch (error) {
            fail(error)
            return
          }
          active.memory = data.memory
        }
        countSetup('texture_bytes', data.textureBytes)
        active.ready = true
        schedule()
      } else if (data.type === 'frame') {
        const frame = active.pending
        if (!frame || frame.frameId !== data.frameId) {
          data.bitmap?.close()
          return
        }
        if (canvasResized(active)) {
          data.bitmap?.close()
          fail(resizedError(), data.counts)
          return
        }
        active.pending = null
        clearTimeout(frame.timer)
        if (stats) {
          stats.merge(frame.sample, data.counts)
          if (data.bitmap) stats.add(frame.sample, 'worker_transfer_calls')
          else stats.payload(frame.sample, 'worker_transfer', data.pixels.byteLength)
        }
        if (data.rendererFallback) {
          const { opaqueBrowserCopies: _gpuCopies, ...status } = rendererStatus
          rendererStatus = { ...status, ...data.rendererFallback,
            contextEpoch: data.resources?.epoch, recovery: data.recovery }
          if (data.memory) active.memory = data.memory
        }
        if (frame.version !== frameVersion) {
          data.bitmap?.close()
          stats?.add(frame.sample, 'dropped_presentations')
          stats?.finish(frame.sample, 'dropped')
          return
        }
        // Count logical bytes submitted to Canvas. Browser copies are opaque.
        let outcome = 'failed', presentationError
        try {
          requireLiveCanvas(context)
          if (data.bitmap) paintBitmap(context, data.bitmap)
          else context.putImageData(new ImageData(data.pixels, width, height), 0, 0)
          requireLiveCanvas(context)
          stats?.payload(frame.sample, 'present', width * height * 4)
          outcome = 'completed'
        } catch (cause) {
          presentationError = Object.assign(new Error('The FreeJ canvas could not present the frame.', { cause }),
            { code: 'canvas-present' })
        } finally {
          data.bitmap?.close()
          stats?.finish(frame.sample, outcome)
        }
        if (data.resources && !data.rendererFallback) {
          const { recovery: _priorRecovery, ...status } = rendererStatus
          rendererStatus = { ...status, contextEpoch: data.resources.epoch,
            ...(data.recovery ? { recovery: data.recovery } : {}) }
        }
        if (data.memory) active.memory = data.memory
        if (presentationError) {
          fail(presentationError)
          return
        }
        const ended = frame.atEnd && !loop
        if (ended) stop()
        onFrame(frame.seconds)
        if (ended) onEnded()
      } else if (data.type === 'error') {
        if (data.frameId !== undefined && data.frameId !== active.pending?.frameId) return
        fail(Object.assign(new Error(data.message), { code: data.code }), data.counts)
      }
    }
    worker.onerror = event => {
      if (abort.signal.aborted) {
        if (active.closeTimer) active.terminate()
        return
      }
      const error = Object.assign(new Error(event.message || 'FreeJ worker could not start.'),
        { code: active.ready ? 'worker-error' : 'worker-unavailable' })
      if (!active.ready && !abort.signal.aborted) rendererRejected(error)
      fail(error)
    }
    if (pointer) {
      for (const action of pointerActions)
        canvas.addEventListener(action, capturePointer, { signal: abort.signal })
    }
    function loadScene() {
      sceneSource(scene, abort.signal, Boolean(hdPlan)).then(source => {
        if (!abort.signal.aborted) {
          const message = { type: 'load', source, width, height, ...(hdPlan && { hd: true }) }
          if (stats) message.frameStats = true
          worker.postMessage(message)
        }
      }).catch(fail)
    }
    if (renderer === 'cpu') {
      rendererStatus = { requested: renderer, selected: 'cpu', state: 'selected', probeDraws: 0 }
      loadScene()
    } else {
      worker.postMessage({ type: 'select-renderer', renderer, width, height, ...(hdPlan && { hd: true }) })
    }
  }

  function play() {
    if (playing) return
    playing = true
    if (!session) {
      rendererStatus = { requested: renderer, selected: null, state: 'selecting' }
      try {
        startSession()
      } catch (cause) {
        stop()
        if (renderer === 'cpu') {
          rendererStatus = { requested: renderer, selected: null, state: 'idle' }
          throw cause
        }
        const error = Object.assign(new Error('FreeJ worker could not start.', { cause }),
          { code: 'worker-unavailable' })
        rendererRejected(error)
        onError(error)
        return
      }
    }
    schedule()
  }

  return { play, pause, stop, setLoop, sendPointer,
    rendererStatus: () => ({ ...rendererStatus }), frameStats: () => stats?.snapshot() ?? null,
    memoryUsage: () => session?.memory ? structuredClone(session.memory) : null }
}

/** Start immediately and return the playback controls. */
export function playFreej(canvas, scene, options) {
  const player = createFreejPlayer(canvas, scene, options)
  player.play()
  return player
}

function openSequenceWorker() {
  const worker = startWorker()
  let pending, failure
  worker.onmessage = ({ data }) => {
    if (pending && data.frameId === pending.frameId && data.type === pending.type)
      pending.finish(true, data)
    else {
      data.bitmap?.close()
      if (pending && data.frameId === pending.frameId && data.type === 'error')
        pending.finish(false, Object.assign(new Error(data.message),
          { code: data.code, [workerFrameCounts]: data.counts }))
    }
  }
  worker.onerror = event => {
    failure = Object.assign(new Error(event.message || 'FreeJ worker could not start.'), { code: 'worker-error' })
    pending?.finish(false, failure)
  }
  return {
    request(message, type, signal) {
      return new Promise((resolve, reject) => {
        signal?.throwIfAborted()
        if (failure) throw failure
        const cancel = () => finish(false, signal.reason)
        const timer = setTimeout(() => finish(false,
          Object.assign(new Error('The FreeJ worker did not respond.'), { code: 'worker-timeout' })), frameTimeoutMs)
        function finish(ok, result) {
          pending = null
          clearTimeout(timer)
          signal?.removeEventListener('abort', cancel)
          if (ok) resolve(result)
          else reject(result)
        }
        pending = { type, frameId: message.frameId, finish }
        signal?.addEventListener('abort', cancel, { once: true })
        try { worker.postMessage(message) }
        catch (error) { finish(false, error) }
      })
    },
    close() { worker.terminate() }
  }
}

/** Render an indexed browser sequence with a canvas, owned RGBA consumers, or both. */
export async function renderFreejFrames(scene, {
  canvas, width = canvas?.width, height = canvas?.height, frames, fps, mode = 'render',
  renderer = 'cpu', hd = false, present, write, signal, frameStatsLimit = 0
} = {}) {
  validateRenderer(renderer)
  validateFrameSequence({ frames, fps, mode, write, present }, Boolean(canvas))
  const hdPlan = validateCanvasExtent(width, height, hd)

  const initialWidth = canvas?.width, initialHeight = canvas?.height
  const hdOption = hdPlan ? { hd: true } : {}
  const stats = createFrameStats(frameStatsLimit, 'browser-indexed-worker')
  const setupCounts = {}
  const frameBytes = width * height * 4
  const ownedPixels = Boolean(present || write)
  const rendererStatus = { requested: renderer, selected: null, probeDraws: 0 }
  let context, client, memory, completed = 0, displayed = 0, presented = 0, written = 0
  const progress = status => ({
    status, frames, completed, displayed, presented, written, renderer: rendererStatus,
    frameStats: stats?.snapshot() ?? null, ...(hdPlan && { memory: memory ?? null })
  })
  const cancelled = error => signal?.aborted && Object.is(error, signal.reason)
  function requireExtent(expectedWidth = width, expectedHeight = height) {
    if (canvas.width !== expectedWidth || canvas.height !== expectedHeight)
      throw Object.assign(new Error('The FreeJ canvas extent changed during the sequence.'), { code: 'canvas-resized' })
  }
  function countSetup(name, amount) {
    if (stats && amount) {
      setupCounts[name] = amount
      stats.add(null, name, amount)
    }
  }
  try {
    signal?.throwIfAborted()
    let source = hdPlan ? undefined : await sceneSource(scene, signal)
    signal?.throwIfAborted()
    client = openSequenceWorker()
    if (renderer === 'cpu') rendererStatus.selected = 'cpu'
    else {
      const { type: _type, ...selection } =
        await client.request({ type: 'select-renderer', renderer, width, height, ...hdOption }, 'renderer', signal)
      Object.assign(rendererStatus, selection)
      if (selection.selected === null)
        throw Object.assign(new Error(selection.message), { code: selection.code })
      if (selection.fallback) countSetup('fallbacks', 1)
    }
    if (canvas) {
      if (hdPlan) requireExtent(initialWidth, initialHeight)
      else requireExtent()
      context = bindCanvas(canvas)
    }
    if (hdPlan) source = await sceneSource(scene, signal, true)
    const ready = await client.request({ type: 'load', source, width, height, frameStats: Boolean(stats), ...hdOption },
      'ready', signal)
    if (hdPlan && canvas) {
      requireExtent(initialWidth, initialHeight)
      adoptCanvasExtent(canvas, context, width, height)
    }
    memory = ready.memory
    countSetup('texture_bytes', ready.textureBytes)

    await renderIndexedFrames({ frames, fps, mode, signal }, async (index, seconds) => {
      const display = Boolean(canvas && (!canvas.hidden || !ownedPixels))
      const sample = stats?.begin(index, seconds, index === 0 ? setupCounts : undefined)
      let outcome = 'failed'
      try {
        if (display) requireExtent()
        const presentTarget = hdPlan && present && write ? new Uint8ClampedArray(frameBytes) : undefined
        const data = await client.request({ type: 'frame', frameId: index + 1, seconds,
          outputs: { display, ownedPixels } }, 'frame', signal)
        try {
          if (stats) {
            stats.merge(sample, data.counts)
            if (data.bitmap) stats.add(sample, 'worker_transfer_calls')
            if (data.displayPixels) stats.payload(sample, 'worker_transfer', data.displayPixels.byteLength)
            if (data.pixels) stats.payload(sample, 'worker_transfer', data.pixels.byteLength)
          }
          signal?.throwIfAborted()
          if (data.rendererFallback) Object.assign(rendererStatus, data.rendererFallback)
          if (data.recovery) rendererStatus.lastRecovery = data.recovery
          if (data.memory) memory = data.memory
          if (display) {
            requireExtent()
            requireLiveCanvas(context)
            if (data.bitmap) paintBitmap(context, data.bitmap)
            else context.putImageData(new ImageData(data.displayPixels, width, height), 0, 0)
            requireLiveCanvas(context)
            stats?.payload(sample, 'present', frameBytes)
            displayed++
          }
        } finally { data.bitmap?.close() }
        signal?.throwIfAborted()
        if (present) {
          if (presentTarget) presentTarget.set(data.pixels)
          const pixels = presentTarget ?? (write ? data.pixels.slice() : data.pixels)
          if (write) stats?.payload(sample, 'display_copy', pixels.byteLength)
          stats?.payload(sample, 'display_delivery', pixels.byteLength)
          await present(pixels, index, seconds)
          presented++
        }
        signal?.throwIfAborted()
        if (write) {
          stats?.payload(sample, 'writer', data.pixels.byteLength)
          await write(data.pixels, index, seconds)
          written++
        }
        completed++
        outcome = 'completed'
      } catch (error) {
        if (error?.[workerFrameCounts]) stats?.merge(sample, error[workerFrameCounts])
        if (cancelled(error)) outcome = 'cancelled'
        throw error
      } finally { stats?.finish(sample, outcome) }
    })
    return progress('completed')
  } catch (cause) {
    const status = cancelled(cause) ? 'aborted' : 'failed'
    const message = cause instanceof Error ? cause.message : String(cause)
    throw Object.assign(new Error(message, { cause }),
      { code: cause?.code, progress: progress(status) })
  } finally { client?.close() }
}
