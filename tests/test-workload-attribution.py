"""Independent trace arithmetic, admission negatives and attribution CLI tests."""
import copy
from fractions import Fraction
import importlib.util
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

spec=importlib.util.spec_from_file_location('attribution',Path(__file__).with_name('workload-attribution.py'))
attribution=importlib.util.module_from_spec(spec);spec.loader.exec_module(attribution)


def trace_fixture():
    stages=attribution.STAGES
    counts=lambda value=None:dict(allocations=None,bytes=value,misses=None,overflow=False)
    spans=[];frames=[];total=dict.fromkeys(stages,0)
    for frame in range(4):
        exclusive=dict.fromkeys(stages,0);inclusive=dict.fromkeys(stages,0)
        start=frame*10
        if frame<3:
            for stage,begin,end,parent,order_begin,order_end in [
                ('writer',1,2,0,1,2),('queue_wait',2,8,0,3,8),
                ('queue_work',3,7,2,4,7),('blend',4,6,3,5,6)]:
                spans.append(dict(type='span',id=len(spans)+1,parent=frame*4+parent if parent else 0,
                  frame=frame,end_frame=frame,lane=1,stage=stage,begin_ns=start+begin,end_ns=start+end,
                  begin_order=frame*8+order_begin,end_order=frame*8+order_end,
                  counts=counts(256 if stage=='writer' else None)))
                inclusive[stage]=end-begin
            exclusive.update(writer=1,queue_wait=2,queue_work=2,blend=2)
            exclusive['setup' if frame==0 else 'js_residual']=3
        else:exclusive['js_residual']=10
        for stage in stages:total[stage]+=exclusive[stage]
        frames.append(dict(type='frame',id=frame,begin_ns=start,end_ns=start+10,elapsed_ns=10,
          setup=frame==0,terminal=frame==3,complete=True,dropped_spans=0,exclusive_ns=exclusive,
          inclusive_ns=inclusive,counts=counts(256 if frame<3 else None)))
    header=dict(type='header',version=1,unit='ns',clock='injected',renderer='cpu-fallback-test',
      residual='inclusive-uninstrumented',gradient='construction-only-raster-inclusive',
      counter_coverage='observed-operations-only',async_writer_source_frame=None)
    summary=dict(type='summary',version=1,status=0,termination='return',retained_samples=4,observed_samples=4,
      incomplete_samples=0,dropped_samples=0,dropped_spans=0,dropped_spans_in_retained_samples=0,
      exclusive_ns=total,**dict.fromkeys(['gpu_execution_ns','gpu_memory_bytes','gpu_submit_ns',
      'gpu_completion_ns','gpu_sync_ns','gpu_transfer_bytes']))
    return [header]+frames+spans+[summary]


