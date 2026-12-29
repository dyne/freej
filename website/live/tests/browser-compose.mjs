// Evaluated by the CLI browser harness on the built website's origin. The
// compositor module uses the same program and texture planner as the worker.
export async function exerciseIntegerComposition(moduleURL, quantizedURL, retainRaw) {
  const { createWebglCompositor } = await import(moduleURL)
  const quantized = await import(quantizedURL)
  const canvas = new OffscreenCanvas(2, 2)
  const gl = canvas.getContext('webgl2')
  if (!gl) throw Error('Integer composition requires an actual WebGL 2 context')
  const rendererInfo = gl.getExtension('WEBGL_debug_renderer_info')
  const renderer = rendererInfo && gl.getParameter(rendererInfo.UNMASKED_RENDERER_WEBGL)
  const width = 256, height = 256, bytes = width * height * 4
  const under = new Uint8Array(bytes), over = new Uint8Array(bytes)
  // Pixel coordinates encode the full Cartesian product of both input alphas.
  // Vary all color components independently, including colors at alpha zero.
  for (let b = 0; b < 256; ++b) for (let a = 0; a < 256; ++a) {
    const at = (b * 256 + a) * 4
    under.set([(a * 3 + b) & 255, (b * 11 + 127) & 255, 255 - a, b], at)
    over.set([255 - b, (a * 13 + 19) & 255, (a + b * 7) & 255, a], at)
  }
  const cases = [
    { name: 'zero', opacity: 0, scale: () => 0 },
    { name: 'one', opacity: 1, scale: a => a },
    { name: 'below-half', opacity: 0.499999999, scale: a => a >> 1 },
    { name: 'half', opacity: 0.5, scale: a => (a + 1) >> 1 },
    { name: 'above-half', opacity: 0.500000001, scale: a => (a + 1) >> 1 }
  ]
  const initialCounts = () => ({ upload_calls: 0, upload_bytes: 0, draw_passes: 0,
    composition_passes: 0, texture_bytes: 0, texture_peak_bytes: 0 })
  const compositor = createWebglCompositor(gl)
  const inspect = gl.createFramebuffer()
  const source = { kind: 'source' }
  const op = (background, foreground, opacity) => ({ kind: 'over', background, foreground, opacity })
  const onePass = opacity => ({ width, height, output: 3, nodes: [source, source, op(1, 2, opacity)] })
  const fetchSource = id => id === 1 ? under : over

  function read(texture) {
    gl.bindFramebuffer(gl.FRAMEBUFFER, inspect)
    gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0, gl.TEXTURE_2D, texture, 0)
    if (gl.checkFramebufferStatus(gl.FRAMEBUFFER) !== gl.FRAMEBUFFER_COMPLETE)
      throw Error('Test readback needs a complete RGBA8UI framebuffer')
    const result = new Uint8Array(bytes)
    gl.readPixels(0, 0, width, height, gl.RGBA_INTEGER, gl.UNSIGNED_BYTE, result)
    if (gl.getError() !== gl.NO_ERROR) throw Error('Integer fixture readback failed')
    gl.bindFramebuffer(gl.FRAMEBUFFER, null)
    return result
  }

  // Independent straight-color oracle. Compute the combined coverage, then
  // recover straight color. A rational remainder check resolves exact ties.
  function reference(background, foreground, effectiveAlpha) {
    const result = new Uint8Array(bytes)
    const nearest = (numerator, denominator) => {
      const quotient = Math.floor(numerator / denominator)
      return quotient + Number(2 * (numerator % denominator) >= denominator)
    }
    for (let i = 0; i < bytes; i += 4) {
      const above = effectiveAlpha(foreground[i + 3])
      if (above === 0) {
        result.set(background.subarray(i, i + 4), i)
        continue
      }
      const below = background[i + 3]
      const oldWeight = below * (255 - above)
      const newWeight = above * 255
      const coverage = oldWeight + newWeight
      result[i + 3] = nearest(coverage, 255)
      for (let c = 0; c < 3; ++c) {
        // Express straight color as a correction to the background to
        // exercise a different numerator from the production shader.
        const bottom = background[i + c]
        result[i + c] = nearest(bottom * coverage + (foreground[i + c] - bottom) * newWeight, coverage)
      }
    }
    return result
  }

  function mismatch(expected, actual) {
    const index = expected.findIndex((value, i) => value !== actual[i])
    return index === -1 ? null : { index, expected: expected[index], actual: actual[index] }
  }

  async function capture(name, actual, expected, counts) {
    const hash = new Uint8Array(await crypto.subtle.digest('SHA-256', actual))
    return { name, bytes: actual.length, mismatch: mismatch(expected, actual), counts,
      sha256: Array.from(hash, byte => byte.toString(16).padStart(2, '0')).join(''),
      raw: retainRaw ? actual.toBase64() : undefined }
  }

  try {
    compositor.resize(width, height)
    const captures = []
    for (const { name, opacity, scale } of cases) {
      const counts = initialCounts()
      const actual = read(compositor.render(onePass(opacity), fetchSource, counts))
      captures.push(await capture(name, actual, reference(under, over, scale), counts))
    }

    // Both branches reuse the same immutable texture, and the final pass
    // samples intermediates from both after an unrelated dead source.
    const graph = { width, height, output: 6,
      nodes: [source, source, op(1, 2, 0.5), source, op(3, 1, 0.5), op(5, 3, 1)] }
    const counts = initialCounts(), uploaded = []
    const actual = read(compositor.render(graph, id => {
      uploaded.push(id)
      return fetchSource(id)
    }, counts))
    const first = reference(under, over, cases[3].scale)
    const branch = reference(first, under, cases[3].scale)
    captures.push(await capture('branched-chain', actual, reference(branch, first, a => a), counts))

    const mutated = quantized.createWebglCompositor(gl)
    try {
      mutated.resize(width, height)
      const actual = read(mutated.render(onePass(cases[2].opacity), fetchSource, initialCounts()))
      const expected = reference(under, over, cases[2].scale)
      const tie = (255 * 4) + 3 // background alpha 0, foreground alpha 255
      return { renderer, captures, uploaded,
        control: { firstMismatch: mismatch(expected, actual), expected: expected[tie], actual: actual[tie] } }
    } finally { mutated.close() }
  } finally { gl.deleteFramebuffer(inspect); compositor.close() }
}
