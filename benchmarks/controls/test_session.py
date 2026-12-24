"""CPU-only controls. Use python -B benchmarks/controls/test_session.py from the root."""

import csv
from functools import lru_cache
import json
import os
from pathlib import Path
import runpy
import subprocess
import sys
import tempfile
import time
import unittest
from unittest.mock import patch

import session
from validate import columns


@lru_cache(None)
def frames(stats, delay, raw, fault, backend, workload, delay_ticks):
	lines = [','.join(columns)]
	geometry = {
		('test_card', 'dx11'): [313, 9, 9, 313, 9, 4, 1, 23788, 0, 0],
		('test_card', 'dx12'): [313, 9, 9, 313, 9, 5, 1, 23788, 0, 0],
		('quads_large', 'dx11'): [20000, 1, 1, 20000, 1, 1, 1, 1520000, 0, 0],
		('quads_large', 'dx12'): [20000, 1, 1, 20000, 1, 2, 1, 1520000, 0, 0],
	}[workload, backend]
	start = 10000000
	stalled = False
	for i in range(2248):
		block, scene = (0, i) if i < 120 else divmod(i - 120, 532)
		phase = 'warmup' if i < 120 else 'settle' if scene < 16 else 'drain' if scene >= 516 else 'measure'
		st = 1 if i < 60 else int(stats[block])
		d = 0 if i < 120 else int(delay[block])
		duration = 2000
		if not stalled and (fault == phase or fault in ('truncated_stall', 'below')):
			duration = 999999 if fault == 'below' else 1000000
			stalled = True
		entry = start + 400 + d * delay_ticks
		end = entry + duration
		source = i + 1 - 4
		valid = int(raw and source > 0 and not (fault == 'missing_tick' and source == 137))
		gpu_start = valid * (2**60 + source * 500000)
		timers = [(end - start + 4)*100, 5100, 5000, (end - start - 150)*100, 0, (duration + 2)*100]
		values = [block, phase, st, d, scene, i+1, start, start+100, start+150, entry, end, end+5,
			0, 0, 0, st, st*(i+1)] + (timers + geometry if st else [0]*16) + [valid, valid*source, valid*8192,
			0, st, st, valid, valid*source, gpu_start, gpu_start + valid*8192, valid*1000000000, 0]
		start = end + 10
		if fault == 'bad_present' and i == 136:
			values[12] = 1
		if fault == 'counter' and i == 137:
			values[23] += 1
		if fault == 'dropped' and st and phase == 'measure':
			values[26], values[32] = 0, values[23]
		lines.append(','.join(map(str, values)))
	return ('\n'.join(lines) + '\n').encode('ascii'), start - 10000000


