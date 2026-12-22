"""Exact CPU and production software-Vulkan Picture ownership observations."""
import datetime
import hashlib
import json
import os
from pathlib import Path
import select
import shutil
import struct
import subprocess
import sys
import tempfile

cpu,helper,parent=map(lambda s:Path(s).resolve(),sys.argv[1:4])
effects=sys.argv[4]=='1';gpu=os.environ.get('FREEJ_PICTURE_GPU_DRIVER')
parent.mkdir(parents=True,exist_ok=True)
out=Path(tempfile.mkdtemp(prefix='run-',dir=parent));(parent/'latest.json').write_text(json.dumps({'path':str(out)})+'\n')
base=dict(os.environ,SDL_AUDIODRIVER='dummy',MESA_SHADER_CACHE_DISABLE='true')
drivers=[('cpu',cpu,dict(base,SDL_VIDEODRIVER='dummy'))]
server=None
if gpu:
    if not shutil.which("Xvfb"):
        print("SKIP: Xvfb unavailable for Picture Vulkan observations");sys.exit(77)
    r,w=os.pipe()
    with (out/'xvfb.log').open('wb') as log:
        server=subprocess.Popen(['Xvfb','-displayfd',str(w),'-screen','0','800x600x24','-nolisten','tcp','-ac'],pass_fds=(w,),stdout=log,stderr=log)
    os.close(w)
    if not select.select([r],[],[],10)[0]:raise RuntimeError('Xvfb readiness')
    env=dict(base,SDL_VIDEODRIVER='x11',DISPLAY=':'+os.read(r,32).decode().strip());os.close(r)
    if env.get('FREEJ_GPU_TEST_ICD'):env.update(VK_DRIVER_FILES=env['FREEJ_GPU_TEST_ICD'],VK_ICD_FILENAMES=env['FREEJ_GPU_TEST_ICD'])
    drivers.append(('gpu',Path(gpu).resolve(),env))

def words(path):
    data=path.read_bytes();assert len(data)==2048,(path,len(data))
    return list(struct.unpack('<512I',data))

cases=['clear','hold','repeat','sample','source','gc','dispose','empty','replace','reject','unload','reload',
       'expose','expose-dispose','resize','worker','worker-source','worker-resize','stop','broad-source','broad-worker-source','broad-retire','raw-budget']