class Attribution(unittest.TestCase):
    def setUp(self):
        evidence=os.environ.get('FREEJ_ATTRIBUTION_EVIDENCE')
        if evidence:
            Path(evidence).mkdir(parents=True,exist_ok=True)
            self.root=Path(tempfile.mkdtemp(prefix=self._testMethodName+'-',dir=evidence))
        else:
            self.temp=tempfile.TemporaryDirectory(prefix='attribution-',dir=Path.cwd())
            self.addCleanup(self.temp.cleanup);self.root=Path(self.temp.name)
        self.record=dict(identity=dict(input_sha256=dict(base='a'*64),size=[1920,1200],cadence=[30,1],
          provider_sha256='b'*64,binary_sha256='c'*64,quality='isolated-control',clock='injected',
          scenario='indexed-export-correctness'),samples=3,warmup_required=0,warmup_completed=0,
          dropped_records=0,renderer='cpu-fallback-test',software_device=None,gpu_draws=0,accelerated_claim=False)
        self.key=dict(source='still',generation=0,layout=[8,8,32,'BGRA'],filter='sobel',
          provider='synthetic-audited-assumption',chain=['sobel'],enabled=True,parameters=[])

    def trace(self):
        path=self.root/'trace.jsonl'
        path.write_text(''.join(json.dumps(r)+'\n' for r in trace_fixture()))
        return attribution.controls.diagnostics.validate(path)

    def physical(self):
        record=copy.deepcopy(self.record)
        record.update(samples=600,warmup_required=60,warmup_completed=60,renderer='physical-gpu',
                      software_device=False,gpu_draws=600,accelerated_claim=True)
        record['identity'].update(clock='monotonic',scenario='completion')
        return record

    def test_known_trace_scopes_bytes_queue_and_exclusive_totals(self):
        result=attribution.count_trace(self.trace())
        self.assertEqual(result['stages']['writer']['observed_scopes'],3)
        self.assertEqual(result['stages']['writer']['counters']['bytes']['total'],768)
        self.assertEqual(result['queue']['matched_handoffs'],3)
        self.assertEqual(result['queue']['unpaired_waits'],[])
        self.assertEqual(result['queue']['unpaired_work'],[])
        for pair in result['queue']['pairs']:
            self.assertLess(pair['before_submit_order'],pair['after_dequeue_order'])
            self.assertLess(pair['after_dequeue_order'],pair['work_finished_order'])
            self.assertLess(pair['work_finished_order'],pair['reply_returned_order'])
        self.assertEqual(result['synthetic_clock']['elapsed'],40)
        self.assertEqual(result['synthetic_clock']['exclusive_partition']['queue_wait'],6)
        self.assertEqual(sum(result['synthetic_clock']['exclusive_partition'].values()),40)

    def test_unknown_counters_and_cache_events_are_not_zero(self):
        result=attribution.count_trace(self.trace())
        counter=result['stages']['queue_wait']['counters']['bytes']
        self.assertEqual(counter['known_subtotal'],0)
        self.assertEqual(counter['unknown_calls'],3)
        self.assertIsNone(counter['total'])
        self.assertIsNone(result['cache_invalidations']['observed'])
        self.assertIsNone(result['queue']['queue_depth'])
        self.assertIsNone(result['host_costs']['p95'])

    def test_saturated_counter_stays_unknown(self):
        trace=self.trace();next(s for s in trace['spans'] if s['stage']=='writer')['counts']['overflow']=True
        result=attribution.count_trace(trace)
        self.assertIsNone(result['stages']['writer']['counters']['bytes']['total'])
        self.assertTrue(result['stages']['writer']['counters']['bytes']['overflow'])

    def test_unpaired_queue_work_is_exposed(self):
        trace=self.trace();next(s for s in trace['spans'] if s['stage']=='queue_work')['parent']=0
        result=attribution.count_trace(trace)
        self.assertEqual(result['queue']['matched_handoffs'],2)
        self.assertEqual(len(result['queue']['unpaired_work']),1)
        self.assertEqual(len(result['queue']['unpaired_waits']),1)

    def test_known_distribution_nearest_rank(self):
        values=list(range(100,0,-1))
        self.assertEqual([attribution.nearest_rank(values,p) for p in [50,95,99,100]],[50,95,99,100])
        self.assertEqual(attribution.nearest_rank([4,4,9,10],50),4)

    def test_invalid_distribution_or_percentile_rejected(self):
        for values,p in [([],50),([float('nan')],50),([float('inf')],50),([1],0),([1],101),([True],50)]:
            with self.subTest(values=values,p=p):
                with self.assertRaises(ValueError):attribution.nearest_rank(values,p)

    def test_legacy_debt_and_single_step_budget_are_exact_synthetic_arithmetic(self):
        rows=attribution.legacy_debt([10_000_000]*3,30)['rows']
        self.assertEqual(rows[0]['legacy_requested_wait_ns'],33_000_000)
        self.assertEqual(Fraction(rows[0]['signed_debt_ns']),Fraction(29_000_000,3))
        self.assertEqual(Fraction(rows[0]['ideal_single_step_remaining_ns']),Fraction(70_000_000,3))
        self.assertEqual(Fraction(rows[-1]['signed_debt_ns']),29_000_000)
        self.assertEqual(Fraction(attribution.legacy_debt([40_000_000],30)['rows'][0]['ideal_single_step_remaining_ns']),0)
        self.assertLess(Fraction(attribution.legacy_debt([0],30)['rows'][0]['signed_debt_ns']),0)

    def test_invalid_synthetic_clock_inputs_rejected(self):
        for work,fps in [([],30),([-1],30),([1],0),([1],30.0)]:
            with self.subTest(work=work,fps=fps):
                with self.assertRaises(ValueError):attribution.legacy_debt(work,fps)

    def test_cache_key_model_constant_and_ineligible_temporal(self):
        static=attribution.reuse_model([self.key]*3,True)
        self.assertEqual((static['computations'],static['hits'],static['invalidations']),(1,2,0))
        temporal=attribution.reuse_model([self.key]*3,False)
        self.assertEqual((temporal['computations'],temporal['hits'],temporal['invalidations']),(3,0,0))

    def test_every_modeled_key_mutation_invalidates(self):
        for field in self.key:
            with self.subTest(field=field):
                changed=copy.deepcopy(self.key);changed[field]=['different']
                result=attribution.reuse_model([self.key,changed,self.key],True)
                self.assertEqual((result['computations'],result['hits'],result['invalidations']),(3,0,2))
        missing=copy.deepcopy(self.key);missing.pop('provider')
        with self.assertRaisesRegex(ValueError,'incomplete'):attribution.reuse_model([missing],True)

    def test_matched_injected_correctness_cohort(self):
        self.assertTrue(attribution.admit_cohort([self.record,copy.deepcopy(self.record)]))

    def test_mixed_input_cadence_provider_build_and_scenario_rejected(self):
        mutations=dict(input_sha256=dict(base='d'*64),cadence=[60,1],provider_sha256='e'*64,
                       binary_sha256='f'*64,scenario='paced-live',size=[1280,720])
        for key,value in mutations.items():
            with self.subTest(identity=key):
                changed=copy.deepcopy(self.record);changed['identity'][key]=value
                with self.assertRaisesRegex(ValueError,'mixed'):attribution.admit_cohort([self.record,changed])

    def test_incomplete_comparison_identity_is_rejected(self):
        record=copy.deepcopy(self.record);record['identity'].pop('provider_sha256')
        with self.assertRaisesRegex(ValueError,'incomplete comparison'):attribution.admit_cohort([record])
        record=copy.deepcopy(self.record);record['identity']['input_sha256']={}
        with self.assertRaisesRegex(ValueError,'incomplete input'):attribution.admit_cohort([record])
        record=copy.deepcopy(self.record);record['identity']['cadence']=[0,1]
        with self.assertRaisesRegex(ValueError,'invalid comparison'):attribution.admit_cohort([record])

    def test_partial_warmups_and_dropped_records_rejected(self):
        record=self.physical();record['warmup_completed']=59
        with self.assertRaisesRegex(ValueError,'partial warmup'):attribution.admit_cohort([record],physical=True)
        record=copy.deepcopy(self.record);record['dropped_records']=1
        with self.assertRaisesRegex(ValueError,'dropped records'):attribution.admit_cohort([record])

    def test_software_and_unknown_gpu_timing_rejected(self):
        for software,renderer,draws in [(True,'physical-gpu',600),(None,'physical-gpu',600),
                                        (False,'cpu-fallback-test',600),(False,'physical-gpu',599)]:
            with self.subTest(software=software,renderer=renderer,draws=draws):
                record=self.physical();record.update(software_device=software,renderer=renderer,gpu_draws=draws,accelerated_claim=False)
                with self.assertRaisesRegex(ValueError,'software or unknown'):attribution.admit_cohort([record],physical=True)

    def test_cpu_fallback_cannot_be_labeled_accelerated(self):
        record=copy.deepcopy(self.record);record['accelerated_claim']=True
        with self.assertRaisesRegex(ValueError,'fallback cannot'):attribution.admit_cohort([record])

    def test_full_quality_and_reduced_controls_are_distinct(self):
        physical=self.physical();physical['identity']['quality']='full-quality'
        self.assertTrue(attribution.admit_cohort([physical],physical=True))
        mixed=self.physical()
        with self.assertRaisesRegex(ValueError,'mixed'):attribution.admit_cohort([physical,mixed],physical=True)
        for quality in ['full-quality','reduced-play']:
            record=copy.deepcopy(self.record);record['identity']['quality']=quality
            with self.assertRaisesRegex(ValueError,'separate cohorts'):attribution.admit_cohort([record])

    def test_sobel_reference_impulse_borders_and_hidden_alpha(self):
        pixels=bytearray(bytes((0,0,0,71))*25);pixels[(2*5+2)*4:(2*5+2)*4+3]=bytes((10,20,30))
        output=attribution.sobel_rgba(pixels,5,5)
        self.assertEqual(output[(1*5+1)*4:(1*5+1)*4+4],bytes((20,40,60,71)))
        self.assertEqual(output[(1*5+2)*4:(1*5+2)*4+4],bytes((20,40,60,71)))
        self.assertEqual(output[(2*5+2)*4:(2*5+2)*4+4],bytes((0,0,0,71)))
        self.assertEqual(output[:5*4],pixels[:5*4])
        self.assertEqual(output[3::4],pixels[3::4])

    def test_sobel_reference_asymmetric_ramp(self):
        pixels=bytes(v for y in range(5) for x in range(5) for v in [10*x,20*y,5*(x+y),127])
        output=attribution.sobel_rgba(pixels,5,5)
        self.assertEqual(output[(2*5+2)*4:(2*5+2)*4+4],bytes((80,160,80,127)))

    def fixture(self):
        row=attribution.controls.cell('one-still',8,8)
        source=attribution.controls.script(row);(self.root/'show.js').write_bytes(source)
        trace=self.root/'stats.jsonl';trace.write_text(''.join(json.dumps(r)+'\n' for r in trace_fixture()))
        frame=bytes((32,80,144,255))*64;movie=self.root/'fixture.rgba';movie.write_bytes(frame*3)
        media={}
        for name in ['base','overlay']:
            path=self.root/(name+'.fixture');path.write_bytes(name.encode());media[name]=attribution.file(path)
            shutil.copyfile(path,self.root/(name+'.png'))
        row.update(status='passed',script_sha256=attribution.controls.identity.digest(source),media=media,
          output=str(movie),trace=str(trace),frame_sha256=[attribution.controls.identity.digest(frame)]*3,
          baseline_frame_sha256=[attribution.controls.identity.digest(frame)]*3,decoded_bytes=768,
          trace_sha256=attribution.file(trace)['sha256'],output_sha256=attribution.file(movie)['sha256'])
        candidate=attribution.controls.identity.source_identity(Path(__file__).resolve().parent.parent)
        source_provenance=attribution.controls.source_files.capture(Path(candidate['path']),self.root/'sources',candidate['head'])
        command=dict(argv=[str(Path(sys.executable).resolve()),'--frame-stats='+str(trace),'edit','render',
          '--show',str(self.root/'show.js'),'--size','8','8','--fps','30','--duration','1/10','-o',str(movie)],
          cwd=str(self.root),exit=0)
        matrix=dict(status='passed',source='synthetic-contract-fixture; no native media render',candidate=candidate,
          executable=attribution.file(Path(sys.executable)),filter_inventory='bundle-descriptor-registry',
          providers={name:dict(id='builtin:'+name,provider='frei0r.builtin') for name in ['sobel','brightness']},
          cells=[row],commands=[command],source_provenance=source_provenance,
          counts=dict(passed=1,unsupported=0,failed=0,pending=0))
        path=self.root/'matrix.json';path.write_text(json.dumps(matrix))
        witness=dict(matrix=attribution.file(path),candidate=candidate,binary=matrix['executable'])
        witness_path=self.root/'witness.json';witness_path.write_text(json.dumps(witness))
        return path,witness_path,attribution.file(witness_path)['sha256']

    def test_cli_round_trip_known_synthetic_trace_and_artifact_manifest(self):
        matrix,witness,digest=self.fixture()
        command=[sys.executable,'-B',str(Path(__file__).with_name('workload-attribution.py')),
          '--matrix',str(matrix),'--witness',str(witness),'--witness-sha256',digest,'--output',str(self.root/'output')]
        result=subprocess.run(command,capture_output=True,timeout=30)
        (self.root/'cli.stdout').write_bytes(result.stdout);(self.root/'cli.stderr').write_bytes(result.stderr)
        self.assertEqual(result.returncode,0,result.stderr.decode())
        report=json.loads(Path(json.loads(result.stdout)['report']).read_text())
        self.assertEqual(report['coverage']['observed_cells'],1)
        self.assertEqual(report['cells'][0]['counts']['stages']['writer']['counters']['bytes']['total'],768)
        self.assertEqual(report['independent_sobel_pixels']['status'],'unavailable')

    def test_changed_matrix_or_media_is_rejected(self):
        matrix,witness,digest=self.fixture()
        original=matrix.read_bytes();matrix.write_bytes(original+b' ')
        with self.assertRaisesRegex(ValueError,'artifact identity changed'):attribution.analyze(matrix,witness,digest)
        matrix.write_bytes(original);(self.root/'base.fixture').write_bytes(b'changed source')
        with self.assertRaisesRegex(ValueError,'artifact identity changed'):attribution.analyze(matrix,witness,digest)

    def test_changed_trace_or_witness_is_rejected(self):
        matrix,witness,digest=self.fixture()
        (self.root/'stats.jsonl').write_text('{}\n')
        with self.assertRaisesRegex(ValueError,'artifact identity changed'):attribution.analyze(matrix,witness,digest)
        with self.assertRaisesRegex(ValueError,'artifact identity changed'):attribution.analyze(matrix,witness,'0'*64)

    def test_correct_copied_media_replay_uses_recorded_native_cwd(self):
        matrix,witness,digest=self.fixture()
        result=attribution.analyze(matrix,witness,digest)
        media=result['cells'][0]['actual_media']
        self.assertEqual(media['base']['path'],str(self.root/'base.png'))
        self.assertEqual(media['base']['sha256'],attribution.file(self.root/'base.fixture')['sha256'])
        self.assertEqual(result['cells'][0]['render_command']['cwd'],str(self.root))

    def test_changed_copied_media_is_rejected_while_master_is_unchanged(self):
        matrix,witness,digest=self.fixture()
        master=attribution.file(self.root/'base.fixture')['sha256']
        shutil.copyfile(self.root/'overlay.png',self.root/'base.png')
        self.assertEqual(attribution.file(self.root/'base.fixture')['sha256'],master)
        with self.assertRaisesRegex(ValueError,'script-local input identity changed'):
            attribution.analyze(matrix,witness,digest)

    def test_incoherent_native_command_cwd_is_rejected(self):
        matrix,witness,digest=self.fixture()
        data=json.loads(matrix.read_text());data['commands'][0]['cwd']=str(self.root/'other')
        matrix.write_text(json.dumps(data));review=json.loads(witness.read_text());review['matrix']=attribution.file(matrix)
        witness.write_text(json.dumps(review));digest=attribution.file(witness)['sha256']
        with self.assertRaisesRegex(ValueError,'cwd or status differs'):attribution.analyze(matrix,witness,digest)

    def test_source_map_is_historical_after_later_pacing_or_copy_changes(self):
        matrix,witness,digest=self.fixture();data=json.loads(matrix.read_text())
        binding=attribution.controls.source_files.binding(data,json.loads(witness.read_text()))
        later=self.root/'later-checkout'
        for record in binding['files']:
            path=later/record['relative_path'];path.parent.mkdir(parents=True,exist_ok=True)
            path.write_bytes(attribution.controls.source_files.read(record))
        before,status=attribution.controls.source_files.describe(binding,later)
        self.assertTrue(status['matches_observed_source'])
        (later/'tests').mkdir();(later/'tests/new-test.py').write_text('# later tests only\n')
        self.assertTrue(attribution.controls.source_files.describe(binding,later)[1]['matches_observed_source'])
        changed=['src/windows/artwork.cpp','src/windows/playback.cpp']
        for relative in changed:
            with (later/relative).open('ab') as stream:stream.write(b'\n// later implementation\n')
        after,status=attribution.controls.source_files.describe(binding,later)
        self.assertFalse(status['matches_observed_source'])
        self.assertEqual(status['changed_paths'],changed)
        self.assertEqual(before,after)
        self.assertTrue(all(row['origin']=='historical source binding' for row in after))

    def test_changed_historical_source_snapshot_is_rejected(self):
        matrix,witness,digest=self.fixture();data=json.loads(matrix.read_text())
        Path(data['source_provenance']['files'][0]['snapshot']).write_text('changed old evidence')
        with self.assertRaisesRegex(ValueError,'historical source identity changed'):
            attribution.analyze(matrix,witness,digest)

    def test_witness_source_binding_cannot_override_matrix_capture(self):
        matrix,witness,_=self.fixture();data=json.loads(matrix.read_text());review=json.loads(witness.read_text())
        review['source_binding']=copy.deepcopy(data['source_provenance'])
        review['source_binding']['files'][0]['sha256']='0'*64
        witness.write_text(json.dumps(review));digest=attribution.file(witness)['sha256']
        with self.assertRaisesRegex(ValueError,'source binding differs from matrix source capture'):
            attribution.analyze(matrix,witness,digest)

    def test_later_observed_source_does_not_inherit_historical_model_assumptions(self):
        binding=dict(files=[dict(relative_path=p,sha256=s) for p,s in
                            attribution.controls.source_files.MODEL_REFERENCE.items()])
        original=attribution.controls.source_files.model_applicability(binding)
        self.assertTrue(original['pacing']);self.assertTrue(original['copy'])
        changed=copy.deepcopy(binding)
        for record in changed['files']:
            if record['relative_path'] in ['src/windows/playback.cpp','src/windows/artwork.cpp']:record['sha256']='0'*64
        result=attribution.controls.source_files.model_applicability(changed)
        self.assertFalse(result['pacing']);self.assertFalse(result['copy'])

    def test_documented_prepare_witness_then_independent_digest_and_replay(self):
        matrix,_,_=self.fixture();prepared=self.root/'prepared-witness.json'
        tool=str(Path(__file__).with_name('workload-attribution.py'))
        command=[sys.executable,'-B',tool,'prepare-witness','--matrix',str(matrix),'--output',str(prepared)]
        result=subprocess.run(command,capture_output=True,timeout=30)
        (self.root/'prepare.stdout').write_bytes(result.stdout);(self.root/'prepare.stderr').write_bytes(result.stderr)
        self.assertEqual(result.returncode,0,result.stderr.decode())
        inventory=json.loads(prepared.read_text())
        self.assertIn('does not establish independent acceptance',inventory['review'])
        captured=json.loads(matrix.read_text())['source_provenance']
        self.assertEqual([(r['relative_path'],r['sha256']) for r in captured['files']],
                         [(r['relative_path'],r['sha256']) for r in inventory['source_binding']['files']])
        # A separate verification of exact bytes supplies the expected digest;
        # this synthetic test exercises the procedure, not human acceptance.
        digest=attribution.file(prepared)['sha256']
        command=[sys.executable,'-B',tool,'--matrix',str(matrix),'--witness',str(prepared),
          '--witness-sha256',digest,'--output',str(self.root/'prepared-replay')]
        result=subprocess.run(command,capture_output=True,timeout=30)
        (self.root/'prepared-replay.stdout').write_bytes(result.stdout)
        (self.root/'prepared-replay.stderr').write_bytes(result.stderr)
        self.assertEqual(result.returncode,0,result.stderr.decode())
        report=json.loads(Path(json.loads(result.stdout)['report']).read_text())
        self.assertEqual(report['coverage']['observed_cells'],1)
        self.assertTrue(report['current_source_status']['matches_observed_source'])
        with self.assertRaisesRegex(ValueError,'witness output must be new'):
            attribution.prepare_witness(matrix,prepared)

    def test_legacy_matrix_cannot_silently_use_later_checkout_source(self):
        matrix,witness,digest=self.fixture();data=json.loads(matrix.read_text());data.pop('source_provenance')
        matrix.write_text(json.dumps(data));review=json.loads(witness.read_text());review['matrix']=attribution.file(matrix)
        witness.write_text(json.dumps(review));digest=attribution.file(witness)['sha256']
        with self.assertRaisesRegex(ValueError,'reviewed complete source scope'):
            attribution.analyze(matrix,witness,digest)


if __name__=='__main__':
    unittest.main(verbosity=2)
