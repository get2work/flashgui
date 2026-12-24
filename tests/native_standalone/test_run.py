"""CPU-only launcher checks. No compiler, worker or GPU: transcripts are generated and processes are mocked."""

from contextlib import redirect_stdout
import hashlib
from io import StringIO
import json
from pathlib import Path
import re
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import Mock, patch

import control
import expected
import judge
import run


total = 'Total: 1, passed: 1, failed: 0, skipped: 0'
recorded = json.loads((run.here / 'baseline.json').read_text())
judged = [name for name, case in expected.cases.items() if case.today != 'guarded']


def one(value, default='0'):
	return default if value is None else str(value[0] if isinstance(value, tuple) else value)


def state_line(case, want):
	facts = dict(created=0, modules=0, pins=0, quits=0, presents=0, pixels=0, faults=0, blocked=0, after=expected.quiet)
	facts['classes'] = 1 if one(want.windows) != '0' else 0
	facts.update({key: one(value) for key, value in want.more.items()})
	return (f'STATE case={case} at={want.at} kept={one(want.kept)} extra=none events={one(want.events)} windows={one(want.windows)} '
		f'visible={one(want.visible)} ' + ' '.join(f'{key}={facts[key]}' for key in ('created', 'classes', 'modules', 'pins', 'quits',
		'presents', 'pixels', 'faults', 'blocked', 'after')))


def site_line(case, site):
	return (f'INJECT case={case} call={site.call} target={site.target}#1 role={site.role} queue={site.queue} scope={site.scope} value=1 '
		f'shown={site.shown} native={site.native} gate={site.gate} work={site.work}')


def passing(case, step):
	"""What a safe implementation would print."""
	entry = expected.cases[case]
	sites = entry.expected_sites(step)
	if step == 1:
		sites += entry.may
	*states, last = entry.expected_states(step)
	lines = [expected.banner, *(site_line(case, site) for site in sites), *(state_line(case, want) for want in states),
		f'PASS {case}', total, state_line(case, last)]
	if case not in ('window_creation', 'window_binding'):
		lines.append('DRAINED queue#1 marker=9 device=S_OK')
	return [*lines, f'VERDICT case={case} result=verified debug=clean']


def text(lines):
	return '\n'.join(lines) + '\n'


def disposition(case, step, code, lines):
	return judge.classify(case, step, code, text(lines))[0]


class c_table(unittest.TestCase):
	def test_shape(self):
		first = {name: case for name, case in expected.cases.items() if case.step <= 2}
		self.assertEqual(len(first), 164)
		self.assertEqual({today: sum(case.today == today for case in first.values()) for today in ('passed', 'red', 'unreached', 'guarded')},
			dict(passed=20, red=119, unreached=3, guarded=22))
		self.assertEqual([sum(expected.cases[name].step == step for name in judged) for step in (1, 2)], [55, 87])
		self.assertEqual([len(expected.selected(step)) for step in (1, 2)], [80, 164])
		for name, case in expected.cases.items():
			for step in expected.steps:
				states = case.expected_states(step)
				self.assertEqual(len({want.at for want in states}), len(states), name)
				# every judged case says what is left at process exit, by kind and count
				self.assertEqual(states[-1].at if name in judged else 'exit', 'exit', name)

	def test_inventory(self):
		self.assertEqual(expected.inventory(1), 'device:1,queue:1,chain:1,allocator:3,list:3,fence:3,heap:2,root:1,pso:1,texture:3,'
			'buffer:2,upload:2,backbuffer:2')
		self.assertEqual(sum(judge.count(expected.inventory(2, 2)).values()), 2 + 2 * 22 + 2)

	def test_worker_cases(self):
		source = (run.here / 'cases.cpp').read_text()
		names = re.findall(r'^STANDALONE(?:_EXIT|_RECOVERY|_LIMIT|_RETENTION)?_CASE\((\w+),', source, re.M)
		for group in re.findall(r'^STANDALONE_FAULTS\((\w+),', source, re.M):
			names += [f'{group}_{fault}' for fault in ('register', 'wait', 'early', 'sentinel')]
		self.assertEqual(sorted(names), sorted([*expected.cases, *run.rescues]))


