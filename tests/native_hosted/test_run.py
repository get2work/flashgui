"""CPU checks of the launcher: python -B tests/native_hosted/test_run.py"""

import contextlib
import io
import json
from pathlib import Path
import re
import tempfile
from types import SimpleNamespace
import unittest
from unittest import mock

import run


root = Path(__file__).resolve().parents[2]
library = {path.relative_to(root).as_posix(): path.read_text(encoding='utf-8-sig')
	for path in (root / 'flashgui').glob('dx11_*.cpp')}


def finding(case, call, scope='guard'):
	return f'FINDING case={case} call={call} scope={scope} native=not_called\n'


class judging(unittest.TestCase):
	def test_passed(self):
		self.assertEqual(run.judge('frames_window', 0, 'PASS frames_window\n', '> end_frame\nEND\n'), ('passed', ''))

	def test_incomplete(self):
		for code, log, trace in ((0, 'PASS frames_window\n', '> end_frame\n'), (0, '', 'END\n'), (1, 'PASS frames_window\n', 'END\n'),
				(None, 'PASS frames_window\n', 'END\n'), (0, 'D3D11 #3: x\nPASS frames_window\n', 'END\n'),
				(43, 'UNSAFE case=frames_window scope=none site=x\n', ''), (4, 'abort\n', '> end_frame\n'), (3, 'abort\n', '> end_frame\n'), (42, finding('frames_window', 'Flush'), finding('frames_window', 'Flush'))):
			self.assertEqual(run.judge('frames_window', code, log, trace)[0], 'failed', (code, log, trace))

	def test_unknown_entries(self):
		for word in ('untracked', 'opaque', 'unknown_iid'):
			self.assertEqual(run.judge('frames_window', 0, 'PASS frames_window\n', f'a({word})\nEND\n')[0], 'error')

	def test_findings(self):
		for case, call, scope in (('guard_ID3D11DeviceContext_Flush', 'Flush', 'guard'), ('guard_free_sleep', 'Sleep', 'guard'),
				('guard_unobserved_interface', 'unobserved_interface', 'guard'), ('rules_external', 'CreateDeferredContext', 'initialize_dx11')):
			line = finding(case, call, scope)
			self.assertEqual(run.judge(case, 42, line, '> x\n' + line), ('found', ''))
			self.assertEqual(run.judge(case, 0, f'PASS {case}\n', 'END\n')[0], 'failed')
			self.assertEqual(run.judge(case, 42, '', '')[0], 'failed')
			self.assertEqual(run.judge(case, 43, line, line)[0], 'failed')
			wrong = finding(case, 'Draw', scope)
			self.assertEqual(run.judge(case, 42, wrong, wrong)[0], 'failed')

	def test_skip(self):
		self.assertEqual(run.judge('frames_window', 3, 'SKIP frames_window: trace.cpp:1: x\n', '')[0], 'skipped')
		self.assertEqual(run.judge('frames_window', 3, '', '')[0], 'failed')


