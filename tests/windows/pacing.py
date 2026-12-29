"""Exercise the Windows CLI/show entry point; no cadence or speed assertions."""
import argparse
import base64
import csv
import hashlib
import json
import os
import math
from pathlib import Path
import subprocess
import struct
import tempfile


def expected_line(actual, text):
    expected = text.encode('ascii')
    assert actual in (expected + b'\n', expected + b'\r\n'), ('unexpected console output', actual)


def pacing_trace(path):
    records = [json.loads(line) for line in path.read_text().splitlines()]
    assert records[0] == dict(type='header', clock='injected'), 'missing injected trace header'
    assert all(x['type'] in ('header', 'call', 'release') for x in records)
    return records, [x for x in records if x['type'] == 'call'], [x for x in records if x['type'] == 'release']


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--freej', type=Path, required=True)
    parser.add_argument('--ffmpeg', type=Path, required=True)
    parser.add_argument('--scratch', type=Path, required=True)
    args = parser.parse_args()
    args.scratch.mkdir(parents=True, exist_ok=True)
    root = Path(tempfile.mkdtemp(prefix='run-', dir=args.scratch)).resolve()
    freej = str(args.freej.resolve())
    env = dict(os.environ, SDL_VIDEO_DRIVER='dummy', SDL_AUDIO_DRIVER='dummy', FREEJ_TEST_STATS_CLOCK='step')
    checks = []

    def run(name, options, status=0, extra=None):
        result = subprocess.run([freej, *options], cwd=root, env=dict(env, **(extra or {})),
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=8)
        (root / (name + '.stdout')).write_bytes(result.stdout)
        (root / (name + '.stderr')).write_bytes(result.stderr)
        checks.append(dict(case=name, command=[freej, *options], exit=result.returncode, expected=status))
        (root / 'results.json').write_text(json.dumps(checks, indent=2) + '\n')
        assert result.returncode == status, (name, result.returncode, result.stderr)
        return result

    for i, bad in enumerate([['--pacing'], ['--pacing='], ['--pacing=auto'], ['--pacing=Deadline'],
                             ['--pacing-extra'], ['--pacing=legacy', '--pacing=deadline'],
                             ['--pacing', 'legacy', '-j', 'missing.js', '--pacing=legacy']]):
        result = run('invalid-' + str(i), bad, 2)
        assert b'pacing' in result.stderr and not result.stdout
    for i, options in enumerate([['--help'], ['-h'], ['--pacing=legacy', '--help'],
                                  ['--pacing', 'deadline', '-h']]):
        result = run('help-' + str(i), options)
        assert b'usage: freej' in result.stdout and b'--pacing=deadline|legacy' in result.stdout
        assert not result.stderr

    script = ('var l=new GeometryLayer(16,16);add_layer(l);l.start();'
              'var rates=[30,30,60,24];for(var n=0;n<4;++n){set_fps(rates[n]);'
              'if(n==1){l.stop();l.start();}'
              'l.draw(g=>{g.clear(0xff204060+n);});run(0);}echo("samples=4");quit();')
    (root / 'show.js').write_text(script)
    # A selector-looking script filename remains a filename after -j.
    (root / '--pacing=legacy').write_text('echo("path-ok");quit();')
    expected_line(run('selector-path', ['-j', '--pacing=legacy']).stdout, 'path-ok')
    pixels = []
    policies = [('default', []), ('deadline', ['--pacing=deadline']), ('legacy', ['--pacing=legacy'])]
    for name, mode in policies:
        capture = root / (name + '.rgba')
        stats = root / (name + '.jsonl')
        trace = root / (name + '-pacing.jsonl')
        result = run(name, ['--frame-stats=' + str(stats), *mode, '-j', 'show.js'],
                     extra=dict(FREEJ_SHOW_CAPTURE=str(capture), FREEJ_TEST_PACING_CLOCK='step',
                                FREEJ_TEST_PACING_TRACE=str(trace)))
        expected_line(result.stdout, 'samples=4')
        raw = capture.read_bytes()
        assert len(raw) == 4 * 16 * 16 * 4
        pixels.append(raw)
        records = [json.loads(line) for line in stats.read_text().splitlines()]
        assert records[0]['clock'] == 'injected' and records[-1]['type'] == 'summary'
        _, calls, ticks = pacing_trace(trace)
        assert len(calls) == 4 and all(x['kind'] == 'single' for x in calls)
        # Work is injected as 10ms before the real run(0) call. SDL's last
        # sub-ms wait rounds up; a same-rate call must preserve phase.
        expected_ticks = [43000000, 86000000, 113000000, 165000000] if name == 'legacy' else [34000000, 67000000, 84000000, 126000000]
        assert [x['clock_ns'] for x in ticks] == expected_ticks, 'actual show pacing ignored or reset'
        assert [x['step'] for x in ticks] == [1, 2, 3, 4] and all(x['injected_work_ns'] == 10000000 for x in ticks)
        checks[-1].update(injected_release_ns=expected_ticks)
        overrun = root / (name + '-overrun.jsonl')
        run(name + '-overrun', [*mode, '-j', 'show.js'], extra=dict(FREEJ_TEST_PACING_CLOCK='step',
            FREEJ_TEST_PACING_WORK_NS='50000000', FREEJ_TEST_PACING_TRACE=str(overrun)))
        _, _, debt = pacing_trace(overrun)
        if name != 'legacy': assert all(x['waits'] == 0 for x in debt), 'overrun added a wait'
        else: assert all(x['waits'] > 0 for x in debt), 'legacy post-work wait lost'
        positive = root / (name + '-positive.jsonl')
        (root / 'positive.js').write_text('set_fps(30);run(0);run(0.01);run(0);echo("positive-ok");quit();')
        result = run(name + '-positive', [*mode, '-j', 'positive.js'], extra=dict(
            FREEJ_TEST_PACING_CLOCK='step', FREEJ_TEST_PACING_TRACE=str(positive)))
        expected_line(result.stdout, 'positive-ok')
        _, calls, releases = pacing_trace(positive)
        assert [x['kind'] for x in calls] == ['single', 'positive', 'single']
        assert calls[1]['reads'] == 0 and calls[1]['sleeps'] == 0, 'positive run used live pacing'
        positive_ticks = [43000000, 43000000, 86000000] if name == 'legacy' else [34000000, 34000000, 68000000]
        assert [x['clock_ns'] for x in releases] == positive_ticks, 'positive run did not re-anchor next single step'
        assert releases[1]['waits'] == 0
        checks[-1].update(injected_release_ns=positive_ticks, positive_pacing_reads=0, positive_pacing_sleeps=0)
        (root / 'failure.js').write_text('set_fps(30);run(0);throw new Error("pacing-exception");')
        assert b'pacing-exception' in run(name + '-exception', [*mode, '-j', 'failure.js'], 1).stderr
        (root / 'cancel.js').write_text('set_fps(1);while(true)run(0);')
        run(name + '-cancel', [*mode, '-j', 'cancel.js'], extra=dict(FREEJ_TEST_QUIT_MS='50'))
        # Indexed exports never wait on live pacing. Decode pixels rather than
        # comparing container metadata, and keep the endpoint exclusive.
        destination = root / (name + '.mkv')
        export_trace = root / (name + '-export.jsonl')
        run(name + '-export', [*mode, 'edit', 'render', '--show', 'show.js', '--size', '16', '16',
                               '--fps', '30', '--duration', '4/30', '-o', str(destination)], extra=dict(
            FREEJ_TEST_PACING_CLOCK='step', FREEJ_TEST_PACING_TRACE=str(export_trace)))
        _, calls, releases = pacing_trace(export_trace)
        assert len(calls) == 4 and all(x['kind'] == 'export' for x in calls)
        assert all(x['reads'] == 0 and x['sleeps'] == 0 and x['clock_ns'] == 0 for x in calls), 'export used live pacing'
        assert not releases, 'export entered live release scheduling'
        decoded = subprocess.run([str(args.ffmpeg.resolve()), '-v', 'error', '-i', str(destination),
                                  '-f', 'rawvideo', '-pix_fmt', 'rgba', '-threads', '1', 'pipe:1'],
                                 stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=10)
        assert decoded.returncode == 0, decoded.stderr
        assert decoded.stdout == raw, name + ' export/live pixels differ'
        checks[-1].update(decoded_frames=len(decoded.stdout) // 1024,
                          decoded_sha256=hashlib.sha256(decoded.stdout).hexdigest(),
                          export_pacing_reads=0, export_pacing_sleeps=0)
    assert pixels[0] == pixels[1] == pixels[2], 'pacing policy changed samples or pixels'
    # Exercise both sinks in the real Windows build. Variable live timestamps
    # must not cause the decoder to insert or discard pictures.
    for mode in ('capture', 'render', 'live'):
        path = root / ('both-' + mode + '.mkv')
        if mode == 'capture':
            run('both-' + mode, ['--record-show', str(path), '-j', 'show.js'])
        else:
            run('both-' + mode, ['edit', 'render', '--show', 'show.js', '--size', '16', '16',
                                 '--fps', '30', '--duration', '4/30', '--monitor', mode, '-o', str(path)])
        decoded = subprocess.check_output([str(args.ffmpeg.resolve()), '-v', 'error', '-i', str(path),
                                           '-fps_mode', 'passthrough', '-enc_time_base', '1:1000',
                                           '-f', 'rawvideo', '-pix_fmt', 'rgba',
                                           '-threads', '1', 'pipe:1'], timeout=10)
        assert decoded == pixels[0], mode + ' changed the recorded pictures'
    run('record-failure', ['--record-show', 'failed.mkv', '-j', 'failure.js'], 1)
    assert not (root / 'failed.mkv').exists() and not list(root.glob('*.freej-part'))
    # Actual BASE Audio::played and early-drain continuation, not a second
    # scheduler clock. The secondary tone must never reach the output queue.
    fixtures = json.loads(Path(__file__).with_name('show-fixtures.json').read_text())
    fixture = next(x for x in fixtures['fixtures'] if x['name'].startswith('base '))
    media = base64.b64decode(fixture['base64'], validate=True)
    assert hashlib.sha256(media).hexdigest() == fixture['sha256']
    (root / 'silent.mkv').write_bytes(media)
    for audio_name, duration in [('primary', 1.), ('early-drain', .18)]:
        expected = b''
        for which, tone in [('base', 440), ('second', 1000)]:
            count = round(48000 * (duration if which == 'base' else 1))
            pcm = struct.pack('<' + 'f' * count, *[.125 * math.sin(2 * math.pi * tone * n / 48000) for n in range(count)])
            raw = root / (audio_name + '-' + which + '.f32'); raw.write_bytes(pcm)
            encoded = subprocess.run([str(args.ffmpeg.resolve()), '-v', 'error', '-y', '-i', str(root / 'silent.mkv'),
                '-f', 'f32le', '-ar', '48000', '-ac', '1', '-i', str(raw), '-map', '0:v', '-map', '1:a',
                '-c:v', 'copy', '-c:a', 'pcm_f32le', str(root / (audio_name + '-' + which + '.mkv'))],
                stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=15)
            assert encoded.returncode == 0, encoded.stderr
            if which == 'base': expected = pcm
        (root / 'audio.js').write_text('var a=new MovieLayer("' + audio_name + '-base.mkv");'
            'var b=new MovieLayer("' + audio_name + '-second.mkv");add_layer(a);add_layer(b);'
            'a.start();b.start();set_fps(30);run(0);run(0);run(0);run(0.55);echo("audio-ok");quit();')
        for name, mode in policies:
            prefix = root / (audio_name + '-' + name)
            result = run(audio_name + '-' + name, [*mode, '-j', 'audio.js'],
                         extra=dict(FREEJ_PLAYBACK_CAPTURE=str(prefix)))
            expected_line(result.stdout, 'audio-ok')
            actual = prefix.with_suffix('.f32').read_bytes()
            assert actual and actual == expected[:len(actual)], 'primary PCM or secondary suppression changed'
            if audio_name == 'early-drain': assert actual == expected, 'early-drain samples lost'
            rows = list(csv.DictReader(prefix.with_suffix('.csv').open()))
            assert rows and int(rows[-1]['clock_us']) >= 550000, 'played clock stalled on drain'
            assert max(int(row['queued_bytes']) for row in rows) <= 48000 * 4 // 2, 'audio queue exceeded its cap'
            checks[-1].update(primary_samples=len(actual) // 4, last_clock_us=int(rows[-1]['clock_us']),
                              audio_sha256=hashlib.sha256(actual).hexdigest())
    (root / 'results.json').write_text(json.dumps(checks, indent=2) + '\n')
    print(f'windows-live-cli: {len(checks)} cases passed; three modes, four-frame pixel fixture per mode; evidence {root}')


if __name__ == '__main__':
    main()
