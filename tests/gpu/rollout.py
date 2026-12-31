"""Alternating paced native comparisons. Software results never qualify hardware."""
import argparse
import copy
import hashlib
import json
import math
import os
from pathlib import Path
import platform
import statistics
import shutil
import subprocess
import sys
import tempfile
from contextlib import nullcontext
from datetime import datetime, timezone

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from native_profile_services import x11


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def verify(rows):
    meta, *frames = rows
    assert meta['schema'] == 1 and meta['kind'] == 'metadata'
    assert len(frames) == meta['warmup'] + meta['samples']
    assert sum(f['kind'] == 'measured' for f in frames) == meta['samples']
    for tick, f in enumerate(frames):
        assert f['tick'] == tick
        assert f['kind'] == ('warmup' if tick < meta['warmup'] else 'measured')
        assert f['observed_ns'] >= f['return_ns'] >= f['begin_ns']
        assert f['work_ns'] == f['return_ns'] - f['begin_ns']
        if meta['lane'] == 'complete':
            assert f['completion_ns'] == f['observed_ns'] - f['begin_ns']
            assert f['release_to_completion_ns'] == f['observed_ns'] - f['release_ns']
        if meta['lane'] == 'display':
            assert f['completion_ns'] is None and f['release_to_completion_ns'] is None
        assert f['release_to_return_ns'] == f['return_ns'] - f['release_ns']
        assert f['miss'] == (f['release_to_completion_ns' if meta['lane'] == 'complete' else 'release_to_return_ns'] > meta['period_ns'])
        assert all(f[key] >= 0 for key in ('cpu_ns', 'upload_bytes', 'download_bytes',
                                          'device_bytes', 'queue_depth', 'device_allocations'))
        if meta['lane'] in ('display', 'complete'):
            assert f['download_bytes'] == 0 and not f['hashes'], 'display readback'
        else:
            assert len(f['hashes']) == meta['outputs']
        if meta['mode'] == 'vulkan':
            assert f['presents'] == meta['outputs'], 'dropped/duplicated output'
    return meta, frames


def negatives(rows):
    for field in ('samples', 'deadline', 'download', 'present'):
        bad = copy.deepcopy(rows)
        if field == 'samples': bad[0]['samples'] += 1
        elif field == 'deadline': bad[-1]['miss'] = not bad[-1]['miss']
        elif field == 'download': bad[-1]['download_bytes'] = 1
        else: bad[-1]['presents'] = 0
        try:
            verify(bad)
        except AssertionError:
            continue
        raise AssertionError('escaped control: ' + field)


