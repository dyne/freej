#!/usr/bin/env python3
"""Non-skipping CPU Picture native contract, independent of the plugin provider."""
import argparse
import json
import os
from pathlib import Path
import subprocess


def check(cli, helper, root):
    root.mkdir(parents=True, exist_ok=True)
    (root/'home').mkdir(exist_ok=True)
    env = dict(os.environ, SDL_VIDEODRIVER='dummy', HOME=str(root/'home'))
    script = root / 'native-picture.js'
    contract = Path(__file__).with_name('native-picture.js').read_text()
    script.write_text('try { include(' + json.dumps(str(helper)) + ');\n' + contract +
                      '\n} catch(e) { echo("NATIVE_ERROR:" + String(e)); quit(); }\n')
    result = subprocess.run([str(cli), '--gpu', 'off', '-c', '-s', '17x9', '-j', str(script)],
                            cwd=root, env=env,
                            capture_output=True, timeout=60)
    (root / 'stdout').write_bytes(result.stdout)
    (root / 'stderr').write_bytes(result.stderr)
    rows = [v[7:] for v in result.stdout.splitlines() if v.startswith(b'NATIVE:')]
    assert result.returncode == 1 and len(rows) == 1, (result.returncode, result.stdout[-3000:], result.stderr[-1000:])
    data = json.loads(rows[0]); assert len(data['errors']) >= 16
    # Independent generator oracle at 17x9, 500 ms, seed 0x40102030.
    expected = [(64 << 24) | (((x+244+48)&255) << 16) | (((y+244+32)&255) << 8) |
                (((x//8+y//8+244+16)&1)*255) for y in range(9) for x in range(17)]
    assert data['source']['pixels'] == expected
    assert data['source']['width'] == 17 and data['source']['height'] == 9
    for solid in data['solid']:
        assert solid['width'] == 17 and solid['height'] == 9 and solid['pixels'] == [0x00123487] * 153
    expected_solid = [0x00123487, 0xff408060, 0xff408060, 0x00123487]
    assert len(data['liveSolid']) == len(expected_solid)
    for solid, expected_color in zip(data['liveSolid'], expected_solid):
        assert solid['width'] == 17 and solid['height'] == 9 and solid['pixels'] == [expected_color] * 153
    assert data['liveSolidCalls'] == [[t, t] for t in (0, .256, .256, 1, 2, 3, 4, 0)]
    assert data['calls'] == 1
    channels = lambda word: [(word >> shift) & 255 for shift in (16,8,0,24)]
    pack = lambda rgba: sum(v << shift for v,shift in zip(rgba,(16,8,0,24)))
    a = [channels(v) for v in expected]
    b = [[(x+244+128)&255,(y+244+32)&255,((x//8+y//8+244+16)&1)*255,255]
         for y in range(9) for x in range(17)]
    clip = lambda v: min(255,max(0,v))
    for kind, frame in data['operations'].items():
        oracle = []
        if kind == 'gaussian-blur':
            blurred = a
            for vertical in (False,True):
                blurred = [[(sum(blurred[min(8,max(0,y+d if vertical else y)) * 17 +
                                          min(16,max(0,x if vertical else x+d))][c] * w
                                    for d,w in ((-1,1745),(0,12894),(1,1745))) + 8192)//16384
                            for c in range(4)] for y in range(9) for x in range(17)]
            oracle = [pack(v) for v in blurred]
        else:
            for i,(p,q) in enumerate(zip(a,b)):
                x,y = i%17,i//17
                if kind == 'brightness': out = [clip(c+26) for c in p[:3]]+[p[3]]
                elif kind == 'contrast': out = [clip(128+((c-128)*384+128)//256) for c in p[:3]]+[p[3]]
                elif kind == 'saturation':
                    luma = (77*p[0]+150*p[1]+29*p[2]+128)//256
                    out = [clip(luma+((c-luma)*128+128)//256) for c in p[:3]]+[p[3]]
                elif kind == 'chroma-key':
                    distance = max(abs(c-k) for c,k in zip(p[:3],(26,51,0)))
                    coverage = 0 if distance <= 26 else min(255,((distance-26)*255+77//2)//77)
                    out = p[:3]+[(p[3]*coverage+127)//255]
                elif kind == 'crossfade': out = [(c+d+1)//2 for c,d in zip(p,q)]
                else:
                    second = {'wipe-left': x*2<17,'wipe-right':(16-x)*2<17,
                              'wipe-up':y*2<9,'wipe-down':(8-y)*2<9,
                              'luma-matte':((77*p[0]+150*p[1]+29*p[2]+128)//256)<=128}[kind]
                    out = q if second else p
                oracle.append(pack(out))
        assert frame['pixels'] == oracle, kind
    (root / 'evidence.json').write_text(json.dumps(data, indent=2)+'\n')
    example_run = subprocess.run([str(cli),'--gpu','off','-c','-s','17x9','-j','examples/native-picture.js'],
                                 cwd=helper.parent.parent,env=env,capture_output=True,timeout=30)
    (root/'example.stdout').write_bytes(example_run.stdout); (root/'example.stderr').write_bytes(example_run.stderr)
    assert example_run.returncode == 1
    frames = [json.loads(v) for v in example_run.stdout.splitlines() if v.startswith(b'{"width"') or v.startswith(b'{"height"')]
    assert len(frames) == 1 and len(frames[0]['pixels']) == 153
    assert frames[0]['pixels'][0] == 0xff2a1a1a, frames[0]['pixels'][0]
    print('PASS native Picture: generator and effect oracles, convolution and glow, shared controls, GC, depth, errors, render/dispose')


if __name__ == '__main__':
    p = argparse.ArgumentParser(); p.add_argument('cli', type=Path); p.add_argument('helper', type=Path); p.add_argument('output', type=Path)
    a = p.parse_args(); check(a.cli.resolve(), a.helper.resolve(), a.output.resolve())
