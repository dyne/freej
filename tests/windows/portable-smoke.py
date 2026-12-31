"""Exercise extracted and installed Windows payloads with a system-only PATH."""
import argparse
import base64
import csv
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import zipfile


PLAYBACK_MARKER = b'normal eof; primary sound drained'
MEDIA = ('base é.mkv', 'second 日本.mkv', 'overlay é.png')


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def prepare(root):
    root.mkdir(parents=True, exist_ok=False)
    fixtures = json.loads(Path(__file__).with_name('show-fixtures.json').read_text(encoding='utf-8'))
    for item in fixtures['fixtures']:
        data = base64.b64decode(item['base64'], validate=True)
        assert hashlib.sha256(data).hexdigest() == item['sha256']
        (root / item['name']).write_bytes(data)
    (root / 'fixtures.json').write_text(json.dumps({item['name']: item['sha256'] for item in fixtures['fixtures']}, indent=2), encoding='utf-8')


def runtime_env(work):
    env = {k:v for k,v in os.environ.items() if not k.startswith(('FREEJ_', 'FREI0R_', 'SDL_'))}
    env.update(PATH=os.environ['SystemRoot'] + '/System32;' + os.environ['SystemRoot'],
               SDL_VIDEO_DRIVER='dummy', SDL_AUDIO_DRIVER='dummy',
               FREI0R_PATH='', FREEJ_PLUGIN_PATH='', HOME=str(work / 'empty home'))
    Path(env['HOME']).mkdir()
    return env


def run_freej(executable, args, fixtures, env, log, code=0, marker=None):
    result = subprocess.run([str(executable), *args], cwd=fixtures, env=env, capture_output=True, timeout=25)
    output = result.stdout + result.stderr
    log.write_bytes(output)
    assert result.returncode == code, (log.name, result.returncode, output)
    assert marker is None or marker in output.lower(), (log.name, output)
    return result.returncode


def gpu_diagnostics(executable, fixtures, env, work):
    cases = []
    for name, args, code, tokens in [
            ('info', ['--gpu-info'], 0, (b'presentation=vulkan,direct3d12,direct3d11', b'requested=auto', b'used=cpu')),
            ('off-info', ['--gpu=off', '--gpu-info'], 0, (b'reason=off', b'used=cpu')),
            ('auto-info', ['--gpu=auto', '--gpu-info'], 0, (b'reason=unavailable', b'draw=unverified')),
            ('bad-option', ['--gpu-info', '--unknown'], 2, (b'GPU startup:',)),
            *[(driver, ['--gpu='+driver, '--gpu-info'], 2,
               (('requested='+driver).encode(), b'reason=unavailable', b'draw=unverified'))
              for driver in ('vulkan', 'direct3d12', 'direct3d11')]]:
        log = work / ('gpu-'+name+'.log')
        run_freej(executable, args, fixtures, env, log, code)
        output = log.read_bytes()
        assert all(token in output for token in tokens), (name, output)
        assert PLAYBACK_MARKER not in output.lower() and b'draw=verified' not in output, (name, output)
        cases.append(dict(case=name, exit=code, log_sha256=sha(log)))
    return cases


