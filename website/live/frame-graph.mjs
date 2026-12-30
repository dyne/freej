// Private WASI frame descriptor, version 11. Words are little-endian u32
// except over opacity (f64) and color amount (i32).
// Header: version, node count, width, height, output ID (IDs start at 1).
// Source: 0, offset, length, SVG instance lo/hi, raster lo/hi, 0, 0.
// Sources are top-down straight BGRA8. Ordinary sources have zero identities.
// Over:   1, background ID, foreground ID, little-endian float64 opacity, then zeros.
// Blend:  3/4/6/7, destination ID, source ID, byte opacity, 0, left, top, right, bottom.
// Color:  8, source ID, mode, amount, threshold, softness, key R, key G, key B.
// Transition: 9, first ID, second ID, matte ID (or 0), mode, Q16 progress, then zeros.
// Checker: 10, uint32 seed, byte phase, then zeros.
// Solid: 11, straight 0xRRGGBBAA, then zeros.
// Gaussian: 12, source ID, radius 1..8, nine u16 Q14 weights, then zeros.
// Convolution: 13, source ID, i32 Q8 bias, nine i16 Q8 weights, then zeros.
// Glow: 14, source ID, byte radius/threshold/spread/gain, RGB24, nine u16 Q14 weights and a zero u16.
// SVG placement: 15, source ID, signed x/y, width/height, opacity and flags, two crop edge pairs.
// Exact filter: 16, source ID, mode (0 invert, 1 Sobel), then zeros.
// Sources are immutable until the next evaluation. Input IDs precede uses.
export const frameGraph = new WeakMap()

const version = 11
const headerBytes = 20
const nodeBytes = 36
const maxNodes = 16

function gaussianWeights(node, start, radius) {
  const weights = Array.from({ length: 9 }, (_, i) => node.getUint16(start + i * 2, true))
  const sum = weights.reduce((total, value, i) => total + (i ? 2 * value : value), 0)
  if (radius > 8 || sum !== 16384 || weights.some((value, i) => i <= radius ? !value : value !== 0) ||
      node.getUint16(start + 18, true))
    throw new RangeError('Invalid WASI frame graph descriptor.')
  return Object.freeze(weights)
}