def generated(seed):
    return [(seed&0xff000000)|(((x+125+(seed&255))&255)<<16)|(((y+125+((seed>>8)&255))&255)<<8)|(((x//8+y//8+125+((seed>>16)&255))%2)*255) for y in range(16) for x in range(32)]
oracle=generated(0x00102030)
selected=sys.argv[5:]
if selected:cases=selected
results={}
try:
    for label,driver,env in drivers:
        for kind in cases+(['fault-admission','fault-trace','fault-commit','busy-replace','busy-recovery','cpu-budget','cpu-reservation','cpu-budget-retire','device-loss','auto-loss','auto-loss-observed'] if label=='gpu' and effects and not selected else []):
            if label=='cpu' and (kind.startswith(('fault-','cpu-','auto-loss','busy-')) or kind=='device-loss'):continue
            run=out/label/kind;run.mkdir(parents=True);env=dict(env,HOME=str(run))
            script=run/'show.js';image=run/'output.argb'
            script.write_text('try {include('+json.dumps(str(helper))+');var OBSERVE_CASE='+json.dumps(kind)+';\n'+
                Path(__file__).with_suffix('.js').read_text()+'\n}catch(e){echo("OBSERVE_ERROR:"+String(e));quit();}\n')
            replacement='try {include('+json.dumps(str(helper))+');var output=new Screen();var replacement=Picture.native("native:source",[],{width:32,height:16,seed:0xff908070});'
            if kind.startswith('fault-'):
                replacement+='var failed=false;try{replacement.render(output,.125);}catch(e){failed=true;echo("EXPECTED_FAILURE:"+String(e));}if(!failed)throw Error("missing injected failure");echo("REPLACEMENT_OK");quit();'
            else:replacement+='replacement.render(output,.125);echo("REPLACEMENT_OK");quit();'
            Path(str(script)+'.replace.js').write_text(replacement+'}catch(e){echo("OBSERVE_ERROR:"+String(e));quit();}')
            Path(str(script)+'.raw-budget-allowed.js').write_text('try{include('+json.dumps(str(helper))+');var frame=Picture.native("native:brightness",[new Screen()],{}).sample(0);if(frame.pixels.length!==512||!frame.pixels.every(function(p){return p===0xff334466;}))throw Error("raw-copy boundary pixels");echo("RAW_BUDGET:allowed");quit();}catch(e){echo("OBSERVE_ERROR:"+String(e));quit();}')
            Path(str(script)+'.raw-budget.js').write_text('try{include('+json.dumps(str(helper))+');var failed=false;try{Picture.native("native:brightness",[new Screen()],{}).sample(0);}catch(e){if(String(e).indexOf("unsupported CPU replay input")<0)throw e;failed=true;}if(!failed)throw Error("raw-copy budget bypassed");echo("RAW_BUDGET:rejected");quit();}catch(e){echo("OBSERVE_ERROR:"+String(e));quit();}')
            Path(str(script)+'.retire.js').write_text('picture_clear(new Screen());quit();')
            Path(str(script)+'.newer.js').write_text('include('+json.dumps(str(helper))+');var output=new Screen();var newer=Picture.native("native:source",[],{width:32,height:16,seed:0x80304050});newer.render(output,.125);quit();')
            command=[str(driver),str(script),str(image),kind];start=datetime.datetime.now(datetime.timezone.utc).isoformat()
            p=subprocess.run(command,cwd=run,env=env,capture_output=True,timeout=45)
            (run/'stdout').write_bytes(p.stdout);(run/'stderr').write_bytes(p.stderr)
            receipt=dict(command=command,cwd=str(run),exit=p.returncode,observedAt=start,completedAt=datetime.datetime.now(datetime.timezone.utc).isoformat(),
                stdoutSha256=hashlib.sha256(p.stdout).hexdigest(),stderrSha256=hashlib.sha256(p.stderr).hexdigest())
            (run/'receipt.json').write_text(json.dumps(receipt,indent=2)+'\n')
            assert p.returncode==0 and b'OBSERVE_ERROR' not in p.stdout,(label,kind,p.stdout[-1000:],p.stderr[-1000:])
            rows=[json.loads(line[12:]) for line in p.stdout.splitlines() if line.startswith(b'OBSERVATION:')]
            assert len(rows)==(2 if kind=="reload" else 1),(label,kind,p.stdout)
            report=rows[-1]
            if kind in ('device-loss','auto-loss','auto-loss-observed'):
                metrics=json.loads(Path(str(image)+'.json').read_text());assert metrics['live']==0 and metrics['bytes']==0
                if kind=='device-loss':assert metrics['refused'] and not image.exists()
                else:assert words(image)==(oracle if kind=='auto-loss-observed' else words(Path(str(image)+'.ordinary')))
                results[label+'/'+kind]=dict(metrics=metrics,report=report);continue
            assert report["calls"]==(6 if kind=="repeat" else 2 if kind in ("sample","worker","replace","reject") else 1),(label,kind,"control evaluation count",report["calls"])
            ordinary=words(Path(str(image)+'.ordinary'));actual=words(image)
            retired=kind in ('gc','dispose','empty','unload','expose-dispose','resize','worker-resize','stop','cpu-budget-retire','broad-retire')
            expected=ordinary if retired or 'source' in kind else generated(0xff908070) if kind in ('cpu-budget','cpu-reservation') else generated(0xff102080) if kind=='replace' else generated(0x80304050) if kind in ('busy-replace','busy-recovery') else oracle
            assert actual==expected,(label,kind,next((i,a,b) for i,(a,b) in enumerate(zip(actual,expected)) if a!=b))
            if 'sample' in report:assert report['sample']['pixels']==(ordinary if 'source' in kind else oracle),(label,kind,'sample pixels')
            if kind=='raw-budget':assert b'RAW_BUDGET:allowed' in p.stdout and b'RAW_BUDGET:rejected' in p.stdout
            if kind.startswith('broad-'):assert ordinary[7*32+10]!=0 and ordinary[7*32+24]!=0,'both CPU batches and the distinct final layer are visible'
            if kind=='gc':assert report['finalized']>=3
            if kind=='reload':assert words(Path(str(image)+'.unloaded'))==ordinary
            if kind.startswith('expose'):assert words(Path(str(image)+'.exposed'))==oracle
            metrics=json.loads(Path(str(image)+'.json').read_text())
            if label=='gpu':
                assert metrics['live']==(0 if metrics['cpuDevice'] else 1) and metrics['presents']>=1
                if kind.startswith('cpu-'):
                    assert metrics['cpuDevice']
                    if kind!='cpu-budget-retire':assert metrics['reason']==('queue-full' if kind=='cpu-reservation' else 'picture-output-budget')
                    if kind=='cpu-budget-retire':assert words(Path(str(image)+'.fallback'))==generated(0xff908070)
                for trace in report['traces']:
                    assert trace['transfersComplete']
                if effects and kind in ('hold','repeat','clear','sample','reject'):
                    assert metrics['beforeDownloads']-metrics['baselineDownloads']==(1 if kind=='sample' else 0),(kind,metrics)
                    assert metrics['afterDownloads']-metrics['beforeDownloads']==1,(kind,metrics)
                    assert metrics['downloadBytes']==2048
                if retired and kind not in ('unload','stop','expose-dispose'):
                    assert metrics['cpuAfter']-metrics['cpuBefore']<=1,(kind,'duplicate composition',metrics)
                if kind.startswith('fault-'):assert b'EXPECTED_FAILURE:' in p.stdout and b'REPLACEMENT_OK' in p.stdout
            results[label+'/'+kind]=dict(pixelsSha256=hashlib.sha256(image.read_bytes()).hexdigest(),metrics=metrics,report=report)
            (run/'report.json').write_text(json.dumps(report,indent=2)+'\n')
    for kind in cases:
        if gpu and 'cpu/'+kind in results:assert results['cpu/'+kind]['pixelsSha256']==results['gpu/'+kind]['pixelsSha256'],kind
    (out/'results.json').write_text(json.dumps(results,indent=2)+'\n')
    print('PASS Picture observations',len(results),'exact cases; CPU/Vulkan paired' if gpu else 'CPU only',out)
finally:
    if server:server.terminate();server.wait(timeout=10)
