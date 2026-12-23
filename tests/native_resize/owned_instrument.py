"""Private DX12 probes for a caller window. run.py pins the sources and static archive."""

import re


_matrix = {}
for count in (2, 3):
	for ordinal in range(-2, count):
		site = {-2: 'healthy', -1: 'assign'}.get(ordinal, f'get{ordinal}')
		for end in ('end', 'abandon'):
			for stats in ('', '_stats'):
				name = f'{site}_owned_{count}_{end}{stats}'
				_matrix[name] = (count, ordinal, end == 'abandon', bool(stats))
_matrix.update({
	'shutdown_assign_owned_2': (2, -1, False, False),
	'shutdown_get0_owned_2': (2, 0, True, True),
	'shutdown_get2_owned_3': (3, 2, False, True),
})
CASES = list(_matrix)
FORMAT_CASES = {name for name, args in _matrix.items() if args[0] == 2}


def expected(case):
	"""create_targets writes view i before it asks for buffer i + 1, so a later failure leaves a prefix in the reused heap."""
	_, ordinal, _, _ = _matrix[case]
	return str(int(ordinal > 0)), 'shutdown' if case.startswith('shutdown_') else 'verified'


_probe = '::fgui::tests::owned_probe::'
_replay = '''IASetPrimitiveTopology IASetIndexBuffer IASetVertexBuffers SetGraphicsRootDescriptorTable RSSetScissorRects
	DrawIndexedInstanced'''.split()

_drain = '@completed(*this, flush_queue(), @point::{});\n\t'
# old anchor: what replaces it since slice 1a
_merged = {
	'upload_fence->SetEventOnCompletion(upload_fence_value, upload_event)': [
		('upload_fence->SetEventOnCompletion(upload_fence_value, upload_event.m_handle)',
			'@checked(upload_fence->SetEventOnCompletion(upload_fence_value, upload_event.m_handle), "upload register")')],
	'WaitForSingleObject(upload_event, INFINITE);': [('WaitForSingleObject(upload_event.m_handle, INFINITE);', '@wait(upload_event);')],
	'cmd_queue->Signal(upload_fence.Get(), upload_fence_value + 1), "signal the upload fence"': [
		('hr = cmd_queue->Signal(upload_fence.Get(), value);', 'hr = @marker(*this, !strcmp(what, "signal the upload fence"));')],
	'cmd_queue->Signal(upload_fence.Get(), upload_fence_value + 1), "signal the flush fence"': [],
	'return wait_for_upload();\n}\n\nbool c_dx12_backend::wait_for_upload()': [
		('signal_upload("signal the upload fence") && wait_for_upload();',
			'signal_upload("signal the upload fence") && @completed(*this, wait_for_upload(), @point::upload);')],
	'flush_queue();\n\tback_buffers.clear();': [
		('if (!flush_queue() && m_contained)\n\t\treturn;\n\tback_buffers.clear();', _drain.format('release') + 'back_buffers.clear();')],
	'flush_queue();\n\ttextures[texture].Reset();': [
		('if (!flush_queue() && m_contained)\n\t\treturn;\n\n\tif (m_contained) {', _drain.format('unload') + 'if (m_contained) {')],
	'CloseHandle(upload_event);': [
		('upload_event.close();', 'if (upload_event && !CloseHandle(upload_event)) @stop("upload event close"); upload_event = {};')],
	'CloseHandle(fence_event);': [
		('fence_event.close();', 'if (fence_event && !CloseHandle(fence_event)) @stop("frame event close"); fence_event = {};'),
		('HANDLE m_handle = nullptr;', 'HANDLE m_handle = nullptr;\n\t\toperator HANDLE() const noexcept { return m_handle; }')],
	'fence->SetEventOnCompletion(fence_value, fence_event)': [('fence->SetEventOnCompletion(fence_value, fence_event.m_handle)',
		'@checked(fence->SetEventOnCompletion(fence_value, fence_event.m_handle), "slot register")')],
	'WaitForSingleObject(fence_event, INFINITE);': [('WaitForSingleObject(fence_event.m_handle, INFINITE);', '@wait(fence_event);')],
	'command_queue->Signal(fence.Get(), fence_value + 1)': [('command_queue->Signal(fence.Get(), value)', '@signal(*this, command_queue)')],
}


