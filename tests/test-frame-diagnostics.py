"""Synthetic accounting and normal-show parity; never compare host timings."""
import importlib.util
import datetime
import copy
import argparse
import json
import os
from pathlib import Path
import shutil
import signal
import subprocess
import sys
import tempfile
import unittest

arguments = argparse.ArgumentParser()
arguments.add_argument('freej'); arguments.add_argument('driver'); arguments.add_argument('section', choices=['unit', 'show'])
arguments.add_argument('--cairo', choices=['0', '1'], required=True)
arguments.add_argument('--renderer', required=True)
arguments.add_argument('--backend', required=True)
arguments.add_argument('--platform', required=True)
arguments.add_argument('--plugin', type=Path)
configuration = arguments.parse_args()
freej, driver, section = configuration.freej, configuration.driver, configuration.section
has_cairo = configuration.cairo == '1'
filter_name = 'Invert0r' if configuration.backend == 'BUNDLE' else 'brightness' if configuration.plugin else None
sys.argv = [sys.argv[0]]
spec = importlib.util.spec_from_file_location('diagnostics', Path(__file__).with_name('frame-diagnostics.py'))
parser = importlib.util.module_from_spec(spec)
spec.loader.exec_module(parser)


class Diagnostics(unittest.TestCase):
    def setUp(self):
        evidence = os.environ.get('FREEJ_DIAGNOSTICS_EVIDENCE')
        if evidence:
            Path(evidence).mkdir(parents=True, exist_ok=True)
            self.root = Path(tempfile.mkdtemp(prefix=self._testMethodName + '-', dir=evidence))
        else:
            self.temp = tempfile.TemporaryDirectory(prefix='frame-diagnostics-', dir=Path.cwd())
            self.addCleanup(self.temp.cleanup)
            self.root = Path(self.temp.name)
        self.serial = 0
        self.env = {**os.environ, 'SDL_VIDEODRIVER': 'dummy', 'SDL_AUDIODRIVER': 'dummy', 'FREEJ_TEST_STATS_CLOCK': 'step'}
        if configuration.plugin:
            # Use the existing DIRECTORY-profile reference fixture loader.
            home = self.root / 'home'
            plugins = home / '.freej/plugins'; plugins.mkdir(parents=True)
            shutil.copyfile(configuration.plugin.resolve(), plugins / 'brightness.so')
            self.env['HOME'] = str(home)
        (self.root / 'capabilities.json').write_text(json.dumps(dict(cairo=has_cairo, renderer=configuration.renderer,
          backend=configuration.backend, filter=filter_name, plugin=str(configuration.plugin) if configuration.plugin else None), indent=2) + '\n')

    def run_command(self, command, status=0):
        result = subprocess.run(command, cwd=self.root, env=self.env, capture_output=True, timeout=40)
        self.serial += 1
        prefix = self.root / ('command-' + str(self.serial))
        prefix.with_suffix('.stdout').write_bytes(result.stdout)
        prefix.with_suffix('.stderr').write_bytes(result.stderr)
        prefix.with_suffix('.json').write_text(json.dumps(dict(command=command, cwd=str(self.root), exit=result.returncode,
          observed_at=datetime.datetime.now(datetime.timezone.utc).isoformat()), indent=2) + '\n')
        self.assertEqual(result.returncode, status, (command, result.stderr[-2500:]))
        return result

    def script(self, callback=False):
        self.show = self.root / 'show.js'
        drawing = ('''v.draw(g=>{g.clear(); g.beginPath(); g.moveTo(0,0); g.lineTo(15,15); g.setLineWidth(2); g.stroke(255,60,30,255);});'''
                   if has_cairo else 'v.draw(g=>g.clear(0xff3c1eff));')
        layer = 'VectorLayer' if has_cairo else 'GeometryLayer'
        self.show.write_text('const v=new ' + layer + '''(16,16); add_layer(v); v.set_blit("SRCALPHA"); v.start();
''' + ('on_show_frame(()=>{' + drawing + '});' if callback else 'for(let i=0;i<3;i++){' + drawing + 'run(0);}'))
        self.output = self.root / 'show.mkv'
        return ['edit', 'render', '--show', str(self.show), '--size', '16', '16', '--fps', '30', '--duration', '1/10', '-o', str(self.output), '--json']

    def test_synthetic_trace_and_negative_controls(self):
        trace = self.root / 'trace.jsonl'
        self.run_command([driver, 'trace', str(trace)])
        result = parser.validate(trace)
        self.assertEqual([f['id'] for f in result['frames']], [0, 1, 2])
        self.assertTrue(all(f['complete'] for f in result['frames']))
        self.assertEqual(result['frames'][1]['exclusive_ns']['filter'], 3)
        self.assertEqual(result['frames'][1]['exclusive_ns']['queue_wait'], 2)
        self.assertGreater(len({s['lane'] for s in result['spans']}), 1)
        records = [json.loads(line) for line in trace.read_text().splitlines()]
        records[2]['exclusive_ns']['filter'] += 1
        corrupt = self.root / 'bad-billing.jsonl'
        corrupt.write_text(''.join(json.dumps(r) + '\n' for r in records))
        with self.assertRaisesRegex(ValueError, 'exclusive'):
            parser.validate(corrupt)
        missing = self.root / 'missing-summary.jsonl'
        missing.write_text('{}\n')
        with self.assertRaises(ValueError):
            parser.validate(missing)

    def test_disabled_allocation_and_wide_options(self):
        self.run_command([driver, 'disabled'])
        self.run_command([driver, 'wide'])
        self.run_command([driver, 'paths'])

    def test_parser_corruptions(self):
        trace = self.root / 'valid.jsonl'
        self.run_command([driver, 'trace', str(trace)])
        parser.validate(trace)
        original = [json.loads(line) for line in trace.read_text().splitlines()]
        outcomes = []
        def mutate(name, change, records=original):
            data = copy.deepcopy(records); change(data)
            path = self.root / (name + '.jsonl')
            path.write_text(''.join(json.dumps(r) + '\n' for r in data))
            rejected, reason = False, None
            try:
                parser.validate(path)
            except (ValueError, KeyError) as error:
                rejected, reason = True, str(error)
            outcomes.append(dict(name=name, rejected=rejected, reason=reason))
            (self.root / 'corruption-results.json').write_text(json.dumps(outcomes, indent=2) + '\n')
            with self.subTest(corruption=name):
                self.assertTrue(rejected, 'parser accepted corrupted evidence')
        def orphan(data):
            spans = [r for r in data if r['type'] == 'span']
            span = copy.deepcopy(spans[-1]); span.update(id=len(spans)+1, parent=0, frame=999, end_frame=999,
              begin_ns=100, end_ns=100, begin_order=100, end_order=101)
            data.insert(-1, span)
        mutate('orphan', orphan)
        mutate('missing-renderer', lambda d: d[0].pop('renderer'))
        mutate('unsupported-draw-count', lambda d: d[-1]['backend_work'].update(draw_passes=1))
        mutate('negative-source-frame', lambda d: next(r for r in d if r['type'] == 'span').update(source_frame=-1))
        mutate('fabricated-native-call', lambda d: next(r for r in d if r['type'] == 'span')['counts'].update(calls=1))
        mutate('termination', lambda d: d[-1].update(termination='unknown-value'))
        def reattribute(data):
            frame = next(r for r in data if r['type'] == 'frame' and r['id'] == 1)
            for record in [frame, data[-1]]:
                record['exclusive_ns']['native_callback'] -= 1
                record['exclusive_ns']['js_residual'] += 1
        mutate('reattribution', reattribute)
        mutate('parent', lambda d: next(r for r in d if r['type'] == 'span' and r['parent']) .update(parent=0))
        self.run_command([driver, 'overflow', str(trace)])
        overflow = [json.loads(line) for line in trace.read_text().splitlines()]
        mutate('dropped-frame-orphan', lambda d: next(r for r in d if r['type'] == 'span').update(frame=3, end_frame=3), overflow)

    def test_failed_write(self):
        if not Path('/dev/full').exists():
            self.skipTest('local failed-write device fixture unavailable')
        self.run_command([driver, 'failed-write'])

    def test_mixed_composition(self):
        trace = self.root / 'mixed.jsonl'
        self.run_command([driver, 'mixed', str(trace)])
        result = parser.validate(trace)
        first, second, tail = result['frames']
        self.assertEqual(first['upload_cache_hits'], 1)
        self.assertEqual((second['compositor'], second['presenter']), ('cpu', 'vulkan'))
        self.assertEqual(second['source_size'], [640, 400])
        self.assertEqual(second['cpu_filter_calls'], 1)
        self.assertNotIn('compositor', tail)
        self.assertEqual(result['summary']['backend_work']['fallbacks'], 1)

    def test_synthetic_overflow(self):
        trace = self.root / 'overflow.jsonl'
        self.run_command([driver, 'overflow', str(trace)])
        result = parser.validate(trace)
        self.assertEqual(result['summary']['dropped_samples'], 1)
        frame = result['frames'][1]
        self.assertTrue(frame['complete'])
        self.assertFalse(frame['detail_complete'])
        self.assertEqual(frame['exclusive_ns']['filter'], 3)
        self.assertEqual(frame['counts']['bytes'], 64)

    def test_export_pixels_stdout_and_stages(self):
        command = self.script()
        ffmpeg = os.environ.get('FREEJ_DIAGNOSTICS_FFMPEG') or shutil.which('ffmpeg')
        self.assertTrue(ffmpeg, 'FFmpeg fixture prerequisite')
        def decode():
            return self.run_command([ffmpeg, '-v', 'error', '-i', str(self.output), '-f', 'rawvideo', '-pix_fmt', 'rgb24', '-threads', '1', '-']).stdout
        disabled = self.run_command([freej, *command])
        expected = decode(); self.output.unlink()
        trace = self.root / 'stats.jsonl'
        enabled = self.run_command([freej, '--frame-stats=' + str(trace), *command])
        self.assertEqual(enabled.stdout, disabled.stdout)
        self.assertEqual(decode(), expected)
        self.assertEqual(len(expected), 3 * 16 * 16 * 3)
        self.assertGreater(len(set(expected)), 1, 'pixel oracle is not a blank frame')
        result = parser.validate(trace)
        self.assertEqual(result['header']['clock'], 'injected')
        self.assertEqual(result['header']['renderer'], configuration.renderer)
        self.assertEqual(len(result['frames']), 4)
        stages = {s['stage'] for s in result['spans']}
        expected = {'native_callback', 'blend', 'queue_wait', 'queue_work', 'writer'}
        if has_cairo:
            expected |= {'raster', 'conversion'}
        self.assertTrue(expected <= stages, stages)
        self.assertTrue(any(s['counts']['bytes'] is not None for s in result['spans']))

    def test_callback_export(self):
        command = self.script(callback=True); trace = self.root / 'callback.jsonl'
        self.run_command([freej, '--frame-stats=' + str(trace), *command])
        result = parser.validate(trace)
        self.assertEqual(len(result['frames']), 4)

    def test_indexed_traffic_monitor_modes(self):
        command = self.script()
        ffmpeg = os.environ.get('FREEJ_DIAGNOSTICS_FFMPEG') or shutil.which('ffmpeg')
        ffprobe = os.environ.get('FREEJ_DIAGNOSTICS_FFPROBE') or shutil.which('ffprobe')
        self.assertTrue(ffmpeg and ffprobe, 'FFmpeg fixture prerequisites')
        reference = None
        for mode in ('off', 'render', 'live'):
            with self.subTest(mode=mode):
                trace = self.root / (mode + '.jsonl')
                self.run_command([freej, '--frame-stats=' + str(trace), *command, '--monitor', mode])
                pixels = self.run_command([ffmpeg, '-v', 'error', '-i', str(self.output),
                                           '-f', 'rawvideo', '-pix_fmt', 'rgb24', '-threads', '1', '-']).stdout
                timestamps = self.run_command([ffprobe, '-v', 'error', '-show_entries', 'frame=pts_time',
                                               '-of', 'csv=p=0', str(self.output)]).stdout.splitlines()
                self.assertEqual(timestamps, [b'0.000000', b'0.033000', b'0.067000'])
                self.assertEqual(len(pixels), 3 * 16 * 16 * 3)
                self.output.unlink()
                if mode == 'off':
                    reference = pixels
                else:
                    self.assertEqual(pixels, reference)
                result = parser.validate(trace)
                spans = result['spans']
                def charged(stage):
                    return [(span['source_frame'], span['counts']['calls'], span['counts']['bytes'])
                            for span in spans if span['stage'] == stage and span['counts']['calls'] is not None]
                expected_payload = [(i, 1, 16 * 16 * 4) for i in range(3)]
                self.assertEqual(charged('writer'), expected_payload)
                self.assertEqual([entry for entry in charged('pack') if entry[0] is not None], expected_payload)
                if configuration.platform == 'Linux' and has_cairo:
                    # Three vector publications and three immutable viewport copies.
                    self.assertEqual([entry for entry in charged('pack') if entry[0] is None],
                                     [(None, 1, 16 * 16 * 4)] * 6)
                self.assertEqual(charged('transfer'), [] if mode == 'off' else expected_payload)
                self.assertEqual(charged('present'), [] if mode == 'off' else [(i, 1, None) for i in range(3)])
                backend = result['summary']['backend_work']
                expected_backend = None if configuration.renderer == 'unverified' else 0
                self.assertTrue(all(value == expected_backend for value in backend.values()), backend)

    def test_callback_causal_handoff(self):
        self.script(callback=True); trace = self.root / 'callback-causal.jsonl'
        # Inactive drawing plus preview removes feed/encoder worker overlap.
        self.show.write_text(self.show.read_text().replace('v.start();', ''))
        command = ['edit', 'preview', '--show', str(self.show), '--size', '16', '16', '--fps', '30',
                   '--frames', '0,1,2', '-o', str(self.root / 'sheet.png'), '--json']
        self.run_command([freej, '--frame-stats=' + str(trace), *command])
        result = parser.validate(trace)
        self.assertTrue(all(f['complete'] for f in result['frames']), 'isolated callback accounting must be complete')
        spans = result['spans']; by_id = {s['id']: s for s in spans}
        callbacks = [s for s in spans if s['stage'] == 'native_callback']
        if has_cairo:
            self.assertTrue(callbacks)
        nested_work = []
        for callback in callbacks + [s for s in spans if s['stage'] == 'queue_work']:
            ancestors = []; parent = callback['parent']
            while parent:
                ancestors.append(by_id[parent]['stage']); parent = by_id[parent]['parent']
            if callback['stage'] == 'native_callback':
                self.assertIn('queue_work', ancestors, 'callback lost its synchronous host-to-owner causal parent')
            if 'queue_work' in ancestors:
                nested_work.append(callback)
        self.assertTrue(nested_work, 'nested host-to-owner handoff was not observed')

    def test_live_run_returns_and_present(self):
        self.script(); self.show.write_text(self.show.read_text() + '\nquit();\n')
        trace = self.root / 'live.jsonl'
        # All Unix hosts share live_main's historical exit 1 after quit().
        live_options = [] if configuration.platform == 'Windows' else ['-s', '16x16']
        self.run_command([freej, '--frame-stats=' + str(trace), *live_options, '-j', str(self.show)],
                         status=0 if configuration.platform == 'Windows' else 1)
        result = parser.validate(trace)
        self.assertEqual(result['header']['clock'], 'injected')
        self.assertEqual(len(result['frames']), 4)
        self.assertTrue({'present', 'intentional_wait'} <= {s['stage'] for s in result['spans']})

    def test_filter_scale_and_gradient(self):
        command = self.script(); trace = self.root / 'stages.jsonl'
        effect = 'v.add_filter(new Filter(' + json.dumps(filter_name) + '));' if filter_name else ''
        self.show.write_text(self.show.read_text().replace('v.start();',
          'v.start(); ' + effect + 'v.place({x:0,y:0,width:8,height:8,opacity:1});').replace('g.clear();',
          'g.clear(); g.beginLinearGradient(0,0,16,16); g.addGradientStop(0,0xff0000ff); g.addGradientStop(1,0x0000ffff); g.useGradient(); g.fillRect(0,0,16,16);'))
        self.run_command([freej, '--frame-stats=' + str(trace), *command])
        result = parser.validate(trace)
        expected = {'scale'}
        if filter_name:
            expected |= {'filter', 'pack'}
        if has_cairo:
            expected.add('gradient')
        self.assertTrue(expected <= {s['stage'] for s in result['spans']})

    def test_options_collisions_and_existing_files(self):
        command = self.script(); trace = self.root / 'stats.jsonl'
        for options in [['--frame-stats'], ['--frame-stats='], ['--frame-stats=-'],
                        ['--frame-stats-limit=1'], ['--frame-stats=' + str(trace), '--frame-stats-limit=0'],
                        ['--frame-stats=' + str(trace), '--frame-stats-limit=nan'],
                        ['--frame-stats=' + str(trace), '--frame-stats=' + str(trace)],
                        ['--frame-stats=' + str(trace), '--frame-stats-limit=1', '--frame-stats-limit=1']]:
            self.run_command([freej, *options, '--help'], status=1)
            self.assertFalse(trace.exists())
        trace.write_bytes(b'preserve')
        self.run_command([freej, '--frame-stats=' + str(trace), '--help'], status=1)
        self.assertEqual(trace.read_bytes(), b'preserve')
        self.run_command([freej, '--frame-stats=' + str(self.show), *command], status=1)
        self.run_command([freej, '--frame-stats=' + str(self.output), *command], status=1)
        self.assertFalse(self.output.exists())
        self.run_command([freej, '--frame-stats=' + str(self.root / 'absent/stats'), '--help'], status=1)

    def test_relative_alias_collision(self):
        command = self.script()
        for alias in ['show.mkv', './show.mkv', './nested/../show.mkv']:
            self.run_command([freej, '--frame-stats=' + alias, *command], status=1)
            self.assertFalse(self.output.exists(), 'diagnostic path was clobbered by the movie writer')

    def test_live_input_and_recording_path_selectors(self):
        # These are legacy getopt forms, not options of the Windows host.
        if configuration.platform == 'Windows':
            self.skipTest('Unix live getopt selectors')
        selectors = [(['-j', 'separate.js'], 'separate.js'),
                     (['-jattached.js'], 'attached.js'),
                     (['-Fjgrouped.js'], 'grouped.js'),
                     (['positional.js'], 'positional.js'),
                     (['positional.FrEeJ'], 'positional.FrEeJ'),
                     (['--record-vaapi', 'separate.mkv'], 'separate.mkv'),
                     (['--record-vaapi=attached.mkv'], 'attached.mkv')]
        for options, name in selectors:
            with self.subTest(selector=options):
                path = self.root / name
                self.assertFalse(path.exists())
                result = self.run_command([freej, '--frame-stats=./' + name, *options, '-h'], status=1)
                self.assertIn(b'collide', result.stderr)
                self.assertFalse(path.exists(), 'diagnostics created a selected input or movie output')

    def test_unrelated_values_and_option_terminator(self):
        if configuration.platform == 'Windows':
            self.skipTest('Unix live getopt selectors')
        options = [lambda name: ['-D', '-j' + name, '-h'],
                   lambda name: ['--record-device', name, '-h'],
                   lambda name: ['-h', '--', '-j', name],
                   lambda name: ['-h', '--', '--record-vaapi=' + name]]
        for index, make_options in enumerate(options):
            # Darwin still treats script suffixes after -- as positional inputs.
            name = 'unselected-' + str(index) + ('.js' if index < 2 else '.jsonl')
            trace = self.root / name
            command = make_options(name)
            plain = self.run_command([freej, *command])
            enabled = self.run_command([freej, '--frame-stats=' + name, *command])
            self.assertEqual(enabled.stdout, plain.stdout)
            self.assertEqual(parser.validate(trace)['summary']['status'], 0)

    def test_error_and_real_overflow(self):
        command = self.script(); trace = self.root / 'small.jsonl'
        self.run_command([freej, '--frame-stats=' + str(trace), '--frame-stats-limit=1', *command])
        result = parser.validate(trace)
        self.assertGreater(result['summary']['dropped_samples'], 0)
        self.output.unlink(); self.show.write_text('throw Error("expected synthetic failure");')
        trace = self.root / 'error.jsonl'
        self.run_command([freej, '--frame-stats=' + str(trace), *command], status=2)
        self.assertEqual(parser.validate(trace)['summary']['status'], 2)

    def test_early_cli_exits(self):
        plain = self.run_command([freej, '-h'])
        trace = self.root / 'help.jsonl'
        enabled = self.run_command([freej, '--frame-stats=' + str(trace), '-h'])
        self.assertEqual(plain.stdout, enabled.stdout)
        self.assertEqual(parser.validate(trace)['summary']['termination'], 'help')
        if configuration.platform == 'Windows':
            return  # The Windows host does not have the Unix missing-script route.
        trace = self.root / 'missing.jsonl'
        self.run_command([freej, '--frame-stats=' + str(trace), '-j', str(self.root / 'missing.js')])
        self.assertEqual(parser.validate(trace)['summary']['termination'], 'missing-script')

    def test_interrupt(self):
        if configuration.platform != 'Linux':
            self.skipTest('Linux SIGINT-handler readiness fixture')
        command = self.script(); self.show.write_text('while(true) {}')
        trace = self.root / 'interrupted.jsonl'
        process = subprocess.Popen([freej, '--frame-stats=' + str(trace), *command], cwd=self.root, env=self.env,
                                   stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        try:
            # Establish the installed handler before sending one signal. This
            # is a bounded setup gate, not a show-cadence acceptance assertion.
            import time
            deadline = time.monotonic() + 10
            def handler_ready():
                try:
                    status = Path('/proc', str(process.pid), 'status').read_text()
                    mask = next(line.split()[1] for line in status.splitlines() if line.startswith('SigCgt:'))
                    return bool(int(mask, 16) & (1 << (signal.SIGINT - 1)))
                except FileNotFoundError:
                    return False
            while (not trace.exists() or not handler_ready()) and process.poll() is None and time.monotonic() < deadline:
                time.sleep(.01)
            self.assertTrue(trace.exists() and handler_ready(), 'SIGINT handler setup not established')
            process.send_signal(signal.SIGINT)
            stdout, stderr = process.communicate(timeout=10)
            (self.root / 'interrupt.stdout').write_bytes(stdout)
            (self.root / 'interrupt.stderr').write_bytes(stderr)
            (self.root / 'interrupt.json').write_text(json.dumps(dict(command=process.args, cwd=str(self.root),
              exit=process.returncode, observed_at=datetime.datetime.now(datetime.timezone.utc).isoformat(),
              admitted_output=True, handler_ready=True, settled=True, remaining_process=False), indent=2) + '\n')
            self.assertNotEqual(process.returncode, 0)
            self.assertNotEqual(parser.validate(trace)['summary']['status'], 0)
        finally:
            if process.poll() is None:
                process.kill(); process.communicate()


unit = ['test_mixed_composition', 'test_synthetic_trace_and_negative_controls', 'test_disabled_allocation_and_wide_options', 'test_parser_corruptions', 'test_failed_write', 'test_synthetic_overflow']
show = ['test_export_pixels_stdout_and_stages', 'test_callback_export', 'test_indexed_traffic_monitor_modes', 'test_callback_causal_handoff', 'test_live_run_returns_and_present', 'test_filter_scale_and_gradient', 'test_options_collisions_and_existing_files', 'test_relative_alias_collision', 'test_live_input_and_recording_path_selectors', 'test_unrelated_values_and_option_terminator', 'test_error_and_real_overflow', 'test_early_cli_exits', 'test_interrupt']
suite = unittest.TestSuite(Diagnostics(name) for name in (unit if section == 'unit' else show))
result = unittest.TextTestRunner(verbosity=2).run(suite)
sys.exit(not result.wasSuccessful())
