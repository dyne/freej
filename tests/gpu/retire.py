#!/usr/bin/env python3
"""Real-fence retirement, logical payload accounting, and exact copy oracles."""
import datetime
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

driver,case,parent=sys.argv[1:]
parent=Path(parent).resolve();parent.mkdir(parents=True,exist_ok=True)
output=Path(tempfile.mkdtemp(prefix=case+'-',dir=parent))
env=dict(os.environ,SDL_VIDEODRIVER='offscreen',SDL_AUDIODRIVER='dummy',MESA_SHADER_CACHE_DISABLE='true')
forced=env.get('FREEJ_GPU_TEST_ICD')
if forced:
    if not Path(forced).is_file(): raise RuntimeError('explicit ICD unavailable')
    env.update(VK_DRIVER_FILES=forced,VK_ICD_FILENAMES=forced)
command=[str(Path(driver).resolve()),case,str(output)]
start=datetime.datetime.now(datetime.timezone.utc).isoformat()
r=subprocess.run(command,env=env,capture_output=True,timeout=120)
(output/'driver.log').write_bytes(r.stdout+r.stderr)
(output/'run.json').write_text(json.dumps(dict(command=command,cwd=os.getcwd(),exit=r.returncode,
    observedAt=start,completedAt=datetime.datetime.now(datetime.timezone.utc).isoformat(),forcedICD=forced,
    logSHA256=hashlib.sha256(r.stdout+r.stderr).hexdigest()),indent=2)+'\n')
if r.returncode==77 and not forced: sys.exit(77)
if r.returncode: raise RuntimeError(('retire driver failed',r.returncode,str(output)))
stats=json.loads((output/'result.json').read_text())
if stats['bytes'] or stats['inflight'] or stats['allocations']!=stats['releases'] or stats['fences']!=stats['fence_releases']:
    raise RuntimeError(('unretired handles',stats))
if stats['peak_bytes']>(16 if case=='budget' else 256*1024): raise RuntimeError('budget exceeded')
if stats['controls']!=dict(allocation=2,callbacks=4).get(case,1): raise RuntimeError('control count')
if case=='plateau' and (stats['frames']!=512 or stats['allocations']!=4 or stats['upload_calls']!=512):
    raise RuntimeError('changing-image plateau not exercised')
if case=='long' and (stats['frames']!=10000 or stats['upload_calls']!=10000): raise RuntimeError('long loop incomplete')
if case=='ring' and (stats['held_signals']<2 or stats['peak_inflight']!=2): raise RuntimeError('hold preconditions absent')
if case=='shared' and (stats['upload_calls']!=2 or stats['cache_hits']<3 or stats['peak_inflight']!=4): raise RuntimeError('source not shared across per-output slots')
expected={}
if case=='shared': expected={'held.rgba':(1,17,9),'last.rgba':(2,17,9)}
if case=='plateau': expected={'last.rgba':(512,17,9)}
if case=='long': expected={'last.rgba':(10000,18,9)}
captures={}
if case=='mixed':
    raw=(output/'mixed.rgba').read_bytes();oracle=bytes([34,31,71,255,17,31,71,255])
    if raw!=oracle: raise RuntimeError('mixed generation oracle')
    (output/'mixed.rgba.expected').write_bytes(oracle)
    captures['mixed.rgba']=dict(bytes=len(raw),sha256=hashlib.sha256(raw).hexdigest())
for name,(generation,w,h) in expected.items():
    oracle=bytes(c for y in range(h) for x in range(w) for c in ((generation*17+x+y*3)%256,(31+x*7)%256,(71+y*11)%256,255))
    raw=(output/name).read_bytes();(output/(name+'.expected')).write_bytes(oracle)
    if raw!=oracle: raise RuntimeError(('oracle mismatch',name))
    captures[name]=dict(bytes=len(raw),sha256=hashlib.sha256(raw).hexdigest(),first=list(raw[:4]),last=list(raw[-4:]))
(output/'verified.json').write_text(json.dumps(dict(case=case,stats=stats,captures=captures,physicalGPU=False),indent=2)+'\n')
print(f'PASS gpu-retire-{case}: {stats["controls"]} controls, {stats["frames"]} loop frames; {output}')