# since slice 1b the library's own window releases a texture in a function of its own
_freed = 'if (!flush_queue() && m_contained)\n\t\treturn;\n\n\tif (m_contained)\n\t\treturn release_texture(texture);'
_budget = {'flush_queue();\n\ttextures[texture].Reset();': [(_freed, _drain.format('unload') + 'if (m_contained)\n\t\treturn release_texture(texture);')]}


def _edit(text, edits, merged=False):
	if merged:
		anchors = _merged | _budget if _freed in text else _merged
		edits = [change for old, new in edits for change in anchors.get(old, [(old, new)])]
	for old, new in edits:
		if text.count(old) != 1:
			raise ValueError(f'expected one owned probe anchor: {old!r}')
		text = text.replace(old, new.replace('@', _probe))
	return text


def _census(text, expected):
	actual = re.findall(r'->\s*(GetBuffer|CreateRenderTargetView|ResizeBuffers|Close|Reset|ExecuteCommandLists|'
		r'Present1?|Signal|SetEventOnCompletion|EndQuery|ResolveQueryData)\s*\(', text)
	if actual != expected.split():
		raise ValueError(f'owned native calls changed: {actual}')


def _commands(text, name, methods):
	if re.findall(name + r'->(\w+)\(', text) != methods:
		raise ValueError('owned command list sites changed')
	pointer = 'cmd.Get()' if name == 'cmd' else name
	return re.sub(name + r'->(\w+)\(', _probe + f'command({pointer}, "' + r'\1")->\1(', text)


