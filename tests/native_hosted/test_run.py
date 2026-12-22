"""CPU checks of the launcher: python -B tests/native_hosted/test_run.py"""

from pathlib import Path
import re
import tempfile
import unittest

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
		for name, text in (('flashgui/dx11_backend.cpp', 'm_device->CreateFence(1)'), ('flashgui/hosted.cpp', 'std::thread([] {})'),
				('flashgui/dx11_pipeline.cpp', 'm_context->Flush1(x)'), ('flashgui/hosted.cpp', 'SetCursor(nullptr)'),
				('flashgui/fonts.cpp', 'WaitForMultipleObjects(1)'), ('flashgui/win32_input.cpp', 'SetWindowLongA(hwnd, 0, 0)'),
				('flashgui/window.cpp', 'GetProcAddress(module, name)')):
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
			for name in ('flashgui/a.cpp', 'flashgui/b.h', *run.support):
				(source / name).parent.mkdir(exist_ok=True)
				(source / name).write_text(name)
			side = dict(mutant=None, inputs={name: run.digest(source / name) for name in ('flashgui/a.cpp', 'flashgui/b.h', *run.support)},
				harness={f'harness/{name}': run.digest(run.here / name) for name in run.harness})
			self.assertEqual(run.stale(side, source), [])
			self.assertEqual(run.stale(dict(side, mutant='blend'), source), ['mutant blend'])
			self.assertEqual(run.stale(dict(side, harness=dict(side['harness'], **{'harness/trace.cpp': 'old'})), source), ['harness/trace.cpp'])
			(source / 'flashgui/a.cpp').write_text('changed')
			(source / 'flashgui/b.h').unlink()
			(source / 'flashgui/c.cpp').write_text('new')
			self.assertEqual(run.stale(side, source), ['flashgui/a.cpp', 'flashgui/b.h', 'flashgui/c.cpp'])


if __name__ == '__main__':
	unittest.main()
