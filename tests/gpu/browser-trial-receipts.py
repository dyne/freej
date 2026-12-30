#!/usr/bin/env python3
"""Recheck one physical browser cohort and summarize its private raw samples."""

import argparse
from collections import defaultdict
from datetime import datetime
import gzip
import hashlib
import json
from pathlib import Path
import re
from statistics import median

from matrix import MATCHED, MODES, digest_string, require, summarize, unsigned, validation


# Order matches browserMatrixCohorts in website/live/tests/browser-matrix.mjs.
WORKLOADS = (
    *((name, 320, 192) for name in ('single', 'moving', 'svg', 'procedural', 'barrier', 'writer')),
    ('moving', 640, 480), ('single', 1280, 720), ('procedural', 1920, 1080),
)
COHORTS = [
    dict(workload=name, width=width, height=height, output=output, fps=fps)
    for name, width, height in WORKLOADS
    for output in ('preview', 'export', 'combined')
    for fps in (30, 60)
]
DEVICE_VENDORS = {
    0x8086: r'Intel(?: Corporation)?',
    0x1002: r'(?:AMD|Advanced Micro Devices(?:,? Inc\.?)?)',
    0x10de: r'NVIDIA(?: Corporation)?',
}
WORKER_VARIANTS = {
    'presentation': (
        b'const useCpu = observation && plan.passes < 2 && !plan.effectPasses && !plan.generationPasses;',
        b'const useCpu = true;',
    ),
    'unfused': (b'const plan = planComposition(graph);',
                b'const plan = planComposition(graph, { fuseColor: false });'),
}


def verify_host(cohort, host):
    index = host['cohort']
    require(unsigned(index) and index < len(COHORTS) and cohort == COHORTS[index],
            'host cohort index differs from the measured cohort definition')
    require(type(host['exit']) is int and host['exit'] == 0 and
            host['power_start'] == host['power_end'] == 'Online', 'cohort failed or power was unmatched')
    start = datetime.fromisoformat(host['started_at'].replace('Z', '+00:00'))
    end = datetime.fromisoformat(host['completed_at'].replace('Z', '+00:00'))
    require(start.tzinfo is not None and end.tzinfo is not None and end >= start,
            'host observation timestamps are missing or unordered')
    require(unsigned(host['session']) and unsigned(host['os_build']) and host['os_build'] > 0 and
            host['refresh_hz'] is None, 'inconsistent headless host metadata')


def expected_workers(worker, deployed_digest):
    require(hashlib.sha256(worker).hexdigest() == deployed_digest, 'deployed worker bytes differ from package manifest')
    expected = dict.fromkeys(MODES, deployed_digest)
    for mode, (original, replacement) in WORKER_VARIANTS.items():
        require(worker.count(original) == 1, f'{mode} expected exactly one diagnostic worker substitution')
        expected[mode] = hashlib.sha256(worker.replace(original, replacement, 1)).hexdigest()
    return expected


def verify_adapter(adapter):
    renderer = adapter['renderer']
    require(adapter['backend'] == 'angle-d3d11' and
            not re.search(r'swiftshader|warp|llvmpipe|lavapipe|software|basic render', renderer, re.I),
            'software or unknown physical adapter')
    match = re.fullmatch(r'ANGLE \(([^,]+), .*\(0x([0-9a-f]{1,8})\) Direct3D11 .*\bD3D11\)', renderer, re.I)
    vendor = DEVICE_VENDORS.get(adapter['vendor_id'])
    require(match and vendor and re.fullmatch(vendor, match[1], re.I) and
            re.fullmatch(vendor, adapter['driver_vendor'], re.I), 'physical adapter vendor differs')
    require(unsigned(adapter['device_id']) and 0 < adapter['device_id'] <= 0xffff and
            int(match[2], 16) == adapter['device_id'] and re.fullmatch(r'\d+(?:\.\d+)+', adapter['driver_version']),
            'physical adapter device or driver differs')
    return vendor


def verify_probe(probe, adapter, vendor):
    device = probe['device']
    observed_vendor = re.fullmatch(r'Google Inc\. \((.+)\)', device['vendor'])
    require(device['renderer'] == adapter['renderer'] and observed_vendor and
            re.fullmatch(vendor, observed_vendor[1], re.I), 'workload probe differs from the physical adapter')
    require(unsigned(probe['draws']) and probe['draws'] > 0 and len(probe['contexts']) == 1 and
            unsigned(probe['contexts'][0]) and probe['contexts'][0] > 0, 'workload probe lacks a draw context')


