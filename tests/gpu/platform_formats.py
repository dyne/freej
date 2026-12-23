#!/usr/bin/env python3
"""Portable manifest negative controls; no native compiler or driver required."""
import copy
import hashlib
import json
from pathlib import Path
import shutil
import sys
import tempfile

sys.dont_write_bytecode = True
repo = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(repo / 'tools/gpu'))
import portable_shaders as portable

source = repo / 'src/gpu/shaders'
portable.verify(source)
count = 1
with tempfile.TemporaryDirectory(prefix='freej-portable-test-') as tmp:
    root = Path(tmp) / 'shaders'
    shutil.copytree(source, root)
    original = json.loads((root / 'portable.json').read_text())
    source_manifest = (root / 'manifest.json').read_bytes()

    def reject(manifest, reason, relock=True):
        global count
        (root / 'portable.json').write_text(json.dumps(manifest))
        source_data = json.loads(source_manifest)
        if relock:
            source_data['portable_sha256'] = portable.sha(root / 'portable.json')
        (root / 'manifest.json').write_text(json.dumps(source_data))
        try:
            portable.verify(root)
        except ValueError as error:
            assert reason in str(error), (reason, str(error))
        else:
            raise AssertionError('invalid native variant accepted: ' + reason)
        count += 1

    for backend in original['backends']:
        candidate = copy.deepcopy(original)
        candidate['backends'][backend]['shaders'].pop()
        reject(candidate, 'missing stage')
        candidate = copy.deepcopy(original)
        candidate['backends'][backend]['shaders'][1] = candidate['backends'][backend]['shaders'][2]
        reject(candidate, 'binding/layout/stage')
        candidate = copy.deepcopy(original)
        candidate['backends'][backend]['shaders'][0]['layout']['uniform_bytes'] += 16
        reject(candidate, 'binding/layout/stage')
        candidate = copy.deepcopy(original)
        candidate['backends'][backend]['shaders'][1]['bindings'] = {}
        reject(candidate, 'binding/layout/stage')
    for backend in ('metal', 'direct3d12'):
        candidate = copy.deepcopy(original)
        candidate['backends'][backend]['runtime_enabled'] = True
        reject(candidate, 'unqualified')
    # Rehashed same-stage asset substitution still violates the reviewed root lock.
    candidate = copy.deepcopy(original)
    a = root / 'texture.frag.dxil'
    original_bytes = a.read_bytes()
    a.write_bytes((root / 'solid.frag.dxil').read_bytes())
    candidate['backends']['direct3d12']['shaders'][1]['sha256'] = portable.sha(a)
    reject(candidate, 'manifest hash', relock=False)
    reject(candidate, 'DXIL retained resource bindings')
    a.write_bytes(original_bytes)
    # A vertex cannot masquerade as a pixel shader even after relocking metadata.
    a.write_bytes((root / 'quad.vert.dxil').read_bytes())
    candidate['backends']['direct3d12']['shaders'][1]['sha256'] = portable.sha(a)
    reject(candidate, 'DXIL stage')
    a.write_bytes(original_bytes)
    candidate = copy.deepcopy(original)
    msl = root / 'quad.vert.msl'
    msl.write_text(msl.read_text().replace('buffer(0)', 'buffer(1)'))
    candidate['backends']['metal']['shaders'][0]['sha256'] = portable.sha(msl)
    reject(candidate, 'MSL uniform binding')
    msl.write_bytes((source / msl.name).read_bytes())
    candidate = copy.deepcopy(original)
    msl.write_text(msl.read_text().replace('attribute(1)', 'attribute(7)'))
    candidate['backends']['metal']['shaders'][0]['sha256'] = portable.sha(msl)
    reject(candidate, 'MSL vertex semantics')
    msl.write_bytes((source / msl.name).read_bytes())
    candidate = copy.deepcopy(original)
    hlsl = root / 'texture.frag.hlsl'
    hlsl.write_bytes((root / 'solid.frag.hlsl').read_bytes())
    candidate['backends']['direct3d12']['shaders'][1]['hlsl_sha256'] = portable.sha(hlsl)
    reject(candidate, 'HLSL declared resource bindings')
    hlsl.write_bytes((source / hlsl.name).read_bytes())
    for backend, name, old, new, reason in [
            ('direct3d12', 'quad.vert.hlsl', 'position : TEXCOORD0', 'position : TEXCOORD8', 'HLSL vertex semantics'),
            ('direct3d12', 'quad.vert.hlsl', 'position : TEXCOORD0', 'position : TEXCOORD1', 'HLSL vertex semantics'),
            ('metal', 'quad.vert.msl', 'position [[attribute(0)]]', 'position [[attribute(1)]]', 'MSL vertex semantics'),
            ('direct3d12', 'present.frag.hlsl', 'packoffset(c1)', 'packoffset(c2)', 'HLSL uniform packing'),
            ('metal', 'editor.frag.msl', 'uint4 geometry;', 'uint4 geometry[2];', 'MSL uniform packing'),
            ('direct3d12', 'quad.vert.hlsl', '+ transform_scale_offset.zw', '- transform_scale_offset.zw', 'coordinate convention'),
            ('metal', 'quad.vert.msl', '+ transform.scale_offset.zw', '- transform.scale_offset.zw', 'coordinate convention')]:
        candidate = copy.deepcopy(original)
        path = root / name
        data = (source / name).read_text()
        assert old in data
        path.write_text(data.replace(old, new))
        source_name = name.rsplit('.', 1)[0]
        entry = next(s for s in candidate['backends'][backend]['shaders'] if s['source'] == source_name)
        entry['hlsl_sha256' if backend == 'direct3d12' else 'sha256'] = portable.sha(path)
        reject(candidate, reason)
        path.write_bytes((source / name).read_bytes())
    for backend, name, first, second, reason in [
            ('direct3d12', 'quad.vert.hlsl', 'TEXCOORD0', 'TEXCOORD1', 'HLSL vertex semantics'),
            ('metal', 'quad.vert.msl', 'attribute(0)', 'attribute(1)', 'MSL vertex semantics')]:
        candidate = copy.deepcopy(original)
        path = root / name
        data = (source / name).read_text()
        path.write_text(data.replace(first, 'SWAP_INPUT').replace(second, first).replace('SWAP_INPUT', second))
        entry = candidate['backends'][backend]['shaders'][0]
        entry['hlsl_sha256' if backend == 'direct3d12' else 'sha256'] = portable.sha(path)
        reject(candidate, reason)
        path.write_bytes((source / name).read_bytes())
    # Relocking metadata must not conceal changes to the production placement
    # interface's named fields, ordered slots or resource associations.
    def swap(text, first, second):
        return text.replace(first, 'SWAP_BINDING').replace(second, first).replace('SWAP_BINDING', second)
    mutations = [
        ('placement.frag.msl', lambda t:swap(t,'texture(0)','texture(1)')),
        ('placement.frag.msl', lambda t:swap(t,'sampler(0)','sampler(1)')),
        ('placement.frag.msl', lambda t:t.replace('float4 gl_FragCoord','constant Placement& extra [[buffer(1)]], float4 gl_FragCoord')),
        ('placement.frag.msl', lambda t:t.replace('int4 blend;', 'uint adjust; int4 blend;')),
        ('placement.frag.msl', lambda t:t.replace('int4 blend;\n    int4 clip;', 'int4 clip;\n    int4 blend;')),
        ('placement.vert.msl', lambda t:t.replace('[[vertex_id]]','[[instance_id]]')),
        ('placement.frag.msl', lambda t:t.replace('[[position]]','[[user(locn0)]]')),
        ('placement.frag.msl', lambda t:t.replace('[[color(0)]]','[[color(1)]]')),
        ('placement.frag.hlsl', lambda t:swap(t,'register(t0','register(t1')),
        ('placement.frag.hlsl', lambda t:swap(t,'register(s0','register(s1')),
        ('placement.frag.hlsl', lambda t:t.replace('int4 placement_blend','uint padding; int4 placement_blend')),
        ('placement.frag.hlsl', lambda t:t.replace('SV_Target0','SV_Target2'))]
    for name, mutate in mutations:
        candidate = copy.deepcopy(original)
        path = root / name
        data = (source / name).read_text()
        changed = mutate(data)
        assert changed != data
        path.write_text(changed)
        backend = 'direct3d12' if path.suffix == '.hlsl' else 'metal'
        entry = candidate['backends'][backend]['shaders'][4 if '.vert.' in name else 3]
        entry['hlsl_sha256' if backend == 'direct3d12' else 'sha256'] = portable.sha(path)
        reject(candidate, 'placement interface')
        path.write_bytes((source / name).read_bytes())
print(f'gpu-platforms-formats: {count} controls passed; 36 mapped shaders; no driver qualification inferred')
