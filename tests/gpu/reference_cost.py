# SPDX-License-Identifier: GPL-3.0-or-later
"""Reproduce indexed Linux CPU export costs with locally generated inputs."""

import argparse
from bisect import bisect_right
import copy
from datetime import datetime, timezone
from fractions import Fraction
import hashlib
import json
import math
import os
from pathlib import Path
import platform
import re
import resource
import runpy
import shutil
import subprocess
import sys
import tempfile
import time


ROOT = Path(__file__).resolve().parents[2]
SCENES = ('single', 'moving', 'mixed', 'scripted', 'movie')
FPS = 60
PROFILES = {'ci': (((80, 60),), 6, 1, 2),
            'matrix': (((1920, 1080), (3840, 2160)), 12, 2, 1)}
STAGES = {
    'decode': None,
    'script_rasterisation': ('raster', 'gradient'),
    'effects': ('filter',),
    'composition': ('blend', 'scale'),
    'presentation': ('present',),
    'colour_conversion': ('conversion',),
    'packing': ('pack',),
    'writer': ('writer',),
    'waits': ('intentional_wait', 'queue_wait', 'sync'),
    'copies': ('transfer',),
}
REQUIRED_STAGES = {
    'single': ('composition',),
    'moving': ('composition', 'script_rasterisation'),
    'mixed': ('composition', 'script_rasterisation', 'effects'),
    'scripted': ('composition', 'script_rasterisation'),
    'movie': (),
}
SHOW_HEADER = '''
function placed(layer, x, y) {
    add_layer(layer);
    layer.set_blit("SRCALPHA");
    layer.set_position(x, y);
    layer.start();
    return layer;
}
'''


def emit(path, value):
    path.write_text(json.dumps(value, indent=2) + '\n', encoding='utf-8')


def require(condition, message):
    if not condition:
        raise ValueError(message)


def now():
    return datetime.now(timezone.utc).isoformat()


def run_case_process(argv):
    # This process has precisely one child, so RUSAGE_CHILDREN belongs to the
    # measured FreeJ invocation and cannot inherit an earlier case's RSS.
    output = Path(argv[0])
    start = time.monotonic_ns()
    with output.with_suffix('.stdout').open('wb') as stdout, output.with_suffix('.stderr').open('wb') as stderr:
        result = subprocess.run(argv[1:], stdout=stdout, stderr=stderr, timeout=180, check=False)
    elapsed = time.monotonic_ns() - start
    usage = resource.getrusage(resource.RUSAGE_CHILDREN)
    emit(output, {'exit': result.returncode, 'wall_ns': elapsed,
                  'user_cpu_ns': round(usage.ru_utime * 1e9), 'system_cpu_ns': round(usage.ru_stime * 1e9),
                  'cpu_ns': round((usage.ru_utime + usage.ru_stime) * 1e9),
                  'peak_rss_bytes': usage.ru_maxrss * 1024})


