"""Private frame-close and reset fault probes. Run from an x64 VS developer prompt."""

import argparse
import hashlib
import importlib.util
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile


here = Path(__file__).resolve().parent
sys.path.insert(0, str(here.parent))
import desktop_batch

root = here.parents[1]
spec = importlib.util.spec_from_file_location('native_resize_launcher', here.parent / 'native_resize/run.py')
resize = importlib.util.module_from_spec(spec)
spec.loader.exec_module(resize)
cases = [f'{path}_{api}' for api in ('dx11', 'dx12') for path in ('end', 'abandon', 'forgotten')]


def sha256(path):
	return hashlib.sha256(path.read_bytes()).hexdigest()


def instrument(lib, work, before=False, reset_before=False, candidate=False):
	probe = 'fgui::tests::probe::'
	discard = 'recording' if before else 'saved'
	signal = 'command_queue->Signal(fence.Get(), fence_value + 1)'
	target = 'swapchain->GetBuffer(frame_index, IID_PPV_ARGS(&frame_target))'
	deferred = 'm_device->CreateDeferredContext(0, &m_deferred)'
	wait = 'fr.wait_for_gpu(stats ? &stats->m_gpu_wait_ns : nullptr)'
	present = 'swapchain->Present(sync_interval, present_flags)'
	observed = f'{probe}observe_present({present})' if candidate else present
	entry = 'HRESULT reset(ID3D12PipelineState* pso) {'
	updated = 'HRESULT reset(ID3D12PipelineState* pso, bool& allocator_reset) {'
	if candidate or (not before and not reset_before and updated in (lib / 'dx12_frame_resource.h').read_text(encoding='utf-8-sig')):
		entry = updated
	# since slice 1a one function signals for uploads and flushes, and a destructor in dx12_custody.cpp passes over the slots
	merged = (lib / 'dx12_custody.h').is_file()
	if merged:
		signal = 'command_queue->Signal(fence.Get(), value)'
	# since hosted slice D the DX12 draw loop is in dx12_pipeline.h
	replay = (lib / 'dx12_pipeline.h').is_file()
	# drawing moved to dx11_pipeline.cpp, which gets the context from here
	seam = (lib / 'dx11_pipeline.cpp').is_file()
	recording = [(f'{call}(m_deferred.Get()', f'{call}({probe}checked(m_deferred.Get())', 1)
		for call in ('upload_projection', 'bind', 'upload_buffer', 'replay')] if seam else []
	backend_checks = []
	reset = [
		('command_allocator->Reset()', probe + 'checked(command_allocator.Get())->Reset()', 1),
		('command_list->Reset(', probe + 'checked(command_list.Get())->Reset(', 1),
	]
	if reset_before or candidate:
		backend_checks.append((wait, f'{probe}waited({wait}, fr.fence.Get(), fr.fence_value)', 1))
		reset = [
			('command_allocator->Reset()', probe + 'reset_allocator(command_allocator.Get(), command_list.Get())', 1),
			('command_list->Reset(command_allocator.Get(), pso)',
				probe + 'reset_list(command_list.Get(), command_allocator.Get(), pso)', 1),
		]
	if candidate:
		# guard the helper entries, not just the later native calls
		wait_entry = 'HRESULT wait_for_gpu(uint64_t* wait_ns = nullptr) const {'
		reset.append((wait_entry, wait_entry + ' ' + probe + 'before_wait();', 1))
		create = 'void c_dx12_backend::create_targets() {'
		diagnostic = 'bool c_dx12_backend::frame_failed(HRESULT hr, const char* what) {'
		owned = 'frame_target = back_buffers[frame_index];'
		marker = 'cmd_queue->Signal(upload_fence.Get(), upload_fence_value + 1)'
		backend_checks.extend([
			(create, create + ' ' + probe + 'before_targets();', 1),
			(diagnostic, diagnostic + ' if (FAILED(hr)) ' + probe + 'before_diagnostic(hr, what);', 1),
			(owned, probe + 'before_target(frame_index); ' + owned, 1),
			('begin_gpu_sample(fr, *stats);', probe + 'before_sample(); begin_gpu_sample(fr, *stats);', 1),
			*([('cmd_queue->Signal(upload_fence.Get(), value)', f'{probe}signaled(cmd_queue->Signal(upload_fence.Get(), value))', 1)] +
				[(f'signal_upload("signal the {kind} fence") && wait_for_upload();', f'signal_upload("signal the {kind} fence") && '
					f'{probe}completed(wait_for_upload(), upload_fence.Get(), upload_fence_value, {flush});', 1)
					for kind, flush in (('upload', 'false'), ('flush', 'true'))] if merged else
				[(marker, f'{probe}signaled({marker})', 2), ('return wait_for_upload();', 'return ' + probe +
					'completed(wait_for_upload(), upload_fence.Get(), upload_fence_value, false);', 1)]),
			('EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter))',
				'EnumWarpAdapter(IID_PPV_ARGS(&adapter))', 1),
		])
	for name, edits in {
		'dx11_backend.cpp': [
			(deferred, f'({probe}before_deferred(), {deferred})', 2),
			('m_deferred->FinishCommandList(FALSE, &commands)', probe + 'finish(m_deferred.Get(), &commands, false)', 1),
			('m_deferred->FinishCommandList(FALSE, &discarded)', probe + 'finish(m_deferred.Get(), &discarded, true)', 1),
			('m_deferred->', probe + 'checked(m_deferred.Get())->', 1 if seam else 19),
			*recording,
			('m_immediate->ExecuteCommandList(', probe + 'before_execute(), m_immediate->ExecuteCommandList(', 1),
			('hr = m_swapchain->Present(', probe + 'before_present(), hr = m_swapchain->Present(', 1),
		],
		'dx12_backend.cpp': [
			('cmd->Close()', probe + 'close(cmd.Get(), fr.command_allocator.Get(), false)', 1),
			(f'{discard}->command_list->Close()', probe + f'close({discard}->command_list.Get(), {discard}->command_allocator.Get(), true)', 1),
			(target, f'({probe}before_target(frame_index), {target})', 1),
			*backend_checks,
			('fr.command_list->EndQuery(', probe + 'checked(fr.command_list.Get())->EndQuery(', 1),
			('cmd_queue->ExecuteCommandLists(1, cmd_lists)', probe + 'before_execute(), cmd_queue->ExecuteCommandLists(1, cmd_lists)', 1),
			('hr = ' + present, f'{probe}before_present(), hr = {observed}', 1),
		],
		'dx12_frame_resource.h': [
			(entry, entry + ' ' + probe + 'before_reset();', 1),
			(signal, f'({probe}before_signal(), {probe}signaled({signal}))', 1),
			*reset,
		],
		**({'dx12_pipeline.h': [('list->', probe + 'checked(list)->', 6)]} if replay else {}),
	}.items():
		source = (lib / name).read_text(encoding='utf-8-sig')
		calls = re.findall(r'->\s*(CreateDeferredContext|GetBuffer|FinishCommandList|Close|Reset|ExecuteCommandLists?|Present1?|Signal)\s*\(', source)
		expected = {
			'dx11_backend.cpp': ['CreateDeferredContext', 'GetBuffer', 'CreateDeferredContext', 'FinishCommandList',
				'ExecuteCommandList', 'Present', 'FinishCommandList'],
			'dx12_backend.cpp': ['Close', 'GetBuffer', 'Close', 'GetBuffer', 'Close', 'ExecuteCommandLists', 'Present',
				'Close', 'Reset', 'Reset', 'Close', 'ExecuteCommandLists', 'Signal'] + ([] if merged else ['Signal']),
			'dx12_frame_resource.h': ['Close', 'Reset', 'Reset', 'Signal'],
			'dx12_pipeline.h': [],
		}
		if calls != expected[name]:
			raise SystemExit(f'{name}: native call sites changed: {calls}')
		if candidate and not merged and name == 'dx12_backend.cpp':
			flush = source.index('bool c_dx12_backend::flush_queue()')
			if source[flush:].count('return wait_for_upload();') != 1:
				raise SystemExit('DX12 cleanup flush changed')
			source = source[:flush] + source[flush:].replace('return wait_for_upload();',
				'return ' + probe + 'completed(wait_for_upload(), upload_fence.Get(), upload_fence_value, true);')
		for old, new, count in edits:
			if source.count(old) != count:
				raise SystemExit(f'{name}: cannot isolate {old}')
			source = source.replace(old, new)
		if name == 'dx12_backend.cpp':
			# cmd is a different (upload) list outside the frame functions
			start = source.index('void c_dx12_backend::begin_frame()')
			end = source.index('void c_dx12_backend::post_present()')
			frames = source[start:end]
			if frames.count('cmd->') != (11 if replay else 17):
				raise SystemExit('DX12 frame command list use changed')
			source = source[:start] + frames.replace('cmd->', probe + 'checked(cmd.Get())->') + source[end:]
		(work / name).write_text('#include "probe.h"\n' + source, encoding='utf-8')

	# flashgui.cpp also instantiates the private frame resource via dx12_backend.h
	for name in ('dx12_backend.h', 'flashgui.cpp', *(('dx12_custody.h', 'dx12_custody.cpp') if merged else ())):
		(work / name).write_bytes((lib / name).read_bytes())
	if (lib / 'dx12_hosted_inventory.h').is_file(): # the unit includes it, and from its own folder it would find the original slot
		(work / 'dx12_hosted_inventory.h').write_bytes((lib / 'dx12_hosted_inventory.h').read_bytes())
	return ['dx12_custody.cpp'] if merged else []


