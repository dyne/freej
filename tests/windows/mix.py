"""Compare the normal Windows host and its reusable controls with frozen Linux pixels."""
import argparse
import csv
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import zlib


def png(path, width, height, pixels):
    def chunk(kind, payload):
        return struct.pack('>I', len(payload))+kind+payload+struct.pack('>I', zlib.crc32(kind+payload))
    rows = b''.join(b'\0'+pixels[y*width*4:(y+1)*width*4] for y in range(height))
    path.write_bytes(b'\x89PNG\r\n\x1a\n'+chunk(b'IHDR', struct.pack('>IIBBBBB',width,height,8,6,0,0,0))
                     +chunk(b'IDAT',zlib.compress(rows,9))+chunk(b'IEND',b''))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--freej', required=True)
    parser.add_argument('--ffmpeg', required=True)
    parser.add_argument('--scratch', type=Path, required=True)
    args = parser.parse_args()
    root = args.scratch.resolve() / 'Unicode \u00e9 \u65e5\u672c spaces'
    root.mkdir(parents=True, exist_ok=True)
    golden_path = Path(__file__).parents[1]/'mixer/linux-reference.json'
    golden = {k: bytes.fromhex(v) for k,v in json.loads(golden_path.read_text()).items()}
    # Reuse the exact original asymmetric PNG generation recipe.
    sys.dont_write_bytecode = True
    spec = importlib.util.spec_from_file_location('reference', golden_path.with_name('reference.py'))
    reference = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(reference)
    small_png = root/'overlay \u00e9.PNG'
    reference.write_png(small_png)
    overlay = root/'canvas \u65e5\u672c.png'
    pixels = bytearray(6*4*4)
    color = bytes.fromhex('00ff00ff ff00ff00 0000ff80 ffff0040 00ffffff ffffffff')
    for y in range(2):
        pixels[((y+1)*6+1)*4:((y+1)*6+4)*4] = color[y*12:(y+1)*12]
    png(overlay,6,4,pixels)

    def movie(name, width, height, rgb):
        path = root/name
        raw = path.with_suffix('.rgb')
        raw.write_bytes(bytes(rgb)*width*height*6)
        result = subprocess.run([args.ffmpeg,'-v','error','-y','-f','rawvideo','-pixel_format','rgb24',
            '-video_size',f'{width}x{height}','-framerate','5','-i',str(raw),'-c:v','ffv1',
            '-pix_fmt','bgr0',str(path)],capture_output=True,timeout=15)
        assert result.returncode == 0, result.stderr
        return path

    base = movie('base \u00e9.mkv',6,4,(255,0,0))
    second = movie('second \u65e5\u672c.mkv',4,2,(0,0,255))
    results = []

    def run(name, inputs, expected, environment=None, complete=False):
        prefix = root/name
        env = {k:v for k,v in os.environ.items() if not k.startswith('FREEJ_TEST_')}
        env.update(SDL_VIDEO_DRIVER='dummy',SDL_AUDIO_DRIVER='dummy',FREEJ_PLAYBACK_CAPTURE=str(prefix))
        if not complete:
            env['FREEJ_TEST_QUIT_MS'] = '120'
        env.update(environment or {})
        process = subprocess.run([args.freej,*map(str,inputs)],env=env,capture_output=True,timeout=8)
        prefix.with_suffix('.log').write_bytes(process.stderr)
        assert process.returncode == 0, (name,process.stderr.decode(errors='replace'))
        rows = [{k:int(v) for k,v in r.items()} for r in csv.DictReader(prefix.with_suffix('.csv').open())]
        capture = prefix.with_suffix('.rgba').read_bytes()
        assert rows and len(capture) == len(rows)*96, name
        for i,row in enumerate(rows):
            assert row['base_us'] >= 0, (name,row)
            want = expected(row) if callable(expected) else expected
            frame = capture[i*96:(i+1)*96]
            assert frame == want, (name,row['clock_us'],i,frame.hex(),want.hex())
        if complete:
            assert b'normal EOF; primary sound drained' in process.stderr, name
        results.append(dict(case=name,exit=process.returncode,frames=len(rows),
                            capture_sha256=hashlib.sha256(capture).hexdigest()))
        return rows

    placement = {'FREEJ_TEST_REFERENCE_PLACEMENT':'1'}
    for opacity in (0,128,255):
        run(f'movie-{opacity}',[base,second],golden[f'SDL-{opacity}'],
            dict(placement,FREEJ_TEST_SECOND_OPACITY=str(opacity)))
        run(f'negative-{opacity}',[base,second],golden[f'NEG-{opacity}'],
            dict(placement,FREEJ_TEST_SECOND_OPACITY=str(opacity),FREEJ_TEST_SECOND_NEG='1'))
        run(f'png-{opacity}',[base,small_png],golden[f'SRCALPHA-{opacity}'],
            dict(placement,FREEJ_TEST_OVERLAY_OPACITY=str(opacity)))
    run('hidden-png',[base,small_png],golden['outside'],dict(placement,FREEJ_TEST_OVERLAY_VISIBLE='0'))
    run('hidden-movie',[base,second],golden['outside'],dict(placement,FREEJ_TEST_SECOND_VISIBLE='0'))
    run('changing-movie',[base,second],lambda row: golden[
        'SDL-0' if row['clock_us']<200000 else 'SDL-128' if row['clock_us']<400000
        else 'SDL-255' if row['clock_us']<800000 else 'NEG-255'],
        dict(placement,FREEJ_TEST_MIX_SEQUENCE='1'),complete=True)
    run('changing-png',[base,small_png],lambda row: golden[
        'outside' if 600000<=row['clock_us']<800000 else 'SRCALPHA-255'],
        dict(placement,FREEJ_TEST_MIX_SEQUENCE='1'),complete=True)
    run('base-only',[base],golden['outside'],complete=True)
    run('base-png',[base,overlay],golden['SRCALPHA-255'],complete=True)
    half = bytearray(golden['outside'])
    for y in range(3):
        for x in range(6):
            half[(y*6+x)*4:(y*6+x+1)*4] = bytes((127,0,128,255))
    run('two-movies',[base,second],bytes(half),complete=True)
    triple = bytearray(half)
    for y in range(2):
        for x in range(3):
            foreground = color[(y*3+x)*4:(y*3+x+1)*4]
            index = ((y+1)*6+x+1)*4
            a = foreground[3]
            for c in range(3):
                triple[index+c] = (foreground[c]*a+triple[index+c]*(255-a))//255
    run('two-movies-png',[base,second,overlay],bytes(triple),complete=True)
    rows = run('resize',[base,overlay],golden['SRCALPHA-255'],{'FREEJ_TEST_RESIZE':'12x12'},complete=True)
    assert any((r['window_width'],r['window_height'],r['content_x'],r['content_y'],
                r['content_width'],r['content_height']) == (12,12,0,2,12,8) for r in rows)

    invalid = [([], 'expected BASE'), ([base,second,overlay,overlay], 'expected BASE'),
               (['--unknown'], 'unsupported option'), ([base,second,base], 'OVERLAY.png'),
               ([overlay], 'BASE movie'), ([base,root/'missing.png'], 'load PNG')]
    (root/'bad.png').write_bytes(b'not a PNG')
    invalid.append(([base,root/'bad.png'],'load PNG'))
    for index,(inputs,message) in enumerate(invalid):
        result = subprocess.run([args.freej,*map(str,inputs)],capture_output=True,timeout=5)
        assert result.returncode != 0 and message in result.stderr.decode(errors='replace'), result.stderr
        results.append(dict(case=f'invalid-{index}',exit=result.returncode))
    help_result = subprocess.run([args.freej,'-h'],capture_output=True,timeout=5)
    assert help_result.returncode == 0 and b'BASE OVERLAY.png' in help_result.stdout
    (root/'results.json').write_text(json.dumps(dict(golden_sha256=hashlib.sha256(golden_path.read_bytes()).hexdigest(),
        cases=results),indent=2)+'\n')
    print(f'windows-mix: {len(results)} cases passed; original L3 reference and Unicode forms verified; evidence {root.parent}')


if __name__ == '__main__':
    main()
