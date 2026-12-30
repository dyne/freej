"""Exercise Windows archive transport checks and required CI gate policy."""
import importlib.util
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest import mock
import xml.etree.ElementTree as ET
import zipfile

import yaml

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]


def load_script(name):
    spec = importlib.util.spec_from_file_location(name.replace('-', '_'), HERE / (name + '.py'))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


transport = load_script('verify-portable-inputs')
producer = load_script('stage-portable-ci')
packager = load_script('portable-package')


class ArchivePolicy(unittest.TestCase):
    def test_frei0r_packaging_accepts_release_dlls_and_rejects_debug_runtime(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            archive = root / 'frei0r-3.10.0_win64.zip'
            with zipfile.ZipFile(archive, 'w') as package:
                for name, data in {'VERSION.txt': '3.10.0', 'LICENSE.txt': 'license',
                                   'AUTHORS.txt': 'authors', 'filter/brightness.dll': 'PE fixture'}.items():
                    package.writestr(archive.stem + '/' + name, data)
            output = root / 'extracted'
            output.mkdir()
            with mock.patch.object(packager, 'pe_imports', return_value=['KERNEL32.dll']):
                release = packager.release_plugins(archive, 'objdump', output)
            self.assertEqual(release['version'], '3.10.0')
            self.assertEqual(list(release['plugins']), ['filter/brightness.dll'])
            self.assertEqual((output / 'filter/brightness.dll').read_text(), 'PE fixture')
            with mock.patch.object(packager, 'pe_imports', return_value=['VCRUNTIME140_1D.dll']):
                with self.assertRaisesRegex(ValueError, 'debug CRT'):
                    packager.release_plugins(archive, 'objdump', output)

    def test_frei0r_fallback_only_for_exact_failed_module(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            archive = root / 'frei0r-3.10.0_win64.zip'
            relative = 'filter/pixs0r.dll'
            with zipfile.ZipFile(archive, 'w') as package:
                for name, data in {'VERSION.txt': '3.10.0', 'LICENSE.txt': 'license', 'AUTHORS.txt': 'authors',
                                   'filter/brightness.dll': 'PE fixture', relative: 'broken'}.items():
                    package.writestr(archive.stem + '/' + name, data)
            output = root / 'extracted'
            output.mkdir()
            with mock.patch.object(packager, 'pe_imports', return_value=['KERNEL32.dll']):
                release = packager.release_plugins(archive, 'objdump', output)
                self.assertIn(relative, release['plugins'])
                self.assertEqual(release['builtin_fallbacks'], {})
                digest = release['plugins'][relative]['sha256']
                with mock.patch.dict(packager.FAILED_INITIALIZERS, {relative: digest}):
                    release = packager.release_plugins(archive, 'objdump', output)
                self.assertEqual(set(release['plugins']), {'filter/brightness.dll'})
                self.assertEqual(release['builtin_fallbacks'][relative]['sha256'], digest)

    def test_windows_skill_is_self_contained_without_checkout_symlinks(self):
        with tempfile.TemporaryDirectory(prefix='freej-skill-') as temp:
            root = Path(temp)
            source = root / 'source'
            skill = source / '.agents/skills/freej'
            shutil.copytree(REPO / '.agents/skills/freej', skill,
                            ignore=shutil.ignore_patterns('guide', '__pycache__'))
            # Windows Git may materialize the tracked guide link as plain text.
            (skill / 'guide').write_text('../../../doc')
            (skill / 'scripts/__pycache__').mkdir()
            (skill / 'scripts/__pycache__/local.py').touch()
            shutil.copytree(REPO / 'doc/editor-demo/keynote', source / 'doc/editor-demo/keynote')
            for page in (REPO / 'doc').glob('*.md'):
                shutil.copyfile(page, source / 'doc' / page.name)
            (source / 'CMakeLists.txt').write_text(
                'cmake_minimum_required(VERSION 3.20)\nproject(skill NONE)\n'
                'set(freej_skill "share/doc/freej/skills/freej")\n'
                f'include("{(REPO / "cmake/InstallSkill.cmake").as_posix()}")\n', encoding='utf-8')
            build = root / 'build'
            stage = root / 'stage é 日本'
            subprocess.run(['cmake', '-S', source, '-B', build], check=True, stdout=subprocess.PIPE)
            subprocess.run(['cmake', '--install', build, '--prefix', stage], check=True, stdout=subprocess.PIPE)
            installed = stage / 'share/doc/freej/skills/freej'
            for path in skill.rglob('*'):
                if path.is_file() and path.name != 'guide' and '__pycache__' not in path.parts:
                    self.assertEqual((installed / path.relative_to(skill)).read_bytes(), path.read_bytes())
            for name in ('windows.md', 'editing-guide.md', 'editor-demo/keynote/project.json'):
                self.assertEqual((installed / 'guide' / name).read_bytes(), (REPO / 'doc' / name).read_bytes())
            self.assertFalse(any(p.is_symlink() or p.name == '__pycache__' for p in installed.rglob('*')))

    def test_configured_install_preserves_native_paths_and_runtime_prefix(self):
        with tempfile.TemporaryDirectory(prefix='freej-cmake-') as temp:
            root = Path(temp)
            source = root / 'source é 日本 spaces'
            recorder = source / 'tests/windows/portable-package.py'
            recorder.parent.mkdir(parents=True)
            recorder.write_text('import json,sys\nfrom pathlib import Path\n'
                'Path(__file__).parents[2].joinpath("argv.json").write_text(json.dumps(sys.argv[1:]))\n', encoding='utf-8')
            native = lambda value: str(value).replace('/', '\\') if os.name == 'nt' else str(value)
            values = dict(Python3_EXECUTABLE=native(sys.executable), PROJECT_SOURCE_DIR=native(source),
                FREEJ_WINDOWS_RUNTIME_PREFIX=r'C:\hostedtoolcache\native SDK\日本',
                FREEJ_WINDOWS_OBJDUMP=r'C:\native\tools\objdump.exe', CMAKE_INSTALL_BINDIR='tools 日本 é/bin',
                FREEJ_MOZJS_STAGE=r'C:\native\JS stage', FREEJ_FREI0R_BUNDLE=r'C:\native\frei0r stage',
                FREEJ_WINDOWS_MOZJS_NOTICES=r'C:\native\JS notices', FREEJ_WINDOWS_FREI0R_NOTICES=r'C:\native\frei0r notices',
                PROJECT_VERSION='2.0.0')
            prefix = native(root / 'runtime prefix é 日本 spaces')
            configured = root / 'installed.cmake'
            driver = root / 'configure.cmake'
            script = ''.join('set(' + key + ' [====[' + value + ']====])\n' for key,value in values.items())
            script += 'configure_file([====[' + str(REPO / 'cmake/WindowsPortableInstall.cmake.in') + ']====] [====[' + str(configured) + ']====] @ONLY)\n'
            script += 'set(CMAKE_INSTALL_PREFIX [====[' + prefix + ']====])\ninclude([====[' + str(configured) + ']====])\n'
            driver.write_text(script, encoding='utf-8')
            result = subprocess.run([shutil.which('cmake') or 'cmake', '-P', str(driver)], capture_output=True)
            self.assertEqual(result.returncode, 0, result.stderr.decode(errors='replace'))
            arguments = json.loads((source / 'argv.json').read_text())
            self.assertEqual(arguments, ['stage', '--stage', prefix, '--repo', values['PROJECT_SOURCE_DIR'],
                '--prefix', values['FREEJ_WINDOWS_RUNTIME_PREFIX'], '--objdump', values['FREEJ_WINDOWS_OBJDUMP'],
                '--bindir', values['CMAKE_INSTALL_BINDIR'], '--mozjs', values['FREEJ_MOZJS_STAGE'],
                '--frei0r', values['FREEJ_FREI0R_BUNDLE'], '--mozjs-notices', values['FREEJ_WINDOWS_MOZJS_NOTICES'],
                '--frei0r-notices', values['FREEJ_WINDOWS_FREI0R_NOTICES'], '--version', values['PROJECT_VERSION']])

    def test_windows_pr_scope_and_cancellation(self):
        workflow = yaml.load((REPO / '.github/workflows/windows-build.yml').read_text(), Loader=yaml.BaseLoader)
        self.assertEqual(workflow['concurrency'], {
            'group': 'freej-windows-${{ github.event.pull_request.number || github.run_id }}',
            'cancel-in-progress': "${{ github.event_name == 'pull_request' }}",
        })
        self.assertEqual(workflow['on']['pull_request']['paths'], [
            '**', '!website/**', 'website/live/tests/vector-parity.js',
            'website/live/examples/bolt-washer.svg', '!src/wasm/**',
            '!scripts/*-wasi-web.sh', '!.github/workflows/website.yml',
        ])

    def test_two_required_windows_jobs_and_separate_artifacts(self):
        workflow = yaml.load((REPO / '.github/workflows/windows-build.yml').read_text(), Loader=yaml.BaseLoader)
        self.assertEqual(set(workflow['jobs']), {'windows-probes', 'windows-archive-runtime'})
        build = workflow['jobs']['windows-probes']
        runtime = workflow['jobs']['windows-archive-runtime']
        self.assertNotIn('if', build)
        self.assertNotIn('if', runtime)
        self.assertEqual(runtime['needs'], 'windows-probes')
        self.assertEqual(runtime['runs-on'], 'windows-2025')
        package = next(step for step in build['steps'] if step.get('id') == 'package')
        download = next(step for step in build['steps'] if step.get('id') == 'frei0r-release')
        self.assertTrue(download['uses'].startswith('robinraju/release-downloader@'))
        self.assertEqual(download['with']['repository'], 'dyne/frei0r')
        self.assertEqual(download['with']['latest'], 'true')
        # Actions evaluates the package environment even when the download was skipped.
        self.assertIn("fromJSON(steps.frei0r-release.outputs.downloaded_files || '[]')[0]",
                      package['env']['FREEJ_WINDOWS_FREI0R_RELEASE'])
        self.assertIn('Get-FileHash -LiteralPath $env:FREEJ_WINDOWS_FREI0R_RELEASE', package['run'])
        self.assertLess(build['steps'].index(download), build['steps'].index(package))
        archive = next(step for step in build['steps'] if step.get('id') == 'archive-upload')
        fixtures = next(step for step in build['steps'] if step.get('id') == 'fixture-upload')
        self.assertLess(build['steps'].index(package), build['steps'].index(archive))
        self.assertNotEqual(archive['with']['path'], fixtures['with']['path'])
        self.assertEqual(archive['with']['compression-level'], '0')
        self.assertEqual(archive['with']['if-no-files-found'], 'error')
        self.assertIn('stage-portable-ci.py', package['run'])
        self.assertIn('windows-engine.xml', package['run'])
        installer = next(step for step in build['steps'] if step.get('id') == 'installer')
        self.assertEqual(installer['if'], "github.event_name != 'pull_request'")
        self.assertNotIn('if', package)
        self.assertLess(build['steps'].index(package), build['steps'].index(installer))
        self.assertLess(build['steps'].index(installer), build['steps'].index(archive))
        self.assertIn('-Stage "$build/$name"', installer['run'])
        self.assertEqual(installer['env']['ARCHIVE'], '${{ steps.package.outputs.archive }}')

    def test_runtime_downloads_immutable_ids_without_media_sdk(self):
        workflow = yaml.load((REPO / '.github/workflows/windows-build.yml').read_text(), Loader=yaml.BaseLoader)
        runtime = workflow['jobs']['windows-archive-runtime']
        downloads = [step for step in runtime['steps'] if step.get('uses', '').startswith('actions/download-artifact@')]
        self.assertEqual(len(downloads), 2)
        for step in downloads:
            self.assertEqual(step['uses'], 'actions/download-artifact@37930b1c2abaa49bbe596cd826c3c89aef350131')
            self.assertIn('artifact-ids', step['with'])
            self.assertNotIn('name', step['with'])
        provisioning = '\n'.join(step.get('uses', '') + '\n' + step.get('run', '') for step in runtime['steps'])
        for unexpected in ['setup-msys2', 'build-engine-stages', 'stage-portable-ci', 'cmake --build', 'choco install']:
            self.assertNotIn(unexpected, provisioning)
        smoke = next(step for step in runtime['steps'] if 'portable-smoke.py test' in step.get('run', ''))
        self.assertIn('--expected-sha256 $env:ARCHIVE_SHA256', smoke['run'])
        self.assertEqual(smoke['env']['ARCHIVE_SHA256'], '${{ needs.windows-probes.outputs.sha256 }}')
        self.assertIn('verify-portable-inputs.py', smoke['run'])
        self.assertIn('--expected-source-sha $checkedOut', smoke['run'])
        self.assertNotIn('if', smoke)
        setup = next(step for step in runtime['steps'] if 'test-installer.ps1' in step.get('run', ''))
        self.assertEqual(setup['if'], "github.event_name != 'pull_request'")
        self.assertEqual(setup['env']['INSTALLER_SHA256'], '${{ needs.windows-probes.outputs.installer_sha256 }}')
        upload = next(step for step in runtime['steps'] if step.get('with', {}).get('name') == 'release-windows')
        self.assertLess(runtime['steps'].index(smoke), runtime['steps'].index(setup))
        self.assertLess(runtime['steps'].index(setup), runtime['steps'].index(upload))
        self.assertEqual(upload['if'], "inputs.version != ''")
        self.assertEqual({line.rsplit('/', 1)[-1] for line in upload['with']['path'].splitlines()}, {
            'freej-${{ inputs.version }}-windows-x86_64-setup.exe',
            'windows-setup.sha256',
        })
        native = yaml.load((REPO / '.github/workflows/build.yml').read_text(), Loader=yaml.BaseLoader)
        self.assertTrue(any('test-portable-policy.py' in step.get('run', '') for step in native['jobs']['release-tests']['steps']))

    def test_engine_cache_only_reuses_verified_dependency_stages(self):
        workflow = yaml.load((REPO / '.github/workflows/windows-build.yml').read_text(), Loader=yaml.BaseLoader)
        self.assertNotIn('push', workflow['on'])
        self.assertEqual(workflow['on']['workflow_call']['inputs']['version']['type'], 'string')
        self.assertIn('schedule', workflow['on'])
        self.assertEqual(workflow['jobs']['windows-probes']['env']['FREEJ_BUILD_VERSION'], '${{ inputs.version }}')
        steps = workflow['jobs']['windows-probes']['steps']
        restore, = [s for s in steps if s.get('uses', '').startswith('actions/cache/restore@')]
        save, = [s for s in steps if s.get('uses', '').startswith('actions/cache/save@')]
        build, = [s for s in steps if '-UseStagedEngines:' in s.get('run', '')]
        package, = [s for s in steps if s.get('id') == 'package']
        self.assertIn("github.event_name == 'schedule'", restore['with']['lookup-only'])
        self.assertIn("github.event_name == 'workflow_dispatch'", restore['with']['lookup-only'])
        self.assertNotIn('restore-keys', restore['with'])
        self.assertEqual(restore['with']['key'], save['with']['key'])
        self.assertEqual(restore['with']['path'], save['with']['path'])
        self.assertEqual(restore['with']['path'].splitlines(), [
            '${{ runner.temp }}/fj/mozjs', '${{ runner.temp }}/fj/frei0r',
            '${{ runner.temp }}/fj/engine-stage-manifest.json'])
        self.assertIn("github.ref == 'refs/heads/master'", save['if'])
        self.assertIn("github.event_name != 'pull_request'", save['if'])
        self.assertIn("steps.engine-cache.outputs.cache-hit == 'true'", build['env']['USE_ENGINE_CACHE'])
        self.assertNotIn('if', build)
        self.assertLess(steps.index(restore), steps.index(build))
        self.assertLess(steps.index(build), steps.index(package))
        self.assertLess(steps.index(package), steps.index(save))

    def test_cache_rejects_changed_headers_added_files_and_another_key(self):
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            mozjs, frei0r = root / 'mozjs', root / 'frei0r'
            mozjs.mkdir()
            frei0r.mkdir()
            header = mozjs / 'jsapi.h'
            header.write_bytes(b'locked header')
            (frei0r / 'libfrei0r.a').write_bytes(b'locked archive')
            tool = [sys.executable, str(HERE / 'engine-stage-cache.py')]
            args = ['--work', str(root), '--key']
            subprocess.run([*tool, 'record', *args, 'qualified'], check=True, capture_output=True)
            subprocess.run([*tool, 'verify', *args, 'qualified'], check=True, capture_output=True)
            with self.assertRaises(subprocess.CalledProcessError):
                subprocess.run([*tool, 'verify', *args, 'different'], check=True, capture_output=True)
            (frei0r / 'unexpected.a').touch()
            with self.assertRaises(subprocess.CalledProcessError):
                subprocess.run([*tool, 'verify', *args, 'qualified'], check=True, capture_output=True)
            (frei0r / 'unexpected.a').unlink()
            header.write_bytes(b'changed header')
            with self.assertRaises(subprocess.CalledProcessError):
                subprocess.run([*tool, 'verify', *args, 'qualified'], check=True, capture_output=True)

    def test_suite_matches_windows_test_registrations(self):
        # Configure only the test directory. No Windows binaries are built or run.
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            (root / 'CMakeLists.txt').write_text(f"""
cmake_minimum_required(VERSION 3.20)
project(windows_suite LANGUAGES C CXX)
enable_testing()
set(PROJECT_SOURCE_DIR "{REPO.as_posix()}")
add_executable(freej IMPORTED)
set_target_properties(freej PROPERTIES IMPORTED_LOCATION "${{CMAKE_COMMAND}}")
set(FREEJ_TEST_PWSH "${{CMAKE_COMMAND}}")
set(FREEJ_FIXTURE_FFMPEG "${{CMAKE_COMMAND}}")
add_subdirectory("{HERE.as_posix()}" windows)
get_property(names DIRECTORY "{HERE.as_posix()}" PROPERTY TESTS)
file(WRITE "${{CMAKE_BINARY_DIR}}/names.txt" "${{names}}")
""", encoding='utf-8')
            subprocess.run(['cmake', '-S', root, '-B', root / 'build'], check=True, stdout=subprocess.DEVNULL)
            names = (root / 'build/names.txt').read_text().split(';')
            # The shared mixer test is registered separately in tests/mixer.
            self.maxDiff = None
            self.assertCountEqual(producer.EXPECTED_TESTS, ['mixer-portable', *names])

    def test_suite_requires_every_production_test_and_no_skip(self):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / 'suite.xml'
            root = ET.Element('testsuite')
            cases = [ET.SubElement(root, 'testcase', name=name) for name in sorted(producer.EXPECTED_TESTS)]
            ET.ElementTree(root).write(path)
            self.assertEqual(producer.verify_suite(path)['passed'], 47)
            for result in ('skipped', 'failure', 'error'):
                child = ET.SubElement(cases[0], result)
                ET.ElementTree(root).write(path)
                with self.assertRaisesRegex(ValueError, 'failure/error/skip'):
                    producer.verify_suite(path)
                cases[0].remove(child)
            for name in (cases[1].get('name'), 'unknown-test'):
                cases[0].set('name', name)
                ET.ElementTree(root).write(path)
                with self.assertRaisesRegex(ValueError, 'identities'):
                    producer.verify_suite(path)
            root.remove(cases[0])
            ET.ElementTree(root).write(path)
            with self.assertRaisesRegex(ValueError, 'identities'):
                producer.verify_suite(path)

    def test_cache_paths_survive_comments_blank_lines_and_drive_colons(self):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / 'CMakeCache.txt'
            path.write_text('# CMake cache\n\n// selected JS stage\nFREEJ_MOZJS_STAGE:PATH=C:/SDK/engine 日本 é\n'
                            '\n// command\nCMAKE_COMMAND:INTERNAL=C:/Tools/cmake.exe\nEMPTY:STRING=\n', encoding='utf-8')
            self.assertEqual(producer.cache_values(path), dict(FREEJ_MOZJS_STAGE='C:/SDK/engine 日本 é',
                             CMAKE_COMMAND='C:/Tools/cmake.exe', EMPTY=''))

    def fixture_transport(self, root):
        package, fixtures = root / 'package', root / 'fixtures'
        package.mkdir(); fixtures.mkdir()
        archive = 'freej-2.0.0-windows-x86_64.zip'
        # Actions wraps our ZIP as an inert file in an outer ZIP. The consumer
        # must compare our inner bytes, separately from the service digest.
        with zipfile.ZipFile(package / archive, 'w') as zipped:
            zipped.writestr('freej-2.0.0-windows-x86_64/manifest.json', '{}')
        digest = transport.sha(package / archive)
        (fixtures / 'media.mkv').write_bytes(b'separate media fixture')
        (fixtures / 'fixture-delivery.json').write_text(json.dumps(dict(files={'media.mkv':transport.sha(fixtures / 'media.mkv')})))
        fixture_digest = transport.sha(fixtures / 'fixture-delivery.json')
        (package / (archive + '.sha256')).write_text(digest + '  ' + archive + '\n')
        (package / 'delivery.json').write_text(json.dumps(dict(archive=archive, archive_sha256=digest,
            fixture_manifest_sha256=fixture_digest, source_sha='fixture-source')))
        return package, fixtures, archive, digest, fixture_digest

    def test_inert_nested_zip_survives_outer_artifact_transfer(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            values = self.fixture_transport(root)
            package, fixtures, archive, digest, fixture_digest = values
            outer = root / 'actions-artifact.zip'
            with zipfile.ZipFile(outer, 'w') as zipped:
                for path in package.iterdir():
                    zipped.write(path, path.name)
            downloaded = root / 'download'
            with zipfile.ZipFile(outer) as zipped:
                zipped.extractall(downloaded)
            self.assertNotEqual(transport.sha(outer), digest)
            result = transport.verify(downloaded, fixtures, archive, digest, fixture_digest)
            self.assertEqual(result['archive_sha256'], digest)

    def test_independent_digest_rejects_replaced_zip_even_with_new_sidecar(self):
        with tempfile.TemporaryDirectory() as temp:
            values = self.fixture_transport(Path(temp))
            package, fixtures, archive, digest, fixture_digest = values
            (package / archive).write_bytes(b'replaced archive')
            (package / (archive + '.sha256')).write_text(transport.sha(package / archive) + '  ' + archive)
            with self.assertRaisesRegex(AssertionError, 'producer job output'):
                transport.verify(*values)

    def test_fixture_change_is_rejected(self):
        with tempfile.TemporaryDirectory() as temp:
            values = self.fixture_transport(Path(temp))
            (values[1] / 'media.mkv').write_bytes(b'changed')
            with self.assertRaisesRegex(AssertionError, 'fixture files differ'):
                transport.verify(*values)

    def test_intact_package_from_a_different_source_revision_is_rejected(self):
        with tempfile.TemporaryDirectory() as temp:
            values = self.fixture_transport(Path(temp))
            with self.assertRaisesRegex(AssertionError, 'source revision differs'):
                transport.verify(*values, expected_source_sha='other-source')


if __name__ == '__main__':
    unittest.main(verbosity=2)