class c_judge(unittest.TestCase):
	def test_safe_implementation(self):
		for step in expected.steps:
			for case in expected.selected(step):
				if case in judged:
					with self.subTest(case=case, step=step):
						self.assertEqual(judge.classify(case, step, 0, text(passing(case, step))), ('passed', []))

	def test_every_fact_counts(self):
		"""One wrong number in one STATE line turns the case red, never green and never an error."""
		for case in judged:
			lines = passing(case, 2)
			for i, line in enumerate(lines):
				if not line.startswith('STATE'):
					continue
				for old, new in [(r'kept=\S+', 'kept=device:9'), (r'events=\d+', 'events=99'), (r'windows=\d+', 'windows=99'),
					(r'modules=\d+', 'modules=99')]:
					bad = re.sub(old, new, line, count=1)
					with self.subTest(case=case, line=i, new=new):
						self.assertEqual(disposition(case, 2, 0, [*lines[:i], bad, *lines[i + 1:]]), 'red')

	def test_leak_everything(self):
		"""The reviewer's wrong fix: nothing is ever released, no window goes away."""
		for case, facts in [('healthy', dict(kept=expected.inventory(2, 2), windows=2, events=6)), ('healthy', dict(windows=2, visible=2)),
			('healthy', dict(presents=3)), ('close_failed', dict(kept=expected.inventory(1), events=3)), ('two_contexts', dict(pixels=0)),
			('shutdown_signal', dict(visible=1)), ('removed', dict(events=3))]:
			lines = passing(case, 2)
			at = max(i for i, line in enumerate(lines) if line.startswith('STATE'))
			for key, value in facts.items():
				lines[at] = re.sub(fr'\b{key}=\S+', f'{key}={value}', lines[at])
			with self.subTest(case=case, facts=facts):
				self.assertEqual(disposition(case, 2, 0, lines), 'red')

	def test_work_after_a_failure(self):
		for case in ('frame_signal', 'upload_register', 'shutdown_wait', 'startup_white', 'unload_two', 'latched_release', 'present_removed',
			'resize_desc_removed', 'statistics_query_removed', 'startup_buffer_removed'):
			for call in ('signals', 'waits', 'registrations', 'executes', 'presents'):
				lines = [line.replace(f'{call}:0', f'{call}:1') for line in passing(case, 2)]
				with self.subTest(case=case, call=call):
					self.assertEqual(disposition(case, 2, 0, lines), 'red')

	def test_wrong_site(self):
		"""The fault must hit the intended call, object kind, queue and public call. Numbers and values stay free."""
		for case in judged:
			lines = passing(case, 2)
			at = next((i for i, line in enumerate(lines) if line.startswith('INJECT')), None)
			if at is None:
				continue
			for key in ('case', 'call', 'target', 'role', 'queue', 'scope', 'shown', 'native', 'gate', 'work'):
				bad = re.sub(fr'\b{key}=\S+', f'{key}=other', lines[at], count=1)
				with self.subTest(case=case, key=key):
					self.assertEqual(disposition(case, 2, 0, [*lines[:at], bad, *lines[at + 1:]]), 'error')
			free = lines[at].replace('#1 ', '#7 ').replace('value=1', 'value=12')
			self.assertEqual(disposition(case, 2, 0, [*lines[:at], free, *lines[at + 1:]]), 'passed')

	def test_missing_or_doubled_line(self):
		for case in judged:
			lines = passing(case, 2)
			for i in range(len(lines)):
				with self.subTest(case=case, line=lines[i][:40]):
					self.assertIn(disposition(case, 2, 0, lines[:i] + lines[i + 1:]), ('error', 'red'))
					self.assertIn(disposition(case, 2, 0, lines[:i + 1] + lines[i:]), ('error', 'red'))

	def test_unsafe_end(self):
		for case in recorded:
			lines = recorded[case]['lines']
			code = recorded[case]['exit']
			for bad_code, output, result in [(43, lines, 'unsafe'), (code, [*lines, f'UNSAFE case={case} site=device'], 'unsafe'),
				(43, [f'UNSAFE case={case} site=watchdog'], 'timeout'), (43, [f'UNSAFE case={case} site=proof timeout'], 'timeout'),
				(None, lines, 'timeout'), (0xc0000005, lines, 'crash'), (-1, lines, 'crash'), (1, lines, 'error'), (3, lines, 'error'),
				(code, [*lines, 'D3D #921: deleted while in use'], 'error')]:
				with self.subTest(case=case, code=bad_code, last=output[-1][:40]):
					self.assertEqual(disposition(case, 1, bad_code, output), result)
			self.assertEqual(judge.classify(case, 1, code, '')[0], 'error')
			# an abort or assertion is never a red or a skip, whatever was printed before or after it and whatever code is left
			skip = [f'SKIP {case}: trace.cpp:10: WARP adapter unavailable', 'Total: 1, passed: 0, failed: 0, skipped: 1']
			for bad_code, output in [(4, lines), (4, []), (4, skip), (4, ['Test runner aborted']), (3, ['Test runner aborted', *skip]),
				(code, ['Test runner aborted', *lines]), (code, ['x.cpp(1) : Assertion failed: x', *lines])]:
				with self.subTest(case=case, code=bad_code, first=output[:1]):
					self.assertEqual(disposition(case, 1, bad_code, output), 'unsafe')
			self.assertEqual(judge.classify(case, 1, code, text(lines)[:-1])[0], 'error')

	def test_guards_never_pass(self):
		for name in recorded:
			if name not in judged:
				lines = recorded[name]['lines']
				self.assertEqual(disposition(name, 1, 42, lines), 'guarded')
				self.assertEqual(disposition(name, 1, 42, [line.replace('scope=guard', 'scope=shutdown') for line in lines]), 'error')
				self.assertEqual(disposition(name, 1, 0, passing('healthy', 1)), 'error')

	def test_unwind_steps(self):
		first = passing('unwind_white', 1)
		second = passing('unwind_white', 2)
		self.assertEqual([disposition('unwind_white', step, 0, lines) for step in (1, 2) for lines in (first, second)],
			['passed', 'red', 'red', 'passed'])

	def test_optional_fault(self):
		"""Only the listed call may fail in addition, and it need not be made."""
		lines = passing('removed_signal', 1)
		at = next(i for i, line in enumerate(lines) if line.startswith('INJECT'))
		self.assertEqual(disposition('removed_signal', 1, 0, lines), 'passed')
		self.assertEqual(disposition('removed_signal', 1, 0, lines[:at] + lines[at + 1:]), 'passed')
		self.assertEqual(disposition('removed_signal', 1, 0, [*lines[:at], lines[at].replace('role=flush', 'role=frame'), *lines[at + 1:]]), 'error')
		self.assertEqual(disposition('removed_signal', 1, 0, lines[:at + 1] + lines[at:]), 'error')

	def test_other_thread(self):
		"""Healthy: nothing but the window may stay. Failed: everything has to."""
		for case, old, new in [('thread_reset', 'kept=none', f'kept={expected.inventory()}'), ('thread_destroy', 'kept=none', 'kept=device:1'),
			('thread_destroy', 'extra=none', 'extra=factory:1'), ('thread_destroy', 'blocked=1', 'blocked=0'), ('thread_ended', 'events=0', 'events=3'),
			('thread_destroy_failed', f'kept={expected.inventory()}', 'kept=none'), ('thread_destroy_failed', 'signals:0', 'signals:1')]:
			lines = passing(case, 1)
			self.assertTrue(any(old in line for line in lines), case)
			with self.subTest(case=case, new=new):
				self.assertEqual(disposition(case, 1, 0, [line.replace(old, new) for line in lines]), 'red')

	def test_unknown_event(self):
		"""E_FAIL keeps everything in both steps, a refused registration nothing."""
		for case, step, last in [('upload_register_opened', 1, True), ('upload_register_opened', 2, True), ('upload_memory_opened', 1, False),
			('upload_memory_opened', 2, False), ('upload_signal_opened', 1, False), ('upload_signal_opened', 2, True),
			('upload_wait_opened', 2, True), ('upload_early_opened', 2, True), ('event_unknown', 1, True), ('event_unknown_wait', 1, True),
			('event_unknown_early', 1, True), ('proof_device_read', 2, False), ('proof_device_wake', 2, False)]:
			with self.subTest(case=case, step=step):
				self.assertEqual(expected.cases[case].expected_states(step)[-1].kept != 'none', last)

	def test_skip(self):
		skip = 'SKIP healthy: trace.cpp:10: WARP adapter unavailable\nTotal: 1, passed: 0, failed: 0, skipped: 1\n'
		self.assertEqual(judge.classify('healthy', 1, 3, skip)[0], 'skipped')
		for bad in (skip.replace('WARP', 'other'), skip.replace('healthy', 'blocked'), 'x\n' + skip):
			self.assertEqual(judge.classify('healthy', 1, 3, bad)[0], 'error')
		with self.assertRaises(ValueError):
			judge.classify('unknown', 1, 0, '')

	def test_native_order(self):
		reference = (run.here / 'healthy.trace').read_bytes()
		order = judge.native_order(reference)
		self.assertEqual(sum(line.startswith('ExecuteCommandLists') for line in order), 22)
		allowed = reference.replace(b'DestroyWindow window#1 = 1\n', b'').replace(b'Release device#1\n',
			b'GetDeviceRemovedReason = 0x00000000\nRelease device#1\nDestroyWindow window#1 = 1\nFreeLibrary\n')
		self.assertNotEqual(allowed, reference)
		self.assertEqual(judge.native_order(allowed), order)
		# one proof read after a wait is allowed, a second is not
		woken = b'WaitForSingleObject event#1 = 0x0\n'
		read = b'GetCompletedValue fence#1 = 6\n'
		waited = (run.here / 'exit_context.trace').read_bytes()
		self.assertEqual(waited.count(woken), 1)
		self.assertEqual(judge.native_order(waited.replace(woken, woken + read)), judge.native_order(waited))
		self.assertNotEqual(judge.native_order(waited.replace(woken, woken + read * 2)), judge.native_order(waited))
		# DirectWrite may go later, but it has to go
		moved = reference.replace(b'Release dwrite#1\n', b'').replace(b'Release device#1\n', b'Release device#1\nRelease dwrite#1\n')
		self.assertNotEqual(moved, reference)
		self.assertEqual(judge.native_order(moved), order)
		for case in ('healthy', 'exit_legacy', 'thread_reset'):
			lines = passing(case, 1)
			last = max(i for i, line in enumerate(lines) if line.startswith('STATE'))
			lines[last] = lines[last].replace('extra=none', 'extra=dwrite:1')
			self.assertEqual(disposition(case, 1, 0, lines), 'red')
		for old, new in [(b'Release chain#1\n', b''), (b'Signal queue#1 fence#1 value=2\n', b'Signal queue#1 fence#1 value=2\n' * 2),
			(b'Release texture#1\nRelease texture#2\n', b'Release texture#2\nRelease texture#1\n')]:
			self.assertIn(old, reference)
			self.assertNotEqual(judge.native_order(reference.replace(old, new, 1)), order)


	def test_order_problem(self):
		self.assertIsNone(judge.order_problem(['a', 'b'], ['a', 'b']))
		self.assertEqual(judge.order_problem(['a', 'c'], ['a', 'b']), 'call 2: c instead of b')
		self.assertEqual(judge.order_problem(['a'], ['a', 'b']), 'call 2: nothing instead of b')
		self.assertEqual(judge.order_problem(['a', 'b'], ['a']), 'call 2: b instead of nothing')

	def test_unasked_proof(self):
		signal, passed, asked = 'Signal queue#1 fence#2 value=7\n', 'GetCompletedValue fence#2 = 7\n', 'GetDeviceRemovedReason = 0x00000000\n'
		for trace, found in [(signal + passed + asked + 'Reset allocator#1\n', False), (signal + passed + 'Reset allocator#1\n' + asked, True),
			(signal + asked + passed + 'Reset allocator#1\n', True), (signal + passed + 'test: x\n' + asked, False),
			# a fence that has not passed, or was never signaled, proves nothing and needs no question
			(signal + 'GetCompletedValue fence#2 = 6\nSetEventOnCompletion fence#2 value=7 event#1\n', False),
			('GetCompletedValue fence#2 = 0\nReset allocator#1\n', False),
			# several fences may be read before one question
			(signal + passed + 'GetCompletedValue fence#3 = 1\n' + asked + 'Release texture#1\n', False)]:
			with self.subTest(trace=trace):
				self.assertEqual(judge.unasked_proof(trace.encode()) is not None, found)

	def test_late_removal(self):
		"""Released at shutdown or by the next setup, but not left behind."""
		lines = passing('latched_removed_late', 2)
		for kept, events, windows, result in [('none', 0, 0, 'passed'), (expected.inventory(1), 3, 1, 'passed'), ('device:1', 0, 0, 'red')]:
			at = next(i for i, line in enumerate(lines) if ' at=end ' in line)
			line = re.sub(r'kept=\S+', f'kept={kept}', lines[at]).replace('events=0', f'events={events}').replace('windows=0', f'windows={windows}')
			line = line.replace('classes=0', f'classes={windows}')
			with self.subTest(kept=kept):
				self.assertEqual(disposition('latched_removed_late', 2, 0, [*lines[:at], line, *lines[at + 1:]]), result)