def media_fixture(directory, scene, width, height, samples, run, ffmpeg):
    directory.mkdir()
    if scene == 'movie':
        movie = directory / 'source.mkv'
        run(directory, 'make-movie', ffmpeg, '-v', 'error', '-f', 'lavfi', '-i',
            f'testsrc2=size={width}x{height}:rate={FPS}', '-frames:v', str(samples),
            '-pix_fmt', 'bgr0', '-c:v', 'ffv1', '-threads', '1', movie)
        project = directory / 'movie.json'
        zero = {'num': 0, 'den': 1}
        emit(project, {
            'format': 'freej-edit', 'version': 2, 'id': 'movie', 'revision': 1,
            'canvas': {'width': width, 'height': height}, 'cadence': {'num': FPS, 'den': 1},
            'audio': {'sample_rate': 48000, 'channels': 1},
            'assets': [{'id': 'movie-source', 'path': movie.name}],
            'tracks': [{'id': 'picture', 'kind': 'video'}],
            'clips': [{'id': 'movie-clip', 'asset': 'movie-source', 'track': 'picture', 'stream': 0,
                       'at': zero, 'range': {'unit': 'frames', 'start': 0, 'end': samples},
                       'fade_in': zero, 'fade_out': zero,
                       'transform': {'fit': 'fit', 'rotation': 0, 'crop': None}}],
        })
        return (project, movie), [project]

    script = directory / 'show.js'
    base = f'const base = placed(new GeometryLayer({width}, {height}), 0, 0);\n'
    base += 'base.draw(g => g.clear(0x102030ff));\n'
    drawer = {
        'single': 'on_show_frame(() => {});\n',
        'moving': '''
            const first = placed(new VectorLayer(tile, tile), 0, 0);
            const second = placed(new VectorLayer(tile, tile), 0, 0);
            on_show_frame(() => {
                const n = show_time().frame;
                first.draw(g => {
                    g.clear(); g.color(0xd05a40ff);
                    g.fillRect(n, 1, tile / 4, tile / 2);
                });
                second.draw(g => {
                    g.clear(); g.color(0x50c070ff);
                    g.fillRect(tile / 2, n + 1, tile / 4, tile / 2);
                });
            });
        ''',
        'mixed': '''
            const filtered = placed(new VectorLayer(tile, tile), 2, 1);
            filtered.add_filter(new Filter("brightness"));
            filtered.add_filter(new Filter("sobel"));
            on_show_frame(() => {
                filtered.draw(g => {
                    g.clear(0x503090ff);
                    g.color(0x90d040ff);
                    g.fillRect(show_time().frame + 1, 2, tile / 2, tile / 2);
                });
            });
        ''',
        'scripted': '''
            srand(0);
            const art = placed(new VectorLayer(tile, tile), 1, 1);
            on_show_frame(() => {
                const n = show_time().frame;
                const y = rand() % (tile / 2);
                art.draw(g => {
                    g.clear();
                    g.beginPath();
                    g.moveTo(0, y);
                    g.lineTo(n + 9, tile - 1);
                    g.lineTo(tile - 1, y + 2);
                    g.setLineWidth(2);
                    g.stroke(230, 120, 55, 255);
                });
            });
        ''',
    }[scene]
    script.write_text(SHOW_HEADER + base + f'const tile = {min(256, height // 2 // 8 * 8)};\n' + drawer,
                      encoding='utf-8')
    return (script,), ['--show', script, '--size', str(width), str(height), '--fps', str(FPS),
                       '--duration', str(Fraction(samples, FPS))]


def complete_span(span):
    return span['end_ns'] is not None and not span['counts']['overflow']


def summarize_counters(trace, width, height, samples, warmup):
    summary, spans = trace['summary'], trace['spans']
    require(trace['header']['renderer'] == 'cpu-fallback-compiled-out', 'unexpected trace backend')
    require(trace['header']['clock'] == 'monotonic-steady', 'synthetic clocks cannot measure host cost')
    require(summary['status'] == 0 and summary['termination'] == 'return', 'trace failed')
    require(not summary['dropped_spans'] and not summary['dropped_samples'], 'incomplete counter inventory')
    require(all(complete_span(span) for span in spans), 'incomplete span counters')
    writer = [span for span in spans if span['stage'] == 'writer' and span.get('source_frame') is not None]
    require([span['source_frame'] for span in writer] == list(range(samples)), 'missing or duplicated writer frame')
    require(all(span['counts'].get('calls') == 1 and span['counts'].get('bytes') == width * height * 4
                for span in writer), 'incomplete writer counters')
    require(summary['backend_work'] == dict.fromkeys(('draw_passes', 'upload_calls', 'upload_bytes',
                'download_calls', 'download_bytes', 'texture_bytes', 'fallbacks'), 0), 'unexpected GPU counters')
    stage_rows = {}
    for boundary, stages in STAGES.items():
        selected = [span for span in spans if stages and span['stage'] in stages]
        stage_rows[boundary] = {
            'observed_scopes': len(selected),
            'observed_scope_ns': sum(span['end_ns'] - span['begin_ns'] for span in selected) if selected else None,
            'observed_bytes': sum(span['counts']['bytes'] for span in selected)
                              if selected and all(span['counts']['bytes'] is not None for span in selected) else None,
        }
    service = sorted(span['end_ns'] - span['begin_ns'] for span in writer[warmup:])
    first, last = trace['frames'][0], trace['frames'][-1]
    require(first['begin_ns'] <= writer[0]['begin_ns'] <= writer[-1]['end_ns'] <= last['end_ns'],
            'writer outside measured trace')
    return {'stages': stage_rows, 'gpu_compiled_out_counters': summary['backend_work'],
            'unattributed_return_intervals': summary['incomplete_samples'],
            'unattributed_ns': summary['exclusive_ns']['unobserved'],
            'before_first_writer_call_ns': writer[0]['begin_ns'] - first['begin_ns'],
            'after_last_writer_return_ns': last['end_ns'] - writer[-1]['end_ns'],
            'writer_return_ns': {'p50': service[math.ceil(len(service) * .5) - 1],
                                 'p95': service[math.ceil(len(service) * .95) - 1]},
            'writer_returns_over_budget': sum(value * FPS > 10**9 for value in service),
            'writer_payload_bytes': sum(span['counts']['bytes'] for span in writer),
            'latency_from_release_ns': None, 'paced_deadline_misses': None, 'device_peak_bytes': None,
            'host_copy_total_bytes': None, 'bus_transfer_total_bytes': None}