def simulate(fault):
	real_run = subprocess.run

	def runner(argv, *, capture_output, timeout, shell):
		if shell or not capture_output or not 0 < timeout <= 300 or not Path(argv[0]).is_absolute() or argv[-1] != '--hardware':
			raise AssertionError(argv)
		args = dict(zip(argv[1::2], argv[2::2]))
		out, run = Path(args['--out']), args['--run']
		stats, delay = args['--stats'], args.get('--delay', '0000')
		raw = Path(argv[0]).name == session.ticks
		with (out.parent / 'calls').open('a') as file:
			print(run, file=file)
		if fault == 'before':
			os._exit(77)
		if fault == 'timeout':
			raise subprocess.TimeoutExpired(argv, timeout)
		if fault == 'deadline':
			time.monotonic = lambda: float('inf')
		if fault == 'process_limit':
			now = time.monotonic_ns
			time.monotonic_ns = lambda: now() + 300 * 10**9
		if fault == 'missing':
			return subprocess.CompletedProcess(argv, 0, b'PASS', b'')
		ticks = int(args.get('--delay-ticks', 0))
		data, elapsed = frames(stats, delay, raw, fault, args['--backend'], args['--workload'], ticks)
		if fault in ('partial', 'truncated_stall'):
			data = data[:-500]
		with (out / (run + '_ticks.csv')).open('xb') as file:
			file.write(data)
		if fault == 'during':
			os._exit(78)
		meta = dict(format='p01-ab-control 1', run=run, revision=args['--revision'], backend=args['--backend'],
			workload=args['--workload'], seed=args['--seed'], count=20000 if args['--workload'] == 'quads_large' else 0,
			stats_pattern=stats, delay_pattern=delay, delay_ticks_requested=args.get('--delay-ticks', 0),
			warmup_frames=120, measured_frames_per_block=500, blocks=4, settle_frames=16, drain_frames=16,
			max_seconds=120, buffers_requested=4, width=800, height=600, raw_gpu_capture=int(raw),
			build_configuration='Release', frames_run=2248, measured_frames=2000, measured_frames_without_s_ok_present=0,
			measured_frames_allocating=0, truncated_by_time_limit=int(fault == 'truncated_stall'), device_lost=0,
			clock='QueryPerformanceCounter, raw ticks', qpc_frequency=10000000, qpc_frequency_hz=10000000,
			loop_elapsed_ticks=elapsed, final_wait_elapsed_ticks=800, qpc_reads_with_zero_advance=830000,
			steady_clock_samples=100000, qpc_reads=1000000, steady_clock_samples_not_a_tick_multiple=0,
			steady_clock_samples_outside_bracketing_qpc_reads=0, steady_clock_ns_per_qpc_tick=100, qpc_reads_total_ticks=175000,
			window_start_visible=0, window_end_visible=0, vsync='off, set_vsync(false)')
		if ticks:
			meta.update(delay_calibration_waits=2001, delay_calibration_median_ticks=ticks,
				delay_calibration_min_ticks=ticks, delay_calibration_max_ticks=ticks+1,
				delay_calibration_total_ticks=2001*ticks + 10)
		if fault == 'loop_limit':
			meta['loop_elapsed_ticks'] = 120 * 10000000
		if fault == 'wrong_meta':
			meta['revision'] = 'wrong'
		with (out / (run + '_meta.csv')).open('x', newline='') as file:
			writer = csv.writer(file)
			writer.writerow(['key', 'value'])
			writer.writerows(meta.items())
		if fault == 'after':
			os._exit(79)
		if fault in ('nonzero', 'truncated_stall'):
			return real_run([sys.executable, '-B', __file__, '--exit-four'], capture_output=True, timeout=timeout)
		return subprocess.CompletedProcess(argv, 0, b'PASS synthetic', b'')

	subprocess.run = runner
	runpy.run_path(str(Path(__file__).with_name('session.py')), run_name='__main__')


