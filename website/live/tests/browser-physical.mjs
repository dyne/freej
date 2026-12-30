import { strict as assert } from 'node:assert'
import { readFile } from 'node:fs/promises'
import { resolve, sep } from 'node:path'
import { sha256 } from './cpu-reference.mjs'

const pciVendors = [
  [0x8086, /^Intel(?: Corporation)?$/i],
  [0x1002, /^(?:AMD|Advanced Micro Devices(?:,? Inc\.?)?)$/i],
  [0x10de, /^NVIDIA(?: Corporation)?$/i],
]

function pciVendor(label) {
  return pciVendors.find(([, pattern]) => pattern.test(label))?.[0]
}

export async function verifyPhysicalPackage(root, manifest, expectedSha) {
  const packageRoot = resolve(root, 'freej-live')
  assert.match(expectedSha ?? '', /^[0-9a-f]{64}$/, 'an expected package digest is required')
  assert.equal(sha256(manifest), expectedSha, 'stale package manifest')
  const { version, assets } = JSON.parse(manifest)
  assert.equal(version, 1)
  for (const required of ['freej-web.wasm', 'worker.mjs', 'player.mjs', 'scene-runtime.mjs',
    'shader-operations.mjs', 'effects.json'])
    assert.ok(Object.hasOwn(assets, required), 'missing packaged asset: ' + required)
  for (const [file, digest] of Object.entries(assets)) {
    const path = resolve(packageRoot, file)
    assert.ok(path.startsWith(packageRoot + sep), 'invalid package path')
    assert.equal(sha256(await readFile(path)), digest, 'stale packaged asset: ' + file)
  }
  return { manifest_sha256: expectedSha, assets }
}

// CDP lists the active GPU first. Match the worker's renderer and the PCI
// model (vendor/device class, with no machine-specific identifier).
export function verifyPhysicalAdapter(probe, gpu) {
  const renderer = probe.device?.renderer
  const active = gpu.devices?.[0]
  assert.ok(typeof renderer === 'string' && !/swiftshader|warp|llvmpipe|lavapipe|software|basic render/i.test(renderer),
    'software or unknown worker renderer')
  const angle = /^ANGLE \(([^,]+), .*\(0x([0-9a-f]{1,8})\) Direct3D11 .*\bD3D11\)$/i.exec(renderer)
  assert.ok(angle, 'unverified WebGL device backend or missing PCI device class')
  const observedVendor = /^Google Inc\. \((.+)\)$/.exec(probe.device.vendor)?.[1]
  const vendorId = pciVendor(angle[1])
  assert.ok(vendorId && vendorId === pciVendor(observedVendor) && vendorId === active?.vendorId &&
    vendorId === pciVendor(active.driverVendor), 'worker vendor differs from active GPU vendor')
  assert.ok(/^\d+(?:\.\d+)+$/.test(active.driverVersion),
    'active device driver identity unavailable')
  assert.ok(active.deviceId > 0 && active.deviceId <= 0xffff && parseInt(angle[2], 16) === active.deviceId,
    'worker device differs from active GPU')
  assert.equal(gpu.auxAttributes.glRenderer, renderer.replace(/\)$/, '-' + active.driverVersion + ')'),
    'worker device differs from active GPU renderer or driver')
  return { backend: 'angle-d3d11', renderer, vendor_id: active.vendorId, device_id: active.deviceId,
    driver_vendor: active.driverVendor, driver_version: active.driverVersion }
}

// Match the context and command counters to the worker's readiness draw.
export function verifyPhysicalFrame(probe, frame) {
  assert.equal(frame.fallback, 0, 'physical frame recorded CPU fallback')
  assert.ok(probe.draws > 0 && Number.isSafeInteger(frame.draws) && frame.draws > 0 &&
    frame.gpu_presents === 1 && frame.completed_gpu === 1 &&
    Number.isSafeInteger(frame.fence_wait_ns) && frame.fence_wait_ns >= 0,
    'missing draw or completion counter')
  verifyPhysicalContexts(probe, frame)
}

function verifyPhysicalContexts(probe, frame) {
  assert.deepEqual(frame.device, probe?.device, 'physical frame device differs from its probe')
  assert.equal(probe?.contexts.length, 1, 'ambiguous probe context')
  for (const [count, contexts] of [[frame.draws, frame.draw_contexts],
    [frame.submitted_fences ?? frame.completed_gpu, frame.fence_contexts], [frame.completed_gpu, frame.completion_contexts]])
    assert.deepEqual(contexts, count ? probe.contexts : [], 'draw or completion context differs from its probe')
}

export function verifyPhysicalTrial(plan, { probe, frames }) {
  const { mode, output, fps, warmup, measured } = plan
  assert.ok(warmup >= 60 && measured >= 600 && frames.length === warmup + measured, 'physical trial sample inventory')
  const display = output !== 'export'
  const writer = output !== 'preview'
  const unsigned = value => Number.isSafeInteger(value) && value >= 0
  let elapsed = -1
  let fallbacks = 0
  for (const [index, frame] of frames.entries()) {
    assert.ok(frame.index === index && frame.warmup === (index < warmup), 'physical trial sequence')
    if (index === warmup) elapsed = -1
    assert.ok(frame.clock_disjoint === false && unsigned(frame.service_ns) && unsigned(frame.completion_ns) &&
      frame.completion_ns >= frame.service_ns && unsigned(frame.elapsed_ns) &&
      frame.elapsed_ns >= Math.max(elapsed, frame.completion_ns), 'physical trial clock or completion')
    elapsed = frame.elapsed_ns
    if (display) {
      assert.ok(unsigned(frame.release_to_completion_ns) && frame.release_to_completion_ns >= frame.completion_ns &&
        frame.miss === (frame.release_to_completion_ns * fps > 1e9), 'physical trial deadline')
    } else assert.ok(frame.release_to_completion_ns === null && frame.miss === null, 'uncapped trial has a deadline')
    assert.ok(unsigned(frame.host_bytes) && unsigned(frame.device_bytes), 'physical trial memory counters')
    for (const key of ['draws', 'gpu_presents', 'completed_gpu', 'fallback', 'upload_bytes', 'download_bytes'])
      assert.ok(unsigned(frame[key]), 'physical trial missing counter: ' + key)
    assert.ok(frame.preview_calls === Number(display) && frame.written === Number(writer) &&
      frame.worker?.scene_calls === 1, 'physical trial missing output or duplicated scene evaluation')
    assert.ok(frame.fallback <= 1 && frame.gpu_presents <= 1 && frame.completed_gpu <= 1, 'physical trial invalid counter')
    if (frame.draws || frame.completed_gpu || frame.submitted_fences) verifyPhysicalContexts(probe, frame)
    if (!display || mode === 'cpu' || mode === 'auto')
      assert.ok(!frame.draws && !frame.gpu_presents && !frame.completed_gpu && !frame.fallback, 'CPU control drew on GPU')
    else if (!frame.fallback) verifyPhysicalFrame(probe, frame)
    if (index >= warmup) fallbacks += frame.fallback
  }
  return { warmup, measured, fallbacks }
}