def verify_identity(record, source, gpu):
    require(record['source'] == source, 'stale source revision')
    require(record['backend'] == gpu and gpu.get('compiled') == 'none' and gpu.get('used') == 'cpu',
            'unexpected renderer backend')
    require(record['hardware'] == {'qualification': None, 'device': None}, 'synthetic hardware claim')


def inspect_movie(path, directory, label, width, height, samples, run, ffmpeg, ffprobe, oracle):
    probe = json.loads(run(directory, label + '-probe', ffprobe, '-v', 'error', '-select_streams', 'v:0',
                           '-count_frames', '-show_frames', '-show_entries',
                           'stream=codec_name,pix_fmt,width,height,avg_frame_rate,time_base,nb_read_frames:'
                           'frame=pts,width,height:format=duration', '-of', 'json', path))
    video = oracle['validate_probe'](probe, width, height, FPS, Fraction(samples, FPS))
    raw = run(directory, label + '-rgba', ffmpeg, '-v', 'error', '-i', path, '-map', '0:v:0',
              '-pix_fmt', 'rgba', '-threads', '1', '-fps_mode', 'passthrough',
              '-f', 'framehash', '-hash', 'sha256', '-')
    records = [line.split(',') for line in raw.decode('ascii').splitlines() if not line.startswith('#')]
    require(len(records) == samples, 'missing decoded frames')
    hashes = []
    for row in records:
        stream, _dts, _pts, _duration, size, digest = (value.strip() for value in row)
        require(stream == '0' and int(size) == width * height * 4 and re.fullmatch('[0-9a-f]{64}', digest),
                'decoded frame layout or SHA-256 differs')
        hashes.append(digest)
    return {'video': video, 'pts': [frame['pts'] for frame in probe['frames']], 'rgba_sha256': hashes}


def movie_source_map(decoded):
    base = Fraction(decoded['video']['time_base'])
    times = [tick * base for tick in decoded['pts']]
    # Matroska rounds source PTS to milliseconds. Resolve the last source
    # picture at or before each exact timeline tick.
    return [bisect_right(times, Fraction(index, FPS)) - 1 for index in range(len(times))]


