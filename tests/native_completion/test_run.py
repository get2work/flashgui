"""CPU-only completion launcher controls. No compiler, native worker or GPU."""

from contextlib import ExitStack, redirect_stderr, redirect_stdout
import hashlib
from io import StringIO
import json
import os
import re
from pathlib import Path
import subprocess
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

import run


banner = 'DX12 WARP Microsoft Basic Render Driver dpi=96 D3D layer=1 DXGI layer=1\n'
shader = '[Shader Loader] Bytecode loaded: VS=6536B PS=6592B\n'
total = 'Total: 1, passed: 1, failed: 0, skipped: 0\n'
healthy = 'COMPLETION case=frame_healthy injected=0 physical=1 observed=complete result=verified boundary=none\nPASS frame_healthy\n' + total
injection = 'INJECT case=frame_signal\n'
diagnostic = '[flashgui] Failed to signal the frame fence, HRESULT: -2147467259\n'
red = injection + diagnostic + 'COMPLETION case=frame_signal injected=1 physical=1 observed=unknown result=ignored boundary=reacquire\n'
registration = 'INJECT case=slot_register\n[flashgui] Failed to wait for the frame fence, HRESULT: -2147467259\n'
rejected = registration + 'COMPLETION case=slot_register injected=1 physical=1 observed=unknown result=verified boundary=none\nPASS slot_register\n' + total
skipped = 'SKIP frame_signal: gpu_fixture.cpp:100: WARP adapter unavailable\nTotal: 1, passed: 0, failed: 0, skipped: 1\n'


queue = '0000027B2F5549B0'
fence = '0000027B2F5549D0'


def proof(case, boundary):
	values = {'queue': queue, 'proof': fence, 'dpi': '96', 'present': '0x087a0001',
		'cpu0': '1000', 'cpu1': '1064', 'cpu2': '1128', 'gpu': '2000'}
	text = '\n'.join(run.trace_records(case, boundary)) + '\n'
	return re.sub(r'@(\w+)', lambda m: values.setdefault(m[1], f'{len(values):016X}'), text)


