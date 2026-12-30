import { createHash } from 'node:crypto'
import { readFile, realpath } from 'node:fs/promises'
import { resolve } from 'node:path'
import { fileURLToPath, pathToFileURL } from 'node:url'
import { isDeepStrictEqual } from 'node:util'

const root = fileURLToPath(new URL('../..', import.meta.url))
const nativeDir = 'src/gpu/shaders/'
const webDir = 'website/live/shaders/'
const sha256 = bytes => createHash('sha256').update(bytes).digest('hex')

// Version 1 expectations cover the native mode ordinals and shader math.
// The driver oracles exercise encoded bytes independently of these tables.
const operations = [
  ['brightness', 1, 'color', 0], ['contrast', 1, 'color', 1], ['saturation', 1, 'color', 2],
  ['chroma_key', 1, 'color', 3], ['crossfade', 2, 'transition', 0], ['wipe_left', 2, 'transition', 1],
  ['wipe_right', 2, 'transition', 2], ['wipe_up', 2, 'transition', 3], ['wipe_down', 2, 'transition', 4],
  ['luma_matte', 3, 'transition', 5], ['gaussian_blur', 1, 'blur'], ['checker', 0, 'checker'],
  ['straight_over', 2, 'over'], ['solid', 0, 'solid'], ['convolution', 1, 'blur', 2], ['glow', 1, 'blur', 3],
  ['invert', 1, 'blur', 5], ['sobel', 1, 'blur', 6]
].map(([name, arity, kernel, mode], index) => ({
  id: index + 1, name, arity, kernel, ...(mode === undefined ? {} : { mode })
}))
const constants = {
  color: { luma: [77, 150, 29], q8_denominator: 256, byte_max: 255 },
  transition: { luma: [77, 150, 29], q16_denominator: 65536 },
  blur: { q14_denominator: 16384, max_radius: 8, convolution_q8_denominator: 256, convolution_taps: 9,
    glow_composite_mode: 4 },
  checker: { tile: 8, byte_max: 255, seed_shifts: [0, 8, 16, 24] },
  over: { byte_max: 255 },
  solid: { byte_max: 255 },
  fusion: { max_operations: 8, operation_bytes: 32 }
}
const fixtures = {
  color: 'tests/gpu/color.py',
  transition: 'tests/gpu/transition.py',
  spatial: 'tests/gpu/spatial.py',
  convolution: 'tests/gpu/convolution.py',
  glow: 'tests/gpu/glow.py',
  audited_effects: 'tests/gpu/graph.py',
  fusion: 'tests/gpu/fusion.py',
  wasm_cpu: 'website/live/tests/cpu-reference.json',
  webgl_checker: 'tests/gpu/shader-checker.json'
}
const kernelSources = {
  color: 'color.frag', transition: 'transition.frag', blur: 'blur.frag',
  checker: 'generate.frag', solid: 'solid.frag', fusion: 'fusion.frag'
}
const kernelFixtures = {
  color: ['color'], transition: ['transition'], blur: ['spatial', 'convolution', 'glow', 'audited_effects'],
  checker: ['spatial', 'webgl_checker'], over: ['wasm_cpu'], solid: ['spatial'], fusion: ['fusion']
}

function requireEqual(actual, expected, label) {
  if (!isDeepStrictEqual(actual, expected)) throw new Error('Shader operations: ' + label)
}