def negatives(manifest, source, gpu, trace, width, height, samples, warmup):
    def rejected(label, error_text, validate, value):
        try:
            validate(value)
        except ValueError as error:
            require(error_text in str(error), f'{label} raised unexpected error: {error}')
            return label
        raise ValueError(f'negative control escaped: {label}')

    trace_check = lambda value: summarize_counters(value, width, height, samples, warmup)
    identity_check = lambda value: verify_identity(value, source, gpu)
    wrong_backend = dict(manifest, backend=dict(gpu, used='vulkan'))
    stale = dict(manifest, source=dict(source, head='0' * 40))
    synthetic = dict(manifest, hardware={'qualification': 'physical-gpu', 'device': 'synthetic'})
    missing = dict(trace, spans=[span for span in trace['spans']
                   if not (span['stage'] == 'writer' and span.get('source_frame') == 0)])
    partial = copy.deepcopy(trace)
    next(span for span in partial['spans']
         if span['stage'] == 'writer' and span.get('source_frame') == 0)['counts']['bytes'] = None
    return [rejected('wrong-backend', 'unexpected renderer backend', identity_check, wrong_backend),
            rejected('stale-revision', 'stale source revision', identity_check, stale),
            rejected('synthetic-hardware', 'synthetic hardware claim', identity_check, synthetic),
            rejected('missing-frame', 'missing or duplicated writer frame', trace_check, missing),
            rejected('incomplete-counters', 'incomplete writer counters', trace_check, partial)]


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--freej', required=True, type=Path)
    ap.add_argument('--profile', choices=PROFILES, default='ci')
    ap.add_argument('--output', required=True, type=Path)
    args = ap.parse_args(argv)
    require(sys.platform == 'linux', 'CPU reference accounting requires Linux')
    freej = args.freej.resolve(strict=True)
    ffmpeg, ffprobe = (shutil.which(tool) for tool in ('ffmpeg', 'ffprobe'))
    require(ffmpeg and ffprobe, 'independent FFmpeg and ffprobe tools are required')
    identity = runpy.run_path(str(ROOT / 'tests/reference-workload.py'))
    oracle = runpy.run_path(str(ROOT / 'tests/reference-frames.py'))
    diagnostics = runpy.run_path(str(ROOT / 'tests/frame-diagnostics.py'))
    cache = freej.parent.parent / 'CMakeCache.txt'
    flags = {line.split(':', 1)[0]: line.split('=', 1)[1] for line in cache.read_text().splitlines()
             if line and not line.startswith(('#', '//')) and ':' in line.split('=', 1)[0] and '=' in line}
    require(Path(flags['CMAKE_HOME_DIRECTORY']).resolve() == ROOT
            and flags['FREEJ_NATIVE_PROFILE'] == 'static' and flags['CMAKE_BUILD_TYPE'] == 'Release'
            and flags['FREEJ_FREI0R_BACKEND_RESOLVED'] == 'BUNDLE', 'expected a source-matched strict static Release build')
    overrides = ('FREEJ_TEST_', 'VK_', 'FREEJ_SHOW_', 'FREEJ_GPU_')
    env = {key: value for key, value in os.environ.items() if not key.startswith(overrides)}
    env.update(SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy',
               SDL_VIDEO_DRIVER='dummy', SDL_AUDIO_DRIVER='dummy', LC_ALL='C')
    tool_env = {key: value for key, value in env.items() if key != 'LD_LIBRARY_PATH'}
    args.output.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix='cpu-reference-', dir=args.output.resolve()))
    source = identity['source_identity'](ROOT)
    cpu_info = Path('/proc/cpuinfo').read_text(encoding='utf-8')
    cpu = re.search(r'^model name\s*:\s*(.+)$', cpu_info, flags=re.MULTILINE)
    manifest = {'schema': 1, 'profile': args.profile, 'observed_at': now(), 'source': source, 'status': 'failed',
                'hardware': {'qualification': None, 'device': None}, 'commands': [], 'cases': [], 'controls': [],
                'environment': {'kernel': platform.release(), 'system': platform.system(),
                                'architecture': platform.machine(), 'affinity': sorted(os.sched_getaffinity(0)),
                                'processor': cpu[1] if cpu else platform.processor() or None},
                'build_cache': identity['file_identity'](cache), 'executable': identity['file_identity'](freej),
                'version_attestation': None}
    target_inputs = cache.with_name('target-inputs.json')
    manifest['target_inputs'] = identity['file_identity'](target_inputs) if target_inputs.is_file() else None

    def run(directory, label, *command):
        argv = list(map(str, command))
        target = directory / label
        stdout, stderr = target.with_suffix('.stdout'), target.with_suffix('.stderr')
        selected_env = env if argv[0] == str(freej) else tool_env
        with stdout.open('wb') as out, stderr.open('wb') as err:
            result = subprocess.run(argv, cwd=directory, env=selected_env, stdout=out, stderr=err, timeout=190,
                                    check=False)
        manifest['commands'].append({'argv': argv, 'cwd': str(directory), 'exit': result.returncode,
                                     'observed_at': now(), 'stdout': stdout.name, 'stderr': stderr.name})
        require(result.returncode == 0, f'{label} exited {result.returncode}; see {stderr}')
        return stdout.read_bytes()

    try:
        run(work, 'gpu-info', freej, '--gpu-info')
        gpu_info = (work / 'gpu-info.stderr').read_text(encoding='utf-8')
        gpu = dict(re.findall(r'(?:^| )(compiled|used|reason|adapter)=([^\s]+)', gpu_info))
        manifest['backend'] = gpu
        verify_identity(manifest, source, gpu)
        capabilities = json.loads(run(work, 'capabilities', freej, 'edit', 'capabilities', '--json'))
        require(capabilities['executable_sha256'] == manifest['executable']['sha256'], 'executable identity differs')
        inventory = capabilities['frei0r_inventory']
        available = {plugin['canonical_id'] for plugin in inventory['plugins'] if plugin['registered']}
        require({'brightness', 'sobel'} <= available and inventory['bundle'], 'fixture filter inventory unavailable')
        manifest['provider'] = inventory['bundle']
        run(work, 'ffmpeg-version', ffmpeg, '-version')
        run(work, 'ffprobe-version', ffprobe, '-version')
        sizes, samples, warmup, repeats = PROFILES[args.profile]
        for width, height in sizes:
            for scene in SCENES:
                cell = work / f'{width}x{height}-{scene}'
                cell.mkdir()
                inputs, render_args = media_fixture(cell / 'inputs', scene, width, height, samples, run, ffmpeg)
                input_ids = [identity['file_identity'](path) for path in inputs]
                expected = None
                source_map = None
                if scene == 'movie':
                    original = inspect_movie(inputs[1], cell, 'source', width, height, samples, run, ffmpeg, ffprobe, oracle)
                    source_map = movie_source_map(original)
                    require(min(source_map) == 0, 'movie has no opening source picture')
                    expected = dict(original, rgba_sha256=[original['rgba_sha256'][index] for index in source_map])
                for number in range(1, repeats + 1):
                    folder = cell / f'run-{number}'
                    folder.mkdir()
                    trace_path, output, usage_path = (folder / name for name in ('stats.jsonl', 'render.mkv', 'process.json'))
                    command = [freej, f'--frame-stats={trace_path}', 'edit', 'render', *render_args,
                               '--preset', 'reference', '--json', '-o', output]
                    measurement = [sys.executable, '-B', Path(__file__).resolve(), '_measure', usage_path, *command]
                    run(folder, 'measure', *measurement)
                    usage = json.loads(usage_path.read_text())
                    manifest['commands'][-1].update({'measured_argv': list(map(str, command)),
                                                     'measured_exit': usage['exit'],
                                                     'env': {k: env[k] for k in ('SDL_VIDEODRIVER', 'SDL_AUDIODRIVER',
                                                                                'LC_ALL')}})
                    require(usage['exit'] == 0, f'render failed; see {usage_path.with_suffix(".stderr")}')
                    require(usage['wall_ns'] > 0 and usage['peak_rss_bytes'] > 0, 'incomplete process counters')
                    render = json.loads(usage_path.with_suffix('.stdout').read_text())
                    require(render['ok'] and render['frames'] == samples, 'unexpected render frame count')
                    trace = diagnostics['validate'](trace_path)
                    counters = summarize_counters(trace, width, height, samples, warmup)
                    for boundary in ('packing', 'writer') + REQUIRED_STAGES[scene]:
                        require(counters['stages'][boundary]['observed_scopes'] > 0,
                                f'{scene}: missing {boundary} evidence')
                    pixels = inspect_movie(output, folder, 'output', width, height, samples, run, ffmpeg, ffprobe, oracle)
                    require((len(set(pixels['rgba_sha256'])) == 1) == (scene == 'single'), f'incorrect motion for {scene}')
                    if expected:
                        require(pixels == expected, f'{scene} decoded output differs from reference')
                    expected = pixels
                    require(input_ids == [identity['file_identity'](path) for path in inputs], 'input changed during replay')
                    manifest['cases'].append(dict(scene=scene, size=[width, height], fps=FPS, samples=samples,
                        warmup=warmup, run=number, inputs=input_ids, output=identity['file_identity'](output),
                        trace=identity['file_identity'](trace_path), decoded=pixels, movie_source_frames=source_map,
                        process=usage,
                        process_report=identity['file_identity'](usage_path),
                        export_fps=samples * 1e9 / usage['wall_ns'], counters=counters))
                    if not manifest['controls']:
                        manifest['controls'] = negatives(manifest, source, gpu, trace, width, height, samples, warmup)
        verify_identity(manifest, identity['source_identity'](ROOT), gpu)
        manifest['status'] = 'passed'
    finally:
        manifest['completed_at'] = now()
        emit(work / 'report.json', manifest)
    print(f'PASS {len(manifest["cases"])} CPU exports at {FPS} fps; '
          f'{len(manifest["controls"])} counter controls; evidence {work}')
    return 0


if __name__ == '__main__' and sys.argv[1:2] == ['_measure']:
    run_case_process(sys.argv[2:])
