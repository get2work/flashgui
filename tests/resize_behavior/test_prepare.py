"""CPU-only extraction and build preflight checks. No compiler, Git or private candidate required."""

from contextlib import redirect_stdout
from io import StringIO
import os
from pathlib import Path
import runpy
import sys
import tempfile
import unittest
from unittest.mock import patch

import prepare


class c_extraction(unittest.TestCase):
	def test_reviewed_spans(self):
		# Only the renderer gained managed target scope handling.
		expected = {
			'common': '01ae4eba31ac0709de1f9e9e6ab18fbe37477f12b2721dc5a1e4d23557b6ea8b',
			'members': '9c7563c0b41a32671390337639fa693c60e32350fff315bed9d93e70830a8f93',
			'proof': 'adaa47771aa8a18a90ee1d97cfd2c98face34c0c081a114edd29af11355a1893',
			'frame': '2e2f3d8fa10d6595ac0708a413451117d2fad12e7b40690eef67d14b64b5b968',
			'renderer': '08c10707e29480d7714cb634a769e252a9dd66b4639cca6b3912d7421a92ef60',
			'base': '8ea9346eca8bbe10c08df768213434372be1e60ad7b282a309f66afb9d7acd24',
			'before': 'd94bd3f297e12971acd61564e27567b376add9df3167731d169fd2c027728e08',
		}
		files = prepare.inputs(None)
		self.assertEqual({name: prepare.digest(files[name + '.inc']) for name in expected}, expected)
		self.assertEqual(files['tracks.inc'], b'namespace before {\n#include "before.inc"\n}\n')
		self.assertEqual(set(files), {*prepare.handwritten, 'tracks.inc', 'inputs.txt', *(name + '.inc' for name in expected)})

	def test_live_renderer_drift(self):
		before = prepare.sources()
		data = ''.join(before['renderer.cpp'].m_lines).encode()
		for site in (b'm_scope_started = false;', b'm_backend->end_record_stats(m_draw_list, m_producer);', b'm_producer.clear();'):
			changed = data.replace(site, site + b' ')
			self.assertNotEqual(data, changed)
			source = {**before, 'renderer.cpp': prepare.c_source('renderer.cpp', changed)}
			with self.subTest(site=site), patch.object(prepare, 'sources', return_value=source):
				with self.assertRaisesRegex(ValueError, 'renderer span differs'):
					prepare.inputs(None)

	@patch.object(prepare, 'v2_renderer', prepare.live_renderer)
	def test_paired_renderer_drift(self):
		# Stand in for v2 with a second live extract so the unmodified pair passes without private sources.
		before = prepare.sources()
		includes, _, _ = prepare.shared(before, before)
		self.assertEqual(includes['renderer.inc'], includes['v2_renderer.inc'])
		data = ''.join(before['renderer.cpp'].m_lines).encode()
		for site in (b'm_resize_retry.done();', b'm_backend->release_resources();', b'++m_frame_count;', b'finish_frame(drain::abandoned);',
				b'm_backend->abandon_frame();'):
			changed = data.replace(site, site + b' ')
			self.assertNotEqual(data, changed)
			after = {**before, 'renderer.cpp': prepare.c_source('renderer.cpp', changed)}
			with self.subTest(site=site), patch.object(prepare, 'sources', side_effect=[before, after]):
				with self.assertRaisesRegex(ValueError, 'renderer span differs'):
					prepare.inputs('_scratch/candidate')

	def test_anchors(self):
		body = b'void draw() {\n\tif (ready) {\n\t\trun();\n\t}\n}\n'
		source = prepare.c_source('x', b'\n// moved\n' + body + b'void end();\n')
		self.assertEqual(source.span('void draw()'), body.decode() + '\n')
		with self.assertRaisesRegex(ValueError, 'found 0'):
			source.span('void missing()')
		with self.assertRaisesRegex(ValueError, 'reversed'):
			source.span('void end()', 'void draw()')
		with self.assertRaisesRegex(ValueError, 'found 2'):
			prepare.c_source('x', body * 2).span('void draw()')
		with self.assertRaises(ValueError):
			prepare.c_source('x', body[:-2]).span('void draw()')

	def test_retry_shadow(self):
		tables = prepare.faults(b'mutations = {"ordinary": ("A", "a")}\nretry_faults = {"retry": ("R", "r")}')
		self.assertEqual(prepare.mutants('AB', 'R', 'base', tables), {'ordinary': 'aB', 'retry': 'rbaseAB'})

	def test_malformed_mutations(self):
		for table in (b'{}', b'{"a": ("x", "b"), "a": ("x", "c")}', b'get_table()'):
			with self.subTest(table=table), self.assertRaises(ValueError):
				prepare.faults(b'mutations = ' + table + b'\nretry_faults = {"retry": ("r", "z")}')
		for pair in (('A',), 'AB', ('A', 1), ('', 'B'), ('A', 'A'), ('A', ''), ('missing', 'X'), ('BB', 'X')):
			with self.subTest(pair=pair), self.assertRaises(ValueError):
				prepare.mutants('ABBB', '', '', ({'ordinary': pair}, {}))
		for name in ('before', 'tracks', 'binding', 'v2_renderer', 'nul', '../file', 'same'):
			with self.subTest(name=name), self.assertRaises(ValueError):
				prepare.mutants('A', 'R', '', ({name: ('A', 'a')}, {'same': ('R', 'r')}))

	def test_imports(self):
		report = b'  Image has the following dependencies:\r\n\r\n    KERNEL32.dll\r\n\r\n  Summary\r\n'
		prepare.imports(report)
		for bad in (b'', report.replace(b'Summary', b''), report.replace(b'KERNEL32.dll', b''),
				report.replace(b'Summary', b'Summary.dll\n  Summary'),
				report.replace(b'KERNEL32.dll', b'KERNEL32.dll\r\n    OTHER.dll')):
			with self.subTest(report=bad), self.assertRaises(ValueError):
				prepare.imports(bad)