def _backend(text, merged, pipeline):
	_census(text, '''Close GetBuffer CreateRenderTargetView ResizeBuffers SetEventOnCompletion EndQuery Close GetBuffer
		CreateRenderTargetView EndQuery ResolveQueryData Close ExecuteCommandLists Present Close Reset Reset Close ExecuteCommandLists
		Signal SetEventOnCompletion''' if merged else '''Close GetBuffer CreateRenderTargetView ResizeBuffers EndQuery Close GetBuffer CreateRenderTargetView
		EndQuery ResolveQueryData Close ExecuteCommandLists Present Close Reset Reset Close ExecuteCommandLists
		Signal SetEventOnCompletion Signal''')
	first = text.index('void c_dx12_backend::begin_frame()')
	last = text.index('void c_dx12_backend::post_present()')
	frames = text[first:last]
	frames = _commands(frames, 'cmd', '''SetDescriptorHeaps SetGraphicsRootSignature SetGraphicsRoot32BitConstants
		RSSetViewports RSSetScissorRects ResourceBarrier OMSetRenderTargets ClearRenderTargetView'''.split() +
		([] if pipeline else _replay) + 'ResourceBarrier EndQuery ResolveQueryData Close'.split())
	text = text[:first] + frames + text[last:]
	assign = 'back_buffers.assign(buffer_count, nullptr);'
	get = 'swapchain->GetBuffer(i, IID_PPV_ARGS(&back_buffers[i]))'
	resize = 'swapchain->ResizeBuffers(buffer_count, new_width, new_height, dxgiformat, swapchain_flags)'
	select = 'frame_index = swapchain->GetCurrentBackBufferIndex();\n\tif (frame_index >= frame_resources.size())'
	register = 'upload_fence->SetEventOnCompletion(upload_fence_value, upload_event)'
	signal = 'cmd_queue->Signal(upload_fence.Get(), upload_fence_value + 1)'
	return _edit(text, [
		('EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter))',
			'EnumWarpAdapter(IID_PPV_ARGS(&adapter))'),
		('cmd_queue.Get(), // command queue for the swapchain', '@binding(*this), // command queue for the swapchain'),
		('void c_dx12_backend::create_targets() {', 'void c_dx12_backend::create_targets() {\n\t@targets(*this);'),
		(assign, f'if (@assign(*this)) throw std::bad_alloc{{}};\n\t\t{assign}\n\t\t@assigned(*this);'),
		(get, f'@inject(*this, i) ? E_FAIL : @acquired(*this, i, {get})'),
		('device->CreateRenderTargetView(back_buffers[i].Get(), nullptr, rtv_handle);', '@view(*this, i, rtv_handle);'),
		(resize, f'(@before_resize(*this, new_width, new_height), @checked({resize}, "ResizeBuffers"))'),
		(select, '@select_target(*this);\n\t' + select),
		('frame_target = back_buffers[frame_index];', '@select_slot(*this); frame_target = back_buffers[frame_index];'),
		('begin_gpu_sample(fr, *stats);', '@sample(); begin_gpu_sample(fr, *stats);'),
		('fr.command_list->EndQuery(', '@command(fr.command_list.Get(), "start")->EndQuery('),
		('saved->command_list->Close()', '@discard(saved->command_list.Get())'),
		('cmd_queue->ExecuteCommandLists(1, cmd_lists);', '@execute(*this, cmd_lists[0], false); cmd_queue->ExecuteCommandLists(1, cmd_lists);'),
		('tests::read_owned_dx12(swapchain, device.Get(), cmd_queue.Get());',
			'@readback(*this); tests::read_owned_dx12(swapchain, device.Get(), cmd_queue.Get());'),
		('hr = swapchain->Present(sync_interval, present_flags);', 'hr = @present(*this, sync_interval, present_flags);'),
		('cmd_queue->ExecuteCommandLists(1, lists);', '@execute(*this, lists[0], true); cmd_queue->ExecuteCommandLists(1, lists);'),
		(register, f'@checked({register}, "upload register")'),
		('WaitForSingleObject(upload_event, INFINITE);', '@wait(upload_event);'),
		(signal + ', "signal the upload fence"', '@marker(*this, true), "signal the upload fence"'),
		(signal + ', "signal the flush fence"', '@marker(*this, false), "signal the flush fence"'),
		('return wait_for_upload();\n}\n\nbool c_dx12_backend::wait_for_upload()',
			'return @completed(*this, wait_for_upload(), @point::upload);\n}\n\nbool c_dx12_backend::wait_for_upload()'),
		('void c_dx12_backend::wait_for_gpu() {\n\tflush_queue();',
			'void c_dx12_backend::wait_for_gpu() {\n\t@completed(*this, flush_queue(), @point::drain);'),
		('flush_queue();\n\tback_buffers.clear();', '@completed(*this, flush_queue(), @point::release);\n\tback_buffers.clear();'),
		('flush_queue();\n\trelease_gpu_samples();', '@completed(*this, flush_queue(), @point::shutdown);\n\trelease_gpu_samples();'),
		('flush_queue();\n\ttextures[texture].Reset();', '@completed(*this, flush_queue(), @point::unload);\n\ttextures[texture].Reset();'),
		('CloseHandle(upload_event);', 'if (!CloseHandle(upload_event)) @stop("upload event close");'),
		('dcomp_device.Reset();', 'dcomp_device.Reset();\n\t@teardown(*this);'),
	], merged)


