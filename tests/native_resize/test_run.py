"""CPU-only launcher checks: synthetic copy, compiler, instrumentation and worker output."""

from contextlib import redirect_stdout
import hashlib
from io import StringIO
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

import instrument
import owned_instrument
import run


passed = 'Total: 1, passed: 1, failed: 0, skipped: 0\n'
verified = 'RESIZE case=slot_list injected=1 partial=0 blocked=1 retry=verified slots=3\n'
failed = 'Total: 1, passed: 0, failed: 1, skipped: 0\n'
injection = 'inject=slot_list count=3 format=28\n'
diagnostic = '[flashgui] Failed to recreate the render targets: '
fault = injection + diagnostic + 'Failed to create command list\n'
assertion = '!partial && safe && verified == next.BufferCount'
valid = fault + verified + 'PASS slot_list\n' + passed
red = fault + verified.replace('partial=0', 'partial=1').replace('verified slots=3', 'false_ready slots=0') + \
	f'FAIL slot_list: probe.cpp:90: {assertion}\n' + failed
skip = 'SKIP slot_list: probe.cpp:20: no WARP\nTotal: 1, passed: 0, failed: 0, skipped: 1\n'


class c_results(unittest.TestCase):
	def test_markers(self):
		def check(code, text):
			return run.classify('slot_list', 3, code, text)

		self.assertEqual(check(0, valid), 'passed')
		self.assertEqual(check(3, skip), 'skipped')
		self.assertEqual(check(3, 'UNSAFE stop\n' + skip), 'error')
		self.assertEqual(check(3, skip.replace('slot_list', 'other')), 'error')
		self.assertEqual(check(None, valid), 'timeout')
		for code in (1, 3, -9, 0xc0000005):
			self.assertEqual(check(code, valid), 'error')
		for text in (skip, '', verified, verified + valid, valid + passed, 'UNSAFE execute\n' + valid,
			'[flashgui] Failed to signal the flush fence\n' + valid, 'FAIL DX12 host completion\n' + valid,
			valid.replace('passed: 1', 'passed: 2'),
			valid.replace('PASS slot_list', 'PASS other'), valid.replace('case=slot_list', 'case=other'),
			valid.replace('injected=1', 'injected=0'), valid.replace('partial=0', 'partial=1'),
			valid.replace('blocked=1', 'blocked=0'), valid.replace('slots=3', 'slots=2'),
			valid.replace('verified slots=3', 'false_ready slots=0'), valid.replace('verified', 'rejected')):
			with self.subTest(text=text):
				self.assertEqual(check(0, text), 'error')

	def test_diagnostics(self):
		for code, text, status in ((0, valid, 'passed'), (1, red, 'failed')):
			self.assertEqual(run.classify('slot_list', 3, code, text), status)
			for bad in (text.replace(injection, ''), injection + text, text.replace('inject=slot_list', 'inject=slot_close'),
				text.replace('count=3', 'count=2'), text.replace('format=28', 'format=87'), text.replace(fault, injection),
				text.replace('command list', 'fence'), text.replace(injection, injection + 'inject assign\n'),
				'[flashgui] Device lost\n' + text, 'WARNING: unrelated\n' + text, 'D3D #4: error\n' + text,
				'Failed to initialize unrelated resource\n' + text, 'UNSAFE site=teardown\n' + text):
				with self.subTest(bad=bad):
					self.assertEqual(run.classify('slot_list', 3, code, bad), 'error')
		for bad in (red.replace('probe.cpp:', 'owned_probe.cpp:'), red.replace(assertion, '!partial'),
			red.replace(assertion, 'balanced'), red.replace('false_ready slots=0', 'verified slots=3').replace('partial=1', 'partial=0')):
			self.assertEqual(run.classify('slot_list', 3, 1, bad), 'error')

	def test_prefixed_sites(self):
		for site in ('slot_list', 'slot_allocator'):
			case = 'regrow_' + site
			text = red.replace('slot_list', case).replace('inject=' + case, 'inject=' + site)
			if site == 'slot_allocator':
				text = text.replace('command list', 'command allocator').replace('false_ready slots=0', 'verified slots=3')
			self.assertEqual(run.classify(case, 3, 1, text), 'failed')
		case = 'combined_graphics_pso'
		reason = 'Failed to create graphics pipeline state\n'
		block = ('inject=graphics_pso count=3 format=87\nCreateGraphicsPipelineState failed, HRESULT: -2147467259\n'
			'Failed to create PSO for triangles: ' + reason + diagnostic + reason)
		text = red.replace(fault, block).replace('slot_list', case)
		self.assertEqual(run.classify(case, 3, 1, text), 'failed')
		for bad in (text.replace('format=87', 'format=28'), text.replace('inject=graphics', 'inject=combined_graphics'),
			text.replace('-2147467259', '1')):
			self.assertEqual(run.classify(case, 3, 1, bad), 'error')
		text = text.replace(case, 'shutdown_graphics_pso').replace('count=3', 'count=2')
		text = text.replace('false_ready', 'shutdown').replace(assertion, '!partial')
		self.assertEqual(run.classify('shutdown_graphics_pso', 2, 1, text), 'failed')

	def test_healthy(self):
		for case in ('healthy_growth', 'healthy_regrow', 'healthy_combined'):
			text = valid.replace(fault, '').replace('slot_list', case).replace('=1', '=0')
			self.assertEqual(run.classify(case, 3, 0, text), 'passed')
			for extra in ('[flashgui] unexpected diagnostic\n', 'inject assign\n', fault):
				self.assertEqual(run.classify(case, 3, 0, extra + text), 'error')

	def test_shutdown(self):
		for case, count, marker, reason in (
			('shutdown_slot_event', 3, 'inject=slot_event count=3 format=28', 'Failed to create fence event'),
			('shutdown_assign_owned_2', 2, 'inject assign', 'bad allocation'),
			('shutdown_get0_owned_2', 2, 'inject GetBuffer(0)', 'Failed to get back buffer 0, HRESULT: -2147467259'),
			('shutdown_get2_owned_3', 3, 'inject GetBuffer(2)', 'Failed to get back buffer 2, HRESULT: -2147467259')):
			file = 'owned_probe.cpp' if '_owned_' in case else 'probe.cpp'
			owned = '_owned_' in case
			check = '!t.m_partial' if owned else '!partial'

			def text(partial):
				before, *after = run.shutdown_lines(case, partial) if owned else ('flush', '')
				return '\n'.join([before, marker, diagnostic + reason, '', *after, f'RESIZE case={case} injected=1 partial={partial} blocked=1 retry=shutdown slots=0', ''])

			failure = text(1) + f'FAIL {case}: {file}:20: {check}\n' + failed
			self.assertEqual(run.classify(case, count, 1, failure), 'failed')
			success = text(0) + f'PASS {case}\n' + passed
			self.assertEqual(run.classify(case, count, 0, success), 'passed')
			if owned:
				for old, new in (('flush=release value=6\n', ''), ('value=7', 'value=8'), ('caller=alive\n', 'caller=alive\nmore\n'), ('generation=1', 'generation=2')):
					self.assertEqual(run.classify(case, count, 0, success.replace(old, new)), 'error')
			for bad in (failure.replace('slots=0', 'slots=3'), failure.replace('partial=1', 'partial=0'),
				failure.replace('blocked=1', 'blocked=0'), failure.replace('injected=1', 'injected=0'),
				failure.replace('shutdown slots=0', f'verified slots={count}'), failure.replace(check, assertion),
				failure.replace(marker, 'inject assign wrong'), failure.replace(check, 'balanced')):
				self.assertEqual(run.classify(case, count, 1, bad), 'error')
		self.assertEqual(run.classify('slot_list', 3, 1, red.replace('false_ready', 'shutdown')), 'error')


