#!/usr/bin/env python3
"""Exercise the production CLI without opening a show or a window."""
import subprocess
import sys
import os

binary, compiled = sys.argv[1:]
count = 0
environment = dict(os.environ, VK_DRIVER_FILES='/nonexistent/freej-policy-icd.json',
                   VK_ICD_FILENAMES='/nonexistent/freej-policy-icd.json')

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
print(f'{count} CLI controls passed')
