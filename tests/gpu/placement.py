#!/usr/bin/env python3
"""Real textured draws against the live SdlScreen oracle, plus shifted sampling control."""
import datetime
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

driver, parent, *selection = sys.argv[1:]
parent = Path(parent).resolve()
parent.mkdir(parents=True, exist_ok=True)
output = Path(tempfile.mkdtemp(prefix='placement-', dir=parent))
env = dict(os.environ, SDL_VIDEODRIVER='offscreen', SDL_AUDIODRIVER='dummy', MESA_SHADER_CACHE_DISABLE='true')
forced = env.get('FREEJ_GPU_TEST_ICD')
if forced:
    if not Path(forced).is_file(): raise RuntimeError('explicit ICD unavailable')
    env.update(VK_DRIVER_FILES=forced, VK_ICD_FILENAMES=forced)

def run(mode):
    target = output / mode
    target.mkdir()
    command = [str(Path(driver).resolve()), str(target), mode]
    start = datetime.datetime.now(datetime.timezone.utc).isoformat()
    result = subprocess.run(command, env=env, capture_output=True, timeout=30)
    log = result.stdout + result.stderr
    (target/'driver.log').write_bytes(log)
    (target/'run.json').write_text(json.dumps(dict(command=command, cwd=os.getcwd(), exit=result.returncode,
        observedAt=start, completedAt=datetime.datetime.now(datetime.timezone.utc).isoformat(),
        forcedICD=forced, logSHA256=hashlib.sha256(log).hexdigest()), indent=2)+'\n')
    if result.returncode == 77 and not forced:
        print('Vulkan unavailable; software ICD required for qualification')
        sys.exit(77)
    if result.returncode: raise RuntimeError(f'driver exit {result.returncode}: {target}/driver.log')
    if mode in ('svg-reuse', 'svg-motion'):
        print(log.decode().strip())
        print(f'SVG captures: {target}')
        return []
    summary = json.loads((target/'results.json').read_text())
    if summary['frames'] != 20 or summary['texturedDraws'] != 18 or summary['fallbacks'] != 4 or summary['controls'] != 9:
        raise RuntimeError(('coverage', summary))
    captures = {}
    failures = []
    for case in summary['cases']:
        name = case['name']
        cpu = (target/(name+'.cpu')).read_bytes()
        record = dict(cpuSHA256=hashlib.sha256(cpu).hexdigest(), **case)
        if 'cpuReason' not in case:
            gpu = (target/(name+'.rgba')).read_bytes()
            mismatches = sum(a != b for a,b in zip(cpu,gpu))
            if len(cpu) != 31*23*4 or len(gpu) != len(cpu) or mismatches != case['mismatches']:
                raise RuntimeError(('capture metadata',name))
            record['gpuSHA256'] = hashlib.sha256(gpu).hexdigest()
            if mismatches: failures.append(name)
        captures[name] = record
    (target/'verified.json').write_text(json.dumps(dict(captures=captures, mismatchedCases=failures,
        physicalGPU=False, qualification='actual Vulkan via selected ICD; no hardware claim'), indent=2)+'\n')
    return failures

if selection in (['svg-reuse'], ['svg-motion']):
    run(selection[0])
    sys.exit(0)
if selection:
    raise ValueError(f'unknown placement selection {selection}')
failures = run('normal')
if failures: raise RuntimeError(f'CPU/GPU mismatch {failures}; {output}/normal/results.json')
negative = run('shift')
if 'odd-corners' not in negative or 'rotate37' not in negative:
    raise RuntimeError('pixel-center negative control did not discriminate')
print(f'PASS gpu-placement: 20 exact live-CPU captures (18 textured draws, 2 clear-only), 4 explicit CPU selections, 9 admission controls; shifted sampling rejects {len(negative)} cases; {output}')
