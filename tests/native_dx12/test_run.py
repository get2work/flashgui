"""CPU checks of the launcher: python -B tests/native_dx12/test_run.py"""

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
library = {name: (root / name).read_text(encoding='utf-8-sig').replace('\r\n', '\n') for name in run.library_files(root)
	if re.fullmatch(r'flashgui/(?!shaders|images)[\w/]+\.(cpp|h)', name)}


class judging(unittest.TestCase):
	def test_passed(self):
		self.assertEqual(run.judge('frames_window', 0, 'PASS frames_window\n', '> end_frame\nEND\n'), ('passed', ''))

	def test_incomplete(self):
		for code, log, trace in ((0, 'PASS frames_window\n', '> end_frame\n'), (0, '', 'END\n'), (1, 'PASS frames_window\n', 'END\n'),
				(None, 'PASS frames_window\n', 'END\n'), (0, 'D3D12 #3: x\nPASS frames_window\n', 'END\n'), (3, 'abort\n', '> end_frame\n'),
				(43, 'UNSAFE case=frames_window scope=none site=x\n', ''), (4, 'abort\n', '> end_frame\n'), (0xc0000005, '', 'END\n')):
			self.assertEqual(run.judge('frames_window', code, log, trace)[0], 'failed', (code, log, trace))

	def test_unknown_entries(self):
		for word in ('untracked', 'opaque', 'unknown_iid'):
			self.assertEqual(run.judge('frames_window', 0, 'PASS frames_window\n', f'a({word})\nEND\n')[0], 'error')

	def test_skip(self):
		self.assertEqual(run.judge('frames_window', 3, 'SKIP frames_window: trace.cpp:1: x\n', '')[0], 'skipped')
		self.assertEqual(run.judge('frames_window', 3, '', '')[0], 'failed')


class sources(unittest.TestCase):
	def test_census(self):
		known = run.observed()
		self.assertGreater(len(known), 150)
		run.census('flashgui/dx12_backend.cpp', 'device->CreateFence(1); fonts->load(); // device->CreateHeap1(\n', known)
		for name, text in (('flashgui/dx12_backend.cpp', 'device->CreateHeap1(1)'), ('flashgui/dx12_pipeline.cpp', 'list->BeginRenderPass(x)'),
				('flashgui/dx12_backend.h', 'ComPtr<ID3D12GraphicsCommandList4> x'), ('flashgui/fonts.cpp', 'WaitForMultipleObjects(1)'),
				('flashgui/window.cpp', 'GetProcAddress(module, name)'), ('flashgui/flashgui.cpp', 'std::thread([] {})')):
			with self.assertRaises(ValueError, msg=text):
				run.census(name, text, known)

	def test_live_library(self):
		known = run.observed()
		for name, text in library.items():
			run.census(name, text, known)

	def test_first(self):
		legacy = 'list->DrawIndexedInstanced(6, draw_count, 0, 0, draw.first_instance);'
		indexed = 'list->DrawIndexedInstanced(indexed ? draw.index_count : 6, draw_count, draw.first_index, 0, draw.first_instance);'
		for call in (legacy, indexed):
			_, changed = run.mutate('first', {'flashgui/dx12_pipeline.h': call})
			self.assertEqual(changed, call.replace('draw.first_instance', 'draw.first_instance / 2'))
		for call in (legacy + indexed, indexed.replace('draw.first_index', '0'), legacy.replace('draw.first_instance', 'draw.first_instance + 1')):
			with self.subTest(call=call), self.assertRaises(ValueError):
				run.mutate('first', {'flashgui/dx12_pipeline.h': call})

	def test_alignment(self):
		legacy = 'const size_t alignment = 16;'
		indexed = 'static constexpr size_t alignment = 16;'
		for line in (legacy, indexed):
			_, changed = run.mutate('alignment', {'flashgui/dx12_pipeline.h': line})
			self.assertEqual(changed, line.replace('16', '64'))
		with self.assertRaises(ValueError):
			run.mutate('alignment', {'flashgui/dx12_backend.cpp': legacy, 'flashgui/dx12_pipeline.h': indexed})

	def test_mutants(self):
		texts = {name: text for name, text in library.items() if run.traced(name)}
		for name in run.mutants:
			with self.subTest(name):
				changed, text = run.mutate(name, texts)
				self.assertNotEqual(text, texts[changed])
		with self.assertRaises(ValueError):
			run.mutate('table', {'flashgui/dx12_a.cpp': 'x ? transparent_texture : y', 'flashgui/dx12_b.cpp': 'x ? transparent_texture : y'})
		with self.assertRaises(ValueError):
			run.mutate('table', {'flashgui/dx12_a.cpp': ''})


