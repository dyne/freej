#!/usr/bin/env python3
"""Offline asset integrity and discriminating negative controls; no toolchain."""
import importlib.util
from pathlib import Path
import hashlib
import json
import shutil
import tempfile
import sys
import struct

sys.dont_write_bytecode = True

repo = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location('shaders', repo / 'tools/gpu/shaders.py')
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)
module.verify(repo / 'src/gpu/shaders')
with tempfile.TemporaryDirectory(prefix='freej-shader-assets-') as tmp:
    root = Path(tmp) / 'shaders'
    shutil.copytree(repo / 'src/gpu/shaders', root)
    original = (root / 'quad.vert.spv').read_bytes()
    def reject(expected):
        try:
            module.verify(root)
        except ValueError as error:
            if expected not in str(error):
                raise RuntimeError(str(error))
        else:
            raise RuntimeError('invalid shader accepted: ' + expected)
    (root / 'quad.vert.spv').write_bytes(b'bad!' + original[4:])
    reject('artifact hash')
    manifest = json.loads((root / 'manifest.json').read_text())
    manifest['shaders'][0]['artifact_sha256'] = hashlib.sha256((root / 'quad.vert.spv').read_bytes()).hexdigest()
    (root / 'manifest.json').write_text(json.dumps(manifest))
    reject('SPIR-V magic')
    # A valid fragment module with its correct hash must still fail as a vertex.
    fragment = (root / 'solid.frag.spv').read_bytes()
    (root / 'quad.vert.spv').write_bytes(fragment)
    manifest['shaders'][0]['artifact_sha256'] = hashlib.sha256(fragment).hexdigest()
    (root / 'manifest.json').write_text(json.dumps(manifest))
    reject('entry point stage')
    truncated = struct.pack('<9I', 0x07230203, 0x10000, 0, 3, 0, (4 << 16) | 15, 0, 1, 0x6e69616d)
    (root / 'quad.vert.spv').write_bytes(truncated)
    manifest['shaders'][0]['artifact_sha256'] = hashlib.sha256(truncated).hexdigest()
    (root / 'manifest.json').write_text(json.dumps(manifest))
    reject('entry point name is truncated')
    (root / 'quad.vert.spv').write_bytes(original)
    manifest['shaders'][0]['artifact_sha256'] = hashlib.sha256(original).hexdigest()
    (root / 'manifest.json').write_text(json.dumps(manifest))
    with (root / 'quad.vert').open('a') as source:
        source.write('\n// changed input\n')
    reject('source hash')
print('gpu-shader-assets: 6 controls passed (valid, corrupt hash, corrupt magic, wrong stage, truncated entry, stale source)')

spec = importlib.util.spec_from_file_location('nv12', repo / 'tools/gpu/nv12_shader.py')
nv12 = importlib.util.module_from_spec(spec)
spec.loader.exec_module(nv12)
with tempfile.TemporaryDirectory(prefix='freej-nv12-assets-') as tmp:
    root = Path(tmp)
    for name in ('rgb_to_nv12.comp', 'rgb_to_nv12.comp.spv', 'rgb_to_nv12_shader.h', 'rgb_to_nv12-shader.json'):
        shutil.copyfile(repo / 'src/gpu' / name, root / name)
    def check_nv12():
        return nv12.check_asset(root, 'rgb_to_nv12', '.comp', 'compute')
    def reject_nv12(expected):
        try:
            check_nv12()
        except ValueError as error:
            if expected not in str(error):
                raise
        else:
            raise RuntimeError('invalid NV12 shader accepted: ' + expected)
    check_nv12()
    include = root / 'rgb_to_nv12_shader.h'
    include.write_bytes(include.read_bytes() + b'// stale')
    reject_nv12('lock mismatch')
    lock = root / 'rgb_to_nv12-shader.json'
    data = json.loads(lock.read_text())
    data['header'] = nv12.digest(include.read_bytes())
    lock.write_text(json.dumps(data))
    reject_nv12('embedded bytes mismatch')
    fragment = (repo / 'src/gpu/nv12.frag.spv').read_bytes()
    (root / 'rgb_to_nv12.comp.spv').write_bytes(fragment)
    data['artifact'] = nv12.digest(fragment)
    lock.write_text(json.dumps(data))
    reject_nv12('entry point stage')
print('gpu-nv12-assets: 4 controls passed (valid, stale lock, stale header, wrong stage)')

spec = importlib.util.spec_from_file_location('package_audit', repo / 'tests/ubuntu-package.py')
package = importlib.util.module_from_spec(spec)
spec.loader.exec_module(package)
with tempfile.TemporaryDirectory(prefix='freej-package-shaders-') as tmp:
    source = Path(tmp) / 'shaders'
    shutil.copytree(repo / 'src/gpu/shaders', source)
    for name in ('nv12.frag', 'nv12.frag.spv', 'nv12_shader.h', 'nv12-shader.json',
                 'rgb_to_nv12.comp', 'rgb_to_nv12.comp.spv', 'rgb_to_nv12_shader.h', 'rgb_to_nv12-shader.json'):
        shutil.copyfile(repo / 'src/gpu' / name, source.parent / name)
    library = b''.join((source / (name + '.spv')).read_bytes() for name, _, _ in module.SHADERS)
    encode = (source.parent / 'rgb_to_nv12.comp.spv').read_bytes()
    executable = (source.parent / 'nv12.frag.spv').read_bytes() + encode
    if package.embedded_shaders(library, executable, source) != len(module.SHADERS):
        raise RuntimeError('package shader inventory differs')
    def reject_package(expected, data=library, cli=executable):
        try:
            package.embedded_shaders(data, cli, source)
        except (ValueError, RuntimeError) as error:
            if expected not in str(error):
                raise RuntimeError(str(error))
        else:
            raise RuntimeError('invalid package shader accepted: ' + expected)
    blob = (source / 'editor.frag.spv').read_bytes()
    reject_package('missing embedded shader: editor.frag.spv', library.replace(blob, b''))
    reject_package('missing embedded shader: nv12.frag.spv (CLI)', cli=b'')
    reject_package('missing embedded shader: rgb_to_nv12.comp.spv (CLI)', cli=executable.removesuffix(encode))
    manifest_path = source / 'manifest.json'
    original = manifest_path.read_bytes()
    for mutation in ('schema', 'bool-schema', 'empty', 'duplicate'):
        manifest = json.loads(original)
        if mutation == 'schema': manifest['schema'] = 2
        if mutation == 'bool-schema': manifest['schema'] = True
        if mutation == 'empty': manifest['shaders'] = []
        if mutation == 'duplicate': manifest['shaders'][-1]['source'] = 'quad.vert'
        manifest_path.write_text(json.dumps(manifest))
        reject_package('shader metadata contract' if mutation == 'duplicate' else 'shader manifest schema/empty set')
        manifest_path.write_bytes(original)
    extra = source / 'unexpected.frag.spv'
    extra.write_bytes(blob)
    reject_package('shader artifact set differs from manifest')
    extra.unlink()
    shader = source / 'editor.frag.spv'
    shader.write_bytes(blob + b'altered')
    reject_package('artifact hash: editor.frag')
    shader.write_bytes(blob)
    lock_path = source.parent / 'nv12-shader.json'
    lock = json.loads(lock_path.read_text())
    lock['artifact'] = '0' * 64
    lock_path.write_text(json.dumps(lock))
    reject_package('NV12 shader lock mismatch')
print('gpu-package-shaders: 11 controls passed (complete, missing compositor/CLI bytes, schema/type, empty/duplicate/extra set, artifact hash, NV12 lock)')