def captured_cpu(prefix, *, expect_audio):
    metadata = json.loads(prefix.with_suffix('.json').read_text())
    assert metadata['pixel_format'] == 'RGBA8' and metadata['audio_format'] == 'float32-native'
    size = metadata['width'] * metadata['height'] * 4
    assert size > 0
    with prefix.with_suffix('.csv').open() as stream:
        rows = list(csv.DictReader(stream))
    pixels = prefix.with_suffix('.rgba').read_bytes()
    assert rows and len(pixels) == len(rows) * size, 'Missing or incomplete CPU frame capture'
    frames = {}
    for index, row in enumerate(rows):
        key = (int(row['base_us']), int(row['second_us']))
        if key[0] >= 0:
            digest = hashlib.sha256(pixels[index*size:(index+1)*size]).hexdigest()
            assert key not in frames or frames[key] == digest, 'Unstable pixels at the same source timestamps'
            frames[key] = digest
    assert len(frames) >= 3, 'Insufficient decoded frame coverage'
    audio = prefix.with_suffix('.f32')
    audio_bytes = audio.stat().st_size
    assert audio_bytes % 4 == 0, 'Invalid PCM layout'
    if expect_audio:
        assert metadata['sample_rate'] > 0 and metadata['channels'] > 0 and audio_bytes > 0, 'Primary sound was not captured'
        assert audio_bytes % (metadata['channels'] * 4) == 0, 'Incomplete PCM sample frame'
    else:
        assert metadata['sample_rate'] == 0 and metadata['channels'] == 0 and audio_bytes == 0, 'Known silent fixture produced sound'
    return dict(metadata=metadata, frames=frames, audio_sha256=sha(audio),
                artifacts={suffix:sha(prefix.with_suffix(suffix)) for suffix in ('.json','.csv','.rgba','.f32')})


def compare_cpu(reference, actual):
    assert reference['metadata'] == actual['metadata'], 'CPU media layout changed'
    common = set(reference['frames']) & set(actual['frames'])
    assert len(common) >= 3, 'No matched decoded CPU frames'
    assert all(reference['frames'][key] == actual['frames'][key] for key in common), 'GPU option changed CPU pixels'
    assert reference['audio_sha256'] == actual['audio_sha256'], 'GPU option changed primary sound'
    return len(common)


def gpu_smoke(executable, fixtures, env, work):
    report = dict(profile='windows-lite', presentation_drivers=['vulkan', 'direct3d12', 'direct3d11'],
                  diagnostics=gpu_diagnostics(executable, fixtures, env, work), captures={})
    reference = None
    for mode in ('default', 'off', 'auto'):
        prefix = work / ('gpu-cpu-'+mode)
        capture_env = dict(env, FREEJ_PLAYBACK_CAPTURE=str(prefix))
        args = ([] if mode == 'default' else ['--gpu='+mode]) + list(MEDIA)
        run_freej(executable, args, fixtures, capture_env, prefix.with_suffix('.log'), marker=PLAYBACK_MARKER)
        # The checksum-locked installed MEDIA fixtures contain video only.
        # Nonempty primary PCM is separately checked by windows-playback.
        capture = captured_cpu(prefix, expect_audio=False)
        matched = compare_cpu(reference, capture) if reference else len(capture['frames'])
        reference = reference or capture
        report['captures'][mode] = dict(matched_frames=matched, audio_sha256=capture['audio_sha256'],
                                        artifacts=capture['artifacts'])
    report['native_gpu'] = 'not exercised with the SDL dummy video driver'
    (work / 'gpu-results.json').write_text(json.dumps(report, indent=2)+'\n')
    return report


def frei0r_smoke(executable, fixtures, env, work):
    root = executable.parent / 'frei0r-1'
    expected = {path.relative_to(root).as_posix() for path in root.glob('*/*.dll')}
    provenance = executable.parent.parent / 'share/doc/freej/provenance/frei0r-release.json'
    release = json.loads(provenance.read_text(encoding='utf-8'))
    assert expected == set(release['plugins']), 'Packaged frei0r inventory differs from release provenance'
    assert 'filter/brightness.dll' in expected, 'Missing the installed frei0r DLLs'
    log = work / 'frei0r-info.log'
    run_freej(executable, ['--frei0r-info'], fixtures, env, log, marker=b'dll:brightness')
    actual = set()
    for line in log.read_text(encoding='utf-8', errors='replace').splitlines():
        if line.startswith('dll:'):
            fields = line.split('\t')
            if fields[1] == 'unavailable':
                assert len(fields) == 4 and fields[3] == 'plugin init returned failure', line
                print(f'{fields[0]} unavailable: {fields[3]}')
            else:
                assert len(fields) == 3, line
            actual.add(Path(fields[2]).relative_to(root).as_posix())
    assert actual == expected, (expected - actual, actual - expected)

    show = work / 'frei0r-show.js'
    show.write_text('var layer = new GeneratorLayer(16, 16, "dll:test_pat_B"); '
                    'layer.add_filter(new Filter("dll:brightness")); '
                    'add_layer(layer); layer.start(); run(); quit();', encoding='utf-8')
    capture = work / 'frei0r-show.rgba'
    run_freej(executable, ['-j', str(show)], fixtures, dict(env, FREEJ_SHOW_CAPTURE=str(capture)),
              work / 'frei0r-show.log')
    assert capture.stat().st_size > 0, 'No frame rendered by the installed frei0r DLLs'
    return len(actual)


