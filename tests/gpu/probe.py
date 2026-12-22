#!/usr/bin/env python3
"""Deterministic invalid-ICD and missing-loader startup, independent of adapters."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

binary = str(Path(sys.argv[1]).resolve())
compiled = sys.argv[2]
with tempfile.TemporaryDirectory(prefix='gpu-probe-') as scratch:
    root = Path(scratch)
    env = dict(os.environ, VK_DRIVER_FILES=str(root/'absent.json'),
               VK_ICD_FILENAMES=str(root/'absent.json'), HOME=scratch,
               SDL_VIDEODRIVER='offscreen' if compiled == 'vulkan' else 'dummy', SDL_RENDER_DRIVER='software')
    def run(args, status, tokens, environment=env):
        result = subprocess.run([binary, *args], env=environment, cwd=root,
                                capture_output=True, text=True, timeout=20)
        output = result.stdout + result.stderr
        if result.returncode != status or any(t not in output for t in tokens):
            raise RuntimeError((args, result.returncode, tokens, output))
        return output
    initial = run(['--gpu=vulkan','--gpu-info'],2,['used=cpu'])
    absent = ('probed=missing-loader' if 'probed=missing-loader' in initial else 'probed=no-device') if compiled == 'vulkan' else 'reason=compiled-out'
    if absent not in initial: raise RuntimeError(('absent device/loader not diagnosed',initial))
    if compiled == 'vulkan' and os.environ.get('FREEJ_GPU_TEST_ICD') and 'stage=device-create' not in initial:
        raise RuntimeError(('forced invalid-ICD gate failed before device creation',initial))
    run(['--gpu=auto','--gpu-info'],0,[absent,'used=cpu'])
    missing = dict(env, SDL_VULKAN_LIBRARY=str(root/'absent-loader.so'))
    run(['--gpu=vulkan','--gpu-info'],2,
        ['probed=missing-loader' if compiled == 'vulkan' else 'reason=compiled-out'],missing)
    run(['--gpu=off','--gpu-info'],0,['probed=not-run','reason=off'],missing)
    script=root/'stop.js'
    script.write_text('var stop=new TriggerController(); stop.frame=function(){echo("CPU_RECOVERED");quit();return true;};register_controller(stop);')
    run(['--gpu=auto','-S','soft','-j',str(script)],1,['CPU_RECOVERED','reason=incompatible'])
    cpu_env=env
    if not os.environ.get('FREEJ_GPU_TEST_ICD') and 'stage=video-init' in initial:
        cpu_env=dict(env,SDL_VIDEODRIVER='dummy')
    run(['--gpu=auto','-S','sdl','-j',str(script)],1,['CPU_RECOVERED',absent],cpu_env)
print('6 probe startup controls passed')
