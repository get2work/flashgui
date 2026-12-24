"""test_desktop_batch.py RUNNER OUT: the parent of desktop_batch.h with children that need no window, no desktop and no device.

RUNNER is flashgui_tests.exe, OUT a new folder. A copy of the runner with another name stands in for dwm.exe. About a minute."""
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import time
import unittest

import desktop_batch

runner = Path(sys.argv[1]).resolve()
out = Path(sys.argv[2]).resolve()
hooks = f'fgui_watched_{os.getpid()}'
debug = 'Debug' in runner.parts


def names(*cases):
	return [f'self_test_{case}' for case in cases]


class c_watched:
	"""Any process with that name will do, this one sleeps."""
	def __init__(self):
		self.m_path = out / f'{hooks}.exe'
		if not self.m_path.is_file():
			shutil.copyfile(runner, self.m_path)
		self.start()

	def start(self):
		self.m_process = subprocess.Popen([self.m_path, '--case', 'self_test_hang'], stdout=subprocess.DEVNULL, creationflags=subprocess.CREATE_NO_WINDOW)

	def stop(self):
		self.m_process.kill()
		self.m_process.wait()


def alive(name):
	listed = subprocess.run(['tasklist', '/fo', 'csv', '/nh', '/fi', f'imagename eq {name}'], capture_output=True, text=True).stdout
	return listed.count(f'"{name}"')


