"""Real production mux path, independent decode, publication and driver errors."""
import json,os,struct,subprocess,sys,tempfile
from pathlib import Path
driver=Path(sys.argv[1]).resolve()
root=Path(tempfile.mkdtemp(prefix='run-',dir=sys.argv[2]))
records=[]
def run(label,args,ok=True):
    r=subprocess.run(list(map(str,args)),capture_output=True,timeout=25)
    (root/(label+'.log')).write_bytes(r.stdout+r.stderr)
    records.append(dict(label=label,argv=list(map(str,args)),exit=r.returncode))
    (root/'commands.json').write_text(json.dumps(records,indent=2))
    if (r.returncode==0)!=ok:raise RuntimeError((label,r.returncode,r.stderr.decode()[-800:]))
    return r
for encoder in ('ffv1','libvpx-vp9'):
    output=root/(encoder+'.mkv')
    run(encoder,[driver,encoder,'none',output])
    probe=json.loads(run(encoder+'-probe',['ffprobe','-v','error','-show_streams','-show_packets','-of','json',output]).stdout)
    (root/(encoder+'-probe.json')).write_text(json.dumps(probe,indent=2))
    video=[p for p in probe['packets'] if p['codec_type']=='video']
    audio=[p for p in probe['packets'] if p['codec_type']=='audio']
    if len(video)!=12 or sum(int(p['size'])//8 for p in audio)!=19220:raise RuntimeError('frame/sample count')
    for n,p in enumerate(sorted(video,key=lambda p:int(p['pts']))):
        if abs(float(p['pts_time'])-n*1001/30000)>0.000501:raise RuntimeError('rational video PTS drift')
    pcm=run(encoder+'-audio',['ffmpeg','-v','error','-i',output,'-map','0:a:0','-c:a','pcm_f32le','-f','f32le','-']).stdout
    expected=b''.join(struct.pack('<f',n/32)* (2*(((n+1)*8008+4)//5-(n*8008+4)//5)) for n in range(12))
    if pcm!=expected:raise RuntimeError('PCM sample spans changed')
    stream=next(s for s in probe['streams'] if s['codec_type']=='video')
    if any(stream.get(k)!=v for k,v in [('color_space','bt709'),('color_range','tv'),('color_transfer','bt709'),('color_primaries','bt709')]):raise RuntimeError('SDR metadata')
    if encoder=='ffv1':
        data=run('yuv',['ffmpeg','-v','error','-i',output,'-map','0:v:0','-pix_fmt','yuv420p','-f','rawvideo','-']).stdout
        if len(data)!=12*384:raise RuntimeError('decoded picture extent')
        colors=[(255,0,0),(0,255,0),(0,0,255),(255,255,255)]
        for n in range(12):
            for quadrant,(r,g,b) in enumerate(colors):
                y=.2126*r+.7152*g+.0722*b
                expected=[16+219*y/255,128+224*(b-y)/1.8556/255,128+224*(r-y)/1.5748/255]
                for plane,w,offset in [(0,16,0),(1,8,256),(2,8,320)]:
                    x=(quadrant%2)*(w//2)+w//4;row=(quadrant//2)*(w//2)+w//4
                    if abs(data[n*384+offset+row*w+x]-expected[plane])>1.1:raise RuntimeError(('BT709 matrix/range',plane,quadrant))
for fault in ('preflight','open','write','send','receive','trailer','close','fsync','rename','cancel','empty','missing-audio','collapsed','late-cancel','budget','audio-budget'):
    output=root/(fault+'.mkv');output.write_bytes(b'preserved-destination')
    result=run(fault,[driver,'ffv1',fault,output],False)
    expected={'cancel':'recording interrupted','empty':'no completed video/audio intervals','send':'send recording frame:',
              'missing-audio':'audio span does not match','collapsed':'muxer clock collapses',
              'late-cancel':'late cancellation rejected publication','budget':'rational audio minimum exceeds staging budget',
              'audio-budget':'rational audio minimum exceeds staging budget'}.get(fault,'injected recording '+fault)
    if expected.encode() not in result.stderr:raise RuntimeError(('wrong failure control',fault))
    if output.read_bytes()!=b'preserved-destination':raise RuntimeError('failed recording replaced destination')
    if list(root.glob('.*.freej-*')):raise RuntimeError('failed recording leaked temporary output')
for kind in ('protected','symlink','directory','extension','unavailable'):
    output=root/(kind+'.mkv');extra=[]
    if kind=='symlink':output.symlink_to(root/'ffv1.mkv')
    elif kind=='directory':output.mkdir()
    elif kind=='extension':output=root/'bad.mp4'
    else:output.write_bytes(b'preserved-destination')
    if kind=='protected':extra=[output]
    encoder='vaapi' if kind=='unavailable' else 'ffv1'
    run(kind,[driver,encoder,'none',output,*extra],False)
    if kind in ('protected','unavailable') and output.read_bytes()!=b'preserved-destination':raise RuntimeError('unsafe output replaced')
    if list(root.glob('.*.freej-*')):raise RuntimeError('preflight leaked output')
print('recording: two real encoders,12 frames each,19220 exact PCM samples,21 rollback/negative cases PASS',root)
