#!/usr/bin/env python3
"""Explicit ICD qualification is mandatory when requested, optional otherwise."""
import os
from pathlib import Path
import subprocess
import sys

env=dict(os.environ,SDL_VIDEODRIVER='offscreen',MESA_SHADER_CACHE_DISABLE='true')
forced=env.get('FREEJ_GPU_TEST_ICD')
if forced:
    if not Path(forced).is_file(): raise RuntimeError('explicit test ICD missing')
    env.update(VK_DRIVER_FILES=forced,VK_ICD_FILENAMES=forced)
result=subprocess.run([sys.argv[1]],env=env,capture_output=True,text=True,timeout=45)
print(result.stdout,end='')
if result.returncode:
    print(result.stderr,end='',file=sys.stderr)
    if not forced and result.returncode==77 and 'GPU_LIFETIME_UNAVAILABLE' in result.stderr:
        sys.exit(77)
    if result.returncode==77:
        sys.exit(1) # An explicitly requested ICD can never silently skip.
sys.exit(result.returncode)
