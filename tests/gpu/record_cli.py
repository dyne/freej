"""Production CLI fixture: software codec is compiled into this test binary only."""
import json,os,struct,subprocess,sys,tempfile,wave
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
from native_profile_services import x11
fixture,production=map(lambda x:Path(x).resolve(),sys.argv[1:3])
root=Path(tempfile.mkdtemp(prefix='run-',dir=sys.argv[3]))
env=dict(os.environ,SDL_VIDEODRIVER='x11',SDL_AUDIODRIVER='dummy',HOME=str(root))
if env.get('FREEJ_GPU_TEST_ICD'):
    env.update(VK_DRIVER_FILES=env['FREEJ_GPU_TEST_ICD'],VK_ICD_FILENAMES=env['FREEJ_GPU_TEST_ICD'])
script=root/'show.js'
script.write_text('''echo("RECORD_SETUP");
set_clear_all();set_show_soundtrack("cue.wav");
const raster=new GeometryLayer(64,48);add_layer(raster);raster.set_blit("SDL");
let last=-1;
on_show_frame(()=>{const n=show_time().frame;if(n!==++last)throw Error("replayed frame");
raster.start();raster.draw(g=>g.clear([0xff0000ff,0x00ff00ff,0x0000ffff,0xffffffff][n%4]));});
''')
samples=[n%4096-2048 for n in range(44100)]
with wave.open(str(root/'cue.wav'),'wb') as f:
    f.setparams((1,2,44100,0,'NONE','not compressed'));f.writeframes(struct.pack('<44100h',*samples))
output=root/'record.mkv';records=[]
def run(label,args,ok=True,extra=None):
    r=subprocess.run(list(map(str,args)),cwd=root,env=dict(env,**(extra or {})),capture_output=True,timeout=20)
    (root/(label+'.log')).write_bytes(r.stdout+r.stderr)
    records.append(dict(label=label,argv=list(map(str,args)),exit=r.returncode))
    (root/'commands.json').write_text(json.dumps(records,indent=2))
    if ok is not None and (r.returncode==0)!=ok:raise RuntimeError((label,r.returncode,r.stderr.decode()[-1500:]))
    return r
