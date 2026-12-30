import { strict as assert } from 'node:assert'
import { join, resolve } from 'node:path'
import { pathToFileURL } from 'node:url'
import { test } from 'node:test'

const root = resolve(process.argv[2])
const { createFreejPlayer, renderFreejFrames } = await import(pathToFileURL(join(root, 'player.mjs')))
const { hdSceneSourceLimit } = await import(pathToFileURL(join(root, 'scene-runtime.mjs')))
const valid = 'function scene(f) { return f.solid(0x102030ff) }'
const receipt = 'Test stopped after the scene source arrived'

function harness(t, fetch) {
  const posts = []
  let contexts = 0, workers = 0
  for (const [name, value] of Object.entries({
    fetch,
    document: { baseURI: 'https://example.invalid/' },
    location: { origin: 'https://example.invalid' },
    Worker: class {
      constructor() { workers++ }
      postMessage(data) {
        posts.push(data)
        this.onmessage({ data: { type: 'error', message: receipt } })
      }
      terminate() {}
    }
  })) {
    const saved = Object.getOwnPropertyDescriptor(globalThis, name)
    Object.defineProperty(globalThis, name, { configurable: true, value })
    t.after(() => saved ? Object.defineProperty(globalThis, name, saved) : delete globalThis[name])
  }
  const canvas = { width: 320, height: 192, getContext() { contexts++; return {} } }
  return { canvas, posts, effects: () => ({ workers, contexts }) }
}

const extent = { hd: true, width: 1280, height: 720 }
const indexed = (scene, options = {}) =>
  renderFreejFrames(scene, { ...extent, ...options, frames: 1, fps: 30, write() {} })
const live = (canvas, scene, options = {}) =>
  new Promise((resolve, reject) => {
    const player = createFreejPlayer(canvas, scene, { ...extent, ...options, onError(error) {
      clearTimeout(timer)
      reject(error)
    } })
    const timer = setTimeout(() => { player.stop(); reject(Error('Live source test timed out')) }, 3000)
    player.play()
  })

test('HD rejects oversized ASCII or multi-byte inline source before live and indexed transfer', async t => {
  const { canvas, posts } = harness(t)
  const utf8 = '// ' + '🚀'.repeat(1 << 19)
  assert(utf8.length < 2 * 1024 * 1024)
  for (const scene of [{ text: 'x'.repeat(8 << 20) }, { text: utf8 },
    { textContent: utf8, getAttribute: () => null }]) {
    await assert.rejects(indexed(scene), /HD scene source.*UTF-8/)
    await assert.rejects(live(canvas, scene), /HD scene source.*UTF-8/)
    assert.deepEqual(posts, [])
    assert.deepEqual([canvas.width, canvas.height], [320, 192])
  }
})

test('HD rejects and cancels oversized URL bodies even with missing or inaccurate length', async t => {
  let reads = 0, cancels = 0, headers
  const { canvas, posts } = harness(t, async () => new Response(new ReadableStream({
    pull(controller) {
      if (reads === 8) controller.close()
      else { reads++; controller.enqueue(new Uint8Array(1 << 20)) }
    },
    cancel() { cancels++ }
  }), { headers }))
  const scene = { url: '/test.js' }
  for (headers of [undefined, { 'Content-Length': '64' }]) {
    for (const load of [() => indexed(scene), () => live(canvas, scene)]) {
      reads = 0
      await assert.rejects(load, /HD scene source.*UTF-8/)
      assert(reads < 8, 'an over-limit stream should be cancelled before it drains')
      assert.deepEqual(posts, [])
    }
  }
  assert.equal(cancels, 4)
})

test('HD preserves valid UTF-8 across chunks and ignores inaccurate content lengths', async t => {
  const source = '// 東京 🚀\n' + valid
  const bytes = new TextEncoder().encode(source)
  const { canvas, posts } = harness(t, async () => new Response(new ReadableStream({
    start(controller) {
      for (const byte of bytes) controller.enqueue(Uint8Array.of(byte))
      controller.close()
    }
  }), { headers: { 'Content-Length': '8388608' } }))
  for (const scene of [{ text: source }, { textContent: source, getAttribute: () => null }, { url: '/test.js' }]) {
    await assert.rejects(indexed(scene), new RegExp(receipt))
    await assert.rejects(live(canvas, scene), new RegExp(receipt))
  }
  assert.equal(posts.length, 6)
  assert(posts.every(post => post.source === source && post.hd === true))
})

