import json,shutil,subprocess,sys,tempfile
from pathlib import Path
repo=Path(__file__).resolve().parents[2]
with tempfile.TemporaryDirectory(prefix='freej-nv12-controls-') as tmp:
    root=Path(tmp)
    for name in ['tools/gpu/nv12_shader.py','tools/gpu/shaders.py','src/gpu/nv12.frag',
                 'src/gpu/nv12.frag.spv','src/gpu/nv12_shader.h','src/gpu/nv12-shader.json']:
        target=root/name;target.parent.mkdir(parents=True,exist_ok=True);shutil.copyfile(repo/name,target)
    command=[sys.executable,'-OB',str(root/'tools/gpu/nv12_shader.py')]
    def run(expected):
        result=subprocess.run(command,capture_output=True)
        if (result.returncode==0)!=expected:raise RuntimeError('optimized shader verifier ignored mutation')
    run(True)
    for name in ['src/gpu/nv12.frag','src/gpu/nv12.frag.spv','src/gpu/nv12_shader.h','src/gpu/nv12-shader.json']:
        p=root/name;original=p.read_bytes()
        p.write_bytes(original+b' altered')
        run(False);p.write_bytes(original)
    lock=root/'src/gpu/nv12-shader.json'
    original=lock.read_text();data=json.loads(original);data['compiler']='unqualified'
    lock.write_text(json.dumps(data));run(False);lock.write_text(original)
print('PASS optimized NV12 shader verification: valid + five discriminating mutations')
