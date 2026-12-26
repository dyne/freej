"""Exercise the build-tree executable, retaining original frames, PCM and traces."""
import argparse
import array
import csv
import json
import math
import os
from pathlib import Path
import struct
import subprocess
import time
import wave


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--freej', required=True)
    parser.add_argument('--ffmpeg', required=True)
    parser.add_argument('--scratch', type=Path, required=True)
    args = parser.parse_args()
    args.scratch.mkdir(parents=True, exist_ok=True)
    root = args.scratch.resolve()
    cases = []

    def fixture(name, fps, count, audio_seconds=0, tone=440, offset=0, audio_delay=0):
        raw = root / (name + '.rgb')
        raw.write_bytes(b''.join(bytes((n * 8, 20, 30)) * (16*12) for n in range(count)))
        command = [args.ffmpeg, '-v', 'error', '-y', '-f', 'rawvideo', '-pixel_format',
                   'rgb24', '-video_size', '16x12', '-framerate', str(fps), '-i', str(raw)]
        expected = []
        if audio_seconds:
            # Three timestamped amplitude markers over a distinguishable tone.
            expected = [int(10000 * math.sin(2*math.pi*tone*n/48000))
                        if any(abs(n/48000-t) < .025 for t in (.1, .4, .7)) else 0
                        for n in range(round(audio_seconds*48000))]
            wav = root / (name + '.wav')
            with wave.open(str(wav), 'wb') as output:
                output.setparams((1, 2, 48000, 0, 'NONE', 'not compressed'))
                output.writeframes(struct.pack('<'+'h'*len(expected), *expected))
            command += ['-itsoffset', str(audio_delay), '-i', str(wav)]
        path = root / (name + '.mkv')
        command += ['-c:v', 'ffv1', '-pix_fmt', 'bgr0', '-c:a', 'pcm_s16le',
                    '-output_ts_offset', str(offset), str(path)]
        result = subprocess.run(command, capture_output=True, timeout=15)
        if result.returncode:
            raise AssertionError(result.stderr.decode(errors='replace'))
        return path, expected

    base, expected = fixture('base', 10, 12, 1.2)
    short, _ = fixture('short-second', 15, 6, .4, 880)
    long, _ = fixture('long-second', 15, 27, 1.8, 880)
    silent, _ = fixture('silent', 10, 12)
    early, early_pcm = fixture('early-audio', 10, 12, .3)
    shifted, shifted_pcm = fixture('timestamp-offset', 10, 12, 1.2, offset=2)
    delayed, delayed_pcm = fixture('audio-delay', 10, 12, .8, audio_delay=.2)
    corrupt = root / 'corrupt.mkv'
    corrupt.write_bytes(b'not a media container\x00'*100)

    def run(name, inputs, pcm=None, second_last=None, quit_ms=None, driver=None, error=None, remove=None):
        prefix = root / name
        env = dict(os.environ, SDL_VIDEO_DRIVER='dummy', SDL_AUDIO_DRIVER=driver or 'dummy',
                   FREEJ_PLAYBACK_CAPTURE=str(prefix))
        env.pop('FREEJ_TEST_QUIT_MS', None)
        env.pop('FREEJ_TEST_AUDIO_REMOVE', None)
        if quit_ms is not None:
            env['FREEJ_TEST_QUIT_MS'] = str(quit_ms)
        if remove:
            env['FREEJ_TEST_AUDIO_REMOVE'] = remove
        begin = time.monotonic()
        result = subprocess.run([args.freej, *map(str, inputs)], env=env,
                                capture_output=True, timeout=8)
        duration = time.monotonic()-begin
        diagnostic = result.stderr.decode(errors='replace')
        prefix.with_suffix('.log').write_text(diagnostic, encoding='utf-8')
        check = {'case': name, 'exit': result.returncode, 'seconds': duration}
        cases.append(check)
        if error:
            assert result.returncode != 0 and error in diagnostic, (name, diagnostic)
            return
        assert result.returncode == 0, (name, diagnostic)
        rows = list(csv.DictReader(prefix.with_suffix('.csv').open()))
        assert rows, name
        rows = [{k: int(v) for k, v in row.items()} for row in rows]
        assert all(a['clock_us'] < b['clock_us'] for a, b in zip(rows, rows[1:])), name
        assert max(r['queued_bytes'] for r in rows) <= 48000*4//2, name
        if quit_ms is not None:
            assert 'cancelled by window close' in diagnostic and duration < 2, diagnostic
            assert rows[-1]['clock_us'] < 600000, rows[-1]
            return
        assert 'normal EOF; primary sound drained' in diagnostic, diagnostic
        assert rows[-1]['clock_us'] >= 1150000, rows[-1]
        # Independently recover the frame counter from a decoded source pixel.
        for point in (50000, 600000, 1150000):
            row = min(rows, key=lambda r: abs(r['clock_us']-point))
            for field, fps, final in [('base', 10, 1100000), ('second', 15, second_last)]:
                if field == 'second' and final is None:
                    continue
                wanted = min(row['clock_us'], final)
                assert 0 <= wanted-row[field+'_us'] <= 1000000/fps+1000, (name, point, row)
                counter = (row[field+'_pixel'] >> 16) & 255
                assert abs(counter/8/fps*1000000-row[field+'_us']) <= 501, (name, row)
        if second_last is not None:
            assert abs(rows[-1]['second_us']-min(second_last, rows[-1]['clock_us']//66667*66667)) <= 66668, rows[-1]
        samples = array.array('f', prefix.with_suffix('.f32').read_bytes())
        if pcm is None:
            assert not samples, name
        else:
            assert len(samples) == len(pcm), (name, len(samples), len(pcm))
            assert max(abs(a-b/32768) for a, b in zip(samples, pcm)) < .00004, name
            check['primary_samples_verified'] = len(samples)
        # One normalized composition image for every trace row.
        assert prefix.with_suffix('.rgba').stat().st_size == len(rows)*16*12*4
        check['selected_frames_verified'] = len(rows)

    run('short', [base, short], expected, 333000)
    run('gpu-off', ['--gpu=off', base], expected)
    run('gpu-auto', ['--gpu=auto', base], expected)
    run('long', [base, long], expected, 1733000)
    run('silent', [silent, short], second_last=333000)
    run('early', [early, long], early_pcm, 1733000)
    run('offset', [shifted, short], shifted_pcm, 333000)
    run('delayed-audio', [delayed, short], [0]*9600+delayed_pcm, 333000)
    run('device-failure', [base], driver='freej-nonexistent-driver', error='initialize primary audio device')
    run('unrelated-removal', [base], expected, remove='unrelated')
    run('primary-removal', [base], remove='primary', error='primary audio device was removed')
    run('corruption', [corrupt], error='open movie')
    run('missing', [root/'missing.mkv'], error='open movie')
    run('quit', [base, long], quit_ms=160)
    (root/'results.json').write_text(json.dumps(cases, indent=2)+'\n')
    print(f'windows-playback: {len(cases)} cases passed; evidence {root}')


if __name__ == '__main__':
    main()
