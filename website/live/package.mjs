import { createHash } from 'node:crypto'
import { cp, mkdir, readFile, writeFile } from 'node:fs/promises'
import { basename, join, resolve } from 'node:path'
import { fileURLToPath } from 'node:url'
import { WASI } from 'node:wasi'
import { build } from 'esbuild'
import { createSceneRuntime, hdSceneSourceLimit } from './scene-runtime.mjs'
import { readShaderOperations } from '../../tools/gpu/shader-operations.mjs'

const [input, output] = process.argv.slice(2)
if (!input || !output) throw new Error('Usage: node live/package.mjs FREEJ.wasm OUTPUT_DIRECTORY')
const source = fileURLToPath(new URL('.', import.meta.url))
const outdir = resolve(output)
const shaderOperations = await readShaderOperations()
await mkdir(outdir, { recursive: true })
const wasm = await readFile(input)
const assets = {}
const hash = bytes => createHash('sha256').update(bytes).digest('hex')
const assetURL = (name, relative = name) => relative + '?v=' + assets[name]
async function stamp(name) {
  assets[name] = hash(await readFile(join(outdir, name)))
}
const module = await WebAssembly.compile(wasm)
const runtime = await createSceneRuntime(module, new WASI({ version: 'preview1', args: [], env: {} }))
const effects = runtime.effects()
if (effects.length !== 172 || new Set(effects.map(effect => effect.id)).size !== 172 ||
    ['facebl0r', 'facedetect', 'shadert0y'].some(id => effects.some(effect => effect.id === id)))
  throw new Error('Unexpected CPU frei0r inventory.')

const buildOptions = {
  // esbuild prints source paths relative to this directory in bundle comments.
  absWorkingDir: resolve(source, '../..'),
  outdir,
  outExtension: { '.js': '.mjs' },
  bundle: true,
  format: 'esm',
  platform: 'browser',
  legalComments: 'eof',
  logLevel: 'warning'
}
const entryPoints = names => names.map(name => join(source, name + '.mjs'))
await writeFile(join(outdir, 'freej-web.wasm'), wasm)
assets['freej-web.wasm'] = hash(wasm)
await build({
  ...buildOptions,
  entryPoints: entryPoints(['worker']),
  define: { FREEJ_WASM_URL: JSON.stringify('./' + assetURL('freej-web.wasm')) }
})
await stamp('worker.mjs')
await build({
  ...buildOptions,
  entryPoints: entryPoints(['player', 'scene-runtime', 'shader-operations']),
  define: { FREEJ_WORKER_URL: JSON.stringify('./' + assetURL('worker.mjs')),
    FREEJ_HD_SCENE_SOURCE_LIMIT: JSON.stringify(hdSceneSourceLimit),
    FREEJ_SHADER_OPERATIONS: JSON.stringify(shaderOperations) }
})
for (const name of ['player.mjs', 'scene-runtime.mjs', 'shader-operations.mjs']) await stamp(name)
await cp(join(source, 'examples'), join(outdir, 'examples'), { recursive: true })
const artwork = await readFile(join(source, 'examples/bolt-washer.svg'), 'utf8')
for (const name of ['retained-svg.js', 'placed-svg.js']) {
  const svgScene = await readFile(join(source, 'examples', name), 'utf8')
  await writeFile(join(outdir, 'examples', name), 'const artwork = ' + JSON.stringify(artwork) + '\n' + svgScene)
}
await cp(new URL('../../.agents/skills/freej/references/svg.md', import.meta.url),
  join(outdir, 'svg-reference.md'))
const emblem = await readFile(new URL('../../tests/show-replay/liquid-emblem-live.js', import.meta.url), 'utf8')
await writeFile(join(outdir, 'examples/liquid-emblem.js'),
  'const LIQUID_EMBLEM_REPLAY = true;\n' + emblem + `
let emblemPainter;
function scene(frame, seconds) {
    emblemPainter ??= liquidEmblem(frame.width, frame.height);
    let output = frame.vector(g => emblemPainter(g, seconds));
    const passes = Math.floor(seconds % 9 / 3);
    for (let i = 0; i < passes; i++) output = frame.filter(output, 'invert0r');
    return output;
}
`)
for (const name of ['scene.js', 'retained-svg.js', 'placed-svg.js', 'liquid-emblem.js', 'color.js', 'transition.js',
  'procedural.js', 'glow.js', 'audited-filters.js', 'hd-scene.js'])
  await stamp('examples/' + name)

