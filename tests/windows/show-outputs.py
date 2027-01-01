# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare portable host contracts and retain repeatable CPU timeline references."""
from contextlib import nullcontext
from datetime import datetime, timezone
from fractions import Fraction
import hashlib
import json
import os
from pathlib import Path
import runpy
import shutil
import struct
import subprocess
import sys
import tempfile
import wave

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


def fixture_environment(root):
    env = {key: value for key, value in os.environ.items()
           if not key.startswith(('FREEJ_TEST_', 'FREEJ_SHOW_CAPTURE'))}
    env.update(HOME=str(root), SDL_AUDIO_DRIVER='dummy', SDL_VIDEO_DRIVER='dummy',
               SDL_AUDIODRIVER='dummy', SDL_VIDEODRIVER='dummy')
    return env


def check_bindings(exe, root, size):
    windows = not size
    script = root / 'bindings.js'
    script.write_text('''
        function outcome(f) {
            try { return String(f()); } catch (error) { return error.message; }
        }
        const layer = new VectorLayer(16, 16);
        echo("CONTRACT " + JSON.stringify({
            fpsAbove240: outcome(() => set_fps(241)),
            fpsExtraArgument: outcome(() => set_fps(25, 1)),
            fpsZero: outcome(() => set_fps(0)),
            runString: outcome(() => run("0")),
            openShow: typeof open_show,
            knownFilter: outcome(() => layer.add_filter(new Filter("brightness"))),
            unknownFilter: outcome(() => layer.add_filter(new Filter("reference-missing-filter"))),
            duplicateLayer: outcome(() => { add_layer(layer); return add_layer(layer); }),
        }));
        set_fps(25); layer.start(); run(0); quit();
    ''', encoding='utf-8')
    capture = root / 'bindings.rgba'
    args = [exe, *size, '-j', script.name]
    result = subprocess.run(args, cwd=root, env=dict(fixture_environment(root), FREEJ_SHOW_CAPTURE=str(capture)),
                            capture_output=True, timeout=9)
    (root / 'bindings.stdout').write_bytes(result.stdout)
    (root / 'bindings.stderr').write_bytes(result.stderr)
    assert result.returncode == (0 if windows else 1), result.stderr
    records = [line.removeprefix(b'CONTRACT ') for line in result.stdout.splitlines()
               if line.startswith(b'CONTRACT ')]
    assert len(records) == 1, (exe, records)
    row = json.loads(records[0])
    assert row['knownFilter'] == 'undefined', row
    for key in ('fpsZero', 'runString'):
        assert row[key] != 'undefined', row
    if windows:
        assert row['fpsAbove240'] == 'show frame rate must be in [1, 240]', row
        assert 'set_fps requires one frame rate' in row['fpsExtraArgument'], row
        assert row['openShow'] == 'undefined' and row['duplicateLayer'] == 'layer is already attached', row
        assert row['unknownFilter'] == 'unknown filter registration: reference-missing-filter', row
    else:
        assert row['fpsAbove240'] == row['fpsExtraArgument'] == 'undefined', row
        assert row['openShow'] == 'function' and row['duplicateLayer'] == 'false', row
        assert 'argument is not a Filter' in row['unknownFilter'], row
        assert b'filter not found: reference-missing-filter' in result.stderr
    assert capture.stat().st_size == 16 * 16 * 4, 'run(0) must deliver one picture before quit'
    return dict(row, exit=result.returncode, argv=list(map(str, args)), run_zero_pictures=1)


