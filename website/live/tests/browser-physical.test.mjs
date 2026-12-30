import { strict as assert } from 'node:assert'
import { mkdtemp, mkdir, rm, writeFile } from 'node:fs/promises'
import { tmpdir } from 'node:os'
import { join } from 'node:path'
import { test } from 'node:test'
import { sha256 } from './cpu-reference.mjs'
import { verifyPhysicalAdapter, verifyPhysicalFrame, verifyPhysicalPackage, verifyPhysicalTrial } from './browser-physical.mjs'

const probe = {
  draws: 1, contexts: [1], device: { vendor: 'Google Inc. (Intel)',
    renderer: 'ANGLE (Intel, Iris Xe (0x00009A49) Direct3D11 vs_5_0 ps_5_0, D3D11)' }
}
const active = { vendorId: 0x8086, deviceId: 0x9a49, driverVendor: 'Intel', driverVersion: '32.0.101.7088' }
const gpu = { devices: [active], auxAttributes: { glRenderer:
  probe.device.renderer.replace(/\)$/, '-' + active.driverVersion + ')') } }
const sample = {
  draws: 5, gpu_presents: 1, completed_gpu: 1, fallback: 0,
  device: probe.device, draw_contexts: [1], fence_contexts: [1], completion_contexts: [1],
  fence_wait_ns: 150_000,
}

test('one frame presents actual commands and a signalled fence on the attached context', () => {
  verifyPhysicalFrame(probe, sample)
})

test('a different draw or fence context cannot enter physical samples', () => {
  for (const field of ['draw_contexts', 'fence_contexts', 'completion_contexts'])
    assert.throws(() => verifyPhysicalFrame(probe, { ...sample, [field]: [2] }), /context/)
})

test('software execution, hidden fallback and missing counters cannot enter physical samples', () => {
  assert.throws(() => verifyPhysicalFrame(probe, { ...sample, device: { renderer: 'SwiftShader' } }), /device/)
  assert.throws(() => verifyPhysicalFrame(probe, { ...sample, fallback: 1 }), /fallback/)
  assert.throws(() => verifyPhysicalFrame(probe, { ...sample, completed_gpu: undefined }), /counter/)
})

test('active hardware requires matching GPU model, backend and reported driver', () => {
  assert.equal(verifyPhysicalAdapter(probe, gpu).device_id, active.deviceId)
  assert.throws(() => verifyPhysicalAdapter({ device: { renderer: 'SwiftShader' } }, gpu), /software/)
  assert.throws(() => verifyPhysicalAdapter(probe, { ...gpu, devices: [{ ...active, deviceId: 0x1234 }] }), /differs/)
  assert.throws(() => verifyPhysicalAdapter(probe, { ...gpu, devices: [{ ...active, driverVersion: 'unknown' }] }), /driver/)
})

test('a shared numeric device ID cannot admit another PCI, driver, or WebGL vendor', () => {
  for (const [vendorId, driverVendor] of [[0x1002, 'AMD'], [0x1414, 'Microsoft'], [0x8888, 'Unknown']])
    assert.throws(() => verifyPhysicalAdapter(probe, { ...gpu, devices: [{ ...active, vendorId, driverVendor }] }), /vendor/)
  assert.throws(() => verifyPhysicalAdapter(probe, { ...gpu, devices: [{ ...active, driverVendor: 'AMD' }] }), /vendor/)
  assert.throws(() => verifyPhysicalAdapter({ ...probe, device: { ...probe.device,
    vendor: 'Google Inc. (AMD)' } }, gpu), /vendor/)
})

test('stale package or worker bytes cannot survive physical admission', async () => {
  const root = await mkdtemp(join(tmpdir(), 'freej-physical-control-'))
  const packageRoot = join(root, 'freej-live')
  try {
    await mkdir(packageRoot)
    const files = ['freej-web.wasm', 'worker.mjs', 'player.mjs', 'scene-runtime.mjs',
      'shader-operations.mjs', 'effects.json']
    const manifest = JSON.stringify({ version: 1, assets: Object.fromEntries(files.map(file => [file, sha256(file)])) })
    for (const file of files) await writeFile(join(packageRoot, file), file)
    const digest = sha256(manifest)
    assert.equal((await verifyPhysicalPackage(root, manifest, digest)).manifest_sha256, digest)
    await assert.rejects(verifyPhysicalPackage(root, manifest + '\n', digest), /stale package manifest/)
    await writeFile(join(packageRoot, 'worker.mjs'), 'stale')
    await assert.rejects(verifyPhysicalPackage(root, manifest, digest), /stale packaged asset: worker.mjs/)
  } finally { await rm(root, { recursive: true, force: true }) }
})

test('a physical trial accounts for every warmup and measured frame', () => {
  const plan = { mode: 'gpu', output: 'preview', fps: 60, warmup: 60, measured: 600 }
  const frames = Array.from({ length: 660 }, (_, index) => ({ ...sample, index, warmup: index < 60,
    clock_disjoint: false, service_ns: 5, completion_ns: 10, release_to_completion_ns: 20,
    elapsed_ns: (index % 60) * 100 + 10, miss: false, preview_calls: 1, written: 0,
    worker: { scene_calls: 1 }, upload_bytes: 0, download_bytes: 0, host_bytes: 400, device_bytes: 800
  })).map((frame, index) => ({ ...frame, elapsed_ns: index * 100 + 10 }))
  assert.equal(verifyPhysicalTrial(plan, { probe, frames }).measured, 600)
  assert.throws(() => verifyPhysicalTrial(plan, { probe, frames: frames.slice(1) }), /inventory/)
  for (const [field, value, reason] of [['index', 7, /sequence/], ['clock_disjoint', true, /clock/],
    ['completed_gpu', undefined, /counter/], ['miss', true, /deadline/], ['host_bytes', undefined, /memory/]]) {
    const changed = frames.map((frame, i) => i === 60 ? { ...frame, [field]: value } : frame)
    assert.throws(() => verifyPhysicalTrial(plan, { probe, frames: changed }), reason)
  }
})
