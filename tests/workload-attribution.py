"""Validate retained correctness evidence and count observed operations.

No benchmark is executed. Injected clock amounts, analytical models and future
physical-host protocol admission are distinct from observed operation counts.
"""
import argparse
import datetime
from fractions import Fraction
import importlib.util
import json
import math
from pathlib import Path
import shutil
import sys
import tempfile


def load(name, filename):
    spec=importlib.util.spec_from_file_location(name,Path(__file__).with_name(filename))
    module=importlib.util.module_from_spec(spec);spec.loader.exec_module(module)
    return module


controls=load('attribution_controls','workload-controls.py')
require=controls.require
STAGES=controls.diagnostics.STAGES


def nearest_rank(values, percentile):
    """A deterministic statistics primitive; it does not collect host samples."""
    require(values and all(type(v) in (int,float) and math.isfinite(v) for v in values),'finite nonempty distribution required')
    require(type(percentile) in (int,float) and math.isfinite(percentile) and 0<percentile<=100,'percentile must be in (0,100]')
    return sorted(values)[math.ceil(len(values)*percentile/100)-1]


def legacy_debt(work_ns, fps):
    """Analytical legacy Windows post-work sleep, never an executed scheduler."""
    require(type(fps) is int and fps>0 and work_ns and all(type(n) is int and n>=0 for n in work_ns),'invalid synthetic clock inputs')
    period=Fraction(1_000_000_000,fps)
    milliseconds=Fraction(1000,fps)
    rounded_ms=(2*milliseconds.numerator+milliseconds.denominator)//(2*milliseconds.denominator)
    released=0;rows=[]
    for index,work in enumerate(work_ns,1):
        released+=work+rounded_ms*1_000_000
        rows.append(dict(step=index,work_ns=work,legacy_requested_wait_ns=rounded_ms*1_000_000,
          nominal_release_ns=str(index*period),legacy_release_ns=released,
          signed_debt_ns=str(released-index*period),
          ideal_single_step_remaining_ns=str(max(Fraction(0),period-work))))
    return dict(classification='analytical synthetic model; not native Windows execution',fps=fps,rows=rows)


def reuse_model(keys, eligible):
    """Count equality transitions only; stores no image and executes no filter."""
    require(type(eligible) is bool and keys,'model eligibility and nonempty key sequence required')
    required={'source','generation','layout','filter','provider','chain','enabled','parameters'}
    require(all(set(key)==required for key in keys),'incomplete modeled cache key')
    previous=None;computations=hits=invalidations=0
    for key in keys:
        value=controls.identity.canonical(key)
        if eligible and previous==value:
            hits+=1
        else:
            computations+=1
            if eligible and previous is not None:invalidations+=1
        previous=value if eligible else None
    return dict(classification='key-equality model only; no production cache',computations=computations,
                hits=hits,invalidations=invalidations)


def admit_cohort(records, physical=False):
    """Reject incompatible metadata; physical=True validates claimed GPU lanes.

    This does not admit a CPU performance baseline or authorize/qualify hardware.
    """
    require(records,'empty comparison cohort')
    identity=None
    for record in records:
        current=record['identity']
        require(set(current)=={'input_sha256','size','cadence','provider_sha256','binary_sha256','quality','clock','scenario'},
                'incomplete comparison identity')
        digests=list(current['input_sha256'].values())+[current['provider_sha256'],current['binary_sha256']]
        require(current['input_sha256'] and all(type(value) is str and len(value)==64 and
                all(c in '0123456789abcdef' for c in value) for value in digests),'incomplete input/provider/build hashes')
        require(all(type(v) is int and v>0 for v in current['size']+current['cadence']) and
                len(current['size'])==2 and len(current['cadence'])==2 and current['scenario'],
                'invalid comparison size, cadence or scenario')
        require(current['quality'] in ['isolated-control','full-quality'] and
                (physical or current['quality']=='isolated-control'),
                'full-quality and reduced/control workloads require separate cohorts')
        require(record['samples']>0 and record['warmup_completed']==record['warmup_required'],
                'partial warmup or empty measurement')
        require(record['dropped_records']==0,'dropped records invalidate comparison')
        require(not record['accelerated_claim'] or (record['renderer']=='physical-gpu' and record['gpu_draws']>0
                and record['software_device'] is False),'fallback cannot be labeled accelerated')
        if physical:
            require(record['warmup_required']>=60 and record['samples']>=600,'physical protocol requires 60 warmup and 600 measured samples')
            require(current['clock']=='monotonic' and record['renderer']=='physical-gpu' and
                    record['software_device'] is False and record['gpu_draws']>=record['samples'],
                    'software or unknown GPU timing is not physical evidence')
        else:
            require(current['clock']=='injected' and record['warmup_required']==0 and
                    not record['accelerated_claim'],'local lane accepts injected correctness only')
        value=controls.identity.canonical(current)
        require(identity is None or value==identity,'mixed input hashes, cadence, providers, builds or scenarios')
        identity=value
    return True


