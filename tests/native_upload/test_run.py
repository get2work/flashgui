"""CPU-only launcher checks. No worker, compiler or GPU."""

from contextlib import redirect_stdout
from io import StringIO
import json
import os
from pathlib import Path
import re
import shutil
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

import run


banner = 'DX12 WARP Microsoft Basic Render Driver dpi=96 D3D layer=1 DXGI layer=1\n'


def sample(case, before=True):
	code, records = (run.transcript if before else run.candidate().transcript)(case)
	addresses = {}
	text = re.sub(r'@(\w+)', lambda m: addresses.setdefault(m[1], f'{len(addresses) + 1:016X}'), '\n'.join(records))
	return code, banner + text + '\n'


class c_transcript(unittest.TestCase):
	def check_matrix(self, cases, before):
		for case in cases:
			with self.subTest(case=case):
				code, text = sample(case, before)
				positive = not before or case in ('healthy', 'update_only')
				self.assertEqual(code, 0 if positive else 42)
				self.assertEqual(run.classify(case, code, text.replace('\n', '\r\n'), before), 'passed' if positive else 'red')
				self.assertEqual(run.classify(case, 42 if positive else 0, text, before), 'error')
				self.assertEqual(run.classify(case, code, text[:-1], before), 'error')
				lines = text.splitlines(True)
				for i, line in enumerate(lines):
					for replacement in ([], [line, line], ['other\n']):
						bad = lines[:i] + replacement + lines[i + 1:]
						self.assertEqual(run.classify(case, code, ''.join(bad), before), 'error', i)
					if i and lines[i - 1] != line:
						bad = lines[:i - 1] + [line, lines[i - 1]] + lines[i + 1:]
						self.assertEqual(run.classify(case, code, ''.join(bad), before), 'error', i)

	def test_matrix(self):
		self.check_matrix(run.cases, True)

	def test_candidate_matrix(self):
		self.assertEqual(run.candidate().cases, run.cases + ('startup_vb', 'startup_ib', 'startup_white', 'startup_transparent'))
		self.check_matrix(run.candidate().cases, False)

	def test_candidate_dispositions(self):
		case = 'list_reset'
		_, text = sample(case, False)
		_, attempted = sample(case)
		for code, output, status in [(0, attempted, 'error'), (42, attempted, 'error'), (43, text, 'unsafe'),
			(0, text + 'UNSAFE extra\n', 'unsafe'), (0, text + 'DXGI #99\n', 'error'), (1, text, 'error'),
			(None, text, 'timeout'), (0xc0000005, text, 'crash'), (0, sample('cleanup_close', False)[1], 'error'),
			(0, text.replace('DXGI layer=1', 'DXGI layer=0'), 'error')]:
			self.assertEqual(run.classify(case, code, output, False), status)
		self.assertEqual(run.classify(case, 0, text, True), 'error')

	def test_candidate_identity_epochs(self):
		case = 'cleanup_close'
		code, text = sample(case, False)
		first, second = re.findall(r'binding allocator=(\w+) list=(\w+) upload=(\w+) heap=(\w+)', text)
		for old, new in [(first[0], '0' * 16), (first[0], first[1]), (second[0], first[0]), (second[1], first[0]),
			(second[1], first[1]), (second[2], second[3]), (first[3], 'f' * 16)]:
			with self.subTest(old=old, new=new):
				self.assertEqual(run.classify(case, code, text.replace(old, new), False), 'error')
		self.assertEqual(run.classify(case, code, text.replace(first[0], 'A' * 16, 1), False), 'error')
		# Only the old allocator and list are held through the next construction.
		self.assertEqual(run.classify(case, code, text.replace(second[2], first[2]), False), 'passed')

	def test_candidate_requires_precise_evidence(self):
		case = 'cleanup_close'
		code, text = sample(case, False)
		for old, new in [('shown=E_INVALIDARG', 'shown=E_FAIL'), ('latch=sticky', 'latch=none'),
			('hr=0x80070057', 'hr=0x80004005'), ('device=S_OK', 'device=lost'), ('reread=17', 'reread=18446744073709551615'),
			('atlas maps=rolled_back', 'atlas maps=staged'), ('stopped request=font', 'stopped request=image'),
			('executed=0', 'executed=1'), ('srv=0', 'srv=1'), ('wait=0', 'wait=1'), ('texture=0', 'texture=1'),
			('signal=0', 'signal=1'), ('teardown=clean', 'teardown=unknown'), ('fresh_image=1', 'fresh_image=0')]:
			with self.subTest(old=old):
				self.assertIn(old, text)
				self.assertEqual(run.classify(case, code, text.replace(old, new, 1), False), 'error')

	def test_red_requires_precise_evidence(self):
		code, text = sample('cleanup_close')
		for old, new in [('cleanup Close=S_OK shown=E_FAIL', 'cleanup Close=S_OK shown=S_OK'),
			('UpdateSubresources=not_called shown=0', 'UpdateSubresources=nonzero'), ('before=allocator_reset', 'before=list_reset'),
			('device=S_OK', 'device=lost'), ('reread=17', 'reread=18446744073709551615'), ('live=1', 'live=2'),
			('signal=0', 'signal=1'), ('executed=0', 'executed=1'), ('texture=0', 'texture=1'), ('wait=0', 'wait=1'),
			('0000000000000001', '0000000000000000'), ('0000000000000001', '0000000000000002')]:
			with self.subTest(old=old):
				self.assertIn(old, text)
				self.assertEqual(run.classify('cleanup_close', code, text.replace(old, new)), 'error')
		self.assertEqual(run.classify('cleanup_close', code, text.replace('0000000000000001', '0000000000001234', 1)), 'error')
		self.assertEqual(run.classify('normal_close', code, text), 'error')

	def test_failures(self):
		case = 'list_reset'
		_, text = sample(case)
		skip = f'SKIP {case}: gpu_fixture.cpp:100: WARP adapter unavailable\nTotal: 1, passed: 0, failed: 0, skipped: 1\n'
		for code, output, status in [(None, text, 'timeout'), (1, 'FAIL upload exceeded 60 seconds\n', 'timeout'),
			(43, 'UNSAFE case=list_reset site=proof timeout\n', 'timeout'), (43, text, 'unsafe'), (1, text, 'error'),
			(42, text + 'UNSAFE extra\n', 'unsafe'), (42, text + 'D3D #99\n', 'error'), (0xc0000005, text, 'crash'),
			(3, skip, 'skipped'), (3, text + skip, 'error'), (3, skip.replace('WARP', 'unknown'), 'error')]:
			self.assertEqual(run.classify(case, code, output), status)


