#!/usr/bin/env python3
"""Reproduce the headless physical browser qualification decision table."""

import argparse
from collections import Counter
import gzip
import hashlib
import json
from pathlib import Path
import re
import runpy
from statistics import median

from matrix import ComparisonError, MODES, benefit_verdict, meets_benefit_threshold, percentile, require, unsigned


RECEIPTS = runpy.run_path(str(Path(__file__).with_name('browser-trial-receipts.py')))
COHORTS = RECEIPTS['COHORTS']
validate = RECEIPTS['validate_cohort']
FAULTS = ('before-upload', 'between-passes', 'before-publication', 'draw-error', 'fence-timeout')
DEVICE_CLASSES = {(0x8086, 0x9a49): 'Intel Iris Xe'}


def blockers(row):
    result = set(row['blockers'])
    coverage = row['coverage']
    if coverage['fallbacks']:
        result.add('measured-fallback')
    if coverage['preview_download_bytes']:
        result.add('display-download')
    if coverage['extra_misses']:
        result.add('additional-deadline-miss')
    if coverage['observer_overlap']:
        result.add('observer-overlap')
    return result


def decide(row, moving, single):
    if not row['measured']:
        return {'eligible': False, 'reasons': row['blockers'] or ['missing-receipt']}
    reasons = blockers(row)
    cpu = row.get('cpu_p50_ns') or ()
    completion = row.get('completion_p95_ns') or ()
    if len(cpu) != 2 or len(completion) != 2 or any(not unsigned(value) or value == 0 for value in (*cpu, *completion)):
        reasons.add('workload-measurement-incomplete')
    else:
        if not meets_benefit_threshold(*cpu, *completion):
            reasons.add('workload-no-benefit')
        if row['workload'] == 'single' and completion[1] * 100 > completion[0] * 105:
            reasons.add('qualification-control-regression')
    if not moving or not moving['measured'] or moving['scope'] != row['scope']:
        reasons.add('missing-moving-control')
        moving = None
    if not single or not single['measured'] or single['scope'] != row['scope']:
        reasons.add('missing-single-control')
        single = None
    if moving and single:
        if blockers(moving) or blockers(single):
            reasons.add('matched-control-ineligible')
        ref_single, gpu_single = single['completion_p95_ns']
        if ref_single and gpu_single and gpu_single * 100 > ref_single * 105:
            reasons.add('qualification-control-regression')
        threshold = benefit_verdict(*moving['cpu_p50_ns'], *moving['completion_p95_ns'], ref_single, gpu_single)
        if threshold != 'qualified-benefit':
            reasons.add(threshold)
    return {'eligible': not reasons, 'reasons': sorted(reasons)}


def checked_json(receipt):
    path = Path(receipt['path'])
    contents = path.read_bytes()
    require(len(contents) == receipt['bytes'] and hashlib.sha256(contents).hexdigest() == receipt['sha256'],
            'receipt bytes differ from inventory')
    data = gzip.decompress(contents) if path.suffix == '.gz' else contents
    return json.loads(data)


def identity(matrix):
    adapter = matrix['adapter']
    product = matrix['runtime']['browser']['product']
    require(re.fullmatch(r'(?:Edg|Chrome)/\d+(?:\.\d+){3}', product), 'unknown browser build')
    return {'backend': 'webgl2', 'api': 'ANGLE D3D11', 'browser_build': product,
            'driver_version': adapter['driver_version'],
            'device_class': DEVICE_CLASSES.get((adapter['vendor_id'], adapter['device_id']))}


def confirmed_recovery(recovery, matrix):
    if (recovery.get('purpose') != 'physical-identity-and-correctness' or
            recovery.get('package') != matrix['package'] or recovery.get('runtime') != matrix['runtime'] or
            recovery.get('commit') != matrix['groups'][0]['reference']['commit']):
        return False
    lanes = recovery.get('lanes', [])
    receipt = recovery.get('recovery', {})
    frames = receipt.get('frames', [])
    if (not lanes or any(lane['adapter'] != matrix['adapter'] for lane in lanes) or
            not receipt.get('supported') or tuple(frame['fault'] for frame in frames) != FAULTS):
        return False
    return all(frame['recovered']['counts']['fallbacks'] == 1 and
               frame['recovered']['counts']['scene_calls'] == 1 and
               frame['restored']['counts']['fallbacks'] == 0 and
               frame['restored']['counts']['draw_passes'] > 0 and
               not frame['restored']['resources']['pendingFence'] and
               not frame['restored']['resources']['retiredFence'] for frame in frames)


def confirmed_recording(entry, cohort):
    if not entry.get('ffv1'):
        return False
    check = checked_json(entry['ffv1'])
    if check['receipt_sha256'] != entry['raw']['sha256'] or check['cohort'] != cohort:
        return False
    cpu, gpu = (check['modes'][key] for key in ('cpu', 'gpu'))
    return (cpu['frames'] == gpu['frames'] == 4 and len(cpu['timestamps']) == 4 and
            cpu['timestamps'] == gpu['timestamps'] and cpu['rgba_sha256'] == gpu['rgba_sha256'])


