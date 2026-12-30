export const fullscreenVertex = `#version 300 es
precision highp float;
precision highp int;
void main() {
  vec2 corner = vec2(float(gl_VertexID & 1), float(gl_VertexID >> 1));
  gl_Position = vec4(corner * 2.0 - 1.0, 0.0, 1.0);
}`

const overFragment = `#version 300 es
precision highp float;
precision highp int;
precision highp usampler2D;
uniform usampler2D backgroundTexture;
uniform usampler2D foregroundTexture;
uniform uvec4 opacityAlpha[64];
uniform uint blendMode;
uniform uint layerOpacity;
uniform uvec4 clipBounds;
layout(location = 0) out uvec4 pixel;
void main() {
  ivec2 at = ivec2(gl_FragCoord.xy);
  uvec4 under = texelFetch(backgroundTexture, at, 0);
  if (blendMode != 0u &&
      (any(lessThan(uvec2(at), clipBounds.xy)) || any(greaterThanEqual(uvec2(at), clipBounds.zw)))) {
    pixel = under;
    return;
  }
  uvec4 over = texelFetch(foregroundTexture, at, 0);
  if (blendMode != 0u) {
    uvec4 after = under;
    if (blendMode == 3u) after = min(over + under, uvec4(255));
    if (blendMode == 4u) after = max(over, under) - under;
    if (blendMode == 6u) after = max(over, under) - min(over, under);
    if (blendMode == 7u) after = min(over * under, uvec4(255));
    pixel = (after * layerOpacity + under * (255u - layerOpacity) + 127u) / 255u;
    return;
  }
  uint a = opacityAlpha[over.a >> 2u][over.a & 3u];
  if (a == 0u) {
    pixel = under;
  } else if (a == 255u || under.a == 0u) {
    pixel = uvec4(over.rgb, a);
  } else {
    uint b = under.a * (255u - a);
    uint alpha = a * 255u + b;
    pixel = uvec4((over.rgb * (a * 255u) + under.rgb * b + alpha / 2u) / alpha,
                  (alpha + 127u) / 255u);
  }
}`

// Scene textures store BGRA bytes. Calculate luma and key distance in logical
// RGB and return BGRA to the next integer pass or final presentation.
const colorFragment = `#version 300 es
precision highp float;
precision highp int;
precision highp usampler2D;
uniform usampler2D sourceTexture;
uniform ivec4 modeAmountThresholdSoftness;
uniform ivec3 keyRgb;
layout(location = 0) out uvec4 pixel;

int roundedQ8(int n) {
  int biased = n + 128;
  return biased >= 0 ? biased / 256 : -((-biased + 255) / 256);
}

void main() {
  ivec4 value = ivec4(texelFetch(sourceTexture, ivec2(gl_FragCoord.xy), 0).bgra);
  ivec4 p = modeAmountThresholdSoftness;
  if (p.x == 3) {
    ivec3 delta = abs(value.rgb - keyRgb);
    int distance = max(delta.r, max(delta.g, delta.b));
    int coverage = distance <= p.z ? 0 : 255;
    if (p.w > 0 && distance > p.z) coverage = min(255, ((distance - p.z) * 255 + p.w / 2) / p.w);
    value.a = (value.a * coverage + 127) / 255;
  } else {
    int luma = (77 * value.r + 150 * value.g + 29 * value.b + 128) / 256;
    for (int c = 0; c < 3; ++c) {
      if (p.x == 0) value[c] += p.y;
      else if (p.x == 1) value[c] = 128 + roundedQ8((value[c] - 128) * p.y);
      else value[c] = luma + roundedQ8((value[c] - luma) * p.y);
    }
    value.rgb = clamp(value.rgb, ivec3(0), ivec3(255));
  }
  pixel = uvec4(value.bgra);
}`

