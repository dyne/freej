"""Real NV12 software timeline at plane-only resource boundaries; tiny retained traces."""
import datetime,hashlib,json,os,subprocess,sys,tempfile
from pathlib import Path
driver,parent=map(Path,sys.argv[1:]);parent.mkdir(parents=True,exist_ok=True)
root=Path(tempfile.mkdtemp(prefix='admission-',dir=parent));records=[]
def run(name,argv):
    start=datetime.datetime.now(datetime.timezone.utc).isoformat()
    result=subprocess.run(list(map(str,argv)),cwd=root,capture_output=True,timeout=60)
    log=result.stdout+result.stderr;(root/(name+'.log')).write_bytes(log)
    records.append(dict(name=name,argv=list(map(str,argv)),cwd=str(root),observedAt=start,
        completedAt=datetime.datetime.now(datetime.timezone.utc).isoformat(),exit=result.returncode,
        sha256=hashlib.sha256(log).hexdigest()))
    (root/'commands.json').write_text(json.dumps(records,indent=2)+'\n')
    if result.returncode:raise RuntimeError((name,result.returncode,str(root)))
    return result.stdout
fixtures=[]
for name,width,height,reason in [('budget',4096,3072,'nv12-byte-budget-fallback'),
        ('wide',9000,2,'nv12-extent-fallback'),('tall',2,9000,'nv12-extent-fallback'),
        ('packed',34,6000,'nv12-packed-extent-fallback')]:
    clip=root/(name+'.mkv')
    try:
        run(name+'-generate',['ffmpeg','-v','error','-f','lavfi','-i',
            f'color=c=gray:size={width}x{height}:rate=1,format=nv12','-frames:v','1',
            '-vcodec','rawvideo','-threads','1','-fflags','+bitexact','-flags:v','+bitexact',clip])
        fixtures.append(dict(name=name,width=width,height=height,sha256=hashlib.sha256(clip.read_bytes()).hexdigest(),
            bytes=clip.stat().st_size,retained=False,reason='large generated input removed after use; exact recipe/identity retained'))
        (root/'fixtures.json').write_text(json.dumps(fixtures,indent=2)+'\n')
        text=run(name+'-decode',[driver.resolve(),clip,width,height,reason])
        lines=text.splitlines()
        if sum(line.startswith(b'exact mode=') for line in lines)!=8 or sum(line.startswith(b'rejected ') for line in lines)!=7:
            raise RuntimeError('missing admission controls')
    finally:clip.unlink(missing_ok=True)
print('PASS 4 real NV12 boundaries,32 exact frames/PTS/seek/drain incl negative rows,28 malformed controls; '+str(root))