def check(exe, root, size):
    def run(*args, ok=True, **extra):
        env = fixture_environment(root)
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
        run('--frame-stats=' + str(stats), '--gpu=off', *export, *options, '-o', path,
            SDL_VIDEO_DRIVER='dummy' if visible else 'no-such-display')
        pixels, pts = decode(path)
        assert pixels == expected and pts == [0, .033, .067, .100], (exe, mode, pts)
        frames = [json.loads(line) for line in stats.read_text().splitlines()]
        presented = [f for f in frames if f['type'] == 'frame' and f['inclusive_ns']['present']]
        assert len(presented) == (4 if visible else 0), (exe, mode, len(presented))
        if not size:
            reads = [(f['pixel_observer'], f['source_frame'], f['counts']['bytes'])
                     for f in frames if f.get('pixel_observer') and f['stage'] == 'transfer']
            observers = ('export', 'monitor') if visible else ('export',)
            assert reads == [(observer, n, 0) for n in range(4) for observer in observers], reads
            packed = [(f['pixel_observer'], f['source_frame'], f['counts']['bytes'])
                      for f in frames if f.get('pixel_observer') and f['stage'] == 'pack']
            assert packed == [('export', n, 16 * 16 * 4) for n in range(4)], packed

    if not size:  # The portable Windows driver queues a close just after picture zero.
        stats = root / 'closed.jsonl'
        path = root / 'closed.mkv'
        run('--frame-stats=' + str(stats), *export, '--monitor', 'live', '-o', path, FREEJ_TEST_CLOSE_MONITOR='1')
        assert decode(path) == (expected, [0, .033, .067, .100])
        frames = [json.loads(line) for line in stats.read_text().splitlines()]
        assert sum(bool(f['inclusive_ns']['present']) for f in frames if f['type'] == 'frame') == 1

        # Exercise the actual movie decoder and JS drawing layer through the
        # standalone host's ordered sampling and filtering boundary.
        movie_color = bytes.fromhex('174b95ff')
        subprocess.run([ffmpeg, '-v', 'error', '-f', 'rawvideo', '-pix_fmt', 'rgba',
                        '-s', '16x16', '-r', '25', '-i', 'pipe:0', '-c:v', 'ffv1',
                        '-pix_fmt', 'bgra', 'mixed-movie.mkv'], cwd=root,
                       input=movie_color * (16 * 16 * 3), check=True, timeout=9)
        (root / 'mixed.js').write_text('''
            const movie = new MovieLayer("mixed-movie.mkv");
            const artwork = new VectorLayer(8, 8);
            add_layer(movie); add_layer(artwork);
            movie.start(); artwork.start();
            artwork.place({x: 2, y: 3, width: 8, height: 8, opacity: 0.5});
            let calls = 0;
            artwork.draw(g => { ++calls; g.clear(0xb81249ff); });
            run(0);
            if (calls !== 1) throw Error("artwork callback count");
            quit();
        ''', encoding='utf-8')
        mixed = root / 'mixed.rgba'
        run('-j', 'mixed.js', FREEJ_SHOW_CAPTURE=str(mixed))
        overlay_color = bytes((104, 46, 111, 255))
        row = movie_color * 2 + overlay_color * 8 + movie_color * 6
        assert mixed.read_bytes() == movie_color * (16 * 3) + row * 8 + movie_color * (16 * 5)

    for pacing in ('legacy', 'deadline'):
        path = root / ('capture-' + pacing + '.mkv')
        tap = path.with_suffix('.rgba')
        stats = path.with_suffix('.jsonl')
        run('--frame-stats=' + str(stats), '--gpu=off', *size, '--pacing=' + pacing, '--record-show', path,
            '-j', 'show.js', FREEJ_SHOW_CAPTURE=str(tap))
        pixels, pts = decode(path)
        # Live layers can lag. Compare this exact run with the canvas delivered to SDL.
        assert pixels == tap.read_bytes() and len(pixels) == len(expected), (exe, pacing, pts)
        assert len(pts) == 4 and pts[0] == 0 and all(a < b for a, b in zip(pts, pts[1:])), pts
        if not size:
            spans = [json.loads(line) for line in stats.read_text().splitlines()]
            reads = [(f['pixel_observer'], f['source_frame'], f['counts']['bytes'])
                     for f in spans if f.get('pixel_observer') and f['stage'] == 'transfer']
            assert reads == [(observer, n, 0) for n in range(4) for observer in ('recording', 'capture')], reads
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
    return check_bindings(exe, root, size)