def count_trace(trace):
    """Calls count recorded scopes, not pixels, paths, cache events or bus traffic."""
    spans=trace['spans'];by_id={s['id']:s for s in spans};stages={}
    for stage in STAGES:
        selected=[s for s in spans if s['stage']==stage]
        counters={}
        for key in ['allocations','bytes','misses']:
            known=[s['counts'][key] for s in selected if s['counts'][key] is not None]
            missing=len(selected)-len(known)
            overflow=any(s['counts']['overflow'] for s in selected)
            counters[key]=dict(known_subtotal=sum(known),unknown_calls=missing,observed_calls=len(known),
                               total=None if missing or overflow else sum(known),overflow=overflow)
        stages[stage]=dict(observed_scopes=len(selected),counters=counters)
    pairs=[];unpaired_work=[]
    for work in [s for s in spans if s['stage']=='queue_work']:
        parent=by_id.get(work['parent'])
        if parent is None or parent['stage']!='queue_wait':
            unpaired_work.append(work['id']);continue
        pairs.append(dict(wait_span=parent['id'],work_span=work['id'],
          before_submit_order=parent['begin_order'],after_dequeue_order=work['begin_order'],
          work_finished_order=work['end_order'],reply_returned_order=parent['end_order']))
    wait_ids={s['id'] for s in spans if s['stage']=='queue_wait'}
    matched={p['wait_span'] for p in pairs}
    return dict(stages=stages,queue=dict(observed_waits=len(wait_ids),observed_work=len(pairs)+len(unpaired_work),
      matched_handoffs=len(pairs),pairs=pairs,unpaired_waits=sorted(wait_ids-matched),unpaired_work=unpaired_work,
      enqueue_timestamp=None,dequeue_timestamp=None,queue_depth=None,
      coverage='scope boundaries bracket submit/dequeue/reply; exact queue events and depth uninstrumented'),
      synthetic_clock=dict(unit='injected ns',elapsed=sum(f['elapsed_ns'] for f in trace['frames']),
        unobserved=sum(f['exclusive_ns']['unobserved'] for f in trace['frames']),
        incomplete_intervals=trace['summary']['incomplete_samples'],intervals=len(trace['frames']),
        exclusive_partition=trace['summary']['exclusive_ns'],
        classification='synthetic observation steps; not host stage costs; incomplete intervals retain unknown attribution'),
      cache_invalidations=dict(observed=None,reason='no cache invalidation event or content-generation counter in this schema'),
      gpu=dict(execution_ns=None,memory_bytes=None,source_frame_for_async_writer=None),
      host_costs=dict(p50=None,p95=None,p99=None,cpu=None,rss=None,deadline_misses=None,completion=None,
                     reason='not measured on this correctness host'))


def file(path):
    return controls.identity.file_identity(path)


def checked_file(path, expected):
    require(file(path)['sha256']==expected,'artifact identity changed: '+str(path))


def sobel_rgba(source, width, height):
    """Independent integer 3x3 Sobel reference; copy alpha and all borders."""
    require(len(source)==width*height*4 and width>=3 and height>=3,'invalid Sobel reference layout')
    result=bytearray(source);stride=width*4
    for y in range(1,height-1):
        for x in range(1,width-1):
            p=y*stride+x*4
            for c in range(3):
                tl=source[p-stride-4+c];t=source[p-stride+c];tr=source[p-stride+4+c]
                l=source[p-4+c];r=source[p+4+c]
                bl=source[p+stride-4+c];b=source[p+stride+c];br=source[p+stride+4+c]
                result[p+c]=min(255,abs(tr+2*r+br-tl-2*l-bl)+abs(bl+2*b+br-tl-2*t-tr))
    return bytes(result)


