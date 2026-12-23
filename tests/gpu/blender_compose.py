"""Real Blender worker into the bounded live compositor; retain paired captures."""
import datetime
import hashlib
import gzip
import json
import os
from pathlib import Path
import subprocess
import struct
import sys
import tempfile

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from native_profile_services import x11
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'blender'))
from fixture_glb import read, write

driver, source, parent = map(lambda x: Path(x).resolve(), sys.argv[1:])
parent.mkdir(parents=True, exist_ok=True)
out = Path(tempfile.mkdtemp(prefix='blender-', dir=parent))
(parent / 'latest.json').write_text(json.dumps({'path': str(out)}) + '\n')
doc, binary = read(source)
doc['cameras'] = [{'type': 'orthographic', 'orthographic': {
    'xmag': 1, 'ymag': 1, 'znear': .1, 'zfar': 10}}]
doc['nodes'].append({'camera': 0, 'translation': [0, 0, 3]})
doc['scenes'][0]['nodes'].append(len(doc['nodes']) - 1)
# A selected one-second clip makes the exact scene-time assertion meaningful.
times = len(doc['accessors'])
views = len(doc['bufferViews'])
doc['bufferViews'].extend([{'buffer': 0, 'byteOffset': len(binary), 'byteLength': 8},
                          {'buffer': 0, 'byteOffset': len(binary) + 8, 'byteLength': 24}])
doc['accessors'].extend([{'bufferView': views, 'componentType': 5126, 'count': 2,
                         'type': 'SCALAR', 'min': [0], 'max': [1]},
                        {'bufferView': views + 1, 'componentType': 5126, 'count': 2, 'type': 'VEC3'}])
binary += struct.pack('<8f', 0, 1, 1, 1, 1, .8, .8, .8)
doc['buffers'][0]['byteLength'] = len(binary)
doc['animations'] = [{'name': 'Scale', 'samplers': [{'input': times, 'output': times + 1,
                       'interpolation': 'LINEAR'}],
                      'channels': [{'sampler': 0, 'target': {'node': 0, 'path': 'scale'}}]}]
fixture = out / 'triangle-camera.glb'
write(fixture, doc, binary)
env = dict(os.environ, SDL_AUDIODRIVER='dummy', LIBGL_ALWAYS_SOFTWARE='1',
           EGL_PLATFORM='surfaceless', MESA_SHADER_CACHE_DISABLE='true')
if env.get('FREEJ_GPU_TEST_ICD'):
    icd = Path(env['FREEJ_GPU_TEST_ICD'])
    if not icd.is_file():
        raise RuntimeError('explicit Vulkan ICD missing')
    env.update(VK_DRIVER_FILES=str(icd), VK_ICD_FILENAMES=str(icd))
records = []
def run(mode, extra):
    target = out / mode
    argv = [str(driver), str(fixture), str(target), mode]
    start = datetime.datetime.now(datetime.timezone.utc).isoformat()
    result = subprocess.run(argv, env=dict(env, **extra), capture_output=True, timeout=60)
    log = result.stdout + result.stderr
    (out / (mode + '.log')).write_bytes(log)
    records.append(dict(argv=argv, cwd=os.getcwd(), exit=result.returncode, observedAt=start,
                        completedAt=datetime.datetime.now(datetime.timezone.utc).isoformat(),
                        sha256=hashlib.sha256(log).hexdigest()))
    (out / 'commands.json').write_text(json.dumps(records, indent=2) + '\n')
    if result.returncode:
        raise RuntimeError((mode, result.returncode, str(out)))
run('generation', {'SDL_VIDEODRIVER': 'dummy'})
with x11(out, env, screen='800x600x24') as display:
    for mode in ('capture', 'display', 'pressure', 'loss'):
        run(mode, {'DISPLAY': display, 'SDL_VIDEODRIVER': 'x11'})
comparisons = []
for mode in ('capture', 'pressure', 'loss'):
    for before, after in ((4, 5), (7, 8), (9, 10), (15, 16)):
        assert (out / mode / f'{before}-cpu.ppm').read_bytes() != (out / mode / f'{after}-cpu.ppm').read_bytes(), (mode, 'non-discriminating change', before, after)
    for tick in range(18):
        cpu = out / mode / f'{tick}-cpu.ppm'
        gpu = out / mode / f'{tick}-gpu.ppm'
        assert cpu.read_bytes() == gpu.read_bytes(), (mode, tick)
        comparisons.append(dict(mode=mode, tick=tick, maximum=0, over=0,
                                sha256=hashlib.sha256(cpu.read_bytes()).hexdigest()))
(out / 'comparisons.json').write_text(json.dumps(comparisons, indent=2) + '\n')
for path in out.glob('*/*.ppm'):
    path.with_suffix('.ppm.gz').write_bytes(gzip.compress(path.read_bytes(), mtime=0))
    path.unlink()
print(f'PASS 5 runs, 72 live ticks, 54 exact paired captures; artifacts {out}')
