// Private WASI frame descriptor, version 5. Words are little-endian u32
// except over opacity (f64) and color amount (i32).
// Header: version, node count, width, height, output ID (IDs start at 1).
// Source: 0, offset, length, then zeros (top-down straight BGRA8).
// Over:   1, background ID, foreground ID, little-endian float64 opacity, then zeros.
// Blend:  3/4/6/7, destination ID, source ID, byte opacity, 0, left, top, right, bottom.
// Color:  8, source ID, mode, amount, threshold, softness, key R, key G, key B.
// Transition: 9, first ID, second ID, matte ID (or 0), mode, Q16 progress, then zeros.
// Checker: 10, uint32 seed, byte phase, then zeros.
// Solid: 11, straight 0xRRGGBBAA, then zeros.
// Sources are immutable until the next evaluation. Input IDs precede uses.
export const frameGraph = new WeakMap()

const version = 5
const headerBytes = 20
const nodeBytes = 36
const maxNodes = 16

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
  for (let id = 1; id <= count; ++id) {
    const node = new DataView(buffer, offset + headerBytes + (id - 1) * nodeBytes, nodeBytes)
    const kind = word(node, 0)
    const first = word(node, 1)
    const second = word(node, 2)
    const tail = [5, 6, 7, 8].map(index => word(node, index))
    if (kind === 0) {
      if (second !== width * height * 4 || !inRange(first, second) || word(node, 3) || word(node, 4) || tail.some(Boolean) ||
          ranges.some(([start, end]) => first < end && start < first + second))
        throw invalid()
      ranges.push([first, first + second])
      nodes.push(Object.freeze({ kind: 'source', offset: first, length: second }))
    } else if (kind === 10 || kind === 11) {
      if (second > (kind === 10 ? 255 : 0) || word(node, 3) || word(node, 4) || tail.some(Boolean))
        throw invalid()
      nodes.push(Object.freeze({ kind: 'generate', solid: kind === 11, value: first, phase: second }))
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
