"""Deterministic controls for the offline paired renderer report."""
import copy
import unittest

from matrix import MODES, ComparisonError, analyze, compare, qualify, summarize


def run(workload='moving', mode='cpu', cpu=10000, completion=10000):
    gpu = mode == 'gpu'
    return {
        'backend': 'webgl2', 'adapter': 'hardware', 'device': 'synthetic-adapter',
        'driver': 'synthetic-driver', 'runtime': 'synthetic-runtime',
        'commit': 'synthetic-commit', 'artifact': 'synthetic-artifact',
        'assets': 'synthetic-inputs', 'shaders': 'synthetic-shaders', 'provider': 'synthetic-provider',
        'workload': workload, 'width': 320, 'height': 192, 'quality': 'exact-rgba8',
        'mode': mode, 'output': 'preview', 'fps': 60, 'warmup': 60, 'measured': 600,
        'physical': True, 'pixels': True, 'recovery': True, 'memory_stable': True, 'noisy': False,
        'power': 'synthetic-ac', 'scanout_ns': None, 'refresh_hz': 60,
        'status': 'measured', 'selected': 'gpu' if gpu else 'cpu',
        'validation': [{'index': n, 'seconds': n / 60, 'visual': '1' * 64, 'logical': None}
                       for n in range(4)],
        'observation': {'probe': 'synthetic', 'assets': 'synthetic-inputs', 'worker_sha256': '3' * 64},

        'frames': [{
            'index': n, 'warmup': n < 60, 'clock_disjoint': False,
            'cpu_ns': cpu, 'service_ns': completion, 'completion_ns': completion,
            'release_to_completion_ns': completion, 'miss': False, 'elapsed_ns': (n + 1 if n < 60 else n - 59) * 16666667,
            'draws': 2 * int(gpu), 'compositions': int(gpu), 'preview_calls': 1, 'gpu_presents': int(gpu),
            'completed_gpu': int(gpu), 'fallback': 0, 'upload_bytes': 0,
            'download_bytes': 0, 'host_bytes': 1024, 'device_bytes': 1024 * int(gpu),
            'written': 0,
        } for n in range(660)],
    }


def pairs(workload, cpu, completion, repetitions=3):
    return [
        tuple({**row, 'pair_id': f'{workload}-{n}', 'trial': n,
               'order': ['cpu', 'gpu'] if n % 2 == 0 else ['gpu', 'cpu']} for row in
              (run(workload), run(workload, 'gpu', cpu, completion)))
        for n in range(repetitions)
    ]


def diagnostic_matrix():
    groups = []
    for trial in range(2):
        baseline = run()
        baseline.update(physical=False, warmup=0, measured=1)
        baseline['frames'] = [{**baseline['frames'][0], 'warmup': False}]
        candidates = []
        for mode in MODES[1:]:
            row = copy.deepcopy(baseline)
            row['mode'] = mode
            if mode != 'auto':
                row['selected'] = 'presentation' if mode == 'presentation' else mode
                row['frames'][0].update(draws=2, compositions=int(mode != 'presentation'), gpu_presents=1,
                                        completed_gpu=1)
            candidates.append(row)
        groups.append({'reference': baseline, 'candidates': candidates, 'trial': trial,
                       'order': list(MODES if trial == 0 else MODES[::-1])})
    return {'schema': 2, 'groups': groups, 'trials': 2, 'cohort_count': 1}