class c_staging(unittest.TestCase):
	def setUp(self):
		parent = prepare.scratch('_scratch/resize_behavior')
		parent.mkdir(parents=True, exist_ok=True)
		temporary = tempfile.TemporaryDirectory(dir=parent)
		self.addCleanup(temporary.cleanup)
		self.m_out = Path(temporary.name) / 'out'

	def test_clean_checkout_cli(self):
		# Neither a repository nor a candidate tree. Force CRLF even on an LF checkout.
		checkout = self.m_out.parent / 'clean checkout'
		fixture = Path('tests/resize_behavior')
		paths = [fixture / name for name in (*prepare.handwritten, 'prepare.py')]
		paths += [Path(name) if name.startswith('tests/') else Path('flashgui') / name for name in prepare.baseline]
		for name in paths:
			target = checkout / name
			target.parent.mkdir(parents=True, exist_ok=True)
			target.write_bytes((prepare.root / name).read_bytes().replace(b'\r\n', b'\n').replace(b'\n', b'\r\n'))
		out = checkout / '_scratch/label/run'
		script = checkout / fixture / 'prepare.py'
		previous = Path.cwd()
		try:
			for cwd, args in ((checkout, ['--out', '_scratch/label/run']), (out, ['--verify', 'Debug'])):
				os.chdir(cwd)
				with patch.object(sys, 'argv', [str(script), *args]), patch.dict(os.environ, PATH=''), redirect_stdout(StringIO()):
					runpy.run_path(str(script), run_name='__main__')
		finally:
			os.chdir(previous)
		self.assertEqual({path.name: path.read_bytes() for path in out.iterdir()}, prepare.inputs(None))
		with patch.object(prepare, 'root', checkout):
			backend = checkout / 'flashgui/dx12_backend.cpp'
			backend.write_bytes(backend.read_bytes() + b'// unrelated drift\n')
			with self.assertRaisesRegex(ValueError, 'unreviewed source'):
				prepare.prepare('_scratch/fresh')
			self.assertFalse((checkout / '_scratch/fresh').exists())

	def test_reject_unreviewed_candidate(self):
		candidate = self.m_out.parent / 'candidate'
		candidate.mkdir()
		with self.assertRaisesRegex(ValueError, '129-file candidate'):
			prepare.prepare(self.m_out, candidate)
		self.assertFalse(self.m_out.exists())

	def test_fresh_scratch(self):
		for path in ('tests', '_scratch', '_scratch/a/../outside', '_scratch/nul.txt', '_scratch/bad.'):
			with self.subTest(path=path), self.assertRaises(ValueError):
				prepare.scratch(path)
		prepare.prepare(self.m_out)
		with self.assertRaises(FileExistsError):
			prepare.prepare(self.m_out)

	def test_stale_shadow_and_forged_manifest(self):
		files = prepare.prepare(self.m_out)
		for name in ('Windows.h', 'candidate.inc', 'v2_renderer.inc', 'Debug.obj', 'Debug.exe', 'prepare.py'):
			path = self.m_out / name
			path.touch()
			with self.subTest(name=name), self.assertRaisesRegex(ValueError, 'unexpected or stale'):
				prepare.verify(self.m_out, 'Debug')
			path.unlink()
		for name in ('before.inc', 'driver.cpp', 'tracks.inc', 'build.cmd'):
			original = files[name]
			changed = original + b'// changed\n'
			(self.m_out / name).write_bytes(changed)
			(self.m_out / 'inputs.txt').write_bytes(files['inputs.txt'].replace(
				prepare.digest(original).encode(), prepare.digest(changed).encode()))
			with self.subTest(name=name), self.assertRaisesRegex(ValueError, 'changed build input: ' + name):
				prepare.verify(self.m_out, 'Release')
			(self.m_out / name).write_bytes(original)


if __name__ == '__main__':
	unittest.main()