def interval(values):
    if not values or any(value is None for value in values):
        return None
    return [min(values), median(values), max(values)]


def describe_run(mode, summary, groups):
    runs = [next(run for run in group['runs'] if run['mode'] == mode) for group in summary['trials']]
    if any(run['status'] != 'measured' for run in runs):
        return {'routes': ['unsupported'], 'repetitions': sum(run['status'] == 'measured' for run in runs)}
    timings = dict(summary['timing_min_median_max'][mode])
    cpu_timings = [run['timing']['cpu_ns'] for run in runs]
    if all(cpu_timings):
        timings['cpu_ns'] = {point: interval([timing[point] for timing in cpu_timings])
                             for point in ('p50', 'p95', 'p99')}
    cpu = interval([run['process_cpu_ns'] for run in runs])
    raw_runs = [next(run for run in (group['reference'], *group['candidates']) if run['mode'] == mode) for group in groups]
    fence_waits = [[frame['fence_wait_ns'] for frame in run['frames'][run['warmup']:] if frame['completed_gpu']]
                   for run in raw_runs]
    return {
        'routes': sorted({run['selected'] for run in runs}), 'repetitions': len(runs),
        'timing_ns': timings, 'throughput_fps': interval([run['frames_per_second'] for run in runs]) if
        summary['cohort']['output'] == 'export' else None,
        'fence_poll_p95_ns': interval([percentile(wait, 95) if wait else None for wait in fence_waits]),
        'process_cpu_ns': cpu, 'process_cpu_missing_runs': sum(run['process_cpu_ns'] is None for run in runs),
        'completion_misses': [run['misses'] for run in runs],
        'counts': {key: sum(run['counts'][key] for run in runs) for key in runs[0]['counts']},
        'preview_download_bytes': sum(run['preview_download_bytes'] for run in runs),
        'recording_download_bytes': sum(run['recording_download_bytes'] for run in runs),
        'memory_peak_bytes': {key: interval([run['memory'][key]['peak'] for run in runs])
                              for key in ('host_bytes', 'device_bytes')},
    }


def measured_row(entry, worker, recovery, observed):
    raw, host = (checked_json(entry[name]) for name in ('raw', 'host'))
    summary = validate(raw, host, worker)
    index = entry['index']
    require(index == host['cohort'], 'cohort receipt index differs from inventory')
    cohort = summary['cohort']
    display = summary['display']
    provenance = identity(raw)
    if cohort['workload'] == 'single':
        expected = hashlib.sha256(bytes((21, 33, 60, 255)) * cohort['width'] * cohort['height']).hexdigest()
        require(all(pixel == expected for frame in raw['groups'][0]['reference']['validation']
                    for pixel in (frame['visual'], frame['logical']) if pixel is not None),
                'solid reference differs from independent pixel oracle')
    modes = {mode: describe_run(mode, summary, raw['groups']) for mode in ('cpu', 'gpu')}
    blockers_found = []
    if display['refresh_hz'] is None:
        blockers_found.append('unknown-physical-refresh')
    if not provenance['device_class']:
        blockers_found.append('unknown-device-class')
    if not confirmed_recovery(recovery, raw):
        blockers_found.append('missing-matched-recovery')
    if cohort['output'] != 'preview' and not confirmed_recording(entry, cohort):
        blockers_found.append('missing-ffv1-validation')
    if any('timing_ns' not in mode for mode in modes.values()):
        return {'measured': False, 'blockers': ['unsupported-forced-run']}
    if any('cpu_ns' not in mode['timing_ns'] for mode in modes.values()):
        blockers_found.append('missing-per-frame-cpu')
    if any(mode['process_cpu_missing_runs'] for mode in modes.values()):
        blockers_found.append('missing-process-cpu')
    if cohort['output'] == 'export':
        blockers_found.append('indexed-export-cpu-route')
    if modes['gpu']['routes'] != ['gpu'] or not modes['gpu']['counts']['completed_gpu']:
        blockers_found.append('no-gpu-composition-route')
    # Schema 3 tracks WASM/HD host payload and texture bytes. It has no RSS series.
    blockers_found.append('unverified-host-rss-stability')
    if cohort['output'] != 'export':
        spread = summary['completion_repetition_checks'].get('gpu')
        if not spread or spread['directions_disagree'] or spread['ten_percent_target_disagrees']:
            blockers_found.append('p95-repetition-disagreement')
    scope = (
        tuple(provenance.values()), raw['package']['manifest_sha256'], raw['runtime']['executable_sha256'],
        cohort['width'], cohort['height'], cohort['output'], cohort['fps'],
        raw['groups'][0]['reference']['quality'], raw['groups'][0]['reference']['commit'], host['power_start'],
    )
    gpu_runs = [next(run for run in group['runs'] if run['mode'] == 'gpu') for group in summary['trials']]
    coverage = {
        'fallbacks': sum(run['counts']['fallback'] for run in gpu_runs),
        'preview_download_bytes': sum(run['preview_download_bytes'] for run in gpu_runs),
        'extra_misses': any(gpu > cpu for cpu, gpu in zip(modes['cpu']['completion_misses'], modes['gpu']['completion_misses'])
                            if cpu is not None and gpu is not None),
        'observer_overlap': index in observed,
    }
    cpu_p50 = [modes[key]['timing_ns'].get('cpu_ns') for key in ('cpu', 'gpu')]
    return {
        'measured': True, 'workload': cohort['workload'], 'scope': scope, 'blockers': blockers_found, 'coverage': coverage,
        'cpu_p50_ns': tuple(timing['p50'][1] if timing else None for timing in cpu_p50),
        'completion_p95_ns': tuple(modes[key]['timing_ns']['completion_ns']['p95'][1] for key in ('cpu', 'gpu')),
        'identity': provenance, 'modes': modes,
        'controls': {key: sorted({run['selected'] for group in summary['trials'] for run in group['runs']
                                  if run['mode'] == key and run['status'] == 'measured'}) for key in MODES[1:] if key != 'gpu'},
        'missing_process_cpu_runs': sum(run['process_cpu_ns'] is None for group in summary['trials'] for run in group['runs']
                                        if run['status'] == 'measured'),
        'p95_direction_disagreements': sum(check['directions_disagree'] for check in summary['completion_repetition_checks'].values()),
    }


