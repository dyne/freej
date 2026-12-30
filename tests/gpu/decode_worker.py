"""Actual live NV12 worker, seek, fault recovery and CPU-access integration."""
import datetime,hashlib,json,os,shutil,subprocess,sys,tempfile
from pathlib import Path
sys.dont_write_bytecode=True
sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
from native_profile_services import x11
driver,parent=map(Path,sys.argv[1:])
parent.mkdir(parents=True,exist_ok=True)
root=Path(tempfile.mkdtemp(prefix='nv12-',dir=parent))
env=dict(os.environ,SDL_VIDEODRIVER='x11',SDL_AUDIODRIVER='dummy',MESA_SHADER_CACHE_DISABLE='true',
         FREEJ_MOVIE_DECODE='vaapi',FREEJ_MOVIE_DEVICE='/freej-missing-vaapi-device')
if not shutil.which('Xvfb'):
    if env.get('FREEJ_GPU_TEST_ICD'):raise RuntimeError('forced NV12 worker verification requires Xvfb')
    sys.exit(77)
if env.get('FREEJ_GPU_TEST_ICD'):
    icd=Path(env['FREEJ_GPU_TEST_ICD'])
    if not icd.is_file():raise RuntimeError('explicit Vulkan ICD missing')
    env.update(VK_DRIVER_FILES=str(icd),VK_ICD_FILENAMES=str(icd))
records=[]
def run(name,argv,extra={},data=None):
    start=datetime.datetime.now(datetime.timezone.utc).isoformat()
    result=subprocess.run(list(map(str,argv)),cwd=root,env=dict(env,**extra),input=data,capture_output=True,timeout=60)
    log=result.stdout+result.stderr;(root/(name+'.log')).write_bytes(log)
    records.append(dict(name=name,argv=list(map(str,argv)),cwd=str(root),observedAt=start,
        completedAt=datetime.datetime.now(datetime.timezone.utc).isoformat(),exit=result.returncode,sha256=hashlib.sha256(log).hexdigest(),
        input_sha256=hashlib.sha256(data).hexdigest() if data else None))
    (root/'commands.json').write_text(json.dumps(records,indent=2)+'\n')
    if result.returncode:raise RuntimeError((name,result.returncode,str(root)))
    return result.stdout
def planes(tick):
    y=bytes((x*255//33+y*7+tick*13)%256 for y in range(22) for x in range(34))
    uv=bytes(n for y in range(11) for x in range(17) for n in ((x*13+y*11+tick*17)%256,(255-x*11+y*19+tick*7)%256))
    return y+uv
def oracle(raw,matrix,full):
    kr,kb=(.2126,.0722) if matrix=='709' else (.299,.114)
    out=bytearray()
    for row in range(22):
        for col in range(34):
            luma=raw[row*34+col];offset=34*22+(row//2)*34+(col//2)*2
            u,v=raw[offset]-128,raw[offset+1]-128
            if not full:luma=(luma-16)*255/219;u*=255/224;v*=255/224
            values=(luma+2*(1-kr)*v,luma-2*kb*(1-kb)/(1-kr-kb)*u-2*kr*(1-kr)/(1-kr-kb)*v,luma+2*(1-kb)*u,255)
            out.extend(max(0,min(255,int(n+.5))) for n in values)
    return bytes(out)
source=b''.join(planes(t) for t in range(16))
comparisons=[]
with x11(root,env,screen='800x600x24') as display:
    for matrix in ('601','709'):
        for full in (False,True):
            name=matrix+('-pc' if full else '-tv');clip=root/(name+'.mkv')
            run(name+'-generate',['ffmpeg','-v','error','-f','rawvideo','-pix_fmt','nv12','-s','34x22','-r','20',
                '-colorspace','bt709' if matrix=='709' else 'smpte170m','-color_range','pc' if full else 'tv',
                '-i','pipe:0','-frames:v','16','-c:v','copy','-vtag','NV12',clip],data=source)
            raw=root/(name+'.nv12')
            run(name+'-roundtrip',['ffmpeg','-v','error','-i',clip,'-map','0:v:0','-c:v','copy','-f','rawvideo',raw])
            if raw.read_bytes()!=source:raise RuntimeError('NV12 fixture encoding altered source bytes')
            held=run(name+'-held',[driver.resolve(),root/(name+'-held.rgba'),clip,'decode-held'],dict(DISPLAY=display))
            if held.count(b'NV12 residency held uploads=0 bytes=0 hits=1')!=2:
                raise RuntimeError('held residency did not execute both cache hits')
            expected=[oracle(planes(t),matrix,full) for t in (0,1,5,0,9,15,2,6,2,14,0,1)]
            for mode in ('decode-capture','decode-display','decode-pressure','decode-loss','decode-expose','decode-filter'):
                target=root/(name+'-'+mode+'.rgba')
                text=run(name+'-'+mode,[driver.resolve(),target,clip,mode],dict(DISPLAY=display))
                if text.count(b'NV12 tick ')!=12:raise RuntimeError('missing seeked worker observations')
                actual=target.read_bytes()
                if mode=='decode-display':
                    if actual:raise RuntimeError('display-only readback')
                    continue
                if len(actual)!=12*34*22*4:raise RuntimeError('missing NV12 frame')
                if mode=='decode-filter':continue
                reference=b''.join(expected);delta=[abs(a-b) for a,b in zip(actual,reference)]
                maximum=max(delta);over=sum(d>1 for d in delta)
                comparisons.append(dict(case=name+'-'+mode,frames=12,maximum=maximum,over=over,
                    actual=hashlib.sha256(actual).hexdigest(),reference=hashlib.sha256(reference).hexdigest()))
                if over:raise RuntimeError(('NV12 reference mismatch',name,mode,maximum,over))
(root/'comparisons.json').write_text(json.dumps(comparisons,indent=2)+'\n')
print('PASS live NV12: 24 seek runs, 288 seeked worker frames, 192 scalar comparisons, 4 residency runs with 8 cache hits; display-only no downloads; '+str(root))
