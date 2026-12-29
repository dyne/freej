// The presentation program is local to the worker. Portable scene operation
// shaders use the separate versioned operation contract.
const vertex = `#version 300 es
precision highp float;
precision highp int;
out vec2 uv;
void main() {
  vec2 corner = vec2(float(gl_VertexID & 1), float(gl_VertexID >> 1));
  gl_Position = vec4(corner * 2.0 - 1.0, 0.0, 1.0);
  uv = vec2(corner.x, 1.0 - corner.y);
}`

const fragment = `#version 300 es
precision highp float;
uniform sampler2D frameTexture;
in vec2 uv;
layout(location = 0) out vec4 pixel;
void main() {
  pixel = texture(frameTexture, uv);
}`

function requireWebgl(condition, code, message) {
  if (!condition) throw Object.assign(new Error(message), { code })
}

function attach(gl, program, type, source) {
  const shader = gl.createShader(type)
  requireWebgl(shader, 'webgl2-allocation', 'Could not allocate the WebGL 2 presentation shader.')
  try {
    gl.shaderSource(shader, source)
    gl.compileShader(shader)
    requireWebgl(gl.getShaderParameter(shader, gl.COMPILE_STATUS), 'webgl2-shader',
      'Could not compile the WebGL 2 presentation shader.')
    gl.attachShader(program, shader)
  } finally { gl.deleteShader(shader) }
}

// Probe a private canvas on the worker. A successful probe owns its context,
// texture and program for the lifetime of the selected worker session.
export function probeWebglPresenter(width, height) {
  requireWebgl(typeof OffscreenCanvas === 'function', 'offscreen-unavailable',
    'WebGL 2 presentation requires worker OffscreenCanvas.')
  const canvas = new OffscreenCanvas(2, 2)
  requireWebgl(typeof canvas.transferToImageBitmap === 'function', 'bitmap-unavailable',
    'WebGL 2 presentation requires worker ImageBitmap transfer.')
  const gl = canvas.getContext('webgl2', { alpha: true, premultipliedAlpha: false,
    antialias: false, depth: false, stencil: false, preserveDrawingBuffer: false })
  requireWebgl(gl, 'webgl2-unavailable', 'WebGL 2 is unavailable in the FreeJ worker.')

  let program, texture
  function close() {
    if (texture) gl.deleteTexture(texture)
    if (program) gl.deleteProgram(program)
    gl.getExtension('WEBGL_lose_context')?.loseContext()
  }
  function check(code, message) {
    requireWebgl(!gl.isContextLost() && gl.getError() === gl.NO_ERROR, code, message)
  }
  function resize(w, h) {
    canvas.width = w
    canvas.height = h
    requireWebgl(gl.drawingBufferWidth === w && gl.drawingBufferHeight === h,
      'webgl2-limits', 'The WebGL 2 drawing buffer cannot fit the scene.')
    gl.viewport(0, 0, w, h)
    gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA8, w, h, 0, gl.RGBA, gl.UNSIGNED_BYTE, null)
    check('webgl2-format', 'Could not allocate the WebGL 2 RGBA8 scene texture.')
    return w * h * 4
  }
  function upload(pixels) {
    gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, canvas.width, canvas.height,
      gl.RGBA, gl.UNSIGNED_BYTE, pixels)
    check('webgl2-upload', 'The WebGL 2 scene upload failed.')
  }
  function draw() {
    gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4)
    check('webgl2-draw', 'The WebGL 2 presentation draw failed.')
  }
  const takeBitmap = () => canvas.transferToImageBitmap()

  try {
    const maxTexture = gl.getParameter(gl.MAX_TEXTURE_SIZE)
    const [maxWidth, maxHeight] = gl.getParameter(gl.MAX_VIEWPORT_DIMS)
    requireWebgl(width <= Math.min(maxTexture, maxWidth) && height <= Math.min(maxTexture, maxHeight),
      'webgl2-limits', 'The WebGL 2 limits cannot fit the scene.')
    program = gl.createProgram()
    texture = gl.createTexture()
    requireWebgl(program && texture, 'webgl2-allocation', 'Could not allocate WebGL 2 presentation resources.')
    attach(gl, program, gl.VERTEX_SHADER, vertex)
    attach(gl, program, gl.FRAGMENT_SHADER, fragment)
    gl.linkProgram(program)
    requireWebgl(gl.getProgramParameter(program, gl.LINK_STATUS), 'webgl2-shader',
      'Could not link the WebGL 2 presentation program.')
    const sampler = gl.getUniformLocation(program, 'frameTexture')
    requireWebgl(sampler !== null, 'webgl2-shader', 'The WebGL 2 presentation sampler is unavailable.')
    gl.useProgram(program)
    gl.uniform1i(sampler, 0)
    gl.activeTexture(gl.TEXTURE0)
    gl.bindTexture(gl.TEXTURE_2D, texture)
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.NEAREST)
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.NEAREST)
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE)
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE)
    gl.pixelStorei(gl.UNPACK_ALIGNMENT, 1)
    gl.pixelStorei(gl.UNPACK_FLIP_Y_WEBGL, false)
    gl.pixelStorei(gl.UNPACK_PREMULTIPLY_ALPHA_WEBGL, false)
    gl.pixelStorei(gl.UNPACK_COLORSPACE_CONVERSION_WEBGL, gl.NONE)
    if ('drawingBufferColorSpace' in gl) gl.drawingBufferColorSpace = 'srgb'
    if ('unpackColorSpace' in gl) gl.unpackColorSpace = 'srgb'
    gl.disable(gl.BLEND)
    gl.disable(gl.DITHER)
    resize(2, 2)
    const framebuffer = gl.createFramebuffer()
    requireWebgl(framebuffer, 'webgl2-allocation', 'Could not allocate the WebGL 2 probe framebuffer.')
    try {
      gl.bindFramebuffer(gl.FRAMEBUFFER, framebuffer)
      gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0, gl.TEXTURE_2D, texture, 0)
      requireWebgl(gl.checkFramebufferStatus(gl.FRAMEBUFFER) === gl.FRAMEBUFFER_COMPLETE,
        'webgl2-format', 'The WebGL 2 RGBA8 framebuffer is incomplete.')
    } finally {
      gl.bindFramebuffer(gl.FRAMEBUFFER, null)
      gl.deleteFramebuffer(framebuffer)
    }

    // Exercise the same upload, program, default target and bitmap creation
    // used for playback. The probe never requests a synchronous readback.
    upload(new Uint8Array([
      255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255
    ]))
    draw()
    const bitmap = takeBitmap()
    try {
      requireWebgl(bitmap.width === 2 && bitmap.height === 2, 'bitmap-unavailable',
        'WebGL 2 could not produce a presentation ImageBitmap.')
    } finally { bitmap.close() }
    return { resize, upload, draw, takeBitmap, close }
  } catch (error) {
    close()
    throw error
  }
}
