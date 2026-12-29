// The native-matching vectors use the same input pattern and footprint as
// gpu-linear. This oracle calculates RGBA independently of the compositor.
export async function exerciseLinearBlends(moduleURL, reversedURL, retainRaw) {
  const { createWebglCompositor } = await import(moduleURL)
  const reversed = await import(reversedURL)
  const gl = new OffscreenCanvas(2, 2).getContext('webgl2')
  if (!gl) throw Error('Linear blend fixtures require WebGL 2')
  const inspect = gl.createFramebuffer()
  const compositor = createWebglCompositor(gl)
  const lanes = [
    { name: 'add', id: 3, math: (s, d) => Math.min(s + d, 255) },
    { name: 'subtract', id: 4, math: (s, d) => Math.max(s - d, 0) },
    { name: 'difference', id: 6, math: (s, d) => Math.abs(s - d) },
    { name: 'multiply', id: 7, math: (s, d) => Math.min(s * d, 255) }
  ]
  const cpu = { kind: 'source' }
  const invocations = [
    { fixture: 'full', width: 256, height: 256, originX: 0, originY: 0, sw: 256, sh: 256, opacity: 255, exhaustive: true },
    { fixture: 'half', width: 17, height: 7, originX: -4, originY: 1, sw: 19, sh: 9, opacity: 128 },
    { fixture: 'zero', width: 17, height: 7, originX: -2, originY: -1, sw: 19, sh: 9, opacity: 0 },
    { fixture: 'swapped', width: 17, height: 7, originX: -4, originY: 1, sw: 19, sh: 9, opacity: 255, swap: true },
    { fixture: 'aliased', width: 17, height: 7, originX: -4, originY: 1, sw: 19, sh: 9, opacity: 128, alias: true }
  ]
  const captures = []
  function inputs(test, mode) {
    const { width, height, originX, originY, sw, sh, opacity, exhaustive, swap, alias } = test
    const bytes = width * height * 4
    const source = new Uint8Array(bytes), destination = new Uint8Array(bytes), oracle = new Uint8Array(bytes)
    const clip = [Math.max(0, originX), Math.max(0, originY), Math.min(width, originX + sw), Math.min(height, originY + sh)]
    for (let y = 0; y < height; ++y) for (let x = 0; x < width; ++x) {
      const sx = x - originX, sy = y - originY
      const covered = sx >= 0 && sy >= 0 && sx < sw && sy < sh
      for (let channel = 0; channel < 4; ++channel) {
        const index = (y * width + x) * 4
        const d = (y + channel * 61) & 255
        // Outside the footprint use a sentinel with nonzero hidden RGB.
        // A missing clipping guard would otherwise be hard to detect.
        const s = covered ? (sx + channel * 37 + (exhaustive ? 0 : sy * 71)) & 255 : (channel === 3 ? 0 : 187)
        const component = [2, 1, 0, 3][channel]
        source[index + component] = s
        destination[index + component] = d
        const before = swap ? s : d
        const after = mode.math(alias ? before : swap ? d : s, before)
        oracle[index + channel] = covered ? before + Math.floor(((after - before) * opacity + 127) / 255) : before
      }
    }
    const layer = { kind: 'blend', background: swap ? 2 : 1, foreground: alias ? 1 : swap ? 1 : 2,
      mode: mode.id, opacity, clip }
    return { graph: { width, height, output: 3, nodes: [cpu, cpu, layer] },
      rgba: oracle, source: id => id === 1 ? destination : source }
  }

  function render(engine, test, mode) {
    const { width, height } = test
    const { graph, rgba, source } = inputs(test, mode)
    const counts = { draw_passes: 0, composition_passes: 0, upload_calls: 0,
      upload_bytes: 0, texture_bytes: 0, texture_peak_bytes: 0 }
    engine.resize(width, height)
    const texture = engine.render(graph, source, counts)
    gl.bindFramebuffer(gl.FRAMEBUFFER, inspect)
    gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0, gl.TEXTURE_2D, texture, 0)
    if (gl.checkFramebufferStatus(gl.FRAMEBUFFER) !== gl.FRAMEBUFFER_COMPLETE)
      throw Error('Linear blend readback requires an integer attachment')
    const actual = new Uint8Array(rgba.length)
    gl.readPixels(0, 0, width, height, gl.RGBA_INTEGER, gl.UNSIGNED_BYTE, actual)
    if (gl.getError() !== gl.NO_ERROR) throw Error('Linear blend readback failed')
    gl.bindFramebuffer(gl.FRAMEBUFFER, null)
    for (let i = 0; i < actual.length; i += 4) [actual[i], actual[i + 2]] = [actual[i + 2], actual[i]]
    const index = rgba.findIndex((expected, i) => expected !== actual[i])
    return { actual, counts, mismatch: index < 0 ? null : { index, expected: rgba[index], actual: actual[index] } }
  }

  try {
    for (const mode of lanes) for (const test of invocations) {
      const { actual, mismatch, counts } = render(compositor, test, mode)
      const digest = new Uint8Array(await crypto.subtle.digest('SHA-256', actual))
      captures.push({ mode: mode.name, fixture: test.fixture, bytes: actual.length, mismatch, counts,
        opacity: test.opacity, sha256: Array.from(digest, byte => byte.toString(16).padStart(2, '0')).join(''),
        raw: retainRaw ? actual.toBase64() : undefined })
    }
    const bad = reversed.createWebglCompositor(gl)
    try {
      return { captures, reversedControl: render(bad, invocations[0], lanes[1]).mismatch }
    } finally { bad.close() }
  } finally { gl.deleteFramebuffer(inspect); compositor.close() }
}
