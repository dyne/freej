#!/usr/bin/env python3
"""Offline native variants; ordinary verification never invokes a compiler."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import struct
import subprocess
import tempfile

import shaders

CROSS_SHA = '5ceac6695a71cb51a4c0cc9a0177aab4140ec6d6576236aea83a1b9ed1417ac0'
DXC_SHA = '32d5dd277688863a94bbf36664505dbb84cffc8b744886e15cd3d0b36ba892e6'
DXCOMPILER_SHA = '52876ddc5f6ebbb1e7004c588c36f9751267d0833df154eefe7941576b96a637'
SIZES = [16, 16, 16, 80, 16, 32, 16, 32, 16, 64, 272, 32]
CONVENTIONS = dict(origin='top-left', depth='zero-to-one', vertex_semantics='TEXCOORD',
                   uniform_layout='std140-vec4-slots', matrices='none')
UMUL = '''// Exact unsigned 32x32 multiply; no shader int64 capability required.
void umulExtended(uint a, uint b, out uint high, out uint low)
{
    uint a0 = a & 65535u, a1 = a >> 16u;
    uint b0 = b & 65535u, b1 = b >> 16u;
    uint w0 = a0 * b0;
    uint t = a1 * b0 + (w0 >> 16u);
    uint w1 = t & 65535u, w2 = t >> 16u;
    w1 += a0 * b1;
    high = a1 * b1 + w2 + (w1 >> 16u);
    low = (w1 << 16u) | (w0 & 65535u);
}
'''


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def layout(index, stage, samplers):
    return dict(uniform_bytes=SIZES[index], uniform_binding=0,
                uniform_set=1 if stage == 'vertex' else 3,
                sampler_set=0 if stage == 'vertex' else 2,
                sampler_bindings=list(range(samplers)),
                storage_buffers=0, storage_textures=0,
                vertex_inputs=[dict(location=0, type='vec2'), dict(location=1, type='vec2')]
                if index == 0 else [])


def bindings(backend, stage, samplers):
    uniform_set = 1 if stage == 'vertex' else 3
    resource_set = 0 if stage == 'vertex' else 2
    if backend == 'vulkan':
        return dict(uniforms=[dict(set=uniform_set, binding=0)],
                    combined_samplers=[dict(set=resource_set, binding=n) for n in range(samplers)])
    if backend == 'direct3d12':
        return dict(uniforms=[dict(space=uniform_set, register='b0')],
                    textures=[dict(space=resource_set, register='t'+str(n)) for n in range(samplers)],
                    samplers=[dict(space=resource_set, register='s'+str(n)) for n in range(samplers)])
    return dict(buffers=[0], textures=list(range(samplers)), samplers=list(range(samplers)))


def uniform_members(text, language):
    # These reviewed shaders use only vec4 slots, including fixed vec4 arrays.
    pattern = r'uniform\s+\w+\s*\{([^}]+)\}' if language == 'glsl' else (
        r'cbuffer\s+\w+[^{}]*\{([^}]+)\}' if language == 'hlsl' else r'struct\s+\w+\s*\{([^}]+)\}')
    if language == 'msl':
        block = re.search(r'constant\s+(\w+)&\s+\w+\s*\[\[buffer\(0\)\]\]', text).group(1)
        pattern = r'struct\s+' + block + r'\s*\{([^}]+)\}'
    body = re.search(pattern, re.sub(r'//[^\n]*', '', text)).group(1)
    members = re.findall(r'\b(vec4|ivec4|uvec4|float4|int4|uint4)\s+\w+\s*(?:\[(\d+)\])?', body)
    types = dict(vec4='float4', ivec4='int4', uvec4='uint4')
    return [(types.get(kind, kind), int(length or 1)) for kind, length in members]


def vertex_contract(text, language, index):
    # Check field-to-input association, not merely the set of occupied indices.
    if language == 'hlsl':
        body = re.search(r'struct SPIRV_Cross_Input\s*\{([^}]+)\}', text).group(1)
        expected = [('float2', 'position', 'TEXCOORD0'), ('float2', 'texcoord', 'TEXCOORD1')] if index == 0 else [('uint', 'gl_VertexIndex', 'SV_VertexID')]
        if re.findall(r'(\w+)\s+(\w+)\s*:\s*(\w+)\s*;', body) != expected:
            raise ValueError('HLSL vertex semantics')
        operand = 'position' if index == 0 else 'uv'
        expression = f'float4(({operand} * transform_scale_offset.xy) + transform_scale_offset.zw, 0.0f, 1.0f)'
        assignments = re.findall(r'(?<![.\w])gl_Position\s*=\s*([^;]+);', text)
    else:
        if index == 0:
            body = re.search(r'struct main0_in\s*\{([^}]+)\}', text).group(1)
            if re.findall(r'(\w+)\s+(\w+)\s*\[\[attribute\((\d+)\)\]\]\s*;', body) != [('float2', 'position', '0'), ('float2', 'texcoord', '1')]:
                raise ValueError('MSL vertex semantics')
        operand = 'in.position' if index == 0 else 'out.uv'
        expression = f'float4(({operand} * transform.scale_offset.xy) + transform.scale_offset.zw, 0.0, 1.0)'
        assignments = re.findall(r'out.gl_Position\s*=\s*([^;]+);', text)
    if assignments != [expression]:
        raise ValueError('native vertex coordinate convention')
    if re.search(r'gl_Position\.[xyzw]+\s*[-+*/]?=', text):
        raise ValueError('native vertex coordinate mutation')


def placement_interface(text, language, stage):
    compact = lambda value: re.sub(r'\s+', '', value)
    if language == 'msl':
        block = 'Transform' if stage == 'vertex' else 'Placement'
        expected = 'float4 scale_offset;' if stage == 'vertex' else 'int4 origin_mode_flip; int4 _inverse; int4 base_size; int4 blend; int4 clip;'
        body = re.search(r'struct '+block+r'\s*\{([^}]+)\}', text)
        output = re.search(r'struct main0_out\s*\{([^}]+)\}', text)
        expected_output = 'float2 uv [[user(locn0)]]; float4 gl_Position [[position]];' if stage == 'vertex' else 'float4 pixel [[color(0)]];'
        signature = re.search(r'\b'+stage+r' main0_out main0\((.*?)\)\s*\{', text, re.S)
        expected_signature = ('constant Transform& transform [[buffer(0)]], uint gl_VertexIndex [[vertex_id]]' if stage == 'vertex' else
            'constant Placement& placement [[buffer(0)]], texture2d<float> image [[texture(0)]], texture2d<float> previous [[texture(1)]], sampler imageSmplr [[sampler(0)]], sampler previousSmplr [[sampler(1)]], float4 gl_FragCoord [[position]]')
        if (not body or compact(body.group(1)) != compact(expected) or not output or
                compact(output.group(1)) != compact(expected_output) or not signature or
                compact(signature.group(1)) != compact(expected_signature)):
            raise ValueError('MSL placement interface')
    else:
        block = 'Transform' if stage == 'vertex' else 'Placement'
        expected = ('float4 transform_scale_offset : packoffset(c0);' if stage == 'vertex' else
            'int4 placement_origin_mode_flip : packoffset(c0); int4 placement_inverse : packoffset(c1); int4 placement_base_size : packoffset(c2); int4 placement_blend : packoffset(c3); int4 placement_clip : packoffset(c4);')
        body = re.search(r'cbuffer '+block+r'[^{}]*\{([^}]+)\}', text)
        inputs = re.search(r'struct SPIRV_Cross_Input\s*\{([^}]+)\}',text)
        output = re.search(r'struct SPIRV_Cross_Output\s*\{([^}]+)\}',text)
        expected_input = 'uint gl_VertexIndex : SV_VertexID;' if stage == 'vertex' else 'float2 uv : TEXCOORD0; float4 gl_FragCoord : SV_Position;'
        expected_output = 'float2 uv : TEXCOORD0; float4 gl_Position : SV_Position;' if stage == 'vertex' else 'float4 pixel : SV_Target0;'
        resources = re.findall(r'(?:Texture2D<float4>|SamplerState)\s+\w+\s*:\s*register\([^;]+;',text)
        expected_resources = [] if stage == 'vertex' else ['Texture2D<float4> image : register(t0, space2);', 'SamplerState _image_sampler : register(s0, space2);', 'Texture2D<float4> previous : register(t1, space2);', 'SamplerState _previous_sampler : register(s1, space2);']
        if (not body or compact(body.group(1)) != compact(expected) or not inputs or
                compact(inputs.group(1)) != compact(expected_input) or not output or
                compact(output.group(1)) != compact(expected_output) or
                list(map(compact,resources)) != list(map(compact,expected_resources))):
            raise ValueError('HLSL placement interface')


def dxil_stage(data, stage, samplers=None, sampled=False):
    # DXIL program header encodes shader kind in the high 16 bits.
    if len(data) < 32 or data[:4] != b'DXBC':
        raise ValueError('DXIL container')
    size, count = struct.unpack_from('<II', data, 24)
    if size != len(data) or count > (len(data) - 32) // 4:
        raise ValueError('DXIL container bounds')
    found = 0
    resources = None
    for offset in struct.unpack_from('<' + 'I' * count, data, 32):
        if offset + 8 > len(data):
            raise ValueError('DXIL part bounds')
        length = struct.unpack_from('<I', data, offset + 4)[0]
        if offset + 8 + length > len(data):
            raise ValueError('DXIL part size')
        if data[offset:offset+4] == b'DXIL':
            if length < 24 or data[offset+16:offset+20] != b'DXIL':
                raise ValueError('DXIL program')
            version = struct.unpack_from('<I', data, offset + 8)[0]
            if version >> 16 != (1 if stage == 'vertex' else 0):
                raise ValueError('DXIL stage')
            found += 1
        if data[offset:offset+4] == b'PSV0':
            part = data[offset+8:offset+8+length]
            if len(part) < 4:
                raise ValueError('DXIL resource bounds')
            start = 4 + struct.unpack_from('<I', part)[0]
            if start + 8 > len(part):
                raise ValueError('DXIL resource bounds')
            number, stride = struct.unpack_from('<II', part, start)
            if stride != 24 or start + 8 + number * stride > len(part):
                raise ValueError('DXIL resource bounds')
            resources = sorted(struct.unpack_from('<IIII', part, start+8+n*stride) for n in range(number))
    if found != 1:
        raise ValueError('DXIL program missing')
    if samplers is not None:
        resource_set = 0 if stage == 'vertex' else 2
        expected = [(2, 1 if stage == 'vertex' else 3, 0, 0)]
        expected += [(3, resource_set, n, n) for n in range(samplers)]
        if sampled:
            expected += [(1, resource_set, n, n) for n in range(samplers)]
        if resources != sorted(expected):
            raise ValueError('DXIL retained resource bindings')


def verify(root):
    source = shaders.verify(root)
    manifest = json.loads((root / 'portable.json').read_text())
    if sha(root / 'portable.json') != source.get('portable_sha256'):
        raise ValueError('portable manifest hash')
    if manifest['schema'] != 1 or manifest['conventions'] != CONVENTIONS:
        raise ValueError('portable layout conventions')
    if manifest['toolchain'] != dict(spirv_cross=CROSS_SHA, dxc=DXC_SHA, dxcompiler=DXCOMPILER_SHA):
        raise ValueError('portable toolchain')
    if set(manifest['backends']) != {'vulkan', 'direct3d12', 'metal'}:
        raise ValueError('portable backend table')
    for backend, suffix, entrypoint, status in [('vulkan', 'spv', 'main', 'compiled'),
            ('direct3d12', 'dxil', 'main', 'compiled'), ('metal', 'msl', 'main0', 'source')]:
        variant = manifest['backends'][backend]
        if variant['format'] != suffix or variant['status'] != status:
            raise ValueError('portable format status')
        if variant['runtime_enabled'] != (backend == 'vulkan'):
            raise ValueError('unqualified native backend enabled')
        entries = variant['shaders']
        if len(entries) != len(shaders.SHADERS):
            raise ValueError('portable missing stage')
        for i, ((name, stage, samplers), item) in enumerate(zip(shaders.SHADERS, entries, strict=True)):
            expected = dict(source=name, stage=stage, entrypoint=entrypoint,
                            samplers=samplers, uniform_buffers=1, layout=layout(i, stage, samplers),
                            input_sha256=source['shaders'][i]['artifact_sha256'],
                            bindings=bindings(backend, stage, samplers),
                            artifact=name + '.' + suffix)
            if any(item.get(k) != v for k, v in expected.items()):
                raise ValueError('portable binding/layout/stage: ' + name)
            path = root / item['artifact']
            if not path.is_file() or sha(path) != item['sha256']:
                raise ValueError('portable artifact hash: ' + name)
            if suffix == 'dxil':
                dxil_stage(path.read_bytes(), stage, samplers, name == 'texture.frag')
                hlsl = root / (name + '.hlsl')
                if sha(hlsl) != item['hlsl_sha256']:
                    raise ValueError('HLSL source hash')
                if name == 'editor.frag' and not hlsl.read_text().startswith(UMUL):
                    raise ValueError('HLSL unsigned multiply contract')
                declarations = sorted(re.findall(r'register\(([bst]\d+), space(\d+)\)', hlsl.read_text()))
                expected_registers = [('b0', str(1 if stage == 'vertex' else 3))]
                expected_registers += [(kind+str(n), str(0 if stage == 'vertex' else 2))
                                       for kind in ('s', 't') for n in range(samplers)]
                if declarations != sorted(expected_registers):
                    raise ValueError('HLSL declared resource bindings')
                if stage == 'vertex':
                    vertex_contract(hlsl.read_text(), 'hlsl', i)
                if name in ('placement.vert', 'placement.frag'):
                    placement_interface(hlsl.read_text(), 'hlsl', stage)
                members = uniform_members((root / name).read_text(), 'glsl')
                offsets, slot = [], 0
                for _, length in members:
                    offsets.append(slot)
                    slot += length
                if (uniform_members(hlsl.read_text(), 'hlsl') != members or
                        list(map(int, re.findall(r'packoffset\(c(\d+)\)', hlsl.read_text()))) != offsets or
                        slot * 16 != SIZES[i]):
                    raise ValueError('HLSL uniform packing')
            if suffix == 'msl':
                text = path.read_text()
                if not re.search(r'\b' + stage + r'\s+main0_out\s+main0\(', text):
                    raise ValueError('MSL entry/stage')
                if '[[buffer(0)]]' not in text:
                    raise ValueError('MSL uniform binding')
                attributes = sorted(map(int, re.findall(r'\[\[attribute\((\d+)\)\]\]', text)))
                if attributes != ([0, 1] if i == 0 else []):
                    raise ValueError('MSL vertex semantics')
                if stage == 'vertex':
                    vertex_contract(text, 'msl', i)
                if name in ('placement.vert', 'placement.frag'):
                    placement_interface(text, 'msl', stage)
                if uniform_members(text, 'msl') != uniform_members((root / name).read_text(), 'glsl'):
                    raise ValueError('MSL uniform packing')
                for resource in ('texture', 'sampler'):
                    if sorted(set(map(int, re.findall(r'\[\[' + resource + r'\((\d+)\)\]\]', text)))) != list(range(samplers)):
                        raise ValueError('MSL resource binding')
    return manifest


def regenerate(root, cross, dxc):
    cross, dxc = Path(cross).resolve(), Path(dxc).resolve()
    if (sha(cross), sha(dxc), sha(dxc.parent.parent / 'lib/libdxcompiler.so')) != (CROSS_SHA, DXC_SHA, DXCOMPILER_SHA):
        raise ValueError('pinned native compiler bytes required')
    source = shaders.verify(root)
    manifest = dict(schema=1, conventions=CONVENTIONS,
                    toolchain=dict(spirv_cross=CROSS_SHA, dxc=DXC_SHA, dxcompiler=DXCOMPILER_SHA), backends={})
    for backend, suffix, status in [('vulkan', 'spv', 'compiled'), ('direct3d12', 'dxil', 'compiled'), ('metal', 'msl', 'source')]:
        manifest['backends'][backend] = dict(format=suffix, status=status,
                                            runtime_enabled=backend == 'vulkan', shaders=[])
    with tempfile.TemporaryDirectory(prefix='freej-portable-') as tmp:
        work = Path(tmp)
        for i, (name, stage, samplers) in enumerate(shaders.SHADERS):
            spv = root / (name + '.spv')
            reflection = json.loads(subprocess.check_output([cross, spv, '--reflect']))
            ubo = reflection['ubos']
            expected = layout(i, stage, samplers)
            if len(ubo) != 1 or (ubo[0]['block_size'], ubo[0]['set'], ubo[0]['binding']) != (SIZES[i], expected['uniform_set'], 0):
                raise ValueError('reflected uniform layout')
            if sorted((t['set'], t['binding']) for t in reflection.get('textures', [])) != [(expected['sampler_set'], n) for n in range(samplers)]:
                raise ValueError('reflected sampler bindings')
            if stage == 'vertex' and [dict(location=t['location'], type=t['type']) for t in reflection.get('inputs', [])] != expected['vertex_inputs']:
                raise ValueError('reflected vertex semantics')
            for suffix, flags in [('hlsl', ['--hlsl', '--shader-model', '60']), ('msl', ['--msl', '--msl-version', '20100'])]:
                text = subprocess.check_output([cross, spv, *flags])
                text = ('\n'.join(line.rstrip() for line in text.decode().splitlines()).rstrip() + '\n').encode()
                if suffix == 'hlsl' and name == 'editor.frag':
                    text = UMUL.encode() + text
                (work / (name + '.' + suffix)).write_bytes(text)
            subprocess.run([dxc, '-T', 'vs_6_0' if stage == 'vertex' else 'ps_6_0',
                            '-E', 'main', '-Ges', '-O3', '-Fo', name + '.dxil', name + '.hlsl'], cwd=work, check=True)
            for backend, suffix in [('vulkan', 'spv'), ('direct3d12', 'dxil'), ('metal', 'msl')]:
                path = spv if suffix == 'spv' else work / (name + '.' + suffix)
                entry = dict(source=name, stage=stage,
                    entrypoint='main0' if suffix == 'msl' else 'main', samplers=samplers,
                    uniform_buffers=1, layout=expected, input_sha256=sha(spv),
                    bindings=bindings(backend, stage, samplers),
                    artifact=path.name, sha256=sha(path))
                if suffix == 'dxil':
                    entry['hlsl_sha256'] = sha(work / (name + '.hlsl'))
                manifest['backends'][backend]['shaders'].append(entry)
        generated = list(work.iterdir())
        for name, _, _ in shaders.SHADERS:
            for suffix in ('', '.spv'):
                (work / (name + suffix)).write_bytes((root / (name + suffix)).read_bytes())
        (work / 'portable.json').write_text(json.dumps(manifest, indent=2) + '\n', newline='\n')
        source['portable_sha256'] = sha(work / 'portable.json')
        (work / 'manifest.json').write_text(json.dumps(source, indent=2) + '\n', newline='\n')
        verify(work)
        # Publish only after every stage compiled and all contracts verified.
        for path in generated + [work / 'portable.json', work / 'manifest.json']:
            (root / path.name).write_bytes(path.read_bytes())
    return verify(root)


def emit_header(root, output):
    manifest = verify(root)
    lines = ['// Generated from verified portable.json; fixture only.', '#pragma once',
             'namespace freej::gpu::portable_embedded {']
    for backend, suffix, format_name in [('metal','msl','MSL'), ('direct3d12','dxil','DXIL')]:
        entries = manifest['backends'][backend]['shaders']
        for i, entry in enumerate(entries):
            data = (root / entry['artifact']).read_bytes()
            lines.append('alignas(4) static const unsigned char '+suffix+'_'+str(i)+'[] = {'+
                         ','.join(str(byte) for byte in data)+(',0' if suffix == 'msl' else '')+'};')
        lines.append('static const ShaderAsset '+suffix+'[] = {')
        for i, entry in enumerate(entries):
            data = (root / entry['artifact']).read_bytes()
            lines.append('{"'+entry['source']+'", [] { SDL_GPUShaderCreateInfo info{};'+
                'info.code='+suffix+'_'+str(i)+'; info.code_size='+str(len(data))+';'+
                'info.entrypoint="'+entry['entrypoint']+'"; info.format=SDL_GPU_SHADERFORMAT_'+format_name+';'+
                'info.stage=SDL_GPU_SHADERSTAGE_'+entry['stage'].upper()+';'+
                'info.num_samplers='+str(entry['samplers'])+'; info.num_uniform_buffers=1; return info; }()},')
        lines.append('};')
    lines.append('}')
    output.parent.mkdir(parents=True,exist_ok=True)
    output.write_text('\n'.join(lines)+'\n',newline='\n')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path, default=Path(__file__).resolve().parents[2] / 'src/gpu/shaders')
    parser.add_argument('--regenerate', action='store_true')
    parser.add_argument('--spirv-cross', default='spirv-cross')
    parser.add_argument('--dxc', default='dxc')
    parser.add_argument('--header', type=Path, help='Emit verified fixture-only native assets without a compiler')
    args = parser.parse_args()
    result = regenerate(args.root, args.spirv_cross, args.dxc) if args.regenerate else verify(args.root)
    if args.header:
        emit_header(args.root,args.header)
    print('portable shaders verified: 12 SPIR-V, 12 DXIL, 12 MSL; native runtime qualification pending')
