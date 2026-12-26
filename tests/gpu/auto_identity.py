"""Actual SDL owner properties, with a discriminating missing-identity control."""
import datetime
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

driver,parent=map(lambda p:Path(p).resolve(),sys.argv[1:]);parent.mkdir(parents=True,exist_ok=True)
out=Path(tempfile.mkdtemp(prefix='identity-',dir=parent));env=dict(os.environ,SDL_VIDEODRIVER='offscreen')
if env.get('FREEJ_GPU_TEST_ICD'):
    env.update(VK_DRIVER_FILES=env['FREEJ_GPU_TEST_ICD'],VK_ICD_FILENAMES=env['FREEJ_GPU_TEST_ICD'])
records=[]
for mode,expected in (('unpopulated',1),('normal',0)):
    command=[str(driver),str(out/(mode+'.json')),mode];started=datetime.datetime.now(datetime.timezone.utc).isoformat()
    result=subprocess.run(command,env=env,capture_output=True,timeout=20);log=out/(mode+'.log');log.write_bytes(result.stdout+result.stderr)
    records.append(dict(command=command,cwd=os.getcwd(),exit=result.returncode,expected=expected,startedAt=started,
                        observedAt=datetime.datetime.now(datetime.timezone.utc).isoformat(),log=str(log),sha256=hashlib.sha256(log.read_bytes()).hexdigest()))
    (out/'checks.json').write_text(json.dumps(records,indent=2)+'\n')
    if result.returncode==77 and not env.get('FREEJ_GPU_TEST_ICD'):sys.exit(77)
    assert result.returncode==expected,(mode,result.returncode,str(log))
    if expected:assert b'attached identity missing' in result.stderr
receipt=json.loads((out/'normal.json').read_text());assert receipt['state_ready'] and not receipt['hardware_required']
print('actual owner identity and missing observation control passed; '+str(out))
