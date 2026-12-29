// Evaluated by the existing Chrome harness on the built website's origin.
export async function drawCheckerFixtures(path, fixtures) {
  const { shaderOperation } = await import(path)
  const canvas = new OffscreenCanvas(1, 1)
  const gl = canvas.getContext('webgl2')
  if (!gl) throw Error('Shader contract needs an actual WebGL 2 context')
  const asset = await shaderOperation(gl, fixtures.operation, fixtures.version)
  if (!asset) throw Error('WebGL 2 precision or source digest rejected')

  function draw(fixture, mutation = '') {
    const { width, height, phase, seed } = fixture
    const { layout } = asset
    let fragment = asset.fragment
    switch (mutation) {
      case 'seed': fragment = fragment.replace('uint seed = phaseSeed.y', 'uint seed = phaseSeed.x'); break
      case 'origin': fragment = fragment.replace('extent.y - 1 - int(gl_FragCoord.y)', 'int(gl_FragCoord.y) % extent.y'); break
      case 'alpha': fragment = fragment.replace('uvec4(red, green, blue, seed >> 24u)',
        'uvec4(uvec3(red, green, blue) * (seed >> 24u) / 255u, seed >> 24u)'); break
      case 'coefficient': fragment = fragment.replace('at.x / 8u', 'at.x / 4u'); break
    }
    if (mutation && mutation !== 'bindings' && fragment === asset.fragment) throw Error('Ineffective shader mutation: ' + mutation)
    const resources = []
    const keep = (resource, destroy) => {
      if (!resource) throw Error('Shader test allocation failed')
      resources.push(() => destroy.call(gl, resource))
      return resource
    }
    try {
      const program = keep(gl.createProgram(), gl.deleteProgram)
      for (const [stage, source] of [[gl.VERTEX_SHADER, asset.vertex], [gl.FRAGMENT_SHADER, fragment]]) {
        const shader = keep(gl.createShader(stage), gl.deleteShader)
        gl.shaderSource(shader, source)
        gl.compileShader(shader)
        if (!gl.getShaderParameter(shader, gl.COMPILE_STATUS)) throw Error(gl.getShaderInfoLog(shader))
        gl.attachShader(program, shader)
      }
      gl.linkProgram(program)
      if (!gl.getProgramParameter(program, gl.LINK_STATUS)) throw Error(gl.getProgramInfoLog(program))
      const uniform = gl.getUniformBlockIndex(program, layout.block)
      if (uniform === gl.INVALID_INDEX || gl.getFragDataLocation(program, 'pixel') !== layout.color_location)
        throw Error('Missing shader bindings')
      const size = gl.getActiveUniformBlockParameter(program, uniform, gl.UNIFORM_BLOCK_DATA_SIZE)
      const names = Object.keys(layout.offsets)
      const offsets = gl.getActiveUniforms(program, gl.getUniformIndices(program, names), gl.UNIFORM_OFFSET)
      if (size !== layout.uniform_bytes || names.some((name, i) => offsets[i] !== layout.offsets[name]))
        throw Error('WebGL reflected incompatible uniform layout')
      for (const [binding, inputSeed] of [[layout.binding, seed], [layout.binding + 1, seed ^ 255]]) {
        const buffer = keep(gl.createBuffer(), gl.deleteBuffer)
        const words = new Uint32Array(size / 4)
        words.set([phase, inputSeed], layout.offsets.phaseSeed / 4)
        words.set([width, height], layout.offsets.extent / 4)
        gl.bindBuffer(gl.UNIFORM_BUFFER, buffer)
        gl.bufferData(gl.UNIFORM_BUFFER, words, gl.STATIC_DRAW)
        gl.bindBufferBase(gl.UNIFORM_BUFFER, binding, buffer)
      }
      gl.uniformBlockBinding(program, uniform, layout.binding + (mutation === 'bindings' ? 1 : 0))
      const texture = keep(gl.createTexture(), gl.deleteTexture)
      gl.bindTexture(gl.TEXTURE_2D, texture)
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.NEAREST)
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.NEAREST)
      gl.texStorage2D(gl.TEXTURE_2D, 1, gl.RGBA8UI, width, height)
      const target = keep(gl.createFramebuffer(), gl.deleteFramebuffer)
      gl.bindFramebuffer(gl.FRAMEBUFFER, target)
      gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0, gl.TEXTURE_2D, texture, 0)
      if (gl.checkFramebufferStatus(gl.FRAMEBUFFER) !== gl.FRAMEBUFFER_COMPLETE) throw Error('RGBA8UI target incomplete')
      gl.disable(gl.BLEND)
      gl.disable(gl.DITHER)
      gl.viewport(0, 0, width, height)
      gl.useProgram(program)
      gl.drawArrays(gl.TRIANGLES, 0, 3)
      const bytes = new Uint8Array(width * height * 4)
      gl.readPixels(0, 0, width, height, gl.RGBA_INTEGER, gl.UNSIGNED_BYTE, bytes)
      if (gl.getError() !== gl.NO_ERROR) throw Error('WebGL test submission or readback failed')
      const stride = width * 4
      const logical = new Uint8Array(bytes.length)
      for (let y = 0; y < height; ++y)
        logical.set(bytes.subarray((height - 1 - y) * stride, (height - y) * stride), y * stride)
      return Array.from(logical)
    } finally {
      gl.useProgram(null)
      resources.reverse().forEach(release => release())
    }
  }
  const captures = fixtures.cases.map(fixture => ({ name: fixture.name, bytes: draw(fixture) }))
  const controls = ['bindings', 'seed', 'origin', 'alpha', 'coefficient'].map(
    mutation => ({ mutation, bytes: draw(fixtures.cases[1], mutation) }))
  return { captures, controls, fixtureSha256: asset.fixture_sha256,
    renderer: gl.getExtension('WEBGL_debug_renderer_info') &&
        gl.getParameter(gl.getExtension('WEBGL_debug_renderer_info').UNMASKED_RENDERER_WEBGL) }
}