def timeline_smoke(executable, fixtures, env, work):
    project, movie = work / 'cut.yaml', work / 'cut.mkv'
    # Keep media with the project even on a different drive from the fixtures.
    (work / MEDIA[0]).write_bytes((fixtures / MEDIA[0]).read_bytes())
    for verb, options in [
            ('create', [MEDIA[0], '--frames', '0:2', '--fps', '25']),
            ('validate', []), ('render', ['-o', movie]), ('verify', [movie])]:
        args = ['edit', verb, project]
        if verb == 'create':
            args.append('--video')
        run_freej(executable, [*args, *options, '--json'], work, env, work / ('timeline-'+verb+'.log'))
    assert movie.stat().st_size


def smoke_installed(a):
    work = a.logs.resolve()
    env = runtime_env(work)
    executable, fixtures = a.freej.resolve(), a.fixtures.resolve()
    run_freej(executable, ['-h'], fixtures, env, work / 'help.log', marker=b'usage')
    run_freej(executable, MEDIA, fixtures, env, work / 'playback.log', marker=PLAYBACK_MARKER)
    timeline_smoke(executable, fixtures, env, work)
    gpu_smoke(executable, fixtures, env, work)
    plugins = frei0r_smoke(executable, fixtures, env, work)
    print(f'Installed FreeJ help, playback, GPU diagnostics and {plugins} frei0r DLL registrations passed.')


