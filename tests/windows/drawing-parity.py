"""Run identical drawing commands and rollback checks on both native JS hosts."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def render(host, expected_exit, keys, scratch):
    fixture = Path(__file__).resolve().parents[2] / 'website/live/tests/vector-parity.js'
    script = scratch / 'parity.js'
    script.write_text(fixture.read_text() + """
var shared = new VectorLayer(8, 8);
shared.draw(paintParity);
verifyParity(shared.rgba("straight").pixels);
""" + Path(__file__).with_suffix('.js').read_text())
    env = dict(os.environ, SDL_VIDEO_DRIVER='dummy', SDL_AUDIO_DRIVER='dummy',
               SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy',
               FREEJ_DRAWING_COUNTS=str(scratch / 'counts.json'))
    result = subprocess.run([host, '-j', script], cwd=scratch, env=env, stdout=subprocess.PIPE,
                            timeout=20, text=True)
    lines = result.stdout.splitlines()
    if result.returncode != expected_exit or len(lines) != 3 or lines[0] != keys or lines[2] != 'PASS':
        raise RuntimeError(f'{host} failed the drawing contract (exit {result.returncode})')
    pixels = lines[1].removeprefix('PIXELS ').split(',')
    if len(pixels) != 13 * 11 * 4 or pixels[:4] != ['160', '160', '160', '255']:
        raise RuntimeError(f'{host} returned an unexpected snapshot')
    return pixels


with tempfile.TemporaryDirectory() as temp:
    # Successful quit() has different exit codes in the two hosts.
    linux = render(sys.argv[1], 1, 'width,height,stride,alpha,pixels', Path(temp))
    windows = render(sys.argv[2], 0, 'alpha,pixels,width,height,stride', Path(temp))
    if linux != windows:
        raise RuntimeError('Linux and portable Windows VectorLayer pixels differ')
    print('PASS identical pixels and atomic rollback on both hosts')
