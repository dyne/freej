#!/usr/bin/env python3
"""Pinned offline GLSL regeneration and tool-free checked-in input verification."""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import tempfile

SHADERS = [('quad.vert', 'vertex', 0), ('texture.frag', 'fragment', 1), ('solid.frag', 'fragment', 0), ('placement.frag', 'fragment', 2), ('placement.vert', 'vertex', 0), ('present.frag', 'fragment', 1), ('transition.frag', 'fragment', 3), ('color.frag', 'fragment', 1), ('generate.frag', 'fragment', 0), ('blur.frag', 'fragment', 2), ('fusion.frag', 'fragment', 1), ('editor.frag', 'fragment', 3)]
COMPILER = 'Glslang Version: 11:15.2.0'
VALIDATOR = 'SPIRV-Tools v2025.1'
FLAGS = ['-V', '--target-env', 'vulkan1.0', '-e', 'main']

def sha(data):
    return hashlib.sha256(data).hexdigest()

def validate_stage(data, stage):
    if len(data) < 20 or len(data) % 4:
        raise ValueError('SPIR-V size')
    words = struct.unpack('<' + 'I' * (len(data) // 4), data)
    if words[0] != 0x07230203:
        raise ValueError('SPIR-V magic')
    entries = []
    at = 5
    while at < len(words):
        count, opcode = words[at] >> 16, words[at] & 0xffff
        if not count or at + count > len(words):
            raise ValueError('SPIR-V instruction bounds')
        if opcode == 15:
            name_bytes = data[(at + 3) * 4:(at + count) * 4]
            if count < 5 or b'\0' not in name_bytes:
                raise ValueError('SPIR-V entry point name is truncated')
            name = name_bytes.split(b'\0', 1)[0]
            entries.append((words[at + 1], name))
        at += count
    if entries != [({'vertex': 0, 'fragment': 4, 'compute': 5}[stage], b'main')]:
        raise ValueError('SPIR-V entry point stage/name')

def verify(root):
    manifest = json.loads((root / 'manifest.json').read_text())
    if (manifest['compiler'] != COMPILER or manifest['validator'] != VALIDATOR or
            manifest['flags'] != FLAGS or manifest['schema'] != 1):
        raise ValueError('shader compiler contract')
    for (name, stage, samplers), entry in zip(SHADERS, manifest['shaders'], strict=True):
        if (entry['source'], entry['stage'], entry['samplers'], entry['uniform_buffers']) != (name, stage, samplers, 1):
            raise ValueError('shader metadata contract')
        data = (root / (name + '.spv')).read_bytes()
        if sha((root / name).read_bytes()) != entry['source_sha256']:
            raise ValueError('source hash: ' + name)
        if sha(data) != entry['artifact_sha256']:
            raise ValueError('artifact hash: ' + name)
        validate_stage(data, stage)
    return manifest

def regenerate(root, compiler, validator):
    version = subprocess.check_output([compiler, '--version'], text=True).splitlines()[0]
    val_version = subprocess.check_output([validator, '--version'], text=True).splitlines()[0]
    if version != COMPILER or not val_version.startswith(VALIDATOR + ' '):
        raise ValueError('pinned compiler/validator version required: ' + version + '; ' + val_version)
    manifest = dict(schema=1, compiler=COMPILER, validator=VALIDATOR, flags=FLAGS, shaders=[])
    previous = json.loads((root / 'manifest.json').read_text()) if (root / 'manifest.json').exists() else {}
    if 'portable_sha256' in previous:
        # A no-op SPIR-V regeneration must preserve the native artifact lock.
        # Changed inputs require portable_shaders.py regeneration before use.
        manifest['portable_sha256'] = previous['portable_sha256']
    # Compilation uses stable basenames in a private directory: no checkout paths in output.
    with tempfile.TemporaryDirectory(prefix='freej-glsl-') as tmp:
        work = Path(tmp)
        for name, stage, samplers in SHADERS:
            source = (root / name).read_bytes()
            (work / name).write_bytes(source)
            subprocess.run([compiler, *FLAGS, '-o', name + '.spv', name], cwd=work, check=True)
            subprocess.run([validator, '--target-env', 'vulkan1.0', name + '.spv'], cwd=work, check=True)
            data = (work / (name + '.spv')).read_bytes()
            validate_stage(data, stage)
            manifest['shaders'].append(dict(source=name, stage=stage, samplers=samplers,
                uniform_buffers=1, source_sha256=sha(source), artifact_sha256=sha(data)))
        (work / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n', newline='\n')
        verify(work)
        # All compiler/validator operations succeeded before replacing any input.
        for name, _, _ in SHADERS:
            (root / (name + '.spv')).write_bytes((work / (name + '.spv')).read_bytes())
        (root / 'manifest.json').write_bytes((work / 'manifest.json').read_bytes())
    return verify(root)

if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path, default=Path(__file__).resolve().parents[2] / 'src/gpu/shaders')
    parser.add_argument('--regenerate', action='store_true')
    parser.add_argument('--compiler', default='glslangValidator')
    parser.add_argument('--validator', default='spirv-val')
    args = parser.parse_args()
    result = regenerate(args.root, args.compiler, args.validator) if args.regenerate else verify(args.root)
    print(json.dumps(result, sort_keys=True))
