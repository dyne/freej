export const proceduralTicks = [
  [0, false], [0.25, false], [0.25, false], [1.25, false],
  [1.75, true], [1.875, false], [0.125, false], [0, true], [0.375, true]
]

export function proceduralPixels(seconds, raster, width = 32, height = 16) {
  const phase = Math.floor(seconds * 1000) % 256
  const section = Math.floor(seconds)
  const fraction = Math.floor((seconds - section) * 65536)
  const p = section % 2 ? 65536 - fraction : fraction
  const out = new Uint8Array(width * height * 4)
  const unit = Math.max(2, Math.floor(width / 16))
  const left = Math.floor(seconds * 48) % (width - 3 * unit + 1)
  const center = Math.floor(height / 2)
  const solid = [21, 33, 60]
  for (let y = 0; y < height; ++y) {
    for (let x = 0; x < width; ++x) {
      const offset = (y * width + x) * 4
      if (raster && x >= left + unit && x < left + 2 * unit && y >= center - unit && y < center + 2 * unit)
        out.set([94, 242, 212, 255], offset)
      else if (raster && x >= left && x < left + 3 * unit && y >= center && y < center + unit)
        out.set([255, 201, 113, 255], offset)
      else {
        const checker = [(x + phase + 72) % 256, (y + phase + 21) % 256,
          (Math.floor(x / 8) + Math.floor(y / 8) + phase + 1) % 2 * 255]
        for (let c = 0; c < 3; ++c) {
          const faded = Math.floor((checker[c] * (65536 - p) + solid[c] * p + 32768) / 65536)
          out[offset + c] = Math.floor((64 * Math.min(faded + 20, 255) + 191 * solid[c] + 127) / 255)
        }
        out[offset + 3] = 255
      }
    }
  }
  return out
}
