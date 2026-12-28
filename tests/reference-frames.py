"""Independent lossless export checks using existing ffprobe and ffmpeg tools.

Media timestamps are checked as sample indices, never as playback performance.
Tool failures and decoded picture mismatches have separate exit statuses.
"""
import argparse
from contextlib import contextmanager
from datetime import datetime, timezone
from fractions import Fraction
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import sys
import zlib


class ToolFailure(RuntimeError):
    pass


class FrameMismatch(ValueError):
    pass


def require(condition, message):
    if not condition:
        raise FrameMismatch(message)


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def file_hash(path):
    result = hashlib.sha256()
    with Path(path).open('rb') as stream:
        for data in iter(lambda: stream.read(1024 * 1024), b''):
            result.update(data)
    return result.hexdigest()


def checked(args, error_log=None, stdout_file=None):
    try:
        result = subprocess.run([str(x) for x in args], capture_output=True, timeout=120, check=False)
    except (OSError, subprocess.SubprocessError) as error:
        if error_log:
            error_log.write_text(type(error).__name__ + ': independent tool could not run\n')
        raise ToolFailure('independent tool could not run') from error
    if error_log:
        error_log.write_bytes(result.stderr)
    if stdout_file:
        stdout_file.write_bytes(result.stdout)
    if result.returncode:
        raise ToolFailure('independent tool exited ' + str(result.returncode))
    return result.stdout


def validate_probe(info, width, height, fps, duration):
    streams = info['streams']
    require(len(streams) == 1, 'expected exactly one selected video stream')
    stream = streams[0]
    count = Fraction(fps) * duration
    require(count > 0 and count.denominator == 1, 'duration must contain a positive integral sample count')
    expected_count = int(count)
    require(stream['codec_name'] == 'ffv1', 'expected lossless FFV1')
    require(stream['pix_fmt'] in ('bgra', 'bgr0', 'rgb24', 'rgba'), 'expected lossless RGB channel storage')
    require((stream['width'], stream['height']) == (width, height), 'native dimensions differ')
    require(Fraction(stream['avg_frame_rate']) == fps, 'sample cadence differs')
    require(Fraction(info['format']['duration']) == duration, 'duration differs')
    require(int(stream['nb_read_frames']) == expected_count, 'decoded frame count differs')
    frames = info['frames']
    require(len(frames) == expected_count, 'frame inventory count differs')
    time_base = Fraction(stream['time_base'])
    require(time_base > 0, 'invalid media clock')
    pts = [Fraction(frame['pts']) * time_base for frame in frames]
    require(pts[0] == 0 and pts[-1] < duration, 'exclusive endpoint or opening clock differs')
    require(all(a < b for a, b in zip(pts, pts[1:])), 'media clock is not strictly increasing')
    expected_ticks = []
    for index in range(expected_count):
        scaled = Fraction(index, fps) / time_base
        expected_ticks.append((2 * scaled.numerator + scaled.denominator) // (2 * scaled.denominator))
    require([frame['pts'] for frame in frames] == expected_ticks,
            'indexed media clock differs from nearest container tick')
    require(all((frame['width'], frame['height']) == (width, height) for frame in frames),
            'a decoded frame changed native dimensions')
    return {'frames': expected_count, 'fps': fps, 'time_base': str(time_base),
            'first_pts': str(pts[0]), 'last_pts': str(pts[-1]), 'endpoint': 'exclusive',
            'codec': stream['codec_name'], 'pix_fmt': stream['pix_fmt'],
            'alpha_scope': 'stored alpha' if stream['pix_fmt'] in ('bgra', 'rgba')
                           else 'opaque decoder fill; source alpha not stored'}


def probe(path, tool, output):
    data = checked([tool, '-v', 'error', '-select_streams', 'v:0', '-count_frames',
                    '-show_frames', '-show_entries',
                    'stream=codec_name,pix_fmt,width,height,avg_frame_rate,time_base,nb_read_frames:'
                    'frame=pts,width,height:format=duration', '-of', 'json', path],
                   error_log=output.with_suffix('.stderr'), stdout_file=output)
    try:
        return json.loads(data)
    except ValueError as error:
        raise ToolFailure('ffprobe returned invalid JSON') from error


@contextmanager
def decoded(path, tool, error_log):
    with error_log.open('wb') as errors:
        try:
            process = subprocess.Popen([str(tool), '-v', 'error', '-i', str(path), '-map', '0:v:0',
                '-an', '-pix_fmt', 'rgba', '-fps_mode', 'passthrough', '-f', 'rawvideo', '-'],
                stdout=subprocess.PIPE, stderr=errors)
        except OSError as error:
            raise ToolFailure('decoder could not start') from error
        try:
            yield process
            extra = process.stdout.read(1)
            require(not extra, 'decoder produced extra frames beyond the exclusive endpoint')
            status = process.wait(timeout=30)
            if status:
                raise ToolFailure('decoder exited ' + str(status))
        finally:
            process.stdout.close()
            if process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait(timeout=5)


def read_frame(process, size):
    parts = []
    remaining = size
    while remaining:
        data = process.stdout.read(remaining)
        if not data:
            raise ToolFailure('decoder ended before a complete expected frame')
        parts.append(data)
        remaining -= len(data)
    return b''.join(parts)


def metrics(reference, actual, width, channels=4):
    require(len(reference) == len(actual) and len(reference) > 0, 'picture byte counts differ')
    if reference == actual:
        return {'max_error': 0, 'mean_absolute_error': 0, 'different_channels': 0,
                'different_pixels': 0, 'outside_limit_channels': 0, 'worst': None}
    maximum = total = count = pixel_count = 0
    worst = None
    for offset in range(0, len(reference), channels):
        pixel_changed = False
        for channel in range(channels):
            index = offset + channel
            delta = abs(reference[index] - actual[index])
            total += delta
            if delta:
                count += 1
                pixel_changed = True
            if delta > maximum:
                maximum = delta
                pixel = offset // channels
                worst = {'x': pixel % width, 'y': pixel // width, 'channel': channel,
                         'reference': reference[index], 'actual': actual[index], 'difference': delta}
        pixel_count += pixel_changed
    return {'max_error': maximum, 'mean_absolute_error': total / len(reference),
            'different_channels': count, 'different_pixels': pixel_count,
            'outside_limit_channels': count, 'worst': worst}


def check_bands(frame, width, height, top, bottom, color=(2, 9, 20, 255)):
    require(len(frame) == width * height * 4, 'band picture byte count differs')
    dark = bytes(color) * width
    rows = [y for y in range(height) if frame[y * width * 4:(y + 1) * width * 4] == dark]
    require(rows == list(range(top)) + list(range(height - bottom, height)), 'terminal margin rows differ')
    return {'top': top, 'bottom': bottom, 'full_width_dark_rows': rows}


def rgba(rgb):
    require(len(rgb) % 3 == 0, 'invalid reference RGB byte count')
    result = bytearray(len(rgb) // 3 * 4)
    result[0::4], result[1::4], result[2::4] = rgb[0::3], rgb[1::3], rgb[2::3]
    result[3::4] = bytes([255]) * (len(rgb) // 3)
    return bytes(result)


def png(path, width, height, pixels, channels=4):
    require(len(pixels) == width * height * channels, 'PNG picture byte count differs')
    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))
    rows = b''.join(b'\0' + pixels[y * width * channels:(y + 1) * width * channels] for y in range(height))
    path.write_bytes(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8,
        6 if channels == 4 else 2, 0, 0, 0)) + chunk(b'IDAT', zlib.compress(rows, 6)) + chunk(b'IEND', b''))


