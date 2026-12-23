"""A previously built fixture cannot hide missing or changed native inputs."""
import datetime
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

repo=Path(sys.argv[1]).resolve()
parent=Path(sys.argv[2]).resolve()
parent.mkdir(parents=True,exist_ok=True)
root=Path(tempfile.mkdtemp(prefix='run-',dir=parent))
source=root/'source'
files=['cmake/PlatformFixture.cmake','cmake/ShaderAssets.cmake',
    'src/gpu/shader_registry.h','src/gpu/shader_registry.cpp','src/gpu/portable_registry.h',
    'src/gpu/portable_registry.cpp','src/gpu/placement_pipeline.h',
    'tools/gpu/shaders.py','tools/gpu/portable_shaders.py']
files += [str(p.relative_to(repo)) for p in (repo/'src/gpu/shaders').iterdir() if p.is_file()]
files += [str(p.relative_to(repo)) for p in (repo/'tests/gpu/platform-fixture').iterdir() if p.is_file()]
for name in files:
    target=source/name;target.parent.mkdir(parents=True,exist_ok=True)
    shutil.copyfile(repo/name,target)
records=[]
def run(name,command):
    begin=datetime.datetime.now(datetime.timezone.utc).isoformat()
    result=subprocess.run(list(map(str,command)),capture_output=True,timeout=60)
    output=result.stdout+result.stderr
    log=root/(name+'.log');log.write_bytes(output)
    records.append(dict(name=name,command=list(map(str,command)),exit=result.returncode,observedAt=begin,
        completedAt=datetime.datetime.now(datetime.timezone.utc).isoformat(),log=log.name,
        sha256=hashlib.sha256(output).hexdigest()))
    (root/'checks.json').write_text(json.dumps(records,indent=2)+'\n')
    return result.returncode,output
build=root/'build'
command=['cmake','-S',source/'tests/gpu/platform-fixture','-B',build]
if shutil.which('ninja'):command+=['-G','Ninja']
code,output=run('configure',command);assert code==0,output[-1000:]
code,output=run('build',['cmake','--build',build,'--parallel','2']);assert code==0,output[-1000:]
binary=build/('gpu-platform-fixture.exe' if sys.platform=='win32' else 'gpu-platform-fixture')
code,output=run('selection',[binary,'--selection-test']);assert code==0,output[-1000:]
identity=hashlib.sha256(binary.read_bytes()).hexdigest()
path=source/'src/gpu/shaders/placement.frag.msl'
original=path.read_bytes();path.unlink()
code,output=run('missing',['cmake','--build',build,'--parallel','2'])
assert code!=0 and b'placement.frag.msl' in output,output[-1000:]
path.write_bytes(original.replace(b'buffer(0)',b'buffer(7)'))
code,output=run('changed',['cmake','--build',build,'--parallel','2'])
assert code!=0 and b'portable artifact hash' in output,output[-1000:]
(root/'summary.json').write_text(json.dumps(dict(controls=3,binary_sha256=identity,
    input_sha256={name:hashlib.sha256((repo/name).read_bytes()).hexdigest() for name in files}),indent=2)+'\n')
# Keep receipts; copied sources and build products have no remaining consumers.
shutil.rmtree(source);shutil.rmtree(build)
print('fixture input controls: valid build, missing native input and altered native input rejected; receipts '+str(root))