class c_baseline(unittest.TestCase):
	def test_recorded(self):
		self.assertEqual(set(recorded), set(expected.selected(2)))
		for case, entry in ((name, expected.cases[name]) for name in recorded):
			log = text(recorded[case]['lines'])
			code = recorded[case]['exit']
			status, _ = judge.classify(case, entry.step, code, log)
			with self.subTest(case=case):
				self.assertEqual(status, entry.today)
				self.assertIsNone(judge.baseline_problem(case, status, code, log, recorded))
				self.assertIsNotNone(judge.baseline_problem(case, status, code, log.replace('marker=', 'marker=1', 1).replace(
					'device=removed', 'device=S_OK', 1), recorded))
				self.assertIsNotNone(judge.baseline_problem(case, 'passed' if status != 'passed' else 'red', code, log, recorded))


class c_inputs(unittest.TestCase):
	def test_pins(self):
		self.assertEqual(len(run.verify(run.baseline)), 107)
		with self.assertRaisesRegex(ValueError, 'preserved'):
			run.verify(run.root / '_scratch/night2/source')
		for pin in ('0' * 63, 'A' * 64):
			with self.assertRaisesRegex(ValueError, 'reviewed'):
				run.verify(run.root / '_scratch/night2/source', pin)
		with self.assertRaisesRegex(ValueError, 'reviewed'):
			run.verify(run.baseline, run.manifest)
		with patch.object(run, 'manifest', '0' * 64), self.assertRaisesRegex(ValueError, 'unreviewed'):
			run.verify(run.baseline)
		original = run.digest
		changed = run.baseline / 'flashgui/window.cpp'
		with patch.object(run, 'digest', lambda path: '0' * 64 if path == changed else original(path)):
			with self.assertRaisesRegex(ValueError, 'changed input: flashgui/window.cpp'):
				run.verify(run.baseline)

	def test_reviewed_copy(self):
		scratch = run.root / '_scratch/standalone-tests'
		scratch.mkdir(parents=True, exist_ok=True)
		with tempfile.TemporaryDirectory(dir=scratch) as temp, patch.object(run, 'root', Path(temp)):
			source = Path(temp) / '_scratch/copy/source'
			(source / 'flashgui').mkdir(parents=True)
			(source / 'flashgui/window.cpp').write_bytes(b'int x;\n')
			pin = run.digest(source / 'flashgui/window.cpp')
			listing = source.parent / 'inputs.tsv'
			listing.write_bytes(f'flashgui/window.cpp\t{pin}\n'.encode())
			self.assertEqual(run.verify(source, run.digest(listing)), {'flashgui/window.cpp': pin})
			with self.assertRaisesRegex(ValueError, 'unreviewed'):
				run.verify(source, '0' * 64)
			(source / 'flashgui/window.cpp').write_bytes(b'int y;\n')
			with self.assertRaisesRegex(ValueError, 'changed input'):
				run.verify(source, run.digest(listing))

	def test_census(self):
		original = (run.baseline / 'flashgui/dx12_backend.cpp').read_text(encoding='utf-8-sig')
		for call in ('', '// device->CreatePlacedResource(', 'texture.CopyTo(&out);', 'texture.CopyTo(IID_PPV_ARGS(&out));'):
			run.census('flashgui/dx12_backend.cpp', original + f'\n{call}\n')
		for call in ('WaitForSingleObjectEx(a)', 'WaitForMultipleObjects(a)', 'CreateEventExW(a)', 'device->CreatePlacedResource(a)',
			'device->CreateCommittedResource2(a)', 'device->CopyDescriptorsSimple(a)', 'swapchain->Present1(a)', 'swapchain->ResizeBuffers1(a)',
			'std::this_thread::sleep_for(a)', 'std::this_thread::yield()', 'SwitchToThread()', 'SleepEx(a)',
			'ResetEvent(a)', 'SetEvent(a)', 'ShowWindowAsync(a)', 'SetWindowPos(a)', 'TryAcquireSRWLockExclusive(a)', 'std::this_thread::get_id()'):
			with self.subTest(call=call), self.assertRaisesRegex(ValueError, 'cannot observe'):
				run.census('flashgui/dx12_backend.cpp', original + f'\n{call};\n')

	def test_hosted_backend(self):
		"""Only this one file may use calls the hooks do not know, and only because it is not linked."""
		call = 'void f(ID3D12GraphicsCommandList* list) { list->CopyTextureRegion(a); }\n'
		run.census('flashgui/dx12_hosted_backend.cpp', call)
		for name in ('dx12_hosted_backend.h', 'dx12_hosted_inventory.h', 'dx12_hosted_other.cpp', 'dx12_custody.cpp', 'dx12_pipeline.h', 'hosted.cpp',
			'hosted_uploads.h', 'renderer.cpp', 'other/dx12_hosted_backend.cpp'):
			for text in (call, 'auto f(auto* list) { list->CopyTextureRegion(a); }\n'):
				with self.subTest(name=name, text=text), self.assertRaisesRegex(ValueError, 'CopyTextureRegion'):
					run.census(f'flashgui/{name}', text)
		run.census('flashgui/fonts.cpp', 'factory->CreateTextLayout(a);')
		earlier = ['flashgui/dx12_backend.cpp', 'flashgui/hosted.cpp', 'flashgui/backend.h', 'flashgui/shaders/quad_vs.c']
		self.assertEqual(run.library_units(earlier), (earlier[:2], ()))
		self.assertEqual(run.library_units([*earlier, run.hosted]), (earlier[:1], run.hosted_only))

	def test_personal_path(self):
		for spelling in (str(run.root), str(run.root).upper(), str(run.root).replace('\\', '/'), str(Path.home())):
			for code in ('ascii', 'utf-16-le'):
				self.assertTrue(run.personal(b'\0\1' + spelling.encode(code) + b'\0'))
		self.assertFalse(run.personal(b'source\\flashgui\\images\\stb_image.h'))
		for name in run.harness:
			self.assertFalse(run.personal((run.here / name).read_bytes()), name)

	def test_controls(self):
		for name, edit in control.edits.items():
			original = (run.baseline / name).read_text(encoding='utf-8-sig')
			self.assertNotEqual(edit(original), original)
			with self.subTest(name=name), self.assertRaisesRegex(ValueError, 'anchor changed'):
				edit('')
		text = control.edits[control.damaged]((run.baseline / control.damaged).read_text(encoding='utf-8-sig'))
		self.assertEqual(control.damage(text, 'step2'), text)
		for name in control.broken:
			with self.subTest(name=name):
				self.assertNotEqual(control.damage(text, name), text)
				with self.assertRaisesRegex(ValueError, 'anchor changed'):
					control.damage('', name)
		self.assertEqual(set(control.defines) - {'step1', 'step2', 'reading'}, set(control.caught))
		for cases in control.caught.values():
			self.assertLessEqual(set(cases), set(judged))

	def test_output(self):
		for name in ('_scratch/night2/new', '_scratch/upload-candidate/new', '_scratch/night-owned/new', '_scratch/p03final/new',
			'_scratch/completion-red/new', '_scratch/standalone-final/new', '_scratch/standalone-red/new', '_scratch/standalone-harness-v1/new',
			'_scratch/standalone-v2/new', '_scratch/standalone-v3/new', '_scratch/standalone-v4/new', '_scratch/standalone-v5/new',
			'_scratch/single', '_scratch/qa/../x', 'tests/new'):
			with self.subTest(name=name), patch.object(Path, 'mkdir') as mkdir, self.assertRaises(ValueError):
				run.fresh(run.root / name)
			mkdir.assert_not_called()