flags=['--gpu','vulkan','-s','64x48','-f','29'];frame_bytes=64*48*3
record=['--record-vaapi',output,'--record-frames','17','-j',script]
with x11(root,env) as display:
    env['DISPLAY']=display
    result=run('positive',[fixture,*flags,*record])
    if b'encoder=ffv1 transfer=software-test' not in result.stderr or b'frames=17 audio_samples=25852' not in result.stderr:
        raise RuntimeError('fixture misreports codec or clock')
    probe=json.loads(run('probe',['ffprobe','-v','error','-show_packets','-show_streams','-of','json',output]).stdout)
    pictures=[p for p in probe['packets'] if p['codec_type']=='video']
    if len(pictures)!=17:raise RuntimeError('GPU recording omitted frames')
    for n,p in enumerate(pictures):
        if abs(float(p['pts_time'])-n/29)>0.000501:raise RuntimeError('GPU recording timestamp')
    pcm=run('pcm',['ffmpeg','-v','error','-i',output,'-map','0:a','-f','f32le','-']).stdout
    if pcm!=b''.join(struct.pack('<f',s/32768) for s in samples[:25852]):raise RuntimeError('GPU recording PCM sync')
    rgb=run('pixels',['ffmpeg','-v','error','-i',output,'-map','0:v','-pix_fmt','rgb24','-f','rawvideo','-']).stdout
    colors=[(255,0,0),(0,255,0),(0,0,255),(255,255,255)]
    if len(rgb)!=17*frame_bytes:raise RuntimeError('GPU recording decoded extent')
    for n in range(17):
        if max(abs(v-colors[n%4][i%3]) for i,v in enumerate(rgb[n*frame_bytes:(n+1)*frame_bytes]))>1:raise RuntimeError('GPU recording colors')
    failures=[['--record-vaapi='],['--record-device='],['--record-frames','1'],
              ['--record-vaapi',output],['--record-vaapi',output,'--record-frames','1','-j',root/'missing.js'],
              ['--record-vaapi',output,'--record-frames','1',root/'missing.png']]
    failures.extend([*record,*args] for args in [['-s','16x16foo'],['-f','oops'],['-p',root/'missing.pde'],['-j',script]])
    diagnostics=['must not be empty','must not be empty','recording requires','recording requires',
                 'script could not be opened','existing local file','recording size','recording fps','processing scripts','duplicate scripts']
    for n,args in enumerate(failures):
        output.write_bytes(b'preserved');failed=run('invalid-'+str(n),[fixture,*flags,*args],False)
        if diagnostics[n].encode() not in failed.stderr:raise RuntimeError(('unexpected invalid failure',n))
        if output.read_bytes()!=b'preserved':raise RuntimeError('invalid request replaced output')
    for n,body in enumerate(['throw Error("bad setup");','cafudda(0);',script.read_text().replace('raster.start();','if(n===6)throw Error("mid frame");raster.start();')]):
        bad=root/('bad-'+str(n)+'.js');bad.write_text(body);output.write_bytes(b'preserved')
        run('script-'+str(n),[fixture,*flags,'--record-vaapi',output,'--record-frames','17','-j',bad],False)
        if output.read_bytes()!=b'preserved' or list(root.glob('.*.freej-*')):raise RuntimeError('bad script publication')
    for fault in ['sigterm-close','sigint-close','sigterm-fsync','sigint-fsync']:
        output.write_bytes(b'preserved');failed=run(fault,[fixture,*flags,*record],False,{'FREEJ_RECORDING_TEST_FAULT':fault})
        if failed.returncode!=130:raise RuntimeError(('signal did not unwind normally',fault,failed.returncode))
        if output.read_bytes()!=b'preserved' or list(root.glob('.*.freej-*')):raise RuntimeError('signal publication')
    output.write_bytes(b'preserved')
    result=run('unavailable',[production,*flags,'--record-device','/freej-no-such-vaapi-device',*record],False)
    if b'RECORD_SETUP' in result.stdout+result.stderr or output.read_bytes()!=b'preserved':raise RuntimeError('unsupported hardware executed show')
    requested_device=env.get('FREEJ_GPU_RECORD_DEVICE')
    devices=[Path(requested_device)] if requested_device else list(Path('/dev/dri').glob('renderD*'))
    (root/'hardware.json').write_text(json.dumps(dict(devices=list(map(str,devices)),qualified=False,
        reason='no physical render node' if not devices else 'conditional real encode follows')))
    if devices:
        result=run('real-hardware',[production,*flags,'--record-device',devices[0],*record],None)
        qualified=result.returncode==0
        if not qualified:
            if requested_device or b'preflight:' not in result.stderr or output.read_bytes()!=b'preserved':raise RuntimeError('designated hardware check failed or device failed after preflight')
        else:
            real=json.loads(run('real-probe',['ffprobe','-v','error','-show_packets','-show_streams','-of','json',output]).stdout)
            frames=[p for p in real['packets'] if p['codec_type']=='video']
            if not any(s.get('codec_name')=='h264' for s in real['streams']) or len(frames)!=17:raise RuntimeError('real hardware frame count')
            for n,p in enumerate(sorted(frames,key=lambda p:float(p['pts_time']))):
                if abs(float(p['pts_time'])-n/29)>0.000501:raise RuntimeError('real hardware timestamps')
            real_pcm=run('real-pcm',['ffmpeg','-v','error','-i',output,'-map','0:a','-f','f32le','-']).stdout
            if real_pcm!=pcm:raise RuntimeError('real hardware PCM/sync')
            real_rgb=run('real-pixels',['ffmpeg','-v','error','-i',output,'-map','0:v','-pix_fmt','rgb24','-f','rawvideo','-']).stdout
            if len(real_rgb)!=17*frame_bytes:raise RuntimeError('real hardware decoded extent')
            maximum=max(abs(v-colors[n%4][i%3]) for n in range(17) for i,v in enumerate(real_rgb[n*frame_bytes:(n+1)*frame_bytes]))
            if maximum>8:raise RuntimeError(('real hardware lossy color bound',maximum))
        (root/'hardware.json').write_text(json.dumps(dict(devices=list(map(str,devices)),qualified=qualified,
            reason='independent17-frame H264/PCM/color/flush verification' if qualified else result.stderr.decode()[-1500:])))
print('recording CLI:17 GPU frames, exact PCM/colors, startup/cancel faults and explicit capability boundary PASS',root)