class c_runner(unittest.TestCase):
	def setUp(self):
		scratch = run.root / '_scratch/night-resize-classify'
		scratch.mkdir(parents=True, exist_ok=True)
		temp = tempfile.TemporaryDirectory(dir=scratch)
		self.addCleanup(temp.cleanup)
		root = Path(temp.name)
		self.source = root / '_scratch/night2/source'
		self.source.mkdir(parents=True)
		here = root / 'tests/native_resize'
		here.mkdir(parents=True)
		for name in ('run.py', 'instrument.py', 'probe.h', 'probe.cpp', 'owned_instrument.py', 'owned_probe.cpp'):
			(here / name).write_bytes(b'fixture')
		self.manifest = self.source.parent / 'inputs.tsv'
		rows = []
		for i in range(105):
			path = self.source / f'{i}.h'
			path.write_bytes(str(i).encode())
			rows.append(f'{path.name}\t{run.digest(path)}\n')
		self.manifest.write_bytes(''.join(rows).encode())
		self.archive = self.source / 'x64/Debug/flashgui.lib'
		self.archive.parent.mkdir(parents=True)
		self.archive.write_bytes(b'debug')
		release = self.source / 'x64/Release/flashgui.lib'
		release.parent.mkdir()
		release.write_bytes(b'release')
		pins = patch.multiple(run, root=root, here=here, manifest_sha256=run.digest(self.manifest),
			archives={'Debug': run.digest(self.archive), 'Release': run.digest(release)})
		pins.start()
		self.addCleanup(pins.stop)

	def test_copy(self):
		self.assertEqual(run.verify(self.source, 'Debug'), self.archive)
		for path in (self.manifest, self.source / '104.h', self.archive):
			with self.subTest(path=path.name):
				data = path.read_bytes()
				path.write_bytes(data + b'x')
				with self.assertRaises(ValueError):
					run.verify(self.source, 'Debug')
				path.write_bytes(data)
				self.archive.touch()
				self.assertEqual(run.verify(self.source, 'Debug'), self.archive)
		os.utime(self.archive, (1, 1))
		with self.assertRaises(ValueError):
			run.verify(self.source, 'Debug')

	def test_shadow(self):
		(self.source / 'unexpected.h').write_bytes(b'shadow')
		with self.assertRaisesRegex(ValueError, 'unreviewed input'):
			run.verify(self.source, 'Debug')

	def test_outputs(self):
		for out in ('elsewhere', '_scratch', '_scratch/../escape', '_scratch/night2/source/o', '_scratch/bad:stream'):
			with self.subTest(out=out), self.assertRaises(ValueError):
				run.prepare(run.root / out)
		out = run.root / '_scratch/results'
		run.prepare(out)
		with self.assertRaises(FileExistsError):
			run.prepare(out)

	def test_matrix(self):
		def instrument(source, work):
			self.assertEqual(source, self.source)
			unit = work / 'fixture.cpp'
			unit.write_bytes(b'fixture')
			return [unit]

		healthy = valid.replace(fault, '').replace('=1', '=0')
		outputs = {
			'slot_list': (1, red),
			'slot_heap': (1, 'UNSAFE reset\n'),
			'healthy_growth': (0, healthy.replace('slot_list', 'healthy_growth')),
			'healthy_format': (0, healthy.replace('slot_list', 'healthy_format').replace('slots=3', 'slots=2')),
		}
		module = SimpleNamespace(instrument=instrument, CASES=list(outputs), FORMAT_CASES={'healthy_format'})

		owned = SimpleNamespace(instrument=instrument, CASES=['healthy_owned'], FORMAT_CASES={'healthy_owned'})

		def execute(command, *, cwd, env, timeout, stdout, stderr):
			worker = 'owned_probe' if cwd.parent.name == 'owned' else 'probe'
			self.assertEqual(stderr, subprocess.STDOUT)
			if command[0] == 'cl':
				self.assertEqual('/DFLASHGUI_TEST_OWNED_PIXELS' in command, worker == 'owned_probe')
				self.assertIn('/MT' if worker == 'owned_probe' else '/MTd', command)
				self.assertEqual(command[command.index('/I') + 1], cwd)
				self.assertEqual([Path(p).name for p in command if str(p).endswith('.cpp')],
					[f'{worker}.cpp', 'runner.cpp', 'fixture.cpp'])
				(cwd / f'{worker}.exe').write_bytes(b'fake')
				code, text = 0, 'compiled\n'
				self.assertIn(run.support[0], command) # it keeps the worker off the graphics card
			else:
				self.assertEqual(command[:2], [cwd / f'{worker}.exe', '--case'])
				self.assertEqual(timeout, 75)
				code, text = outputs[command[-1]]
			stdout.write(text.encode())
			if code is None:
				raise subprocess.TimeoutExpired(command, timeout)
			return SimpleNamespace(returncode=code)

		out = run.root / '_scratch/logs'
		args = ['_scratch/night2/source', '--configuration', 'Debug', '--out', str(out)]
		with patch.dict(sys.modules, instrument=module, owned_instrument=owned), redirect_stdout(StringIO()), \
			patch.dict(os.environ, VSCMD_ARG_TGT_ARCH='x64'), patch.object(subprocess, 'run', execute), \
			patch.object(run.desktop_batch, 'c_batch', run.desktop_batch.stand_in(run.invoke)):
			self.assertEqual(run.main(args), 1)
			outputs['slot_list'] = (3, skip)
			self.assertEqual(run.main(args[:-1] + ['_scratch/skip', '--case', 'slot_list']), 3)
			outputs['slot_list'] = (None, valid)
			self.assertEqual(run.main(args[:-1] + ['_scratch/timeout', '--case', 'slot_list']), 1)
			outputs['healthy_owned'] = (0, outputs['healthy_format'][1].replace('healthy_format', 'healthy_owned'))
			self.assertEqual(run.main(args[:2] + ['Release', '--owned', '--out', '_scratch/owned']), 0)
		self.assertEqual((out / 'compiler.log').read_bytes(), b'compiled\n')
		summary = json.loads((out / 'summary.json').read_text())
		self.assertEqual(summary['exit'], 1)
		self.assertEqual([r['status'] for r in summary['results']], ['failed', 'unsafe', 'passed', 'passed'])
		for row in summary['results']:
			log = out / row['log']
			self.assertEqual(summary['sha256'][log.name], hashlib.sha256(log.read_bytes()).hexdigest())