def verify_context(probe, frame):
    observed_commands = {
        'draw_contexts': frame['draws'],
        'fence_contexts': frame['submitted_fences'],
        'completion_contexts': frame['completed_gpu'],
    }
    if any(observed_commands.values()):
        require(probe and probe['draws'] > 0 and len(probe['contexts']) == 1 and
                frame['device'] == probe['device'], 'frame device differs from attachment probe')
    for key, count in observed_commands.items():
        require(frame[key] == (probe['contexts'] if count else []), 'draw or fence context differs from its probe')
    require(frame['completed_gpu'] <= frame['submitted_fences'] <= 1, 'fence issue/completion count differs')
    require(unsigned(frame['fence_wait_ns']) if frame['completed_gpu'] else frame['fence_wait_ns'] is None,
            'missing or unrelated fence wait timing')


def validate_run(row, baseline, adapter, vendor, worker_digest):
    require(row['physical'] is True and all(row[key] == baseline[key] for key in MATCHED), 'unmatched CPU/GPU run')
    observed = row['observation']
    require(observed['assets'] == row['assets'] and observed['adapter'] == adapter, 'unmatched run provenance')
    require(observed['worker_sha256'] == worker_digest, 'worker hash differs from the expected deployed or diagnostic worker')
    probe = observed['probe']
    if probe is not None:
        verify_probe(probe, adapter, vendor)
    if row['status'] == 'unsupported':
        require(row['reason'] and not any(key in row for key in ('frames', 'validation', 'pixels', 'selected')),
                'unsupported run contains measurements')
        return {'mode': row['mode'], 'status': 'unsupported', 'reason': row['reason']}
    require(validation(row) == validation(baseline), 'CPU/GPU validation pixels differ')
    require((probe is None) == (row['mode'] == 'cpu'), 'measured worker probe does not match the selected control')
    summary = summarize(row)
    require(row['coverage']['warmup'] == row['warmup'] and row['coverage']['measured'] == row['measured'] and
            row['coverage']['fallbacks'] == summary['counts']['fallback'], 'sample coverage receipt differs')
    for index, frame in enumerate(row['frames']):
        if row['output'] != 'export':
            # Each phase resets its epoch. Both recorded durations are rounded
            # to integer nanoseconds from the same monotonic completion point.
            phase_index = index if frame['warmup'] else index - row['warmup']
            fps = row['fps']
            offset = (frame['elapsed_ns'] - frame['release_to_completion_ns']) * fps
            require(abs(offset - phase_index * 1_000_000_000) <= fps,
                    f'frame {index}: release and elapsed clock differ from the declared cadence')
        require(all(unsigned(frame.get(key)) for key in ('submitted_fences', 'host_bytes', 'device_bytes')) and
                frame['host_bytes'] > 0, f'frame {index}: missing fence or memory counters')
        verify_context(probe, frame)
        if row['output'] == 'export' or row['mode'] in {'cpu', 'auto'}:
            require(not (frame['draws'] or frame['submitted_fences'] or frame['gpu_presents'] or frame['fallback']),
                    f'frame {index}: CPU control left its route')
        elif not frame['fallback']:
            require(frame['draws'] > 0 and frame['gpu_presents'] == frame['completed_gpu'] == 1,
                    f'frame {index}: missing physical GPU output')
        worker = frame['worker']
        require(worker['scene_calls'] == 1 and worker['upload_bytes'] == frame['upload_bytes'] and
                worker['download_bytes'] == frame['download_bytes'] and worker['draw_passes'] == frame['draws'],
                f'frame {index}: worker and observed counters disagree')
    summary['recording_download_bytes'] = summary['counts']['download_bytes'] if row['output'] == 'combined' else 0
    summary['preview_download_bytes'] = summary['counts']['download_bytes'] if row['output'] == 'preview' else 0
    summary['confidence'] = {'scope': 'headless physical diagnostic',
                             'hardware': 'correlated' if summary['counts']['completed_gpu'] else 'no frame completions on GPU',
                             'noise': row['noisy']}
    return {'mode': row['mode'], **summary}