class c_controls(unittest.TestCase):
	def setUp(self):
		scratch = Path('_scratch/p01-ctrl-corrections')
		scratch.mkdir(parents=True, exist_ok=True)
		directory = tempfile.TemporaryDirectory(dir=scratch)
		self.addCleanup(directory.cleanup)
		self.root = Path(directory.name)
		self.names = [job['run'] for job in session.plan(2)['jobs']]
		for name in (session.control, session.ticks):
			(self.root / name).write_bytes(name.encode())

	def invoke(self, case, mode='fresh', limit=None, fault='', code=1, needle='', extra=()):
		out = self.root / case
		cmd = [sys.executable, '-B', __file__, '--simulate', fault, '--session', '2', '--root', str(out),
			'--bin-dir', str(self.root), '--revision', 'synthetic', '--control-sha256', session.digest(session.control.encode()),
			'--ticks-sha256', session.digest(session.ticks.encode()), *extra]
		if mode:
			cmd.append('--' + mode)
		if limit is not None:
			cmd.extend(['--max-jobs', str(limit)])
		proc = subprocess.run(cmd, capture_output=True, text=True, timeout=120)
		log = proc.stdout + proc.stderr
		self.assertEqual(proc.returncode, code, log[-500:])
		self.assertIn(needle, log)
		self.assertNotIn('Traceback', log)
		if (out / 'calls').exists():
			calls = (out / 'calls').read_text().splitlines()
			self.assertEqual(calls, self.names[:len(calls)])
		return out / 's2'

	def fixture(self, backend, workload, raw=True):
		job = next(job for job in session.plan(1)['jobs'] if job['backend'] == backend and
			job['workload'] == workload and job['stats'] == '1111' and (job['exe'] == session.ticks) == raw)
		d = self.invoke(job['run'], limit=1, needle='invalid=0')
		with (d / (self.names[0] + '_meta.csv')).open(newline='') as file:
			meta = dict(csv.reader(file))
		data, elapsed = frames('1111', '0000', raw, '', backend, workload, 0)
		meta.update(run=job['run'], backend=backend, workload=workload, stats_pattern='1111', raw_gpu_capture=int(raw),
			count=20000 if workload == 'quads_large' else 0, loop_elapsed_ticks=elapsed)
		with (self.root / (job['run'] + '_meta.csv')).open('x', newline='') as file:
			csv.writer(file).writerows(meta.items())
		(self.root / (job['run'] + '_ticks.csv')).write_bytes(data)
		self.assertEqual(session.check_outputs(self.root, job, 'synthetic', {}), (None, None))
		return job, list(csv.DictReader(data.decode('ascii').splitlines()))

	def check_rows(self, job, rows, error):
		with (self.root / (job['run'] + '_ticks.csv')).open('w', newline='') as file:
			writer = csv.DictWriter(file, fieldnames=columns)
			writer.writeheader()
			writer.writerows(rows)
		stall, invalid = session.check_outputs(self.root, job, 'synthetic', {})
		self.assertIsNone(stall)
		if error:
			self.assertIsNotNone(invalid)
			self.assertIn(error, invalid)
		else:
			self.assertIsNone(invalid)

	def test_delayed_samples(self):
		def with_sample(row, sample):
			return dict(row, **{key: sample[key] for key in columns[33:37] + columns[39:]})

		def check_swap(job, rows):
			swapped = rows.copy()
			for i, source in ((140, 138), (141, 137)):
				swapped[i] = dict(rows[i], raw_frame_id=source, st_gpu_frame_id=source)
			self.check_rows(job, swapped, 'raw sample')

		job, rows = self.fixture('dx11', 'test_card')
		# Frame 137 is the first measured source. Frame 636 arrives during drain.
		for changes in [dict(raw_disjoint=1, st_gpu_valid=0, st_gpu_missing=1), dict(raw_disjoint=1),
				dict(st_gpu_valid=0), dict(st_gpu_missing=1), dict(st_gpu_frame_id=136), dict(st_gpu_ns=8193),
				dict(raw_frequency=999999999), dict(raw_start=-1), dict(raw_end=2**64), dict(has_stats=0)]:
			with self.subTest(changes=changes):
				index = 639 if 'has_stats' in changes else 140
				self.check_rows(job, rows[:index] + [dict(rows[index], **changes)] + rows[index+1:], 'raw sample')
		with self.subTest(change='swapped DX11 FIFO attribution'):
			check_swap(job, rows)
		with self.subTest(change='DX11 variable FIFO lag'):
			variable = rows.copy()
			variable[2], variable[4] = with_sample(rows[2], rows[4]), with_sample(rows[4], rows[2])
			self.check_rows(job, variable, None)
		with self.subTest(change='same-frame delivery with complete coverage'):
			shifted = [with_sample(row, later) for row, later in zip(rows, rows[4:] + rows[:4])]
			self.check_rows(job, shifted, 'raw sample')
		with self.subTest(change='non-integral ns, exact floor above double precision'):
			for row in rows:
				if row['raw_valid'] == '1':
					row.update(raw_frequency=300000000, st_gpu_ns=27306)
			self.check_rows(job, rows, None)
			rows[639]['st_gpu_ns'] = 27307
			self.check_rows(job, rows, 'raw sample')

		job, rows = self.fixture('dx12', 'test_card')
		with self.subTest(change='swapped DX12 ring attribution'):
			check_swap(job, rows)
		with self.subTest(change='DX12 ordered delivery one frame early'):
			early = rows.copy()
			early[3], early[4] = with_sample(rows[3], rows[4]), with_sample(rows[4], rows[3])
			self.check_rows(job, early, 'raw sample')

	def test_geometry(self):
		for backend, workload, raw in [('dx11', 'test_card', False), ('dx11', 'test_card', True),
				('dx12', 'test_card', True), ('dx11', 'quads_large', True), ('dx12', 'quads_large', True)]:
			job, rows = self.fixture(backend, workload, raw)
			instances = int(rows[136]['st_instances'])
			for change in [dict(st_drawn_instances=0, st_dropped_instances=instances),
					dict(st_drawn_instances=instances-1), dict(st_dropped_instances=1),
					dict(st_instances=instances-1, st_drawn_instances=instances-1, st_upload_bytes=(instances-1)*76),
					dict(st_commands=0, st_draw_calls=0), dict(st_upload_bytes=0), dict(st_scissor_sets=0)]:
				with self.subTest(run=job['run'], change=change):
					self.check_rows(job, [dict(row, **change) if row['phase'] == 'measure' else row for row in rows],
						'counter mismatch')

	def test_clock_and_elapsed(self):
		job, rows = self.fixture('dx12', 'test_card')
		path = self.root / (job['run'] + '_meta.csv')
		with path.open(newline='') as file:
			meta = dict(csv.reader(file))
		for key, value in [('qpc_frequency_hz', 1), ('steady_clock_ns_per_qpc_tick', 99),
				('steady_clock_samples_not_a_tick_multiple', 1), ('steady_clock_samples_outside_bracketing_qpc_reads', 1),
				('qpc_reads_total_ticks', 0), ('loop_elapsed_ticks', 1), ('loop_elapsed_ticks', 1200000000),
				('final_wait_elapsed_ticks', -1), ('final_wait_elapsed_ticks', 1800000000-int(meta['loop_elapsed_ticks']))]:
			with self.subTest(key=key, value=value):
				with path.open('w', newline='') as file:
					csv.writer(file).writerows(dict(meta, **{key: value}).items())
				self.assertIsNotNone(session.check_outputs(self.root, job, 'synthetic', {})[1])
		with path.open('w', newline='') as file:
			csv.writer(file).writerows(meta.items())
		rows[137]['t_begin'] = int(rows[136]['t_end']) - 1
		self.check_rows(job, rows, 'timing')

	def test_schedule_deadline(self):
		job = session.plan(2)['jobs'][0]
		start = dict(diagnostic=False, started_ns=1)
		result = dict(status='exited_zero', wall_ns=1, exit_code=0, invalid=None, stall=None, last_line='')
		manifest, history = dict(jobs=[job]), [(start, result)]
		for operation in ('fsync', 'link', 'unlink'):
			with self.subTest(operation=operation), patch.object(time, 'monotonic', return_value=0) as clock:
				out = self.root / operation
				out.mkdir()
				original = getattr(os, operation)

				def expire(*args):
					original(*args)
					clock.return_value = 1
				with patch.object(os, operation, expire), self.assertRaisesRegex(ValueError, 'session_limit'):
					session.audit(out, manifest, history, True, 1)
				self.assertFalse((out / 'schedule.csv').exists())
				with self.assertRaisesRegex(ValueError, 'missing or inconsistent final schedule'):
					session.audit(out, manifest, history, False, 2)

		out = self.root / 'interrupted'
		out.mkdir()
		unlink = os.unlink
		with patch.object(time, 'monotonic', return_value=0) as clock:
			def interrupt(path):
				unlink(path)
				if Path(path).name.startswith('.schedule-'):
					clock.return_value = 1201
					raise KeyboardInterrupt

			with patch.object(os, 'unlink', interrupt), self.assertRaises(KeyboardInterrupt):
				session.audit(out, manifest, history, True, 1200)
			self.assertTrue((out / 'schedule.csv').is_file())
			self.assertFalse(list(out.glob('.schedule-*')))
			with self.assertRaisesRegex(ValueError, 'missing or inconsistent completion'):
				session.audit(out, manifest, history, False, 2401)
			self.assertFalse((out / 'completion.json').exists())

		out = self.root / 'proof'
		out.mkdir()
		proof = out / 'completion.json'
		fsync = os.fsync
		with patch.object(time, 'monotonic', return_value=0) as clock:
			def slow_proof(fd):
				fsync(fd)
				if (out / 'schedule.csv').exists():
					clock.return_value = 1200

			with patch.object(os, 'fsync', slow_proof), self.assertRaisesRegex(ValueError, 'session_limit'):
				session.audit(out, manifest, history, True, 1200)
			self.assertFalse(proof.exists())
			with self.assertRaisesRegex(ValueError, 'missing or inconsistent completion'):
				session.audit(out, manifest, history, False, 2400)

		out = self.root / 'committed'
		out.mkdir()
		proof = out / 'completion.json'
		link = os.link
		with patch.object(time, 'monotonic', return_value=0) as clock:
			def interrupt_after_link(src, dst):
				link(src, dst)
				if dst == proof:
					clock.return_value = 1201
					raise KeyboardInterrupt

			with patch.object(os, 'link', interrupt_after_link), self.assertRaises(KeyboardInterrupt):
				session.audit(out, manifest, history, True, 1200)
			self.assertEqual(session.audit(out, manifest, history, False, 2401), 0)
			record = json.loads(proof.read_bytes())
			for change in [dict(deadline_met=False), dict(deadline_met=1), dict(schedule_sha256='0'*64),
					dict(result_sha256='0'*64)]:
				with self.subTest(change=change):
					proof.write_bytes(session.encode(dict(record, **change)))
					with self.assertRaisesRegex(ValueError, 'missing or inconsistent completion'):
						session.audit(out, manifest, history, False, 2401)

	def test_plan_and_pins(self):
		for seed in (1, 2):
			jobs = session.plan(seed)['jobs']
			self.assertEqual(len({job['run'] for job in jobs}), 236)
			self.assertEqual([job['exe'] for job in jobs], [session.control]*232 + [session.ticks]*4)
		self.invoke('check', mode=None, code=0, needle='"jobs"')
		self.invoke('check', 'preflight', code=0, needle='no launches')
		self.invoke('check', limit=237, code=2)
		self.invoke('check', extra=['--ticks-sha256', '0'*64], needle='SHA-256')
		self.assertFalse((self.root / 'check').exists())

	def test_stop_and_continue(self):
		for fault, reason in [('nonzero', 'exit=4'), ('timeout', 'timeout'), ('deadline', 'session_limit'),
				('partial', 'incomplete frame'), ('wrong_meta', 'revision'), ('missing', '_meta.csv'),
				('bad_present', 'Present'), ('counter', 'counter mismatch'), ('truncated_stall', 'stall >=100ms'),
				('dropped', 'counter mismatch'), ('loop_limit', 'elapsed'), ('process_limit', 'process_limit')]:
			with self.subTest(fault=fault):
				d = self.invoke(fault, fault=fault, needle=reason)
				self.assertEqual((d.parent / 'calls').read_text().splitlines(), self.names[:1])
				before = {p.name: p.read_bytes() for p in d.iterdir()}
				self.invoke(fault, 'resume', 1, needle='attempts=2/236 invalid=1 diagnostic=True')
				self.invoke(fault, 'inspect', needle=reason)
				self.assertFalse((d / 'schedule.csv').exists())
				for name, data in before.items():
					self.assertEqual((d / name).read_bytes(), data)

	def test_stall_boundary(self):
		for phase in ('warmup', 'settle', 'measure', 'drain'):
			with self.subTest(phase=phase):
				d = self.invoke(phase, limit=2, fault=phase, needle='stall >=100ms')
				result = d / (self.names[0] + '.result.json')
				record = json.loads(result.read_bytes())
				self.assertEqual(record['stall']['phase'], phase)
				self.assertEqual(len(list(d.glob('*.start.json'))), 1)
				record['stall'] = None
				result.write_bytes(session.encode(record))
				self.invoke(phase, 'resume', 1, needle='inconsistent validation')
		self.invoke('below', limit=2, fault='below', needle='attempts=2/236 invalid=0')

	def test_interruption(self):
		for code, phase in enumerate(('before', 'during', 'after'), 77):
			d = self.invoke(phase, fault=phase, code=code)
			self.invoke(phase, 'inspect', needle='interrupted')
			self.invoke(phase, 'resume', 1, needle='attempts=2/236 invalid=1')
			self.invoke(phase, 'inspect', needle='interrupted')
			self.assertEqual((d.parent / 'calls').read_text().splitlines(), self.names[:2])

	def test_no_overwrite(self):
		d = self.invoke('guard', limit=2)
		self.invoke('guard', needle='INVALID')
		self.invoke('guard', 'resume', 1, extra=['--revision', 'other'], needle='manifest mismatch')
		with (d / 'writer.lock').open('rb') as file:
			session.lock(file)
			self.invoke('guard', 'resume', 1, needle='INVALID')
		with self.assertRaises(FileExistsError):
			session.publish(d / 'manifest.json', b'overwrite')
		self.invoke('guard', 'resume', 2, needle='attempts=4/236 invalid=0')
		(d / (self.names[0] + '_meta.csv')).write_bytes(b'changed')
		self.invoke('guard', 'resume', 1, needle='changed')
		self.assertEqual((d.parent / 'calls').read_text().splitlines(), self.names[:4])
		d = self.invoke('orphan', limit=1)
		(d / (self.names[2] + '_ticks.csv')).touch()
		self.invoke('orphan', 'resume', 1, needle='unclaimed')
		d = self.invoke('outcome', limit=1)
		p = d / (self.names[0] + '.result.json')
		p.write_bytes(p.read_bytes().replace(b'"exit_code":0', b'"exit_code":4'))
		self.invoke('outcome', 'resume', 1, needle='invalid process outcome')

	def test_complete(self):
		d = self.invoke('complete', code=0, needle='COLLECTED (analysis required)')
		self.invoke('complete', 'inspect', code=0)
		self.invoke('complete', 'resume', code=0)
		with (d / 'schedule.csv').open() as file:
			self.assertEqual([row['run'] for row in csv.DictReader(file)], self.names)
		proof = d / 'completion.json'
		original = proof.read_bytes()
		self.assertEqual(original, session.encode(dict(deadline_met=True,
			schedule_sha256=session.digest((d / 'schedule.csv').read_bytes()),
			result_sha256=session.digest((d / (self.names[-1] + '.result.json')).read_bytes()))))
		proof.unlink()
		self.invoke('complete', 'resume', needle='missing or inconsistent completion')
		self.assertFalse(proof.exists())
		proof.write_bytes(b'{')
		self.invoke('complete', 'inspect', needle='missing or inconsistent completion')
		self.assertEqual(proof.read_bytes(), b'{')
		proof.write_bytes(original)
		(d / (self.names[-1] + '_ticks.csv')).unlink()
		self.invoke('complete', 'resume', needle='changed')
		self.assertEqual((d.parent / 'calls').read_text().splitlines(), self.names)

	def test_diagnostic_never_clean(self):
		d = self.invoke('limited', limit=1)
		self.invoke('limited', 'resume', needle='attempts=236/236 invalid=0 diagnostic=True')
		self.assertFalse((d / 'schedule.csv').exists())

	def test_missing_tick(self):
		d = self.invoke('parts', limit=232)
		self.invoke('parts', 'resume', fault='missing_tick', needle='missing measured raw samples')
		self.invoke('parts', 'resume', needle='attempts=236/236 invalid=1 diagnostic=True')
		self.assertFalse((d / 'schedule.csv').exists())


if __name__ == '__main__':
	if sys.argv[1:2] == ['--exit-four']:
		sys.exit(4)
	if sys.argv[1:2] == ['--simulate']:
		del sys.argv[1]
		simulate(sys.argv.pop(1))
	else:
		unittest.main(verbosity=2)