export function readFrameGraph(buffer, offset, width, height) {
  const invalid = () => new RangeError('Invalid WASI frame graph descriptor.')
  const inRange = (start, length) =>
    Number.isInteger(start) && start >= 4 && start % 4 === 0 &&
    start <= buffer.byteLength && length <= buffer.byteLength - start
  if (!inRange(offset, headerBytes)) throw invalid()
  const header = new DataView(buffer, offset, headerBytes)
  const word = (view, index) => view.getUint32(index * 4, true)
  const count = word(header, 1)
  const output = word(header, 4)
  const tableBytes = headerBytes + count * nodeBytes
  if (word(header, 0) !== version || word(header, 2) !== width || word(header, 3) !== height ||
      count < 1 || count > maxNodes || output < 1 || output > count || !inRange(offset, tableBytes))
    throw invalid()

  const nodes = []
  const ranges = [[offset, offset + tableBytes]]
  const retained = new Map()
  for (let id = 1; id <= count; ++id) {
    const node = new DataView(buffer, offset + headerBytes + (id - 1) * nodeBytes, nodeBytes)
    const kind = word(node, 0)
    const first = word(node, 1)
    const second = word(node, 2)
    const tail = [5, 6, 7, 8].map(index => word(node, index))
    if (kind === 0) {
      const instance = node.getBigUint64(12, true)
      const revision = node.getBigUint64(20, true)
      const asset = instance ? instance.toString() : undefined
      const raster = revision ? revision.toString() : undefined
      const key = asset && `${asset}:${raster}`
      const previous = retained.get(key)
      if (second !== width * height * 4 || !inRange(first, second) || Boolean(asset) !== Boolean(raster) ||
          tail[2] || tail[3] || (previous !== undefined ? previous !== first :
            ranges.some(([start, end]) => first < end && start < first + second)))
        throw invalid()
      if (previous === undefined) ranges.push([first, first + second])
      if (key) retained.set(key, first)
      nodes.push(Object.freeze({ kind: 'source', offset: first, length: second, ...(asset && { asset, raster }) }))
    } else if (kind === 10 || kind === 11) {
      if (second > (kind === 10 ? 255 : 0) || word(node, 3) || word(node, 4) || tail.some(Boolean))
        throw invalid()
      nodes.push(Object.freeze({ kind: 'generate', solid: kind === 11, value: first, phase: second }))
    } else if (kind === 15) {
      const x = node.getInt32(8, true), y = node.getInt32(12, true)
      const w = word(node, 4), h = word(node, 5), mode = word(node, 6)
      const start = word(node, 7), end = word(node, 8)
      const left = start & 65535, top = start >>> 16, right = end & 65535, bottom = end >>> 16
      if (first < 1 || first >= id || !nodes[first - 1].asset || Math.abs(x) > 8192 || Math.abs(y) > 8192 ||
          w > 8192 || h > 8192 || mode > 4095 || left > right || top > bottom || right > 8192 || bottom > 8192)
        throw invalid()
      nodes.push(Object.freeze({ kind: 'svg-placement', source: first, x, y, w, h,
        opacity: mode & 255, flags: mode >>> 8, clip: Object.freeze([left, top, right, bottom]) }))
    } else if (kind === 16) {
      if (first < 1 || first >= id || second > 1 || word(node, 3) || word(node, 4) || tail.some(Boolean))
        throw invalid()
      nodes.push(Object.freeze({ kind: 'audited-filter', source: first, mode: second }))
    } else if (kind === 8) {
      const mode = second
      const amount = node.getInt32(12, true)
      const threshold = word(node, 4)
      const [softness, red, green, blue] = tail
      if (first < 1 || first >= id || mode > 3 || threshold > 255 || tail.some(value => value > 255) ||
          amount < (mode === 0 ? -255 : 0) || amount > (mode === 0 ? 255 : 512) ||
          (mode === 3 ? amount !== 0 : threshold || softness || red || green !== 255 || blue))
        throw invalid()
      nodes.push(Object.freeze({ kind: 'color', source: first,
        controls: Object.freeze([mode, amount, threshold, softness, red, green, blue]) }))
    } else if (kind === 12) {
      if (first < 1 || first >= id || second < 1 || word(node, 8))
        throw invalid()
      nodes.push(Object.freeze({ kind: 'gaussian', source: first, radius: second, weights: gaussianWeights(node, 12, second) }))
    } else if (kind === 13) {
      const bias = node.getInt32(8, true)
      const weights = Array.from({ length: 9 }, (_, i) => node.getInt16(12 + i * 2, true))
      const bound = weights.reduce((sum, weight) => sum + 255 * Math.abs(weight), Math.abs(bias) + 128)
      if (first < 1 || first >= id || bound > 0x7fffffff || node.getUint16(30, true) || word(node, 8))
        throw invalid()
      nodes.push(Object.freeze({ kind: 'convolution', source: first, bias, weights: Object.freeze(weights) }))
    } else if (kind === 14) {
      const radius = second & 255, threshold = (second >>> 8) & 255
      const spread = (second >>> 16) & 255, gain = second >>> 24
      const color = word(node, 3)
      if (first < 1 || first >= id || !gain || color > 0xffffff) throw invalid()
      nodes.push(Object.freeze({ kind: 'glow', source: first, radius, threshold, spread, gain, color,
        weights: gaussianWeights(node, 16, radius) }))
    } else {
      if (first < 1 || first >= id || second < 1 || second >= id)
        throw invalid()
      if (kind === 9) {
        const matte = word(node, 3)
        const mode = word(node, 4)
        const [progress, ...reserved] = tail
        if (mode > 5 || (mode === 5 ? matte < 1 || matte >= id : matte !== 0) ||
            progress > 65536 || reserved.some(Boolean))
          throw invalid()
        nodes.push(Object.freeze({ kind: 'transition', first, second, matte, mode, progress }))
      } else if (kind === 1) {
        const opacity = node.getFloat64(12, true)
        if (!Number.isFinite(opacity) || opacity < 0 || opacity > 1 || tail.some(Boolean))
          throw invalid()
        nodes.push(Object.freeze({ kind: 'over', background: first, foreground: second, opacity }))
      } else {
        const opacity = word(node, 3)
        const [left, top, right, bottom] = tail
        if (![3, 4, 6, 7].includes(kind) || opacity > 255 || word(node, 4) ||
            left > right || top > bottom || right > width || bottom > height)
          throw invalid()
        nodes.push(Object.freeze({ kind: 'blend', background: first, foreground: second,
          mode: kind, opacity, clip: Object.freeze(tail) }))
      }
    }
  }
  return Object.freeze({ width, height, output, nodes: Object.freeze(nodes) })
}