def pixel_check(matrix, ffmpeg, root):
    selected={c['control']:c for c in matrix['cells'] if c['status']=='passed' and
              (c['width'],c['height'])==(1920,1200) and c['control'] in ['one-still','still-sobel']}
    if set(selected)!={'one-still','still-sobel'}:
        return dict(status='unavailable',reason='no matched 1920x1200 baseline and Sobel control; no substitute')
    require(ffmpeg is not None and Path(ffmpeg).is_file(),'FFmpeg required for independent Sobel pixel check')
    rows=[];expected=None;commands=[]
    for name in ['one-still','still-sobel']:
        movie=Path(selected[name]['output']);stderr=root/(name+'-decode.stderr')
        commands.append(dict(argv=[str(ffmpeg),'-v','error','-i',str(movie),'-map','0:v:0','-an',
          '-pix_fmt','rgba','-fps_mode','passthrough','-f','rawvideo','-'],stderr=str(stderr),
          observedAt=datetime.datetime.now(datetime.timezone.utc).isoformat()))
        with controls.frames.decoded(movie,ffmpeg,stderr) as process:
            for index in range(3):
                actual=controls.frames.read_frame(process,1920*1200*4)
                require(controls.identity.digest(actual)==selected[name]['frame_sha256'][index],
                        'decoded image differs from retained frame identity')
                if name=='one-still':
                    if expected is None:expected=sobel_rgba(actual,1920,1200)
                else:
                    metrics=controls.frames.metrics(expected,actual,1920)
                    require(metrics['max_error']==0,'independent Sobel reference mismatch: '+str(metrics['worst']))
                    rows.append(dict(index=index,actual_sha256=controls.identity.digest(actual),metrics=metrics))
        commands[-1]['exit']=0
    return dict(status='passed',size=[1920,1200],frames=rows,ffmpeg=file(Path(ffmpeg)),commands=commands,
      alpha_scope='opaque synthetic input only; exported BGR0 does not establish hidden-RGB/source-alpha parity',
      baseline=selected['one-still']['output'],filtered=selected['still-sobel']['output'])


def script_inputs(matrix,row):
    """Resolve relative media against the native command's recorded cwd."""
    show=Path(row['trace']).with_name('show.js').resolve();matches=[]
    for command in matrix['commands']:
        argv=command['argv']
        if '--show' not in argv:continue
        index=argv.index('--show')
        require(index+1<len(argv),'recorded --show has no value')
        cwd=Path(command['cwd']).resolve();selected=Path(argv[index+1])
        if not selected.is_absolute():selected=cwd/selected
        if selected.resolve()==show:matches.append(command)
    require(len(matches)==1,'missing or duplicate recorded native control command')
    command=matches[0];cwd=Path(command['cwd']).resolve()
    require(command['exit']==0 and cwd==show.parent,'recorded control cwd or status differs from script location')
    argv=command['argv'];executable=Path(argv[0])
    if not executable.is_absolute():executable=cwd/executable
    require(executable.resolve()==Path(matrix['executable']['path']).resolve() and
            argv.count('--show')==1 and '--frame-stats='+row['trace'] in argv,
            'recorded native executable, script or trace differs')
    output=Path(argv[argv.index('-o')+1])
    if not output.is_absolute():output=cwd/output
    require(output.resolve()==Path(row['output']).resolve(),'recorded control output differs')
    require(set(row['media'])=={'base','overlay'},'incomplete control media identity')
    actual={}
    for name,master in row['media'].items():
        checked_file(Path(master['path']),master['sha256'])
        path=cwd/(name+'.png')
        require(file(path)['sha256']==master['sha256'],'script-local input identity changed: '+str(path))
        actual[name]=file(path)
    return actual,command


