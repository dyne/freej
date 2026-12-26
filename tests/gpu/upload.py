#!/usr/bin/env python3
"""Actual SDL/Vulkan uploads checked against independent byte oracles and counts."""
import datetime
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

driver, case, parent = sys.argv[1:]
parent = Path(parent).resolve()
parent.mkdir(parents=True, exist_ok=True)
output = Path(tempfile.mkdtemp(prefix=case+'-', dir=parent))
env = dict(os.environ, SDL_VIDEODRIVER='offscreen', SDL_AUDIODRIVER='dummy', MESA_SHADER_CACHE_DISABLE='true')
forced = env.get('FREEJ_GPU_TEST_ICD')
if forced:
    if not Path(forced).is_file(): raise RuntimeError('explicit ICD unavailable')
    env.update(VK_DRIVER_FILES=forced, VK_ICD_FILENAMES=forced)
start = datetime.datetime.now(datetime.timezone.utc).isoformat()
command = [str(Path(driver).resolve()), case, str(output)]
result = subprocess.run(command, env=env, capture_output=True, timeout=30)
(output/'driver.log').write_bytes(result.stdout+result.stderr)
(output/'run.json').write_text(json.dumps(dict(command=command,cwd=os.getcwd(),exit=result.returncode,
    observedAt=start,completedAt=datetime.datetime.now(datetime.timezone.utc).isoformat(),
    forcedICD=forced,logSHA256=hashlib.sha256(result.stdout+result.stderr).hexdigest()),indent=2)+'\n')
if result.returncode == 77 and not forced:
    print('Vulkan unavailable; explicit software ICD required for qualification')
    sys.exit(77)
if result.returncode != 0: raise RuntimeError(('upload driver failed',result.returncode,str(output)))
if b'driver=vulkan' not in result.stdout: raise RuntimeError('actual Vulkan operation missing')
stats = json.loads((output/'counters.json').read_text())
expect = {'one-pixel':(8,32,0,9), 'padded':(8,4896,0,9), 'changed-row':(2,1224,0,1),
          'sources':(2,1224,0,2), 'motion':(2,1224,119,1), 'invalid':(0,0,0,18),
          'nv12':(8,2016,0,13)}[case]
calls, size, hits, controls = expect
for field, value in dict(upload_calls=calls,upload_bytes=size,cache_hits=hits,controls=controls,
                         texture_allocations=calls*(2 if case=='nv12' else 1),transfer_allocations=calls).items():
    if stats[field] != value: raise RuntimeError(('counter mismatch',field,stats[field],value))
if calls and stats['upload_record_ns'] <= 0: raise RuntimeError('upload record timing unmeasured')

def pattern(w, h, seed, changed=-1):
    return bytes(c for y in range(h) for x in range(w) for c in (
        (17+19*x+11*y+3*seed+(37 if y==changed else 0))%256,
        (31+7*x+29*y+5*seed)%256,(211+23*x+3*y+7*seed)%256,(13*x+17*y+23*seed)%256))

def tile(tick, source=1):
    return bytes(c for y in range(9) for x in range(17) for c in (
        (101*source+19*x+11*y+29*tick)%256,(23*source+7*x+71*y+3*tick)%256,
        (59*source+37*x+13*y+17*tick)%256,(0,1,127,254,255)[(x+y*17+source)%5]))

expected = {}
if case=='nv12':
    for mode in range(4):
        full,bt709=bool(mode&1),bool(mode&2)
        # Independent scalar equations, evaluated in floating point.
        kr,kb=(.2126,.0722) if bt709 else (.299,.114)
        for crop in range(2):
            raw=bytearray()
            for row in range(crop,9-crop):
                for col in range(crop,17-crop):
                    yy=(col*255//16+row*7)%256
                    uu=((col//2)*31+(row//2)*11)%256
                    vv=(255-(col//2)*23+(row//2)*19)%256
                    y=yy if full else (yy-16)*255/219
                    u=(uu-128)*(1 if full else 255/224)
                    v=(vv-128)*(1 if full else 255/224)
                    values=(y+2*(1-kr)*v,y-2*kb*(1-kb)/(1-kr-kb)*u-2*kr*(1-kr)/(1-kr-kb)*v,y+2*(1-kb)*u,255)
                    raw.extend(max(0,min(255,int(n+.5))) for n in values)
            expected[f'{mode}-{crop}.rgba']=bytes(raw)
if case in ('one-pixel','padded'):
    w,h = (1,1) if case=='one-pixel' else (17,9)
    expected = {f'{i}.rgba':pattern(w,h,3) for i in range(1,9)}
elif case=='changed-row': expected = {'initial.rgba':pattern(17,9,3),'changed.rgba':pattern(17,9,3,4)}
elif case=='sources': expected = {f'source{i}.rgba':tile(0,i) for i in (1,2)}
elif case=='motion': expected = {'initial.rgba':tile(0),'changed.rgba':tile(1)}
captures = {}
for name, oracle in expected.items():
    raw = (output/name).read_bytes()
    (output/(name+'.expected')).write_bytes(oracle)
    tolerance=1 if case=='nv12' else 0
    mismatch = [i for i,(a,b) in enumerate(zip(raw,oracle)) if abs(a-b)>tolerance]
    if len(raw)!=len(oracle) or mismatch:
        (output/'mismatch.json').write_text(json.dumps(dict(name=name,actualBytes=len(raw),expectedBytes=len(oracle),
            mismatchCount=len(mismatch),firstByte=mismatch[0] if mismatch else None,
            maxDifference=max((abs(a-b) for a,b in zip(raw,oracle)),default=0)),indent=2)+'\n')
        raise RuntimeError(('byte mismatch',name,len(raw),len(oracle),len(mismatch),mismatch[:1]))
    captures[name] = dict(bytes=len(raw),sha256=hashlib.sha256(raw).hexdigest(),
                          first=list(raw[:4]),last=list(raw[-4:]),
                          maximum=max((abs(a-b) for a,b in zip(raw,oracle)),default=0),
                          over_threshold=len(mismatch),tolerance=tolerance)
(output/'verified.json').write_text(json.dumps(dict(case=case,stats=stats,captures=captures,
    physicalGPU=False,qualification='actual Vulkan via configured ICD; software when forced to L4 Mesa'),indent=2)+'\n')
comparison='within one code step' if case=='nv12' else 'exact'
print(f'PASS gpu-upload-{case}: {controls} controls, {len(captures)} {comparison} captures; {output}')
