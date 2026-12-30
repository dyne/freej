"""Analyze paired FreeJ renderer receipts offline. No runtime policy is modified."""
import argparse
from collections import defaultdict
from fractions import Fraction
import hashlib
import json
import math
import re
from pathlib import Path
from statistics import median


class ComparisonError(ValueError):
    """A receipt fails its declared coverage or cannot be paired."""


MATCHED = ('backend', 'runtime', 'commit', 'artifact', 'assets', 'shaders', 'provider',
           'workload', 'width', 'height', 'quality', 'output', 'fps', 'warmup', 'measured')
PHYSICAL_MATCHED = MATCHED + ('adapter', 'device', 'driver', 'physical', 'power', 'refresh_hz')
COHORT = ('backend', 'workload', 'width', 'height', 'output', 'fps')
MODES = ('cpu', 'presentation', 'gpu', 'unfused', 'fused', 'auto')
VALIDATION_FRAMES = 4
TIMING = ('cpu_ns', 'service_ns', 'completion_ns', 'release_to_completion_ns')
COUNTS = ('draws', 'compositions', 'preview_calls', 'gpu_presents', 'completed_gpu', 'fallback',
          'upload_bytes', 'download_bytes', 'written')
MEMORY = ('host_bytes', 'device_bytes')
GPU_ROUTES = {'gpu', 'fused', 'unfused'}
ROUTES = GPU_ROUTES | {'cpu', 'presentation', 'fallback'}


def require(condition, reason):
    if not condition:
        raise ComparisonError(reason)


def percentile(values, p):
    rank = (len(values) * p + 99) // 100
    return sorted(values)[rank - 1]


def unsigned(value):
    return type(value) is int and value >= 0


def valid_identity(run):
    return (run.get('backend') in {'webgl2', 'vulkan'} and
            all(unsigned(run.get(field)) and run[field] > 0 for field in ('width', 'height')) and
            run.get('quality') == 'exact-rgba8')


def observed_route(mode, frames):
    require(mode in MODES and bool(frames), 'invalid requested mode or empty sample set')
    if any(f['fallback'] for f in frames):
        return 'fallback'
    if all(f['compositions'] for f in frames):
        return mode if mode in {'fused', 'unfused'} else 'gpu'
    if all(f['draws'] for f in frames):
        return 'presentation'
    return 'cpu'


def digest_string(value):
    return isinstance(value, str) and re.fullmatch(r'[0-9a-f]{64}', value) is not None


def validation(run):
    hashes = run.get('validation')
    require(run.get('pixels') is True and isinstance(hashes, list) and len(hashes) == VALIDATION_FRAMES,
            'missing or failed pixel validation')
    output = run['output']
    for index, frame in enumerate(hashes):
        if run['backend'] == 'vulkan':
            require(isinstance(frame, list) and len(frame) == 1, 'invalid native validation output')
            pixels = frame
        else:
            require(isinstance(frame, dict) and frame.get('index') == index and
                    frame.get('seconds') == index / run['fps'], 'invalid browser validation tick')
            pixels = []
            for key, present in (('visual', output != 'export'), ('logical', output != 'preview')):
                if present:
                    pixels.append(frame.get(key))
                else:
                    require(key in frame and frame[key] is None, 'unexpected browser validation output')
        require(all(digest_string(pixel) for pixel in pixels), 'invalid validation digest')
    return hashes


