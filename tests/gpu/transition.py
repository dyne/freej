#!/usr/bin/env python3
"""Independent byte arithmetic, supplied clock, and real CPU mixer fallback."""
import datetime
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

scalar,fixture,parent=sys.argv[1:4];gpu=sys.argv[4] if len(sys.argv)>4 else None
parent=Path(parent).resolve();parent.mkdir(parents=True,exist_ok=True)
out=Path(tempfile.mkdtemp(prefix='transition-',dir=parent))
env=dict(os.environ,SDL_VIDEODRIVER='offscreen',SDL_AUDIODRIVER='dummy',MESA_SHADER_CACHE_DISABLE='true')
forced=env.get('FREEJ_GPU_TEST_ICD')
if forced:
    if not Path(forced).is_file():raise RuntimeError('explicit ICD missing')
    env.update(VK_DRIVER_FILES=forced,VK_ICD_FILENAMES=forced)
def run(driver,name,control):
    target=out/name;target.mkdir();trace=target/'plugin.trace'
    command=[str(Path(driver).resolve()),str(target),control,fixture if fixture=='builtin' else str(Path(fixture).resolve())]
    start=datetime.datetime.now(datetime.timezone.utc).isoformat()
    p=subprocess.run(command,env=dict(env,FREEJ_EFFECT_TRACE=str(trace)),capture_output=True,timeout=60)
    log=p.stdout+p.stderr;(target/'driver.log').write_bytes(log)
    (target/'run.json').write_text(json.dumps(dict(command=command,cwd=os.getcwd(),exit=p.returncode,observedAt=start,
        completedAt=datetime.datetime.now(datetime.timezone.utc).isoformat(),logSHA256=hashlib.sha256(log).hexdigest()),indent=2)+'\n')
    if p.returncode==77 and not forced:sys.exit(77)
    if p.returncode:raise RuntimeError(f'{name} exit{p.returncode}; {target}/driver.log')
    result=json.loads((target/'results.json').read_text());data=(target/'frames.rgba').read_bytes()
    if result['frames']!=432 or len(result['rejected'])!=15 or not result['pluginCPU']:raise RuntimeError('coverage')
    if name!='scalar' and result['cache']!={'firstEpochBuilds':1,'totalBuilds':2,'epochChanges':1,'workerRejected':True}:raise RuntimeError('cache lifecycle')
    if trace.read_text().splitlines()!=['transition-fixture '+x for x in ('init','construct','update2','destruct','deinit')]:raise RuntimeError('plugin lifecycle/update count')
    return target,result,data

def pixel(x,y,ident):
    byte=lambda c:(x*37+y*71+ident*59+c*43)&255
    if ident==2 and x%5<3:
        v=128 if x%5==0 else 127 if x%5==1 else 129 if x%5==2 else byte(0)
        return (v,v,v,0)
    return (byte(2),byte(1),byte(0),0 if x%4==0 or ident==2 else byte(3))

target,result,expected=run(scalar,'scalar','normal')
reference=bytearray();matteControls={key:0 for key in ('swap-rb','green-only','no-weights','exclusive')}
for case in result['cases']:
    w,h,kind,tick=case['width'],case['height'],case['kind'],case['tick'];p=max(0,min(tick,16))*4096
    if case['progress']!=p:raise RuntimeError(f'supplied clock progress for tick {tick}')
    for y in range(h):
        for x in range(w):
            a=pixel(x,y,int(case['reverse']));b=pixel(x,y,1-int(case['reverse']))
            if p==0:value=a
            elif p==65536:value=b
            elif kind==0:value=tuple((u*(65536-p)+v*p+32768)//65536 for u,v in zip(a,b))
            elif kind==5:
                r,g,blue,_=pixel(x,y,2);luma=(77*r+150*g+29*blue+128)//256
                value=b if luma*256<=p else a
                alternatives={'swap-rb':(77*blue+150*g+29*r+128)//256,'green-only':g,'no-weights':(r+g+blue)//3}
                for key,other in alternatives.items():
                    matteControls[key]+=int((other*256<=p)!=(luma*256<=p))
                matteControls['exclusive']+=int((luma*256<p)!=(luma*256<=p))
            else:
                coordinate=(x if kind==1 else w-1-x) if kind<3 else y if kind==3 else h-1-y
                extent=w if kind<3 else h
                value=b if coordinate*65536<p*extent else a
            reference.extend(value)
if expected!=reference:raise RuntimeError('independent scalar oracle mismatch')
if not all(matteControls.values()):raise RuntimeError('matte fixture did not discriminate coefficients/inclusivity')
(out/'scalar-oracle.json').write_text(json.dumps(dict(bytes=len(reference),sha256=hashlib.sha256(reference).hexdigest(),matteControls=matteControls),indent=2)+'\n')
if gpu:
    for control in ('normal','clock','order','direction','matte'):
        target,r,actual=run(gpu,control,control)
        if r['cases']!=result['cases']:raise RuntimeError('case identity')
        failures=[];details=[]
        for i,c in enumerate(result['cases']):
            at,n=c['offset'],c['bytes'];a=expected[at:at+n];b=actual[at:at+n]
            if len(a)!=n or len(b)!=n:raise RuntimeError('capture bounds')
            mismatch=[j for j,(u,v) in enumerate(zip(a,b)) if u!=v]
            if mismatch:failures.append(i)
            first=mismatch[0] if mismatch else 0
            details.append(dict(case=i,mismatches=len(mismatch),maximum=max((abs(u-v) for u,v in zip(a,b)),default=0),
                firstX=first//4%c['width'],firstY=first//4//c['width'],firstChannel=first%4,sha256=hashlib.sha256(b).hexdigest()))
            if mismatch and len(failures)==1:(target/'first.rgba').write_bytes(b)
        (target/'verified.json').write_text(json.dumps(dict(failures=failures,cases=details,sha256=hashlib.sha256(actual).hexdigest()),indent=2)+'\n')
        if (control=='normal')==bool(failures):raise RuntimeError(f'{control} mismatched {len(failures)} cases; {target}')
        if control!='normal':(target/'frames.rgba').unlink()
print(f'PASS transition:432 exact scalar cases,15 invalid inputs,real CPU mixer trace'+(';432 Vulkan comparisons,4 semantic mutations and device-bound pipeline reuse/retry' if gpu else '')+f'; {out}')
