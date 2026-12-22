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
