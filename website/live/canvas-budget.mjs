const MiB = 1024 * 1024
const wasm32Max = 0xffffffff
export const sceneInputLimit = 2 * MiB
export const hdHostBudget = 256 * MiB
export const hdDeviceBudget = 64 * MiB
// Compilation/GC and the reactor's fixed data are separate from the arena.
const engineAllowance = 56 * MiB
const inputAllowance = 6 * MiB

export function planCanvasMemory(width, height) {
  const frameBytes = width * height * 4
  const arenaBytes = 18 * frameBytes + sceneInputLimit
  if (!Number.isSafeInteger(width) || !Number.isSafeInteger(height) || width < 1 || height < 1 ||
      !Number.isSafeInteger(arenaBytes) || arenaBytes > wasm32Max)
    throw new RangeError('The canvas arena exceeds WASM32.')
  return {
    frameBytes, arenaBytes,
    // One writer buffer, one worker recovery/display copy, an independent
    // indexed preview callback buffer and the receiving canvas. The
    // renderer never advances while its writer waits.
    outputBytes: 4 * frameBytes,
    // One staging image if the graphics implementation stages an upload or
    // observation on the host, plus the UTF-16 and UTF-8 input envelopes.
    stagingBytes: frameBytes + inputAllowance,
    hostRequired: arenaBytes + engineAllowance + 5 * frameBytes + inputAllowance,
    // Drawing buffer, transferred bitmap, receiving canvas, and serialized
    // upload/observation staging, plus at least one renderable texture.
    deviceRequired: 5 * frameBytes
  }
}
export function planHdCanvas(width, height, { hostBytes = hdHostBudget, deviceBytes = hdDeviceBudget } = {}) {
  if (!((width === 1280 && height === 720) || (width === 1920 && height === 1080)))
    throw Object.assign(new RangeError('HD canvas sizes are 1280×720 and 1920×1080.'), { code: 'canvas-hd-size' })
  const plan = planCanvasMemory(width, height)
  hostBytes = Math.min(hostBytes, hdHostBudget)
  deviceBytes = Math.min(deviceBytes, hdDeviceBudget)
  if (!Number.isSafeInteger(hostBytes) || hostBytes < plan.hostRequired)
    throw Object.assign(new RangeError('The HD canvas exceeds its host memory budget.'), { code: 'canvas-host-memory' })
  if (!Number.isSafeInteger(deviceBytes) || deviceBytes < plan.deviceRequired)
    throw Object.assign(new RangeError('The HD canvas exceeds its device memory budget.'), { code: 'webgl2-limits' })
  const deviceOutputBytes = 4 * plan.frameBytes
  const linearBudget = hostBytes - plan.outputBytes - plan.stagingBytes
  return { ...plan, hostBytes, linearBudget, deviceBytes, deviceOutputBytes,
    textureBudget: deviceBytes - deviceOutputBytes }
}

export function validateCanvasExtent(width, height, hd, limits) {
  if (hd === true) return planHdCanvas(width, height, limits)
  if ([width, height].some(size => !Number.isInteger(size) || size < 8 || size > 1024 || size % 8))
    throw new RangeError('Canvas dimensions must be multiples of 8 between 8 and 1024.')
  return null
}
