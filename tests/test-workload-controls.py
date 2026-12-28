"""Discriminating identity, geometry, quality and stage-evidence controls."""
import copy
import importlib.util
from pathlib import Path
import unittest

spec=importlib.util.spec_from_file_location('controls',Path(__file__).with_name('workload-controls.py'))
controls=importlib.util.module_from_spec(spec); spec.loader.exec_module(controls)


class Controls(unittest.TestCase):
    def setUp(self):
        self.row=controls.cell('one-still',1280,720)
        self.source=controls.script(self.row)
        self.row['script_sha256']=controls.identity.digest(self.source)
        self.trace=dict(header=dict(clock='injected'),
            summary=dict(status=0,dropped_samples=0,dropped_spans=0,retained_samples=4,observed_samples=4,
                         incomplete_samples=0,termination='return'),
            frames=[dict(id=i,setup=i==0,terminal=i==3,complete=True) for i in range(4)],
            spans=[dict(stage='blend')]+[dict(stage='writer',end_ns=i+1,end_frame=3,
                    counts=dict(bytes=1280*720*4,overflow=False)) for i in range(3)])
        self.baseline=['base']*3
        self.hashes=list(self.baseline)
        self.size=1280*720*4*3

    def validate(self):
        return controls.validate(self.row,self.source,self.trace,self.hashes,self.size,self.baseline)

    def select_control(self,name):
        self.row=controls.cell(name,1280,720)
        self.source=controls.script(self.row)
        self.row['script_sha256']=controls.identity.digest(self.source)
        extra=set()
        if name in controls.FILTERED: extra|={'filter','pack'}
        if name in controls.VECTOR: extra|={'raster','conversion'}
        if name=='scaling': extra.add('scale')
        if name=='gradients': extra.add('gradient')
        self.trace['spans'] += [dict(stage=s) for s in sorted(extra)]

    def test_matrix_has_every_independent_control(self):
        matrix=[controls.cell(name,w,h) for w,h in controls.SIZES for name in controls.CONTROLS]
        self.assertEqual(len(matrix),60)
        self.assertEqual(sum(r['status']=='unsupported' for r in matrix),6)
        self.assertEqual(sum(r['status']=='pending' for r in matrix),54)
        self.assertEqual(len({controls.identity.digest(controls.script(r)) for r in matrix}),60)
        self.assertTrue(all(r['quality']=='isolated-control' for r in matrix))

    def test_high_resolution_never_reduces_filter_input(self):
        for name in controls.FILTERED:
            for w,h in [(2560,1440),(3840,2160),(1279,720),(1280,719),(0+7,8),(2048,2056)]:
                with self.subTest(control=name,size=(w,h)):
                    row=controls.cell(name,w,h)
                    self.assertEqual(row['status'],'unsupported')
                    self.assertEqual((row['width'],row['height']),(w,h))
        for name in set(controls.CONTROLS)-controls.FILTERED:
            self.assertEqual(controls.cell(name,3840,2160)['scope'],'separate-unfiltered-high-resolution')

    def test_unavailable_capabilities_are_labeled(self):
        for name in controls.VECTOR:
            with self.subTest(control=name):
                row=controls.cell(name,1280,720,cairo=False)
                self.assertEqual(row['status'],'unsupported')
                self.assertIn('Cairo VectorLayer unavailable',row['reason'])
        self.assertEqual(controls.cell('still-sobel',1280,720,filters=set())['status'],'unsupported')
        self.assertEqual(controls.cell('one-still',1280,720,cairo=False,filters=set())['status'],'pending')

    def test_partial_registered_filter_subsets_gate_only_the_required_id(self):
        for subset in [set(),{'sobel'},{'brightness'},{'sobel','brightness'}]:
            capabilities=dict(frei0r_inventory=dict(membership='descriptor registry',plugins=[
                dict(canonical_id=name,registered=True,provider_id='frei0r.builtin') for name in subset]))
            wanted,inventory=controls.registered_filters(capabilities)
            self.assertEqual(set(wanted),subset)
            for cairo in [False,True]:
                for name,required in controls.FILTER_REQUIREMENTS.items():
                    with self.subTest(subset=sorted(subset),cairo=cairo,control=name):
                        row=controls.cell(name,1280,720,cairo,set(wanted),inventory)
                        supported=required in subset and (cairo or name not in controls.VECTOR)
                        self.assertEqual(row['status'],'pending' if supported else 'unsupported')
                        if required not in subset:
                            self.assertIn(required+' absent from registered bundled descriptor inventory',row['reason'])
                        if not cairo and name in controls.VECTOR:
                            self.assertIn('Cairo VectorLayer unavailable',row['reason'])

    def test_unverified_directory_providers_are_not_reported_absent(self):
        capabilities=dict(effects=[dict(provider_id='frei0r.directory',display_name='Sobel')])
        wanted,inventory=controls.registered_filters(capabilities)
        self.assertEqual(wanted,{})
        self.assertEqual(inventory,'unverified-directory-providers')
        row=controls.cell('still-sobel',1280,720,filters=wanted,inventory=inventory)
        self.assertIn('sobel identity unverified',row['reason'])
        self.assertNotIn('absent',row['reason'])
        self.assertEqual(controls.registered_filters(dict(frei0r_inventory=dict(
            membership='no embedded bundle',plugins=[])))[1],'unverified-directory-providers')
        capabilities['frei0r_inventory']=dict(membership='descriptor registry',plugins=[
            dict(canonical_id='sobel',registered=True,provider_id='frei0r.directory'),
            dict(canonical_id='brightness',registered=False,provider_id='frei0r.builtin')])
        self.assertEqual(controls.registered_filters(capabilities)[0],{})

    def test_positive_evidence(self):
        self.assertEqual(self.validate(),['blend','writer'])

    def test_reduced_control_cannot_claim_full_fidelity(self):
        self.row['quality']='full-quality'
        with self.assertRaisesRegex(ValueError,'full fidelity'): self.validate()

    def test_changed_script_rejected(self):
        self.source+=b'// changed\n'
        with self.assertRaisesRegex(ValueError,'identity changed'): self.validate()

    def test_layout_and_cadence_rejected(self):
        self.size-=4
        with self.assertRaisesRegex(ValueError,'sample layout'): self.validate()
        self.size+=4; self.row['fps']=60
        with self.assertRaisesRegex(ValueError,'cadence'): self.validate()

    def test_real_clock_and_dropped_records_rejected(self):
        self.trace['header']['clock']='monotonic-steady'
        with self.assertRaisesRegex(ValueError,'host timing'): self.validate()
        self.trace['header']['clock']='injected'
        for key in ['dropped_samples','dropped_spans']:
            self.trace['summary'][key]=1
            with self.assertRaisesRegex(ValueError,'dropped'): self.validate()
            self.trace['summary'][key]=0

    def test_missing_stage_and_unchanging_dynamic_input_rejected(self):
        self.row['control']='changing-input'
        self.row['script_sha256']=controls.identity.digest(self.source)
        with self.assertRaisesRegex(ValueError,'expected stages'): self.validate()
        self.trace['spans'] += [dict(stage=s) for s in ['filter','pack','raster','conversion']]
        with self.assertRaisesRegex(ValueError,'did not change'): self.validate()
        self.hashes=['a','b','c']; self.validate()

    def test_static_instability_rejected(self):
        self.hashes=['a','b','c']
        with self.assertRaisesRegex(ValueError,'static control changed'): self.validate()

    def test_still_baseline_cannot_substitute_for_any_visible_control(self):
        for name in set(controls.CONTROLS)-{'one-still'}:
            with self.subTest(control=name):
                self.setUp(); self.select_control(name)
                with self.assertRaisesRegex(ValueError,'baseline|did not change'):
                    self.validate()

    def test_changed_controls_and_neutral_brightness_reconcile_with_baseline(self):
        for name in set(controls.CONTROLS)-{'one-still'}:
            with self.subTest(control=name):
                self.setUp(); self.select_control(name)
                self.hashes=['a','b','c'] if name in controls.CHANGING else ['a']*3
                if name=='parameter-filter': self.hashes[1]='base'
                self.validate()
        self.hashes=['a','b','c']; self.select_control('parameter-filter')
        with self.assertRaisesRegex(ValueError,'neutral sample changed'): self.validate()

    def test_baseline_is_required_and_must_be_static(self):
        for baseline in [[],['a','b','c']]:
            with self.subTest(baseline=baseline):
                self.baseline=baseline
                with self.assertRaisesRegex(ValueError,'independent still baseline'): self.validate()

    def test_return_intervals_and_terminal_tail_must_reconcile(self):
        original=copy.deepcopy(self.trace)
        changes=[lambda t: t['frames'].pop(),
                 lambda t: t['frames'].append(dict(id=4,setup=False,terminal=True,complete=True)),
                 lambda t: t['frames'][2].update(id=1),
                 lambda t: t['summary'].update(observed_samples=5),
                 lambda t: t['summary'].update(retained_samples=3),
                 lambda t: t['frames'][3].update(terminal=False),
                 lambda t: t['frames'][1].update(terminal=True),
                 lambda t: t['frames'][1].update(setup=True),
                 lambda t: t['summary'].update(termination='help')]
        for index,change in enumerate(changes):
            with self.subTest(corruption=index):
                self.trace=copy.deepcopy(original); change(self.trace)
                with self.assertRaisesRegex(ValueError,'diagnostic intervals|tail inventory'): self.validate()

    def test_writer_count_completion_and_native_bytes_must_reconcile(self):
        original=copy.deepcopy(self.trace)
        changes=[lambda t: t['spans'].pop(),
                 lambda t: t['spans'].append(copy.deepcopy(t['spans'][-1])),
                 lambda t: t['spans'][-1].update(end_ns=None),
                 lambda t: t['spans'][-1].update(end_frame=None),
                 lambda t: t['spans'][-1]['counts'].update(bytes=1280*720*4-4),
                 lambda t: t['spans'][-1]['counts'].update(overflow=True)]
        for index,change in enumerate(changes):
            with self.subTest(corruption=index):
                self.trace=copy.deepcopy(original); change(self.trace)
                with self.assertRaisesRegex(ValueError,'writer operations'): self.validate()

    def test_incomplete_attribution_is_retained_and_not_treated_as_a_drop(self):
        self.trace['frames'][1]['complete']=False
        with self.assertRaisesRegex(ValueError,'incomplete interval inventory'): self.validate()
        self.trace['summary']['incomplete_samples']=1
        self.validate()  # No fabricated per-picture writer or wall-time association.


if __name__=='__main__':
    unittest.main(verbosity=2)