class c_launch(unittest.TestCase):
	def setUp(self):
		scratch = run.root / '_scratch/qa-upload'
		scratch.mkdir(exist_ok=True)
		temp = tempfile.TemporaryDirectory(dir=scratch)
		self.addCleanup(temp.cleanup)
		self.m_folder = Path(temp.name)
		batch = patch.object(run.desktop_batch, 'c_batch', run.desktop_batch.stand_in(lambda *args: run.resize.invoke(*args)))
		batch.start()
		self.addCleanup(batch.stop)

	def check_hashes(self, out, source, before):
		report = out / 'summary.json'
		self.assertEqual((out / 'summary.sha256').read_text(), f'{run.resize.digest(report)}  summary.json\n')
		summary = json.loads(report.read_text())
		self.assertIs(summary['before'], before)
		self.assertEqual(summary['source'], source.relative_to(run.root).as_posix())
		self.assertEqual(summary['materialization'], source.parent.name)
		files = {name: run.here / name for name in ('run.py', 'test_run.py', 'instrument.py', 'probe.cpp', 'probe.h')}
		if not before:
			files['expected.py'] = run.here / 'expected.py'
		files['../native_resize/run.py'] = run.helper
		files.update({f'../{path.name}': path for path in run.resize.support})
		files['inputs.tsv'] = source.parent / 'inputs.tsv'
		for config in ('Debug', 'Release'):
			name = f'x64/{config}/flashgui.lib'
			files[name] = source / name
		files.update({f'work/{path.name}': path for path in (out / 'work').iterdir()})
		files['compiler.log'] = out / 'compiler.log'
		for row in summary['results']:
			files[row['log']] = out / row['log']
		self.assertEqual(summary['sha256'], {name: run.resize.digest(path) for name, path in files.items()})
		return summary

	def test_census(self):
		name = 'dx12_backend.cpp'
		original = (run.root / '_scratch/night2/source/flashgui' / name).read_text(encoding='utf-8-sig')
		for token in ('upload_list', 'Close', 'ExecuteCommandLists', 'Signal', 'SetEventOnCompletion', 'CreateShaderResourceView'):
			with self.assertRaises(ValueError):
				run.instrument.edit(original + f'\n{token}();', name, [])
		with self.assertRaises(ValueError):
			run.instrument.edit(original + '\nother->Reset();', name, [])
		with self.assertRaises(ValueError):
			run.instrument.edit(original, name, [('upload_list->Close()', 'other')])

	def test_candidate_census(self):
		for name, tokens in [('dx12_backend.cpp', ('upload_list', 'Close', 'ExecuteCommandLists', 'Signal', 'CreateShaderResourceView',
			'CreateCommittedResource', 'OutputDebugStringA', 'm_upload_hr')), ('fonts.cpp', ('create_texture', 'rollback'))]:
			original = (run.candidate_dir / 'source/flashgui' / name).read_text(encoding='utf-8-sig')
			self.assertEqual(run.instrument.edit(original, name, [], before=False), original)
			for token in tokens:
				with self.subTest(token=token), self.assertRaises(ValueError):
					run.instrument.edit(original + f'\n{token}();', name, [], before=False)

	def fake(self, command, work, log, timeout, before=False, source=None):
		if command[0] == 'cl':
			if source is None:
				source = run.root / '_scratch/night2/source' if before else run.candidate_dir / 'source'
			config = 'Debug' if '/MTd' in command else 'Release'
			self.assertIn(os.path.relpath(source / 'x64' / config / 'flashgui.lib', work), command)
			(work / 'probe.exe').write_bytes(b'not executable')
			log.write_bytes(b'compile')
			return 0
		self.assertEqual(command[:2], [work / 'probe.exe', '--case'])
		code, text = sample(command[-1], before)
		log.write_text(text, encoding='ascii')
		return code

	def test_dispatch(self):
		with patch.object(run.resize, 'invoke', side_effect=lambda *args: self.fake(*args, before=True)) as invoke, redirect_stdout(StringIO()):
			args = SimpleNamespace(configuration='Debug', before=True, build_only=False, source=Path('_scratch/night2/source'),
				out=self.m_folder / 'trial', case=None, reviewed_archives=None)
			self.assertEqual(run.run(args), 1)
			self.assertEqual(invoke.call_count, 7)
			summary = self.check_hashes(args.out, run.root / args.source, True)
			self.assertEqual([summary[key] for key in ('passed', 'red', 'not_run')], [2, 4, 0])
			with self.assertRaises(FileExistsError):
				run.run(args)
			args.out = self.m_folder / 'build'
			args.build_only = True
			self.assertEqual(run.run(args), 0)
			self.assertEqual(invoke.call_count, 8)

	def launch(self, out, *flags, config='Debug', source='_scratch/upload-candidate/source'):
		with patch.dict(os.environ, VSCMD_ARG_TGT_ARCH='x64'), redirect_stdout(StringIO()):
			return run.main([str(source), '--configuration', config, '--out', str(out), *flags])

	def test_candidate_selection(self):
		with patch.object(run.resize, 'prepare') as prepare:
			with self.assertRaisesRegex(ValueError, 'selection'):
				self.launch(self.m_folder / 'unknown', '--case', 'unrelated')
			with self.assertRaisesRegex(ValueError, 'selection'):
				self.launch(self.m_folder / 'unknown', '--case', 'startup_ib', '--before')
			with self.assertRaisesRegex(ValueError, 'outside'):
				self.launch(run.candidate_dir / 'unexpected')
			prepare.assert_not_called()

	def test_candidate_dispatch(self):
		cases = run.candidate().cases
		for config, flags in (('Release', ['--build-only']), ('Debug', [])):
			out = self.m_folder / config
			with patch.object(run.resize, 'invoke', side_effect=self.fake) as invoke:
				self.assertEqual(self.launch(out, *flags, config=config), 0)
				summary = self.check_hashes(out, run.candidate_dir / 'source', False)
				self.assertEqual(summary['configuration'], config)
				self.assertEqual(summary['stage'], 'built' if flags else 'complete')
				self.assertEqual(summary['selected'], list(cases))
				count = 0 if flags else len(cases)
				self.assertEqual(invoke.call_count, 1 + count)
				self.assertEqual([summary[key] for key in ('passed', 'red', 'not_run', 'exit')], [count, 0, len(cases) - count, 0])

	def test_candidate_stops_on_bad_evidence(self):
		def bad(command, work, log, timeout):
			code = self.fake(command, work, log, timeout)
			if command[0] != 'cl':
				with log.open('ab') as file:
					file.write(b'DXGI #99\n')
			return code

		out = self.m_folder / 'bad'
		with patch.object(run.resize, 'invoke', side_effect=bad) as invoke:
			self.assertEqual(self.launch(out), 2)
			self.assertEqual(invoke.call_count, 2)
		summary = self.check_hashes(out, run.candidate_dir / 'source', False)
		self.assertEqual([summary[key] for key in ('passed', 'red', 'error', 'not_run', 'exit')],
			[0, 0, 1, len(run.candidate().cases) - 1, 2])

	def test_candidate_pins(self):
		source = run.candidate_dir / 'source'
		with self.assertRaises(ValueError):
			run.verify_candidate(run.root / '_scratch/night2/source')
		with self.assertRaises(ValueError):
			run.resize.verify(source, 'Debug')
		with patch.object(run, 'candidate_manifest', run.resize.manifest_sha256), self.assertRaisesRegex(ValueError, 'unreviewed candidate'):
			run.verify_candidate(source)
		digest = run.resize.digest
		for name in ('flashgui/dx12_backend.h', 'tests/runner.cpp', 'x64/Debug/flashgui.lib', 'x64/Release/flashgui.lib'):
			with self.subTest(name=name), patch.object(run.resize, 'digest', lambda path: '0' * 64 if path == source / name else digest(path)):
				with self.assertRaisesRegex(ValueError, 'changed'):
					run.verify_candidate(source)

	def test_reviewed_copy(self):
		pins = list(run.candidate_archives.values())
		for label in ('night2', 'upload-candidate'):
			with self.assertRaisesRegex(ValueError, 'distinct'):
				run.verify_candidate(run.root / '_scratch' / label / 'source', pins)
		with self.assertRaisesRegex(ValueError, 'candidate only'):
			self.launch(self.m_folder / 'before', '--before', '--reviewed-archives', *pins)

		# Model a separate materialization inside our temporary directory. Never compile against it.
		copy = self.m_folder / '_scratch/reviewed-copy'
		copy.mkdir(parents=True)
		source = copy / 'source'
		manifest = copy / 'inputs.tsv'
		shutil.copyfile(run.candidate_dir / 'inputs.tsv', manifest)
		for row in manifest.read_text().splitlines():
			name = row.split('\t')[0]
			(source / name).parent.mkdir(parents=True, exist_ok=True)
			shutil.copyfile(run.candidate_dir / 'source' / name, source / name)
		other = []
		for config in ('Debug', 'Release'):
			archive = source / 'x64' / config / 'flashgui.lib'
			archive.parent.mkdir(parents=True)
			archive.write_bytes(config.encode('ascii'))
			other.append(run.resize.digest(archive))
		with patch.object(run, 'root', self.m_folder), patch.object(run.resize, 'root', self.m_folder):
			with self.assertRaisesRegex(ValueError, 'preserved'):
				run.verify_candidate(source)
			with self.assertRaisesRegex(ValueError, 'changed Debug'):
				run.verify_candidate(source, pins)
			for bad in (list(run.resize.archives.values()), pins[::-1], [other[0]] * 2):
				with self.assertRaisesRegex(ValueError, 'conflicting'):
					run.verify_candidate(source, bad)
			out = copy.parent / 'trial'
			with patch.object(run.resize, 'invoke', side_effect=lambda *args: self.fake(*args, source=source)) as invoke:
				self.assertEqual(self.launch(out, '--reviewed-archives', *other, '--build-only', source=source), 0)
				self.assertEqual(invoke.call_count, 1)
				self.check_hashes(out, source, False)
			(source / 'flashgui/extra.h').touch()
			with self.assertRaisesRegex(ValueError, 'unreviewed input'):
				run.verify_candidate(source, other)

	def test_changed_artifacts(self):
		def mutate(command, work, log, timeout):
			code = self.fake(command, work, log, timeout)
			if command[0] != 'cl':
				(log.parent / name).write_bytes(b'changed')
			return code

		for name in ('work/dx12_backend.cpp', 'work/probe.exe', 'compiler.log'):
			with self.subTest(name=name), patch.object(run.resize, 'invoke', side_effect=mutate):
				out = self.m_folder / Path(name).stem
				with self.assertRaisesRegex(ValueError, 'changed input or artifact'):
					self.launch(out, '--case', 'healthy')
				self.assertEqual(json.loads((out / 'summary.json').read_text())['exit'], 2)

	def test_indexed_draw(self):
		name = 'dx12_pipeline.h'
		text = (run.root / 'flashgui' / name).read_text(encoding='utf-8-sig')
		call = 'list->DrawIndexedInstanced(indexed ? draw.index_count : 6, draw_count, draw.first_index, 0, draw.first_instance);'
		self.assertEqual(text.count(call), 1)

		def check(replay):
			return run.instrument.edit(replay, name, [], before=False, merged=True, pipeline=True, budget=True)

		self.assertEqual(check(text), text)
		for other in ('', call + call, call.replace('draw.first_index', '0'), call.replace('draw_count', '1'), call + '\nlist->Close();', call + '\nuse(list);'):
			with self.subTest(other=other), self.assertRaises(ValueError):
				check(text.replace(call, other))

	def test_moved_draws(self):
		source = run.root / '_scratch/hosted-d/source'
		out = self.m_folder / 'moved'
		out.mkdir()
		run.instrument.instrument(source, out, before=False)
		self.assertIn('@bind(texture, srv)'.replace('@', '::fgui::tests::upload_probe::'), (out / 'dx12_pipeline.h').read_text())
		self.assertNotIn('get_texture_srv', (run.here / 'probe.cpp').read_text())
		text = (source / 'flashgui/dx12_pipeline.h').read_text(encoding='utf-8-sig')
		for token in ('list->Close()', 'list->ResourceBarrier(1)', 'list->DrawIndexedInstanced(6)'):
			with self.subTest(token=token), self.assertRaises(ValueError):
				run.instrument.edit(text + token, 'dx12_pipeline.h', [], before=False, merged=True, pipeline=True)

	def test_hosted_inventory(self):
		for folder in ('hosted-d', 'hosted-e/stage2'):
			with self.subTest(folder=folder):
				out = self.m_folder / folder.replace('/', '-')
				out.mkdir()
				run.instrument.instrument(run.root / '_scratch' / folder / 'source', out, before=False)
				self.assertEqual((out / 'dx12_hosted_inventory.h').is_file(), folder.startswith('hosted-e'))

	def test_merged_source(self):
		source = run.root / '_scratch' / run.resize.merged['folder'] / 'source'
		self.assertEqual(run.verify_candidate(source), run.resize.merged['archives'])
		with self.assertRaises(ValueError):
			run.verify_candidate(source, list(run.candidate_archives.values()))
		with self.assertRaisesRegex(ValueError, 'candidate only'):
			self.launch(self.m_folder / 'before', '--before', '--reviewed-inputs', 'a' * 64)
		for name, tokens in [('dx12_backend.cpp', ('signal_upload', 'submit_copy', 'Signal')), ('dx12_frame_resource.h', ('Signal',))]:
			text = (source / 'flashgui' / name).read_text(encoding='utf-8-sig')
			self.assertEqual(run.instrument.edit(text, name, [], before=False, merged=True), text)
			for token in tokens:
				with self.subTest(token=token), self.assertRaises(ValueError):
					run.instrument.edit(text + f'\n{token}();', name, [], before=False, merged=True)
		out = self.m_folder / 'merged'
		with patch.object(run.resize, 'invoke', side_effect=lambda *args: self.fake(*args, source=source)):
			self.assertEqual(self.launch(out, source=source), 0)
		summary = self.check_hashes(out, source, False)
		self.assertEqual([summary[key] for key in ('passed', 'red', 'not_run')], [10, 0, 0])


if __name__ == '__main__':
	unittest.main()
