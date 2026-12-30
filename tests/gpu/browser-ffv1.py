#!/usr/bin/env python3
"""Verify FFV1 from physical browser matrix reference frames, outside timing."""

import argparse
from decimal import Decimal
import gzip
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile


def require(condition, reason):
    if not condition:
        raise ValueError(reason)


def fingerprint(data):
    return hashlib.sha256(data).hexdigest()


def execute(command, data=None):
    result = subprocess.run(command, input=data, capture_output=True, timeout=120)
    if result.returncode:
        raise RuntimeError(f'{Path(command[0]).name} exit {result.returncode}: '
                           + result.stderr.decode(errors='replace').strip()[:1000])
    return result.stdout


def verify(receipt, ffmpeg, ffprobe):
    report = json.loads(gzip.decompress(receipt.read_bytes()))
    require(report.get('schema') == 3 and report.get('physical') is True, 'expected a physical matrix receipt')
    width, height, fps, output = (report['cohort'][key] for key in ('width', 'height', 'fps', 'output'))
    require(output in {'export', 'combined'} and fps in {30, 60}, 'expected an indexed writer cohort')
    extent = width * height * 4
    require(0 < extent <= 1920 * 1080 * 4, 'unexpected capture extent')
    groups = report['groups']
    require(len(groups) == 3, 'missing matched writer repetitions')
    expected = groups[0]['reference']['validation']
    require(len(expected) == 4, 'missing reference frames')
    evidence = {}
    with tempfile.TemporaryDirectory(dir=receipt.parent, prefix='ffv1-') as scratch:
        for mode in ('cpu', 'gpu'):
            for group in groups:
                row = group['reference'] if mode == 'cpu' else next(row for row in group['candidates'] if row['mode'] == mode)
                require(row['status'] == 'measured' and row['validation'] == expected, f'{mode} writer oracle differs')
            raw = b''
            for index, frame in enumerate(expected):
                capture = Path(str(receipt) + '.rgba') / f'{mode}-{index}.gz'
                with gzip.open(capture, 'rb') as stream:
                    data = stream.read(extent + 1)
                require(len(data) == extent and fingerprint(data) == frame['logical'] and frame['index'] == index and
                        frame['seconds'] == index / fps, f'{mode} frame {index}: capture differs from oracle')
                raw += data
            media = str(Path(scratch) / f'{mode}.mkv')
            encode = [ffmpeg, '-v', 'error', '-nostdin', '-n', '-f', 'rawvideo', '-pixel_format', 'rgba',
                      '-video_size', f'{width}x{height}', '-framerate', str(fps), '-i', 'pipe:0',
                      '-c:v', 'ffv1', '-pix_fmt', 'bgra', media]
            execute(encode, raw)
            decode = [ffmpeg, '-v', 'error', '-nostdin', '-i', media, '-map', '0:v:0',
                      '-f', 'rawvideo', '-pix_fmt', 'rgba', 'pipe:1']
            decoded = execute(decode)
            require(decoded == raw, f'{mode} decoded pixels or frame count differ')
            probe = [ffprobe, '-v', 'error', '-select_streams', 'v:0', '-show_frames', '-show_streams',
                     '-show_entries', 'stream=codec_name,pix_fmt,time_base:frame=pts_time', '-of', 'json', media]
            info = json.loads(execute(probe))
            require(len(info['streams']) == 1 and info['streams'][0]['codec_name'] == 'ffv1' and
                    info['streams'][0]['pix_fmt'] == 'bgra', f'{mode} unexpected recording codec or pixel format')
            numerator, denominator = map(Decimal, info['streams'][0]['time_base'].split('/'))
            tick = numerator / denominator
            timestamps = [frame['pts_time'] for frame in info['frames']]
            require(len(timestamps) == len(expected) and all(
                abs(Decimal(ts) - Decimal(i) / fps) <= tick / 2 for i, ts in enumerate(timestamps)),
                f'{mode} recording timestamps or frame count differ')
            encoded = Path(media).read_bytes()
            evidence[mode] = {'frames': len(timestamps), 'timestamps': timestamps, 'time_base': str(tick),
                              'rgba_sha256': fingerprint(raw), 'ffv1_sha256': fingerprint(encoded),
                              'ffv1_bytes': len(encoded),
                              'commands': [encode, decode, probe]}
    require(evidence['cpu']['rgba_sha256'] == evidence['gpu']['rgba_sha256'] and
            evidence['cpu']['timestamps'] == evidence['gpu']['timestamps'], 'CPU and forced-GPU recording differ')
    return {'receipt_sha256': fingerprint(receipt.read_bytes()), 'cohort': report['cohort'], 'modes': evidence}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('receipt', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--ffmpeg', default='ffmpeg')
    parser.add_argument('--ffprobe', default='ffprobe')
    args = parser.parse_args()
    result = verify(args.receipt.resolve(), args.ffmpeg, args.ffprobe)
    with args.output.open('x') as output:
        json.dump(result, output, indent=2)
        output.write('\n')
    print('PASS CPU and forced-GPU FFV1 decoded bytes, frame count and container timestamps')


if __name__ == '__main__':
    main()
