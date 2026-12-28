"""Independent stage controls, indexed exports and injected diagnostic clocks.

These short native-size controls are never the full Plan B workload. No host
timings are recorded or compared. Original commands, traces and media remain
in the caller's evidence directory, including failed attempts.
"""
import argparse
import datetime
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import zlib


def load(name, filename):
    spec = importlib.util.spec_from_file_location(name, Path(__file__).with_name(filename))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


identity = load('control_identity', 'reference-workload.py')
frames = load('control_frames', 'reference-frames.py')
diagnostics = load('control_diagnostics', 'frame-diagnostics.py')
source_files = load('control_source_files', 'workload-sources.py')
SIZES = [(1280,720), (1920,1080), (1920,1200), (2560,1440), (3840,2160)]
CONTROLS = ['one-still', 'two-stills', 'scaling', 'still-sobel', 'changing-input',
            'parameter-filter', 'moving-paths', 'tiny-strokes', 'gradients',
            'translucent-overlap', 'glow', 'blur']
FILTER_REQUIREMENTS = {'still-sobel': 'sobel', 'changing-input': 'sobel', 'parameter-filter': 'brightness'}
FILTERED = set(FILTER_REQUIREMENTS)
VECTOR = set(CONTROLS) - {'one-still', 'two-stills', 'scaling', 'still-sobel', 'parameter-filter'}
CHANGING = {'changing-input', 'parameter-filter', 'moving-paths'}


def require(condition, message):
    if not condition:
        raise ValueError(message)


def registered_filters(capabilities):
    inventory = capabilities.get('frei0r_inventory', {})
    if inventory.get('membership') == 'descriptor registry':
        # These canonical names have a verified mapping only in the bundled
        # descriptor inventory. Directory plugin IDs are build hashes, and a
        # display name alone cannot establish their implementation identity.
        wanted = {p['canonical_id']: p for p in inventory.get('plugins', [])
                  if p.get('canonical_id') in {'sobel', 'brightness'} and p.get('registered') and
                  p.get('provider_id') == 'frei0r.builtin'}
        return wanted, 'bundle-descriptor-registry'
    if inventory.get('membership') == 'no embedded bundle' or any(
            p.get('provider_id') == 'frei0r.directory' for p in capabilities.get('effects', [])):
        return {}, 'unverified-directory-providers'
    return {}, 'unverified-filter-inventory'


def cell(control, width, height, cairo=True, filters=None, inventory='bundle-descriptor-registry'):
    require(control in CONTROLS, 'unknown control')
    require(width > 0 and height > 0, 'invalid canvas')
    available = {'sobel', 'brightness'} if filters is None else set(filters)
    required = FILTER_REQUIREMENTS.get(control)
    reasons = []
    if control in FILTERED and (min(width,height) < 8 or max(width,height) > 2048 or width%8 or height%8):
        reasons.append('filter boundary requires multiples of eight in [8,2048]; no reduced substitute')
    if control in VECTOR and not cairo:
        reasons.append('Cairo VectorLayer unavailable')
    if required and required not in available:
        if inventory == 'bundle-descriptor-registry':
            reasons.append(required + ' absent from registered bundled descriptor inventory')
        else:
            reasons.append(required + ' identity unverified by this runner: ' + inventory)
    return dict(control=control, width=width, height=height, quality='isolated-control',
                fps=30, samples=3, clock='indexed', diagnostics_clock='injected',
                required_filter=required, filter_inventory=inventory,
                status='unsupported' if reasons else 'pending', reason='; '.join(reasons) or None,
                scope='separate-unfiltered-high-resolution' if max(width,height)>2048 else 'stage-control')


def script(row, sobel='sobel', brightness='brightness'):
    source = Path(__file__).with_name('workload-controls') / (row['control']+'.js')
    header = ('const W='+str(row['width'])+', H='+str(row['height'])+', samples=3;\n'
              'const sobelId='+json.dumps(sobel)+', brightnessId='+json.dumps(brightness)+';\n')
    return header.encode()+source.read_bytes()