class comparing(unittest.TestCase):
	def setUp(self):
		folder = tempfile.TemporaryDirectory()
		self.addCleanup(folder.cleanup)
		self.m_root = Path(folder.name)
		self.m_source = self.m_root / 'tree'
		for name in ('flashgui/dx12_a.cpp',):
			(self.m_source / name).parent.mkdir(parents=True, exist_ok=True)
			(self.m_source / name).write_text(name)
		self.m_before, self.m_after = (self.record(name, {'a': '1\n2\n', 'b': '1\n'}) for name in ('before', 'after'))

	def record(self, name, traces, **changes):
		out = self.m_root / name
		out.mkdir()
		for case, text in traces.items():
			(out / f'{case}.trace').write_bytes(text.encode())
		side = dict(configuration='Debug', complete=True, exit=0,
			inputs={name: run.digest(self.m_source / name) for name in ('flashgui/dx12_a.cpp',)},
			harness={'worker.exe': name} | {f'harness/{name}': run.digest(run.here / name) for name in run.harness} |
				{f'support/{name}': run.digest(run.here.parent / name) for name in run.support},
			results=[dict(case=case, sha256=run.digest(out / f'{case}.trace')) for case in traces])
		(out / 'summary.json').write_text(json.dumps(side | changes))
		return out

	def compare(self, after=None, before=None):
		text = io.StringIO()
		with contextlib.redirect_stdout(text), mock.patch.object(run, 'root', self.m_root):
			code = run.compare(SimpleNamespace(before=before or self.m_before, after=after or self.m_after, source=self.m_source))
		return code, text.getvalue()

	def test_identical(self):
		code, text = self.compare()
		self.assertEqual(code, 0)
		self.assertIn('traces=2 identical=2 different=0', text)

	def test_different(self):
		code, text = self.compare(self.record('other', {'a': '1\n3\n', 'c': '1\n'}))
		self.assertEqual(code, 1)
		self.assertIn('a.trace line 2\n  before: 2\n  after:  3', text)
		self.assertIn('traces=3 identical=0 different=3', text)

	def test_stale_source(self):
		(self.m_source / 'flashgui/dx12_a.cpp').write_text('changed')
		with self.assertRaisesRegex(ValueError, 'dx12_a.cpp'):
			self.compare()
		(self.m_source / 'flashgui/dx12_a.cpp').write_text('flashgui/dx12_a.cpp')
		self.assertEqual(self.compare()[0], 0)
		(self.m_source / 'flashgui/dx12_b.h').write_text('new')
		with self.assertRaisesRegex(ValueError, 'dx12_b.h'):
			self.compare()

	def test_refused(self):
		traces = {'a': '1\n2\n', 'b': '1\n'}
		harness = json.loads((self.m_after / 'summary.json').read_text())['harness']
		for name, changes in (('partial', dict(complete=False)), ('red', dict(exit=1)), ('release', dict(configuration='Release')),
				('older', dict(harness=harness | {'harness/trace.cpp': 'old'}))):
			with self.subTest(name), self.assertRaises(ValueError):
				self.compare(self.record(name, traces, **changes))
		with self.assertRaises(ValueError):
			self.compare(self.m_before)
		# both sides by one harness, but not the present one
		old = dict(harness=harness | {'harness/trace.cpp': 'old'})
		with self.assertRaisesRegex(ValueError, 'harness/trace.cpp'):
			self.compare(self.record('old_after', traces, **old), self.record('old_before', traces, **old))

	def test_edited_trace(self):
		(self.m_before / 'a.trace').write_bytes(b'1\n3\n')
		with self.assertRaisesRegex(ValueError, 'changed since the run'):
			self.compare()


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
