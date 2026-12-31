"""Decode both native hosts. A display must never change the indexed sequence."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ffmpeg = os.environ.get('FREEJ_WORKLOAD_FFMPEG', 'ffmpeg')
ffprobe = os.environ.get('FREEJ_WORKLOAD_FFPROBE', 'ffprobe')
colors = ['ff0000ff', '00ff00ff', '0000ffff', 'ffffffff']
expected = b''.join(bytes.fromhex(c) * 256 for c in colors)


def decode(path):
    pixels = subprocess.check_output([ffmpeg, '-v', 'error', '-i', path, '-fps_mode', 'passthrough',
                                      '-enc_time_base', '1:1000', '-threads', '1', '-pix_fmt', 'rgba', '-f', 'rawvideo', '-'], timeout=10)
    times = subprocess.check_output([ffprobe, '-v', 'error', '-show_entries', 'frame=pts_time',
                                     '-of', 'csv=p=0', path], timeout=10)
    return pixels, [float(t) for t in times.split()]


def check(exe, root, size):
    def run(*args, ok=True, **extra):
        env = dict(os.environ, HOME=str(root), SDL_AUDIO_DRIVER='dummy', SDL_VIDEO_DRIVER='dummy')
        env.update(extra)
        result = subprocess.run([exe, *args], env=env, cwd=root, capture_output=True, timeout=9)
        assert result.returncode >= 0 and (result.returncode == 0) == ok, (exe, args, result.stderr)
        assert not list(root.glob('*.freej-part')), args

    (root / 'show.js').write_text('''
        var l = new VectorLayer(16, 16);
        add_layer(l); l.start(); set_fps(30);
        var colors = [0xff0000ff, 0x00ff00ff, 0x0000ffff, 0xffffffff];
        for (var n = 0; n < 4; ++n) {
            l.draw(g => g.clear(colors[n]));
            run(0);
        }
        quit();
    ''')
    export = ['edit', 'render', '--show', 'show.js', '--size', '16', '16', '--fps', '30', '--duration', '4/30']
    for mode in ('default', 'off', 'render', 'live'):
        path = root / (mode + '.mkv')
        stats = root / (mode + '.jsonl')
        visible = mode in ('render', 'live')
        options = [] if mode == 'default' else ['--monitor', mode]
        run('--frame-stats=' + str(stats), *export, *options, '-o', path,
            SDL_VIDEO_DRIVER='dummy' if visible else 'no-such-display')
        pixels, pts = decode(path)
        assert pixels == expected and pts == [0, .033, .067, .100], (exe, mode, pts)
        frames = [json.loads(line) for line in stats.read_text().splitlines()]
        presented = [f for f in frames if f['type'] == 'frame' and f['inclusive_ns']['present']]
        assert len(presented) == (4 if visible else 0), (exe, mode, len(presented))

    if not size:  # The portable Windows driver queues a close just after picture zero.
        stats = root / 'closed.jsonl'
        path = root / 'closed.mkv'
        run('--frame-stats=' + str(stats), *export, '--monitor', 'live', '-o', path, FREEJ_TEST_CLOSE_MONITOR='1')
        assert decode(path) == (expected, [0, .033, .067, .100])
        frames = [json.loads(line) for line in stats.read_text().splitlines()]
        assert sum(bool(f['inclusive_ns']['present']) for f in frames if f['type'] == 'frame') == 1

    for pacing in ('legacy', 'deadline'):
        path = root / ('capture-' + pacing + '.mkv')
        tap = path.with_suffix('.rgba')
        run(*size, '--pacing=' + pacing, '--record-show', path, '-j', 'show.js', FREEJ_SHOW_CAPTURE=str(tap))
        pixels, pts = decode(path)
        # Live layers can lag. Compare this exact run with the canvas delivered to SDL.
        assert pixels == tap.read_bytes() and len(pixels) == len(expected), (exe, pacing, pts)
        assert len(pts) == 4 and pts[0] == 0 and all(a < b for a, b in zip(pts, pts[1:])), pts
        before = path.read_bytes()
        run(*size, '--record-show', path, '-j', 'show.js', ok=False)
        assert path.read_bytes() == before

    # Both hosts must evaluate the same callback, including fractional time,
    # rooted state across GC, seeded randomness and UTF-8 data.
    (root / 'palette.txt').write_text('one two', encoding='utf-8')
    (root / 'callback.js').write_text("""
        const layer = new VectorLayer(16, 16);
        add_layer(layer); layer.start();
        const words = file_to_strings("palette.txt");
        if (words.join(" ") !== read_file("palette.txt", "utf-8") || !strstr(words[1], "wo"))
            throw Error("file bindings");
        srand(0);
        if (rand() !== 32749) throw Error("random state");
        let index = 0;
        on_show_frame(() => {
            const t = show_time();
            if (t.frame !== index++ || t.num !== t.frame * 1001 || t.den !== 30000 ||
                t.seconds !== t.num / t.den || t.finished) throw Error("clock");
            layer.draw(g => g.clear([0xff0000ff, 0x00ff00ff, 0x0000ffff, 0xffffffff][t.frame]));
        });
        gc();
    """)
    path = root / 'callback.mkv'
    run('edit', 'render', '--show', 'callback.js', '--size', '16', '16', '--fps', '30000/1001',
        '--duration', '4004/30000', '--preset', 'reference', '-o', path)
    assert decode(path) == (expected, [0, .033, .067, .100])

    (root / 'bad.js').write_text('run(0); throw new Error("stop recording");')
    (root / 'empty.js').write_text('quit();')
    for script in ('bad.js', 'empty.js'):
        run(*size, '--record-show', 'bad.mkv', '-j', script, ok=False)
    run('--frame-stats=bad.mkv', *size, '--record-show', 'bad.mkv', '-j', 'show.js', ok=False)
    run(*export, '--monitor', 'unknown', '-o', 'bad.mkv', ok=False)
    run(*export, '--monitor', 'off', '--monitor', 'live', '-o', 'bad.mkv', ok=False)
    run(*export, '--monitor', 'live', '-o', 'bad.mkv', ok=False, SDL_VIDEO_DRIVER='no-such-display')
    assert not (root / 'bad.mkv').exists()


for binary, size in [(sys.argv[1], ['-s', '16x16']), (sys.argv[2], [])]:
    with tempfile.TemporaryDirectory() as folder:
        check(Path(binary).resolve(), Path(folder), size)
        print('PASS', binary, 'live canvas, indexed pixels, timestamps, monitoring and publication')