class c_classify(unittest.TestCase):
	def test_proof(self):
		for case, boundary in [('frame_signal', 'reacquire'), ('slot_register', 'none'),
			('release_healthy', 'none'), ('destroy_wait', 'texture_reset')]:
			text = proof(case, boundary)
			self.assertTrue(run.valid_trace(case, boundary, text.encode()))
			for bad in ('', text[:-1], text.replace(case, 'other'), text.replace('S_OK', 'E_FAIL', 1),
				text.replace(queue, '0' * 16), text.replace(fence, queue), text.replace(fence, '1' * 16, 1),
				text.replace('need=2', 'need=1'), text.replace('done=2', 'done=1'), text.replace('device=S_OK', 'device=lost'),
				text.replace('Signal=', 'bad='), ''.join(s for s in text.splitlines(True) if not s.startswith('physical'))):
				with self.subTest(case=case, bad=bad):
					self.assertFalse(run.valid_trace(case, boundary, bad.encode()))
		text = proof('frame_signal', 'reacquire')
		for bad in (text.replace('markers=17', 'markers=16'), text.replace('site=reacquire', 'site=reset'),
			text.replace('observed=unknown', 'observed=complete'), text.replace('result=ignored', 'result=verified')):
			self.assertFalse(run.valid_trace('frame_signal', 'reacquire', bad.encode()))

	def test_trace_order(self):
		for module in ('instrument', 'owned_instrument'):
			for case, boundary in run.load(module, run.here / f'{module}.py').CASES.items():
				text = proof(case, boundary)
				with self.subTest(case=case):
					self.assertTrue(run.valid_trace(case, boundary, text.encode()))
					lines = text.splitlines(True)
					for i, line in enumerate(lines):
						for replacement in ([], [line, line], ['unknown\n']):
							bad = lines[:i] + replacement + lines[i + 1:]
							self.assertFalse(run.valid_trace(case, boundary, ''.join(bad).encode()), (i, replacement))
						if i and lines[i - 1] != line:
							bad = lines[:i - 1] + [line, lines[i - 1]] + lines[i + 1:]
							self.assertFalse(run.valid_trace(case, boundary, ''.join(bad).encode()), i)

	def test_trace_identities(self):
		for case, boundary, label in [('slot_register', 'none', 'armed=0 event='),
			('frame_signal', 'reacquire', 'kind=1 fence='), ('upload_wait', 'publish_srv', 'wake=4294967295 event='),
			('destroy_wait', 'texture_reset', 'simulated_register=0x00000000 event='),
			('release_signal', 'back_buffers_clear', 'upload_fence=')]:
			with self.subTest(case=case):
				text = proof(case, boundary)
				prefix, rest = text.split(label, 1)
				for value in ('0' * 16, queue, fence, 'F' * 16, 'invalid'):
					bad = prefix + label + value + rest[16:]
					self.assertFalse(run.valid_trace(case, boundary, bad.encode()))
				bad = text.replace(boundary, 'wrong_guard') if boundary != 'none' else text
				self.assertFalse(run.valid_trace(case, 'wrong_guard', bad.encode()))

	def test_trace_values(self):
		for case, boundary, old, new in [
			('slot_register', 'none', 'synthetic=1 shown=0', 'synthetic=0 shown=1'),
			('slot_register', 'none', 'skipped=1 resets=1', 'skipped=0 resets=2'),
			('slot_register', 'none', 'armed=0', 'armed=1'),
			('slot_wait', 'reset', 'wake=4294967295', 'wake=0'),
			('frame_signal', 'reacquire', 'kind=1 fence=', 'kind=2 fence='),
			('frame_signal', 'reacquire', 'tag=2:5 id=0', 'tag=2:5 id=2'),
			('frame_signal', 'reacquire', 'issued=1 signal_error=-2147467259', 'issued=0 signal_error=0'),
			('upload_signal', 'upload_unwind', 'real=4 requested=5', 'real=5 requested=6'),
			('upload_register', 'upload_unwind', 'success=0 reads=1', 'success=1 reads=1'),
			('upload_early', 'publish_srv', 'real=5 still_incomplete=4', 'real=5 still_incomplete=5'),
			('upload_removed', 'publish_srv', 'shown=18446744073709551615', 'shown=4'),
			('upload_healthy', 'none', 'target=5 real=5 synthetic=0', 'target=5 real=4 synthetic=1'),
			('explicit_register', 'wait_return', 'registrations=1', 'registrations=0'),
			('recreate_wait', 'create_targets', 'caller=1 ordinal=2', 'caller=0 ordinal=2'),
			('release_healthy', 'none', 'allowed=1', 'allowed=0'),
			('resize_signal', 'back_buffers_clear', 'real_signal=not_issued', 'real_signal=0x00000000'),
			('shutdown_register', 'textures_clear', 'returned=false', 'returned=true'),
			('destroy_wait', 'texture_reset', 'before=texture_reset', 'before=textures_clear'),
			('destroy_wait', 'texture_reset', 'simulated_wait=0xffffffff', 'simulated_wait=0x00000000'),
			('destroy_wait', 'texture_reset', 'physical=16', 'physical=15'),
			('shutdown_removed', 'textures_clear', 'simulated=18446744073709551615', 'simulated=6')]:
			with self.subTest(case=case, old=old):
				text = proof(case, boundary)
				self.assertIn(old, text)
				self.assertFalse(run.valid_trace(case, boundary, text.replace(old, new, 1).encode()))

	def test_case_inventory(self):
		for name, targets in [('owned_instrument', ('release', 'resize', 'shutdown', 'destroy')),
			('instrument', ('frame', 'slot', 'upload', 'explicit', 'recreate'))]:
			cases = run.load(name, run.here / f'{name}.py').CASES
			names = {f'{target}_{fault}' for target in targets for fault in ('healthy', 'signal', 'register', 'wait', 'early', 'removed')
				if (target != 'slot' or fault != 'signal') and (target != 'frame' or fault in ('healthy', 'signal'))}
			self.assertEqual(set(cases), names)
			for case, boundary in cases.items():
				code, _ = run.expectation(case, boundary)
				self.assertEqual(code, 0 if case.endswith('_healthy') or case == 'slot_register' else 42)

	def test_controls(self):
		self.assertEqual(run.classify('frame_healthy', 'none', 0, banner + shader + healthy), 'passed')
		self.assertEqual(run.classify('slot_register', 'none', 0, rejected), 'passed')
		self.assertEqual(run.classify('frame_signal', 'reacquire', 42, red.replace('\n', '\r\n')), 'failed')
		for target in ('upload', 'release', 'resize', 'shutdown', 'destroy', 'explicit', 'recreate'):
			for fault in ('signal', 'register'):
				case = f'{target}_{fault}'
				action = 'signal the upload' if target == 'upload' else 'signal the flush'
				if fault == 'register':
					action = 'wait for the upload'
				text = red.replace('frame_signal', case).replace('signal the frame', action).replace('reacquire', 'boundary_2')
				with self.subTest(case=case):
					self.assertEqual(run.classify(case, 'boundary_2', 42, text), 'failed')
					self.assertEqual(run.classify(case, 'boundary_2', 42, text.replace(action, 'signal the frame')), 'error')

	def test_false_success(self):
		for fault in ('wait', 'early', 'removed'):
			case = f'slot_{fault}'
			observed = 'sentinel' if fault == 'removed' else 'unknown'
			text = f'INJECT case={case}\nCOMPLETION case={case} injected=1 physical=1 observed={observed} result=false_success boundary=reset\n'
			self.assertEqual(run.classify(case, 'reset', 42, text), 'failed')
			for bad in (text.replace('=false_success', '=ignored'), text.replace(f'observed={observed}', 'observed=complete'),
				text.replace('boundary=reset', 'boundary=none'), text.replace('physical=1', 'physical=0'), diagnostic + text):
				with self.subTest(case=case, bad=bad):
					self.assertEqual(run.classify(case, 'reset', 42, bad), 'error')

	def test_sentinel(self):
		for case, boundary in [('slot_removed', 'reset'), ('destroy_removed', 'texture_reset')]:
			with self.subTest(case=case):
				trace = proof(case, boundary)
				self.assertIn('observed=sentinel ', trace)
				self.assertTrue(run.valid_trace(case, boundary, trace.encode()))
				self.assertFalse(run.valid_trace(case, boundary, trace.replace('observed=sentinel', 'observed=removed').encode()))
				text = f'INJECT case={case}\nCOMPLETION case={case} injected=1 physical=1 observed=sentinel result=false_success boundary={boundary}\n'
				self.assertEqual(run.classify(case, boundary, 42, text), 'failed')
				self.assertEqual(run.classify(case, boundary, 42, text.replace('observed=sentinel', 'observed=removed')), 'error')

	def test_marker_mutations(self):
		for case, boundary, code, text in [('frame_healthy', 'none', 0, healthy), ('frame_signal', 'reacquire', 42, red),
			('slot_register', 'none', 0, rejected)]:
			for wrong in (1, 2, 3, -9, 0xc0000005, 0 if code == 42 else 42):
				self.assertEqual(run.classify(case, boundary, wrong, text), 'error')
			self.assertEqual(run.classify(case, boundary, None, text), 'timeout')
			self.assertEqual(run.classify(case, boundary, code, 'UNSAFE stop\n' + text), 'unsafe')
			for line in text.splitlines(keepends=True):
				for mutation in ('', line + line, line.replace(case, 'other') if case in line else 'other\n'):
					with self.subTest(line=line, mutation=mutation):
						self.assertEqual(run.classify(case, boundary, code, text.replace(line, mutation)), 'error')
			for extra in ('FAIL assertion\n', 'SKIP absent\n', 'D3D #42: message\n', 'DXGI #123: msg\n',
				'[flashgui] unexpected\n', 'warning C123\n', diagnostic, injection, skipped, total, '\n', '\x00'):
				for bad in (extra + text, text + extra):
					with self.subTest(case=case, extra=extra):
						self.assertEqual(run.classify(case, boundary, code, bad), 'error')
			for bad in (text[:-1], text.replace('physical=1', 'physical=0'), text.replace('injected=', 'injected=0'),
				text.replace('result=', 'result=ignored_'), text.replace('boundary=', 'boundary=wrong_')):
				self.assertEqual(run.classify(case, boundary, code, bad), 'error')

	def test_fault_diagnostics(self):
		for text in (red.replace('-2147467259', '0x80004005'), red.replace('signal', 'wait', 1),
			red.replace('frame fence', 'flush fence'), red.replace(injection + diagnostic, diagnostic + injection),
			red.replace('observed=unknown', 'observed=removed'), red + 'PASS frame_signal\n' + total,
			red.replace('injected=1', 'injected=0'), red.replace('ignored', 'verified')):
			self.assertEqual(run.classify('frame_signal', 'reacquire', 42, text), 'error')
		self.assertEqual(run.classify('frame_signal', 'none', 42, red.replace('reacquire', 'none')), 'error')
		self.assertEqual(run.classify('frame_signal', 'reacquire', 3, skipped), 'skipped')
		self.assertEqual(run.classify('frame_signal', 'reacquire', 3, skipped.replace('frame_signal', 'other')), 'error')
		self.assertEqual(run.classify('frame_signal', 'reacquire', 1, 'UNSAFE setup\n'), 'unsafe')