def validate_cohort(matrix, host, worker):
    require(matrix.get('schema') == 3 and matrix.get('physical') is True, 'expected a physical matrix receipt')
    verify_host(matrix['cohort'], host)
    require(matrix['display'] == {'route': 'headless-worker-bitmap', 'refresh_hz': None, 'scanout_ns': None},
            'inconsistent headless display metadata')
    manifest = matrix['package']
    require(digest_string(manifest['manifest_sha256']) and digest_string(host['archive_sha256']) and
            digest_string(matrix['runtime']['executable_sha256']), 'missing archive, browser or package identity')
    groups = matrix['groups']
    require(len(groups) == 3, 'missing matched cohort repetitions')
    workers = expected_workers(worker, manifest['assets']['worker.mjs'])
    adapter = matrix['adapter']
    vendor = verify_adapter(adapter)
    summaries = []
    repeated = defaultdict(list)
    for index, group in enumerate(groups):
        baseline = group['reference']
        require(group['trial'] == index and group['order'] == list(MODES if index % 2 == 0 else MODES[::-1]),
                'incorrect trial order')
        require(all(baseline[key] == value for key, value in matrix['cohort'].items()) and
                baseline['artifact'] == manifest['assets']['freej-web.wasm'] and
                baseline['provider'] == manifest['assets']['effects.json'] and
                baseline['shaders'] == manifest['assets']['worker.mjs'] and
                baseline['warmup'] >= 60 and baseline['measured'] >= 600,
                'unmatched cohort definition or insufficient samples')
        rows = [baseline, *group['candidates']]
        require(tuple(row['mode'] for row in rows) == MODES, 'missing measurement control')
        first = groups[0]['reference']
        require(all(baseline[key] == first[key] for key in MATCHED) and validation(baseline) == validation(first),
                'CPU reference differs across repetitions')
        runs = [validate_run(row, baseline, adapter, vendor, workers[row['mode']]) for row in rows]
        summaries.append({'trial': index, 'order': group['order'], 'runs': runs})
        for run in runs:
            if run['status'] == 'measured':
                repeated[run['mode']].append(run)
    ranges = {}
    completion_repeats = {}
    for mode, runs in repeated.items():
        ranges[mode] = {}
        for metric in ('service_ns', 'completion_ns', 'release_to_completion_ns'):
            timings = [run['timing'][metric] for run in runs]
            if all(timings):
                ranges[mode][metric] = {}
                for point in ('p50', 'p95', 'p99'):
                    values = [timing[point] for timing in timings]
                    ranges[mode][metric][point] = [min(values), median(values), max(values)]
        if mode != 'cpu' and len(runs) == len(repeated['cpu']):
            pairs = [(baseline['timing']['completion_ns']['p95'], candidate['timing']['completion_ns']['p95'])
                     for baseline, candidate in zip(repeated['cpu'], runs)]
            below_target = {candidate * 100 <= baseline * 90 for baseline, candidate in pairs}
            directions = {(candidate > baseline) - (candidate < baseline) for baseline, candidate in pairs}
            completion_repeats[mode] = {
                'p95_pairs_ns': pairs,
                'directions_disagree': len(directions) > 1,
                'ten_percent_target_disagrees': len(below_target) > 1,
            }
    return {'cohort': matrix['cohort'], 'display': matrix['display'], 'operating': host, 'trials': summaries,
            'timing_min_median_max': ranges, 'completion_repetition_checks': completion_repeats}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('receipt', type=Path)
    parser.add_argument('host', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--worker', required=True, type=Path, help='worker.mjs from the deployed site package')
    args = parser.parse_args()
    data = args.receipt.read_bytes()
    host = args.host.read_bytes()
    summary = validate_cohort(json.loads(gzip.decompress(data)), json.loads(host), args.worker.read_bytes())
    summary['receipt_sha256'] = hashlib.sha256(data).hexdigest()
    summary['host_sha256'] = hashlib.sha256(host).hexdigest()
    with args.output.open('x') as output:
        json.dump(summary, output, indent=2)
        output.write('\n')
    print('PASS physical samples, identities, trial order, counters and pixels')


if __name__ == '__main__':
    main()
