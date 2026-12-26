#!/usr/bin/env python3
"""Atomic history compared to independent live CPU sequence and packed captures."""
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
output=Path(tempfile.mkdtemp(prefix='history-',dir=parent))
env=dict(os.environ,SDL_VIDEODRIVER='offscreen',SDL_AUDIODRIVER='dummy',MESA_SHADER_CACHE_DISABLE='true')
forced=env.get('FREEJ_GPU_TEST_ICD')
if forced:
    if not Path(forced).is_file():raise RuntimeError('explicit ICD missing')
    env.update(VK_DRIVER_FILES=forced,VK_ICD_FILENAMES=forced)

def run(mode):
    target=output/mode;target.mkdir()
    command=[str(Path(driver).resolve()),str(target),mode]
    start=datetime.datetime.now(datetime.timezone.utc).isoformat()
    result=subprocess.run(command,env=env,capture_output=True,timeout=45)
    log=result.stdout+result.stderr;(target/'driver.log').write_bytes(log)
    (target/'run.json').write_text(json.dumps(dict(command=command,cwd=os.getcwd(),exit=result.returncode,
        observedAt=start,completedAt=datetime.datetime.now(datetime.timezone.utc).isoformat(),
        forcedICD=forced,logSHA256=hashlib.sha256(log).hexdigest()),indent=2)+'\n')
    if result.returncode==77 and not forced:sys.exit(77)
    if result.returncode:raise RuntimeError(f'exit {result.returncode}: {target}/driver.log')
    r=json.loads((target/'results.json').read_text())
    if r['controls']!=13 or r['pressure']!={'limit':16,'peakBytes':16,'downloadBytes':4,'finalBytes':0}:
        raise RuntimeError(('ownership/pressure coverage',r.get('controls'),r.get('pressure')))
    if r['sdlPressure']!={'limit':12,'peakBytes':12,'downloadBytes':4,'finalBytes':0}:
        raise RuntimeError(('SDL pressure coverage',r.get('sdlPressure')))
    if r['mode']!=mode or r['device']['driver']!='vulkan' or r['elapsedNs']<=0:raise RuntimeError('runtime observation')
    if mode!='clear':
        if (r['productions'],r['gpuCommits'],r['cpuCommits'],r['resets'],len(r['warnings']))!=(28,19,3,1,1):
            raise RuntimeError(('sequence coverage',r))
        if r['submitRecordNs']<=0 or r['downloadNs']<=0:raise RuntimeError('transition timing unmeasured')
    if mode=='display':
        if r['captured'] or r['ordinaryDisplayDownloadBytes']!=0:raise RuntimeError('display readback')
        return []
    expected=7 if mode=='clear' else 26
    if r['captured']!=expected:raise RuntimeError(('capture coverage',r['captured']))
    cpu=(target/'frames.cpu').read_bytes();gpu=(target/'frames.rgba').read_bytes()
    captures={};failures=[];end=0
    for frame in r['frames']:
        offset=frame['offset'];size=frame['bytes']
        if offset!=end or size!=frame['width']*frame['height']*4:raise RuntimeError('packed offset')
        a=cpu[offset:offset+size];b=gpu[offset:offset+size]
        mismatch=sum(x!=y for x,y in zip(a,b))
        if len(a)!=size or len(b)!=size or mismatch!=frame['mismatches']:raise RuntimeError('capture metadata')
        if mismatch:failures.append(frame['name'])
        captures[frame['name']]=dict(cpuSHA256=hashlib.sha256(a).hexdigest(),gpuSHA256=hashlib.sha256(b).hexdigest(),**frame)
        end+=size
    if len(cpu)!=end or len(gpu)!=end:raise RuntimeError('unconsumed capture bytes')
    (target/'verified.json').write_text(json.dumps(dict(captures=captures,failures=failures,physicalGPU=False),indent=2)+'\n')
    return failures

run('display')
failures=run('validate')
if failures:raise RuntimeError(f'CPU/GPU sequence mismatch {failures}; {output}/validate/results.json')
negative=run('clear')
if 'ordinary-2' not in negative or 'ordinary-4' not in negative:raise RuntimeError('no-clear mutation did not discriminate')
print(f'PASS gpu-history: 26 exact sequence frames, 28 one-shot source productions, two recoverable failed submissions, CPU/GPU transitions, Picture expiry, resize, pinned history fences, snapshot recovery and one warned reset; display download bytes 0; clear mutation breaks {len(negative)} frames; {output}')