def validate(row, source, trace, hashes, decoded_bytes, baseline_hashes):
    require(row['quality']=='isolated-control', 'a stage control cannot claim full fidelity')
    require(row['clock']=='indexed' and row['fps']==30 and row['samples']==3, 'control cadence changed')
    require(row['script_sha256']==identity.digest(source), 'control script identity changed')
    require(trace['header']['clock']=='injected', 'host timing is not control evidence')
    require(trace['summary']['status']==0 and trace['summary']['dropped_samples']==0 and
            trace['summary']['dropped_spans']==0, 'failed or dropped diagnostic records')
    require(len(hashes)==3 and decoded_bytes==row['width']*row['height']*4*3, 'native sample layout changed')
    require(len(baseline_hashes)==3 and len(set(baseline_hashes))==1, 'independent still baseline required')
    # Three run(0) returns seal three intervals; teardown adds one terminal
    # tail. Asynchronous writer spans need not share a return-interval ID with
    # the picture they encode. Reconcile inventory and bytes, never invent a
    # per-picture writer association or complete wall-time attribution.
    observed = trace['frames']
    summary = trace['summary']
    require(len(observed)==4 and [f['id'] for f in observed]==list(range(4)) and
            summary['retained_samples']==4 and summary['observed_samples']==4,
            'three sample returns require four diagnostic intervals including terminal tail')
    require([f['setup'] for f in observed]==[True,False,False,False] and
            [f['terminal'] for f in observed]==[False,False,False,True] and
            summary['termination']=='return', 'setup or terminal tail inventory changed')
    require(summary['incomplete_samples']==sum(not f['complete'] for f in observed),
            'incomplete interval inventory changed')
    writers=[s for s in trace['spans'] if s['stage']=='writer']
    require(len(writers)==3 and all(s['end_ns'] is not None and s['end_frame'] is not None and
            s['counts']['bytes']==row['width']*row['height']*4 and not s['counts']['overflow']
            for s in writers), 'three decoded samples require three complete native-size writer operations')
    stages={span['stage'] for span in trace['spans']}
    expected={'writer','blend'}
    if row['control'] in FILTERED:
        expected|={'filter','pack'}
    if row['control'] in VECTOR:
        expected|={'raster','conversion'}
    if row['control']=='scaling':
        expected.add('scale')
    if row['control']=='gradients':
        expected.add('gradient')
    require(expected<=stages, 'control did not exercise expected stages: '+str(sorted(expected-stages)))
    if row['control'] in CHANGING:
        require(len(set(hashes))==3, 'changing control did not change each sample')
    else:
        require(len(set(hashes))==1, 'static control changed pixels')
    # The middle brightness value is deliberately neutral. All other effects
    # and samples must visibly differ from the independently checked still.
    expected_changes = [False]*3 if row['control']=='one-still' else (
        [True,False,True] if row['control']=='parameter-filter' else [True]*3)
    require([actual!=base for actual,base in zip(hashes,baseline_hashes)]==expected_changes,
            'control visibility differs from still baseline; no-op substitution or neutral sample changed')
    return sorted(stages)


