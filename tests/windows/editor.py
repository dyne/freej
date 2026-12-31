"""Exercise saved edits through the Windows CLI and the public DLL."""
import ctypes
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile


app, library, ffmpeg = sys.argv[1:]
os.environ.update(SDL_VIDEO_DRIVER='dummy', SDL_AUDIO_DRIVER='dummy', FREI0R_PATH='')


def edit(*args, success=True):
    child = subprocess.run([app, 'edit', *args, '--json'], cwd=root, capture_output=True, timeout=30)
    assert (child.returncode == 0) == success, (args, child.stdout[:300], child.stderr[-300:])
    report = json.loads(child.stdout)
    assert report['ok'] == success, args
    return report


with tempfile.TemporaryDirectory(prefix='FreeJ timeline ') as name:
    root = Path(name)
    project = 'edit 日本.yaml'
    source = 'take é.mkv'
    subprocess.run([ffmpeg, '-v', 'error', '-f', 'lavfi', '-i', 'testsrc2=size=320x192:rate=25',
                    '-f', 'lavfi', '-i', 'sine=frequency=440:sample_rate=48000', '-t', '2',
                    '-c:v', 'ffv1', '-c:a', 'pcm_s16le', source], cwd=root, check=True, timeout=30)
    assert edit('capabilities')['effects']
    create = ('create', project, '--video', source, '--audio', source, '--duration', '1',
              '--fps', '25', '--size', '320', '192')
    edit(*create)
    saved = (root / project).read_bytes()
    edit(*create, success=False)
    assert (root / project).read_bytes() == saved
    append = ('append', project, '--track', 'video', '--input', source, '--start', '1',
              '--duration', '1', '--expected-revision', '1')
    edit(*append)
    edit(*append, success=False)
    assert edit('validate', project)['project']['revision'] == 2
    edit('preview', project, '--frames', '0,24,49', '-o', 'sheet.png')
    assert (root / 'sheet.png').read_bytes().startswith(b'\x89PNG')
    movie = edit('render', project, '-o', 'cli.mkv')
    assert movie['frames'] == 50 and movie['samples'] > 0
    edit('verify', project, 'cli.mkv')

    dll = ctypes.CDLL(library, winmode=0)
    dll.freej_error.restype = ctypes.c_char_p
    dll.freej_render_project.argtypes = [ctypes.c_char_p, ctypes.c_char_p]
    dll.freej_play_project.argtypes = [ctypes.c_char_p]
    output = root / 'app.mkv'
    paths = (str(root / project).encode(), str(output).encode())
    assert dll.freej_play_project(None) == -1
    assert dll.freej_render_project(*paths) == 0, dll.freej_error()
    assert dll.freej_render_project(*paths) == -1 and b'already exists' in dll.freej_error()
    assert output.read_bytes() == (root / 'cli.mkv').read_bytes()
    edit('verify', project, output.name)
    assert dll.freej_shutdown() == 0
    assert dll.freej_render_project(*paths) == -1 and b'shut down' in dll.freej_error()