class sources(unittest.TestCase):
	def test_census(self):
		known = run.observed()
		self.assertGreater(len(known), 200)
		run.census('flashgui/dx11_backend.cpp', 'm_device->CreateBuffer(1); fonts->load(); // m_device->CreateFence(\n', known)
		run.census('flashgui/window.cpp', 'SetCursor(cursor);', known)
		run.census('flashgui/frame_pacer.cpp', 'MsgWaitForMultipleObjectsEx(1); SetEvent(event)', known)
		run.census('flashgui/window_frame.cpp', 'GetProcAddress(LoadLibraryExW(name), name)', known)
		for name, text in (('flashgui/window.cpp', 'SetCursorPos(1, 1)'), ('flashgui/win32_input.cpp', 'SetCursor(cursor)'), ('flashgui/renderer.cpp', 'SetCursor(cursor)'),
				('flashgui/dx11_backend.cpp', 'm_device->CreateFence(1)'), ('flashgui/hosted.cpp', 'std::thread([] {})'),
				('flashgui/dx11_pipeline.cpp', 'm_context->Flush1(x)'), ('flashgui/hosted.cpp', 'SetCursor(nullptr)'),
				('flashgui/fonts.cpp', 'WaitForMultipleObjects(1)'), ('flashgui/hosted.cpp', 'MsgWaitForMultipleObjectsEx(1)'), ('flashgui/renderer.cpp', 'LoadLibraryExW(name)'), ('flashgui/win32_input.cpp', 'SetWindowLongA(hwnd, 0, 0)'),
				('flashgui/window.cpp', 'GetProcAddress(module, name)')):
			with self.assertRaises(ValueError, msg=text):
				run.census(name, text, known)

	def test_key_state(self):
		known = run.observed()
		run.census('flashgui/win32_input.cpp', 'GetKeyState(vk)', known)
		for name, text in (('flashgui/win32_input.cpp', 'GetAsyncKeyState(vk)'), ('flashgui/hosted.cpp', 'GetKeyState(vk)'), ('flashgui/window.cpp', 'GetKeyState(vk)')):
			with self.assertRaises(ValueError, msg=text):
				run.census(name, text, known)

	def test_live_library(self):
		known = run.observed()
		for name in run.library_files(root):
			if re.fullmatch(r'flashgui/(?!shaders|images)[\w/]+\.(cpp|h)', name):
				run.census(name, (root / name).read_text(encoding='utf-8-sig'), known)

	def test_every_forbidden_call_has_a_guard(self):
		seam = (Path(run.here) / 'seam.h').read_text(encoding='utf-8')
		trace = (Path(run.here) / 'trace.cpp').read_text(encoding='utf-8')
		guards = (Path(run.here) / 'guards.cpp').read_text(encoding='utf-8')
		redirected = set(re.findall(r'#define (\w+) probe_', seam))
		judged = set(re.findall(r'probed\("(\w+)", true\)', trace))
		self.assertEqual(redirected - judged, {'GetTickCount64', 'OutputDebugStringA', 'DWriteCreateFactory'})
		self.assertEqual(judged, set(run.free.values()))
		self.assertEqual(set(re.findall(r'^\tFORBID_FREE\((\w+),', guards, re.M)), set(run.free))

	def test_first(self):
		legacy = 'context->DrawIndexedInstanced(6, draw_count, 0, 0, draw.first_instance);'
		indexed = 'context->DrawIndexedInstanced(indexed ? draw.index_count : 6, draw_count, draw.first_index, 0, draw.first_instance);'
		for call in (legacy, indexed):
			_, changed = run.mutate('first', {'flashgui/dx11_pipeline.cpp': call})
			self.assertEqual(changed, call.replace('draw.first_instance', 'draw.first_instance + (draw.first_instance == 1)'))
		for call in (legacy + indexed, indexed.replace('draw.first_index', '0'), legacy.replace('draw.first_instance', 'draw.first_instance + 1')):
			with self.subTest(call=call), self.assertRaises(ValueError):
				run.mutate('first', {'flashgui/dx11_pipeline.cpp': call})

	def test_mutants(self):
		texts = {name: text.replace('\r\n', '\n') for name, text in library.items()}
		for name in run.mutants:
			with self.subTest(name):
				changed, text = run.mutate(name, texts)
				self.assertNotEqual(text, texts[changed])
				self.assertEqual(changed, f'flashgui/{run.mutants[name][0]}')
		with self.assertRaises(ValueError):
			run.mutate('blend', {'flashgui/dx11_backend.cpp': texts['flashgui/dx11_pipeline.cpp']})


class comparing(unittest.TestCase):
	def test_differences(self):
		with tempfile.TemporaryDirectory() as folder:
			before, after = Path(folder) / 'a', Path(folder) / 'b'
			for side in (before, after):
				side.mkdir()
			with self.assertRaises(ValueError):
				run.differences(before, after)
			for name, sides in (('same', ('1\n2\n', '1\n2\n')), ('changed', ('1\n2\n', '1\n3\n')), ('longer', ('1\n', '1\n2\n')), ('gone', ('1\n', None))):
				for side, text in zip((before, after), sides):
					if text is not None:
						(side / f'{name}.trace').write_bytes(text.encode())
			found, total = run.differences(before, after)
			self.assertEqual((sorted(found), total), (['changed.trace', 'gone.trace', 'longer.trace'], 4))
			self.assertIn('line 2', found['changed.trace'])

	def test_stale(self):
		with tempfile.TemporaryDirectory() as folder:
			source = Path(folder)
			for name in ('flashgui/a.cpp', 'flashgui/b.h'):
				(source / name).parent.mkdir(exist_ok=True)
				(source / name).write_text(name)
			side = dict(mutant=None, inputs={name: run.digest(source / name) for name in ('flashgui/a.cpp', 'flashgui/b.h')},
				harness={f'harness/{name}': run.digest(run.here / name) for name in run.harness} |
				{f'support/{name}': run.digest(run.here.parent / name) for name in run.support})
			self.assertEqual(run.stale(side, source), [])
			self.assertEqual(run.stale(dict(side, mutant='blend'), source), ['mutant blend'])
			self.assertEqual(run.stale(dict(side, harness=dict(side['harness'], **{'harness/trace.cpp': 'old'})), source), ['harness/trace.cpp'])
			self.assertEqual(run.stale(dict(side, harness=dict(side['harness'], **{'support/runner.cpp': 'old'})), source), ['support/runner.cpp'])
			(source / 'flashgui/a.cpp').write_text('changed')
			(source / 'flashgui/b.h').unlink()
			(source / 'flashgui/c.cpp').write_text('new')
			self.assertEqual(run.stale(side, source), ['flashgui/a.cpp', 'flashgui/b.h', 'flashgui/c.cpp'])


