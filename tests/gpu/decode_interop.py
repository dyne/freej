"""Transfer doubles around a real FFmpeg timeline; this does not use hardware."""
import datetime,hashlib,json,os,subprocess,sys,tempfile
from pathlib import Path
driver,parent=map(Path,sys.argv[1:])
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
if clip:
    clip=Path(clip).resolve()
    if not clip.is_file():raise RuntimeError('explicit NV12 fixture missing')
else:
    clip=root/'nv12.mkv'
    raw=bytes((row*11+col*13+tick*17)%256 for tick in range(16) for row in range(33) for col in range(34))
    run('generate',['ffmpeg','-v','error','-f','rawvideo','-pix_fmt','nv12','-s','34x22','-r','20',
        '-colorspace','smpte170m','-color_range','tv','-i','pipe:0','-c:v','copy','-vtag','NV12',clip],raw)
for mode in ('software','staged','delayed','error','direct'):
    run(mode,[driver.resolve(),clip,root/mode,mode])
expected_pts=[0,50000,250000,0,450000,750000,100000,300000,100000,700000,0,50000]
reference=(root/'software.rgba').read_bytes()
for mode in ('software','staged','delayed'):
    if [int(v) for v in (root/(mode+'.pts')).read_text().splitlines()]!=expected_pts:
        raise RuntimeError('seeked cadence differs')
    if (root/(mode+'.rgba')).read_bytes()!=reference:raise RuntimeError('controlled staging altered software planes')
    record=json.loads((root/(mode+'.json')).read_text())
    if record['frames']!=12 or record['imported'] or record['physical_hardware']:
        raise RuntimeError('unsupported hardware/import claim')
    expected_transfers=0 if mode=='software' else json.loads((root/'staged.json').read_text())['transfers']
    if record['transfers']!=expected_transfers or record['created']!=record['released']:
        raise RuntimeError('transfer or lifetime counts')
    if mode!='software' and (record['transfers']<12 or record['staged']!=record['transfers']):
        raise RuntimeError('staging must count pre-roll frames as well as published frames')
error=json.loads((root/'error.json').read_text())
if error['transfers']!=3 or error['staged']!=2 or error['created']!=error['released']:
    raise RuntimeError('failed transfer/lifetime accounting')
(root/'verified.json').write_text(json.dumps(dict(clip=str(clip),clip_sha256=hashlib.sha256(clip.read_bytes()).hexdigest(),
    frames=12,software_sha256=hashlib.sha256(reference).hexdigest(),staged_exact=True,delayed_exact=True,
    physical_hardware=False,qualification='real software demux/decode/seek; controlled hardware-format and transfer doubles',
    import_reason='sdl-gpu-public-import-unavailable'),indent=2)+'\n')
print('PASS controlled staging: 12 exact cadence frames, delayed AVFrame release after stop, transfer failure, direct denial; '+str(root))