def summarize(run):
    require(run.get('status') == 'measured' and valid_identity(run), 'missing measured run or invalid identity')
    warmup, measured = run['warmup'], run['measured']
    frames = run['frames']
    require(unsigned(warmup) and unsigned(measured) and measured > 0 and
            len(frames) == warmup + measured, 'missing or excess samples')
    require(run['output'] in {'preview', 'export', 'combined'}, 'unknown output')
    route = run['selected']
    require(route in ROUTES, 'unknown observed route')
    display = run['output'] != 'export'
    writer = run['output'] != 'preview'
    paced = run['output'] != 'export'
    require(run['fps'] in {30, 60}, 'unknown scene tick rate')
    elapsed = -1
    for index, frame in enumerate(frames):
        require(frame['index'] == index and frame['warmup'] is (index < warmup),
                f'sample {index}: warmup or sequence mismatch')
        require(frame['clock_disjoint'] is False, f'sample {index}: disjoint or unknown clock')
        require(all(unsigned(frame[field]) for field in COUNTS), f'sample {index}: invalid counters')
        require(all(frame[field] is None or unsigned(frame[field]) for field in TIMING + MEMORY),
                f'sample {index}: invalid timing or memory')
        require(unsigned(frame['service_ns']) and unsigned(frame['completion_ns']) and
                frame['completion_ns'] >= frame['service_ns'], f'sample {index}: missing completion')
        require(unsigned(frame['elapsed_ns']) and frame['elapsed_ns'] >= frame['completion_ns'] and
                (index == warmup or frame['elapsed_ns'] >= elapsed),
                f'sample {index}: invalid elapsed clock')
        elapsed = frame['elapsed_ns']
        if paced:
            release = frame['release_to_completion_ns']
            require(unsigned(release) and release >= frame['completion_ns'] and
                    frame['miss'] is (release * run['fps'] > 1_000_000_000),
                    f'sample {index}: invalid release time or deadline')
        else:
            require(frame['release_to_completion_ns'] is None and frame['miss'] is None,
                    f'sample {index}: uncapped run has a deadline')
        require(frame['preview_calls'] == int(display) and frame['written'] == int(writer),
                f'sample {index}: missing or duplicate output')
        require(not frame.get('validation_pixels'), f'sample {index}: validation entered timing')
        require(frame['draws'] >= frame['compositions'] + frame['gpu_presents'] and
                frame['gpu_presents'] <= frame['preview_calls'] and
                (frame['completed_gpu'] == frame['gpu_presents'] or
                 (frame['fallback'] and frame['gpu_presents'] <= frame['completed_gpu'] <= 1)),
                f'sample {index}: inconsistent GPU draws, presentation or completion')
        if index < warmup:
            continue
        if route in GPU_ROUTES:
            require(frame['compositions'] and frame['completed_gpu'] == 1 and not frame['fallback'],
                    f'sample {index}: missing actual GPU work or hidden fallback')
        elif route == 'presentation':
            require(display and frame['draws'] and not frame['compositions'] and
                    frame['completed_gpu'] == 1 and not frame['fallback'],
                    f'sample {index}: presentation route not proven')
        elif route == 'cpu':
            require(not any(frame[key] for key in ('draws', 'compositions', 'gpu_presents', 'completed_gpu', 'fallback')),
                    f'sample {index}: CPU route inconsistent')
    frames = frames[warmup:]
    require(observed_route(run['mode'], frames) == route, 'route disagrees with observed work')
    if run['mode'] in {'cpu', 'auto'}:
        require(route == 'cpu', 'CPU/default control used another route')
    if run['mode'] == 'presentation':
        require(route in {'presentation', 'fallback'} or (route == 'cpu' and not display),
                'presentation-only control used another route')
    if run['mode'] in GPU_ROUTES and route == 'cpu':
        require(not display and run.get('reason') == 'writer-only-cpu',
                'forced GPU request lacks an observed route or explicit CPU export reason')
    duration = frames[-1]['elapsed_ns']
    if not duration:
        rate = None
    else:
        rate = measured * 1_000_000_000 / duration
    return {
        'status': 'measured', 'selected': route, 'warmup': warmup, 'samples': measured,
        'observation': run.get('observation'),
        'timing': {
            field: {f'p{p}': percentile([f[field] for f in frames], p) for p in (50, 95, 99)}
            if all(f[field] is not None for f in frames) else None for field in TIMING
        },
        'memory': {
            field: {'start': frames[0][field], 'end': frames[-1][field],
                    'peak': max(f[field] for f in frames)}
            if all(f[field] is not None for f in frames) else None for field in MEMORY
        },
        'counts': {field: sum(f[field] for f in frames) for field in COUNTS},
        'display_download_bytes': sum(f['download_bytes'] for f in frames) if not writer else None,
        'misses': sum(f['miss'] for f in frames) if paced else None,
        'frames_per_second': rate, 'process_cpu_ns': run.get('process_cpu_ns'),
        'pixels': run.get('pixels'), 'qualification': 'diagnostic-only',
        'confidence': {'scope': 'local diagnostic', 'hardware': 'unverified', 'noise': run.get('noisy')},
        'reason': run.get('reason'),
        'fallback_reasons': sorted({
            reason for f in frames if f['fallback']
            for reason in (*f.get('native_reasons', ()), f.get('recovery_code')) if reason
        }),
        'memory_basis': run.get('memory_basis'),

    }


