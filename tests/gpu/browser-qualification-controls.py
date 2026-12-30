#!/usr/bin/env python3
"""Synthetic controls for browser report admission and numeric decisions."""

from pathlib import Path
import runpy
import unittest


decide = runpy.run_path(str(Path(__file__).with_name('browser-qualification.py')))['decide']


def record(width=320, cpu=100, completion=100, workload='moving', **coverage):
    return {'scope': ('synthetic-browser', width, 192, 'preview', 60), 'blockers': [], 'measured': True, 'workload': workload,
            'cpu_p50_ns': (100, cpu), 'completion_p95_ns': (100, completion),
            'coverage': {'fallbacks': 0, 'preview_download_bytes': 0, 'extra_misses': False,
                         'observer_overlap': False, **coverage}}


class QualificationControls(unittest.TestCase):
    def test_exact_numeric_boundaries(self):
        cases = [
            (85, 100, 105, True),
            (86, 100, 105, False),
            (86, 90, 105, True),
            (86, 91, 105, False),
            (85, 90, 106, False),
        ]
        for cpu, completion, control, expected in cases:
            with self.subTest(cpu=cpu, completion=completion, control=control):
                moving = record(cpu=cpu, completion=completion)
                self.assertIs(decide(moving, moving, record(completion=control))['eligible'], expected)

    def test_removed_receipt_cannot_pass(self):
        missing = dict(record(), measured=False)
        self.assertIn('missing-receipt', decide(missing, record(), record())['reasons'])
        self.assertIn('missing-single-control', decide(record(), record(), missing)['reasons'])

    def test_changed_resolution_cannot_reuse_control(self):
        moving = record(cpu=80)
        result = decide(moving, moving, record(width=640))
        self.assertFalse(result['eligible'])
        self.assertIn('missing-single-control', result['reasons'])

    def test_fallback_download_and_extra_deadline_miss_cannot_pass(self):
        for field, value, reason in [('fallbacks', 1, 'measured-fallback'),
                                     ('preview_download_bytes', 4, 'display-download'),
                                     ('extra_misses', True, 'additional-deadline-miss')]:
            with self.subTest(field=field):
                moving = record(cpu=80, **{field: value})
                self.assertIn(reason, decide(moving, moving, record())['reasons'])

    def test_missing_and_observer_affected_data_cannot_pass(self):
        moving = record(cpu=None, completion=80, observer_overlap=True)
        moving['blockers'].append('missing-per-frame-cpu')
        result = decide(moving, moving, record())
        self.assertFalse(result['eligible'])
        self.assertIn('missing-per-frame-cpu', result['reasons'])
        self.assertIn('observer-overlap', result['reasons'])

    def test_unrelated_graph_requires_its_own_benefit_and_receipts(self):
        moving = record(cpu=80, completion=85)
        single = record(workload='single')
        slow = record(cpu=200, completion=200, workload='svg')
        self.assertIn('workload-no-benefit', decide(slow, moving, single)['reasons'])
        incomplete = record(cpu=None, completion=None, workload='svg')
        self.assertIn('workload-measurement-incomplete', decide(incomplete, moving, single)['reasons'])
        for cpu, completion, eligible in ((85, 100, True), (86, 90, True), (86, 91, False)):
            with self.subTest(cpu=cpu, completion=completion):
                result = decide(record(cpu=cpu, completion=completion, workload='svg'), moving, single)
                self.assertIs(result['eligible'], eligible)

    def test_single_workload_keeps_its_control_limit_and_needs_its_own_benefit(self):
        moving = record(cpu=85, completion=100)
        single = record(completion=105, workload='single')
        self.assertTrue(decide(moving, moving, single)['eligible'])
        self.assertIn('workload-no-benefit', decide(single, moving, single)['reasons'])
        single['cpu_p50_ns'] = (100, 85)
        self.assertTrue(decide(single, moving, single)['eligible'])
        single['completion_p95_ns'] = (100, 106)
        self.assertFalse(decide(single, moving, single)['eligible'])


if __name__ == '__main__':
    unittest.main()
