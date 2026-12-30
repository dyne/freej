#!/usr/bin/env python3
"""Exercise the physical browser receipt gate with synthetic controls."""

import hashlib
from pathlib import Path
import runpy
import unittest

from matrix import ComparisonError, MODES


verify = runpy.run_path(str(Path(__file__).with_name('browser-trial-receipts.py')))['validate_cohort']
PRESENTATION_HOOK = b'const useCpu = observation && plan.passes < 2 && !plan.effectPasses && !plan.generationPasses;'
UNFUSED_HOOK = b'const plan = planComposition(graph);'
WORKER = PRESENTATION_HOOK + b'\n' + UNFUSED_HOOK
WARMUP = 60
MEASURED = 600


def digest(data):
    return hashlib.sha256(data).hexdigest()


def fixture():
    assets = {'worker.mjs': digest(WORKER), 'freej-web.wasm': digest(b'wasm'), 'effects.json': digest(b'provider')}
    workers = {
        'presentation': digest(b'const useCpu = true;\n' + UNFUSED_HOOK),
        'unfused': digest(PRESENTATION_HOOK + b'\nconst plan = planComposition(graph, { fuseColor: false });'),
    }
    renderer = 'ANGLE (Intel, Iris Xe (0x00009A49) Direct3D11 vs_5_0 ps_5_0, D3D11)'
    adapter = dict(backend='angle-d3d11', renderer=renderer, vendor_id=0x8086, device_id=0x9a49,
                   driver_vendor='Intel', driver_version='32.0.101.7088')
    probe = dict(device={'renderer': renderer, 'vendor': 'Google Inc. (Intel)'}, draws=1, contexts=[1])
    cohort = dict(workload='single', width=320, height=192, output='preview', fps=30)
    identities = dict(**cohort, backend='webgl2', runtime='test-only', commit='a' * 40,
                      artifact=assets['freej-web.wasm'], provider=assets['effects.json'], shaders=assets['worker.mjs'],
                      assets=digest(b'scene'), quality='exact-rgba8', warmup=WARMUP, measured=MEASURED, physical=True)

    def run(mode):
        on_gpu = mode not in {'cpu', 'auto'}
        presentations = int(on_gpu)
        compositions = int(on_gpu and mode != 'presentation')
        draws = presentations + compositions
        contexts = [1] if on_gpu else []
        frames = []
        for index in range(WARMUP + MEASURED):
            phase_index = index if index < WARMUP else index - WARMUP
            frames.append(dict(index=index, warmup=index < WARMUP, clock_disjoint=False, cpu_ns=None,
                service_ns=3_000_000, completion_ns=4_000_000, release_to_completion_ns=5_000_000,
                elapsed_ns=round(phase_index * 1_000_000_000 / cohort['fps']) + 5_000_000, miss=False,
                draws=draws, compositions=compositions, preview_calls=1, gpu_presents=presentations,
                completed_gpu=presentations, submitted_fences=presentations, fallback=0, upload_bytes=0,
                download_bytes=0, written=0, host_bytes=400, device_bytes=800 if on_gpu else 0,
                device=probe['device'].copy() if on_gpu else None, draw_contexts=contexts, fence_contexts=contexts,
                completion_contexts=contexts, fence_wait_ns=1_000_000 if on_gpu else None,
                worker=dict(scene_calls=1, upload_bytes=0, download_bytes=0, draw_passes=draws)))
        return dict(**identities, mode=mode, selected=mode if on_gpu else 'cpu', status='measured',
                    pixels=True, noisy=None, coverage=dict(warmup=WARMUP, measured=MEASURED, fallbacks=0),
                    frames=frames, validation=[dict(index=i, seconds=i/cohort['fps'], visual=digest(b'pixels'), logical=None)
                                               for i in range(4)],
                    observation=dict(assets=identities['assets'], adapter=adapter, worker_sha256=workers.get(mode, assets['worker.mjs']),
                                     probe=dict(probe, device=probe['device'].copy()) if mode != 'cpu' else None))

    groups = [dict(trial=i, order=list(MODES if i % 2 == 0 else MODES[::-1]),
                   reference=run('cpu'), candidates=[run(mode) for mode in MODES[1:]]) for i in range(3)]
    raw = dict(schema=3, physical=True, cohort=cohort, adapter=adapter, groups=groups,
               display=dict(route='headless-worker-bitmap', refresh_hz=None, scanout_ns=None),
               runtime={'executable_sha256': digest(b'browser')},
               package=dict(assets=assets, manifest_sha256=digest(b'manifest')))
    host = dict(cohort=0, exit=0, power_start='Online', power_end='Online', refresh_hz=None, session=0, os_build=26100,
                started_at='2026-12-30T12:00:00Z', completed_at='2026-12-30T12:07:00Z', archive_sha256=digest(b'bundle'))
    return raw, host


class PhysicalReceiptControls(unittest.TestCase):
    def setUp(self):
        self.raw, self.host = fixture()
        self.forced = self.raw['groups'][1]['candidates'][1]

    def test_complete_headless_receipt_admits_diagnostic_results(self):
        summary = verify(self.raw, self.host, WORKER)
        self.assertEqual(len(summary['trials']), 3)
        self.assertIsNone(summary['display']['refresh_hz'])
        self.assertEqual(summary['trials'][0]['runs'][2]['qualification'], 'diagnostic-only')

    def test_wrong_host_cohort_is_rejected(self):
        with self.assertRaisesRegex(ComparisonError, 'host cohort index'):
            verify(self.raw, dict(self.host, cohort=1), WORKER)

    def test_consistent_software_probe_and_draws_are_rejected(self):
        self.forced['observation']['probe']['device']['renderer'] = 'SwiftShader'
        for frame in self.forced['frames']:
            frame['device']['renderer'] = 'SwiftShader'
        with self.assertRaisesRegex(ComparisonError, 'probe differs from the physical adapter'):
            verify(self.raw, self.host, WORKER)

    def test_deployed_and_diagnostic_worker_hashes_are_rejected_when_changed(self):
        for row in (self.forced, self.raw['groups'][0]['candidates'][0], self.raw['groups'][2]['candidates'][2]):
            with self.subTest(mode=row['mode']):
                original = row['observation']['worker_sha256']
                row['observation']['worker_sha256'] = 'b' * 64
                with self.assertRaisesRegex(ComparisonError, 'worker hash differs'):
                    verify(self.raw, self.host, WORKER)
                row['observation']['worker_sha256'] = original
        with self.assertRaisesRegex(ComparisonError, 'deployed worker bytes differ'):
            verify(self.raw, self.host, WORKER + b'\n')

    def test_inflated_release_time_is_rejected_in_both_phases(self):
        for index in (6, WARMUP + 6):
            with self.subTest(index=index):
                frame = self.forced['frames'][index]
                frame.update(release_to_completion_ns=1_005_000_000, miss=True)
                with self.assertRaisesRegex(ComparisonError, 'elapsed clock differ from the declared cadence'):
                    verify(self.raw, self.host, WORKER)
                frame.update(release_to_completion_ns=5_000_000, miss=False)


if __name__ == '__main__':
    unittest.main()
