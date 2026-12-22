#!/usr/bin/env python3
"""Real GPU draws and injected failures; explicit ICD gates never silently skip."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

driver, cli, destination = map(lambda x: Path(x).resolve(),sys.argv[1:])
destination.mkdir(parents=True,exist_ok=True)
parent=destination
destination=Path(tempfile.mkdtemp(prefix='run-',dir=parent))
(parent/'latest.json').write_text(json.dumps({'path':str(destination)})+'\n')
env=dict(os.environ, SDL_VIDEODRIVER='offscreen', MESA_SHADER_CACHE_DISABLE='true')
forced=env.get('FREEJ_GPU_TEST_ICD')
if forced:
    if not Path(forced).is_file(): raise RuntimeError('explicit test ICD does not exist')
    env.update(VK_DRIVER_FILES=forced,VK_ICD_FILENAMES=forced)
records=[]
def run(name):
    path=destination/(name+'.rgba')
    result=subprocess.run([driver,name,path],env=env,capture_output=True,text=True,timeout=20)
    output=result.stdout+result.stderr
    (destination/(name+'.log')).write_text(output)
    records.append({'case':name,'exit':result.returncode,'sha256':hashlib.sha256(path.read_bytes()).hexdigest()})
    return result.returncode,output,path.read_bytes()
code,output,pixels=run('normal')
if code == 77 and not forced:
    print('No available Vulkan device; explicit software ICD needed for qualification')
    sys.exit(77)
if code != 0 or 'draw=verified' not in output or 'used=cpu' not in output:
    raise RuntimeError(('normal offscreen draw failed',code,output))
expected=bytes(c for y in range(5) for x in range(7)
               for c in (17+23*x+3*y,31+7*x+29*y,211-19*x-11*y,255-13*x-17*y))
(destination/'expected.rgba').write_bytes(expected)
if pixels != expected: raise RuntimeError('independent 7x5 oracle mismatch')
for name,stage in [('shader','shader-create'),('target','target-create'),('channels','compare')]:
    code,output,corrupt=run(name)
    if code != 1 or 'stage='+stage not in output or 'draw=unverified' not in output:
        raise RuntimeError((name,code,output))
    if name == 'channels' and corrupt == expected: raise RuntimeError('channel mutation did not change pixels')
code,output,after=run('sequence')
if code != 0 or after != expected or 'same-process-fault-recovery=3' not in output:
    raise RuntimeError(('draw after partial failures in same process',code,output))
info=subprocess.run([cli,'--gpu=vulkan','--gpu-info'],env=env,capture_output=True,text=True,timeout=20)
output=info.stdout+info.stderr
(destination/'cli.log').write_text(output)
if info.returncode != 0 or 'draw=verified' not in output or 'used=cpu' not in output:
    raise RuntimeError(('production diagnostic failed',info.returncode,output))
live=subprocess.run([cli,'--gpu=vulkan','-j','/nonexistent/show.js'],env=env,capture_output=True,text=True,timeout=20)
output=live.stdout+live.stderr
(destination/'live.log').write_text(output)
if live.returncode != 2 or 'reason=live-rendering-unavailable' not in output or 'Initializing the FreeJ engine' in output:
    raise RuntimeError(('forced live rendering was not gated',live.returncode,output))
if forced:
    if 'adapter=software' not in output: raise RuntimeError(('forced software driver not identified',output))
    code,output,unused=run('auto')
    if code != 77 or 'hardware-required=yes' not in output or 'probed=no-device' not in output:
        raise RuntimeError(('automatic hardware requirement did not reject software',code,output))
(destination/'results.json').write_text(json.dumps(records,indent=2)+'\n')
print(f'{len(records)+2} real probe controls passed; RGBA SHA256 {hashlib.sha256(expected).hexdigest()}; artifacts {destination}')
