"""Collect paired SDL3 Vulkan matrix receipts with separate pixel runs."""
import argparse
from datetime import datetime, timezone
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from native_profile_services import x11
from matrix import MODES, ComparisonError, analyze, observed_route, require, summarize

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]


def sha(path):
    with path.open('rb') as handle:
        return hashlib.file_digest(handle, 'sha256').hexdigest()


def write_json(path, data):
    path.write_text(json.dumps(data, indent=2) + '\n')


def logical_assets(workload, raw_assets, fixture_digest):
    if workload == 'single':
        # The Picture shader and CPU raster both produce this fixed solid.
        # The independent oracle checks its expected bytes for every route.
        return {'solid_rgba8': '15213cff'}
    return {'native': raw_assets, 'fixture_argument_sha256': fixture_digest}


def receipt(rows, traces, identity, mode, fixture_digest):
    meta, *raw = rows
    warmup = meta['warmup']
    require((meta['width'], meta['height'], warmup, meta['samples']) ==
            tuple(identity[key] for key in ('width', 'height', 'warmup', 'measured')),
            'mismatched native inventory')
    frames = []
    cpu = draws = 0
    attachment = None
    display = identity['output'] != 'export'
    for index, frame in enumerate(raw):
        require(frame['tick'] == index and frame['observed_ns'] >= frame['return_ns'] >= frame['begin_ns'],
                f'native frame {index}: reversed identity or clock')
        delta_cpu = frame['cpu_composites'] - cpu
        delta_draws = frame['gpu_draws'] - draws
        cpu, draws = frame['cpu_composites'], frame['gpu_draws']
        trace = traces[index] if traces else {}
        compositions = trace.get('draws', delta_draws)
        presented = frame['presents']
        presented_gpu = 0 if frame['cpu_window'] else presented
        forced = mode not in ('cpu', 'auto')
        fallback = bool(forced and (frame['cpu_window'] or (mode != 'presentation' and
                                                            (delta_cpu or not compositions))))
        if forced:
            require(presented == int(display), f'native frame {index}: missed native presentation')
        if mode == 'presentation':
            require(delta_cpu == 1 and not compositions, 'native CPU presentation control composed on GPU')
        # Native presentation records one distinct shader draw and fences the
        # presentation read. The driver drains slots and uploads before return.
        completed = int(presented_gpu == 1 and frame['fences'] > 0)
        if presented_gpu:
            attached = frame['device_epoch'], frame['output_identity']
            require(all(attached) and (attachment is None or attached == attachment),
                    f'native frame {index}: attachment identity changed')
            attachment = attached
            require(completed, f'native frame {index}: no completion submission')
        release = frame['release_to_completion_ns'] if display else None
        frames.append({
            'index': index, 'warmup': frame['kind'] == 'warmup', 'clock_disjoint': False,
            'cpu_ns': frame['cpu_ns'], 'service_ns': frame['work_ns'], 'completion_ns': frame['completion_ns'],
            'release_to_completion_ns': release,
            'miss': release * identity['fps'] > 1_000_000_000 if display else None,
            'elapsed_ns': frame['elapsed_ns'], 'draws': compositions + presented_gpu,
            'compositions': compositions, 'preview_calls': int(display), 'completed_gpu': completed,
            'gpu_presents': presented_gpu, 'sdl_present_receipts': presented if forced else None,
            'fallback': int(fallback), 'upload_bytes': frame['upload_bytes'] + (trace.get('uploadBytes') or 0),
            'download_bytes': frame['download_bytes'] + (trace.get('downloadBytes') or 0),
            'host_bytes': frame['rss_bytes'], 'device_bytes': frame['device_bytes'],
            'written': frame['written'], 'native_reasons': frame['fallback_reasons'], 'picture': trace,
            'cpu_filter_calls': frame['cpu_filter_calls'], 'cpu_window': frame['cpu_window'],
            'native_submissions': frame['submitted'], 'native_fences': frame['fences'],
            'upload_calls': frame['upload_calls'], 'upload_cache_hits': frame['upload_cache_hits'],
            'validation_pixels': bool(frame['hashes']),
        })
    return {
        **identity, 'status': 'measured', 'selected': observed_route(mode, frames[warmup:]),
        'mode': mode, 'frames': frames,
        'reason': meta['discovery_reason'] if mode == 'auto' else meta['policy_reason'],
        'recovery': None, 'memory_stable': None, 'noisy': None,
        'memory_basis': 'process RSS and device payload bytes',
        'observation': {
            'assets': meta['assets'], 'fixture_argument_sha256': fixture_digest,
            'probe': meta['device'], 'discovery_reason': meta['discovery_reason'],
            'policy_reason': meta['policy_reason'], 'attachment': attachment,
        },
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--driver', required=True, type=Path)
    parser.add_argument('--plugin', required=True)
    parser.add_argument('--output', required=True, type=Path)
    parser.add_argument('--commit', required=True)
    parser.add_argument('--samples', type=int, default=8)
    parser.add_argument('--warmup', type=int, default=3)
    parser.add_argument('--repeats', type=int, default=2)
    parser.add_argument('--smoke', action='store_true')
    args = parser.parse_args()
    require(re.fullmatch(r'[0-9a-f]{40}', args.commit), 'full candidate commit required')
    require(0 < args.samples <= 10000 and 0 < args.warmup <= 10000 and 0 < args.repeats <= 10,
            'sample counts outside diagnostic bounds')
    driver = args.driver.resolve(strict=True)
    plugin = args.plugin if args.plugin == 'builtin' else str(Path(args.plugin).resolve(strict=True))
    out = args.output.resolve()
    out.mkdir(parents=True)
    env = dict(os.environ)
    env.pop('MESA_SHADER_CACHE_DISABLE', None)
    env.pop('FREEJ_GPU_DISABLE_FUSION', None)
    icd = Path(env['FREEJ_GPU_TEST_ICD']).resolve(strict=True)
    env.update(SDL_VIDEODRIVER='x11', VK_DRIVER_FILES=str(icd), VK_ICD_FILENAMES=str(icd),
               MESA_SHADER_CACHE_MAX_SIZE='32M')
    cache = driver.parent.parent / 'CMakeCache.txt'
    require('FREEJ_GPU_EFFECTS:STRING=ON' in cache.read_text(), 'effects-enabled dynamic GPU build required')
    libraries = subprocess.check_output(['ldd', str(driver)], env=env, text=True)
    (out / 'libraries.txt').write_text(libraries)
    require('not found' not in libraries, 'native runtime has unresolved shared libraries')
    dependency_files = {}
    for line in libraries.splitlines():
        if '=>' not in line:
            continue
        name, file = line.split('=>', 1)
        if any(part in name for part in ('libSDL3', 'libfreej', 'libmozjs', 'liblunasvg', 'libavcodec')):
            dependency_files[name.strip()] = sha(Path(file.strip().split()[0]))
    require(any('libSDL3' in key for key in dependency_files), 'missing SDL3 runtime identity')
    artifact = sha(driver)
    shader_paths = subprocess.check_output(['git', 'ls-files', 'src/gpu/shaders'], cwd=REPO, text=True).splitlines()
    shaders = hashlib.sha256(json.dumps({path: sha(REPO / path) for path in shader_paths},
                                       sort_keys=True).encode()).hexdigest()
    provider = {
        'plugin': artifact if plugin == 'builtin' else sha(Path(plugin)),
        'libraries': dependency_files, 'icd': sha(icd), 'build_cache': sha(cache),
    }
    matrix = {'schema': 2, 'platform': platform.platform(), 'physical': False,
              'runtime': provider, 'trials': args.repeats, 'groups': []}
    checks = []
    picture = out / 'picture-workload.js'
    picture.write_text((REPO / 'scripts/javascript/lib/picture.js').read_text() + '\n' +
                       (HERE / 'matrix-picture.js').read_text())

    def invoke(label, mode, workload, width, height, output, fps, validate):
        stem = out / label
        jsonl, log = stem.with_suffix('.jsonl'), stem.with_suffix('.log')
        fixture = HERE / 'matrix.svg' if workload == 'svg' else picture
        scene = 'mixed' if workload == 'barrier' else workload
        native_mode = {'cpu': 'off', 'gpu': 'vulkan'}.get(mode, mode)
        command = [str(driver), str(jsonl), native_mode, scene, str(width), str(height),
                   str(0 if validate else args.warmup), str(4 if validate else args.samples),
                   'validate' if validate else 'complete', plugin, str(fps), output, str(fixture)]
        started = datetime.now(timezone.utc).isoformat()
        with log.open('wb') as handle:
            status = subprocess.run(command, env=env, stdout=handle, stderr=subprocess.STDOUT,
                                    timeout=600).returncode
        checks.append({
            'command': command, 'cwd': os.getcwd(), 'exit': status, 'startedAt': started,
            'observedAt': datetime.now(timezone.utc).isoformat(), 'jsonl': str(jsonl) if jsonl.exists() else None,
            'jsonl_sha256': sha(jsonl) if jsonl.exists() else None, 'log': str(log), 'log_sha256': sha(log),
        })
        write_json(out / 'checks.json', checks)
        if status in (77, 78):
            return {'unsupported': log.read_text().splitlines()[-1]}
        require(status == 0, f'{label} failed; see {log}')
        rows = [json.loads(line) for line in jsonl.read_text().splitlines()]
        trace = [json.loads(line.split('MATRIX_PICTURE:', 1)[1]) for line in log.read_text().splitlines()
                 if 'MATRIX_PICTURE:' in line]
        if workload in ('single', 'procedural') and mode != 'presentation':
            require(len(trace) == len(rows) - 1, f'{label}: Picture trace absent')
        return {'rows': rows, 'trace': trace, 'source': sha(fixture)}

    workloads = [('procedural', 320, 192)] if args.smoke else [
        *[(workload, 320, 192) for workload in ('single', 'moving', 'svg', 'procedural', 'barrier', 'writer')],
        *[(workload, width, height) for width, height in ((1920, 1080), (3840, 2160))
          for workload in ('single', 'moving', 'procedural')],
    ]
    matrix['cohort_count'] = 1 if args.smoke else sum(6 if width == 320 else 2 for _, width, _ in workloads)
    with tempfile.TemporaryDirectory(prefix='mesa-', dir=out) as mesa, x11(out, env, screen='4000x2300x24') as display:
        env.update(DISPLAY=display, MESA_SHADER_CACHE_DIR=mesa)
        for workload, width, height in workloads:
            outputs = [('preview', 60)] if args.smoke else [('preview', 30), ('preview', 60)]
            if width == 320 and not args.smoke:
                outputs += [(output, fps) for output in ('export', 'combined') for fps in (30, 60)]
            for output, fps in outputs:
                cohort = f'{workload}-{width}x{height}-{output}-{fps}'
                validated = {mode: invoke(f'{cohort}-{mode}-validation', mode, workload, width,
                                          height, output, fps, True) for mode in MODES}
                oracle = [f['hashes'] for f in validated['cpu']['rows'][1:]]
                require(len(oracle) == 4 and all(len(hashes) == 1 for hashes in oracle), f'{cohort}: missing oracle')
                if workload == 'single':
                    expected = hashlib.sha256(bytes((21, 33, 60, 255)) * width * height).hexdigest()
                    require(oracle == [[expected]] * 4, 'shared native control is not exact logical RGBA')
                device = {}
                for mode, trial in validated.items():
                    if 'unsupported' in trial:
                        continue
                    if [f['hashes'] for f in trial['rows'][1:]] != oracle:
                        raise ComparisonError(f'{cohort}/{mode}: pixel divergence; see validation captures')
                    observation = trial['rows'][0].get('device')
                    if observation and mode != 'auto':
                        require(observation['adapter'] == 'software', 'native diagnostic requires a software adapter')
                        require(not device or observation == device, 'native adapters disagreed within cohort')
                        device = observation
                identity = {
                    'backend': 'vulkan', 'runtime': platform.platform(), 'commit': args.commit,
                    'artifact': artifact, 'assets': logical_assets(
                        workload, validated['cpu']['rows'][0]['assets'], validated['cpu']['source']),
                    'shaders': shaders, 'provider': provider, 'workload': workload, 'width': width, 'height': height,
                    'quality': 'exact-rgba8', 'output': output, 'fps': fps, 'warmup': args.warmup,
                    'measured': args.samples, 'physical': False, 'power': None, 'scanout_ns': None, 'refresh_hz': None,
                }
                for repeat in range(args.repeats):
                    order = list(MODES if repeat % 2 == 0 else MODES[::-1])
                    collected = {}
                    for mode in order:
                        if 'unsupported' in validated[mode]:
                            collected[mode] = {**identity, 'mode': mode, 'status': 'unsupported',
                                               'reason': validated[mode]['unsupported'],
                                               'observation': {'assets': None, 'probe': None}}
                            continue
                        label = f'{cohort}-{mode}-r{repeat + 1}'
                        run = invoke(label, mode, workload, width, height, output, fps, False)
                        require('rows' in run, f'{label}: capability changed after validation')
                        require(run['rows'][0]['assets'] == validated[mode]['rows'][0]['assets'] and
                                run['rows'][0]['device'] == validated[mode]['rows'][0]['device'],
                                f'{label}: capture/measurement identity changed')
                        observed_assets = logical_assets(workload, run['rows'][0]['assets'], run['source'])
                        require(observed_assets == identity['assets'], f'{label}: logical inputs differ')
                        collected[mode] = {**receipt(run['rows'], run['trace'], identity, mode, run['source']),
                                           'pixels': True,
                                           'validation': [f['hashes'] for f in validated[mode]['rows'][1:]]}
                        summarize(collected[mode])
                    matrix['groups'].append({'trial': repeat, 'order': order, 'reference': collected['cpu'],
                                             'candidates': [collected[mode] for mode in MODES[1:]]})
                write_json(out / 'runs.json', matrix)
                print('PASS matrix cohort ' + cohort, flush=True)
    write_json(out / 'report.json', analyze(matrix))


if __name__ == '__main__':
    main()