def instrument(source, work):
	lib = source / 'flashgui'
	tests = source / 'tests'
	def read(path):
		return path.read_text(encoding='utf-8-sig')

	merged = (lib / 'dx12_custody.h').is_file()
	pipeline = (lib / 'dx12_pipeline.h').is_file()
	slot = read(lib / 'dx12_frame_resource.h')
	_census(slot, 'Close Reset Reset SetEventOnCompletion Signal')
	register = 'fence->SetEventOnCompletion(fence_value, fence_event)'
	readback = read(tests / 'owned_pixels/readback.cpp')
	_census(readback, 'Signal GetBuffer GetBuffer Close ExecuteCommandLists')
	parent = read(tests / 'owned_process.h')
	first = parent.index('// a crash can also exit 3;')
	last = parent.index('\n\t}', first)
	if not parent[first:last].endswith('FGUI_CHECK(log.find("[flashgui]") == std::string::npos);'):
		raise ValueError('owned child validation changed')
	files = {
		'owned_cases.inc': ''.join(f'FGUI_TEST({key}) {{ exercise("{key}", {n}, {i}, {int(a)}, {int(s)}); }}\n'
			for key, (n, i, a, s) in _matrix.items()),
		'owned_process.h': _edit(parent, [
			("log.erase(std::remove(log.begin(), log.end(), '\\r'), log.end());",
				'for (auto pos = log.find("\\r\\n"); pos != std::string::npos; pos = log.find("\\r\\n", pos + 1)) log.erase(pos, 1);'),
			(parent[first:last], '@worker_result(test, log, exit_code);'),
		]),
		'readback.cpp': _edit(readback, [
			('#include "readback.h"', '#include "owned_pixels/readback.h"'), ('#include "../test.h"', '#include "test.h"'),
			('"DX12 readback completion failed:', '"UNSAFE DX12 readback completion failed:'),
			('active = this;', 'FGUI_CHECK(hr == S_OK && m_dxgi); active = this;'),
		]),
		'flashgui.cpp': read(lib / 'flashgui.cpp'),
		'dx12_backend.cpp': _backend(read(lib / 'dx12_backend.cpp'), merged, pipeline),
		'dx12_backend.h': _edit(read(lib / 'dx12_backend.h'), [
			('#include "backend.h"', '#include "owned_probe.h"\n#include "backend.h"'),
			('private:\n\t\tc_window& m_window;', 'const auto& samples() const { return m_gpu_samples; }\n'
				'\t\tbool sampling() const { return m_recording_sample != nullptr; }\n\tprivate:\n\t\tc_window& m_window;'),
		]),
		'dx12_pso_builder.h': _edit(read(lib / 'dx12_pso_builder.h'), [
			('return pipeline_state;', '@built(pipeline_state.Get(), pso_desc); return pipeline_state;'),
		]),
		'dx12_frame_resource.h': _edit(slot, [
			('command_list->Close()', '@checked(command_list->Close(), "initial close")'),
			('CloseHandle(fence_event);', 'if (!CloseHandle(fence_event)) @stop("frame event close");'),
			('HRESULT wait_for_gpu(uint64_t* wait_ns = nullptr) const {',
				'HRESULT wait_for_gpu(uint64_t* wait_ns = nullptr) const { @slot(*this, nullptr);'),
			('HRESULT reset(ID3D12PipelineState* pso, bool& allocator_reset) {',
				'HRESULT reset(ID3D12PipelineState* pso, bool& allocator_reset) { @slot(*this, pso);'),
			(register, f'@checked({register}, "slot register")'),
			('WaitForSingleObject(fence_event, INFINITE);', '@wait(fence_event);'),
			('command_queue->Signal(fence.Get(), fence_value + 1)', '@signal(*this, command_queue)'),
		], merged),
	}
	if pipeline:
		# since hosted slice D the draw loop, and the unit that builds the pipeline
		header, unit = [read(lib / f'dx12_pipeline.{kind}') for kind in ('h', 'cpp')]
		_census(header + unit, '')
		files['dx12_pipeline.h'] = _edit(_commands(header, 'list', _replay), [('#pragma once', '#pragma once\n#include "owned_probe.h"')])
		files['dx12_pipeline.cpp'] = unit
	if merged:
		# both include the slot, so they have to be compiled with the same private copy
		files['dx12_custody.h'] = _edit(read(lib / 'dx12_custody.h'), [('#pragma once', '#pragma once\n#include "owned_probe.h"')])
		files['dx12_custody.cpp'] = read(lib / 'dx12_custody.cpp')
		if (lib / 'dx12_hosted_inventory.h').is_file(): # the unit includes it, and from its own folder it would find the original custody
			files['dx12_hosted_inventory.h'] = read(lib / 'dx12_hosted_inventory.h')
	for name, text in files.items():
		with (work / name).open('x', encoding='utf-8', newline='\n') as file:
			file.write(text)
	return [work / name for name in files if name.endswith('.cpp')]
