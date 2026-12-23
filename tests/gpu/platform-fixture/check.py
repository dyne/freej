"""Actual isolated draws; scalar expected bytes and complete failed receipts."""
import datetime
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

binary, driver, parent = Path(sys.argv[1]).resolve(), sys.argv[2], Path(sys.argv[3]).resolve()
require_driver=len(sys.argv)>4 and sys.argv[4]=='required'
parent.mkdir(parents=True,exist_ok=True)
root=Path(tempfile.mkdtemp(prefix='run-',dir=parent))
(parent/'latest.json').write_text(json.dumps(dict(path=str(root)))+'\n')
env=dict(os.environ)
if sys.platform.startswith('linux'):
    env['SDL_VIDEODRIVER']='offscreen'
    env['MESA_SHADER_CACHE_DISABLE']='true'
if forced:=env.get('FREEJ_GPU_TEST_ICD'):
    assert Path(forced).is_file(), 'explicit fixture ICD absent'
    env.update(VK_DRIVER_FILES=forced,VK_ICD_FILENAMES=forced)
records=[]
def scalar(case):
    # Independent byte oracle, including source-alpha floor rounding and clear.
    dx,dy=(-3,-2) if case=='crop' else (2,1)
    background=(31,67,103,149)
    output=bytearray()
    for y in range(13):
        for x in range(21):
            sx,sy=x-dx,y-dy
            pixel=background
            if 0<=sx<17 and 0<=sy<9:
                rgb=(17+11*sx+3*sy,31+7*sx+13*sy,211-9*sx-5*sy)
                alpha=sx*255//16
                pixel=tuple((value*alpha+before*(255-alpha))//255 for value,before in zip((*rgb,255),background)) if case=='alpha' else (*rgb,255)
            output.extend(pixel)
    return bytes(output)
def run(name,args):
    begin=datetime.datetime.now(datetime.timezone.utc).isoformat()
    result=subprocess.run([binary,*args],env=env,capture_output=True,timeout=20)
    output=result.stdout+result.stderr
    log=root/(name+'.log');log.write_bytes(output)
    records.append(dict(name=name,command=list(map(str,[binary,*args])),exit=result.returncode,
        observedAt=begin,completedAt=datetime.datetime.now(datetime.timezone.utc).isoformat(),
        log=log.name,log_sha256=hashlib.sha256(output).hexdigest()))
    (root/'checks.json').write_text(json.dumps(records,indent=2)+'\n')
    return result.returncode,output
code,output=run('selection',['--selection-test'])
assert code==0 and b'controls passed' in output
for requested in ('vulkan','metal','direct3d12'):
    for fault in ('missing-stage','bad-layout'):
        code,output=run(requested+'-'+fault,[requested,'corner',root/fault,fault])
        assert code==2 and b'stage=shader-interface draws=0' in output
completed_draws=0
for case in ('corner','alpha','crop'):
    code,output=run(case,[driver,case,root])
    if code==77 and not forced and not require_driver and not completed_draws:
        print('Requested isolated driver unavailable; no native draw qualification:',driver,root)
        sys.exit(77)
    assert code==0 and b'draws=1 downloads=1' in output and b'mismatches=0' in output,(case,code,output)
    actual=(root/(case+'.rgba')).read_bytes()
    expected=(root/(case+'.expected.rgba')).read_bytes()
    assert actual==expected==scalar(case) and len(actual)==21*13*4
    completed_draws+=1
for fault,case in [('channels','corner'),('origin','corner'),('crop-offset','crop')]:
    code,output=run(fault,[driver,case,root/fault,fault])
    assert code==1 and b'mismatches=0' not in output,(fault,code,output)
if sys.platform!='darwin':
    code,output=run('metal-unavailable',['metal','corner',root/'metal'])
    assert code==77 and b'driver=metal' in output and b'draws=0' in output
manifest=[dict(path=str(path.relative_to(root)),bytes=path.stat().st_size,
    sha256=hashlib.sha256(path.read_bytes()).hexdigest()) for path in sorted(root.rglob('*')) if path.is_file()]
(root/'artifacts.json').write_text(json.dumps(manifest,indent=2)+'\n')
print('isolated SDL fixture: 3 exact draws, 3 pixel mutation controls, 6 shader negatives; driver='+driver+'; artifacts '+str(root))
