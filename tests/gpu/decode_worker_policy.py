import os,subprocess,sys,tempfile
from pathlib import Path
script=Path(__file__).with_name('decode_worker.py')
with tempfile.TemporaryDirectory(prefix='freej-nv12-policy-') as tmp:
    env=dict(os.environ,PATH=str(Path(tmp)/'empty'))
    env.pop('FREEJ_GPU_TEST_ICD',None)
    command=[sys.executable,str(script),'/unused/driver',tmp]
    result=subprocess.run(command,env=env,capture_output=True)
    if result.returncode!=77:raise RuntimeError('missing unforced Xvfb did not skip')
    env['FREEJ_GPU_TEST_ICD']='/unused/explicit-icd'
    result=subprocess.run(command,env=env,capture_output=True)
    if result.returncode==0 or result.returncode==77 or b'forced NV12 worker verification requires Xvfb' not in result.stderr:
        raise RuntimeError('missing forced Xvfb did not fail')
print('PASS unavailable Xvfb: unforced skip, forced failure')