class c_launcher(unittest.TestCase):
	def setUp(self):
		scratch = run.root / '_scratch/completion-launcher'
		scratch.mkdir(parents=True, exist_ok=True)
		temp = tempfile.TemporaryDirectory(dir=scratch)
		self.addCleanup(temp.cleanup)
		self.root = Path(temp.name)
		self.source = self.root / '_scratch/night2/source'
		self.source.mkdir(parents=True)
		self.here = self.root / 'tests/native_completion'
		self.here.mkdir(parents=True)
		for name in ('run.py', 'probe.cpp', 'probe.h', 'owned_probe.cpp', 'owned_probe.h'):
			(self.here / name).write_bytes(name.encode())
		self.outputs = {'frame_signal': (42, red), 'slot_register': (0, rejected), 'frame_healthy': (0, healthy)}
		cases = run.load('instrument', run.here / 'instrument.py').CASES
		self.external = {**{case: cases[case] for case in self.outputs}, **cases}
		self.owned = run.load('owned_instrument', run.here / 'owned_instrument.py').CASES
		for case, boundary in {**self.external, **self.owned}.items():
			code, lines = run.expectation(case, boundary)
			self.outputs.setdefault(case, (code, '\n'.join(lines) + '\n'))
		self.module('instrument', self.external)
		self.module('owned_instrument', self.owned)
		self.manifest = self.source.parent / 'inputs.tsv'
		rows = []
		for i in range(105):
			path = self.source / f'{i}.h'
			path.write_bytes(str(i).encode())
			rows.append(f'{path.name}\t{run.resize.digest(path)}\n')
		self.manifest.write_bytes(''.join(rows).encode())
		archives = {}
		for config in ('Debug', 'Release'):
			archive = self.source / 'x64' / config / 'flashgui.lib'
			archive.parent.mkdir(parents=True)
			archive.write_bytes(config.encode())
			archives[config] = run.resize.digest(archive)
		self.traces = {case: proof(case, boundary).encode() for case, boundary in {**self.external, **self.owned}.items()}
		self.compiler = 0
		self.children = []
		self.compiles = 0
		self.args = ['_scratch/night2/source', '--configuration', 'Debug', '--out']
		stack = ExitStack()
		self.addCleanup(stack.close)
		for context in (patch.multiple(run, root=self.root, here=self.here),
			patch.multiple(run.resize, root=self.root, here=self.here, manifest_sha256=run.resize.digest(self.manifest), archives=archives),
			patch.dict(os.environ, VSCMD_ARG_TGT_ARCH='x64', CL='/bad', _CL_='/bad', LINK='/bad', _LINK_='/bad'),
			patch.object(run.desktop_batch, 'c_batch', run.desktop_batch.stand_in(run.resize.invoke)),
			patch.object(subprocess, 'run', self.execute), redirect_stdout(StringIO()), redirect_stderr(StringIO())):
			stack.enter_context(context)

	def module(self, name, cases):
		(self.here / f'{name}.py').write_text(f'CASES = {cases!r}\n' + '''
def instrument(source, work):
	unit = work / 'backend.cpp'
	unit.write_bytes(b'backend')
	(work / 'private.h').write_bytes(b'header')
	return [unit]
''', encoding='utf-8')

	def execute(self, command, *, cwd, env, timeout, stdout, stderr):
		self.assertEqual(stderr, subprocess.STDOUT)
		self.assertTrue(all(not env[key] for key in ('CL', '_CL_', 'LINK', '_LINK_')))
		self.assertEqual(env['TEMP'], str(cwd))
		owned = cwd.parent.name.startswith('owned')
		worker = 'owned_probe' if owned else 'probe'
		if command[0] == 'cl':
			self.compiles += 1
			self.assertEqual(timeout, 120)
			self.assertEqual('/DFLASHGUI_TEST_OWNED_PIXELS' in command, owned)
			self.assertIn('/MT' if owned else '/MTd', command)
			self.assertIn('/WX', command)
			self.assertIn(self.source / 'x64' / ('Release' if owned else 'Debug') / 'flashgui.lib', command)
			self.assertEqual(command[command.index('/I') + 1], cwd)
			self.assertEqual([p for p in command if str(p).endswith('.cpp')],
				[self.here / f'{worker}.cpp', run.resize.support[0], cwd / 'backend.cpp'])
			(cwd / f'{worker}.exe').write_bytes(b'fake')
			code, text = self.compiler, 'compiler log\n'
		else:
			self.assertEqual(command[:2], [cwd / f'{worker}.exe', '--case'])
			self.assertEqual(timeout, 75)
			self.children.append(command[2])
			code, text = self.outputs[command[2]]
			data = self.traces[command[2]]
			if data is not None and code != 3:
				(cwd / f'{command[2]}.trace').write_bytes(data)
		stdout.write(text.encode())
		if code is None:
			raise subprocess.TimeoutExpired(command, timeout)
		return SimpleNamespace(returncode=code)

	def summary(self, directory):
		out = self.root / '_scratch' / directory
		data = (out / 'summary.json').read_bytes()
		self.assertEqual((out / 'summary.sha256').read_text(), hashlib.sha256(data).hexdigest() + '  summary.json\n')
		return json.loads(data)

	def test_batch(self):
		self.assertEqual(run.main(self.args + ['_scratch/logs']), 1)
		self.assertEqual(self.children, list(self.external))
		self.assertEqual(self.compiles, 1)
		summary = self.summary('logs')
		self.assertEqual([summary[key] for key in ('exit', 'passed', 'failed', 'error', 'not_run')], [1, 6, 19, 0, 0])
		self.assertEqual([row['status'] for row in summary['results'][:3]], ['failed', 'passed', 'passed'])
		out = self.root / '_scratch/logs'
		paths = {'inputs.tsv': self.manifest, '../native_resize/run.py': run.helper}
		for config in ('Debug', 'Release'):
			key = f'x64/{config}/flashgui.lib'
			paths[key] = self.source / key
		for name in ('run.py', 'probe.cpp', 'instrument.py', 'probe.h'):
			paths[name] = self.here / name
		for name in ('work/backend.cpp', 'work/private.h', 'compiler.log', 'work/probe.exe', *[r['log'] for r in summary['results']]):
			paths[name] = out / name
		for row in summary['results']:
			self.assertEqual(row['trace'], f"work/{row['case']}.trace")
			paths[row['trace']] = out / row['trace']
		for key, path in paths.items():
			self.assertEqual(summary['sha256'][key], hashlib.sha256(path.read_bytes()).hexdigest())
		with self.assertRaises(FileExistsError):
			run.main(self.args + ['_scratch/logs'])
		self.assertEqual(self.summary('logs'), summary)

	def test_owned(self):
		self.outputs['release_healthy'] = 0, healthy.replace('frame_healthy', 'release_healthy')
		self.args[2] = 'Release'
		self.assertEqual(run.main(self.args + ['_scratch/owned', '--owned', '--case', 'release_healthy']), 0)
		self.assertEqual(self.children, ['release_healthy'])
		summary = self.summary('owned')
		self.assertTrue(summary['owned'])
		self.assertIn('owned_instrument.py', summary['sha256'])
		self.assertIn('work/owned_probe.exe', summary['sha256'])

	def test_stop(self):
		for status, code, text in [('unsafe', 42, 'UNSAFE under test\n' + red), ('timeout', None, red),
			('skipped', 3, skipped), ('error', 1, 'FAIL frame_signal: probe.cpp:7: false\n'), ('bad', 42, red + red)]:
			with self.subTest(status=status):
				self.children.clear()
				self.outputs['frame_signal'] = code, text
				self.assertEqual(run.main(self.args + ['_scratch/' + status]), 3 if code == 3 else 2)
				self.assertEqual(self.children, ['frame_signal'])
				summary = self.summary(status)
				self.assertEqual(summary['not_run'], 24)
				self.assertEqual(summary['failed'], 0)
				self.assertEqual(summary['results'][0]['status'], 'error' if status == 'bad' else status)
				self.assertEqual(summary['sha256']['frame_signal.log'], hashlib.sha256(text.encode()).hexdigest())

	def test_invalid_trace(self):
		for name, data in [('missing', None), ('empty', b''), ('stale', self.traces['slot_register']), ('no_signal', b'other\n')]:
			self.children.clear()
			self.traces['frame_signal'] = data
			self.assertEqual(run.main(self.args + ['_scratch/' + name]), 2)
			self.assertEqual(self.children, ['frame_signal'])
			summary = self.summary(name)
			self.assertEqual(summary['error'], 1)
			if data is not None:
				self.assertEqual(summary['sha256']['work/frame_signal.trace'], hashlib.sha256(data).hexdigest())

	def test_contradictory_trace(self):
		for case, old, new in [('slot_register', b'SetEventOnCompletion=E_FAIL', b'SetEventOnCompletion=S_OK'),
			('frame_signal', b'synthetic Signal=E_FAIL', b'synthetic Signal=S_OK'),
			('upload_wait', b'still_incomplete=4', b'still_incomplete=5'), ('destroy_wait', b'allowed=0', b'allowed=1')]:
			with self.subTest(case=case):
				owned = case in self.owned
				name = ('owned-' if owned else 'external-') + case
				self.args[2] = 'Release' if owned else 'Debug'
				self.assertEqual(self.traces[case].count(old), 1)
				self.traces[case] = self.traces[case].replace(old, new)
				args = self.args + ['_scratch/' + name, '--case', case]
				self.assertEqual(run.main(args + (['--owned'] if owned else [])), 2)
				self.assertEqual(self.summary(name)['results'][0]['status'], 'error')

	def test_stale_trace(self):
		def mutate(command, **options):
			result = self.execute(command, **options)
			path = options['cwd'] / 'frame_signal.trace'
			if command[0] != 'cl':
				os.utime(path, (1, 1))
			elif options['cwd'].parent.name == 'existing':
				path.write_bytes(self.traces['frame_signal'])
			return result

		with patch.object(subprocess, 'run', mutate):
			with self.assertRaisesRegex(ValueError, 'preexisting trace'):
				run.main(self.args + ['_scratch/existing'])
			self.assertFalse(self.children)
			self.assertEqual(run.main(self.args + ['_scratch/oldtrace']), 2)
			self.assertEqual(self.children, ['frame_signal'])
		for name in ('existing', 'oldtrace'):
			summary = self.summary(name)
			self.assertEqual(summary['exit'], 2)
			self.assertIn('work/frame_signal.trace', summary['sha256'])

	def test_build_failure(self):
		for code in (1, None):
			self.compiler = code
			with self.assertRaisesRegex(ValueError, 'build failed'):
				run.main(self.args + ['_scratch/compile' + str(code)])
			summary = self.summary('compile' + str(code))
			self.assertEqual(summary['exit'], 2)
			self.assertEqual(summary['compiler_exit'], code)
			self.assertIn('compiler.log', summary['sha256'])
			self.assertIn('work/probe.exe', summary['sha256'])
			self.assertFalse(self.children)

	def test_changed_build_inputs(self):
		def mutate(command, **options):
			result = self.execute(command, **options)
			(options['cwd'] / 'private.h').write_bytes(b'changed')
			return result

		with patch.object(subprocess, 'run', mutate), self.assertRaisesRegex(ValueError, 'changed build input'):
			run.main(self.args + ['_scratch/modified'])
		self.assertFalse(self.children)
		self.assertEqual(self.summary('modified')['exit'], 2)

	def test_pins(self):
		for i, path in enumerate([self.source / 'x64/Release/flashgui.lib', self.source / 'x64/Debug/flashgui.lib',
			self.manifest, self.source / '104.h']):
			data = path.read_bytes()
			path.write_bytes(data + b'x')
			with self.subTest(path=path), self.assertRaises(ValueError):
				run.main(self.args + [f'_scratch/stale{i}'])
			self.assertEqual(self.summary(f'stale{i}')['stage'], 'setup')
			path.write_bytes(data)
		with self.assertRaisesRegex(ValueError, 'stale'):
			os.utime(self.source / 'x64/Debug/flashgui.lib', (1, 1))
			run.main(self.args + ['_scratch/old'])
		(self.source / 'extra.h').write_bytes(b'shadow')
		with self.assertRaisesRegex(ValueError, 'unreviewed input'):
			run.main(self.args + ['_scratch/shadow'])
		self.assertEqual(self.compiles, 0)

	def test_arguments(self):
		for out in ('outside', '_scratch', '_scratch/../escape', '_scratch/night2/o', '_scratch/bad:stream'):
			with self.subTest(out=out), self.assertRaises(ValueError):
				run.main(self.args + [out])
		for extra in (['--case', 'release_healthy'], ['--case', 'frame_signal', '--owned'], ['--conf', 'Release']):
			with self.assertRaises(SystemExit):
				run.main(self.args + ['_scratch/bad', *extra])
		with patch.dict(os.environ, VSCMD_ARG_TGT_ARCH='x86'), self.assertRaises(SystemExit):
			run.main(self.args + ['_scratch/bad'])
		for cases in ({}, self.owned, dict(self.external, frame_wait='reset'), dict(self.external, slot_signal='reset'),
			{k: v for k, v in self.external.items() if k != 'slot_register'}, dict(self.external, frame_signal='bad name'),
			dict(self.external, frame_signal='none'), dict(self.external, frame_healthy='reacquire'), {'../escape': 'none'}):
			self.module('instrument', cases)
			with self.subTest(cases=cases), self.assertRaises((SystemExit, ValueError)):
				run.main(self.args + ['_scratch/bad'])
		self.assertEqual(self.compiles, 0)