def outcome(case, code, output):
	"""3 is a skip only with its line: threads that abort together can also end with 3."""
	if code == 3 and not any(line.startswith(f'SKIP {case}: ') for line in output.splitlines()):
		print(f'{case}: exit 3 without a SKIP line, the process aborted', flush=True)
		return 4
	return code


def main():
	parser = argparse.ArgumentParser(description=__doc__)
	parser.add_argument('source', type=Path, help='matching solution source tree with x64/<configuration>/flashgui.lib')
	parser.add_argument('--configuration', choices=('Debug', 'Release'), default='Debug')
	mode = parser.add_mutually_exclusive_group()
	mode.add_argument('--before', action='store_true', help='replay the six pre-contract controls on the original source')
	mode.add_argument('--reset-before', action='store_true', help='only DX12 frame Reset red controls on night1')
	mode.add_argument('--reset', action='store_true', help='DX12 Reset quarantine and recovery, including owned Present')
	matrix = cases + [case + '_stats' for case in cases]
	resets = [f'reset_{stage}_{path}{suffix}' for stage in ('allocator', 'list')
		for path in ('end', 'abandon') for suffix in ('', '_stats')]
	green = resets + [f'reset_{stage}_forgotten{suffix}' for stage in ('allocator', 'list') for suffix in ('', '_stats')]
	green += ['reset_owned_allocator', 'reset_owned_list']
	parser.add_argument('--reviewed-inputs', metavar='SHA256', help='digest of inputs.tsv of a frozen candidate, instead of the library pins')
	parser.add_argument('--case', choices=matrix + green)
	args = parser.parse_args()
	if args.reviewed_inputs and (args.before or args.reset_before):
		parser.error('--reviewed-inputs is for candidates, not for the red controls')
	if args.reset:
		matrix = green
	elif args.reset_before:
		matrix = resets
	elif args.before:
		matrix = cases
	if args.case and args.case not in matrix:
		parser.error('case does not belong to the selected probe mode')
	source = args.source.resolve()
	lib = source / 'flashgui'
	tests = source / 'tests'
	deps = root / 'vcpkg_installed/x64-windows-static'
	archive = source / 'x64' / args.configuration / 'flashgui.lib'
	if not archive.is_file() or any(p.stat().st_mtime_ns > archive.stat().st_mtime_ns
		for p in lib.rglob('*') if p.suffix in ('.cpp', '.h', '.c')):
		raise SystemExit('build a fresh matching x64 flashgui.lib first')
	if args.reviewed_inputs:
		resize.verify(source, args.configuration, args.reviewed_inputs)
	debug = args.configuration == 'Debug'
	flags = ['/MTd', '/Od', '/D_DEBUG'] if debug else ['/MT', '/O2', '/DNDEBUG']
	if args.before:
		flags.append('/DFLASHGUI_TEST_BEFORE')
	extra = []
	if args.reset_before or args.reset:
		# skipping a native Reset requires a reviewed, fully guarded command path
		pins = {tests / 'gpu_fixture.cpp': '2048b1ada865056947baa98a1acf69040195283abe3398be7b0d3303dea07187'}
		if args.reset:
			# the private class layout must match the implementation
			pair = (sha256(lib / 'dx12_backend.cpp'), sha256(lib / 'dx12_backend.h'))
			if not args.reviewed_inputs and pair not in {
				('e04a8561f1f1081dee3df978663e7650c4d2773db2f4a9ccf6fb71910fe85f78',
				 '8636d4b9c1574591891494e7ef1a19b6e9d08646efc769eea92d59e82c50cf46'),
				('31d0c1c92dfdb1e305f25b60c27c80aa1199cf3a870c3848954a127b1e929c7a',
				 '608ff1dd246080750871da474c91f405d9e019f11ea28eb33b04e0b8225d0e59'),
				('6cd7d1b430feaebca1117256348da02bd667791c82f5e9805059e0b8281e8133',
				 '870e5da2e44b605fab808bf0822c56ed97796c7a564fa13d3adc6f30914b0055'),
			}:
				raise SystemExit('dx12_backend.cpp/.h: unreviewed reset input pair; review before instrumenting')
			if not args.reviewed_inputs:
				pins[lib / 'dx12_frame_resource.h'] = ('33940911567f1ba85fd18a65d336ecfa8e39c6768162c188ff2eaa00139895be'
					if (lib / 'dx12_custody.h').is_file() else 'b962cf214104e2e558f31c20ae5c9cc9feff8ff61ef58400a414df9d7bee6194')
			pins.update({
				tests / 'gpu_fixture.h': 'e62819914b5290c6511b5b1a89a80b2dbefd537809ce0569806c2e61b6adf122',
				tests / 'owned_pixels/readback.h': 'bdf46004fcf1d4831cdc23c44435f8656b85bcedea44e6b0585e95798cfbdfc6',
				tests / 'owned_pixels/readback.cpp': 'c80b2d5e584b4de1a8c914a9d2abd484f08dc642f9b8c6a2879da90483b3e35b',
				tests / 'owned_process.h': '0c3fdf6490cbf0769b912c8577b91e01c3138a9755bdc41c4441b4f2e37667ba',
			})
		else:
			pins.update({
				lib / 'dx12_backend.cpp': '8924fe48c7643fde36993e8e383f1e4611a0593f2a42e476be163140296c9ca1',
				lib / 'dx12_frame_resource.h': '66512429444b41242f3476ea5b76e0180bf35811a371a227c3428fe4df294713',
			})
		for path, digest in pins.items():
			if sha256(path) != digest:
				raise SystemExit(f'{path.name}: reset input changed; review before instrumenting')
		if args.reset:
			flags.extend(['/DFLASHGUI_TEST_RESET', '/DFLASHGUI_TEST_OWNED_PIXELS'])
			extra.append(tests / 'owned_pixels/readback.cpp')
		else:
			flags.append('/DFLASHGUI_TEST_RESET_BEFORE')
	link = ['/OPT:NOICF', '/OPT:NOREF'] if debug else ['/LTCG']
	scratch = root / ('_scratch/night-reset-red' if args.reset_before else '_scratch/qa-native-recording')
	if args.reset:
		scratch = root / '_scratch/night-reset-green'
	scratch.mkdir(parents=True, exist_ok=True)
	with tempfile.TemporaryDirectory(dir=scratch) as temp:
		work = Path(temp)
		more = instrument(lib, work, args.before, args.reset_before, args.reset)
		# a private copy that takes the answer of a private desktop as well, where every Present says occluded
		fixture, count = re.subn(r'FGUI_CHECK\(m_swapchain->Present\(0, 0\) == S_OK\);',
			'{ const auto shown = m_swapchain->Present(0, 0); FGUI_CHECK(shown == S_OK || shown == DXGI_STATUS_OCCLUDED); }',
			(tests / 'gpu_fixture.cpp').read_text(encoding='utf-8-sig'))
		if count > 1:
			raise SystemExit('gpu_fixture.cpp: cannot isolate Present')
		(work / 'gpu_fixture.cpp').write_text(fixture, encoding='utf-8')
		env = dict(os.environ, TMP=temp, TEMP=temp, CL='', _CL_='', LINK='', _LINK_='')
		subprocess.run(['cl', '/nologo', '/std:c++latest', '/permissive-', '/utf-8', '/EHsc', '/W3', '/WX', '/sdl',
			*flags, '/DNOMINMAX', '/DUNICODE', '/D_UNICODE', '/I', here, '/I', work, '/I', lib, '/I', lib / 'include',
			'/I', tests, '/I', deps / 'include', here / 'probe.cpp', here.parent / 'runner.cpp', 'gpu_fixture.cpp', *extra,
			'flashgui.cpp', 'dx11_backend.cpp', 'dx12_backend.cpp', *more, '/link', *link, archive,
			f'/LIBPATH:{deps / ("debug/lib" if debug else "lib")}', 'DirectX-Guids.lib', 'd3d11.lib', 'd3d12.lib',
			'dxgi.lib', 'dxguid.lib', 'dcomp.lib', 'd3dcompiler.lib', 'dwrite.lib', 'user32.lib', 'gdi32.lib'],
			cwd=work, env=env, check=True, timeout=120)
		if args.reviewed_inputs:
			resize.verify(source, args.configuration, args.reviewed_inputs)
		results = []
		selected = [args.case] if args.case else matrix
		logs = work / 'logs'
		with desktop_batch.c_batch(work / 'probe.exe', logs, len(selected), limit=75, folder=work, injected=True) as batch:
			for case in selected:
				print(args.configuration, case, flush=True)
				code = batch.run(case)
				output = (logs / f'{case}.log').read_text(encoding='utf-8', errors='replace')
				print(output, end='', flush=True)
				results.append(outcome(case, 'timeout' if code is None else code, output))
		print(f'passed={results.count(0)} failed={len(results) - results.count(0) - results.count(3)} skipped={results.count(3)}')
		if any(code not in (0, 3) for code in results):
			raise SystemExit(1)
		raise SystemExit(3 if 3 in results else 0)


if __name__ == '__main__':
	try:
		main()
	except desktop_batch.c_stopped as error:
		print(f'STOPPED, no result: {error}')
		raise SystemExit(2)
	except (OSError, ValueError) as error:
		raise SystemExit(f'FAIL: {error}')