def write_overlap(root):
    def time(num, den=1):
        return {'num': num, 'den': den}

    def clip(id_, track, start, end, transform):
        return {'id': id_ + '-clip', 'asset': id_, 'track': track, 'stream': 0, 'at': time(start, 25),
                'range': {'unit': 'time', 'start': time(0), 'end': time(end, 25)},
                'fade_in': time(0), 'fade_out': time(0), 'transform': transform}

    clock = '''
        let next = 0;
        const layer = new VectorLayer(16, 16);
        add_layer(layer);
        layer.set_blit("SRCALPHA");
        layer.start();
        function frame() {
            const t = show_time();
            if (t.frame !== next++ || t.num !== t.frame || t.den !== 25)
                throw Error("show clip clock drift");
            return t.frame;
        }
    '''
    (root / 'bottom.js').write_text(clock + '''
        srand(0);
        if (rand() !== 32749) throw Error("fixture seed changed");
        on_show_frame(() => {
            const index = frame();
            layer.draw(g => g.clear(0x102030ff + index * 0x01000000));
        });
    ''', encoding='utf-8')
    (root / 'top.js').write_text(clock + '''
        on_show_frame(() => {
            const index = frame();
            layer.draw(g => {
                g.clear(0);
                g.color(0x408020ff + index * 0x00010000);
                g.fillRect(0, 0, 8, 16);
            });
        });
    ''', encoding='utf-8')
    rate = 48000
    samples = [(n % 2048) - 1024 for n in range(8 * rate // 25)]
    with wave.open(str(root / 'signal.wav'), 'wb') as wav:
        wav.setparams((1, 2, rate, 0, 'NONE', 'not compressed'))
        wav.writeframes(struct.pack(f'<{len(samples)}h', *samples))
    project = {
        'format': 'freej-edit', 'version': 2, 'id': 'overlap', 'revision': 1,
        'canvas': {'width': 16, 'height': 16}, 'cadence': time(25),
        'audio': {'sample_rate': rate, 'channels': 1},
        'assets': [{'id': name, 'kind': 'show', 'path': name + '.js', 'width': 16, 'height': 16}
                   for name in ('bottom', 'top')] + [{'id': 'signal', 'path': 'signal.wav'}],
        'tracks': [{'id': 'picture', 'kind': 'video'}, {'id': 'sound', 'kind': 'audio'}],
        'clips': [clip('bottom', 'picture', 0, 8, {'fit': 'fit', 'rotation': 0, 'crop': None}),
                  clip('top', 'picture', 2, 4, {'fit': 'fit', 'rotation': 0, 'crop': None}),
                  clip('signal', 'sound', 0, 8, None)],
    }
    (root / 'overlap.json').write_text(json.dumps(project, indent=2) + '\n', encoding='utf-8')
    return struct.pack(f'<{len(samples)}f', *(sample / 32768 for sample in samples))


def compare_timeline(reference, candidate):
    for field in ('timestamps', 'pixels', 'pcm', 'audio_clock', 'video'):
        if reference[field] != candidate[field]:
            raise ValueError(f'{field} differ')


def check_timeline(exe, root):
    repo = Path(__file__).resolve().parents[2]
    oracle = runpy.run_path(str(repo / 'tests/reference-frames.py'))
    tool_env = dict(os.environ)
    tool_env.pop('LD_LIBRARY_PATH', None)
    results = {'commands': [], 'cases': {}, 'mutation_controls': {}}
    clock = 'stream=codec_name,sample_rate,channels,time_base:frame=pts,nb_samples'

    def run(label, *args):
        args = list(map(str, args))
        env = fixture_environment(root) if args[0] == str(exe) else tool_env
        result = subprocess.run(args, cwd=root, env=env, capture_output=True, timeout=25)
        (root / f'{label}.stdout').write_bytes(result.stdout)
        (root / f'{label}.stderr').write_bytes(result.stderr)
        results['commands'].append({'argv': args, 'cwd': str(root), 'exit': result.returncode,
                                    'stdout': f'{label}.stdout', 'stderr': f'{label}.stderr'})
        assert result.returncode == 0, (label, result.returncode, result.stdout[-1200:], result.stderr[-1200:])
        return result.stdout

    def decoded(label, output, width, height, count, audio):
        probe = json.loads(run(label + '-video-probe', ffprobe, '-v', 'error', '-select_streams', 'v:0',
                               '-count_frames', '-show_frames', '-show_entries',
                               'stream=codec_name,pix_fmt,width,height,avg_frame_rate,time_base,nb_read_frames:'
                               'frame=pts,width,height:format=duration', '-of', 'json', output))
        video = oracle['validate_probe'](probe, width, height, 25, Fraction(count, 25))
        ticks = [frame['pts'] for frame in probe['frames']]
        key = probe['streams'][0]['time_base']
        pixels = run(label + '-rgba', ffmpeg, '-v', 'error', '-i', output, '-map', '0:v:0',
                     '-pix_fmt', 'rgba', '-threads', '1', '-fps_mode', 'passthrough', '-f', 'rawvideo', '-')
        assert len(pixels) == count * width * height * 4, label
        audio_probe = json.loads(run(label + '-audio-probe', ffprobe, '-v', 'error', '-select_streams', 'a:0',
                                     '-show_frames', '-show_entries', clock, '-of', 'json', output))
        pcm = None
        if audio:
            stream, = audio_probe['streams']
            assert (stream['codec_name'], stream['sample_rate'], stream['channels']) == ('pcm_f32le', '48000', 1)
            pcm = run(label + '-pcm', ffmpeg, '-v', 'error', '-i', output, '-map', '0:a:0', '-f', 'f32le', '-')
            sample = 0
            time_base = Fraction(stream['time_base'])
            for frame in audio_probe['frames']:
                assert abs(frame['pts'] * time_base - Fraction(sample, 48000)) <= time_base / 2, frame
                assert frame['nb_samples'] > 0, frame
                sample += frame['nb_samples']
            assert sample == count * 48000 // 25 and sample * 4 == len(pcm), label
        else:
            assert not audio_probe['streams'] and not audio_probe['frames'], label
        return {'pixels': pixels, 'timestamps': (key, ticks), 'pcm': pcm, 'audio_clock': audio_probe,
                'video': video}

    try:
        run('ffmpeg-version', ffmpeg, '-version')
        run('ffprobe-version', ffprobe, '-version')
        for name in ('live.yaml', 'show.js'):
            shutil.copyfile(repo / 'doc/windows-sdk' / name, root / name)
        pcm = write_overlap(root)
        for project, width, height, count, expected_pcm in (
                ('live.yaml', 320, 192, 100, None), ('overlap.json', 16, 16, 8, pcm)):
            name = Path(project).stem
            passes = []
            for index in (1, 2):
                label = f'{name}-{index}'
                output = f'{label}.mkv'
                render = json.loads(run(label, exe, 'edit', 'render', project, '--allow-scripts',
                                        '--preset', 'reference', '--json', '-o', output))
                assert render['ok'] and render['frames'] == count, render
                sample = decoded(label, output, width, height, count, expected_pcm is not None)
                assert sample['pcm'] == expected_pcm, f'{label} PCM differs from the generated fixture'
                passes.append(sample)
            first, second = passes
            compare_timeline(first, second)
            frame_size = width * height * 4
            results['cases'][name] = {
                'project': project, 'video': first['video'], 'timestamps': first['timestamps'],
                'rgba_sha256': hashlib.sha256(first['pixels']).hexdigest(),
                'pcm_sha256': hashlib.sha256(expected_pcm).hexdigest() if expected_pcm is not None else None,
                'pcm_samples': len(expected_pcm) // 4 if expected_pcm is not None else 0,
            }
            if name == 'live':
                backdrop = bytes.fromhex('101828ff')
                artwork = bytes.fromhex('20b0a0ff')
                for index in range(count):
                    left = index * 3
                    middle = (backdrop * left + artwork * 20 + backdrop * (width - left - 20))
                    picture = (backdrop * (80 * width) + middle * 32 + backdrop * (80 * width))
                    begin = index * frame_size
                    assert first['pixels'][begin:begin + frame_size] == picture, ('live.yaml frame', index)

        # A show clip arrives flattened against black. The upper clip therefore
        # covers the lower clip on both halves until its exclusive end.
        for index in range(8):
            begin = index * 16 * 16 * 4
            base = bytes((0x10 + index, 0x20, 0x30, 0xff))
            overlap = 2 <= index < 6
            top = bytes((0x40, 0x80 + index - 2, 0x20, 0xff)) if overlap else base
            right = b'\0\0\0\xff' if overlap else base
            assert first['pixels'][begin:begin + 1024] == (top * 8 + right * 8) * 16, ('overlap frame', index)

        one_pixel = bytes([second['pixels'][0] ^ 1]) + second['pixels'][1:]
        time_base, ticks = second['timestamps']
        one_tick = ticks[:2] + [ticks[2] + 1] + ticks[3:]
        for field, value in (('pixels', one_pixel), ('timestamps', (time_base, one_tick))):
            try:
                compare_timeline(first, dict(second, **{field: value}))
            except ValueError as error:
                assert str(error) == f'{field} differ', error
                results['mutation_controls'][field] = 'rejected'
            else:
                raise AssertionError(f'accepted a mutation of {field}')
    finally:
        (root / 'results.json').write_text(json.dumps(results, indent=2) + '\n', encoding='utf-8')
    return results


def main():
    linux, windows = (Path(arg).resolve(strict=True) for arg in sys.argv[1:])
    evidence = os.environ.get('FREEJ_SHOW_PARITY_EVIDENCE')
    work = nullcontext(evidence) if evidence else tempfile.TemporaryDirectory()
    with work as folder:
        root = Path(folder).resolve()
        if evidence:
            root.mkdir()
        report = {'schema': 1, 'observed_at': datetime.now(timezone.utc).isoformat(),
                  'hosts': {}, 'status': 'failed'}
        try:
            for host, binary, size in (('linux', linux, ['-s', '16x16']), ('windows-portable', windows, [])):
                host_dir = root / host
                host_dir.mkdir()
                report['hosts'][host] = check(binary, host_dir, size)
                print('PASS', host, 'live canvas, indexed pixels, timestamps, monitoring, publication and bindings')
            timeline = root / 'timeline'
            timeline.mkdir()
            check_timeline(linux, timeline)
            print('PASS CPU timeline repeats, exact RGBA and PCM, sample clocks and two mutation controls')
            report['status'] = 'passed'
        finally:
            if evidence:
                report['completed_at'] = datetime.now(timezone.utc).isoformat()
                identity = runpy.run_path(str(Path(__file__).resolve().parents[1] / 'reference-workload.py'))
                report['source'] = identity['source_identity'](Path(__file__).resolve().parents[2])
                report['executables'] = [identity['file_identity'](binary) for binary in (linux, windows)]
                report['artifacts'] = [
                    {'path': str(path.relative_to(root)), 'bytes': path.stat().st_size,
                     'sha256': identity['digest'](path.read_bytes())}
                    for path in sorted(root.glob('*/*')) if path.is_file()
                ]
                (root / 'manifest.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')


if __name__ == '__main__':
    main()