class c_sources(unittest.TestCase):
	def test_expected(self):
		def count(module):
			rows = [module.expected(case) for case in module.CASES]
			return len(rows), sum(partial == '1' for partial, _ in rows), sum(retry == 'false_ready' for _, retry in rows)

		self.assertEqual(count(instrument), (25, 21, 15))
		self.assertEqual(count(owned_instrument), (39, 13, 0))

	def test_unexpected(self):
		self.assertNotEqual(('0', 'verified'), instrument.expected('slot_list'))
		self.assertNotEqual(('1', 'verified'), owned_instrument.expected('get0_owned_2_end'))

	def test_staging(self):
		for folder in ('night2', run.merged['folder'], 'hosted-d', 'hosted-e/stage2'):
			source = run.root / '_scratch' / folder / 'source'
			for module in (instrument, owned_instrument):
				with self.subTest(folder=folder, module=module.__name__), tempfile.TemporaryDirectory() as work:
					units = module.instrument(source, Path(work))
					self.assertEqual(units[-1].name == 'dx12_custody.cpp', folder != 'night2')
					self.assertEqual('dx12_pipeline.cpp' in [unit.name for unit in units], folder.startswith('hosted'))
					self.assertEqual((Path(work) / 'dx12_hosted_inventory.h').is_file(), folder.startswith('hosted-e'))

	def test_layout_diagnostic(self):
		reason = 'Failed to create PSO for triangles: bad allocation'
		self.assertEqual([reason in run.fault_lines('input_layout', 2, pipeline) for pipeline in (False, True)], [False, True])
		for case in ('input_layout_copy', 'slot_list', 'graphics_pso'):
			self.assertEqual(run.fault_lines(case, 3), run.fault_lines(case, 3, True))
		text = red.replace(fault, '\n'.join(run.fault_lines('input_layout', 2, True)) + '\n').replace('slot_list', 'input_layout')
		self.assertEqual([run.classify('input_layout', 2, 1, text, pipeline) for pipeline in (False, True)], ['error', 'failed'])

	def test_moved_calls(self):
		source = run.root / '_scratch/hosted-d/source'
		for name, old, new in (('dx12_pipeline.h', 'list->IASetPrimitiveTopology(', 'list->DrawInstanced('), ('dx12_pipeline.h', 'first = false;', 'list->DrawIndexedInstanced(6, 1, 0, 0, 0);'),
				('dx12_backend.cpp', 'replay_draw_list(', 'fr.command_list->DrawIndexedInstanced(1); replay_draw_list(')):
			for module in (instrument, owned_instrument):
				if name == 'dx12_backend.cpp' and module is owned_instrument:
					continue # its census has no draws, only the lists' own sites
				with self.subTest(new=new, module=module.__name__), tempfile.TemporaryDirectory() as folder:
					folder = Path(folder)
					for part in ('flashgui', 'tests'):
						for path in (source / part).rglob('*'):
							if path.suffix in ('.h', '.cpp') and 'x64' not in path.parts:
								target = folder / path.relative_to(source)
								target.parent.mkdir(parents=True, exist_ok=True)
								target.write_bytes(path.read_bytes())
					path = folder / 'flashgui' / name
					text = path.read_text(encoding='utf-8')
					self.assertEqual(text.count(old), 1)
					path.write_text(text.replace(old, new), encoding='utf-8')
					(folder / 'work').mkdir()
					with self.assertRaises((SystemExit, ValueError)):
						module.instrument(folder, folder / 'work')

	def test_profiles(self):
		merged = run.root / '_scratch' / run.merged['folder'] / 'source'
		self.assertEqual(run.verify(merged, 'Debug').parent.name, 'Debug')
		self.assertIs(run.profile(merged), run.merged)
		self.assertEqual(run.profile(run.root / '_scratch/night2/source')['count'], 105)
		for source, digest in ((merged, 'a' * 64), (merged.parent.parent / 'night2/source', 'a' * 64), (merged.parents[1] / 'x/other', 'a' * 64),
				(merged.parents[1] / 'x/source', 'A' * 64), (merged.parents[1] / 'x/source', 'short')):
			with self.subTest(source=source, digest=digest), self.assertRaises(ValueError):
				run.profile(source, digest)
		with self.assertRaises(ValueError):
			run.verify(run.root, 'Debug')
		with self.assertRaises(ValueError):
			run.prepare(merged.parent / 'out')


if __name__ == '__main__':
	unittest.main()
