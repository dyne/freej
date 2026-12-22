#!/usr/bin/env python3
"""Independent code-value integer oracle and observable semantic controls."""
import datetime
import hashlib
import json
import math
import os
from pathlib import Path
import subprocess
import sys
import tempfile

scalar,parent=sys.argv[1:3];gpu=sys.argv[3] if len(sys.argv)>3 else None
parent=Path(parent).resolve();parent.mkdir(parents=True,exist_ok=True)
out=Path(tempfile.mkdtemp(prefix='color-',dir=parent))
env=dict(os.environ,SDL_VIDEODRIVER='offscreen',SDL_AUDIODRIVER='dummy',MESA_SHADER_CACHE_DISABLE='true')
forced=env.get('FREEJ_GPU_TEST_ICD')
if forced:
    if not Path(forced).is_file():raise RuntimeError('explicit ICD missing')
    env.update(VK_DRIVER_FILES=forced,VK_ICD_FILENAMES=forced)
def run(driver,name,control):
    target=out/name;target.mkdir();command=[str(Path(driver).resolve()),str(target),control]
    start=datetime.datetime.now(datetime.timezone.utc).isoformat()
    p=subprocess.run(command,env=env,capture_output=True,timeout=60)
    log=p.stdout+p.stderr;(target/'driver.log').write_bytes(log)
    (target/'run.json').write_text(json.dumps(dict(command=command,cwd=os.getcwd(),exit=p.returncode,observedAt=start,
        completedAt=datetime.datetime.now(datetime.timezone.utc).isoformat(),logSHA256=hashlib.sha256(log).hexdigest()),indent=2)+'\n')
    if p.returncode==77 and not forced:sys.exit(77)
    if p.returncode:raise RuntimeError(f'{name} exit{p.returncode}; {target}/driver.log')
    result=json.loads((target/'results.json').read_text());data=(target/'frames.rgba').read_bytes()
    if result['frames']!=135 or len(result['rejected'])!=41:raise RuntimeError('coverage')
    if result['mode']=='vulkan':
        if result['cache']!={'firstEpochBuilds':1,'totalBuilds':2,'epochChanges':1,'workerRejected':True,'displayDownloadBytes':0}:raise RuntimeError('cache lifecycle')
        if result['device']['driver']!='vulkan':raise RuntimeError('wrong driver')
    elif result['mode']=='gpu-effects-disabled':
        if result['cache']!={'totalBuilds':0,'allocations':0,'submitted':0}:raise RuntimeError('disabled side effects')
    elif result['mode']!='cpu-only':raise RuntimeError('mode')
    return target,result,data

target,result,expected=run(scalar,'scalar','normal')
reference=bytearray()
for case in result['cases']:
    w,kind,v=case['width'],case['kind'],case['variant']
    brightness=[-1,-0.5,-0.5/255,0.5/255,0,0.12345,0.5,0.75,1]
    scale=[0,0.5/256,0.5,255.5/256,1,1.0001,1.5,1.75,2]
    amount=math.floor((brightness[v]*255 if kind==0 else scale[v]*256)+0.5)
    threshold=(v%3)*32;softness=(v//3)*64
    for y in range(3):
        for x in range(w):
            rgb=[x%256,255 if y==1 else x*17%256,0 if y==1 else x*73%256];alpha=[0,127,255][y]
            if y==2:rgb=[51+x%205,102,153]
            luma=(77*rgb[0]+150*rgb[1]+29*rgb[2]+128)//256
            if kind==3:
                key=[51,102,153] if case['keyid'] else [0,255,0]
                distance=max(abs(c-k) for c,k in zip(rgb,key))
                coverage=0 if distance<=threshold else 255 if not softness else min(255,((distance-threshold)*255+softness//2)//softness)
                alpha=(alpha*coverage+127)//255
            else:
                rgb=[max(0,min(255,c+amount if kind==0 else 128+((c-128)*amount+128)//256 if kind==1 else luma+((c-luma)*amount+128)//256)) for c in rgb]
            reference.extend([*rgb,alpha])
if expected!=reference:raise RuntimeError('independent scalar oracle mismatch')
def compare(name,actual,mutated):
    if len(actual)!=len(reference):raise RuntimeError('capture bounds')
    mismatches=[i for i,(a,b) in enumerate(zip(reference,actual)) if a!=b]
    maximum=max((abs(a-b) for a,b in zip(reference,actual)),default=0)
    report=dict(mismatches=len(mismatches),maximum=maximum,overThreshold=len(mismatches),firstByte=mismatches[0] if mismatches else None,sha256=hashlib.sha256(actual).hexdigest())
    (out/(name+'-verified.json')).write_text(json.dumps(report,indent=2)+'\n')
    if bool(mismatches)!=mutated:raise RuntimeError(f'{name} semantic mismatch coverage {report}')
compare('scalar',expected,False)
for control in ('neutral','key','key-order','hidden'):
    _,_,data=run(scalar,'scalar-'+control,control);compare('scalar-'+control,data,True)
if gpu:
    for control in ('normal','neutral','key','key-order','hidden'):
        _,r,data=run(gpu,'gpu-'+control,control)
        if r['cases']!=result['cases']:raise RuntimeError('case identity')
        compare('gpu-'+control,data,control!='normal')
print(f'PASS gpu-color:135 exact scalar cases,41 invalid inputs,4 discriminating controls'+(';135 Vulkan/disabled comparisons and pipeline lifetime checks' if gpu else '')+f'; {out}')