def report(dataset, worker, recovery, observed):
    receipts = {entry['index']: entry for entry in dataset['receipts']}
    require(len(receipts) == len(dataset['receipts']) and
            all(type(index) is int and 0 <= index < len(COHORTS) for index in receipts), 'invalid cohort inventory')
    records = {}
    for index in range(len(COHORTS)):
        try:
            records[index] = measured_row(receipts[index], worker, recovery, observed) if index in receipts else {
                'measured': False, 'blockers': ['missing-receipt'],
            }
        except FileNotFoundError:
            records[index] = {'measured': False, 'blockers': ['missing-receipt']}
        except (ComparisonError, ValueError, TypeError, IndexError, KeyError, EOFError, gzip.BadGzipFile):
            records[index] = {'measured': False, 'blockers': ['invalid-receipt']}
    matched = {(COHORTS[index]['workload'], row['scope']): row for index, row in records.items() if row['measured']}
    rows = []
    for index, cohort in enumerate(COHORTS):
        record = records[index]
        scope = record.get('scope')
        decision = decide(record, matched.get(('moving', scope)), matched.get(('single', scope)))
        row = dict(index=index, **cohort, quality='exact-rgba8', **decision)
        if record['measured']:
            ref, gpu = record['completion_p95_ns']
            row.update(**record['identity'], modes=record['modes'], control_routes=record['controls'],
                       observer_overlap=record['coverage']['observer_overlap'],
                       completion_p95_change_percent=round((gpu/ref - 1) * 100, 1) if ref else None)
        else:
            row.update(backend='webgl2', api='ANGLE D3D11', device_class=None, browser_build=None, driver_version=None)
        rows.append(row)
    return {
        'version': 1, 'measurement': 'serial headless Windows browser worker diagnostics',
        'percentiles': 'nearest rank; intervals are [minimum, median, maximum] across repetitions',
        'unavailable': ['physical display refresh and scanout', 'GPU execution timer', 'per-frame CPU time', 'host RSS and driver-private memory'],
        'excluded': [{'backend': 'vulkan', 'output': 'all', 'reason': 'GPU-enabled native Windows FreeJ runtime unavailable'}],
        'coverage': {
            'cohorts': len(rows), 'measured_cohorts': sum(row['measured'] for row in records.values()),
            'eligible_cohorts': sum(row['eligible'] for row in rows),
            'missing_process_cpu_runs': sum(row.get('missing_process_cpu_runs', 0) for row in records.values()),
            'p95_direction_disagreements': sum(row.get('p95_direction_disagreements', 0) for row in records.values()),
        },
        'decision_reasons': dict(sorted(Counter(reason for row in rows for reason in row['reasons']).items())),
        'rows': rows,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('inventory', type=Path, help='private receipt inventory with raw, host and FFV1 paths and digests')
    parser.add_argument('output', type=Path)
    parser.add_argument('--worker', required=True, type=Path)
    parser.add_argument('--recovery', required=True, type=Path)
    parser.add_argument('--observations', required=True, type=Path)
    args = parser.parse_args()
    observed = json.loads(args.observations.read_bytes())['potentially_affected_cohorts']
    require(all(type(index) is int and 0 <= index < len(COHORTS) for index in observed), 'invalid observer cohort')
    result = report(json.loads(args.inventory.read_bytes()), args.worker.read_bytes(),
                    json.loads(args.recovery.read_bytes()), set(observed))
    with args.output.open('x') as stream:
        json.dump(result, stream, indent=2)
        stream.write('\n')
    print(f'{result["coverage"]["measured_cohorts"]}/{len(COHORTS)} measured browser cohorts; '
          f'{result["coverage"]["eligible_cohorts"]} eligible')


if __name__ == '__main__':
    main()