class c_batch_tests(unittest.TestCase):
	@classmethod
	def setUpClass(cls):
		out.mkdir(parents=True)
		cls.m_worker = out / f'fgui_child_{os.getpid()}.exe' # its own name, so the children can be counted
		shutil.copyfile(runner, cls.m_worker)
		cls.m_watched = c_watched()
		for name in (hooks, hooks + '_absent'):
			for folder in ('ReportQueue/Kernel_141_old', 'ReportArchive/Critical_DWM_old', 'ReportArchive/AppCrash_old'):
				(out / f'{name}_reports' / folder).mkdir(parents=True)

	@classmethod
	def tearDownClass(cls):
		cls.m_watched.stop()

	def command(self, folder, cases, *options, watched=hooks):
		listed = out / f'{folder}.txt'
		listed.write_text('# a comment\n' + '\n'.join(cases) + '\n')
		return [self.m_worker, '--batch', listed, '--out', out / folder, *(['--hooks', watched] if watched else []), *map(str, options)]

	def batch(self, folder, cases, *options, code, watched=hooks):
		done = subprocess.run(self.command(folder, cases, *options, watched=watched), capture_output=True, text=True, timeout=120)
		self.assertEqual(done.returncode, code, done.stdout + done.stderr)
		return done.stdout

	def progress(self, folder):
		return (out / folder / 'progress.txt').read_text().splitlines()

	def test_results(self):
		text = self.batch('results', names('pass', 'fail', 'skip', 'abort', 'crash', 'window', 'pass') + (names('assert') if debug else []), code=1)
		for line in (r'PASS self_test_pass \(\d+ ms\)', r'FAIL self_test_fail: runner\.cpp:\d+: false', r'SKIP self_test_skip: runner\.cpp:\d+: deliberate skip',
				r'CRASH self_test_abort: exception: missing isolated result, exit 4', r'CRASH self_test_crash: exception: missing isolated result, exit 3221225477',
				r'REFUSED self_test_window: REFUSED CreateWindowExW, called by fgui_child_\d+\.exe\. .*case_needs'):
			self.assertRegex(text, '(?m)^' + line)
		more = int(debug)
		self.assertIn(f'Total: {7 + more}, passed: 2, failed: 1, skipped: 1, crashed: {2 + more}, hung: 0, refused: 1, not run: 0', text)
		log = (out / 'results/self_test_pass.log').read_text()
		self.assertIn('PASS self_test_pass', log)
		self.assertRegex(log, r'(?m)^CARD closed, [1-9]\d* calls redirected, [1-9]\d* drivers watched$')

		lines = self.progress('results')
		self.assertRegex(lines[0], rf' start batch t=\d+ pid=\d+ worker=fgui_child_\d+\.exe cases={7 + more} pause=250 ms dwm=\d+ since 20.* reports=2$')
		self.assertRegex(lines[1], rf' case 1/{7 + more} self_test_pass$')
		self.assertRegex(lines[-1], ' end Total: ')
		# a quarter of a second between two children
		stamps = [(line.split()[2], float(line[17:23]) + 60 * int(line[14:16]) + 3600 * int(line[11:13])) for line in lines]
		gaps = [after - before for (first, before), (second, after) in zip(stamps, stamps[1:]) if (first, second) == ('done', 'case')]
		self.assertEqual(len(gaps), 6 + more)
		self.assertTrue(all(gap >= .249 or gap < -80000 for gap in gaps), gaps)

	def test_all_good(self):
		self.assertIn('Total: 2, passed: 2, failed: 0', self.batch('good', names('pass', 'pass'), code=0))
		self.batch('skipped', names('skip', 'pass'), code=3)

	def test_shared_process(self):
		self.assertIn('Total: 3, passed: 1, failed: 1, skipped: 1', self.batch('shared', ['self_test_pass self_test_fail self_test_skip'], code=1))
		text = self.batch('shared_crash', ['self_test_pass self_test_crash self_test_pass'], code=1)
		self.assertIn('CRASH one of 3 cases', text)
		self.assertIn('crashed: 3,', text)
		# all of them have passed and the total says so, but the process did not get to its end
		text = self.batch('shared_late', ['self_test_pass self_test_late'], code=1)
		self.assertIn('Total: 2, passed: 2, failed: 0', (out / 'shared_late/several_1.log').read_text())
		self.assertIn('CRASH one of 2 cases in one process, exit 3221225477', text)
		self.assertIn('Total: 2, passed: 0, failed: 0, skipped: 0, crashed: 2,', text)

	def test_hang(self):
		text = self.batch('hang', names('hang', 'pass'), '--limit', 1, code=1)
		self.assertIn('HANG self_test_hang: exception: owned child failed to exit within 1 seconds', text)
		self.assertIn('PASS self_test_pass', text)
		self.assertTrue(any(' exit=timeout ' in line for line in self.progress('hang')))

	def test_limits(self):
		self.assertIn('STOPPED limit of 2 cases', self.batch('most', names('pass', 'pass', 'pass'), '--max', 2, code=6))
		self.assertEqual(sum(' case ' in line for line in self.progress('most')), 2)
		self.assertIn('STOPPED time limit of 2 s', self.batch('total', names('hang', 'pass'), '--total', 2, code=6))
		self.assertEqual(sum(' case ' in line for line in self.progress('total')), 1)

	def test_refusals(self):
		for index, options in enumerate((['--pause', 100], ['--limit', 0], ['--max', 'x'], ['--nonsense'])):
			self.batch(f'refused_{index}', names('pass'), *options, code=2)
		self.batch('refused_name', ['no_such_case'], code=2)
		self.batch('refused_hooks', ['gpu_external_dx11'], code=2)
		self.batch('refused_share', ['gpu_external_dx11 gpu_external_dx12'], code=2)
		self.batch('twice', names('pass'), code=0)
		self.assertIn('STOPPED the folder has the progress of another run', self.batch('twice', names('pass'), code=6))

	def test_trouble(self):
		for case, reason in (('present', 'Present failed'), ('removed', 'a device was removed'), ('lost', 'a device was lost'),
				('driver', 'a test asked for the graphics card')):
			text = self.batch(case, names('pass', case, 'pass'), code=6)
			self.assertIn(f'STOPPED {reason}. after self_test_{case}', text)
			self.assertIn('not run: 1', text)
			self.assertIn(f'stopped, {reason}. after self_test_{case}', self.progress(case)[-1])

	def test_graphics_driver(self):
		"""A dll stands in for the driver of a card. The process ends before any code of the dll runs."""
		text = self.batch('driver_alone', names('driver'), code=6)
		self.assertRegex(text, r'(?m)^REFUSED self_test_driver: REFUSED the graphics card: its driver was about to start, cabinet\.dll\.')
		self.assertRegex(self.progress('driver_alone')[-2], ' done 1/1 self_test_driver exit=5 ')

	def test_reports(self):
		"""The desktop can freeze while dwm.exe lives on, then only a report of Windows shows it."""
		for index, folder in enumerate(('ReportQueue/Kernel_1a8_new', 'ReportArchive/Critical_DWM_new')):
			with subprocess.Popen(self.command(f'report_{index}', names('hang', 'pass')), stdout=subprocess.PIPE, text=True) as parent:
				time.sleep(1.5)
				report = out / f'{hooks}_reports' / folder
				start = time.monotonic()
				report.mkdir()
				text = parent.communicate(timeout=30)[0]
			self.assertLess(time.monotonic() - start, 5)
			report.rmdir()
			self.assertEqual(parent.returncode, 6, text)
			self.assertIn(f'STOPPED windows reports a new error of the desktop or the card, {report.name}. while self_test_hang ran, it was ended', text)
			self.assertIn('Total: 0, passed: 0, failed: 0, skipped: 0, crashed: 0, hung: 0, refused: 0, not run: 2', text)

	def test_half_a_watch(self):
		"""One of the two report folders cannot be read, so half of the reports would go unseen."""
		(out / f'{hooks}_half_reports/ReportQueue').mkdir(parents=True)
		text = self.batch('half', names('pass'), watched=hooks + '_half', code=6)
		self.assertRegex(text, r'STOPPED watch incomplete, cannot list .*ReportArchive, error \d+')
		self.assertNotIn('PASS', text)
		self.assertRegex(self.progress('half')[-1], ' stopped, watch incomplete, cannot list ')
		self.assertFalse(any(' case ' in line for line in self.progress('half')))

	def test_card_is_left_out(self):
		"""The names of a dry run stay complete, a real one leaves the card alone. Nothing is started here."""
		closed = {name: value for name, value in os.environ.items() if name != 'FGUI_HARDWARE'}
		for mode in ('desktop', 'all'):
			for value, count in (('', 6), ('0', 6), ('1', 0)):
				# --max 0 is refused after the list was made
				done = subprocess.run([self.m_worker, '--batch', mode, '--out', out / f'card_{mode}_{value}', '--max', '0'], capture_output=True, text=True,
					env=dict(closed, FGUI_HARDWARE=value) if value else closed, timeout=30)
				self.assertEqual(done.returncode, 2)
				left = re.findall('(?m)^Left out, opens the graphics card: (.*)$', done.stdout)
				self.assertEqual(len(left), count, done.stdout)
				self.assertTrue(all(name == 'gpu_wait_host_dx11' or name.startswith('hosted_hardware_') for name in left))

	def test_watched_process(self):
		for restart in (True, False):
			folder = f'changed_{restart}'
			with subprocess.Popen(self.command(folder, names('wait', 'pass')), stdout=subprocess.PIPE, text=True) as parent:
				time.sleep(1)
				self.m_watched.stop()
				if restart:
					self.m_watched.start()
				text = parent.communicate(timeout=30)[0]
			if not restart:
				self.m_watched.start()
			self.assertEqual(parent.returncode, 6, text)
			self.assertNotIn('PASS', text) # ended within a second, not after its three
			self.assertRegex(text, r'STOPPED dwm\.exe was \d+ since .* and is ' + (r'\d+ since .*' if restart else 'not running') + r'\. while self_test_wait ran, it was ended')
			self.assertNotIn('PASS self_test_pass', text)
		self.assertIn('STOPPED no dwm.exe', self.batch('none', names('pass'), watched=hooks + '_absent', code=6))

	def test_two_launchers(self):
		with subprocess.Popen(self.command('first', names('wait')), stdout=subprocess.PIPE, text=True) as first:
			time.sleep(1)
			text = self.batch('second', names('pass'), '--wait', 1, code=6)
			self.assertIn('another run of desktop tests is active', text)
			self.assertIn('STOPPED not started', text)
			self.assertFalse((out / 'second/progress.txt').exists())
			self.assertIn('PASS self_test_pass', self.batch('third', names('pass'), '--wait', 30, code=0))
			first.communicate(timeout=30)
		self.assertEqual(first.returncode, 0)
		self.assertLess(self.progress('first')[-1][:23], self.progress('third')[0][:23])

	def test_killed_parent(self):
		with subprocess.Popen(self.command('killed', names('hang')), stdout=subprocess.PIPE, text=True) as parent:
			time.sleep(1)
			self.assertEqual(alive(self.m_worker.name), 2)
			parent.kill()
		time.sleep(.5)
		self.assertEqual(alive(self.m_worker.name), 0)
		self.assertRegex(self.progress('killed')[-1], ' case 1/1 self_test_hang$')
		# the kernel object goes with the last handle, so a waiting launcher is needed to see it abandoned
		with subprocess.Popen(self.command('killed_2', names('hang')), stdout=subprocess.PIPE, text=True) as parent:
			time.sleep(1)
			with subprocess.Popen(self.command('heir', names('pass'), '--wait', 30), stdout=subprocess.PIPE, text=True) as heir:
				time.sleep(1)
				parent.kill()
				text = heir.communicate(timeout=30)[0]
		self.assertEqual(heir.returncode, 0, text)
		self.assertIn('the run before this one ended without its own end', text)

	def serve(self, folder, *options):
		return subprocess.Popen([self.m_worker, '--batch', '-', '--worker', self.m_worker, '--out', out / folder, '--count', '3', *options], stdin=subprocess.PIPE,
			stdout=subprocess.PIPE, text=True, bufsize=1)

	def test_served(self):
		"""How the run.py of the harnesses use it. This one takes the real mutex and watches the real dwm.exe."""
		with self.serve('served', '--limit', '2') as parent:
			for case, code in (('pass', '0'), ('fail', '1'), ('abort', '4'), ('hang', 'timeout')):
				parent.stdin.write(f'self_test_{case} nothing\n')
				line = parent.stdout.readline()
				while line.startswith(('another run', 'the run before')):
					line = parent.stdout.readline()
				self.assertRegex(line, rf'^RESULT self_test_{case} {code} \d+$')
			parent.stdin.close()
			self.assertEqual(parent.wait(30), 0)
		self.assertIn('FAIL self_test_fail', (out / 'served/self_test_fail.log').read_text())

		with self.serve('orphan') as parent:
			parent.stdin.write('self_test_hang nothing\n')
			time.sleep(1.5)
			self.assertEqual(alive(self.m_worker.name), 2)
			parent.stdin.close()
			self.assertEqual(parent.wait(10), 6)
			self.assertIn('STOPPED the launcher is gone. after self_test_hang', parent.stdout.read())
		self.assertEqual(alive(self.m_worker.name), 0)

	def test_python_side(self):
		"""c_batch of desktop_batch.py, which all run.py use."""
		folder = out / 'python'
		folder.mkdir()
		with desktop_batch.c_batch(self.m_worker, folder, 4, limit=2) as batch:
			self.assertEqual([batch.run(f'self_test_{case}', 'nothing') for case in ('pass', 'fail', 'abort', 'window', 'hang')], [0, 1, 4, 5, None])
		self.assertIn('REFUSED CreateWindowExW', (folder / 'self_test_window.log').read_text())
		# the reason of a stop reaches the caller before the next case, or at the end
		for index, cases in enumerate((('removed', 'pass'), ('removed',))):
			folder = out / f'python_stop_{index}'
			folder.mkdir()
			with self.assertRaisesRegex(desktop_batch.c_stopped, 'a device was removed. after self_test_removed'):
				with desktop_batch.c_batch(self.m_worker, folder, 2, limit=5) as batch:
					for case in cases:
						self.assertEqual(batch.run(f'self_test_{case}', 'nothing'), 1)
		# a refusal of the harness itself is not replaced by the end of the batch
		(out / 'python_error').mkdir()
		with self.assertRaisesRegex(KeyError, 'mine'), desktop_batch.c_batch(self.m_worker, out / 'python_error', 1, limit=5):
			raise KeyError('mine')

	def test_nothing_is_created(self):
		"""Real cases with a window and with a device end where they ask for it."""
		text = self.batch('dry', ['input_edges', 'hosted_empty_dx11', 'gpu_external_dx11'], '--dry', watched=None, code=1)
		self.assertRegex(text, '(?m)^REFUSED input_edges: REFUSED CreateWindowExW, ')
		self.assertRegex(text, '(?m)^REFUSED hosted_empty_dx11: REFUSED (D3D11CreateDevice|CreateDXGIFactory)')
		self.assertRegex(text, '(?m)^REFUSED gpu_external_dx11: REFUSED CreateWindowExW, ')

	def test_without_arguments(self):
		done = subprocess.run([self.m_worker], capture_output=True, text=True, timeout=120)
		self.assertEqual(done.returncode, 3, done.stdout[-2000:] + done.stderr)
		needs = subprocess.run([self.m_worker, '--needs'], capture_output=True, text=True).stdout.split('\n')
		count = sum(re.match('messages|device|window', line) is not None for line in needs)
		self.assertRegex(done.stdout, rf'Not run: {count} cases that need a window or a device')
		shown = sum(line.startswith('shown ') for line in needs)
		self.assertRegex(done.stdout, rf'Not run: {shown} cases for eyes')
		self.assertNotIn('REFUSED', done.stdout)


if __name__ == '__main__':
	unittest.main(argv=[sys.argv[0], '-v', *sys.argv[3:]])