test('HD allows the exact bootstrap-adjusted UTF-8 limit and rejects one byte more', async t => {
  const suffix = '\n' + valid
  const bytes = hdSceneSourceLimit - 2 - suffix.length
  const source = '//' + '🚀'.repeat(Math.floor(bytes / 4)) + ' '.repeat(bytes % 4) + suffix
  let urlSource = source
  const { canvas, posts } = harness(t, async () => new Response(urlSource))
  assert.equal(new TextEncoder().encode(source).length, hdSceneSourceLimit)
  await assert.rejects(indexed({ text: source }), new RegExp(receipt))
  await assert.rejects(live(canvas, { url: '/test.js' }), new RegExp(receipt))
  assert.equal(posts.length, 2)
  assert(posts.every(post => post.source === source))
  urlSource += ' '
  await assert.rejects(indexed({ url: '/test.js' }), /HD scene source.*UTF-8/)
  await assert.rejects(live(canvas, { text: urlSource }), /HD scene source.*UTF-8/)
  assert.equal(posts.length, 2)
})

test('invalid UTF-8 is rejected in HD and still follows default response decoding', async t => {
  const { canvas, posts } = harness(t, async () => new Response(Uint8Array.of(0xf0, 0x9f)))
  const scene = { url: '/test.js' }
  await assert.rejects(indexed(scene), /HD scene source is not valid UTF-8/)
  await assert.rejects(live(canvas, scene), /HD scene source is not valid UTF-8/)
  assert.deepEqual(posts, [])
  await assert.rejects(live(canvas, scene, { width: undefined, height: undefined, hd: false }), new RegExp(receipt))
  assert.equal(posts[0].source, '\ufffd')
})

test('aborting streaming HD source cancels the body and sends no indexed source', { timeout: 5000 }, async t => {
  const called = Promise.withResolvers()
  const cancelled = Promise.withResolvers()
  const { posts } = harness(t, async () => new Response(new ReadableStream({
    pull() { called.resolve(); return new Promise(() => {}) },
    cancel() { cancelled.resolve() }
  })))
  const controller = new AbortController()
  const sequence = indexed({ url: '/test.js' }, { signal: controller.signal })
  await called.promise
  controller.abort(new Error('Stopped reading HD script'))
  await assert.rejects(sequence, /Stopped reading HD script/)
  await cancelled.promise
  assert.deepEqual(posts, [])
})

test('stopping an HD player cancels its pending body and sends no live source', { timeout: 5000 }, async t => {
  const called = Promise.withResolvers()
  const cancelled = Promise.withResolvers()
  const { canvas, posts } = harness(t, async () => new Response(new ReadableStream({
    pull() { called.resolve(); return new Promise(() => {}) },
    cancel() { cancelled.resolve() }
  })))
  const player = createFreejPlayer(canvas, { url: '/test.js' }, { ...extent })
  player.play()
  try { await called.promise } finally { player.stop() }
  await cancelled.promise
  assert.deepEqual(posts, [])
})

test('live playback rejects explicit oversized extent before side effects without HD opt-in', async t => {
  const { canvas, posts, effects } = harness(t)
  const scene = { text: valid }
  for (const hd of [undefined, false]) {
    const options = { width: 1920, height: 1080, hd }
    assert.throws(() => createFreejPlayer(canvas, scene, options), /1024/)
    await assert.rejects(indexed(scene, options), /1024/)
  }
  assert.deepEqual(effects(), { workers: 0, contexts: 0 })
  assert.deepEqual(posts, [])
  await assert.rejects(live(canvas, scene, { width: undefined, height: undefined, hd: false }), new RegExp(receipt))
  assert.deepEqual(posts.map(post => [post.width, post.height]), [[320, 192]])
})
