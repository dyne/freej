import { strict as assert } from 'node:assert'
import { createHash } from 'node:crypto'
import { cp, mkdir, mkdtemp, readFile, rm, symlink, writeFile } from 'node:fs/promises'
import { tmpdir } from 'node:os'
import { dirname, join, resolve } from 'node:path'
import { fileURLToPath, pathToFileURL } from 'node:url'
import { test } from 'node:test'
import { readShaderOperations } from '../../../tools/gpu/shader-operations.mjs'

const repo = fileURLToPath(new URL('../../..', import.meta.url))
const metadataPath = 'src/gpu/shaders/operations.json'
const fixturePath = 'tests/gpu/shader-checker.json'
const original = JSON.parse(await readFile(join(repo, metadataPath)))
const hash = bytes => createHash('sha256').update(bytes).digest('hex')

async function fixtureTree(work) {
  for (const file of ['src/gpu/shaders', 'website/live/shaders', ...Object.values(original.fixtures).map(f => f.file)]) {
    const target = join(work, file)
    await mkdir(dirname(target), { recursive: true })
    await cp(join(repo, file), target, { recursive: true })
  }
}

for (const [label, change, error] of [
  ['bindings', manifest => manifest.kernels.transition.native.sampler_bindings.reverse(), /native layout/],
  ['seed layout', manifest => manifest.kernels.checker.constants.seed_shifts.reverse(), /constants for checker/],
  ['origin', manifest => { manifest.webgl2.checker.origin = 'bottom-left' }, /origin/],
  ['alpha', manifest => { manifest.webgl2.checker.alpha = 'premultiplied' }, /alpha convention/],
  ['coefficient', manifest => { manifest.kernels.color.constants.luma[1]++ }, /constants for color/],
  ['precision requirement', manifest => { manifest.webgl2.checker.precision.float_bits = 8 }, /precision/],
  ['uniform offset', manifest => { manifest.webgl2.checker.layout.offsets.extent = 4 }, /uniform layout/],
  ['shader path', manifest => { manifest.webgl2.checker.fragment.file = '../checker.frag' }, /fragment path/],
  ['fixture path', manifest => { manifest.fixtures.webgl_checker.file = '/tmp/unknown-fixture.json' }, /fixture path/],
  ['operation version', manifest => { manifest.version++ }, /unsupported operation version/]
]) {
  test('shader metadata rejects ' + label, async t => {
    const work = await mkdtemp(join(tmpdir(), 'freej-shader-test-'))
    t.after(() => rm(work, { recursive: true, force: true }))
    await fixtureTree(work)
    const manifest = structuredClone(original)
    change(manifest)
    await writeFile(join(work, metadataPath), JSON.stringify(manifest))
    await assert.rejects(readShaderOperations(work), error)
  })
}

test('shader and fixture edits invalidate pinned package inputs', async t => {
  const work = await mkdtemp(join(tmpdir(), 'freej-shader-test-'))
  t.after(() => rm(work, { recursive: true, force: true }))
  await fixtureTree(work)
  const stage = 'website/live/shaders/checker.frag'
  const source = await readFile(join(work, stage), 'utf8')
  const changed = source.replace('at.x / 8u', 'at.x / 4u')
  assert.notEqual(changed, source)
  await writeFile(join(work, stage), changed)
  await assert.rejects(readShaderOperations(work), /hash for website\/live\/shaders\/checker\.frag/)
  await rm(join(work, stage))
  await symlink(join(repo, stage), join(work, stage))
  await assert.rejects(readShaderOperations(work), /linked input/)
  await rm(join(work, stage))
  await writeFile(join(work, stage), source)
  const fixture = JSON.parse(await readFile(join(work, fixturePath)))
  ++fixture.cases[0].seed
  await writeFile(join(work, fixturePath), JSON.stringify(fixture))
  await assert.rejects(readShaderOperations(work), /hash for tests\/gpu\/shader-checker\.json/)
})

test('standalone package embeds reviewed GLSL and rejects unsupported precision', async () => {
  const path = resolve(process.argv[2], 'shader-operations.mjs')
  const { shaderOperation } = await import(pathToFileURL(path))
  const mock = (floatBits, intRange) => ({
    VERTEX_SHADER: 0, FRAGMENT_SHADER: 1, HIGH_FLOAT: 2, HIGH_INT: 3, isContextLost: () => false,
    getShaderPrecisionFormat: (stage, type) => type === 2 ? { precision: floatBits } : { rangeMin: 31, rangeMax: intRange }
  })
  const asset = await shaderOperation(mock(23, 31), 12, 1)
  assert.equal(asset.fixture_sha256, hash(await readFile(join(repo, fixturePath))))
  assert.deepEqual(asset.layout, original.webgl2.checker.layout)
  for (const stage of ['vertex', 'fragment']) {
    assert.equal(hash(asset[stage]), original.webgl2.checker[stage].sha256)
    assert.equal(asset[stage], await readFile(join(repo, 'website/live/shaders', original.webgl2.checker[stage].file), 'utf8'))
  }
  assert.equal(await shaderOperation(mock(16, 31), 12, 1), null)
  assert.equal(await shaderOperation(mock(23, 16), 12, 1), null)
  assert.equal(await shaderOperation(mock(23, 31), 12, 2), null)
  assert.equal(await shaderOperation(mock(23, 31), 1, 1), null)
  assert.equal(await shaderOperation(null, 12, 1), null)

  // Change the already-built module's literal without changing its metadata.
  const work = await mkdtemp(join(tmpdir(), 'freej-shader-test-'))
  try {
    const module = await readFile(path, 'utf8')
    const stale = module.replace('at.x / 8u', 'at.x / 4u')
    assert.notEqual(stale, module)
    const corrupted = join(work, 'shader-operations.mjs')
    await writeFile(corrupted, stale)
    const changed = await import(pathToFileURL(corrupted))
    assert.equal(await changed.shaderOperation(mock(23, 31), 12, 1), null)
  } finally {
    await rm(work, { recursive: true, force: true })
  }
})