def prepare_witness(matrix_path,output,legacy_path=None,legacy_sha256=None):
    require(not output.exists(),'witness output must be new')
    matrix=json.loads(matrix_path.read_text())
    require(matrix['status']=='passed','cannot prepare a witness for an incomplete matrix')
    legacy={}
    if legacy_path is not None:
        require(legacy_sha256 is not None,'legacy witness requires an independently checked digest')
        checked_file(legacy_path,legacy_sha256);legacy=json.loads(legacy_path.read_text())
        require(legacy['candidate']['head']==matrix['candidate']['head'] and
                legacy['candidate']['dirty_sha256']==matrix['candidate']['dirty_sha256'] and
                legacy['binary']['sha256']==matrix['executable']['sha256'],
                'legacy witness candidate or binary differs from matrix')
    value=controls.source_files.binding(matrix,legacy)
    for row in matrix['cells']:
        if row['status']=='passed':script_inputs(matrix,row)
    checked_file(Path(matrix['executable']['path']),matrix['executable']['sha256'])
    output.parent.mkdir(parents=True,exist_ok=True)
    snapshots=controls.source_files.snapshot_binding(value,output.with_name(output.name+'.sources'))
    witness=dict(schema=1,kind='matrix-attribution-witness',matrix=file(matrix_path),candidate=matrix['candidate'],
      binary=matrix['executable'],source_binding=snapshots,
      review='inventory only; preparation does not establish independent acceptance',
      legacy_review=file(legacy_path) if legacy_path is not None else None)
    with output.open('x') as stream:stream.write(json.dumps(witness,indent=2)+'\n')
    return witness


def decisions(cells):
    primary={c['control']:c for c in cells if c['status']=='observed-control' and c['size']==[1920,1200]}
    def stage(control,name):
        return primary[control]['counts']['stages'][name] if control in primary else None
    return [dict(candidate='L4 Windows live single-step pacing',decision='go',
      scope='deterministic deadline oracle and integration under D4; native Windows release validation remains required',
      observed_baseline=dict(live_windows_wait_calls=None,reason='matrix is indexed Linux export; live Windows is unobserved',
        exported_wait_scopes=stage('one-still','intentional_wait')),
      modeled_baseline='three 10 ms synthetic work steps request three rounded 33 ms legacy waits at 30 Hz; signed debt 29 ms after three steps',
      independent_test='legacy_debt exact Fraction cases; L4 must add scheduler, reset, audio and shutdown regression tests',
      defer='native cadence, drift and benefit claims'),
      dict(candidate='L5 audited immutable still filter reuse',decision='go' if 'still-sobel' in primary else 'defer',
        scope='audit Sobel/invert0r and build false-hit oracle first; production reuse deferred until D6 and L5 gates pass',
        observed_baseline=dict(still_filter=stage('still-sobel','filter'),still_pack=stage('still-sobel','pack'),
          changing_filter=stage('changing-input','filter'),parameter_filter=stage('parameter-filter','filter'),
          cache_invalidations=None,invert0r_still_matrix=None),
        independent_test='independent integer Sobel pixels; existing workload-filter-boundary exact invert RGB/alpha; modeled key mutations and ineligible temporal computations',
        defer='external/stateful filters, mixed chains, unaudited providers, mutable sources and production cache eligibility'),
      dict(candidate='L6 clear-first scratch preparation',decision='go' if 'moving-paths' in primary else 'defer',
        scope='prove Windows whole-surface first-clear elision and rollback; preserve Linux precedent',
        observed_baseline=dict(raster_commands=stage('moving-paths','raster'),conversion=stage('moving-paths','conversion'),
          native_callbacks=stage('moving-paths','native_callback'),windows_copy_calls=None,windows_copy_bytes=None),
        independent_test='freej-script-vector-atomic/path and no-op baseline discriminators; Windows first-op/rollback tests remain L6 gates',
        defer='general SIMD, parallel raster, partial redraw, allocation benefit and any Windows copy-saving claim')]