def png(path, width, height, overlay=False):
    def chunk(kind, data):
        return struct.pack('>I',len(data))+kind+data+struct.pack('>I',zlib.crc32(kind+data))
    # Opaque asymmetric channels and both axes; no supplied desktop or project.
    tiles=[bytes((192,48,96,255) if overlay else (32,80,144,255))*16,
           bytes((48,160,64,255) if overlay else (224,112,40,255))*16]
    rows=[]
    for y in range(height):
        tile=tiles[(y//16)%2]+tiles[1-(y//16)%2]
        rows.append(b'\0'+(tile*((width+31)//32))[:width*4])
    path.write_bytes(b'\x89PNG\r\n\x1a\n'+chunk(b'IHDR',struct.pack('>IIBBBBB',width,height,8,6,0,0,0))+
                     chunk(b'IDAT',zlib.compress(b''.join(rows),6))+chunk(b'IEND',b''))


def run(args):
    root = Path(tempfile.mkdtemp(prefix='matrix-',dir=args.evidence.resolve()))
    report = dict(schema=1, status='running', source='local', evidence=str(root),
                  candidate=identity.source_identity(Path(__file__).resolve().parent.parent),
                  executable=identity.file_identity(args.freej),
                  ffmpeg=identity.file_identity(args.ffmpeg), ffprobe=identity.file_identity(args.ffprobe),
                  full_workload='independent; never imported, generated or modified by controls',
                  limitations=['Linux host correctness only','no timing or speed inference',
                               'three indexed samples per cell; not a full show or hardware qualification'],
                  commands=[], cells=[])
    report['source_provenance']=source_files.capture(Path(report['candidate']['path']),root/'sources',
                                                    report['candidate']['head'])
    def save():
        (root/'report.json').write_text(json.dumps(report,indent=2)+'\n')
        (args.evidence/'latest.json').write_text(json.dumps(dict(path=str(root/'report.json')))+'\n')
    env={**os.environ,'SDL_VIDEODRIVER':'dummy','SDL_AUDIODRIVER':'dummy','FREEJ_TEST_STATS_CLOCK':'step'}
    def command(argv, cwd, prefix):
        observed=datetime.datetime.now(datetime.timezone.utc).isoformat()
        result=subprocess.run([str(x) for x in argv],cwd=cwd,env=env,capture_output=True,timeout=120)
        (root/(prefix+'.stdout')).write_bytes(result.stdout)
        (root/(prefix+'.stderr')).write_bytes(result.stderr)
        report['commands'].append(dict(argv=[str(x) for x in argv],cwd=str(cwd),exit=result.returncode,
          observed_at=observed,stdout=prefix+'.stdout',stderr=prefix+'.stderr'))
        save()
        require(result.returncode==0,'command failed: '+prefix+'; see retained stderr')
        return result.stdout
    save()
    try:
        capabilities=json.loads(command([args.freej,'edit','capabilities','--json'],root,'capabilities'))
        wanted, inventory=registered_filters(capabilities)
        report['filter_inventory']=inventory
        report['providers']={key:dict(id=p['id'],provider=p['provider_id'],evaluation=p['evaluation']) for key,p in wanted.items()}
        # Linux's JS catalog uses canonical IDs, Windows uses provider prefixes.
        ids={key: p['id'] if args.platform=='Windows' else key for key,p in wanted.items()}
        for width,height in SIZES:
            media=root/(str(width)+'x'+str(height)); media.mkdir()
            for name in ['base','overlay']:
                png(media/(name+'.png'),width,height,name=='overlay')
            media_identity={name:identity.file_identity(media/(name+'.png')) for name in ['base','overlay']}
            baseline_hashes=None
            for control in CONTROLS:
                row=cell(control,width,height,args.cairo=='1',set(wanted),inventory)
                report['cells'].append(row); save()
                if row['status']=='unsupported':
                    continue
                directory=media/control; directory.mkdir()
                # Local relative paths in each independent JS fixture.
                for name in ['base','overlay']:
                    shutil.copyfile(media/(name+'.png'),directory/(name+'.png'))
                source=script(row,ids.get('sobel','sobel'),ids.get('brightness','brightness'))
                show=directory/'show.js'; show.write_bytes(source)
                row.update(script_sha256=identity.digest(source), media=media_identity,
                           output=str(directory/'output.mkv'),trace=str(directory/'stats.jsonl'))
                label=str(width)+'x'+str(height)+'-'+control
                command([args.freej,'--frame-stats='+row['trace'],'edit','render','--show',show,
                         '--size',width,height,'--fps','30','--duration','1/10','-o',row['output'],'--json'],directory,label)
                info=frames.probe(Path(row['output']),args.ffprobe,directory/'probe.json')
                row['probe']=frames.validate_probe(info,width,height,30,frames.Fraction(1,10))
                hashes=[]; decoded_bytes=0; nonblank=False
                with frames.decoded(Path(row['output']),args.ffmpeg,directory/'decode.stderr') as process:
                    for index in range(3):
                        frame=frames.read_frame(process,width*height*4)
                        hashes.append(identity.digest(frame)); decoded_bytes+=len(frame)
                        nonblank |= any(frame[x:x+3]!=b'\0\0\0' for x in range(0,len(frame),4))
                        if control=='one-still':
                            # Direct immutable input, checked independently of FreeJ.
                            first=bytes((32,80,144,255))*16+bytes((224,112,40,255))*16
                            second=first[64:]+first[:64]
                            expected=b''.join(((first if (y//16)%2==0 else second)*((width+31)//32))[:width*4]
                                              for y in range(height))
                            require(frame==expected,'one-still differs from independent source pixels')
                require(nonblank,'blank control output')
                trace=diagnostics.validate(row['trace'])
                if control=='one-still':
                    baseline_hashes=hashes
                row.update(stages=validate(row,source,trace,hashes,decoded_bytes,baseline_hashes),frame_sha256=hashes,
                           decoded_bytes=decoded_bytes,status='passed',frame_records=len(trace['frames']),
                           baseline_frame_sha256=baseline_hashes,
                           writer_operations=sum(s['stage']=='writer' for s in trace['spans']),
                           incomplete_intervals=trace['summary']['incomplete_samples'],
                           wall_attribution='incomplete' if trace['summary']['incomplete_samples'] else 'complete synthetic intervals only',
                           async_writer_source_frame=None,
                           trace_sha256=frames.file_hash(row['trace']),output_sha256=frames.file_hash(row['output']))
                save()
        report['counts']={state:sum(row['status']==state for row in report['cells'])
                          for state in ['passed','unsupported','failed','pending']}
        require(report['counts']['passed']>0 and report['counts']['pending']==0,'matrix did not execute')
        report['interval_coverage']=dict(observed=sum(r.get('frame_records',0) for r in report['cells']),
          incomplete=sum(r.get('incomplete_intervals',0) for r in report['cells']),
          classification='incomplete intervals are unknown wall attribution, not dropped records',
          async_writer_source_frame=None)
        report['status']='passed'; save()
        print(json.dumps(dict(report=str(root/'report.json'),counts=report['counts'])))
    except Exception as error:
        for row in report['cells']:
            if row['status']=='pending':
                row['status']='failed'
        report.update(status='failed',failure=type(error).__name__+': '+str(error)); save()
        raise


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--freej',type=Path,required=True)
    parser.add_argument('--ffmpeg',type=Path,default=os.environ.get('FREEJ_WORKLOAD_FFMPEG') or shutil.which('ffmpeg'))
    parser.add_argument('--ffprobe',type=Path,default=os.environ.get('FREEJ_WORKLOAD_FFPROBE') or shutil.which('ffprobe'))
    parser.add_argument('--cairo',choices=['0','1'],required=True)
    parser.add_argument('--platform',required=True)
    parser.add_argument('--evidence',type=Path,default=Path(os.environ.get('FREEJ_WORKLOAD_EVIDENCE','workload-evidence')))
    options=parser.parse_args()
    for tool in ['freej','ffmpeg','ffprobe']:
        value=getattr(options,tool)
        if value is None or not value.is_file():
            parser.error('required executable unavailable: '+tool)
        setattr(options,tool,value.resolve())
    options.evidence.mkdir(parents=True,exist_ok=True)
    run(options)
