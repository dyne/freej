"""Synthetic controls for the local reference identity contract; no private assets."""
import copy
import importlib.util
import json
from pathlib import Path
import subprocess
import tempfile
import unittest
import zipfile
import sys

module = importlib.util.spec_from_file_location('reference_workload', Path(__file__).with_name('reference-workload.py'))
workload = importlib.util.module_from_spec(module)
module.loader.exec_module(workload)


class ReferenceIdentity(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix='reference-identity-')
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.source = self.root / 'source'
        self.source.mkdir()
        subprocess.run(['git', 'init', '-q', str(self.source)], check=True)
        (self.source / 'source.txt').write_text('synthetic source\n')
        subprocess.run(['git', '-C', str(self.source), 'add', 'source.txt'], check=True)
        subprocess.run(['git', '-C', str(self.source), '-c', 'user.name=Fixture',
                        '-c', 'user.email=fixture@example.invalid', 'commit', '-qm', 'fixture'], check=True)
        self.archive = self.root / 'fixture.zip'
        self.original = b'// synthetic choreography, never the supplied project\nrun(0);\n'
        with zipfile.ZipFile(self.archive, 'w') as archive:
            archive.writestr('splash.js', self.original)
            archive.writestr('cues.csv', 'seconds,frame_60fps\n0,0\n0.5,30\n10,600\n')
        self.brief = self.root / 'brief.txt'
        self.brief.write_text('synthetic workload specification\n')
        self.show = self.root / 'show.js'
        self.header = b'const fps=30, live=0, showFps=0;\nconst luma=[' + b','.join([b'42'] * 5120) + b'];\n'
        self.show.write_bytes(self.header + self.original)
        self.media = self.root / 'media.rgb'
        self.media.write_bytes(b'\x11\x22\x33')
        self.sdk = self.root / 'sdk.txt'
        self.sdk.write_text('synthetic SDK provenance\n')
        self.binary = self.root / 'freej'
        self.binary.write_text('#!' + sys.executable + '\n'
            'import hashlib,json,pathlib,sys\n'
            'if sys.argv[1:]==["--gpu-info"]:\n'
            ' print("GPU compiled=none used=cpu reason=compiled-out",file=sys.stderr)\n'
            'elif sys.argv[1:]==["edit","capabilities","--json"]:\n'
            ' print(json.dumps({"executable_sha256":hashlib.sha256(pathlib.Path(__file__).read_bytes()).hexdigest(),'
            '"frei0r_inventory":{"bundle":{"archive_sha256":hashlib.sha256(pathlib.Path(__file__).with_name("sdk.txt").read_bytes()).hexdigest()},'
            '"plugins":[{"canonical_id":"sobel","registered":True}]}}))\n'
            'else: sys.exit(2)\n')
        self.binary.chmod(0o700)
        self.build = self.root / 'build'
        self.build.mkdir()
        (self.build / 'CMakeCache.txt').write_text(
            'CMAKE_HOME_DIRECTORY:INTERNAL=' + str(self.source) + '\n'
            'CMAKE_BUILD_TYPE:STRING=Release\nFREEJ_NATIVE_PROFILE:STRING=static\n'
            'FREEJ_FREI0R_BACKEND_RESOLVED:INTERNAL=BUNDLE\n')
        self.spec = {'schema': 1,
            'archive': {'path': str(self.archive), 'sha256': workload.digest(self.archive.read_bytes()),
                        'script_member': 'splash.js', 'cues_member': 'cues.csv'},
            'brief': {'path': str(self.brief), 'sha256': workload.digest(self.brief.read_bytes())},
            'scripts': [{'id': 'literal30', 'path': str(self.show), 'quality': 'full-quality',
                         'origin': 'archive-generated', 'adapter': 'literal'}],
            'media': [{'id': 'synthetic', 'path': str(self.media), 'origin': 'synthetic',
                       'generator_files': [str(self.brief)]}],
            'executables': [{'id': 'fixture', 'path': str(self.binary), 'build_binary': str(self.binary),
                             'build_dir': str(self.build), 'source': str(self.source),
                             'origin': 'clean-build', 'sdk_files': [str(self.sdk)]}],
            'unknowns': {key: {'value': None, 'reason': 'synthetic test; unavailable'}
                         for key in ('native_windows', 'original_desktop', 'physical_gpu')}}

    def test_round_trip_and_clock(self):
        manifest = workload.create(self.spec)
        workload.verify(json.loads(json.dumps(manifest)))
        script = manifest['identity']['scripts'][0]
        self.assertTrue(script['original_suffix'])
        self.assertEqual(script['clock']['frames'], 300)
        self.assertEqual(script['clock']['endpoint'], 'exclusive')
        self.assertEqual(len(manifest['identity']['archive']['members']), 2)
        self.assertIn('compiled=none', manifest['identity']['executables'][0]['gpu_info'])

    def test_each_linux_adapter_keeps_exact_suffix(self):
        for adapter in ('linux-id', 'linux-srcalpha'):
            with self.subTest(adapter=adapter):
                self.spec['scripts'][0]['adapter'] = adapter
                self.show.write_bytes(workload.ADAPTERS[adapter] + self.header + self.original)
                workload.verify(workload.create(self.spec))

    def test_changed_script_rejected(self):
        manifest = workload.create(self.spec)
        self.show.write_bytes(self.show.read_bytes() + b'// changed\n')
        with self.assertRaisesRegex(ValueError, 'suffix changed'):
            workload.verify(manifest)

    def test_changed_luma_rejected(self):
        manifest = workload.create(self.spec)
        self.show.write_bytes(self.show.read_bytes().replace(b'42', b'43', 1))
        with self.assertRaisesRegex(ValueError, 'identity changed'):
            workload.verify(manifest)

    def test_incomplete_manifest_rejected(self):
        manifest = workload.create(self.spec)
        del manifest['identity']['executables'][0]['sdk']
        with self.assertRaisesRegex(ValueError, 'incomplete'):
            workload.verify(manifest)

    def test_stale_binary_rejected(self):
        manifest = workload.create(self.spec)
        self.binary.write_text(self.binary.read_text() + '# rebuilt\n')
        with self.assertRaisesRegex(ValueError, 'identity changed'):
            workload.verify(manifest)

    def test_staged_binary_must_match_build(self):
        other = self.root / 'other-freej'
        other.write_bytes(b'different build')
        self.spec['executables'][0]['build_binary'] = str(other)
        with self.assertRaisesRegex(ValueError, 'differs from declared build'):
            workload.create(self.spec)

    def test_reduced_play_cannot_claim_full_quality(self):
        self.spec['scripts'][0]['origin'] = 'launcher-play'
        with self.assertRaisesRegex(ValueError, 'Play cannot be full quality'):
            workload.create(self.spec)

    def test_live_header_cannot_claim_full_quality(self):
        self.show.write_bytes(self.show.read_bytes().replace(b'live=0', b'live=1'))
        with self.assertRaisesRegex(ValueError, 'indexed, unreduced header'):
            workload.create(self.spec)

    def test_reducing_prefix_cannot_claim_full_quality(self):
        self.show.write_bytes(b'const vectorScale=0.25;\n' + self.show.read_bytes())
        with self.assertRaisesRegex(ValueError, 'indexed, unreduced header'):
            workload.create(self.spec)

    def test_reduced_play_is_separate(self):
        reduced = self.root / 'play.js'
        reduced.write_bytes(b'// synthetic reduced wall-clock control\n')
        self.spec['scripts'].append({'id': 'play', 'path': str(reduced), 'quality': 'reduced-play',
                                     'origin': 'launcher-play', 'adapter': 'literal'})
        result = workload.create(self.spec)
        self.assertEqual(result['identity']['scripts'][1]['clock']['kind'], 'wall-clock/adaptive')
        self.assertFalse(result['identity']['scripts'][1]['original_suffix'])

    def test_changed_archive_and_brief_rejected(self):
        for kind, path in (('archive', self.archive), ('brief', self.brief)):
            with self.subTest(kind=kind):
                original = path.read_bytes()
                path.write_bytes(original + b'changed')
                with self.assertRaisesRegex(ValueError, kind + ' digest changed'):
                    workload.create(self.spec)
                path.write_bytes(original)

    def test_incomplete_luma_rejected(self):
        self.show.write_bytes(self.show.read_bytes().replace(b'42,', b'', 1))
        with self.assertRaisesRegex(ValueError, 'incomplete luminance'):
            workload.create(self.spec)

    def test_wrong_build_source_rejected(self):
        cache = self.build / 'CMakeCache.txt'
        cache.write_text(cache.read_text().replace(str(self.source), str(self.root)))
        with self.assertRaisesRegex(ValueError, 'another source'):
            workload.create(self.spec)

    def test_untracked_deliverable_invalidates_candidate(self):
        manifest = workload.create(self.spec)
        (self.source / 'new.py').write_text('untracked deliverable\n')
        with self.assertRaisesRegex(ValueError, 'identity changed'):
            workload.verify(manifest)

    def test_missing_unknown_or_media_is_incomplete(self):
        spec = copy.deepcopy(self.spec)
        spec['media'] = []
        with self.assertRaisesRegex(ValueError, 'missing media'):
            workload.create(spec)
        del self.spec['unknowns']['native_windows']
        with self.assertRaises(KeyError):
            workload.create(self.spec)


if __name__ == '__main__':
    unittest.main(verbosity=2)