def percentile(values, p):
    return sorted(values)[math.ceil(len(values) * p) - 1]


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--driver', required=True, type=Path)
    ap.add_argument('--plugin', required=True, type=Path)
    ap.add_argument('--output', required=True, type=Path)
    ap.add_argument('--qualification', action='store_true', help='60 warmup + 600 measured, 1080p and 4K, 3 repetitions')
    ap.add_argument('--qualification-lane', choices=('both', 'complete', 'display'), default='both', help='other lane retains quick counts')
    ap.add_argument('--stress-only', action='store_true', help='run only the separate stress/control pass')
    ap.add_argument('--stress', type=int, default=0, help='separate validated resize/reload/detach ticks')
    ap.add_argument('--native-display', action='store_true', help='use caller display and adapter; no Xvfb or ICD override')
    ap.add_argument('--quick-high-resolution', action='store_true', help='diagnostic sample counts at 1080p and 4K')
    ap.add_argument('--require-gpu', action='store_true')
    ap.add_argument('--power-state', default=None, help='operator observation, e.g. AC/performance')
    ap.add_argument('--refresh-hz', type=float, default=None)
    ap.add_argument('--present-mode', default=None)
    args = ap.parse_args()
    if args.stress < 0: ap.error('negative stress count')
    if args.stress_only and not args.stress:
        ap.error('--stress-only requires --stress > 0')
    if args.stress_only and (args.qualification or args.quick_high_resolution):
        ap.error('--stress-only cannot be combined with comparison modes')
    if not args.native_display and not shutil.which('Xvfb'):
        if args.require_gpu or os.environ.get('FREEJ_GPU_TEST_ICD'): ap.error('required Xvfb unavailable')
        sys.exit(77)
    for p in (args.driver, *(() if str(args.plugin) == 'builtin' else (args.plugin,))):
        if not p.is_file(): ap.error('missing input: ' + str(p))
    args.output.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix='rollout-', dir=args.output.resolve()))
    (args.output / 'latest.json').write_text(json.dumps({'path': str(work)}) + '\n')
    env = dict(os.environ)
    if not args.native_display:
        env['SDL_VIDEODRIVER'] = 'x11'
    if not args.native_display and env.get('FREEJ_GPU_TEST_ICD'):
        icd = str(Path(env['FREEJ_GPU_TEST_ICD']).resolve())
        if not Path(icd).is_file(): ap.error('missing explicit ICD')
        env.update(VK_DRIVER_FILES=icd, VK_ICD_FILENAMES=icd)
    records, summaries, validations = [], [], {}

    def run(mode, scene, width, height, warm, samples, lane, label, expected=0):
        output = work / (label + '.jsonl')
        command = [str(args.driver.resolve()), str(output), mode, scene, str(width), str(height),
                   str(warm), str(samples), lane, 'builtin' if str(args.plugin) == 'builtin' else str(args.plugin.resolve())]
        start = datetime.now(timezone.utc).isoformat()
        with (work / (label + '.log')).open('wb') as log:
            result = subprocess.run(command, env=env, stdout=log, stderr=subprocess.STDOUT, timeout=3600)
        records.append(dict(command=command, cwd=str(Path.cwd()), exit=result.returncode, expected=expected,
                            startedAt=start, observedAt=datetime.now(timezone.utc).isoformat(),
                            output=str(output), sha256=sha(output) if output.is_file() else None, log=str(log.name), log_sha256=sha(Path(log.name))))
        (work / 'checks.json').write_text(json.dumps(records, indent=2) + '\n')
        if result.returncode == 77 and not (args.require_gpu or env.get('FREEJ_GPU_TEST_ICD')):
            print('GPU unavailable; retained probe evidence: ' + str(work))
            sys.exit(77)
        assert result.returncode == expected, str(work / (label + '.log'))
        if expected:
            assert 'actual GPU presentation required' in Path(log.name).read_text()
            return
        rows = [json.loads(line) for line in output.read_text().splitlines()]
        meta, frames = verify(rows)
        if lane == 'display' and mode == 'vulkan': negatives(rows)
        measured = frames[warm:]
        prior = frames[warm-1] if warm else {'cpu_composites': 0, 'gpu_draws': 0}
        summary = dict(label=label, mode=mode, scene=scene, width=width, height=height, lane=lane,
                       samples=samples, warmup=warm, assets=meta['assets'], device=meta['device'], policy=meta['policy_reason'], discovery=meta['discovery_reason'],
                       percentiles={key: {f'p{p}': percentile([f[key] for f in measured], p/100) if measured[0][key] is not None else None
                                          for p in (50, 95, 99)}
                                    for key in ('work_ns', 'completion_ns', 'release_to_completion_ns', 'release_to_return_ns', 'cpu_ns')},
                       misses=sum(f['miss'] for f in measured),
                       upload_bytes=sum(f['upload_bytes'] for f in measured),
                       download_bytes=sum(f['download_bytes'] for f in measured),
                       peak_rss_bytes=max(f['peak_rss_bytes'] for f in frames),
                       peak_device_bytes=max(f['device_bytes'] for f in frames),
                       peak_device_allocations=max(f['device_allocations'] for f in frames),
                       peak_queue_depth=max(f['queue_depth'] for f in frames),
                       fallback_reasons=sorted({r for f in frames for r in f['fallback_reasons']}),
                       cpu_composites=frames[-1]['cpu_composites']-prior['cpu_composites'], gpu_draws=frames[-1]['gpu_draws']-prior['gpu_draws'],
                       rss_first=frames[len(frames)//2]['rss_bytes'], rss_last=frames[-1]['rss_bytes'],
                       device_first=frames[len(frames)//2]['device_bytes'], device_last=frames[-1]['device_bytes'],
                       scanout_latency_ns=None)
        if lane == 'stress':
            phase = [f for f in measured[len(measured)//2:] if f['tick'] % 40 == 19]
            midpoint = len(phase)//2
            summary['memory_trend'] = {key: {'early_median': statistics.median(f[key] for f in phase[:midpoint]),
                                            'late_median': statistics.median(f[key] for f in phase[midpoint:])}
                                       for key in ('rss_bytes', 'device_bytes') if midpoint > 0 and all(f[key] is not None for f in phase)}
            summary['memory_assessment'] = 'unknown; insufficient matched size phase pairs' if not summary['memory_trend'] else 'observed growth; investigate before qualification' if any(v['late_median'] > v['early_median'] for v in summary['memory_trend'].values()) else 'no increasing median at matched size phase in second half; bounded observation only'
        summaries.append(summary)
        (work / 'summaries.json').write_text(json.dumps(summaries, indent=2) + '\n')
        return rows

    with tempfile.TemporaryDirectory(prefix='mesa-cache-', dir=work) as cache, (nullcontext(None) if args.native_display else x11(work, env, screen='4000x2300x24')) as display:
        if not args.native_display:
            env.pop('MESA_SHADER_CACHE_DISABLE', None)
            env.update(MESA_SHADER_CACHE_DIR=cache, MESA_SHADER_CACHE_MAX_SIZE='32M')
        if display: env['DISPLAY'] = display
        run('no-bridge', 'single', 80, 60, 0, 1, 'display', 'negative-bridge', expected=1)
        sizes = ((1920, 1080), (3840, 2160)) if args.qualification or args.quick_high_resolution else ((80, 60),)
        if args.stress_only: sizes = ()
        warm, samples = (60, 600) if args.qualification else (2, 5)
        for width, height in sizes:
            for scene in ('single', 'moving', 'tiles', 'history', 'mixed', 'multi'):
                for mode in ('off', 'vulkan', 'auto'):
                    rows = run(mode, scene, width, height, 0, 9, 'validate', f'{width}-{scene}-{mode}-validation')
                    fingerprints = [(f['tick'], f['hashes']) for f in rows[1:]]
                    key = (width, scene)
                    if key in validations: assert fingerprints == validations[key], 'pixel divergence'
                    validations[key] = fingerprints
                for repetition in range(3):
                    modes = ('off', 'vulkan', 'auto') if repetition % 2 == 0 else ('auto', 'vulkan', 'off')
                    assets = None
                    for lane in ('display', 'complete'):
                        for mode in modes:
                            lane_warm,lane_samples=(warm,samples) if args.qualification_lane in ('both',lane) else (2,5)
                            rows = run(mode, scene, width, height, lane_warm, lane_samples, lane,
                                       f'{width}-{scene}-{repetition}-{mode}-{lane}')
                            if assets is not None: assert assets == rows[0]['assets']
                            assets = rows[0]['assets']
        if args.stress:
            for mode in ('off', 'vulkan', 'auto'):
                rows = run(mode, 'multi', 400, 300, 0, args.stress, 'stress', 'stress-' + mode)
                fingerprints = [f['hashes'] for f in rows[1:]]
                if mode == 'off': expected = fingerprints
                else: assert fingerprints == expected, 'stress pixels diverged'
    report = dict(qualification='unqualified; no hardware inference from this harness',
                  hardware={'x86_64': 'unknown', 'ARM64': 'unknown'}, host=platform.platform(),
                  architecture=platform.machine(), power_state=args.power_state, refresh_hz=args.refresh_hz,
                  present_mode=args.present_mode,
                  display='caller display' if args.native_display else 'Xvfb; no physical scanout',
                  cache_settings={k: env.get(k) for k in ('MESA_SHADER_CACHE_DISABLE', 'MESA_SHADER_CACHE_DIR', 'MESA_SHADER_CACHE_MAX_SIZE')},
                  build_cache_sha256=sha(args.driver.resolve().parent.parent/'CMakeCache.txt') if (args.driver.resolve().parent.parent/'CMakeCache.txt').is_file() else None,
                  driver_sha256=sha(args.driver), plugin_sha256='builtin-in-driver' if str(args.plugin) == 'builtin' else sha(args.plugin),
                  checks=len(records), validation_scenes=len(validations), summaries=summaries,
                  limitations=['release_to_return includes scheduling debt; return is submission, not scanout',
                               'CPU process time includes software GPU workers on software adapters',
                               'resource bytes are FreeJ ledger payload, not driver allocations',
                               'validation drain and hashes excluded from display timing',
                               'complete lane drains submitted work without downloads; scanout remains unknown',
                               'buffered per-frame observation overhead is outside service time but can affect scheduling'])
    (work / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    table = ['# Native rollout observations', '', 'All values are diagnostic; hardware qualification remains unknown.', '',
             '| Size / scene / mode / lane | p50 work ms median [min,max] | p95 work ms | p99 work ms | CPU ms | p95 completion ms | p95 release-to-return ms | misses median [min,max] | p95 change vs off | selected work / reason |',
             '|---|---:|---:|---:|---:|---:|---:|---:|---:|---|']
    groups = {}
    for s in summaries:
        if s['lane'] in ('display', 'complete'): groups.setdefault((s['width'], s['scene'], s['mode'], s['lane']), []).append(s)
    def spread(values, scale=1):
        if any(v is None for v in values): return 'unknown'
        return f'{statistics.median(values)/scale:.3f} [{min(values)/scale:.3f},{max(values)/scale:.3f}]'
    for key, group in groups.items():
        values = [spread([s['percentiles'][field][p] for s in group], 1e6)
                  for field, p in (('work_ns', 'p50'), ('work_ns', 'p95'), ('work_ns', 'p99'), ('cpu_ns', 'p50'), ('completion_ns', 'p95'), ('release_to_return_ns', 'p95'))]
        baseline = groups[(key[0], key[1], 'off', key[3])]
        metric = 'completion_ns' if key[3] == 'complete' else 'work_ns'
        change = (statistics.median(s['percentiles'][metric]['p95'] for s in group) /
                  statistics.median(s['percentiles'][metric]['p95'] for s in baseline) - 1) * 100
        path = 'CPU only; zero GPU draws' if all(s['gpu_draws'] == 0 for s in group) else 'GPU draws; CPU composites=' + str(max(s['cpu_composites'] for s in group))
        reasons = sorted({s['policy'] for s in group} | {r for s in group for r in s['fallback_reasons'] if r})
        table.append('| ' + ' / '.join(map(str, key)) + ' | ' + ' | '.join(values) + ' | ' + spread([s['misses'] for s in group]) + f' | {change:+.1f}% | ' + path + '; ' + ','.join(reasons) + ' |')
    (work / 'table.md').write_text('\n'.join(table) + '\n')
    print(json.dumps(dict(path=str(work), checks=len(records), validations=len(validations), status='PASS')))


if __name__ == '__main__':
    if sys.argv[1:2] == ['cpu-reference']:
        from reference_cost import main as cpu_reference
        sys.exit(cpu_reference(sys.argv[2:]))
    main()
