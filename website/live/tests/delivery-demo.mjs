import assert from 'node:assert/strict'
import { readFile } from 'node:fs/promises'
import { test } from 'node:test'

const demoURL = new URL('../examples/delivery-demo.mjs', import.meta.url)
const demoSource = (await readFile(demoURL, 'utf8'))
  .replace(/^import .*$/m, 'export function mount(renderFreejFrames, document, location, window) {')
  .replace('import.meta.url', JSON.stringify(demoURL.href))
const { mount } = await import('data:text/javascript,' + encodeURIComponent(demoSource + '\n}'))

const diagnostic = { code: 'webgl2-timeout', message: 'WebGL 2 output did not complete before the deadline.' }
const frameBytes = 320 * 192 * 4
const cases = [
  { title: 'failed publication on every frame', recovery: diagnostic, bitmaps: 0, fallbacks: 12,
    output: 'preview', route: ' with CPU recovery' },
  { title: 'successful publication followed by recovery', recovery: diagnostic, bitmaps: 5, fallbacks: 7,
    output: 'combined', route: ' with mixed WebGL 2 and CPU fallback' },
  { title: 'CPU rendering presented by WebGL', bitmaps: 12, fallbacks: 12,
    output: 'preview', route: ' on WebGL 2 with CPU fallback' },
  { title: 'successful WebGL delivery', bitmaps: 12, fallbacks: 0,
    output: 'combined', route: ' on WebGL 2' },
  { title: 'recording only', bitmaps: 0, fallbacks: 0, output: 'record', route: ' on CPU' }
]

for (const {title, recovery, bitmaps, fallbacks, output, route} of cases) {
  test(title, async () => {
    const controls = new Map()
    const requests = []
    const event = { preventDefault() {} }
    const document = { querySelector(id) {
      if (!controls.has(id)) controls.set(id, {
        options: [], addEventListener(name, callback) { this[name] = callback },
        removeAttribute(name) { delete this[name] }
      })
      return controls.get(id)
    } }
    let cleanup
    mount(async (_scene, options) => {
      requests.push(options.renderer)
      const writers = options.write ? 12 : 0
      for (let i = 0; i < writers; i++) options.write(new Uint8Array(frameBytes), i, i / options.fps)
      const preview = options.canvas ? 12 : 0
      const cpuOnly = options.renderer === 'cpu'
      return { completed: 12, renderer: { lastRecovery: cpuOnly ? undefined : recovery },
        frameStats: { totals: {
          draw_passes: cpuOnly || !preview ? 0 : 13,
          fallbacks: cpuOnly ? 0 : fallbacks,
          worker_transfer_calls: preview + writers,
          worker_transfer_bytes: ((cpuOnly ? preview : preview - bitmaps) + writers) * frameBytes
        } } }
    }, document, { search: '' }, { addEventListener(_name, listener) { cleanup = listener } })
    const form = controls.get('form')
    const renderer = controls.get('#renderer')
    const status = controls.get('#status')
    const rollback = controls.get('#rollback')
    const label = { preview: 'Preview', combined: 'Preview and recording', record: 'Recording' }[output]
    renderer.value = 'webgl2'
    controls.get('#mode').value = output
    controls.get('#fps').value = '60'
    let replay
    form.requestSubmit = () => { replay = form.submit(event) }
    try {
      await form.submit(event)
      assert.equal(status.value, label + ' complete' + route + ' · 12 frames' +
        (recovery ? ' · ' + recovery.message : ''))
      assert.equal(rollback.hidden, !fallbacks)
      assert.equal(controls.get('#file').hidden, output === 'preview')
      if (fallbacks) {
        rollback.click()
        await replay
        assert.deepEqual(requests, ['webgl2', 'cpu'])
        assert.equal(renderer.value, 'cpu')
        assert.equal(status.value, label + ' complete on CPU · 12 frames')
        assert.equal(rollback.hidden, true)
      }
    } finally { cleanup() }
  })
}