def analyze(matrix_path, witness_path, witness_sha256):
    checked_file(witness_path,witness_sha256)
    witness=json.loads(witness_path.read_text())
    require(Path(witness['matrix']['path']).resolve()==matrix_path.resolve(),'witness names another matrix')
    checked_file(matrix_path,witness['matrix']['sha256'])
    matrix=json.loads(matrix_path.read_text())
    require(matrix['status']=='passed' and matrix['candidate']['head']==witness['candidate']['head'] and
            matrix['candidate']['dirty_sha256']==witness['candidate']['dirty_sha256'],'matrix candidate or status differs from witness')
    require(matrix['executable']['sha256']==witness['binary']['sha256'],'mixed executable identities')
    checked_file(Path(matrix['executable']['path']),matrix['executable']['sha256'])
    source_binding=controls.source_files.binding(matrix,witness)
    historical_sources,current_sources=controls.source_files.describe(source_binding,Path(__file__).resolve().parent.parent)
    applicability=controls.source_files.model_applicability(source_binding)
    require(matrix['filter_inventory']=='bundle-descriptor-registry','directory providers remain unverified for this attribution lane')
    for name in ['sobel','brightness']:
        provider=matrix['providers'].get(name)
        require(provider and provider['id']=='builtin:'+name and provider['provider']=='frei0r.builtin',
                'missing or mixed provider identity: '+name)
    provider_hash=controls.identity.digest(controls.identity.canonical(matrix['providers']))
    cells=[];cohorts={};seen=set();baseline={}
    for row in matrix['cells']:
        key=(row['width'],row['height'],row['control'])
        require(key not in seen,'duplicate matrix cell');seen.add(key)
        if row['status']=='unsupported':
            require(bool(row['reason']),'unsupported cell lacks reason')
            cells.append(dict(control=row['control'],size=list(key[:2]),status='unsupported',reason=row['reason']))
            continue
        require(row['status']=='passed','failed or partial matrix cell')
        actual_media,render_command=script_inputs(matrix,row)
        checked_file(Path(row['output']),row['output_sha256'])
        checked_file(Path(row['trace']),row['trace_sha256'])
        source=Path(row['trace']).with_name('show.js').read_bytes()
        trace=controls.diagnostics.validate(row['trace'])
        if row['control']=='one-still':baseline[key[:2]]=row['frame_sha256']
        require(key[:2] in baseline and row['baseline_frame_sha256']==baseline[key[:2]],'mixed or missing independent baseline')
        controls.validate(row,source,trace,row['frame_sha256'],row['decoded_bytes'],baseline[key[:2]])
        record=dict(identity=dict(input_sha256={k:v['sha256'] for k,v in row['media'].items()},
          size=list(key[:2]),cadence=[row['fps'],1],provider_sha256=provider_hash,binary_sha256=matrix['executable']['sha256'],
          quality=row['quality'],clock=trace['header']['clock'],scenario='indexed-export-correctness'),
          samples=row['samples'],warmup_required=0,warmup_completed=0,
          dropped_records=trace['summary']['dropped_samples']+trace['summary']['dropped_spans'],
          renderer=trace['header']['renderer'],software_device=None,gpu_draws=0,accelerated_claim=False)
        require(record['renderer'] in ['cpu-fallback-compiled-out','cpu-fallback-windows-profile','cpu-fallback-test'],
                'renderer unverified; cannot attribute CPU fallback from this input')
        cohorts.setdefault(key[:2],[]).append(record)
        cells.append(dict(control=row['control'],size=list(key[:2]),status='observed-control',
          quality=row['quality'],samples=row['samples'],input_identity=record['identity'],
          actual_media=actual_media,render_command=render_command,
          trace=file(Path(row['trace'])),script_sha256=row['script_sha256'],counts=count_trace(trace)))
    for group in cohorts.values():admit_cohort(group)
    require(sum(c['status']=='observed-control' for c in cells)==matrix['counts']['passed'] and
            sum(c['status']=='unsupported' for c in cells)==matrix['counts']['unsupported'],'matrix coverage counts differ')
    example=dict(source='synthetic-still',generation=0,layout=[1920,1200,7680,'BGRA'],filter='sobel',
                 provider='audited-builtin-assumption-only',chain=['sobel'],enabled=True,parameters=[])
    changing=[dict(example,generation=i) for i in range(3)]
    models=dict(legacy_pacing=legacy_debt([10_000_000]*3,30),
      constant_key=reuse_model([example]*3,True),changed_key=reuse_model(changing,True),
      ineligible_temporal=reuse_model([example]*3,False),
      statistics=dict(classification='known synthetic distribution 1..100, not host measurements',
        p50=nearest_rank(list(range(1,101)),50),p95=nearest_rank(list(range(1,101)),95),p99=nearest_rank(list(range(1,101)),99)),
      windows_copy=dict(classification='source-derived payload model only; no observed Windows copy counter',
        declared_callbacks=3,payload_bytes_per_copy=1920*1200*4,total_copy_payload_bytes=3*1920*1200*4,
        source='src/windows/drawing_js.cpp: draw calls Drawing::copy before callback; src/windows/artwork.cpp: Drawing::copy'))
    models['source_applicability']=applicability
    models['legacy_pacing']['observed_source_applicable']=applicability['pacing']
    models['windows_copy']['observed_source_applicable']=applicability['copy']
    candidate_decisions=decisions(cells)
    for index,key in [(0,'pacing'),(2,'copy')]:
        if not applicability[key]:
            candidate_decisions[index].update(decision='defer',scope='historical model source differs; review this observed implementation before reusing its assumptions')
    return dict(schema=1,kind='correctness-attribution',observed_source=matrix.get('source'),
      source_matrix=file(matrix_path),source_witness=file(witness_path),
      observed_candidate=matrix['candidate'],analyzer_candidate=controls.identity.source_identity(Path(__file__).resolve().parent.parent),
      observed_executable=matrix['executable'],original_commands=matrix['commands'],cells=cells,models=models,
      source_binding=source_binding,sources=historical_sources,current_source_status=current_sources,
      model_source=dict(revision=source_binding['revision'],basis=source_binding['basis'],
                        candidate_dirty_sha256=matrix['candidate']['dirty_sha256'],
                        classification='historical source models, not current-checkout behavior'),
      decisions=candidate_decisions,
      coverage=dict(observed_cells=matrix['counts']['passed'],unsupported_cells=matrix['counts']['unsupported'],
        intervals=sum(c['counts']['synthetic_clock']['intervals'] for c in cells if c['status']=='observed-control'),
        incomplete_intervals=sum(c['counts']['synthetic_clock']['incomplete_intervals'] for c in cells if c['status']=='observed-control'),
        clock='injected',performance_warmups=0,performance_samples=0,
        full_quality_workload='independent reference; no full-show counts collected by this matrix'),
      limitations=['Scope counts are observed operations, not paths/pixels or CPU time',
        'Inclusive scopes overlap; incomplete synthetic intervals retain unknown wall attribution',
        'No observed cache invalidations, Windows copies, scheduler debt, GPU execution, completion, CPU or RSS',
        'Models illustrate candidate tests only; they do not prove purity, a cache hit, or a scheduler/copy improvement'])