def smoke(a):
    work = a.scratch.resolve()
    work.mkdir(parents=True, exist_ok=False)
    extracted = work / 'Extracted FreeJ é 日本 spaces'
    extracted.mkdir()
    report = dict(archive_sha256=sha(a.archive), expected_sha256=a.expected_sha256,
                  artifact=dict(id=a.artifact_id, outer_digest=a.artifact_digest, url=a.artifact_url),
                  ci={key:os.environ.get(key) for key in ['GITHUB_REPOSITORY', 'GITHUB_SHA', 'GITHUB_RUN_ID', 'GITHUB_RUN_ATTEMPT', 'GITHUB_JOB']},
                  status='running', cases=[])
    report_path = work / 'results.json'
    def save():
        report_path.write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    save()
    try:
        if a.expected_sha256:
            assert report['archive_sha256'] == a.expected_sha256.lower(), 'ZIP SHA256 differs from producer output'
        with zipfile.ZipFile(a.archive) as archive:
            assert archive.testzip() is None
            roots = {Path(name).parts[0] for name in archive.namelist()}
            assert len(roots) == 1
            for name in archive.namelist():
                path = Path(name)
                assert not path.is_absolute() and '..' not in path.parts and ':' not in name
            archive.extractall(extracted)
        package = extracted / roots.pop()
        manifest = json.loads((package / 'manifest.json').read_text(encoding='utf-8'))
        actual = {p.relative_to(package).as_posix(): sha(p) for p in package.rglob('*') if p.is_file() and p != package / 'manifest.json'}
        assert manifest['files'] == actual, 'Extracted tree differs from package manifest'
        report['manifest_sha256'] = sha(package / 'manifest.json')
        executable = package / manifest['executable']
        env = runtime_env(work)
        fixtures = a.fixtures.resolve()
        expected = json.loads((fixtures / 'fixtures.json').read_text(encoding='utf-8'))
        assert expected == {item['name']: item['sha256'] for item in json.loads(Path(__file__).with_name('show-fixtures.json').read_text(encoding='utf-8'))['fixtures']}
        for name, digest in expected.items():
            assert sha(fixtures / name) == digest
        report.update(path=env['PATH'], fixture_cwd=str(fixtures), executable=str(executable), fixtures=expected)
        def run(name, args, code=0, marker=None):
            exit_code = run_freej(executable, args, fixtures, env, work / (name + '.log'), code, marker)
            report['cases'].append(dict(case=name, exit=exit_code))
            save()
        run('help', ['-h'], marker=b'usage')
        base, second, overlay = MEDIA
        for name, args in [('base', [base]), ('two-movies', [base, second]),
                           ('base-png', [base, overlay]), ('two-movies-png', [base, second, overlay])]:
            run(name, args, marker=PLAYBACK_MARKER)
        run('missing-file', ['missing movie.mkv'], 1, b'missing movie.mkv')
        run('unsupported-option', ['--unsupported-option'], 1)
        run('missing-script', ['-j', 'missing-show.js'], 1, b'missing-show.js')
        timeline_smoke(executable, fixtures, env, work)
        report['gpu'] = gpu_smoke(executable, fixtures, env, work)
        report['frei0r_dlls'] = frei0r_smoke(executable, fixtures, env, work)
        save()
        # Reuse all settled reference pixels and error/close contracts. Its child
        # processes inherit the clean PATH and discover the packaged DLLs by default.
        result = subprocess.run([sys.executable, str(Path(__file__).with_name('show.py')),
            '--freej', str(executable), '--platform', 'windows', '--reference-only',
            '--show', str(package / 'share/freej/show.js'), '--fixtures-dir', str(fixtures),
            '--scratch', str(work / 'reference')], cwd=fixtures, env=env, capture_output=True, timeout=65)
        (work / 'reference.log').write_bytes(result.stdout + result.stderr)
        assert result.returncode == 0, result.stderr
        reference = json.loads((work / 'reference/results.json').read_text())
        assert reference['status'] == 'passed' and reference['max_pixel_error'] <= 1
        assert reference['script_sha256'] == sha(package / 'share/freej/show.js')
        report.update(status='passed', reference=reference, runtime_files=len(actual))
    except BaseException as error:
        report.update(status='failed', failure=str(error))
        raise
    finally:
        save()
    print(json.dumps(dict(status=report['status'], archive_sha256=report['archive_sha256'],
                         cases=len(report['cases']), reference_frames=len(report['reference']['frames']))))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest='command', required=True)
    prep = commands.add_parser('prepare-fixtures')
    prep.add_argument('--output', type=Path, required=True)
    test = commands.add_parser('test')
    test.add_argument('--archive', type=Path, required=True)
    test.add_argument('--fixtures', type=Path, required=True)
    test.add_argument('--scratch', type=Path, required=True)
    test.add_argument('--expected-sha256', help='Independent producer output; checked before extraction or execution')
    test.add_argument('--artifact-id')
    test.add_argument('--artifact-digest', help='GitHub outer artifact digest, distinct from the inner ZIP SHA256')
    test.add_argument('--artifact-url')
    installed = commands.add_parser('test-installed')
    installed.add_argument('--freej', type=Path, required=True)
    installed.add_argument('--fixtures', type=Path, required=True)
    installed.add_argument('--logs', type=Path, required=True)
    args = parser.parse_args()
    if args.command == 'prepare-fixtures':
        prepare(args.output)
    elif args.command == 'test':
        smoke(args)
    else:
        smoke_installed(args)


if __name__ == '__main__':
    main()