const transitionFragment = `#version 300 es
precision highp float;
precision highp int;
precision highp usampler2D;
uniform usampler2D firstTexture;
uniform usampler2D secondTexture;
uniform usampler2D matteTexture;
uniform ivec4 modeProgressExtent;
layout(location = 0) out uvec4 pixel;

void main() {
  ivec2 at = ivec2(gl_FragCoord.xy);
  int mode = modeProgressExtent.x;
  uint p = uint(modeProgressExtent.y);
  if (p == 0u) {
    pixel = texelFetch(firstTexture, at, 0);
    return;
  }
  if (p == 65536u) {
    pixel = texelFetch(secondTexture, at, 0);
    return;
  }
  if (mode == 0) {
    uvec4 a = texelFetch(firstTexture, at, 0);
    uvec4 b = texelFetch(secondTexture, at, 0);
    pixel = (a * (65536u - p) + b * p + 32768u) >> 16u;
    return;
  }
  bool chooseSecond;
  if (mode == 5) {
    uvec3 rgb = texelFetch(matteTexture, at, 0).bgr;
    uint luma = (77u * rgb.r + 150u * rgb.g + 29u * rgb.b + 128u) >> 8u;
    chooseSecond = luma * 256u <= p;
  } else {
    bool horizontal = mode < 3;
    int extent = horizontal ? modeProgressExtent.z : modeProgressExtent.w;
    int coordinate = horizontal ? at.x : at.y;
    if (mode == 2 || mode == 4) coordinate = extent - 1 - coordinate;
    chooseSecond = uint(coordinate) * 65536u < p * uint(extent);
  }
  pixel = chooseSecond ? texelFetch(secondTexture, at, 0) : texelFetch(firstTexture, at, 0);
}`

const generateFragment = `#version 300 es
precision highp float;
precision highp int;
uniform uvec3 solidPhaseValue;
layout(location = 0) out uvec4 pixel;

void main() {
  uint phase = solidPhaseValue.y;
  uint value = solidPhaseValue.z;
  if (solidPhaseValue.x != 0u) {
    pixel = uvec4((value >> 8u) & 255u, (value >> 16u) & 255u, value >> 24u, value & 255u);
    return;
  }
  uvec2 at = uvec2(gl_FragCoord.xy);
  uint r = (at.x + phase + (value & 255u)) & 255u;
  uint g = (at.y + phase + ((value >> 8u) & 255u)) & 255u;
  uint b = ((at.x / 8u + at.y / 8u + phase + ((value >> 16u) & 255u)) & 1u) * 255u;
  pixel = uvec4(b, g, r, value >> 24u);
}`

// Logical texture bytes. The browser owns its drawing buffer, bitmap and
// opaque copies, which are outside this pool.
export const compositionBudget = 32 * 1024 * 1024

export function requireWebgl(condition, code, message) {
  if (!condition) throw Object.assign(new Error(message), { code })
}

export function checkWebgl(gl, code, message) {
  requireWebgl(!gl.isContextLost(), 'webgl2-context-lost', 'The WebGL 2 scene context is lost.')
  requireWebgl(gl.getError() === gl.NO_ERROR, code, message)
}

export function createWebglProgram(gl, fragment, name) {
  const program = gl.createProgram()
  requireWebgl(program, 'webgl2-allocation', `Could not allocate the WebGL 2 ${name} program.`)
  try {
    for (const [type, source] of [[gl.VERTEX_SHADER, fullscreenVertex], [gl.FRAGMENT_SHADER, fragment]]) {
      const shader = gl.createShader(type)
      requireWebgl(shader, 'webgl2-allocation', `Could not allocate the WebGL 2 ${name} shader.`)
      try {
        gl.shaderSource(shader, source)
        gl.compileShader(shader)
        requireWebgl(gl.getShaderParameter(shader, gl.COMPILE_STATUS), 'webgl2-shader',
          `Could not compile the WebGL 2 ${name} shader.`)
        gl.attachShader(program, shader)
      } finally { gl.deleteShader(shader) }
    }
    gl.linkProgram(program)
    requireWebgl(gl.getProgramParameter(program, gl.LINK_STATUS), 'webgl2-shader',
      `Could not link the WebGL 2 ${name} program.`)
    return program
  } catch (error) {
    gl.deleteProgram(program)
    throw error
  }
}

export function requireUniform(gl, program, name) {
  const location = gl.getUniformLocation(program, name)
  requireWebgl(location !== null, 'webgl2-shader', `Missing WebGL 2 uniform ${name}.`)
  return location
}

