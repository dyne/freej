#!/usr/bin/env python3
"""Reproduce the Linux NV12 shader with the existing pinned GLSL toolchain."""
import argparse,hashlib,importlib.util,json,subprocess,tempfile
from pathlib import Path
ROOT=Path(__file__).resolve().parents[2]
spec=importlib.util.spec_from_file_location('shaders',Path(__file__).with_name('shaders.py'))
base=importlib.util.module_from_spec(spec);spec.loader.exec_module(base)
def digest(b):return hashlib.sha256(b).hexdigest()
def header(b):
    rows=[','.join('0x%02x'%n for n in b[i:i+16]) for i in range(0,len(b),16)]
    return ('#pragma once\nnamespace freej_gpu {\nalignas(4) inline constexpr unsigned char nv12_spirv[]={\n'+',\n'.join(rows)+'\n};\n}\n').encode()
def require(ok,message):
    if not ok:raise ValueError(message)
def main():
    p=argparse.ArgumentParser();p.add_argument('--regenerate',action='store_true');p.add_argument('--compiler');p.add_argument('--validator')
    a=p.parse_args();source=ROOT/'src/gpu/nv12.frag';artifact=source.with_suffix('.frag.spv')
    lock=ROOT/'src/gpu/nv12-shader.json';include=ROOT/'src/gpu/nv12_shader.h'
    if a.regenerate:
        require(subprocess.check_output([a.compiler,'--version'],text=True).splitlines()[0]==base.COMPILER,'pinned compiler required')
        require(subprocess.check_output([a.validator,'--version'],text=True).startswith(base.VALIDATOR+' '),'pinned validator required')
        with tempfile.TemporaryDirectory(prefix='freej-nv12-') as tmp:
            path=Path(tmp);(path/source.name).write_bytes(source.read_bytes())
            subprocess.run([a.compiler,*base.FLAGS,source.name,'-o','nv12.spv'],cwd=path,check=True)
            subprocess.run([a.validator,'--target-env','vulkan1.0','nv12.spv'],cwd=path,check=True)
            artifact.write_bytes((path/'nv12.spv').read_bytes())
        include.write_bytes(header(artifact.read_bytes()))
        lock.write_text(json.dumps(dict(source=digest(source.read_bytes()),artifact=digest(artifact.read_bytes()),
            header=digest(include.read_bytes()),compiler=base.COMPILER,validator=base.VALIDATOR,flags=base.FLAGS),indent=2)+'\n')
    data=json.loads(lock.read_text());base.validate_stage(artifact.read_bytes(),'fragment')
    require(data==dict(source=digest(source.read_bytes()),artifact=digest(artifact.read_bytes()),header=digest(include.read_bytes()),
        compiler=base.COMPILER,validator=base.VALIDATOR,flags=base.FLAGS),'NV12 shader lock mismatch')
    require(include.read_bytes()==header(artifact.read_bytes()),'NV12 embedded bytes mismatch')
    print('NV12 shader source, SPIR-V, embedded bytes and pinned compiler contract verified')
if __name__=='__main__':main()
