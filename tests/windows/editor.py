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

    # The Windows FFmpeg distribution includes libx264. Exercise CPU fallback
    # without requiring a GPU on CI, and fail closed on a forced unknown codec.
    os.environ['FREEJ_H264_ENCODER'] = 'libx264'
    h264 = edit('render', project, '--preset', 'h264', '-o', 'h264.mkv')
    assert h264['video_encoder'] == 'libx264' and h264['frames'] == 50
    assert h264['samples'] == movie['samples']
    edit('verify', project, 'h264.mkv')
    os.environ['FREEJ_H264_ENCODER'] = 'missing'
    edit('render', project, '--preset', 'h264', '-o', 'missing.mkv', success=False)
    assert not (root / 'missing.mkv').exists()
    del os.environ['FREEJ_H264_ENCODER']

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
    # A trimmed show starts at source frame two. Keep JS state through a
    # forward seek, collect garbage, and compare the SDK's render with the CLI.
    def stamp(n):
        return {'num': n, 'den': 25}

    show = root / 'live é.js'
    show.write_text("""
        const layer = new GeometryLayer(32, 16);
        add_layer(layer);
        layer.start();
        let next = 0;
        on_show_frame(() => {
            const t = show_time();
            if (t.frame !== next++ || t.num !== t.frame || t.den !== 25 ||
                t.seconds !== t.frame / 25 || t.finished) throw Error("clock");
            layer.draw(g => g.clear(t.frame === 2 ? 0xff0000ff : 0x0000ffff));
        });
        gc();
    """)
    timeline = root / 'live.yaml'
    timeline.write_text(json.dumps({
        'format': 'freej-edit', 'version': 2, 'id': 'shows', 'revision': 1,
        'canvas': {'width': 32, 'height': 16}, 'cadence': {'num': 25, 'den': 1},
        'audio': {'sample_rate': 48000, 'channels': 1},
        'assets': [{'id': 'title', 'kind': 'show', 'width': 32, 'height': 16, 'path': show.name}],
        'tracks': [{'id': 'picture', 'kind': 'video'}],
        'clips': [{'id': 'placed', 'asset': 'title', 'track': 'picture', 'stream': 0, 'at': stamp(0),
                   'range': {'unit': 'time', 'start': stamp(2), 'end': stamp(5)},
                   'fade_in': stamp(0), 'fade_out': stamp(0),
                   'transform': {'fit': 'fit', 'rotation': 0, 'crop': None}}],
    }))
    render = ('render', timeline.name, '-o', 'live.mkv')
    assert edit(*render, success=False)['error']['code'] == 'authorization_required'
    assert edit(*render, '--allow-scripts')['frames'] == 3
    for i, rgba in [(0, b'\xff\0\0\xff'), (2, b'\0\0\xff\xff')]:
        edit('frame', timeline.name, '--frame', str(i), '--alpha', 'straight',
             '--allow-scripts', '-o', f'live-{i}.rgba')
        assert (root / f'live-{i}.rgba').read_bytes()[:4] == rgba
    trusted = (str(timeline).encode(), str(root / 'trusted.mkv').encode())
    assert dll.freej_render_project(*trusted) == -1
    assert b'--allow-scripts' in dll.freej_error()
    assert dll.freej_render_project_ex(*trusted, 4) == -1
    assert dll.freej_render_project_ex(*trusted, 1) == 0, dll.freej_error()
    assert (root / 'trusted.mkv').read_bytes() == (root / 'live.mkv').read_bytes()
    for bad in ['run(0)', 'on_show_frame(() => run(0))', 'on_show_frame(1)',
                'on_show_frame(()=>{}); on_show_frame(()=>{})', 'let x = 1']:
        show.write_text(bad)
        assert edit('render', timeline.name, '--allow-scripts', '-o', 'bad.mkv',
                    success=False)['error']['code'] == 'script_error'
        assert not (root / 'bad.mkv').exists()

    assert dll.freej_shutdown() == 0
    assert dll.freej_render_project(*paths) == -1 and b'shut down' in dll.freej_error()
