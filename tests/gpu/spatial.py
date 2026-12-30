#!/usr/bin/env python3
"""Independent Gaussian coefficients, timeline generator and RGBA byte oracle."""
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
out=Path(tempfile.mkdtemp(prefix='spatial-',dir=parent))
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
    if result['frames']!=784 or len(result['rejected'])!=16:raise RuntimeError('coverage')
    if result['mode']=='vulkan':
        m=result['memory'];c=result['cache']
        if m!={'frames':513,'warmAllocations':2,'warmBytes':1224,'heldBytes':1224,'retiredBytes':0,'allocations':2,'releases':2,'uploadBytes':0,'downloadBytes':0}:raise RuntimeError('scratch ledger/transfer lifetime')
        if c['firstEpochBuilds']!=3 or c['totalBuilds']!=6 or not c['workerRejected'] or not c['budgetRejected'] or c['rollbackBytes']!=0 or c['rollbackAllocations']!=c['rollbackReleases']:raise RuntimeError('pipeline/budget lifetime')
        if result['device']['driver']!='vulkan':raise RuntimeError('wrong driver')
    elif result['mode']=='gpu-effects-disabled':
        if result['cache']!={'allocations':0,'submitted':0,'totalBuilds':0}:raise RuntimeError('disabled side effects')
    elif result['mode']!='cpu-only':raise RuntimeError('mode')
    return target,result,data

def kernel(radius):
    sigma=max(radius/2,0.5)
    values=[math.exp(-d*d/(2*sigma*sigma)) for d in range(radius+1)]
    scale=16384/(values[0]+2*sum(values[1:]))
    weights=[math.floor(v*scale+0.5) for v in values]
    weights[0]=16384-2*sum(weights[1:])
    return weights+[0]*(9-len(weights))
def source(case):
    w,h,fixture=case['width'],case['height'],case['fixture'];phase=case['clock']//1000000%256;seed=case['seed']
    result=[]
    for y in range(h):
        for x in range(w):
            if fixture==0:p=(17,34,51,128)
            elif fixture==1:p=(255,255,255,255) if (x,y)==(w//2,h//2) else (0,0,0,0)
            elif fixture==2:p=(240,15,129,127) if x==0 or y==0 else (25,87,219,255) if x==w-1 or y==h-1 else (47,95,143,0)
            elif fixture==3:p=((x*71+y*13)%256,(x*17+y*97)%256,(x*43+y*19)%256,255 if (x+y)%3 else 0)
            elif fixture==6:p=tuple(seed>>shift&255 for shift in (24,16,8,0))
            else:p=((x+phase+(seed&255))%256,(y+phase+((seed>>8)&255))%256,((x//8+y//8+phase+((seed>>16)&255))%2)*255,seed>>24)
            result.append(p)
    return result
def blur(pixels,w,h,radius,weights,edge='clamp',vertical=True,defer_rounding=False):
    for axis in range(2 if vertical else 1):
        result=[]
        for y in range(h):
            for x in range(w):
                sums=[0]*4
                for d in range(-radius,radius+1):
                    sx,sy=(x+d,y) if axis==0 else (x,y+d)
                    if edge=='zero' and not(0<=sx<w and 0<=sy<h):continue
                    p=pixels[min(h-1,max(0,sy))*w+min(w-1,max(0,sx))]
                    for c in range(4):sums[c]+=p[c]*weights[abs(d)]
                divisor=16384**(2 if defer_rounding and axis==1 else 1)
                result.append(tuple(sums) if defer_rounding and axis==0 else
                              tuple(min(255,(s+divisor//2)//divisor) for s in sums))
        pixels=result
    return bytes(c for p in pixels for c in p)

_,result,actual=run(scalar,'scalar','normal');reference=bytearray();edge=bytearray();axis=bytearray();normalization=bytearray()
deferred=bytearray()
for case in result['cases']:
    w,h,r=case['width'],case['height'],case['radius'];weights=kernel(r)
    if case['weights']!=weights:raise RuntimeError('independent Gaussian coefficient mismatch')
    pixels=source(case)
    reference.extend(blur(pixels,w,h,r,weights))
    edge.extend(blur(pixels,w,h,r,weights,'zero'))
    axis.extend(blur(pixels,w,h,r,weights,vertical=False))
    deferred.extend(blur(pixels,w,h,r,weights,defer_rounding=True))
    wrong=list(weights);wrong[0]+=128
    normalization.extend(blur(pixels,w,h,r,wrong))
def compare(name,actual,mutated):
    if len(actual)!=len(reference):raise RuntimeError('capture bounds')
    mismatches=[i for i,(a,b) in enumerate(zip(reference,actual)) if a!=b]
    maximum=max((abs(a-b) for a,b in zip(reference,actual)),default=0)
    report=dict(mismatches=len(mismatches),maximum=maximum,overThreshold=len(mismatches),firstByte=mismatches[0] if mismatches else None,sha256=hashlib.sha256(actual).hexdigest())
    (out/(name+'-verified.json')).write_text(json.dumps(report,indent=2)+'\n')
    if bool(mismatches)!=mutated:raise RuntimeError(f'{name} semantic mismatch coverage {report}')
compare('scalar',actual,False)
for name,value in [('zero-edge',edge),('missing-axis',axis),('deferred-rounding',deferred),
                   ('wrong-normalization',normalization)]:compare(name,value,True)
for control in ('radius','clock','seed','hidden'):
    _,_,data=run(scalar,'scalar-'+control,control);compare('scalar-'+control,data,True)
if gpu:
    for control in ('normal','radius','clock','seed','hidden'):
        _,r,data=run(gpu,'gpu-'+control,control)
        if r['cases']!=result['cases']:raise RuntimeError('case identity')
        expectedDraws=513*3+sum((3 if c['fixture']==4 else 2) if c['radius'] and control!='radius' else 1 for c in r['cases'])
        expectedGenerations=513+sum(c['fixture']>=4 for c in r['cases'])
        if r['mode']=='vulkan' and (r['cache']['drawsBeforeRetry']!=expectedDraws or r['cache']['generatedBeforeRetry']!=expectedGenerations):raise RuntimeError('measured draw/generation counts')
        compare('gpu-'+control,data,control!='normal')
print(f'PASS gpu-spatial:784 exact scalar cases,16 invalid inputs,8 semantic controls'+(';784 Vulkan/disabled comparisons and bounded scratch lifecycle' if gpu else '')+f'; {out}')
