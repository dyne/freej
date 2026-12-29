// The packager verifies and embeds the local manifest and GLSL ES sources.
const { version, operations, programs } = FREEJ_SHADER_OPERATIONS

async function sourceHash(source) {
  const bytes = new TextEncoder().encode(source)
  const digest = new Uint8Array(await globalThis.crypto.subtle.digest('SHA-256', bytes))
  return Array.from(digest, byte => byte.toString(16).padStart(2, '0')).join('')
}

// Select bundled source for an explicit offscreen operation request. The
// caller still owns compilation, integer attachments and the draw.
export async function shaderOperation(gl, id, operationVersion) {
  if (!gl || operationVersion !== version || gl.isContextLost() || !globalThis.crypto?.subtle) return null
  const operation = operations.find(operation => operation.id === id)
  if (!operation || !Object.hasOwn(programs, operation.kernel)) return null
  const program = programs[operation.kernel]
  const { metadata, sources, fixture_sha256 } = program
  for (const stage of [gl.VERTEX_SHADER, gl.FRAGMENT_SHADER]) {
    const integer = gl.getShaderPrecisionFormat(stage, gl.HIGH_INT)
    const float = gl.getShaderPrecisionFormat(stage, gl.HIGH_FLOAT)
    if (!(integer?.rangeMin >= metadata.precision.int_range_min &&
          integer?.rangeMax >= metadata.precision.int_range_max &&
          float?.precision >= metadata.precision.float_bits)) return null
  }
  const [vertex, fragment] = await Promise.all([sourceHash(sources.vertex), sourceHash(sources.fragment)])
  if (gl.isContextLost() || vertex !== metadata.vertex.sha256 || fragment !== metadata.fragment.sha256) return null
  return { vertex: sources.vertex, fragment: sources.fragment, fixture_sha256,
    target: metadata.target, origin: metadata.origin, alpha: metadata.alpha, layout: structuredClone(metadata.layout) }
}