async function versionFile(file, references) {
  let contents = await readFile(join(outdir, file), 'utf8')
  for (const [from, to] of Object.entries(references)) {
    if (!contents.includes(from)) throw new Error('Missing package asset reference in ' + file + ': ' + from)
    contents = contents.replaceAll(from, to)
  }
  await writeFile(join(outdir, file), contents)
  await stamp(file)
}

await cp(join(source, 'embed.mjs'), join(outdir, 'embed.mjs'))
await versionFile('embed.mjs', { './player.mjs': './' + assetURL('player.mjs') })
const versionExample = (name, references) => versionFile('examples/' + name, references)
const playerURL = '../' + assetURL('player.mjs')
await versionExample('embed.html', { '../embed.mjs': '../' + assetURL('embed.mjs') })
await versionExample('hd-demo.mjs', {
  '../player.mjs': playerURL,
  './hd-scene.js': assetURL('examples/hd-scene.js', './hd-scene.js')
})
await versionExample('hd.html', { './hd-demo.mjs': assetURL('examples/hd-demo.mjs', './hd-demo.mjs') })
await versionExample('delivery-demo.mjs', {
  '../player.mjs': playerURL,
  './procedural.js': assetURL('examples/procedural.js', './procedural.js')
})
await versionExample('delivery.html', {
  './delivery-demo.mjs': assetURL('examples/delivery-demo.mjs', './delivery-demo.mjs')
})
await versionExample('player-example.mjs', { '../player.mjs': playerURL })
await versionExample('index.html', {
  './delivery.html': assetURL('examples/delivery.html', './delivery.html'),
  './player-example.mjs': assetURL('examples/player-example.mjs', './player-example.mjs'),
  './scene.js': assetURL('examples/scene.js', './scene.js')
})
await versionExample('controls.html', { '../player.mjs': playerURL })
await versionExample('color.html', {
  '../player.mjs': playerURL,
  './color.js': assetURL('examples/color.js', './color.js')
})
await versionExample('transition.html', {
  '../player.mjs': playerURL,
  './transition.js': assetURL('examples/transition.js', './transition.js')
})
await versionExample('procedural.html', {
  '../player.mjs': playerURL,
  './procedural.js': assetURL('examples/procedural.js', './procedural.js')
})
await versionExample('glow.html', {
  '../player.mjs': playerURL,
  './glow.js': assetURL('examples/glow.js', './glow.js')
})
await versionExample('svg.html', {
  '../player.mjs': playerURL,
  './retained-svg.js': assetURL('examples/retained-svg.js', './retained-svg.js'),
  './placed-svg.js': assetURL('examples/placed-svg.js', './placed-svg.js')
})
const cell = value => String(value).replaceAll('|', '\\|').replace(/\s+/g, ' ')
const registry = effects.map(effect => {
  const title = '### `' + effect.id + '` · ' + cell(effect.name)
  const summary = effect.kind + '. ' + cell(effect.description)
  if (effect.parameters.length === 0) return [title, '', summary, '', 'This effect has no controls.'].join('\n')
  return [title, '', summary, '',
    '| Control | Name | Type | Description |', '| --- | --- | --- | --- |',
    ...effect.parameters.map(p => '| `' + p.id + '` | ' +
      [p.name, p.type, p.description].map(cell).join(' | ') + ' |')
  ].join('\n')
}).join('\n\n')
const readme = await readFile(join(source, 'README.md'), 'utf8')
await writeFile(join(outdir, 'README.md'), readme.trimEnd() + '\n\n## frei0r effects\n\n' + registry + '\n')
await writeFile(join(outdir, 'effects.json'), JSON.stringify(effects, null, 2) + '\n')
await cp(join(source, '../../COPYING'), join(outdir, 'COPYING'))
for (const name of ['LICENSE-APACHE', 'LICENSE-MIT']) {
  await cp(join(source, '../node_modules/@bjorn3/browser_wasi_shim', name),
           join(outdir, 'browser_wasi_shim-' + basename(name)))
}
for (const name of ['README.md', 'effects.json', 'COPYING', 'svg-reference.md', 'browser_wasi_shim-LICENSE-APACHE',
  'browser_wasi_shim-LICENSE-MIT', 'examples/bolt-washer.svg', 'examples/render-node.mjs']) await stamp(name)
await writeFile(join(outdir, 'deployment.json'), JSON.stringify({ version: 1, assets }, null, 2) + '\n')
