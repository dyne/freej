"""Bind passing production tests, verified stages, ZIP and separate media artifacts."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import xml.etree.ElementTree as ET
import zipfile

REPO = Path(__file__).resolve().parents[2]
EXPECTED_TESTS = {
    'mixer-portable', 'windows-libraries', 'windows-decoder', 'windows-decode-policy',
    'windows-engine-probe', 'windows-embed', 'windows-editor',
    'windows-playback', 'windows-mix', 'windows-bundle', 'windows-show', 'windows-frei0r-dll',
    'show-requests', 'workload-filter-boundary',
    'gpu-platforms-windows', 'gpu-platforms-windows-smoke', 'windows-powershell-help',
    'windows-artwork', 'image-analysis', 'windows-live-cli',
    'frame-diagnostics-disabled', 'frame-diagnostics-wide', 'frame-diagnostics-paths',
    *(f'windows-live-pacing-{case}' for case in (
        'rate-1', 'rate-24', 'rate-30', 'rate-60', 'rate-120', 'rate-240', 'work', 'present',
        'overruns', 'jitter', 'drift', 'resets', 'boundaries', 'fractional-boundaries',
        'midnight', 'legacy', 'invalid')),
    *(f'windows-live-step-{case}' for case in (
        'work', 'present', 'rates', 'lifecycle', 'cancel', 'exceptions', 'primary-clock', 'counts', 'options')),
    *(f'windows-live-pacing-double-{case}' for case in ('boundaries', 'fractional-boundaries', 'drift')),
}


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def write(path, value):
    path.write_text(json.dumps(value, indent=2, ensure_ascii=True) + '\n', encoding='utf-8')


def verify_suite(path):
    root = ET.parse(path).getroot()
    cases = root.findall('.//testcase')
    names = [case.attrib['name'] for case in cases]
    if len(names) != len(EXPECTED_TESTS) or set(names) != EXPECTED_TESTS:
        raise ValueError(f'Expected complete Windows production test identities, got {names}')
    if any(case.find('failure') is not None or case.find('error') is not None or case.find('skipped') is not None
           or case.attrib.get('status', '').lower() in ['fail', 'failed', 'notrun'] for case in cases):
        raise ValueError('Windows suite contains a failure/error/skip')
    return dict(sha256=sha(path), tests=sorted(names), passed=len(names), failed=0, skipped=0)


def verify_stages(mozjs, build, cache):
    lock = (REPO / 'tests/mozjs-probe/engine.lock').read_text()
    expected_sha, url = next(line.split() for line in lock.splitlines() if re.match(r'^[a-f0-9]+ https://.*/source/firefox-', line))
    meta = next((mozjs / 'share').glob('mozjs-*'))
    provenance = json.loads((meta / 'provenance.json').read_text(encoding='utf-8-sig'))
    assert provenance['verified_downloads'][url.rsplit('/', 1)[1]] == expected_sha, 'SpiderMonkey source lock mismatch'
    archive = mozjs / cache['FREEJ_WINDOWS_MOZJS_LIBRARIES']
    assert sha(archive) == provenance['archive_sha256'], 'SpiderMonkey archive changed after configure'
    assert sha(meta / 'config.status.json') == provenance['config_sha256'], 'SpiderMonkey configuration changed'
    stamp = next(line.split()[4] for line in lock.splitlines() if line.startswith('# Release archive sourcestamp:'))
    assert (meta / 'sourcestamp.txt').read_text().strip().endswith('/' + stamp), 'SpiderMonkey sourcestamp mismatch'
    release = Path(cache['FREEJ_WINDOWS_FREI0R_RELEASE'])
    api = build / 'frei0r-api'
    inventory = json.loads((api / 'release.json').read_text())
    assert sha(release) == inventory['archive_sha256'], 'Frei0r release changed after configure'
    with zipfile.ZipFile(release) as z:
        prefix = release.stem + '/'
        assert z.read(prefix + 'frei0r.h') == (api / 'frei0r.h').read_bytes()
        for relative in inventory['plugins']:
            assert z.read(prefix + relative) == (build / 'src/frei0r-1' / relative).read_bytes(), relative
    return dict(mozjs=dict(source_sha256=expected_sha, archive_sha256=sha(archive),
                          provenance_sha256=sha(meta / 'provenance.json'), config_sha256=sha(meta / 'config.status.json'),
                          patch_sha256=sha(REPO / 'tests/windows/spidermonkey-ucrt64.patch'),
                          lean_options_sha256=sha(REPO / 'tests/mozjs-probe/lean.options'),
                          no_wasm_patch_sha256=sha(REPO / 'tests/mozjs-probe/no-wasm.patch')),
                frei0r=dict(archive=release.name, archive_sha256=inventory['archive_sha256'],
                            plugins=len(inventory['plugins']), inventory_sha256=sha(api / 'plugins.json')))


def cache_values(path):
    return {m[1]: m[2] for m in re.finditer(r'^([A-Za-z_][A-Za-z0-9_]*):[^=\r\n]*=([^\r\n]*)$', path.read_text(encoding='utf-8'), re.M)}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ['build', 'suite', 'output', 'fixtures', 'ffmpeg']:
        parser.add_argument('--' + name, type=Path, required=True)
    a = parser.parse_args()
    a.output.mkdir(parents=True, exist_ok=False)
    a.fixtures.mkdir(parents=True, exist_ok=False)
    build = a.build.resolve()
    cache = cache_values(build / 'CMakeCache.txt')
    suite = verify_suite(a.suite)
    stages = verify_stages(Path(cache['FREEJ_MOZJS_STAGE']), build, cache)
    tested_binary_sha = sha(build / 'src/freej.exe')
    tested_dll_sha = sha(build / 'src/freej.dll')
    subprocess.run([cache['CMAKE_COMMAND'], '--build', str(build), '--target',
                    'windows-portable-zip', 'windows-sdk-zip'], check=True)
    assert tested_binary_sha == sha(build / 'src/freej.exe'), 'Packaging rebuilt the already tested executable'
    name = 'freej-' + cache['CMAKE_PROJECT_VERSION'] + '-windows-x86_64'
    sdk = build / (name + '-sdk.zip')
    sdk_digest = sha(sdk)
    assert sdk.with_suffix('.zip.sha256').read_bytes() == f'{sdk_digest}  {sdk.name}\n'.encode('ascii')
    assert tested_dll_sha == sha(build / 'src/freej.dll'), 'Packaging rebuilt the already tested DLL'
    shutil.copyfile(sdk, a.output / sdk.name)
    shutil.copyfile(sdk.with_suffix('.zip.sha256'), a.output / (sdk.name + '.sha256'))
    archive = build / (name + '.zip')
    staged = build / name
    package = json.loads((staged / 'manifest.json').read_text())
    assert package['files'][package['executable']] == tested_binary_sha
    release = json.loads((staged / 'share/doc/freej/provenance/frei0r-release.json').read_text())
    assert release['archive_sha256'] == stages['frei0r']['archive_sha256']
    for relative, digest in package['files'].items():
        assert sha(staged / relative) == digest
    digest = sha(archive)
    assert archive.with_suffix('.zip.sha256').read_text().split()[0] == digest
    shutil.copyfile(archive, a.output / archive.name)
    shutil.copyfile(archive.with_suffix('.zip.sha256'), a.output / (archive.name + '.sha256'))
    subprocess.run([sys.executable, str(REPO / 'tests/windows/portable-smoke.py'), 'prepare-fixtures',
                    '--output', str(a.fixtures / 'smoke')], check=True)
    subprocess.run([sys.executable, str(REPO / 'tests/windows/desktop-fixtures.py'), '--output', str(a.fixtures / 'desktop'),
                    '--ffmpeg', str(a.ffmpeg.resolve()), '--size', '640x360'], check=True)
    assert sha(a.fixtures / 'desktop/show.js') == package['files']['share/freej/show.js'], 'Desktop show differs from installed reference'
    fixture_files = {p.relative_to(a.fixtures).as_posix(): sha(p) for p in sorted(a.fixtures.rglob('*')) if p.is_file()}
    write(a.fixtures / 'fixture-delivery.json', dict(schema=1, files=fixture_files))
    fixture_digest = sha(a.fixtures / 'fixture-delivery.json')
    delivery = dict(schema=1, archive=archive.name, archive_sha256=digest, executable_sha256=tested_binary_sha,
                    sdk=sdk.name, sdk_sha256=sdk_digest, dll_sha256=tested_dll_sha,
                    package_manifest_sha256=sha(staged / 'manifest.json'), version=package['version'],
                    fixture_manifest_sha256=fixture_digest, suite=suite, stages=stages,
                    source_sha=subprocess.check_output(['git', '-C', str(REPO), 'rev-parse', 'HEAD'], text=True).strip(),
                    ci={key:os.environ.get(key) for key in ['GITHUB_REPOSITORY', 'GITHUB_SHA', 'GITHUB_RUN_ID', 'GITHUB_RUN_ATTEMPT', 'GITHUB_JOB']},
                    manual_desktop_procedure='doc/windows-portable.md#verify-the-hosted-archive-on-a-physical-desktop')
    write(a.output / 'delivery.json', delivery)
    if os.environ.get('GITHUB_OUTPUT'):
        with open(os.environ['GITHUB_OUTPUT'], 'a', encoding='utf-8') as outputs:
            outputs.write(f'sdk_sha256={sdk_digest}\n')
            outputs.write(f'archive={archive.name}\nsha256={digest}\nfixture_sha256={fixture_digest}\n')
    print(json.dumps(delivery, indent=2))


if __name__ == '__main__':
    main()
