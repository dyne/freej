#!/usr/bin/env python3
"""Independent ordered/quantized chain oracle, real plugin trace and real draws."""
import datetime
import hashlib
import json
import math
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

scalar,fixture,parent=sys.argv[1:4];gpu=sys.argv[4] if len(sys.argv)>4 else None
parent=Path(parent).resolve();parent.mkdir(parents=True,exist_ok=True)
out=Path(tempfile.mkdtemp(prefix='fusion-',dir=parent))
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
    if result['frames']!=40 or len(result['rejected'])!=9:raise RuntimeError('coverage')
    if trace.read_text().splitlines()!=['transition-fixture '+event for event in ['init']+['construct','update2','destruct']*4+['deinit']]:raise RuntimeError('real plugin update/lifetime count')
    if result['mode']=='vulkan':
        if result['cache']!={'firstEpochBuilds':1,'totalBuilds':2,'displayDownloadBytes':0,'siblingPreserved':True,'postFailureCalls':1,'postFailureReason':'fusion-submit'} or result['device']['driver']!='vulkan':raise RuntimeError('pipeline/display lifetime')
    elif result['mode']=='gpu-effects-disabled':
        if result['cache']!={'allocations':0,'submitted':0}:raise RuntimeError('disabled side effects')
    elif result['mode']!='cpu-only':raise RuntimeError('mode')
    return target,result,data

def color(pixels,kind,quantize=True,clamp=True):
    result=[]
    for r,g,b,a in pixels:
        luma=(77*r+150*g+29*b+128)//256 if quantize else (77*r+150*g+29*b)/256
        def channel(c):
            value=c+31 if kind==0 else 128+((c-128)*384+128)//256 if kind==1 and quantize else 128+(c-128)*1.5 if kind==1 else luma+((c-luma)*128+128)//256 if quantize else luma+(c-luma)*0.5
            return min(255,max(0,value)) if clamp else value
        result.append((channel(r),channel(g),channel(b),a))
    return result
