"""Verify production registry plus executable filter-before-blend captures."""
import argparse
import csv
import hashlib
import json
import os
from pathlib import Path
import subprocess


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--probe', required=True)
    parser.add_argument('--stage', required=True)
    parser.add_argument('--freej', required=True)
    parser.add_argument('--ffmpeg', required=True)
    parser.add_argument('--scratch', type=Path, required=True)
    args = parser.parse_args()
    root = args.scratch.resolve()
    root.mkdir(parents=True, exist_ok=True)
    env = {k: v for k, v in os.environ.items() if not k.startswith('FREEJ_TEST_')}
    env.update(SDL_VIDEO_DRIVER='dummy', SDL_AUDIO_DRIVER='dummy', FREI0R_PATH='', FREEJ_PLUGIN_PATH='', HOME='')
    probe = subprocess.run([args.probe, args.stage], env=env, capture_output=True, timeout=60)
    (root/'registry.log').write_bytes(probe.stdout+probe.stderr)
    assert probe.returncode == 0, probe.stderr.decode(errors='replace')
    print(probe.stdout.decode(), end='')

    def movie(name, rgb):
        raw = root/(name+'.rgb')
        raw.write_bytes(bytes(rgb)*16*16*5)
        path = root/(name+'.mkv')
        result = subprocess.run([args.ffmpeg, '-v', 'error', '-y', '-f', 'rawvideo',
            '-pixel_format', 'rgb24', '-video_size', '16x16', '-framerate', '5',
            '-i', str(raw), '-c:v', 'ffv1', '-pix_fmt', 'bgr0', str(path)], capture_output=True, timeout=15)
        assert result.returncode == 0, result.stderr
        return path

    base = movie('black', (0, 0, 0))
    color = movie('asymmetric', (192, 128, 64))
    cases = []
    for name, inputs, settings, rgba in [
        ('brightness-low', [color], {'FREEJ_TEST_BASE_FILTER': 'brightness', 'FREEJ_TEST_BASE_PARAMETER': '0.25'}, (96, 64, 32, 255)),
        ('brightness-high', [color], {'FREEJ_TEST_BASE_FILTER': 'brightness', 'FREEJ_TEST_BASE_PARAMETER': '0.75'}, (224, 192, 160, 255)),
        ('filter-before-fade-low', [base, color], {'FREEJ_TEST_SECOND_FILTER': 'brightness', 'FREEJ_TEST_SECOND_PARAMETER': '0.25'}, (48, 32, 16, 255)),
        ('filter-before-fade-high', [base, color], {'FREEJ_TEST_SECOND_FILTER': 'brightness', 'FREEJ_TEST_SECOND_PARAMETER': '0.75'}, (112, 96, 80, 255)),
        ('rgba-red-canary', [color], {'FREEJ_TEST_BASE_FILTER': 'R'}, (192, 192, 192, 255)),
    ]:
        prefix = root/name
        run_env = dict(env, FREEJ_PLAYBACK_CAPTURE=str(prefix), FREEJ_TEST_QUIT_MS='180', **settings)
        run = subprocess.run([args.freej, *map(str, inputs)], env=run_env, capture_output=True, timeout=8)
        prefix.with_suffix('.log').write_bytes(run.stderr)
        assert run.returncode == 0, (name, run.stderr.decode(errors='replace'))
        rows = list(csv.DictReader(prefix.with_suffix('.csv').open()))
        data = prefix.with_suffix('.rgba').read_bytes()
        assert rows and data == bytes(rgba)*16*16*len(rows), (name, data[:4].hex(), rgba)
        cases.append(dict(case=name, frames=len(rows), sha256=hashlib.sha256(data).hexdigest(), exit=run.returncode))
    for identity, diagnostic in (('not-a-real-filter', b'unknown filter registration'),
                                 ('test_pat_B', b'not a one-input layer filter')):
        run_env = dict(env, FREEJ_TEST_BASE_FILTER=identity, FREEJ_TEST_QUIT_MS='100')
        run = subprocess.run([args.freej, str(color)], env=run_env, capture_output=True, timeout=8)
        assert run.returncode != 0 and diagnostic in run.stderr, (identity, run.returncode, run.stderr)
        cases.append(dict(case='reject-'+identity, exit=run.returncode))
    (root/'results.json').write_text(json.dumps(cases, indent=2)+'\n')
    print(f'{len(cases)} executable filter cases passed with external plugin paths empty')


if __name__ == '__main__':
    main()