class c_sources(unittest.TestCase):
	def test_indexed_draw(self):
		# exercise the current replay with the otherwise frozen source the probes support
		source = run.root / '_scratch/hosted-d/source'
		header = Path('flashgui/dx12_pipeline.h')
		replay = (run.root / header).read_text(encoding='utf-8-sig')
		call = 'list->DrawIndexedInstanced(indexed ? draw.index_count : 6, draw_count, draw.first_index, 0, draw.first_instance);'
		self.assertEqual(replay.count(call), 1)
		read = Path.read_text

		def stage(module, text):
			def overlay(path, **kwargs):
				return text if path == source / header else read(path, **kwargs)

			with tempfile.TemporaryDirectory(dir=run.root / '_scratch') as work, patch.object(Path, 'read_text', overlay):
				module.instrument(source, Path(work))
				return read(Path(work) / header.name, encoding='utf-8')

		for name, probe in (('instrument', 'completion_probe::draw(list, texture, draw_count);'), ('owned_instrument', 'owned_probe::draw(list, draw_count);')):
			module = run.load(name, run.here / f'{name}.py')
			with self.subTest(module=name):
				self.assertEqual(stage(module, replay).count(probe + '\n\t\t\t' + call), 1)
			for other in ('', call + call, '// ' + call, call.replace('draw.first_index', '0'), call.replace('draw_count', '1')):
				with self.subTest(module=name, other=other), self.assertRaises(ValueError):
					stage(module, replay.replace(call, other))

	def test_staging(self):
		for folder in ('night2', run.resize.merged['folder'], 'hosted-d', 'hosted-e/stage2'):
			source = run.root / '_scratch' / folder / 'source'
			for name in ('instrument', 'owned_instrument'):
				module = run.load(name, Path(run.__file__).with_name(name + '.py'))
				with self.subTest(folder=folder, module=name), tempfile.TemporaryDirectory() as work:
					units = module.instrument(source, Path(work))
					self.assertEqual(units[-1].name == 'dx12_custody.cpp', folder != 'night2')
					self.assertEqual((Path(work) / 'dx12_pipeline.h').is_file(), folder.startswith('hosted'))
					self.assertEqual((Path(work) / 'dx12_hosted_inventory.h').is_file(), folder.startswith('hosted-e'))

	def test_merged_pins(self):
		hashes = {}
		source = run.root / '_scratch' / run.resize.merged['folder'] / 'source'
		run.verify(source, hashes)
		self.assertEqual(hashes['inputs.tsv'], run.resize.merged['manifest'])
		self.assertEqual(hashes['x64/Debug/flashgui.lib'], run.resize.merged['archives']['Debug'])
		with self.assertRaises(ValueError):
			run.verify(source, hashes, 'a' * 64)


if __name__ == '__main__':
	unittest.main()