def join_images(first, second, width, height):
    stride = width * 4
    return b''.join(first[y * stride:(y + 1) * stride] + second[y * stride:(y + 1) * stride]
                    for y in range(height))


def difference_rgb(first, second):
    return bytes(abs(a - b) for index, (a, b) in enumerate(zip(first, second)) if index % 4 != 3)


def thumbnail(frame, width, height):
    step = max(1, (width + 319) // 320)
    xs, ys = range(0, width, step), range(0, height, step)
    data = b''.join(frame[(y * width + x) * 4:(y * width + x) * 4 + 4] for y in ys for x in xs)
    return data, len(xs), len(ys)


def sheet(tiles, width, height, columns=3):
    rows = (len(tiles) + columns - 1) // columns
    output = bytearray(columns * width * rows * height * 4)
    for index, tile in enumerate(tiles):
        for y in range(height):
            start = (((index // columns) * height + y) * columns * width + index % columns * width) * 4
            output[start:start + width * 4] = tile[y * width * 4:(y + 1) * width * 4]
    return bytes(output), columns * width, rows * height


def compare_images(reference, actual, out, ffmpeg='ffmpeg'):
    out.mkdir()
    def dimensions(path):
        header = Path(path).read_bytes()[:24]
        if len(header) != 24 or header[:8] != b'\x89PNG\r\n\x1a\n':
            raise ToolFailure('contact sheet is not a readable PNG')
        return struct.unpack('>II', header[16:24])
    width, height = dimensions(reference)
    actual_size = dimensions(actual)
    require((width, height) == actual_size, 'contact sheet dimensions differ')
    pixels = [checked([ffmpeg, '-v', 'error', '-i', path, '-f', 'rawvideo', '-pix_fmt', 'rgba', '-'],
                      error_log=out / (name + '-decode.stderr'))
              for name,path in (('reference',reference), ('actual',actual))]
    result = metrics(*pixels, width)
    png(out / 'paired.png', width * 2, height, join_images(*pixels, width, height))
    png(out / 'absolute-difference.png', width, height, difference_rgb(*pixels), channels=3)
    (out / 'metrics.json').write_text(json.dumps(result, indent=2) + '\n')
    require(result['outside_limit_channels'] == 0, 'contact sheet pixels differ')
    return result


def compare_movies(first, second, opening, out, width=1920, height=1200, duration=10,
                   low_fps=30, high_fps=60, top=27, bottom=37, ffmpeg='ffmpeg', ffprobe='ffprobe'):
    require(high_fps == 2 * low_fps, 'comparison requires exactly doubled sample cadence')
    out.mkdir()
    report = {'schema': 1, 'observed_at': datetime.now(timezone.utc).isoformat(), 'status': 'running',
              'comparison': {'channel_order': 'RGBA', 'absolute_channel_limit': 0,
                             'mean_denominator': 'all four decoded channels; see stream alpha_scope'},
              'inputs': [{'path': str(path), 'sha256': file_hash(path)} for path in (first, second, opening)],
              'frames_low': [], 'frames_high': [], 'common': [], 'failures': []}
    try:
        report['streams'] = [validate_probe(probe(path, ffprobe, out / f'probe{fps}.json'),
            width, height, fps, duration) for path, fps in ((first, low_fps), (second, high_fps))]
        reference = rgba(Path(opening).read_bytes())
        require(len(reference) == width * height * 4, 'opening reference native dimensions differ')
        count = low_fps * duration
        cues = [0,15,36,72,105,135,165,198,225,255,285,299] if (low_fps, duration) == (30,10) else list(range(count))
        low_tiles, high_tiles = [], []
        with decoded(first, ffmpeg, out / 'decode-low.log') as low, decoded(second, ffmpeg, out / 'decode-high.log') as high:
            for index in range(count):
                a = read_frame(low, width * height * 4)
                b = read_frame(high, width * height * 4)
                c = read_frame(high, width * height * 4)
                report['frames_low'].append({'index': index, 'sha256': sha256(a)})
                report['frames_high'].extend([{'index': 2 * index, 'sha256': sha256(b)},
                                               {'index': 2 * index + 1, 'sha256': sha256(c)}])
                comparison = dict(metrics(a, b, width), low_index=index, high_index=2 * index,
                                  timestamp=str(Fraction(index, low_fps)))
                report['common'].append(comparison)
                if comparison['outside_limit_channels']:
                    report['failures'].append({'id': 'common-picture', **comparison})
                if index == 0:
                    report['opening'] = [metrics(reference, frame, width) for frame in (a, b)]
                    if any(result['outside_limit_channels'] for result in report['opening']):
                        report['failures'].append({'id': 'opening-reference'})
                if index in cues:
                    thumb_a, tw, th = thumbnail(a, width, height)
                    thumb_b, _, _ = thumbnail(b, width, height)
                    low_tiles.append(thumb_a)
                    high_tiles.append(thumb_b)
                if index == count - 1:
                    report['terminal'] = {'low': check_bands(a, width, height, top, bottom),
                                          'high': check_bands(c, width, height, top, bottom),
                                          'parity': metrics(a, c, width)}
                    if report['terminal']['parity']['outside_limit_channels']:
                        report['failures'].append({'id': 'terminal-parity'})
        low_sheet, sw, sh = sheet(low_tiles, tw, th)
        high_sheet, _, _ = sheet(high_tiles, tw, th)
        png(out / 'paired-common.png', sw * 2, sh, join_images(low_sheet, high_sheet, sw, sh))
        png(out / 'absolute-difference-common.png', sw, sh, difference_rgb(low_sheet, high_sheet), channels=3)
        report['cue_indices_low'] = cues
        worst_frame = max(report['common'], key=lambda result: result['max_error'])
        report['summary'] = {'common_frames': len(report['common']),
            'max_error': max(result['max_error'] for result in report['common']),
            'mean_absolute_error': sum(result['mean_absolute_error'] for result in report['common']) / count,
            'outside_limit_channels': sum(result['outside_limit_channels'] for result in report['common']),
            'worst': dict(worst_frame['worst'], low_index=worst_frame['low_index'],
                          high_index=worst_frame['high_index']) if worst_frame['worst'] else None}
        require(not report['failures'], 'decoded pictures differ; see all failure records')
        report['status'] = 'passed'
        return report
    except (FrameMismatch, ToolFailure, KeyError, ValueError) as error:
        report.update(status='tool-failure' if isinstance(error, ToolFailure) else 'frame-mismatch', error=str(error))
        raise
    finally:
        (out / 'report.json').write_text(json.dumps(report, indent=2) + '\n')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest='operation', required=True)
    images = commands.add_parser('images')
    images.add_argument('--reference', type=Path, required=True)
    images.add_argument('--actual', type=Path, required=True)
    movies = commands.add_parser('movies')
    movies.add_argument('--first', type=Path, required=True)
    movies.add_argument('--second', type=Path, required=True)
    movies.add_argument('--opening-rgb', type=Path, required=True)
    for command in (images, movies):
        command.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    try:
        if args.operation == 'images':
            compare_images(args.reference, args.actual, args.output)
        else:
            compare_movies(args.first, args.second, args.opening_rgb, args.output)
    except ToolFailure as error:
        print('tool-failure: ' + str(error), file=sys.stderr)
        return 2
    except (FrameMismatch, KeyError, ValueError) as error:
        print('frame-mismatch: ' + str(error), file=sys.stderr)
        return 1
    except (OSError, subprocess.SubprocessError) as error:
        print('tool-failure: local file/tool unavailable', file=sys.stderr)
        return 2
    print('reference frame check passed')
    return 0


if __name__ == '__main__':
    sys.exit(main())