class c_launch(unittest.TestCase):
	def setUp(self):
		scratch = run.root / '_scratch/standalone-tests'
		scratch.mkdir(parents=True, exist_ok=True)
		temp = tempfile.TemporaryDirectory(dir=scratch)
		self.addCleanup(temp.cleanup)
		self.m_folder = Path(temp.name)
		self.m_trace = {name: (run.here / f'{name}.trace').read_bytes() for name in run.traced}

	def prepare(self, control=None):
		self.m_control = control
		self.m_asks = True
		self.m_build = self.m_folder / f'build-{control}'
		(self.m_build / 'harness').mkdir(parents=True)
		hashes = {}
		for name in run.harness:
			(self.m_build / 'harness' / name).write_bytes((run.here / name).read_bytes())
			hashes[f'harness/{name}'] = run.digest(self.m_build / 'harness' / name)
		for name in ('worker.exe', 'copy.dll'):
			(self.m_build / name).write_bytes(b'not executable')
			hashes[name] = run.digest(self.m_build / name)
		run.save(self.m_build / 'build.json', dict(configuration='Debug', baseline=control is None, control=control, manifest=run.manifest,
			sha256=hashes, exit=0))

	def fake(self, command, folder, log, timeout):
		self.assertEqual(command[:2], [self.m_build / 'worker.exe', '--case'])
		case = command[2]
		if self.m_control and case in judged:
			log.write_text(text(passing(case, self.m_step)), encoding='ascii')
			code = 0
		else:
			log.write_text(text(recorded[case]['lines']), encoding='ascii')
			code = recorded[case]['exit']
		trace = self.m_trace.get(case, b'x\n')
		if self.m_control and self.m_step >= 2 and self.m_asks:
			trace = re.sub(rb'(GetCompletedValue .*\n)', rb'\1GetDeviceRemovedReason = 0x00000000\n', trace)
		(folder / f'{case}.trace').write_bytes(trace)
		return code

	def launch(self, worker=None, name='out', case=None, step=None):
		self.m_step = step
		out = self.m_folder / name
		invoke = Mock(side_effect=worker or self.fake)
		with patch.object(run.desktop_batch, 'c_batch', run.desktop_batch.stand_in(invoke)), redirect_stdout(StringIO()):
			code = run.run(SimpleNamespace(build=self.m_build, out=out, case=case, step=step, max=None, total=3600))
		report = out / 'summary.json'
		self.assertEqual((out / 'summary.sha256').read_text(), f'{hashlib.sha256(report.read_bytes()).hexdigest()}  summary.json\n')
		return code, json.loads(report.read_text()), invoke.call_count

	def test_baseline(self):
		self.prepare()
		code, summary, calls = self.launch()
		self.assertEqual((code, calls, summary['stage']), (1, 164, 'complete'))
		self.assertEqual([summary[key] for key in ('passed', 'red', 'unreached', 'guarded', 'unsafe', 'error', 'not_run')], [20, 119, 3, 22, 0, 0, 0])
		for row in summary['results']:
			self.assertEqual(summary['sha256'][row['log']], run.digest(self.m_folder / 'out' / row['log']))
		with self.assertRaisesRegex(ValueError, '--step is for'):
			self.launch(name='step', step=1)
		with self.assertRaises(FileExistsError):
			self.launch(case='healthy')
		with self.assertRaisesRegex(ValueError, 'choose'):
			self.launch(name='two', case='unknown')

	def test_candidate(self):
		self.prepare('step2')
		self.assertEqual([self.launch(name=f's{step}', step=step)[::2] for step in (1, 2)], [(0, 80), (0, 164 - len(expected.counted))])
		with self.assertRaisesRegex(ValueError, 'choose'):
			self.launch(name='counted', step=2, case='upload_exhausted')
		with self.assertRaisesRegex(ValueError, 'needs --step'):
			self.launch(name='none')
		with self.assertRaisesRegex(ValueError, 'choose'):
			self.launch(name='late', step=1, case='frame_signal')
		# today's library never asks the device, which only step 2 changes
		self.m_asks = False
		self.assertEqual([self.launch(name=f'silent{step}', step=step, case='healthy')[0] for step in (1, 2)], [0, 1])
		self.m_asks = True
		self.m_trace['healthy'] = self.m_trace['healthy'].replace(b'Release chain#1\n', b'')
		code, summary, _ = self.launch(name='order', step=2, case='healthy')
		self.assertEqual((code, summary['results'][0]['status']), (1, 'red'))
		self.assertIn('Release chain#1', summary['results'][0]['reasons'][0])

	def test_missing_trace(self):
		"""A log without its trace is no evidence, whoever made it."""
		for name, step in (('step2', 2), (None, None)):
			self.prepare(name)

			def worker(command, folder, log, timeout):
				code = self.fake(command, folder, log, timeout)
				(folder / f'{command[2]}.trace').unlink()
				return code

			code, summary, _ = self.launch(worker, f'missing-{name}', step=step)
			self.assertEqual((code, summary['error'], summary['passed'], summary['red']), (2, len(recorded) - (len(expected.counted) if name else 0), 0, 0))

	def test_unnoticed_stand_in(self):
		self.prepare('thread')
		code, summary, _ = self.launch(step=2)
		self.assertEqual((code, summary['unnoticed']), (2, ['owner_reused']))

		def worker(command, folder, log, timeout):
			code = self.fake(command, folder, log, timeout)
			if command[2] == 'owner_reused':
				log.write_text(log.read_text().replace('events=3', 'events=0'))
			return code

		code, summary, _ = self.launch(worker, 'noticed', step=2)
		self.assertEqual((code, summary['unnoticed'], summary['red']), (1, [], 1))

	def test_unsafe_stops_the_run(self):
		self.prepare()

		def worker(command, folder, log, timeout):
			code = self.fake(command, folder, log, timeout)
			return 43 if command[2] == 'module_refused' else code

		code, summary, calls = self.launch(worker)
		self.assertEqual((code, calls, summary['stage'], summary['unsafe'], summary['not_run']), (2, 5, 'stopped', 1, 159))

	def test_changed_baseline(self):
		self.prepare()
		self.m_trace['healthy'] = self.m_trace['healthy'].replace(b'DestroyWindow window#1 = 1\n', b'')
		code, summary, _ = self.launch(case='healthy')
		self.assertEqual((code, summary['results'][0]['status']), (2, 'error'))

	def test_changed_artifacts(self):
		self.prepare()

		def worker(command, folder, log, timeout):
			(self.m_build / 'copy.dll').write_bytes(b'changed')
			return self.fake(command, folder, log, timeout)

		with self.assertRaisesRegex(ValueError, 'changed artifact: copy.dll'):
			self.launch(worker, case='healthy')
		with (self.m_build / 'build.json').open('a') as file:
			file.write(' ')
		with self.assertRaisesRegex(ValueError, 'changed build.json'):
			self.launch(name='again', case='healthy')

	def test_watchdog(self):
		self.prepare()

		def worker(command, folder, log, timeout, code, more):
			want, last = run.rescues[command[2]]
			log.write_text(f'{expected.banner}\n{more}{last or "x.cpp(1) : Assertion failed: x"}\n')
			return code or want

		for name, code, more, result in [('good', None, '', 0), ('red', 42, '', 2), ('skipped', 3, '', 2),
			('finding', None, 'FINDING case=x\n', 2)]:
			invoke = Mock(side_effect=lambda *a: worker(*a, code=code, more=more))
			with patch.object(run.desktop_batch, 'c_batch', run.desktop_batch.stand_in(invoke)), redirect_stdout(StringIO()):
				self.assertEqual(run.watchdog(SimpleNamespace(build=self.m_build, out=self.m_folder / name)), result)
			rows = json.loads((self.m_folder / name / 'summary.json').read_text())['results']
			self.assertEqual([(row['case'], row['exit']) for row in rows], [(case, code or want) for case, (want, _) in run.rescues.items()])

	def test_compiler_jobs(self):
		for value, jobs in [(None, '/MP4'), ('2', '/MP2'), ('16', '/MP4'), ('0', '/MP1')]:
			with patch.dict(run.os.environ, {} if value is None else dict(PINNED_WORKERS=value)):
				if value is None:
					run.os.environ.pop('PINNED_WORKERS', None)
				flags = [flag for command in run.commands(True, [], []) for flag in command if str(flag).startswith('/MP')]
			self.assertEqual(set(flags), {jobs})


if __name__ == '__main__':
	unittest.main()
