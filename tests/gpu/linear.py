#!/usr/bin/env python3
"""Byte comparisons against production callbacks, with semantic negative controls."""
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
output=Path(tempfile.mkdtemp(prefix='linear-',dir=parent))
env=dict(os.environ,SDL_VIDEODRIVER='offscreen',SDL_AUDIODRIVER='dummy',MESA_SHADER_CACHE_DISABLE='true')
forced=env.get('FREEJ_GPU_TEST_ICD')
if forced:
    if not Path(forced).is_file():raise RuntimeError('explicit ICD missing')
    env.update(VK_DRIVER_FILES=forced,VK_ICD_FILENAMES=forced)

def oracle(case):
    """Derive bytes from the input pattern and placement, independent of both native implementations."""
    operations = {
        'ADD': lambda s, d: min(255, s + d),
        'SUB': lambda s, d: max(0, s - d),
        'ABSDIFF': lambda s, d: abs(s - d),
        'MULT': lambda s, d: min(255, s * d),
    }
    operation = operations[case['mode']]
    pixels = bytearray()
    opacity = case['opacity']
    for y in range(case['height']):
        for x in range(case['width']):
            sx, sy = x - case['originX'], y - case['originY']
            covered = 0 <= sx < case['sourceWidth'] and 0 <= sy < case['sourceHeight']
            for c in range(4):
                d = (y + c * 61) % 256
                if not covered:
                    pixels.append(d)
                else:
                    s = (sx + c * 37 + (0 if case['exhaustive'] else sy * 71)) % 256
                    # Interpolate relative to the unchanged destination.
                    pixels.append(d + ((operation(s, d) - d) * opacity + 127) // 255)
    return pixels

for control in ('normal','mean','sub','mult','mask','alpha'):
    target=output/control;target.mkdir()
    command=[str(Path(driver).resolve()),str(target),control]
    start=datetime.datetime.now(datetime.timezone.utc).isoformat()
    result=subprocess.run(command,env=env,capture_output=True,timeout=100)
    log=result.stdout+result.stderr;(target/'driver.log').write_bytes(log)
    (target/'run.json').write_text(json.dumps(dict(command=command,cwd=os.getcwd(),exit=result.returncode,observedAt=start,
        completedAt=datetime.datetime.now(datetime.timezone.utc).isoformat(),logSHA256=hashlib.sha256(log).hexdigest()),indent=2)+'\n')
    if result.returncode==77 and not forced:sys.exit(77)
    if result.returncode:raise RuntimeError(f'exit {result.returncode}: {target}/driver.log')
    summary=json.loads((target/'results.json').read_text())
    if summary['frames']!=77 or len(summary['rejections'])!=387:raise RuntimeError('coverage')
    expected_copies = {'copy-only': 0, 'mixed': 1, 'retained-copy-only': 1,
                      'retained-edge-even': 2, 'clear-clipped-odd': 1}
    actual_copies = {case['case']: case['copyCommands'] for case in summary['copyControls']}
    if actual_copies != expected_copies or any(
        case['copyBytes'] != 476 * case['copyCommands'] for case in summary['copyControls']
    ): raise RuntimeError(f'full-canvas copy coverage: {actual_copies}; {target}')
    cpu=(target/'frames.cpu').read_bytes();gpu=(target/'frames.rgba').read_bytes()
    failures=[];total=0;hashes=[];independent=0
    for i,case in enumerate(summary['cases']):
        offset=case['offset'];size=case['bytes'];a=cpu[offset:offset+size];b=gpu[offset:offset+size]
        mismatch=sum(x!=y for x,y in zip(a,b))
        if len(a)!=size or len(b)!=size or mismatch!=case['mismatches']:raise RuntimeError('capture metadata')
        if mismatch:failures.append(i)
        receipt = dict(case=i,cpuSHA256=hashlib.sha256(a).hexdigest(),gpuSHA256=hashlib.sha256(b).hexdigest())
        if control == 'normal' and case['mode'] in ('ADD', 'SUB', 'ABSDIFF', 'MULT'):
            expected = oracle(case)
            if a != expected or b != expected:
                backend = 'cpu' if a != expected else 'vulkan'
                observed = a if backend == 'cpu' else b
                first = next(j for j, (want, got) in enumerate(zip(expected, observed)) if want != got)
                raise RuntimeError(f'{backend} independent oracle mismatch {case["mode"]} opacity={case["opacity"]} byte={first}: '
                                   f'{observed[first]} != {expected[first]}')
            receipt['oracleSHA256'] = hashlib.sha256(expected).hexdigest()
            independent += 1
        hashes.append(receipt)
        if mismatch and len(failures)==1:
            (target/'first.cpu').write_bytes(a);(target/'first.rgba').write_bytes(b)
        total+=size
    if total!=len(cpu) or len(cpu)!=len(gpu):raise RuntimeError('packed size')
    if control == 'normal' and independent != 28:raise RuntimeError('independent blend coverage')
    (target/'verified.json').write_text(json.dumps(dict(failures=failures,cases=hashes,bytes=total,independent=independent,cpuSHA256=hashlib.sha256(cpu).hexdigest(),
        gpuSHA256=hashlib.sha256(gpu).hexdigest(),physicalGPU=False),indent=2)+'\n')
    if (control=='normal')==bool(failures):raise RuntimeError(f'{control}: {len(failures)} mismatched frames; {target}')
    if control!='normal':
        # Every hash/mismatch remains recorded; retain the first full differing
        # frame and discard redundant large mutation streams after comparison.
        (target/'frames.cpu').unlink();(target/'frames.rgba').unlink()
print(f'PASS gpu-linear: 77 production CPU/GPU frames, 28 independent byte oracles, 11 exhaustive RGBA pair planes, '
      f'387 exact rejection controls and five semantic mutations; {output}')
