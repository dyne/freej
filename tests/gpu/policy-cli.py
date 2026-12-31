#!/usr/bin/env python3
"""Exercise the production CLI without opening a show or a window."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

binary, compiled, *drivers = sys.argv[1:]
count = 0
environment = dict(os.environ, VK_DRIVER_FILES='/nonexistent/freej-policy-icd.json',
                   VK_ICD_FILENAMES='/nonexistent/freej-policy-icd.json',
                   SDL_VIDEO_DRIVER='offscreen', SDL_VIDEODRIVER='offscreen')

def run(args, status, *tokens):
    global count
    result = subprocess.run([binary, *args], env=environment, capture_output=True, text=True, timeout=10)
    output = result.stdout + result.stderr
    if result.returncode != status:
        raise RuntimeError((args, result.returncode, output))
    for token in tokens:
        if token not in output:
            raise RuntimeError((args, token, output))
    for forbidden in ('Scheduler:', 'Initializing the FreeJ engine', 'javascript parser initialized'):
        if forbidden in output:
            raise RuntimeError((args, forbidden, output))
    count += 1
    return output

run(['--gpu-info'], 0, 'compiled=' + compiled, 'requested=auto', 'used=cpu')
run(['--gpu=off', '--gpu-info'], 0, 'reason=off')
output = run(['--gpu=auto', '--gpu-info'], 0, 'requested=auto', 'used=cpu')
if compiled == 'vulkan':
    if not any('reason='+reason in output for reason in ('no-device','missing-loader')):
        raise RuntimeError(('invalid ICD or absent loader was not diagnosed',output))
elif 'reason=compiled-out' not in output:
    raise RuntimeError(('disabled backend was not diagnosed',output))
run(['--gpu=vulkan', '--gpu-info'], 2, 'requested=vulkan', 'used=cpu')
run(['--gpu', 'vulkan', '--gpu-info'], 2, 'requested=vulkan', 'used=cpu')
for backend in ('metal', 'direct3d12'):
    run(['--gpu=' + backend, '--gpu-info'], 2, backend, 'unavailable:', 'offline shader assets only')
for args in (['--gpu=bogus'], ['--gpu'], ['--gpu='], ['--gpu-info=yes'],
             ['--gpu=off', '--gpu=auto'], ['--gp=off'],
             ['--gpu-info', '--scheduler=bad'],
             ['--gpu-info', '--scheduler=live', '--scheduler=live']):
    run(args, 2, 'GPU startup:')
for args in (['-S', 'soft', '--gpu=vulkan'], ['--gpu=vulkan', '-S', 'soft'],
             ['--gpu=vulkan', '-g'], ['--gpu=vulkan', '--scheduler=timeline']):
    run(args, 2, 'reason=incompatible')
run(['--gpu-info', '-j', '/nonexistent/show.js'], 0, 'requested=auto')
run(['-j', '/nonexistent/show.js', '--gpu-info'], 0, 'requested=auto')
run(['--gpu-info', '--', '--gpu=vulkan', '-S', 'soft'], 0, 'requested=auto')
run(['--gpu-info', '-s', '400x300', '-S', 'sdl'], 0, 'requested=auto')
run(['--gpu=off', '-h'], 0, '--gpu auto|off|vulkan', '--gpu-info', '-s', '-S',
    'compiled drivers: ' + compiled)
run(['--gpu=off', '-v'], 0)

with tempfile.TemporaryDirectory(prefix='freej-export-policy-') as scratch:
    root = Path(scratch)
    source = root / 'source.mov'
    ffmpeg_env = {key: value for key, value in os.environ.items() if key != 'LD_LIBRARY_PATH'}
    subprocess.run(['ffmpeg', '-v', 'error', '-f', 'rawvideo', '-pix_fmt', 'rgb24', '-s', '8x6',
                    '-framerate', '25', '-i', '-', '-c:v', 'rawvideo', '-threads', '1', source],
                   env=ffmpeg_env, input=bytes([40, 10, 70] * 48), check=True, timeout=10)
    project = root / 'cut.json'
    zero = {'num': 0, 'den': 1}
    project.write_text(json.dumps({
        'format': 'freej-edit', 'version': 2, 'id': 'policy', 'revision': 1,
        'assets': [{'id': 'a', 'path': source.name}], 'tracks': [{'id': 'v', 'kind': 'video'}],
        'clips': [{'id': 'clip', 'asset': 'a', 'track': 'v', 'stream': 0, 'at': zero,
                   'range': {'unit': 'frames', 'start': 0, 'end': 1}, 'fade_in': zero, 'fade_out': zero,
                   'transform': {'fit': 'fit', 'rotation': 0, 'crop': None}}],
        'canvas': {'width': 8, 'height': 6}, 'cadence': {'num': 25, 'den': 1},
        'audio': {'sample_rate': 48000, 'channels': 2},
    }))
    movie = root / 'out.mkv'
    render = ['edit', 'render', str(project), '-o', str(movie), '--json']
    for options, reason in (([], 'off'), (['--gpu=off'], 'off'),
                            (['--gpu', 'auto'], 'qualification-unknown' if compiled == 'vulkan' else 'compiled-out')):
        result = json.loads(run(options + render, 0, '"composition":"cpu"'))
        assert result['composition_reason'] == reason and result['frames'] == 1, result
    before = movie.read_bytes()
    result = json.loads(run(['--gpu=vulkan', *render], 2, 'unavailable_capability'))
    assert result['error']['field'] == '/gpu'
    assert ('composition unavailable' if compiled == 'vulkan' else 'compiled out') in result['error']['message']
    assert movie.read_bytes() == before and not list(root.glob('.*.freej-*'))
    run(['--gpu=off', '--gpu=vulkan', *render], 2, 'duplicate --gpu')
    run(['--gpu=direct3d12', *render], 2, 'direct3d12', 'unavailable:')
    if drivers:
        subprocess.run([drivers[0], project, root], env=environment, check=True, timeout=10)

print(f'{count} CLI controls passed')
