#!/usr/bin/env python3
"""Independent live CPU comparisons for each layer prefix and SIMD qualification."""
import datetime
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

driver,parent=sys.argv[1:]
parent=Path(parent).resolve();parent.mkdir(parents=True,exist_ok=True)
output=Path(tempfile.mkdtemp(prefix='blend-',dir=parent))
base=dict(os.environ,SDL_VIDEODRIVER='offscreen',SDL_AUDIODRIVER='dummy',MESA_SHADER_CACHE_DISABLE='true')
forced=base.get('FREEJ_GPU_TEST_ICD')
if forced:
    if not Path(forced).is_file():raise RuntimeError('explicit ICD missing')
    base.update(VK_DRIVER_FILES=forced,VK_ICD_FILENAMES=forced)

def run(name,mode='normal',scalar=False):
    target=output/name;target.mkdir()
    env=dict(base)
    if scalar:env['SDL_CPU_FEATURE_MASK']='-all'
    command=[str(Path(driver).resolve()),str(target),mode]
    start=datetime.datetime.now(datetime.timezone.utc).isoformat()
    result=subprocess.run(command,env=env,capture_output=True,timeout=100)
    log=result.stdout+result.stderr;(target/'driver.log').write_bytes(log)
    (target/'run.json').write_text(json.dumps(dict(command=command,cwd=os.getcwd(),exit=result.returncode,
        observedAt=start,completedAt=datetime.datetime.now(datetime.timezone.utc).isoformat(),
        forcedICD=forced,cpuFeatureMask=env.get('SDL_CPU_FEATURE_MASK'),logSHA256=hashlib.sha256(log).hexdigest()),indent=2)+'\n')
    if result.returncode==77 and not forced:sys.exit(77)
    if result.returncode:raise RuntimeError(f'exit {result.returncode}: {target}/driver.log')
    summary=json.loads((target/'results.json').read_text())
    expected=1800 if mode=='normal' else 2
    if summary['frames']!=expected or summary['controls']!=4 or summary['resourceControls']!=4:raise RuntimeError(('coverage',summary['frames']))
    failures=[];captures={}
    cpuPacked=(target/'frames.cpu').read_bytes();gpuPacked=(target/'frames.rgba').read_bytes()
    if len(cpuPacked)!=expected*17*7*4 or len(gpuPacked)!=len(cpuPacked):raise RuntimeError('packed size')
    for case in summary['cases']:
        name=case['name'];offset=case['offset'];size=case['bytes'];cpu=cpuPacked[offset:offset+size];gpu=gpuPacked[offset:offset+size]
        mismatch=sum(a!=b for a,b in zip(cpu,gpu))
        if len(cpu)!=17*7*4 or len(gpu)!=len(cpu) or mismatch!=case['mismatches']:raise RuntimeError(('capture metadata',name))
        if mismatch:failures.append(name)
        captures[name]=dict(cpuSHA256=hashlib.sha256(cpu).hexdigest(),gpuSHA256=hashlib.sha256(gpu).hexdigest(),**case)
    (target/'verified.json').write_text(json.dumps(dict(captures=captures,failures=failures,physicalGPU=False),indent=2)+'\n')
    return summary,failures

normal,failures=run('normal')
if failures:raise RuntimeError(f'{len(failures)} mismatched normal frames; {output}/normal/results.json')
scalar,failures=run('scalar',scalar=True)
if failures:raise RuntimeError(f'{len(failures)} mismatched scalar frames; {output}/scalar/results.json')
mutationCount=0
for control in ('source-alpha','opacity','tail'):
    if control=='tail' and normal['profile']!=1:continue
    summary,failures=run(control,control)
    if not failures:raise RuntimeError(('negative control did not discriminate',control))
    mutationCount+=1
print(f'PASS gpu-blend-core: 3600 exact intermediate/final frames in 1260 two/eight-layer scenarios, native/scalar profiles {normal["profile"]}/{scalar["profile"]}; four preselection, four scratch and {mutationCount} mutation controls; {output}')
