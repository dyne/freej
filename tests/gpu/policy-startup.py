#!/usr/bin/env python3
"""CPU startup, legacy options and option-argument/delimiter boundaries."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

binary = str(Path(sys.argv[1]).resolve())
with tempfile.TemporaryDirectory(prefix='gpu-policy-') as scratch:
    root = Path(scratch)
    script = root / '--gpu-info'
    script.write_text('''var count=0; var stop=new TriggerController();
stop.frame=function() { if(++count===2) { echo("POLICY_CPU_TICKS=2"); quit(); } return true; };
register_controller(stop);
''')
    env = dict(os.environ, HOME=scratch, SDL_VIDEODRIVER='dummy')
    def run(args, status):
        result = subprocess.run([binary, *args], cwd=root, env=env,
                                capture_output=True, text=True, timeout=15)
        output = result.stdout + result.stderr
        if result.returncode != status:
            raise RuntimeError((args, result.returncode, output))
        return output

    for selection, reason in (([], None), (['--gpu', 'off'], 'off'),
                              (['--gpu', 'auto'], 'incompatible')):
        output = run([*selection, '-s', '16x12', '-S', 'soft', '-j', '--gpu-info'], 1)
        if 'POLICY_CPU_TICKS=2' not in output:
            raise RuntimeError(('show did not execute', output))
        diagnostics = [line for line in output.splitlines() if line.startswith('GPU compiled=')]
        if reason is None:
            if diagnostics:
                raise RuntimeError(('default did GPU discovery', output))
        elif len(diagnostics) != 1 or 'used=cpu reason=' + reason not in diagnostics[0]:
            raise RuntimeError(('CPU decision missing or repeated', output))
    output = run(['-S', 'soft', '-j', '--gpu-info', '--', '--gpu', 'vulkan'], 1)
    if 'GPU compiled=' in output or 'POLICY_CPU_TICKS=2' not in output:
        raise RuntimeError(('delimiter or consumed filename interpreted as GPU option', output))
    if '--gpu auto|off|vulkan' not in run(['-h'], 0):
        raise RuntimeError('legacy help missing selection options')
    run(['-v'], 0)
print('6 CPU startup and legacy controls passed')