def compare(reference, candidate):
    for key in MATCHED:
        require(key in reference and key in candidate and reference[key] == candidate[key],
                f'unmatched {key}')
    require(reference.get('selected') == 'cpu', 'comparison requires a CPU reference')
    return {'reference': summarize(reference), 'candidate': summarize(candidate)}


def qualify(moving, single):
    """Evaluate offline evidence only. Both cohorts need three complete alternating pairs."""
    try:
        return qualify_pairs(moving, single)
    except (ComparisonError, KeyError, TypeError, IndexError, OverflowError):
        return 'qualification-incomplete'


def qualify_pairs(moving, single):
    require(len(moving) >= 3 and len(moving) == len(single), 'missing matched repetitions')
    require(len(moving[0]) == 2 and len(single[0]) == 2, 'missing initial pair')
    pair_ids = set()
    candidate_mode = moving[0][1]['mode']
    require(candidate_mode in GPU_ROUTES, 'qualification requires a fixed forced GPU route')
    for cohort, workload in ((moving, 'moving'), (single, 'single')):
        baseline = cohort[0][0]
        for trial, pair in enumerate(cohort):
            require(len(pair) == 2, 'expected exactly one CPU and GPU invocation per pair')
            cpu, gpu = pair
            pair_id = cpu.get('pair_id')
            require(isinstance(pair_id, str) and pair_id.strip() and pair_id not in pair_ids,
                    'missing or duplicate pair identity')
            pair_ids.add(pair_id)
            order = ['cpu', candidate_mode] if trial % 2 == 0 else [candidate_mode, 'cpu']
            for run, mode in ((cpu, 'cpu'), (gpu, candidate_mode)):
                if run.get('adapter') == 'software':
                    return 'software-rejected'
                if run.get('adapter') != 'hardware':
                    return 'adapter-unknown'
                if run.get('physical') is not True:
                    return 'qualification-hardware-evidence'
                require(run['mode'] == mode and run['selected'] == mode and
                        run['trial'] == trial and run['order'] == order and run['pair_id'] == pair_id,
                        'inconsistent observed route or unbalanced pair order')
                require(valid_identity(run) and run['workload'] == workload and
                        all(run[key] == baseline[key] for key in PHYSICAL_MATCHED),
                        'invalid or unmatched measurement identity')
                require(all(run[key] and run[key] != 'unknown' for key in (
                    'device', 'driver', 'runtime', 'commit', 'artifact', 'assets', 'shaders', 'provider', 'power',
                )) and type(run['refresh_hz']) in (int, float) and math.isfinite(run['refresh_hz']) and
                        run['refresh_hz'] > 0,
                        'missing physical measurement identity')
                require(run['warmup'] >= 60 and run['measured'] >= 600 and run['output'] == 'preview',
                        'insufficient paced preview sampling')
                for key, expected, reason in [
                    ('noisy', False, 'qualification-noisy'), ('pixels', True, 'qualification-pixels'),
                    ('recovery', True, 'qualification-recovery'),
                    ('memory_stable', True, 'qualification-memory'),
                ]:
                    if run.get(key) is not expected:
                        return reason
                require(all(all(unsigned(frame.get(key)) for key in ('cpu_ns', *MEMORY)) and
                            frame['host_bytes'] > 0 and (mode == 'cpu' or frame['device_bytes'] > 0)
                            for frame in run['frames']), 'missing or invalid CPU or memory sample')
            require(validation(cpu) == validation(gpu) == validation(baseline),
                    'mismatched qualification pixels')
    require(all(moving[0][0][key] == single[0][0][key] for key in PHYSICAL_MATCHED
                if key not in ('workload', 'assets')), 'different control cohort')
    workload = [compare(a, b) for a, b in moving]
    control = [compare(a, b) for a, b in single]
    if any(pair[side]['display_download_bytes'] for pair in workload + control
           for side in ('candidate', 'reference')):
        return 'qualification-downloads'
    if any(pair['candidate']['misses'] > pair['reference']['misses'] for pair in workload + control):
        return 'qualification-deadlines'

    def metric(cohort, side, field, quantile):
        values = [pair[side]['timing'][field] for pair in cohort]
        return median([Fraction(value[quantile]) for value in values]) if all(values) else None

    metrics = [
        metric(cohort, side, field, quantile)
        for cohort, field, quantile in (
            (workload, 'cpu_ns', 'p50'), (workload, 'completion_ns', 'p95'),
            (control, 'completion_ns', 'p95'),
        ) for side in ('reference', 'candidate')
    ]
    return benefit_verdict(*metrics)