class MatrixControls(unittest.TestCase):
    def test_numeric_boundaries(self):
        for cpu, completion, control, expected in [
            (8500, 10000, 10500, 'qualified-benefit'),
            (8501, 9000, 10500, 'qualified-benefit'),
            (8501, 9001, 10500, 'qualification-no-benefit'),
            (8500, 9000, 10501, 'qualification-control-regression'),
        ]:
            with self.subTest(cpu=cpu, completion=completion, control=control):
                self.assertEqual(qualify(pairs('moving', cpu, completion),
                                         pairs('single', 10000, control)), expected)

    def test_exact_large_integer_boundary_with_even_repetitions(self):
        scale = (2**64 - 1) // 10000
        moving = pairs('moving', 8500, 10000, repetitions=4)
        control = pairs('single', 10000, 10500, repetitions=4)
        for cpu, gpu in moving + control:
            for row in (cpu, gpu):
                for frame in row['frames']:
                    for key in ('cpu_ns', 'service_ns', 'completion_ns', 'release_to_completion_ns'):
                        frame[key] *= scale
                    frame['elapsed_ns'] *= scale
                    frame['miss'] = True
        self.assertEqual(qualify(moving, control), 'qualified-benefit')
        for _, gpu in moving:
            for frame in gpu['frames']:
                frame['cpu_ns'] += 1
        self.assertEqual(qualify(moving, control), 'qualification-no-benefit')

    def test_identity_gates(self):
        for key, value, reason in [
            ('adapter', 'unknown', 'adapter-unknown'),
            ('adapter', 'software', 'software-rejected'),
            ('physical', False, 'qualification-hardware-evidence'),
            ('driver', None, 'qualification-incomplete'),
            ('power', None, 'qualification-incomplete'),
        ]:
            with self.subTest(key=key, value=value):
                moving = pairs('moving', 8500, 9000)
                for pair in moving:
                    for side in pair:
                        side[key] = value
                self.assertEqual(qualify(moving, pairs('single', 10000, 10000)), reason)

    def test_mismatched_comparisons(self):
        for key, value in [('width', 321), ('warmup', 59), ('fps', 30), ('assets', 'other'),
                           ('quality', 'different'), ('output', 'combined')]:
            with self.subTest(key=key):
                a, b = pairs('moving', 8500, 9000)[0]
                b[key] = value
                with self.assertRaises(ComparisonError):
                    compare(a, b)

    def test_unobservable_and_incomplete_samples(self):
        for key, value in [('clock_disjoint', True), ('draws', 0), ('compositions', 0),
                           ('completed_gpu', 0), ('fallback', 1), ('validation_pixels', True),
                           ('written', 1), ('warmup', True), ('completion_ns', None)]:
            with self.subTest(key=key):
                row = run(mode='gpu')
                row['frames'][-1][key] = value
                with self.assertRaises(ComparisonError):
                    summarize(row)
        row = run(mode='gpu')
        row['frames'].pop()
        with self.assertRaises(ComparisonError):
            summarize(row)

    def test_preview_downloads_remain_visible_and_disqualify(self):
        moving = pairs('moving', 8500, 9000)
        moving[0][1]['frames'][-1]['download_bytes'] = 4
        self.assertEqual(summarize(moving[0][1])['display_download_bytes'], 4)
        self.assertEqual(qualify(moving, pairs('single', 10000, 10000)), 'qualification-downloads')

    def test_physical_receipts_fail_closed(self):
        for problem in ('host_bytes', 'device_bytes', 'cpu_ns', 'backend', 'width',
                        'mode', 'route', 'duplicate', 'order'):
            with self.subTest(problem=problem):
                moving, single = pairs('moving', 8500, 10000), pairs('single', 10000, 10500)
                if problem in ('host_bytes', 'device_bytes', 'cpu_ns'):
                    single[-1][1]['frames'][-1][problem] = None
                if problem in ('backend', 'width'):
                    for pair in moving + single:
                        for row in pair:
                            row[problem] = 'unknown' if problem == 'backend' else 0
                if problem == 'mode':
                    moving[1][1].update(mode='unfused', selected='unfused')
                if problem == 'route':
                    moving[0][1]['selected'] = 'fused'
                if problem == 'duplicate':
                    moving[1] = copy.deepcopy(moving[0])
                if problem == 'order':
                    moving[1][1]['order'] = ['cpu', 'gpu']
                self.assertEqual(qualify(moving, single), 'qualification-incomplete')

    def test_diagnostic_matrix_integrity(self):
        self.assertEqual(len(analyze(diagnostic_matrix())['groups']), 2)
        for problem in ('validation', 'pixels', 'trial', 'order', 'mode', 'missing-trial',
                        'invalid-unsupported', 'route', 'missing-provenance'):
            with self.subTest(problem=problem):
                matrix = diagnostic_matrix()
                group = matrix['groups'][1]
                row = group['candidates'][1]
                if problem == 'validation':
                    row['validation'][0]['visual'] = '0' * 64
                if problem == 'pixels':
                    row['pixels'] = False
                if problem == 'trial':
                    group['trial'] = 0
                if problem == 'order':
                    group['order'] = []
                if problem == 'mode':
                    group['candidates'].pop()
                if problem == 'missing-trial':
                    matrix['groups'].pop()
                if problem == 'invalid-unsupported':
                    row.update(status='unsupported', reason='fake')
                if problem == 'route':
                    row['selected'] = 'fused'
                if problem == 'missing-provenance':
                    row.pop('observation')
                with self.assertRaises(ComparisonError):
                    analyze(matrix)

    def test_attachment_and_quality_across_repetitions(self):
        for key, value in [('device', 'another'), ('driver', 'another'),
                           ('provider', 'another'), ('warmup', 59)]:
            with self.subTest(key=key):
                moving = pairs('moving', 8500, 9000)
                for side in moving[1]:
                    side[key] = value
                self.assertEqual(qualify(moving, pairs('single', 10000, 10000)),
                                 'qualification-incomplete')

    def test_observed_route_and_statistics(self):
        a, b = pairs('moving', 8500, 9000)[0]
        self.assertEqual(compare(a, b)['candidate']['timing']['completion_ns'], {
            'p50': 9000, 'p95': 9000, 'p99': 9000,
        })
        fallback = copy.deepcopy(b)
        for frame in fallback['frames']:
            frame.update(compositions=0, fallback=1)
        fallback['selected'] = 'fallback'
        result = compare(a, fallback)['candidate']
        self.assertEqual(result['counts']['fallback'], 600)
        self.assertEqual(result['selected'], 'fallback')
        self.assertEqual(result['qualification'], 'diagnostic-only')


if __name__ == '__main__':
    unittest.main()
