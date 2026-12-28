"""Discriminating tiny lossless fixtures for the independent frame oracle."""
import importlib.util
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

module = importlib.util.spec_from_file_location('reference_frames', Path(__file__).with_name('reference-frames.py'))
oracle = importlib.util.module_from_spec(module)
module.loader.exec_module(oracle)


class ReferenceFrames(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix='reference-frames-')
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.assertIsNotNone(shutil.which('ffmpeg'), 'existing ffmpeg is required')
        self.assertIsNotNone(shutil.which('ffprobe'), 'existing ffprobe is required')
        self.width = self.height = 8
        self.first = bytes(component for y in range(8) for x in range(8)
                           for component in (20 + x, 40 + y, 100, 255))
        self.last = b''.join(bytes((2,9,20,255) if y in (0,6,7) else (60+x,80+y,120,255))
                             for y in range(8) for x in range(8))
        self.opening = self.root / 'opening.rgb'
        self.opening.write_bytes(bytes(value for index,value in enumerate(self.first) if index % 4 != 3))

    def encode(self, name, frames, fps):
        path = self.root / name
        result = subprocess.run(['ffmpeg', '-v', 'error', '-f', 'rawvideo', '-pix_fmt', 'rgba',
            '-s', '8x8', '-framerate', str(fps), '-i', '-', '-an', '-c:v', 'ffv1', '-pix_fmt', 'bgra',
            '-threads', '1', str(path)], input=b''.join(frames), capture_output=True, timeout=15)
        self.assertEqual(result.returncode, 0, result.stderr.decode(errors='replace'))
        return path

    def compare(self, first, second, name='comparison', opening=None, **options):
        return oracle.compare_movies(first, second, opening or self.opening, self.root/name,
            width=8, height=8, duration=1, low_fps=2, high_fps=4, top=1, bottom=2, **options)

    def probe(self):
        return {'streams':[{'codec_name':'ffv1','pix_fmt':'bgra','width':8,'height':8,
                            'avg_frame_rate':'2/1','time_base':'1/1000','nb_read_frames':'2'}],
                'format':{'duration':'1.000'},
                'frames':[{'pts':0,'width':8,'height':8},{'pts':500,'width':8,'height':8}]}

    def test_lossless_round_trip_all_common_frames_and_clock(self):
        first = self.encode('low.mkv', [self.first,self.last], 2)
        second = self.encode('high.mkv', [self.first,self.first,self.last,self.last], 4)
        result = self.compare(first,second)
        self.assertEqual(result['summary']['common_frames'],2)
        self.assertEqual(result['summary']['max_error'],0)
        self.assertEqual(len(result['frames_high']),4)
        self.assertEqual(result['terminal']['low']['full_width_dark_rows'],[0,6,7])
        self.assertEqual(result['streams'][1]['last_pts'],'3/4')
        self.assertTrue((self.root/'comparison/paired-common.png').is_file())
        self.assertTrue((self.root/'comparison/absolute-difference-common.png').is_file())

    def test_changed_shared_pixel_is_a_frame_mismatch(self):
        first = self.encode('low.mkv',[self.first,self.last],2)
        changed = bytearray(self.last); changed[(3*8+4)*4+2] += 7
        second = self.encode('high.mkv',[self.first,self.first,changed,self.last],4)
        with self.assertRaisesRegex(oracle.FrameMismatch,'decoded pictures differ'):
            self.compare(first,second)
        report = json.loads((self.root/'comparison/report.json').read_text())
        self.assertEqual(report['status'],'frame-mismatch')
        self.assertEqual(report['summary']['outside_limit_channels'],1)
        self.assertEqual(report['summary']['worst'],dict(x=4,y=3,channel=2,reference=120,actual=127,
            difference=7,low_index=1,high_index=2))

    def test_equal_videos_cannot_replace_the_opening_oracle(self):
        first = self.encode('low.mkv',[self.first,self.last],2)
        second = self.encode('high.mkv',[self.first,self.first,self.last,self.last],4)
        bad = self.root/'black.rgb'; bad.write_bytes(bytes(8*8*3))
        with self.assertRaisesRegex(oracle.FrameMismatch,'decoded pictures differ'):
            self.compare(first,second,opening=bad)
        report = json.loads((self.root/'comparison/report.json').read_text())
        self.assertEqual(report['failures'][0]['id'],'opening-reference')

    def test_exact_full_width_margin_rows(self):
        self.assertEqual(oracle.check_bands(self.last,8,8,1,2)['top'],1)
        changed = bytearray(self.last); changed[7*4] += 1
        with self.assertRaisesRegex(oracle.FrameMismatch,'margin rows differ'):
            oracle.check_bands(changed,8,8,1,2)
        with self.assertRaisesRegex(oracle.FrameMismatch,'margin rows differ'):
            oracle.check_bands(self.last,8,8,2,2)

    def test_dimensions_cadence_count_and_codec_are_independent_gates(self):
        for field,value,marker in [('width',16,'dimensions'),('avg_frame_rate','3/1','cadence'),
                                   ('nb_read_frames','3','frame count'),('codec_name','h264','lossless')]:
            with self.subTest(field=field):
                info = self.probe(); info['streams'][0][field] = value
                with self.assertRaisesRegex(oracle.FrameMismatch,marker):
                    oracle.validate_probe(info,8,8,2,1)

    def test_endpoint_exclusion_and_indexed_clock(self):
        for last,marker in [(1000,'exclusive endpoint'),(0,'strictly increasing'),
                            (501,'indexed media clock'),(510,'indexed media clock')]:
            with self.subTest(last=last):
                info=self.probe();info['frames'][1]['pts']=last
                with self.assertRaisesRegex(oracle.FrameMismatch,marker):
                    oracle.validate_probe(info,8,8,2,1)

    def test_fractional_duration_requires_integral_samples(self):
        info=self.probe()
        info['streams'][0]['avg_frame_rate']='20/1'
        info['format']['duration']='0.100'
        info['frames'][1]['pts']=50
        self.assertEqual(oracle.validate_probe(info,8,8,20,oracle.Fraction(1,10))['frames'],2)
        for duration in [oracle.Fraction(1,30),0,-1]:
            with self.subTest(duration=duration):
                with self.assertRaisesRegex(oracle.FrameMismatch,'integral sample count'):
                    oracle.validate_probe(info,8,8,20,duration)

    def test_alpha_and_hidden_rgb_are_compared(self):
        first=bytes((99,33,22,0));second=bytes((100,33,22,0))
        result=oracle.metrics(first,second,1)
        self.assertEqual(result['outside_limit_channels'],1)
        self.assertEqual(result['worst']['channel'],0)
        result=oracle.metrics(first,bytes((99,33,22,1)),1)
        self.assertEqual(result['worst']['channel'],3)

    def test_bgr0_does_not_claim_stored_alpha(self):
        info=self.probe()
        self.assertEqual(oracle.validate_probe(info,8,8,2,1)['alpha_scope'],'stored alpha')
        info['streams'][0]['pix_fmt']='bgr0'
        self.assertIn('source alpha not stored',oracle.validate_probe(info,8,8,2,1)['alpha_scope'])

    def test_metrics_and_difference_image_reject_a_corrupted_channel(self):
        reference=self.root/'reference.png';actual=self.root/'actual.png'
        oracle.png(reference,8,8,self.first)
        changed=bytearray(self.first);changed[9]=200
        oracle.png(actual,8,8,changed)
        with self.assertRaisesRegex(oracle.FrameMismatch,'contact sheet pixels differ'):
            oracle.compare_images(reference,actual,self.root/'images')
        metrics=json.loads((self.root/'images/metrics.json').read_text())
        self.assertEqual(metrics['different_channels'],1)
        self.assertEqual(metrics['worst']['x'],2)
        self.assertTrue((self.root/'images/absolute-difference.png').is_file())

    def test_tool_failure_has_a_distinct_exit_status(self):
        bad=self.root/'bad.mkv';bad.write_bytes(b'not a movie')
        result=subprocess.run([sys.executable,'-B',str(Path(__file__).with_name('reference-frames.py')),
            'movies','--first',str(bad),'--second',str(bad),'--opening-rgb',str(self.opening),
            '--output',str(self.root/'tool-failure')],capture_output=True,timeout=10)
        self.assertEqual(result.returncode,2)
        self.assertIn(b'tool-failure:',result.stderr)
        self.assertEqual(json.loads((self.root/'tool-failure/report.json').read_text())['status'],'tool-failure')

    def test_missing_tool_is_not_a_picture_mismatch(self):
        first=self.encode('low.mkv',[self.first,self.last],2)
        second=self.encode('high.mkv',[self.first,self.first,self.last,self.last],4)
        with self.assertRaises(oracle.ToolFailure):
            self.compare(first,second,ffprobe=str(self.root/'missing-ffprobe'))

    def test_extra_decoder_frames_fail_and_owned_process_settles(self):
        path=self.encode('extra.mkv',[self.first,self.last],2)
        with self.assertRaisesRegex(oracle.FrameMismatch,'extra frames'):
            with oracle.decoded(path,'ffmpeg',self.root/'decode.log') as process:
                oracle.read_frame(process,len(self.first))
        self.assertIsNotNone(process.poll())

    def test_short_decoder_output_is_tool_failure_and_settles(self):
        path=self.encode('short.mkv',[self.first],2)
        with self.assertRaisesRegex(oracle.ToolFailure,'complete expected frame'):
            with oracle.decoded(path,'ffmpeg',self.root/'decode.log') as process:
                oracle.read_frame(process,len(self.first)*2)
        self.assertIsNotNone(process.poll())


if __name__ == '__main__':
    unittest.main(verbosity=2)