def benefit_verdict(ref_cpu, gpu_cpu, ref_p95, gpu_p95, ref_single, gpu_single):
    if not all((ref_cpu, gpu_cpu, ref_p95, gpu_p95, ref_single, gpu_single)):
        return 'qualification-incomplete'
    if gpu_single * 100 > ref_single * 105:
        return 'qualification-control-regression'
    if not meets_benefit_threshold(ref_cpu, gpu_cpu, ref_p95, gpu_p95):
        return 'qualification-no-benefit'
    return 'qualified-benefit'


def meets_benefit_threshold(ref_cpu, gpu_cpu, ref_p95, gpu_p95):
    return gpu_cpu * 100 <= ref_cpu * 85 or gpu_p95 * 100 <= ref_p95 * 90


def analyze(matrix):
    try:
        return analyze_matrix(matrix)
    except (KeyError, TypeError, IndexError) as error:
        raise ComparisonError(f'incomplete diagnostic receipt: {error}') from error


def analyze_matrix(matrix):
    reports = []
    repetitions = defaultdict(list)
    coverage = {}
    trial_count = matrix.get('trials')
    cohort_count = matrix.get('cohort_count')
    require(matrix.get('schema') == 2 and matrix.get('groups') and
            unsigned(trial_count) and trial_count > 0 and unsigned(cohort_count) and cohort_count > 0,
            'unrecognized or empty matrix')
    for group in matrix['groups']:
        baseline = group['reference']
        candidates = group['candidates']
        require(tuple(row['mode'] for row in [baseline, *candidates]) == MODES,
                'missing, duplicated or misordered diagnostic mode')
        require(valid_identity(baseline) and baseline['selected'] == 'cpu', 'invalid CPU baseline')
        key = tuple(baseline[field] for field in COHORT)
        identity = {field: baseline[field] for field in MATCHED}
        trial = group['trial']
        require(unsigned(trial) and trial < trial_count and
                group['order'] == list(MODES if trial % 2 == 0 else MODES[::-1]),
                'invalid or unbalanced trial order')
        pixels = validation(baseline)
        if baseline['workload'] == 'single':
            expected = hashlib.sha256(bytes((21, 33, 60, 255)) *
                                      baseline['width'] * baseline['height']).hexdigest()
            require(all(pixel == expected for frame in pixels
                        for pixel in (frame if isinstance(frame, list) else
                                      [frame[key] for key in ('visual', 'logical') if frame[key] is not None])),
                    'shared solid control diverged')
        if key not in coverage:
            coverage[key] = (identity, pixels, [])
        original, original_pixels, trials = coverage[key]
        require(identity == original and pixels == original_pixels and trial == len(trials),
                'duplicate, misordered or inconsistent cohort trial')
        trials.append(trial)
        runs = [{'mode': baseline['mode'], **summarize(baseline)}]
        for row in [baseline, *candidates]:
            observation = row.get('observation')
            require(isinstance(observation, dict) and 'probe' in observation, 'missing route provenance')
            require(row.get('physical') is False and all(row[field] == identity[field] for field in MATCHED),
                    'unmatched diagnostic identity')
            if baseline['backend'] == 'webgl2':
                require(observation.get('assets') == identity['assets'] and
                        digest_string(observation.get('worker_sha256')), 'browser input or worker receipt differs')
            elif row['status'] == 'measured':
                actual_assets = observation.get('assets')
                fixture = observation.get('fixture_argument_sha256')
                require(isinstance(actual_assets, list) and actual_assets and all(map(digest_string, actual_assets)) and
                        digest_string(fixture), 'missing native input receipt')
                if baseline['workload'] == 'single':
                    require(identity['assets'] == {'solid_rgba8': '15213cff'} and
                            fixture == baseline['observation']['fixture_argument_sha256'],
                            'unmatched shared solid declaration')
                else:
                    require(identity['assets'] == {'native': actual_assets, 'fixture_argument_sha256': fixture},
                            'native receipt differs from the matched workload')
            if any(frame['gpu_presents'] for frame in row.get('frames', ())):
                require(bool(observation['probe']), 'presented GPU work has no route probe')
                if baseline['backend'] == 'vulkan':
                    require(bool(observation.get('attachment')), 'missing SDL GPU attachment')
            if row is baseline:
                continue
            if row['status'] == 'unsupported':
                require(row['reason'] and not any(field in row for field in
                        ('frames', 'validation', 'pixels', 'selected')), 'unsupported row contains measured results')
                runs.append({'mode': row['mode'], 'status': 'unsupported', 'reason': row['reason'],
                             'observation': observation})
                continue
            require(validation(row) == pixels, 'diagnostic pixels differ from CPU')
            if baseline['backend'] == 'vulkan' and not (baseline['workload'] == 'single' and
                                                        row['mode'] == 'presentation'):
                require(observation['assets'] == baseline['observation']['assets'],
                        'native input receipts differ outside the shared solid control')
            runs.append({'mode': row['mode'], **compare(baseline, row)['candidate']})
        reports.append({'identity': identity, 'trial': trial, 'order': group['order'], 'runs': runs})
        repetitions[json.dumps(identity, sort_keys=True)].append(runs)
    require(len(coverage) == cohort_count and all(len(trials) == trial_count for _, _, trials in coverage.values()),
            'incomplete cohort or trial inventory')
    summaries = []
    for identity, cohorts in repetitions.items():
        by_mode = defaultdict(list)
        for runs in cohorts:
            for run in runs:
                by_mode[run['mode']].append(run)
        repeating = {}
        for mode, runs in by_mode.items():
            measured = [run for run in runs if 'timing' in run]
            if not measured:
                continue
            timing = {}
            for field in TIMING:
                quantiles = [run['timing'][field] for run in measured]
                timing[field] = {
                    p: {'median': median(q[p] for q in quantiles),
                        'min': min(q[p] for q in quantiles), 'max': max(q[p] for q in quantiles)}
                    for p in ('p50', 'p95', 'p99')
                } if all(quantiles) else None
            repeating[mode] = {'observed_routes': sorted({run['selected'] for run in measured}),
                               'executed_trials': len(measured), 'timing': timing}
        summaries.append({'identity': json.loads(identity), 'modes': repeating})
    return {'schema': 2, 'qualification': 'diagnostic-only', 'groups': reports, 'repetitions': summaries}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('input', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    with args.input.open() as handle:
        matrix = json.load(handle)
    report = analyze(matrix)
    with args.output.open('x') as handle:
        json.dump(report, handle, indent=2)
        handle.write('\n')


if __name__ == '__main__':
    main()
