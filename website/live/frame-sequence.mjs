export function validateFrameSequence({ frames, fps, mode, write, present }, hasCanvas = false) {
  if (!Number.isSafeInteger(frames) || frames < 1 || !Number.isFinite(fps) || fps < 1 || fps > 240)
    throw new RangeError('Expected a positive frame count and 1 to 240 fps.')
  if (mode !== 'live' && mode !== 'render') throw new TypeError('Expected live or render mode.')
  if ((!hasCanvas && !write && !present) || (write !== undefined && typeof write !== 'function') ||
      (present !== undefined && typeof present !== 'function'))
    throw new TypeError(hasCanvas ? 'Callbacks must be functions.' : 'Provide a write or present callback.')
}

function waitForFrame(delay, signal) {
  let timer, cancel
  const wait = new Promise((resolve, reject) => {
    timer = setTimeout(resolve, delay)
    cancel = () => reject(signal.reason)
    signal?.addEventListener('abort', cancel, { once: true })
  })
  return wait.finally(() => {
    clearTimeout(timer)
    signal?.removeEventListener('abort', cancel)
  })
}

export async function renderIndexedFrames({ frames, fps, mode, signal }, deliver) {
  const start = mode === 'live' ? performance.now() : 0
  for (let index = 0; index < frames; ++index) {
    signal?.throwIfAborted()
    const seconds = index / fps
    if (mode === 'live') {
      const delay = start + seconds * 1000 - performance.now()
      if (delay > 0) await waitForFrame(delay, signal)
      signal?.throwIfAborted()
    }
    await deliver(index, seconds)
  }
  return frames
}
