import assert from 'node:assert/strict'
import { execFileSync } from 'node:child_process'
import { mkdtemp, readFile, rm, writeFile } from 'node:fs/promises'
import { tmpdir } from 'node:os'
import { join, resolve } from 'node:path'
import { fileURLToPath } from 'node:url'
import test from 'node:test'
import { sha256 } from './cpu-reference.mjs'

const root = resolve(process.argv[2])
const load = directory => readFile(join(directory, 'deployment.json'), 'utf8').then(JSON.parse)

async function verify(directory) {
  const manifest = await load(directory)
  assert.equal(manifest.version, 1)
  const { assets } = manifest
  assert.ok(Object.keys(assets).length >= 15)
  for (const [file, hash] of Object.entries(assets)) {
    assert.equal(sha256(await readFile(join(directory, file))), hash, file)
  }
  for (const [owner, relative, target] of [
    ['examples/embed.html', '../embed.mjs', 'embed.mjs'],
    ['embed.mjs', './player.mjs', 'player.mjs'],
    ['player.mjs', './worker.mjs', 'worker.mjs'],
    ['worker.mjs', './freej-web.wasm', 'freej-web.wasm'],
    ['examples/player-example.mjs', '../player.mjs', 'player.mjs'],
    ['examples/controls.html', '../player.mjs', 'player.mjs'],
    ['examples/svg.html', '../player.mjs', 'player.mjs'],
    ['examples/transition.html', '../player.mjs', 'player.mjs'],
    ['examples/transition.html', './transition.js', 'examples/transition.js'],
    ['examples/procedural.html', '../player.mjs', 'player.mjs'],
    ['examples/procedural.html', './procedural.js', 'examples/procedural.js'],
    ['examples/glow.html', '../player.mjs', 'player.mjs'],
    ['examples/glow.html', './glow.js', 'examples/glow.js'],
    ['examples/index.html', './delivery.html', 'examples/delivery.html'],
    ['examples/delivery.html', './delivery-demo.mjs', 'examples/delivery-demo.mjs'],
    ['examples/delivery-demo.mjs', '../player.mjs', 'player.mjs'],
    ['examples/delivery-demo.mjs', './procedural.js', 'examples/procedural.js'],
    ['examples/hd.html', './hd-demo.mjs', 'examples/hd-demo.mjs'],
    ['examples/hd-demo.mjs', '../player.mjs', 'player.mjs'],
    ['examples/hd-demo.mjs', './hd-scene.js', 'examples/hd-scene.js'],
    ['examples/index.html', './player-example.mjs', 'examples/player-example.mjs'],
    ['examples/index.html', './scene.js', 'examples/scene.js'],
    ['examples/svg.html', './retained-svg.js', 'examples/retained-svg.js'],
    ['examples/svg.html', './placed-svg.js', 'examples/placed-svg.js']
  ]) {
    assert.ok(assets[target], target)
    const text = await readFile(join(directory, owner), 'utf8')
    assert.ok(text.includes(relative + '?v=' + assets[target]), owner + ' references ' + target)
  }
  return assets
}

function buildPackage(wasm, pkg, cwd) {
  execFileSync(process.execPath, ['--disable-warning=ExperimentalWarning',
    fileURLToPath(new URL('../package.mjs', import.meta.url)), wasm, pkg], { cwd })
}

test('deployed package hashes match its files and entry points', () => verify(root))

test('packaging from another working directory preserves every asset hash', async () => {
  const temp = await mkdtemp(join(tmpdir(), 'freej-package-cwd-'))
  const pkg = join(temp, 'package')
  try {
    buildPackage(join(root, 'freej-web.wasm'), 'package', temp)
    assert.deepEqual(await verify(pkg), (await load(root)).assets)
  } finally { await rm(temp, { recursive: true, force: true }) }
})

test('changed Wasm bytes invalidate the worker, player and packaged example URLs', async () => {
  const original = await load(root)
  const temp = await mkdtemp(join(tmpdir(), 'freej-package-fingerprint-'))
  const wasm = join(temp, 'changed.wasm')
  const pkg = join(temp, 'package')
  // Append a valid custom section with one byte of name and no payload.
  const bytes = await readFile(join(root, 'freej-web.wasm'))
  await writeFile(wasm, Buffer.concat([bytes, Buffer.from([0, 2, 1, 120])]))
  try {
    buildPackage(wasm, pkg)
    const modified = await verify(pkg)
    for (const file of ['freej-web.wasm', 'worker.mjs', 'player.mjs', 'embed.mjs', 'examples/embed.html',
      'examples/player-example.mjs',
      'examples/index.html', 'examples/controls.html', 'examples/svg.html', 'examples/transition.html',
      'examples/procedural.html', 'examples/glow.html', 'examples/hd.html', 'examples/hd-demo.mjs'])
      assert.notEqual(modified[file], original.assets[file], file)
    for (const file of ['scene-runtime.mjs', 'shader-operations.mjs', 'examples/scene.js', 'examples/hd-scene.js'])
      assert.equal(modified[file], original.assets[file], file)
  } finally { await rm(temp, { recursive: true, force: true }) }
})
