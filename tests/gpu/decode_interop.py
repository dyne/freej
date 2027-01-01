"""Transfer doubles around a real FFmpeg timeline; this does not use hardware."""
import datetime,hashlib,json,os,re,subprocess,sys,tempfile
from pathlib import Path
driver,parent=map(Path,sys.argv[1:3])
case=sys.argv[3] if len(sys.argv)>3 else 'interop'
parent.mkdir(parents=True,exist_ok=True)
root=Path(tempfile.mkdtemp(prefix='staging-',dir=parent))
records=[]
def run(name,argv,data=None):
    start=datetime.datetime.now(datetime.timezone.utc).isoformat()
    result=subprocess.run(list(map(str,argv)),cwd=root,input=data,capture_output=True,timeout=30)
    log=result.stdout+result.stderr;(root/(name+'.log')).write_bytes(log)
    records.append(dict(name=name,argv=list(map(str,argv)),cwd=str(root),observedAt=start,
        completedAt=datetime.datetime.now(datetime.timezone.utc).isoformat(),exit=result.returncode,
        sha256=hashlib.sha256(log).hexdigest(),input_sha256=hashlib.sha256(data).hexdigest() if data else None))
    (root/'commands.json').write_text(json.dumps(records,indent=2)+'\n')
    if result.returncode:raise RuntimeError((name,result.returncode,str(root)))
clip=os.environ.get('FREEJ_GPU_DECODE_CLIP')
generated=not clip
if clip:
    clip=Path(clip).resolve()
    if not clip.is_file():raise RuntimeError('explicit NV12 fixture missing')
else:
    clip=root/'nv12.mkv'
    raw=bytes((row*11+col*13+tick*17)%256 for tick in range(16) for row in range(33) for col in range(34))
    run('generate',['ffmpeg','-v','error','-f','rawvideo','-pix_fmt','nv12','-s','34x22','-r','20',
        '-colorspace','smpte170m','-color_range','tv','-i','pipe:0','-c:v','copy','-vtag','NV12',clip],raw)
cases={'interop':('software','staged','direct'),
       'delayed':('software','delayed'),
       'midstream':('error','receive-error')}
for mode in cases[case]:
    run(mode,[driver.resolve(),clip,root/mode,mode])
transfer_trace={}
for mode in cases[case]:
    lines=(root/(mode+'.log')).read_text().splitlines()
    calls=[re.fullmatch(r'controlled-transfer (\d+) source_pts=(-?\d+)', line)
           for line in lines if line.startswith('controlled-transfer ')]
    if not all(calls) or [int(call[1]) for call in calls]!=list(range(1,len(calls)+1)):
        raise RuntimeError(('invalid transfer trace',mode))
    transfer_trace[mode]=[int(call[2]) for call in calls]
if transfer_trace.get('direct') or transfer_trace.get('software'):
    raise RuntimeError('denied or software path attempted hardware staging')
(root/'transfer-trace.json').write_text(json.dumps(transfer_trace,indent=2)+'\n')
if case=='midstream':
    for mode,calls in (('error',3),('receive-error',2)):
        record=json.loads((root/(mode+'.json')).read_text())
        if (record['frames'],record['transfers'],record['staged'])!=(2,calls,2) or \
                len(transfer_trace[mode])!=calls or record['created']!=record['released']:
            raise RuntimeError('failed decode/lifetime accounting')
        if (root/(mode+'.pts')).read_text().splitlines()!=['0','50000']:
            raise RuntimeError('midstream error changed emitted timestamps')
    print('PASS midstream receive and transfer errors after two published frames; '+str(root))
    sys.exit(0)
expected_pts=[0,50000,250000,0,450000,750000,100000,300000,100000,700000,0,50000]
reference=(root/'software.rgba').read_bytes()
for mode in filter(lambda mode:mode!='direct',cases[case]):
    if [int(v) for v in (root/(mode+'.pts')).read_text().splitlines()]!=expected_pts:
        raise RuntimeError('seeked cadence differs')
    if (root/(mode+'.rgba')).read_bytes()!=reference:raise RuntimeError('controlled staging altered software planes')
    record=json.loads((root/(mode+'.json')).read_text())
    if record['frames']!=12 or record['imported'] or record['physical_hardware']:
        raise RuntimeError('unsupported hardware/import claim')
    if (mode=='software' and record['transfers']) or record['created']!=record['released']:
        raise RuntimeError('transfer or lifetime counts')
    traced=len(transfer_trace[mode])
    if record['transfers']!=traced or record['staged']!=traced:
        raise RuntimeError(('staging count differs from transfer calls',mode,record,traced))
    if mode!='software' and (traced<12 or (generated and traced!=15)):
        raise RuntimeError('staging must count pre-roll frames as well as published frames')
(root/'verified.json').write_text(json.dumps(dict(clip=str(clip),clip_sha256=hashlib.sha256(clip.read_bytes()).hexdigest(),
    frames=12,software_sha256=hashlib.sha256(reference).hexdigest(),case=case,
    physical_hardware=False,qualification='real software demux/decode/seek; controlled hardware-format and transfer doubles',
    import_reason='sdl-gpu-public-import-unavailable'),indent=2)+'\n')
print('PASS '+case+': 12 exact cadence frames and AVFrame lifetime checks; '+str(root))