def spatial(pixels,w,h):
    for axis in (0,1):
        output=[]
        for y in range(h):
            for x in range(w):
                sums=[0]*4
                for d in (-1,0,1):
                    sx,sy=(min(w-1,max(0,x+d)),y) if not axis else (x,min(h-1,max(0,y+d)))
                    for c in range(4):sums[c]+=pixels[sy*w+sx][c]*(12894 if d==0 else 1745)
                output.append(tuple((s+8192)//16384 for s in sums))
        pixels=output
    return pixels
def expected(case):
    w,h,s=case['width'],case['height'],case['scenario']
    pixels=[((x*71+y*13)%256,(x*17+y*97)%256,(x*43+y*19)%256,255 if (x+y)%3 else 0) for y in range(h) for x in range(w)]
    steps=list(range(2 if s==1 else 9 if s==2 else 3))
    if 3<=s<=8:steps+=['boundary',0,1,2]
    observed={capture['step'] for capture in case['captures']};captures={}
    for i,step in enumerate(steps):
        if step!='boundary':pixels=color(pixels,step%3)
        elif s==3:
            pixels=[(0x66,0x77,b,a) for r,g,b,a in pixels]
            words=struct.unpack('<II',struct.pack('<d',.125));pixels[-2:]=[((word>>16)&255,(word>>8)&255,word&255,word>>24) for word in words]
        elif s==4:
            r,g,b,a=pixels[0];pixels[0]=(r^1,g^2,b^3,a)
        elif s==5:pixels[0],pixels[-1]=pixels[-1],pixels[0]
        elif s==6:pixels=spatial(pixels,w,h)
        elif s==8:
            keyed=[]
            for r,g,b,a in pixels:
                distance=max(abs(r-51),abs(g-102),abs(b-153))
                coverage=0 if distance<=64 else min(255,((distance-64)*255+64)//128)
                keyed.append((r,g,b,(a*coverage+127)//255))
            pixels=keyed
        else:pixels=[(r,g,b,0) for r,g,b,a in pixels]
        if i in observed:captures[i]=bytes(c for p in pixels for c in p)
    return captures

_,result,actual=run(scalar,'scalar','normal');reference=bytearray();draws=[]
for case in result['cases']:
    scenario=case['scenario']
    indices=[1] if scenario==1 else [8] if scenario==2 else [2,3,6] if 3<=scenario<=8 else [0,1,2] if scenario==9 else [2]
    if [c['step'] for c in case['captures']]!=indices:raise RuntimeError('dropped observable output')
    expectedRuns=[(0,2,False)] if scenario==1 else [(0,8,False),(8,1,False)] if scenario==2 else [(0,3,False),(3,1,scenario!=8),(4,3,False)] if 3<=scenario<=8 else [(0,1,False),(1,1,False),(2,1,False)] if scenario==9 else [(0,3,False)]
    if [(r['first'],r['count'],r['cpu']) for r in case['runs']]!=expectedRuns:raise RuntimeError('incorrect split positions or boundary')
    oracle=expected(case)
    for capture in case['captures']:
        if len(reference)!=capture['offset'] or len(oracle[capture['step']])!=capture['bytes']:raise RuntimeError('capture bounds/order')
        reference.extend(oracle[capture['step']])
    if case['cpuCalls']!=int(3<=case['scenario']<=7):raise RuntimeError('boundary count')
    draw=sum((1 if case['fused'] else run['count']) for run in case['runs'] if not run['cpu']);draws.append(draw)
    if case['scenario']==0 and draw!=(1 if case['fused'] else 3):raise RuntimeError('eligible three-op fusion')
    if case['scenario']==1 and draw!=(1 if case['fused'] else 2):raise RuntimeError('even parity')
    if case['scenario']==2 and draw!=(2 if case['fused'] else 9):raise RuntimeError('bounded splitting')
    if 3<=case['scenario']<=7 and draw!=(2 if case['fused'] else 6):raise RuntimeError('boundary crossed')
    if case['scenario']==8 and draw!=(3 if case['fused'] else 7):raise RuntimeError('alpha key boundary crossed')
    if case['scenario']==9 and draw!=3:raise RuntimeError('observable output fused across')
def compare(name,data,mutated):
    if len(data)!=len(reference):raise RuntimeError('capture size')
    mismatch=[i for i,(a,b) in enumerate(zip(reference,data)) if a!=b]
    report=dict(mismatches=len(mismatch),maximum=max((abs(a-b) for a,b in zip(reference,data)),default=0),firstByte=mismatch[0] if mismatch else None,sha256=hashlib.sha256(data).hexdigest())
    (out/(name+'-verified.json')).write_text(json.dumps(report,indent=2)+'\n')
    if bool(mismatch)!=mutated:raise RuntimeError(f'{name} mismatch/control coverage {report}')
compare('scalar',actual,False)
for control in ('order','plugin'):
    _,_,data=run(scalar,'scalar-'+control,control);compare('scalar-'+control,data,True)
for label,quantize,clamp in [('no-quantization',False,True),('no-intermediate-clamp',True,False)]:
    values=[];normal=[]
    for x in range(256):
        p=[(x,x*17%256,x*73%256,127)]
        q=p
        for kind in (0,1,2):p=color(p,kind,quantize,clamp);q=color(q,kind)
        values.extend(min(255,max(0,math.floor(c+0.5))) for c in p[0]);normal.extend(q[0])
    mismatch=sum(a!=b for a,b in zip(values,normal))
    if not mismatch:raise RuntimeError('quantization fixture does not discriminate '+label)
    (out/(label+'-control.json')).write_text(json.dumps(dict(mismatches=mismatch),indent=2)+'\n')
if gpu:
    for control in ('normal','order','plugin'):
        _,r,data=run(gpu,'gpu-'+control,control)
        for case,base,expectedDraws in zip(r['cases'],result['cases'],draws,strict=True):
            if {k:v for k,v in case.items() if k!='draws'}!={k:v for k,v in base.items() if k!='draws'}:raise RuntimeError('case identity')
            if case['draws']!=(expectedDraws if r['mode']=='vulkan' else 0):raise RuntimeError('actual draw count')
        compare('gpu-'+control,data,control!='normal')
print(f'PASS gpu-fusion:40 ordered cases and all observed outputs,9 invalid inputs,4 discriminating controls,real plugin exactly once'+(';actual fused/unfused draws and retry checks' if gpu else '')+f'; {out}')
