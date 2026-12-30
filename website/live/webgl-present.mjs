import { checkWebgl, createWebglCompositor, createWebglProgram, fitsCanvasDevice, planComposition, requireUniform, requireWebgl } from './webgl-compose.mjs'

const fenceTimeoutMs = 1000

// Offscreen composition addresses the first logical row as texture row zero.
// Only this program flips rows for the canvas and converts bytes to display
// values. The default framebuffer uses straight alpha.
const fragment = `#version 300 es
precision highp float;
precision highp int;
precision highp usampler2D;
uniform usampler2D frameTexture;
uniform bool sourceIsBgra;
layout(location = 0) out vec4 pixel;
void main() {
  ivec2 at = ivec2(gl_FragCoord.xy);
  at.y = textureSize(frameTexture, 0).y - 1 - at.y;
  uvec4 bytes = texelFetch(frameTexture, at, 0);
  pixel = vec4(sourceIsBgra ? bytes.bgra : bytes) / 255.0;
}`

// A successful probe owns its canvas, texture pool and programs for the
// lifetime of the selected worker session.
export function probeWebglPresenter(width, height, memoryPlan) {
  requireWebgl(typeof OffscreenCanvas === 'function', 'offscreen-unavailable',
    'WebGL 2 presentation requires worker OffscreenCanvas.')
  const canvas = new OffscreenCanvas(2, 2)
  requireWebgl(typeof canvas.transferToImageBitmap === 'function', 'bitmap-unavailable',
    'WebGL 2 presentation requires worker ImageBitmap transfer.')
  const gl = canvas.getContext('webgl2', { alpha: true, premultipliedAlpha: false,
    antialias: false, depth: false, stencil: false, preserveDrawingBuffer: false })
  requireWebgl(gl, 'webgl2-unavailable', 'WebGL 2 is unavailable in the FreeJ worker.')

  let program, compositor, sourceIsBgra, flight, retired
  let epoch = 1, closed = false, lost = false
  let sceneWidth = width, sceneHeight = height
  let devicePeakBytes = 0

  function releaseFlight(ticket) {
    if (flight !== ticket || !ticket) return
    gl.deleteSync(ticket.fence)
    flight = null
  }
  function releaseGraphics() {
    compositor?.close()
    if (program) gl.deleteProgram(program)
    compositor = program = sourceIsBgra = null
  }
  function invalidate() {
    epoch++
    releaseFlight(flight)
    if (retired?.fence) gl.deleteSync(retired.fence)
    retired = null
    releaseGraphics()
  }
  function markLost() {
    if (!closed && !lost) {
      lost = true
      invalidate()
    }
  }
  function onLost(event) {
    event.preventDefault()
    markLost()
  }
  function onRestored() {
    lost = false
  }
  canvas.addEventListener?.('webglcontextlost', onLost)
  canvas.addEventListener?.('webglcontextrestored', onRestored)

  function close() {
    if (closed) return
    closed = true
    canvas.removeEventListener?.('webglcontextlost', onLost)
    canvas.removeEventListener?.('webglcontextrestored', onRestored)
    invalidate()
    if (!gl.isContextLost()) gl.getExtension('WEBGL_lose_context')?.loseContext()
  }
  function requireContext() {
    requireWebgl(!closed, 'webgl2-closed', 'The WebGL 2 presenter is closed.')
    if (gl.isContextLost()) markLost()
    requireWebgl(!lost, 'webgl2-context-lost', 'The WebGL 2 scene context is lost.')
  }
  function resetAfterFailure() {
    if (gl.isContextLost()) markLost()
    else if (!closed && !lost) {
      // Prior commands may still reference the texture pool. Keep one
      // retiring epoch and use CPU pixels until its fence completes. A broken
      // fence leaves that epoch quarantined until context loss or shutdown.
      retired = { fence: flight?.fence ?? gl.fenceSync(gl.SYNC_GPU_COMMANDS_COMPLETE, 0) }
      flight = null
      epoch++
      gl.flush()
    }
  }
  function collectRetired() {
    if (!retired) return
    const status = retired.fence ? gl.clientWaitSync(retired.fence, 0, 0) : gl.WAIT_FAILED
    requireContext()
    requireWebgl(status === gl.ALREADY_SIGNALED || status === gl.CONDITION_SATISFIED,
      'webgl2-draining', 'The previous WebGL 2 epoch is still retiring.')
    gl.deleteSync(retired.fence)
    retired = null
    releaseGraphics()
  }
  function resizeTarget(w, h, plan = memoryPlan) {
    const textureBytes = compositor.resize(w, h, plan)
    canvas.width = w
    canvas.height = h
    requireWebgl(gl.drawingBufferWidth === w && gl.drawingBufferHeight === h,
      'webgl2-limits', 'The WebGL 2 drawing buffer cannot fit the scene.')
    if (plan) {
      checkWebgl(gl, 'webgl2-allocation', 'Could not allocate the HD drawing buffer.')
      devicePeakBytes = Math.max(devicePeakBytes, plan.deviceOutputBytes + textureBytes)
    }
    return textureBytes
  }
  function resize(w, h) {
    requireContext()
    requireWebgl(!flight && !retired, 'webgl2-busy', 'The WebGL 2 drawable has outstanding work.')
    const textureBytes = resizeTarget(w, h)
    sceneWidth = w
    sceneHeight = h
    return textureBytes
  }
  function draw(texture, bgra, counts) {
    gl.viewport(0, 0, canvas.width, canvas.height)
    gl.useProgram(program)
    gl.uniform1i(sourceIsBgra, bgra ? 1 : 0)
    gl.activeTexture(gl.TEXTURE0)
    gl.bindTexture(gl.TEXTURE_2D, texture)
    gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4)
    counts.draw_passes++
    checkWebgl(gl, 'webgl2-draw', 'The WebGL 2 presentation draw failed.')
  }
  function buildPrograms() {
    program = createWebglProgram(gl, fragment, 'presentation')
    gl.useProgram(program)
    gl.uniform1i(requireUniform(gl, program, 'frameTexture'), 0)
    sourceIsBgra = requireUniform(gl, program, 'sourceIsBgra')
    gl.pixelStorei(gl.UNPACK_FLIP_Y_WEBGL, false)
    gl.pixelStorei(gl.UNPACK_PREMULTIPLY_ALPHA_WEBGL, false)
    gl.pixelStorei(gl.UNPACK_COLORSPACE_CONVERSION_WEBGL, gl.NONE)
    if ('drawingBufferColorSpace' in gl) gl.drawingBufferColorSpace = 'srgb'
    if ('unpackColorSpace' in gl) gl.unpackColorSpace = 'srgb'
    compositor = createWebglCompositor(gl, undefined, { retainSources: true })
  }

  function submit(graph, bgra, pixels, counts, observation) {
    requireContext()
    requireWebgl(!flight, 'webgl2-busy', 'The WebGL 2 drawable has an outstanding frame.')
    collectRetired()
    try {
      if (!compositor) {
        buildPrograms()
        counts.texture_bytes += resizeTarget(sceneWidth, sceneHeight)
      }
      const plan = planComposition(graph)
      // For a source or a single over/blend, the CPU result can serve both
      // outputs. Observe the final texture of resident effects.
      const useCpu = observation && plan.passes < 2 && !plan.effectPasses && !plan.generationPasses
      const texture = useCpu ? null : compositor.render(graph, bgra, counts, plan)
      if (texture) draw(texture, true, counts)
      else {
        if (!useCpu) counts.fallbacks++
        draw(compositor.uploadRgba(pixels(), counts), false, counts)
      }
      const fence = gl.fenceSync(gl.SYNC_GPU_COMMANDS_COMPLETE, 0)
      requireWebgl(fence, 'webgl2-fence', 'Could not fence the WebGL 2 frame.')
      flight = { fence, epoch, texture, observation, counts, width: canvas.width, height: canvas.height }
      gl.flush()
      return flight
    } catch (error) {
      resetAfterFailure()
      throw error
    }
  }

  async function publish(ticket, signal) {
    const deadline = performance.now() + fenceTimeoutMs
    function verify() {
      signal.throwIfAborted()
      requireContext()
      requireWebgl(flight === ticket && ticket.epoch === epoch &&
        ticket.width === canvas.width && ticket.height === canvas.height,
      'webgl2-stale-frame', 'The WebGL 2 frame no longer owns its drawable.')
    }
    try {
      for (;;) {
        verify()
        const status = gl.clientWaitSync(ticket.fence, 0, 0)
        requireContext()
        if (status === gl.ALREADY_SIGNALED || status === gl.CONDITION_SATISFIED) break
        requireWebgl(status === gl.TIMEOUT_EXPIRED, 'webgl2-fence', 'Waiting for the WebGL 2 frame failed.')
        requireWebgl(performance.now() < deadline, 'webgl2-timeout', 'The WebGL 2 frame fence timed out.')
        await new Promise(resolve => setTimeout(resolve, 2))
      }
      const bitmap = canvas.transferToImageBitmap()
      try {
        verify()
        checkWebgl(gl, 'webgl2-bitmap', 'Could not acquire the WebGL 2 output bitmap.')
        requireWebgl(bitmap.width === ticket.width && bitmap.height === ticket.height,
          'webgl2-bitmap', 'The WebGL 2 output bitmap has an invalid extent.')
        if (ticket.texture && ticket.observation)
          ticket.observed = compositor.readRgba(ticket.texture, ticket.observation, ticket.counts)
        return bitmap
      } catch (error) {
        bitmap.close()
        throw error
      }
    } catch (error) {
      if (!signal.aborted) resetAfterFailure()
      throw error
    } finally { releaseFlight(ticket) }
  }

  function resources() {
    const textureBytes = compositor?.textureBytes() ?? 0
    if (memoryPlan && textureBytes)
      devicePeakBytes = Math.max(devicePeakBytes, textureBytes + memoryPlan.deviceOutputBytes)
    return { epoch, textureBytes, pendingFence: Boolean(flight), retiredFence: Boolean(retired),
      ...(memoryPlan && { deviceBudgetBytes: memoryPlan.deviceBytes, devicePeakBytes }) }
  }

  try {
    requireWebgl(fitsCanvasDevice(gl, width, height, Boolean(memoryPlan)),
      'webgl2-limits', 'The WebGL 2 limits cannot fit the scene.')
    buildPrograms()
    resizeTarget(2, 2, null)

    // Verify integer attachment admission, upload, the display program and a
    // bitmap using the same operations as playback, with no synchronous read.
    const counts = { upload_calls: 0, upload_bytes: 0, draw_passes: 0 }
    const texture = compositor.uploadRgba(new Uint8Array([
      255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255
    ]), counts)
    draw(texture, false, counts)
    const bitmap = canvas.transferToImageBitmap()
    try {
      requireWebgl(bitmap.width === 2 && bitmap.height === 2, 'bitmap-unavailable',
        'WebGL 2 could not produce a presentation ImageBitmap.')
    } finally { bitmap.close() }
    return { resize, submit, publish, resources, close }
  } catch (error) {
    close()
    throw error
  }
}