class running(unittest.TestCase):
	"""run() with a worker that is a function, up to the comparison with kept traces."""
	def setUp(self):
		scratch = run.root / '_scratch/tracer-tests'
		scratch.mkdir(parents=True, exist_ok=True)
		folder = tempfile.TemporaryDirectory(dir=scratch)
		self.addCleanup(folder.cleanup)
		self.m_folder = Path(folder.name)
		self.m_build = self.m_folder / 'build'
		self.m_build.mkdir()
		(self.m_build / 'worker.exe').write_bytes(b'not executable')
		pins = {'worker.exe': run.digest(self.m_build / 'worker.exe')} | {f'harness/{name}': run.digest(run.here / name) for name in run.harness}
		pins |= {f'support/{name}': run.digest(run.here.parent / name) for name in run.support}
		run.save(self.m_build / 'build.json', dict(configuration='Debug', mutant=None, inputs={}, sha256=pins, exit=0))
		self.m_cases, self.m_text, self.m_started = ['a', 'b', 'c'], 'x\nEND\n', []

	def worker(self, command, folder, log, limit):
		case = command[2]
		self.m_started.append(case)
		log.write_text(f'PASS {case}\n')
		(folder / f'{case}.trace').write_text(self.m_text, newline='\n')
		return 0

	def launch(self, name, **changes):
		listed = SimpleNamespace(stdout='\n'.join(self.m_cases))
		args = SimpleNamespace(**dict(dict(build=self.m_build, out=self.m_folder / name, case=None, max=None, total=60, against=None), **changes))
		with contextlib.redirect_stdout(io.StringIO()), mock.patch.object(run.subprocess, 'run', return_value=listed), \
			mock.patch.object(run.desktop_batch, 'c_batch', run.desktop_batch.stand_in(self.worker)):
			return run.run(args)

	def test_complete(self):
		self.assertEqual(self.launch('all'), 0)
		self.assertEqual(self.m_started, self.m_cases)
		self.assertTrue(json.loads((self.m_folder / 'all/summary.json').read_text())['complete'])

	def test_some(self):
		self.assertEqual(self.launch('some', max=2), 0)
		self.assertEqual(self.m_started, ['a', 'b'])
		self.assertFalse(json.loads((self.m_folder / 'some/summary.json').read_text())['complete'])

	def test_against(self):
		self.assertEqual((self.launch('kept'), self.launch('same', against=self.m_folder / 'kept')), (0, 0))
		self.assertEqual(self.launch('part', max=1, against=self.m_folder / 'kept'), 0)
		self.m_text = 'y\nEND\n'
		self.assertEqual(self.launch('other', against=self.m_folder / 'kept'), 1)
		# refused before anything is started
		self.m_started.clear()
		(self.m_folder / 'kept/a.trace').write_text('edited')
		with self.assertRaisesRegex(ValueError, 'changed since the run'):
			self.launch('late', against=self.m_folder / 'kept')
		self.assertEqual(self.m_started, [])

	def test_stopped(self):
		def stop(*_):
			raise run.desktop_batch.c_stopped('dwm.exe')

		self.worker = stop
		with self.assertRaises(ValueError):
			self.launch('stopped')
		self.assertEqual(json.loads((self.m_folder / 'stopped/summary.json').read_text())['exit'], 2)


if __name__ == '__main__':
	unittest.main()