const gaussianFragment = `#version 300 es
precision highp int;
uniform highp usampler2D sourceTexture;
uniform ivec2 direction;
uniform int radius;
uniform highp uint weights[9];
layout(location=0) out highp uvec4 pixel;
void main() {
  ivec2 at = ivec2(gl_FragCoord.xy);
  ivec2 last = textureSize(sourceTexture, 0) - 1;
  uvec4 sum = uvec4(0u);
  for (int d = -radius; d <= radius; ++d) {
    ivec2 sampleAt = clamp(at + d * direction, ivec2(0), last);
    sum += texelFetch(sourceTexture, sampleAt, 0) * weights[abs(d)];
  }
  pixel = (sum + 8192u) / 16384u;
}`

const convolutionFragment = `#version 300 es
precision highp int;
uniform highp usampler2D sourceTexture;
uniform int weights[9];
uniform int bias;
layout(location=0) out highp uvec4 pixel;
void main() {
  ivec2 at = ivec2(gl_FragCoord.xy);
  ivec2 last = textureSize(sourceTexture, 0) - 1;
  ivec3 sum = ivec3(bias);
  for (int i = 0; i < 9; ++i) {
    ivec2 sampleAt = clamp(at + ivec2(i % 3 - 1, i / 3 - 1), ivec2(0), last);
    sum += ivec3(texelFetch(sourceTexture, sampleAt, 0).rgb) * weights[i];
  }
  uvec3 rgb = uvec3(min(ivec3(255), (max(sum, ivec3(0)) + 128) / 256));
  pixel = uvec4(rgb, texelFetch(sourceTexture, at, 0).a);
}`

const glowFragment = `#version 300 es
precision highp int;
uniform highp usampler2D sourceTexture;
uniform highp usampler2D haloTexture;
uniform uvec4 compositeThresholdSpreadGain;
uniform uvec3 tint;
layout(location=0) out highp uvec4 pixel;
void main() {
  ivec2 at = ivec2(gl_FragCoord.xy);
  uvec4 source = texelFetch(sourceTexture, at, 0);
  uvec4 p = compositeThresholdSpreadGain;
  if (p.x == 0u) {
    uint peak = max(source.r, max(source.g, source.b));
    uint maskAlpha = 0u;
    if (peak >= p.y) maskAlpha = source.a;
    else if (peak + p.z > p.y) maskAlpha = (source.a * (peak + p.z - p.y) + p.z / 2u) / p.z;
    pixel = uvec4(0u, 0u, 0u, maskAlpha);
    return;
  }
  uint haloAlpha = (texelFetch(haloTexture, at, 0).a * p.w + 127u) / 255u;
  if (haloAlpha == 0u || source.a == 255u) pixel = source;
  else if (source.a == 0u) pixel = uvec4(tint, haloAlpha);
  else {
    uint foreground = source.a * 255u, background = haloAlpha * (255u - source.a);
    uint alpha = foreground + background;
    pixel = uvec4((source.rgb * foreground + tint * background + alpha / 2u) / alpha,
                  (alpha + 127u) / 255u);
  }
}`

function inputs(node) {
  if (node.kind === 'source' || node.kind === 'generate') return []
  if (node.kind === 'color' || node.kind === 'gaussian' || node.kind === 'convolution' || node.kind === 'glow')
    return [node.source]
  if (node.kind === 'transition')
    return node.matte ? [node.first, node.second, node.matte] : [node.first, node.second]
  return [node.background, node.foreground]
}

export function planComposition(graph) {
  const { nodes, output } = graph
  const uses = new Uint8Array(nodes.length + 1)
  uses[output] = 1 // The final texture stays live through the display draw.
  for (let id = output; id > 0; --id)
    if (uses[id]) for (const input of inputs(nodes[id - 1])) uses[input]++

  const remaining = uses.slice()
  let live = 0, peak = 0, passes = 0, effectPasses = 0, generationPasses = 0
  for (let id = 1; id <= output; ++id) {
    if (!uses[id]) continue
    const node = nodes[id - 1]
    const scratch = Number(node.kind === 'gaussian' || node.kind === 'glow')
    peak = Math.max(peak, ++live + scratch)
    if (scratch) {
      const spatialPasses = node.kind === 'glow' && node.radius ? 4 : 2
      passes += spatialPasses
      effectPasses += spatialPasses
    } else {
      if (node.kind !== 'source') passes++
      if (node.kind === 'color' || node.kind === 'transition' || node.kind === 'convolution') effectPasses++
    }
    if (node.kind === 'generate') generationPasses++
    for (const input of inputs(node)) if (--remaining[input] === 0) --live
  }
  return { uses, peak, passes, effectPasses, generationPasses }
}

