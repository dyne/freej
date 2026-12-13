"""Verify the exact extracted ZIP with Windows-only PATH and separate media cwd."""
import argparse
import base64
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import zipfile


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
        env = {k:v for k,v in os.environ.items() if not k.startswith(('FREEJ_', 'FREI0R_', 'SDL_'))}
        env.update(PATH=os.environ['SystemRoot'] + '/System32;' + os.environ['SystemRoot'],
                   SDL_VIDEO_DRIVER='dummy', SDL_AUDIO_DRIVER='dummy',
                   FREI0R_PATH='', FREEJ_PLUGIN_PATH='', HOME=str(work / 'empty home'))
        Path(env['HOME']).mkdir()
        fixtures = a.fixtures.resolve()
        expected = json.loads((fixtures / 'fixtures.json').read_text(encoding='utf-8'))
        assert expected == {item['name']: item['sha256'] for item in json.loads(Path(__file__).with_name('show-fixtures.json').read_text(encoding='utf-8'))['fixtures']}
        for name, digest in expected.items():
            assert sha(fixtures / name) == digest
        report.update(path=env['PATH'], fixture_cwd=str(fixtures), executable=str(executable), fixtures=expected)
        def run(name, args, code=0, marker=None, timeout=25):
            result = subprocess.run([str(executable), *args], cwd=fixtures, env=env, capture_output=True, timeout=timeout)
            (work / (name + '.log')).write_bytes(result.stdout + result.stderr)
            assert result.returncode == code, (name, result.returncode, result.stderr)
            assert marker is None or marker in (result.stdout + result.stderr).lower(), (name, result.stderr)
            report['cases'].append(dict(case=name, exit=result.returncode))
            save()
        run('help', ['-h'], marker=b'usage')
        base, second, overlay = 'base é.mkv', 'second 日本.mkv', 'overlay é.png'
        for name, args in [('base', [base]), ('two-movies', [base, second]),
                           ('base-png', [base, overlay]), ('two-movies-png', [base, second, overlay])]:
            run(name, args, marker=b'normal eof; primary sound drained')
        run('missing-file', ['missing movie.mkv'], 1, b'missing movie.mkv')
        run('unsupported-option', ['--unsupported-option'], 1)
        run('missing-script', ['-j', 'missing-show.js'], 1, b'missing-show.js')
        # Reuse all settled reference pixels and error/close contracts. Its child
        # processes inherit the same clean PATH and empty plugin directories.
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
    args = parser.parse_args()
    prepare(args.output) if args.command == 'prepare-fixtures' else smoke(args)


if __name__ == '__main__':
    main()