def main():
    if sys.argv[1:2]==['prepare-witness']:
        parser=argparse.ArgumentParser(description='Prepare source-bound inventory; independent review/digest is a separate step.')
        parser.add_argument('--matrix',type=Path,required=True)
        parser.add_argument('--output',type=Path,required=True)
        parser.add_argument('--legacy-witness',type=Path)
        parser.add_argument('--legacy-witness-sha256')
        args=parser.parse_args(sys.argv[2:])
        require(bool(args.legacy_witness)==bool(args.legacy_witness_sha256),'provide both legacy witness and its checked digest')
        prepare_witness(args.matrix.resolve(),args.output.resolve(),args.legacy_witness,args.legacy_witness_sha256)
        print(json.dumps(dict(witness=str(args.output.resolve()),review='independent verification required; no digest is self-approved')))
        return
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--matrix',type=Path,required=True)
    parser.add_argument('--witness',type=Path,required=True)
    parser.add_argument('--witness-sha256',required=True)
    parser.add_argument('--output',type=Path,required=True)
    parser.add_argument('--ffmpeg',type=Path,default=shutil.which('ffmpeg'))
    args=parser.parse_args();args.output.mkdir(parents=True,exist_ok=True)
    root=Path(tempfile.mkdtemp(prefix='attribution-',dir=args.output.resolve()))
    report=analyze(args.matrix.resolve(),args.witness.resolve(),args.witness_sha256)
    report['independent_sobel_pixels']=pixel_check(json.loads(args.matrix.read_text()),args.ffmpeg,root)
    report['observedAt']=datetime.datetime.now(datetime.timezone.utc).isoformat()
    (root/'report.json').write_text(json.dumps(report,indent=2)+'\n')
    (args.output/'latest.json').write_text(json.dumps(dict(path=str(root/'report.json')))+'\n')
    print(json.dumps(dict(report=str(root/'report.json'),coverage=report['coverage'])))


if __name__=='__main__':
    main()