export function createWebglCompositor(gl, budget = compositionBudget) {
  const slots = []
  const alpha = new Uint32Array(256)
  let width = 0, height = 0, bytes = 0
  let program, framebuffer, opacity, blendMode, layerOpacity, clipBounds
  let colorProgram, colorControls, colorKey
  let transitionProgram, transitionControls
  let generateProgram, generateControls
  let gaussianProgram, gaussianDirection, gaussianRadius, gaussianWeights
  let convolutionProgram, convolutionWeights, convolutionBias
  let glowProgram, glowControls, glowTint

  function close() {
    for (const texture of slots.splice(0)) gl.deleteTexture(texture)
    if (framebuffer) gl.deleteFramebuffer(framebuffer)
    if (program) gl.deleteProgram(program)
    if (colorProgram) gl.deleteProgram(colorProgram)
    if (transitionProgram) gl.deleteProgram(transitionProgram)
    if (generateProgram) gl.deleteProgram(generateProgram)
    if (gaussianProgram) gl.deleteProgram(gaussianProgram)
    if (convolutionProgram) gl.deleteProgram(convolutionProgram)
    if (glowProgram) gl.deleteProgram(glowProgram)
    framebuffer = program = colorProgram = transitionProgram = generateProgram = gaussianProgram = null
    convolutionProgram = glowProgram = null
  }

  function makeTexture() {
    const texture = gl.createTexture()
    requireWebgl(texture, 'webgl2-allocation', 'Could not allocate a WebGL 2 scene texture.')
    try {
      gl.activeTexture(gl.TEXTURE0)
      gl.bindTexture(gl.TEXTURE_2D, texture)
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.NEAREST)
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.NEAREST)
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE)
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE)
      gl.texStorage2D(gl.TEXTURE_2D, 1, gl.RGBA8UI, width, height)
      checkWebgl(gl, 'webgl2-format', 'Could not allocate the WebGL 2 RGBA8UI scene texture.')
    } catch (error) {
      gl.deleteTexture(texture)
      throw error
    }
    slots.push(texture)
    return texture
  }

  function resize(w, h) {
    const maxTexture = gl.getParameter(gl.MAX_TEXTURE_SIZE)
    const [maxWidth, maxHeight] = gl.getParameter(gl.MAX_VIEWPORT_DIMS)
    requireWebgl(Number.isInteger(w) && Number.isInteger(h) && w > 0 && h > 0 &&
      w <= Math.min(maxTexture, maxWidth) && h <= Math.min(maxTexture, maxHeight) && w * h * 4 <= budget,
    'webgl2-limits', 'The WebGL 2 limits cannot fit the scene.')
    for (const texture of slots.splice(0)) gl.deleteTexture(texture)
    width = w
    height = h
    bytes = w * h * 4
    const texture = makeTexture()
    try { bindTarget(texture) } finally { gl.bindFramebuffer(gl.FRAMEBUFFER, null) }
    return bytes
  }

  function bindTarget(texture) {
    gl.bindFramebuffer(gl.FRAMEBUFFER, framebuffer)
    gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0, gl.TEXTURE_2D, texture, 0)
    requireWebgl(gl.checkFramebufferStatus(gl.FRAMEBUFFER) === gl.FRAMEBUFFER_COMPLETE,
      'webgl2-format', 'The WebGL 2 RGBA8UI scene framebuffer is incomplete.')
  }

  function upload(texture, pixels, counts) {
    gl.activeTexture(gl.TEXTURE0)
    gl.bindTexture(gl.TEXTURE_2D, texture)
    gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, width, height, gl.RGBA_INTEGER, gl.UNSIGNED_BYTE, pixels)
    counts.upload_calls++
    counts.upload_bytes += bytes
    checkWebgl(gl, 'webgl2-upload', 'The WebGL 2 scene upload failed.')
  }

  function uploadRgba(pixels, counts) {
    const texture = slots[0]
    // Uint8ClampedArray is not an RGBA_INTEGER/UNSIGNED_BYTE upload type.
    upload(texture, new Uint8Array(pixels.buffer, pixels.byteOffset, pixels.byteLength), counts)
    counts.texture_peak_bytes = slots.length * bytes
    return texture
  }

  function readRgba(texture, pixels, counts) {
    try {
      bindTarget(texture)
      // The integer target remains in logical row order and is sampled as
      // BGRA by the presenter. Use byte readback only when the device supports
      // it directly. The caller can recover the same revision on the CPU.
      if (gl.getParameter(gl.IMPLEMENTATION_COLOR_READ_FORMAT) !== gl.RGBA_INTEGER ||
          gl.getParameter(gl.IMPLEMENTATION_COLOR_READ_TYPE) !== gl.UNSIGNED_BYTE) return false
      const bytes = new Uint8Array(pixels.buffer, pixels.byteOffset, pixels.byteLength)
      gl.readPixels(0, 0, width, height, gl.RGBA_INTEGER, gl.UNSIGNED_BYTE, bytes)
      checkWebgl(gl, 'webgl2-readback', 'Could not read the WebGL 2 scene bytes.')
      counts.download_calls++
      counts.download_bytes += bytes.length
      for (let i = 0; i < bytes.length; i += 4) {
        const blue = bytes[i]
        bytes[i] = bytes[i + 2]
        bytes[i + 2] = blue
      }
      return true
    } finally { gl.bindFramebuffer(gl.FRAMEBUFFER, null) }
  }

  function bindInput(unit, texture) {
    gl.activeTexture(unit)
    gl.bindTexture(gl.TEXTURE_2D, texture)
  }

  function setColor(texture, controls) {
    if (!colorProgram) {
      const prepared = createWebglProgram(gl, colorFragment, 'color')
      try {
        gl.useProgram(prepared)
        gl.uniform1i(requireUniform(gl, prepared, 'sourceTexture'), 0)
        colorControls = requireUniform(gl, prepared, 'modeAmountThresholdSoftness')
        colorKey = requireUniform(gl, prepared, 'keyRgb')
        colorProgram = prepared
      } catch (error) {
        gl.deleteProgram(prepared)
        throw error
      }
    }
    gl.useProgram(colorProgram)
    bindInput(gl.TEXTURE0, texture)
    const [mode, amount, threshold, softness, red, green, blue] = controls
    gl.uniform4i(colorControls, mode, amount, threshold, softness)
    gl.uniform3i(colorKey, red, green, blue)
  }

  function setTransition(node, first, second, matte) {
    requireWebgl(first && second && (node.mode === 5 ? matte : !node.matte), 'webgl2-bindings',
      'Invalid WebGL 2 transition input textures.')
    if (!transitionProgram) {
      const prepared = createWebglProgram(gl, transitionFragment, 'transition')
      try {
        gl.useProgram(prepared)
        gl.uniform1i(requireUniform(gl, prepared, 'firstTexture'), 0)
        gl.uniform1i(requireUniform(gl, prepared, 'secondTexture'), 1)
        gl.uniform1i(requireUniform(gl, prepared, 'matteTexture'), 2)
        transitionControls = requireUniform(gl, prepared, 'modeProgressExtent')
        transitionProgram = prepared
      } catch (error) {
        gl.deleteProgram(prepared)
        throw error
      }
    }
    gl.useProgram(transitionProgram)
    bindInput(gl.TEXTURE0, first)
    bindInput(gl.TEXTURE1, second)
    bindInput(gl.TEXTURE2, matte ?? first)
    gl.uniform4i(transitionControls, node.mode, node.progress, width, height)
  }

  function setComposition(node, background, foreground) {
    gl.useProgram(program)
    bindInput(gl.TEXTURE0, background)
    bindInput(gl.TEXTURE1, foreground)
    gl.uniform1ui(blendMode, node.kind === 'blend' ? node.mode : 0)
    if (node.kind === 'blend') {
      gl.uniform1ui(layerOpacity, node.opacity)
      gl.uniform4uiv(clipBounds, node.clip)
    } else {
      // Math.round on this nonnegative range matches std::lround on the
      // original binary64 opacity product.
      for (let a = 0; a < alpha.length; ++a) alpha[a] = Math.round(a * node.opacity)
      gl.uniform4uiv(opacity, alpha)
    }
  }

  function setGenerator(node) {
    if (!generateProgram) {
      const prepared = createWebglProgram(gl, generateFragment, 'generator')
      try {
        generateControls = requireUniform(gl, prepared, 'solidPhaseValue')
        generateProgram = prepared
      } catch (error) {
        gl.deleteProgram(prepared)
        throw error
      }
    }
    gl.useProgram(generateProgram)
    gl.uniform3ui(generateControls, Number(node.solid), node.phase, node.value)
  }

  function setGaussian(node) {
    if (!gaussianProgram) {
      const prepared = createWebglProgram(gl, gaussianFragment, 'Gaussian')
      try {
        gl.useProgram(prepared)
        gl.uniform1i(requireUniform(gl, prepared, 'sourceTexture'), 0)
        gaussianDirection = requireUniform(gl, prepared, 'direction')
        gaussianRadius = requireUniform(gl, prepared, 'radius')
        gaussianWeights = requireUniform(gl, prepared, 'weights[0]')
        gaussianProgram = prepared
      } catch (error) {
        gl.deleteProgram(prepared)
        throw error
      }
    }
    gl.useProgram(gaussianProgram)
    gl.uniform1i(gaussianRadius, node.radius)
    gl.uniform1uiv(gaussianWeights, node.weights)
  }

  function submitSpatialPass(counts) {
    gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4)
    counts.spatial_passes++
    counts.draw_passes++
    checkWebgl(gl, 'webgl2-draw', 'The WebGL 2 spatial draw failed.')
  }

  function drawGaussianAxes(node, source, horizontal, vertical, counts) {
    setGaussian(node)
    for (const [output, input, dx, dy] of [[horizontal, source, 1, 0], [vertical, horizontal, 0, 1]]) {
      bindTarget(output)
      bindInput(gl.TEXTURE0, input)
      gl.uniform2i(gaussianDirection, dx, dy)
      submitSpatialPass(counts)
    }
  }

  function glowPass(node, source, target, halo, counts) {
    if (!glowProgram) {
      const prepared = createWebglProgram(gl, glowFragment, 'glow')
      try {
        gl.useProgram(prepared)
        gl.uniform1i(requireUniform(gl, prepared, 'sourceTexture'), 0)
        gl.uniform1i(requireUniform(gl, prepared, 'haloTexture'), 1)
        glowControls = requireUniform(gl, prepared, 'compositeThresholdSpreadGain')
        glowTint = requireUniform(gl, prepared, 'tint')
        glowProgram = prepared
      } catch (error) {
        gl.deleteProgram(prepared)
        throw error
      }
    }
    gl.useProgram(glowProgram)
    bindTarget(target)
    bindInput(gl.TEXTURE0, source)
    bindInput(gl.TEXTURE1, halo ?? source)
    gl.uniform4ui(glowControls, Number(Boolean(halo)), node.threshold, node.spread, node.gain)
    // The logical texture is BGRA, including the final tint.
    gl.uniform3ui(glowTint, node.color & 255, (node.color >>> 8) & 255, node.color >>> 16)
    submitSpatialPass(counts)
  }

  function drawSpatial(node, source, scratch, target, counts) {
    requireWebgl(source && scratch && target && source !== scratch && source !== target && scratch !== target,
      'webgl2-bindings', 'The spatial effect needs distinct input, scratch and output textures.')
    if (node.kind === 'glow') {
      glowPass(node, source, scratch, null, counts)
      if (node.radius) drawGaussianAxes(node, scratch, target, scratch, counts)
      glowPass(node, source, target, scratch, counts)
    } else drawGaussianAxes(node, source, scratch, target, counts)
  }

  function setConvolution(node, source, target) {
    requireWebgl(source && target !== source, 'webgl2-bindings', 'The convolution needs distinct textures.')
    if (!convolutionProgram) {
      const prepared = createWebglProgram(gl, convolutionFragment, 'convolution')
      try {
        gl.useProgram(prepared)
        gl.uniform1i(requireUniform(gl, prepared, 'sourceTexture'), 0)
        convolutionWeights = requireUniform(gl, prepared, 'weights[0]')
        convolutionBias = requireUniform(gl, prepared, 'bias')
        convolutionProgram = prepared
      } catch (error) {
        gl.deleteProgram(prepared)
        throw error
      }
    }
    gl.useProgram(convolutionProgram)
    bindInput(gl.TEXTURE0, source)
    gl.uniform1iv(convolutionWeights, node.weights)
    gl.uniform1i(convolutionBias, node.bias)
  }

  function render(graph, sourcePixels, counts, { uses, peak } = planComposition(graph)) {
    requireWebgl(graph.width === width && graph.height === height, 'webgl2-limits',
      'The frame graph extent differs from the scene textures.')
    if (peak * bytes > budget) return null
    const available = slots.slice()
    const textures = []
    function acquire() {
      const reused = available.pop()
      if (reused) return reused
      const texture = makeTexture()
      counts.texture_bytes += bytes
      counts.texture_peak_bytes = slots.length * bytes
      return texture
    }
    counts.texture_peak_bytes = slots.length * bytes
    gl.viewport(0, 0, width, height)
    try {
      for (let id = 1; id <= graph.output; ++id) {
        if (!uses[id]) continue
        const node = graph.nodes[id - 1]
        const target = acquire()
        textures[id] = target
        if (node.kind === 'source') {
          upload(target, sourcePixels(id), counts)
          continue
        }

        if (node.kind === 'gaussian' || node.kind === 'glow') {
          const scratch = acquire()
          drawSpatial(node, textures[node.source], scratch, target, counts)
          available.push(scratch)
        } else {
          bindTarget(target)
          if (node.kind === 'color') setColor(textures[node.source], node.controls)
          else if (node.kind === 'transition')
            setTransition(node, textures[node.first], textures[node.second], textures[node.matte])
          else if (node.kind === 'generate') setGenerator(node)
          else if (node.kind === 'convolution') setConvolution(node, textures[node.source], target)
          else setComposition(node, textures[node.background], textures[node.foreground])
          gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4)
          if (node.kind === 'color') counts.color_passes++
          else if (node.kind === 'transition') counts.transition_passes++
          else if (node.kind === 'generate') counts.generation_passes++
          else if (node.kind === 'convolution') counts.spatial_passes++
          else counts.composition_passes++
          counts.draw_passes++
          const pass = node.kind === 'blend' || node.kind === 'over' ? 'composition' : node.kind
          checkWebgl(gl, 'webgl2-draw', `The WebGL 2 ${pass} draw failed.`)
        }
        // Commands in this context execute in order. A slot only comes back
        // into the pool after its last sampling draw has been submitted.
        for (const input of inputs(node)) if (--uses[input] === 0) {
          available.push(textures[input])
          textures[input] = null
        }
      }
      return textures[graph.output]
    } finally { gl.bindFramebuffer(gl.FRAMEBUFFER, null) }
  }

  try {
    program = createWebglProgram(gl, overFragment, 'composition')
    framebuffer = gl.createFramebuffer()
    requireWebgl(framebuffer, 'webgl2-allocation', 'Could not allocate the WebGL 2 scene framebuffer.')
    gl.useProgram(program)
    gl.uniform1i(requireUniform(gl, program, 'backgroundTexture'), 0)
    gl.uniform1i(requireUniform(gl, program, 'foregroundTexture'), 1)
    opacity = requireUniform(gl, program, 'opacityAlpha[0]')
    blendMode = requireUniform(gl, program, 'blendMode')
    layerOpacity = requireUniform(gl, program, 'layerOpacity')
    clipBounds = requireUniform(gl, program, 'clipBounds')
    gl.pixelStorei(gl.UNPACK_ALIGNMENT, 1)
    gl.disable(gl.BLEND)
    gl.disable(gl.DITHER)
    return { resize, render, uploadRgba, readRgba, close, textureBytes: () => slots.length * bytes }
  } catch (error) {
    close()
    throw error
  }
}
