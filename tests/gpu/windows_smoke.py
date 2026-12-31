"""Discriminate incomplete, altered and ignored-option installed receipts."""
import copy
import importlib.util
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.dont_write_bytecode = True
spec = importlib.util.spec_from_file_location('portable_smoke', Path(__file__).resolve().parents[1] / 'windows/portable-smoke.py')
smoke = importlib.util.module_from_spec(spec)
spec.loader.exec_module(smoke)
captured_pcm = lambda prefix: smoke.captured_cpu(prefix, expect_audio=True)


class SmokeControls(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix='freej-gpu-smoke-')
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        self.prefix = self.root / 'capture'
        self.prefix.with_suffix('.json').write_text(json.dumps(dict(width=2, height=1, pixel_format='RGBA8',
            audio_format='float32-native', sample_rate=48000, channels=1)))
        self.prefix.with_suffix('.csv').write_text('clock_us,base_us,second_us\n0,0,0\n40000,40000,40000\n80000,80000,80000\n')
        self.prefix.with_suffix('.rgba').write_bytes(bytes(range(24)))
        self.prefix.with_suffix('.f32').write_bytes(b'\x00\x00\x80\x3f'*3)

    def test_valid_capture(self):
        record = captured_pcm(self.prefix)
        self.assertEqual(smoke.compare_cpu(record, record), 3)

    def test_missing_frame_rejected(self):
        self.prefix.with_suffix('.rgba').write_bytes(b'')
        with self.assertRaisesRegex(AssertionError, 'incomplete'):
            captured_pcm(self.prefix)

    def test_missing_audio_rejected(self):
        self.prefix.with_suffix('.f32').write_bytes(b'')
        with self.assertRaisesRegex(AssertionError, 'Primary sound'):
            captured_pcm(self.prefix)

    def test_mutated_pixels_rejected(self):
        reference = captured_pcm(self.prefix)
        actual = copy.deepcopy(reference)
        actual['frames'][(40000,40000)] = 'changed'
        with self.assertRaisesRegex(AssertionError, 'changed CPU pixels'):
            smoke.compare_cpu(reference, actual)

    def test_mutated_audio_rejected(self):
        reference = captured_pcm(self.prefix)
        actual = copy.deepcopy(reference)
        actual['audio_sha256'] = 'changed'
        with self.assertRaisesRegex(AssertionError, 'primary sound'):
            smoke.compare_cpu(reference, actual)

    def test_ignored_driver_option_rejected(self):
        # A binary printing plausible tokens but returning success for a forced
        # unavailable driver must fail the exact production subprocess gate.
        output = b'GPU startup: presentation=vulkan,direct3d12,direct3d11 requested=auto used=cpu reason=off reason=unavailable draw=unverified requested=vulkan'
        def fake(args, **kwargs):
            return subprocess.CompletedProcess(args, 2 if '--unknown' in args else 0, output, b'')
        with patch.object(smoke.subprocess, 'run', side_effect=fake):
            with self.assertRaises(AssertionError):
                smoke.gpu_diagnostics(Path('freej.exe'), self.root, {}, self.root)

    def test_known_silence_is_explicit(self):
        metadata = json.loads(self.prefix.with_suffix('.json').read_text())
        metadata['channels'] = 0
        metadata['sample_rate'] = 0
        self.prefix.with_suffix('.json').write_text(json.dumps(metadata))
        self.prefix.with_suffix('.f32').write_bytes(b'')
        self.assertEqual(len(smoke.captured_cpu(self.prefix, expect_audio=False)['frames']), 3)
        with self.assertRaisesRegex(AssertionError, 'Primary sound'):
            captured_pcm(self.prefix)


if __name__ == '__main__':
    unittest.main()
