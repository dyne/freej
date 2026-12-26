#!/usr/bin/env python3
"""Require executed Vulkan checks; hosted software results never qualify hardware."""
import argparse
import datetime
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import xml.etree.ElementTree as ET

QUICK = {'gpu-auto-matrix', 'gpu-auto-identity', 'gpu-policy', 'gpu-policy-cli',
         'gpu-policy-startup', 'gpu-shader-assets', 'gpu-rollout-ci-controls', 'gpu-editor-auto'}
HEAVY = {'gpu-rollout-compare', 'gpu-color', 'gpu-spatial', 'gpu-fusion', 'gpu-picture-observe'}


def require(ok, message):
    if not ok:
        raise RuntimeError(message)


def run_directories(parent):
    return {path for path in parent.iterdir() if path.is_dir()} if parent.exists() else set()


def executed(xml, expected):
    root = ET.parse(xml).getroot()
    cases = root.findall('.//testcase')
    require(all(int(root.get(key, '0')) == 0 for key in ('disabled', 'errors', 'failures', 'skipped')),
            'GPU suite reports failed or non-executed coverage')
    require('tests' not in root.attrib or int(root.get('tests')) == len(cases), 'GPU suite count mismatch')
    require(len(cases) == len(expected) and {c.get('name') for c in cases} == expected,
            'required GPU cases were not all executed')
    require(all(c.get('status') == 'run' and c.get('disabled', 'false') not in ('true', '1') and
                c.find('disabled') is None and c.find('skipped') is None and c.find('failure') is None and
                c.find('error') is None for c in cases), 'GPU case failed or skipped')
    return len(cases)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--heavy', action='store_true')
    args = parser.parse_args()
    build = args.build.resolve()
    args.output.mkdir(parents=True)  # A previous result must not satisfy this run.
    out = args.output.resolve()
    records = []

    def run(name, command, timeout=180):
        start = datetime.datetime.now(datetime.timezone.utc).isoformat()
        with (out / (name + '.stdout')).open('wb') as stdout, (out / (name + '.stderr')).open('wb') as stderr:
            result = subprocess.run(list(map(str, command)), stdout=stdout, stderr=stderr, timeout=timeout)
        records.append(dict(name=name, command=list(map(str, command)), cwd=os.getcwd(),
                            startedAt=start, completedAt=datetime.datetime.now(datetime.timezone.utc).isoformat(),
                            exit=result.returncode))
        (out / 'commands.json').write_text(json.dumps(records, indent=2) + '\n')
        require(result.returncode == 0, name + ': command failed; see retained stdout/stderr')

    icd = os.environ.get('FREEJ_GPU_TEST_ICD')
    require(icd and Path(icd).is_file(), 'an explicit existing software test ICD is required')
    run('compiled', [build / 'src/freej', '--gpu', 'off', '--gpu-info'])
    require('compiled=vulkan' in (out / 'compiled.stderr').read_text(), 'Vulkan-enabled build required')
    run('inventory', ['ctest', '--test-dir', build, '--show-only=json-v1'])
    tests = json.loads((out / 'inventory.stdout').read_text())['tests']
    inventory = {t['name']: t for t in tests}
    require(len(inventory) == len(tests), 'duplicate registered GPU case names')
    expected = QUICK | (HEAVY if args.heavy else set())
    require(expected <= inventory.keys(), 'GPU profile is missing required registered cases')
    parents = {}
    if args.heavy:
        require('FREEJ_GPU_EFFECTS:STRING=ON' in (build / 'CMakeCache.txt').read_text().splitlines(),
                'heavy GPU effects checks require an explicit effects-ON profile')
        for name, parent_index in (('color', 3), ('spatial', 3), ('fusion', 4)):
            command = inventory['gpu-' + name]['command']
            require(Path(command[-1]).name == 'gpu-' + name + '-driver' and Path(command[-1]).is_file(),
                    name + ': real GPU driver argument required')
            parent = Path(command[parent_index])
            parents[name] = (parent, run_directories(parent))
        picture = inventory['gpu-picture-observe']
        environment = next((p['value'] for p in picture['properties'] if p['name'] == 'ENVIRONMENT'), [])
        driver = next((s.split('=', 1)[1] for s in environment if s.startswith('FREEJ_PICTURE_GPU_DRIVER=')), '')
        require(driver and Path(driver).is_file() and picture['command'][-1] == '1',
                'Picture requires its real GPU driver and effects-enabled invocation')
        parent = Path(picture['command'][4])
        parents['picture'] = (parent, run_directories(parent))
    pattern = '^(' + '|'.join(sorted(expected)) + ')$'
    try:
        run('ctest', ['ctest', '--test-dir', build, '--no-tests=error', '--output-on-failure',
                      '-R', pattern, '--output-junit', out / 'tests.xml'], timeout=600)
    finally:
        # Retain this run's diagnostics without uploading large fixture rasters.
        for name, (parent, before) in parents.items():
            for directory in run_directories(parent) - before:
                for path in directory.rglob('*'):
                    if path.is_file() and (path.suffix == '.json' or path.name in ('driver.log', 'plugin.trace')):
                        target = out / 'effects' / name / directory.name / path.relative_to(directory)
                        target.parent.mkdir(parents=True, exist_ok=True)
                        shutil.copyfile(path, target)
    count = executed(out / 'tests.xml', expected)
    if args.heavy:
        for name, (parent, before) in parents.items():
            fresh = run_directories(parent) - before
            require(len(fresh) == 1, name + ': missing fresh GPU evidence')
            if name == 'picture':
                results = json.loads((next(iter(fresh)) / 'results.json').read_text())
                require('cpu/hold' in results and 'gpu/hold' in results, 'Picture lacks paired CPU/GPU results')
                cpu, gpu = results['cpu/hold'], results['gpu/hold']
                require(cpu['pixelsSha256'] == gpu['pixelsSha256'] and gpu['metrics']['presents'] > 0,
                        'Picture paired pixels/presentation missing')
                require(any(t.get('gpuNodes', 0) > 0 and t.get('draws', 0) > 0
                            for t in gpu['report']['traces']), 'Picture has no real graph GPU work')
                continue
            result = json.loads((next(iter(fresh)) / 'gpu-normal/results.json').read_text())
            require(result['mode'] == 'vulkan', name + ': scalar/disabled work is not GPU coverage')
            if name == 'spatial':
                require(result['cache']['drawsBeforeRetry'] > 0, 'spatial: no measured GPU draws')
            if name == 'fusion':
                require(any(c['draws'] > 0 for c in result['cases']), 'fusion: no measured GPU draws')
        command = inventory['gpu-rollout-compare']['command'][:]
        index = command.index('--output') + 1
        for name, options in (('high-resolution', ['--quick-high-resolution']),
                              ('stress', ['--stress-only', '--stress', '3000'])):
            current = command[:]
            current[index] = str(out / name)
            run(name, [*current, *options], timeout=1800)
            reports = list((out / name).glob('rollout-*/report.json'))
            require(len(reports) == 1, name + ': missing complete report')
            report = json.loads(reports[0].read_text())
            require(any(s['mode'] == 'vulkan' and s['gpu_draws'] > 0 for s in report['summaries']),
                    name + ': CPU fallback alone cannot prove Vulkan work')
            require(report['hardware'] == {'x86_64': 'unknown', 'ARM64': 'unknown'},
                    'hosted software results must not claim hardware qualification')
    (out / 'summary.json').write_text(json.dumps(dict(executed=count, failed=0, skipped=0,
        heavy=args.heavy, qualification='software correctness/accounting only; no physical eligibility',
        buildCacheSHA256=hashlib.sha256((build / 'CMakeCache.txt').read_bytes()).hexdigest(),
        executableSHA256=hashlib.sha256((build / 'src/freej').read_bytes()).hexdigest(),
        icd=dict(path=icd, sha256=hashlib.sha256(Path(icd).read_bytes()).hexdigest())), indent=2) + '\n')
    print(f'{count} required GPU cases executed, zero failures/skips; hardware unqualified')


if __name__ == '__main__':
    main()
