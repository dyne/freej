import assert from 'node:assert/strict'
import { readFile } from 'node:fs/promises'
import test from 'node:test'
import { frameView } from '../frame-view.mjs'
import { createSceneRuntime } from '../scene-runtime.mjs'
import { expectTraffic } from './frame-traffic.mjs'

test('the private upload gets the current WASM buffer after growth; public frames stay owned', async t => {
  const module = await WebAssembly.compile(await readFile(process.env.FREEJ_TEST_WASM))
  const instantiate = WebAssembly.instantiate
  let memory, bufferBeforeGrowth
  t.mock.method(WebAssembly, 'instantiate', async (...args) => {
    const instance = await instantiate(...args)
    memory = instance.exports.memory
    // Force growth inside the frame call after the real reactor packs RGBA.
    // Any view acquired before the call now addresses a detached buffer.
    const exports = { ...instance.exports }
    for (const name of ['freej_frame', 'freej_frame_input']) {
      exports[name] = (...frameArgs) => {
        const offset = instance.exports[name](...frameArgs)
        bufferBeforeGrowth = memory.buffer
        memory.grow(1)
        return offset
      }
    }
    return { exports }
  })

  const runtime = await createSceneRuntime(module, undefined, { frameStatsLimit: 4 })
  const size = 8 * 8 * 4
  const source = `function scene(frame, time) {
    return frame.vector(g => g.clear(frame.pointerEvents.length ? 0x246000ff :
      time ? 0x182940ff : 0x123401ff));
  }`
  runtime.load(source, 8, 8)
  try {
    const first = runtime.frame(0)
    assert.notEqual(first.buffer, memory.buffer)
    assert.deepEqual(Array.from(first.subarray(0, 4)), [18, 52, 1, 255])
    let uploadCalls = 0
    const input = [{ type: 'click', x: 2, y: 1 }]
    frameView.get(runtime)(1, input, pixels => {
      uploadCalls++
      assert.equal(bufferBeforeGrowth.byteLength, 0)
      assert.equal(pixels.buffer, memory.buffer)
      assert.equal(pixels.byteLength, size)
      assert.deepEqual(Array.from(pixels.subarray(0, 4)), [36, 96, 0, 255])
      assert.throws(() => runtime.frame(0), /still borrowed/)
      assert.throws(() => runtime.load(source, 8, 8), /still borrowed/)
      assert.throws(() => runtime.effects(), /still borrowed/)
      assert.throws(() => runtime.close(), /still borrowed/)
    })
    assert.equal(uploadCalls, 1)
    expectTraffic(runtime.frameStats().latest.counts, { scene_calls: 1,
      wasm_input_copy_calls: 1, wasm_input_copy_bytes: JSON.stringify(input).length })
    const next = runtime.frame(1)
    assert.deepEqual(Array.from(next.subarray(0, 4)), [24, 41, 64, 255])
    assert.deepEqual(Array.from(first.subarray(0, 4)), [18, 52, 1, 255])
    assert.notEqual(next.buffer, first.buffer)
    assert.notEqual(next.buffer, memory.buffer)
  } finally { runtime.close() }
})

test('failed or asynchronous upload releases the private view', async () => {
  const module = await WebAssembly.compile(await readFile(process.env.FREEJ_TEST_WASM))
  const runtime = await createSceneRuntime(module, undefined, { frameStatsLimit: 4 })
  runtime.load('function scene(frame) { return frame.vector(g => g.clear(0x123401ff)); }', 8, 8)
  const upload = frameView.get(runtime)
  try {
    assert.throws(() => upload(0, [], () => { throw Error('upload failed') }), /upload failed/)
    assert.throws(() => upload(1, [], async () => {}), /must complete synchronously/)
    assert.deepEqual(runtime.frameStats().frames.map(({ outcome }) => outcome), ['failed', 'failed'])
    assert.equal(runtime.frame(2).byteLength, 256)
  } finally { runtime.close() }
})