export async function readShaderOperations(repository = root) {
  const manifest = JSON.parse(await readFile(resolve(repository, nativeDir, 'operations.json'), 'utf8'))
  requireEqual(manifest.schema, 1, 'unsupported metadata schema')
  requireEqual(manifest.version, 1, 'unsupported operation version')
  requireEqual(manifest.operations, operations, 'operation IDs, modes or arity')
  requireEqual(Object.keys(manifest.kernels).sort(), Object.keys(constants).sort(), 'kernel set')
  requireEqual(Object.keys(manifest.fixtures).sort(), Object.keys(fixtures).sort(), 'fixture set')
  requireEqual(Object.keys(manifest.webgl2), ['checker'], 'WebGL 2 kernel set')

  const readPinned = async (relative, hash) => {
    const path = resolve(repository, relative)
    if (await realpath(path) !== path) throw new Error('Shader operations: linked input ' + relative)
    const bytes = await readFile(path)
    requireEqual(sha256(bytes), hash, 'hash for ' + relative)
    return bytes
  }
  const spirv = JSON.parse(await readFile(resolve(repository, nativeDir, 'manifest.json'), 'utf8'))
  const portable = JSON.parse(await readPinned(nativeDir + 'portable.json', spirv.portable_sha256))
  requireEqual(portable.conventions.origin, 'top-left', 'native origin')
  const webgl = manifest.webgl2.checker
  requireEqual(webgl.target, 'rgba8ui', 'WebGL 2 integer attachment format')
  requireEqual(webgl.precision, { int_range_min: 31, int_range_max: 30, float_bits: 23 }, 'WebGL 2 precision')
  const contents = {}
  for (const [name, path] of Object.entries(fixtures)) {
    requireEqual(manifest.fixtures[name].file, path, 'fixture path ' + name)
    contents[name] = await readPinned(path, manifest.fixtures[name].sha256)
  }
  const fixture = JSON.parse(contents.webgl_checker)
  requireEqual(fixture.schema, 1, 'checker fixture schema')
  requireEqual(fixture.version, manifest.version, 'checker fixture version')
  requireEqual(fixture.operation, operations.find(operation => operation.kernel === 'checker').id, 'checker fixture ID')
  requireEqual(webgl.origin, fixture.origin, 'WebGL 2 origin')
  requireEqual(webgl.alpha, fixture.alpha, 'WebGL 2 alpha convention')
  requireEqual(webgl.layout, {
    block: 'CheckerInputs', binding: 0, uniform_bytes: 32,
    offsets: { phaseSeed: 0, extent: 16 }, color_location: 0
  }, 'WebGL 2 uniform layout')

  for (const [name, kernel] of Object.entries(manifest.kernels)) {
    requireEqual(kernel.constants, constants[name], 'constants for ' + name)
    requireEqual(kernel.fixtures, kernelFixtures[name], 'fixtures for ' + name)
    if (name === 'over') {
      requireEqual(kernel.native, undefined, 'WASI over has no native shader')
      continue
    }
    const source = kernelSources[name]
    requireEqual(kernel.native.source, source, 'native shader path for ' + name)
    const native = spirv.shaders.find(shader => shader.source === source)
    await readPinned(nativeDir + source, native.source_sha256)
    for (const [backend, extension] of Object.entries({ vulkan: 'spv', direct3d12: 'dxil', metal: 'msl' })) {
      const shader = portable.backends[backend].shaders.find(shader => shader.source === source)
      const { uniform_bytes, sampler_bindings, uniform_set, uniform_binding } = shader.layout
      requireEqual([uniform_set, uniform_binding], [3, 0], 'native uniform binding for ' + source)
      requireEqual({ source, uniform_bytes, sampler_bindings }, kernel.native, 'native layout for ' + source)
      requireEqual(shader.input_sha256, native.artifact_sha256, 'SPIR-V input digest for ' + source)
      const artifact = source + '.' + extension
      requireEqual(shader.artifact, artifact, 'native artifact path')
      await readPinned(nativeDir + artifact, shader.sha256)
    }
  }

  const sources = {}
  for (const [stage, extension] of Object.entries({ vertex: 'vert', fragment: 'frag' })) {
    const filename = webgl[stage].file
    requireEqual(filename, 'checker.' + extension, 'WebGL 2 ' + stage + ' path')
    const bytes = await readPinned(webDir + filename, webgl[stage].sha256)
    sources[stage] = new TextDecoder('utf-8', { fatal: true }).decode(bytes)
    if (!sources[stage].startsWith('#version 300 es\n'))
      throw new Error('Shader operations: WebGL 2 source version')
  }

  return {
    version: manifest.version, operations: manifest.operations,
    programs: { checker: { metadata: webgl, sources, fixture_sha256: manifest.fixtures.webgl_checker.sha256 } }
  }
}

if (process.argv[1] && import.meta.url === pathToFileURL(resolve(process.argv[1])).href) {
  const result = await readShaderOperations()
  console.log(`PASS shader operations v${result.version}: ${result.operations.length} IDs, native layouts and WebGL package sources`)
}
