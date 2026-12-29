"""Private caller-HWND DX12 flush controls. The launcher pins the source and the archive."""

import re


_boundaries = {'release': 'back_buffers_clear', 'resize': 'back_buffers_clear',
	'shutdown': 'textures_clear', 'destroy': 'texture_reset'}
_faults = ('healthy', 'signal', 'register', 'wait', 'early', 'removed')
CASES = {f'{target}_{fault}': 'none' if fault == 'healthy' else boundary
	for target, boundary in _boundaries.items() for fault in _faults}


_begin = '@begin_flush(*this, @site::{0}, {1});\n\t@returned(*this, flush_queue());\n\t@boundary(*this, @site::{0});\n\t'
_signal = 'cmd_queue->Signal(upload_fence.Get(), upload_fence_value + 1), "signal the {} fence"'
# old anchor: what replaces it since slice 1a
_merged = {
	'std::cerr << msg;\n\treturn true;': [
		('std::cerr << message;\n\treturn true;', 'std::cerr << message;\n\t@diagnostic(hr, message);\n\treturn true;')],
	'flush_queue();\n\tback_buffers.clear();': [
		('if (!flush_queue() && m_contained)\n\t\treturn;\n\tback_buffers.clear();', _begin.format('release', 0) + 'back_buffers.clear();')],
	'flush_queue();\n\ttextures[texture].Reset();': [
		('if (!flush_queue() && m_contained)\n\t\treturn;\n\n\tif (m_contained) {', _begin.format('destroy', 'texture') + 'if (m_contained) {')],
	'if (!end_upload())\n\t\t\tthrow': [('if (!submit_copy(out_resource, upload)) {',
		'@staging(*this, upload.Get(), out_resource.Get(), UINT_MAX);\n\t\tif (!submit_copy(out_resource, upload)) {')],
	'if (!end_upload())\n\t\treturn false;': [('if (!submit_copy(texture, upload)) {',
		'@staging(*this, upload.Get(), texture.Get(), slot);\n\tif (!submit_copy(texture, upload)) {')],
	'if (failed(upload_allocator->Reset()': [('const HRESULT allocator_hr = upload_allocator->Reset();',
		'@begin_upload(*this);\n\tconst HRESULT allocator_hr = upload_allocator->Reset();')],
	'if (failed(upload_list->Close(),': [
		('const HRESULT close_hr = upload_list->Close();', 'const HRESULT close_hr = @close(@issue::upload, upload_list.Get());')],
	_signal.format('upload'): [('hr = cmd_queue->Signal(upload_fence.Get(), value);', 'hr = @signal(*this, !strcmp(what, "signal the flush fence"));')],
	_signal.format('flush'): [],
	'return wait_for_upload();\n}\n\nbool c_dx12_backend::wait_for_upload()': [('signal_upload("signal the upload fence") && wait_for_upload();',
		'signal_upload("signal the upload fence") && @uploaded(*this, wait_for_upload());')],
	'upload_fence->SetEventOnCompletion(upload_fence_value, upload_event)': [
		('upload_fence->SetEventOnCompletion(upload_fence_value, upload_event.m_handle)', '@registration(*this)')],
	'WaitForSingleObject(upload_event, INFINITE);': [('WaitForSingleObject(upload_event.m_handle, INFINITE);', '@wake(*this);')],
	'CloseHandle(upload_event);': [('upload_event.close();', 'if (upload_event) { @close_event(upload_event); upload_event = {}; }')],
	'shutdown();\n\t\t}': [('shutdown();\n\t\t\t// the device goes',
		'@destructor(*this, false);\n\t\t\tshutdown();\n\t\t\t@destructor(*this, true);\n\t\t\t// the device goes')],
	'CloseHandle(fence_event);': [('fence_event.close();', 'if (fence_event) { @close_event(fence_event); fence_event = {}; }'),
		('HANDLE m_handle = nullptr;', 'HANDLE m_handle = nullptr;\n\t\toperator HANDLE() const noexcept { return m_handle; }')],
	'fence->SetEventOnCompletion(fence_value, fence_event)': [
		('fence->SetEventOnCompletion(fence_value, fence_event.m_handle)', '(@stop("frame register"), E_FAIL)')],
	'WaitForSingleObject(fence_event, INFINITE);': [('WaitForSingleObject(fence_event.m_handle, INFINITE);', '@stop("frame wait");')],
	'command_queue->Signal(fence.Get(), fence_value + 1)': [('command_queue->Signal(fence.Get(), value)', '@frame_signal(*this, command_queue)')],
}


# since slice 1b the library's own window releases a texture in a function of its own
_freed = 'if (!flush_queue() && m_contained)\n\t\treturn;\n\n\tif (m_contained)\n\t\treturn release_texture(texture);'
_budget = {
	'flush_queue();\n\ttextures[texture].Reset();': [(_freed, _begin.format('destroy', 'texture') + 'if (m_contained)\n\t\treturn release_texture(texture);')],
	'targets_ready = true;': [('target_desc = desc;\n\ttargets_ready = true;', 'target_desc = desc;\n\ttargets_ready = true;\n\t@targets(*this);')],
	'++freed_textures;': [('textures[texture].Reset();\n\t++freed_textures;', 'textures[texture].Reset();\n\t@credit(*this, texture); ++freed_textures;')],
}


def _edit(text, edits, merged=False):
	if merged:
		anchors = _merged | _budget if _freed in text else _merged
		edits = [change for old, new in edits for change in anchors.get(old, [(old, new)])]
	for old, new in edits:
		if text.count(old) != 1:
			raise ValueError(f'expected one owned completion anchor: {old!r}')
		text = text.replace(old, new.replace('@', '::fgui::tests::owned_probe::'))
	return text


def _census(text, expected):
	calls = re.findall(r'\b(GetBuffer|CreateRenderTargetView|CreateShaderResourceView|ResizeBuffers|Close|Reset|'
		r'ExecuteCommandLists|Present1?|Signal|SetEventOnCompletion|WaitForSingleObject|GetCompletedValue|'
		r'CloseHandle|flush_queue|clear|release|DrawIndexedInstanced|SetGraphicsRootDescriptorTable)\s*\(', text)
	if calls != expected.split():
		raise ValueError(f'owned completion native sites changed: {calls}')


def _flush(site, line, slot='0'):
	guard = '' if site == 'shutdown' else f'@boundary(*this, @site::{site});\n\t'
	return 'flush_queue();\n\t' + line, (f'@begin_flush(*this, @site::{site}, {slot});\n\t'
		'@returned(*this, flush_queue());\n\t' + guard + line)


# since hosted slice D the draw loop is in dx12_pipeline.h
_draws = 'SetGraphicsRootDescriptorTable DrawIndexedInstanced'


def _backend(text, merged, pipeline):
	expected = '''Reset clear Close release clear GetBuffer clear CreateRenderTargetView flush_queue flush_queue clear
		ResizeBuffers clear SetEventOnCompletion WaitForSingleObject GetCompletedValue GetCompletedValue GetCompletedValue
		GetCompletedValue Reset Close Reset GetBuffer CreateRenderTargetView Reset SetGraphicsRootDescriptorTable
		DrawIndexedInstanced Close ExecuteCommandLists Reset Present flush_queue Reset Close CreateShaderResourceView Reset Reset
		Close ExecuteCommandLists Signal GetCompletedValue SetEventOnCompletion WaitForSingleObject flush_queue flush_queue
		flush_queue clear clear release Reset Reset Reset''' if merged else '''Reset clear Close release clear GetBuffer clear CreateRenderTargetView flush_queue flush_queue clear
		ResizeBuffers clear GetCompletedValue GetCompletedValue GetCompletedValue GetCompletedValue Reset Close Reset
		GetBuffer CreateRenderTargetView Reset SetGraphicsRootDescriptorTable DrawIndexedInstanced Close ExecuteCommandLists
		Reset Present flush_queue Reset Close CreateShaderResourceView Reset Reset Close ExecuteCommandLists Signal
		GetCompletedValue SetEventOnCompletion WaitForSingleObject flush_queue Signal flush_queue clear clear release
		CloseHandle Reset Reset Reset'''
	if pipeline:
		expected = ' '.join(expected.split()).replace(_draws + ' ', '')
	if _freed in text:
		# the wait moved in front of prove(), the texture's Reset for the library's own window into a function of its own
		expected = ' '.join(expected.split()).replace('ResizeBuffers clear SetEventOnCompletion WaitForSingleObject', 'ResizeBuffers clear WaitForSingleObject SetEventOnCompletion')
		expected = expected.replace('Present flush_queue Reset ', 'Present flush_queue Reset Reset ')
	_census(text, expected)
	resize = 'swapchain->ResizeBuffers(buffer_count, new_width, new_height, dxgiformat, swapchain_flags)'
	signal = 'cmd_queue->Signal(upload_fence.Get(), upload_fence_value + 1)'
	return _edit(text, [
		('UINT factory_flags = 0;', 'UINT factory_flags = DXGI_CREATE_FACTORY_DEBUG;'),
		('hr = CreateDXGIFactory2(0, IID_PPV_ARGS(&dxgi_factory));', '@stop("DXGI debug factory");'),
		('EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter))',
			'EnumWarpAdapter(IID_PPV_ARGS(&adapter))'),
		('cmd_queue.Get(), // command queue for the swapchain', '@binding(*this), // command queue for the swapchain'),
		('std::cerr << msg;\n\treturn true;', 'std::cerr << msg;\n\t@diagnostic(hr, msg);\n\treturn true;'),
		('void c_dx12_backend::create_targets() {', 'void c_dx12_backend::create_targets() {\n\t@building(*this);'),
		('targets_ready = true;', 'targets_ready = true;\n\t@targets(*this);'),
		('void c_dx12_backend::wait_for_gpu() {\n\tflush_queue();', 'void c_dx12_backend::wait_for_gpu() {\n\t@stop("extra drain");'),
		('resize(client_width, client_height);', '@resize_request(*this, client_width, client_height);\n\t\t\tresize(client_width, client_height);'),
		_flush('release', 'back_buffers.clear();'),
		_flush('destroy', 'textures[texture].Reset();', 'texture'),
		_flush('shutdown', 'release_gpu_samples();'),
		('begin_gpu_sample(fr, *stats);', '@stop("unexpected timestamp");'),
		(resize, f'(@before_resize(*this, new_width, new_height), @resized({resize}))'),
		('frame_target = back_buffers[frame_index];', '@select(*this); frame_target = back_buffers[frame_index];'),
		*([] if pipeline else [('cmd->SetGraphicsRootDescriptorTable(1, get_texture_srv(texture));',
			'cmd->SetGraphicsRootDescriptorTable(1, @table(texture, get_texture_srv(texture)));'),
			('cmd->DrawIndexedInstanced(6,', '@draw(cmd.Get(), draw_count);\n\t\tcmd->DrawIndexedInstanced(6,')]),
		('const HRESULT close_hr = cmd->Close();', 'const HRESULT close_hr = @close(@issue::frame, cmd.Get());'),
		('cmd_queue->ExecuteCommandLists(1, cmd_lists);', '@execute(@issue::frame, cmd_queue.Get(), cmd_lists);'),
		('hr = swapchain->Present(sync_interval, present_flags);', 'hr = @present(*this, sync_interval, present_flags);'),
		('++freed_textures;', '@credit(*this, texture); ++freed_textures;'),
		('if (!end_upload())\n\t\t\tthrow', '@staging(*this, upload.Get(), out_resource.Get(), UINT_MAX);\n\t\tif (!end_upload())\n\t\t\tthrow'),
		('if (!end_upload())\n\t\treturn false;', '@staging(*this, upload.Get(), texture.Get(), slot);\n\tif (!end_upload())\n\t\treturn false;'),
		('device->CreateShaderResourceView(texture.Get(), &srv_desc, cpu);',
			'@publish(*this, texture.Get(), slot, cpu);\n\tdevice->CreateShaderResourceView(texture.Get(), &srv_desc, cpu);'),
		('if (failed(upload_allocator->Reset()', '@begin_upload(*this);\n\tif (failed(upload_allocator->Reset()'),
		('if (failed(upload_list->Close(),', 'if (failed(@close(@issue::upload, upload_list.Get()),'),
		('cmd_queue->ExecuteCommandLists(1, lists);', '@execute(@issue::upload, cmd_queue.Get(), lists);'),
		(signal + ', "signal the upload fence"', '@signal(*this, false), "signal the upload fence"'),
		(signal + ', "signal the flush fence"', '@signal(*this, true), "signal the flush fence"'),
		('return wait_for_upload();\n}\n\nbool c_dx12_backend::wait_for_upload()',
			'return @uploaded(*this, wait_for_upload());\n}\n\nbool c_dx12_backend::wait_for_upload()'),
		('!upload_fence || upload_fence->GetCompletedValue() >= upload_fence_value',
			'!upload_fence || @completed(*this) >= upload_fence_value'),
		('upload_fence->SetEventOnCompletion(upload_fence_value, upload_event)', '@registration(*this)'),
		('WaitForSingleObject(upload_event, INFINITE);', '@wake(*this);'),
		('void c_dx12_backend::release_gpu_samples() noexcept {',
			'void c_dx12_backend::release_gpu_samples() noexcept {\n\t@empty_samples(*this);'),
		('textures.clear();\n\tback_buffers.clear();', '@boundary(*this, @site::shutdown);\n\ttextures.clear();\n\tback_buffers.clear();'),
		('CloseHandle(upload_event);', '@close_event(upload_event);'),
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
	_census(slot, 'Close release Reset clear Reset Reset Reset ' + ('' if merged else 'CloseHandle ') + 'clear Reset Reset GetCompletedValue '
		'SetEventOnCompletion WaitForSingleObject Signal')
	copy = read(tests / 'owned_pixels/readback.cpp')
	_census(copy, 'Signal GetCompletedValue GetBuffer GetBuffer Close ExecuteCommandLists')
	parent = read(tests / 'owned_process.h')
	first = parent.index('// a crash can also exit 3;')
	last = parent.index('\n\t}', first)
	if not parent[first:last].endswith('FGUI_CHECK(log.find("[flashgui]") == std::string::npos);'):
		raise ValueError('owned worker result check changed')
	files = {
		'owned_cases.inc': ''.join(f'FGUI_TEST({name}) {{ exercise("{name}", target::{name.split("_")[0]}, '
			f'fault::{name.split("_")[1].replace("register", "registration")}, "{boundary}"); }}\n'
			for name, boundary in CASES.items()),
		'owned_process.h': _edit(parent, [
			("log.erase(std::remove(log.begin(), log.end(), '\\r'), log.end());",
				'for (auto pos = log.find("\\r\\n"); pos != std::string::npos; pos = log.find("\\r\\n", pos + 1)) log.erase(pos, 1);'),
			('std::printf("CreateDesktopW error %lu\\n", error);', ''),
			(parent[first:last], '@worker_result(test, log, exit_code);'),
		]),
		'readback.cpp': _edit(copy, [
			('#include "readback.h"', '#include "owned_probe.h"\n#include "owned_pixels/readback.h"'),
			('#include "../test.h"', '#include "test.h"'),
			('active = this;', 'FGUI_CHECK(hr == S_OK && m_dxgi); active = this;'),
			('std::printf("DX%d %ux%u', 'std::fprintf(@trace(), "DX%d %ux%u'),
			('std::printf("adapter=%ls', 'std::fprintf(@trace(), "adapter=%ls'),
			('FGUI_HR(commands->Close());', '@copy_target(device, chain.Get(), index, buffer.Get());\n\t\t@close(@issue::copy, commands.Get());'),
			('queue->ExecuteCommandLists(1, lists);', '@execute(@issue::copy, queue, lists);'),
			('const auto hr = queue->Signal(fence, 1);', 'const auto hr = @copy_signal(device, queue, fence);'),
			('"DX12 readback completion failed:', '"UNSAFE DX12 readback completion failed:'),
		]),
		# both library TUs that use the private inline frame and destructor definitions
		'flashgui.cpp': read(lib / 'flashgui.cpp'),
		'dx12_backend.cpp': _backend(read(lib / 'dx12_backend.cpp'), merged, pipeline),
		'dx12_backend.h': _edit(read(lib / 'dx12_backend.h'), [
			('#include "backend.h"', '#include "owned_probe.h"\n#include "backend.h"'),
			('private:\n\t\tc_window& m_window;', 'const auto& samples() const { return m_gpu_samples; }\n'
				'\t\tbool sampling() const { return m_recording_sample != nullptr; }\n\tprivate:\n\t\tc_window& m_window;'),
			('shutdown();\n\t\t}', '@destructor(*this, false);\n\t\t\tshutdown();\n\t\t\t@destructor(*this, true);\n\t\t}'),
		], merged),
		'dx12_frame_resource.h': _edit(slot, [
			('void release() {', 'void release() { @release_slot(*this);'),
			('CloseHandle(fence_event);', '@close_event(fence_event);'),
			('HRESULT reset(ID3D12PipelineState* pso, bool& allocator_reset) {',
				'HRESULT reset(ID3D12PipelineState* pso, bool& allocator_reset) { @reset(*this, pso);'),
			('fence->SetEventOnCompletion(fence_value, fence_event)', '(@stop("frame register"), E_FAIL)'),
			('WaitForSingleObject(fence_event, INFINITE);', '@stop("frame wait");'),
			('command_queue->Signal(fence.Get(), fence_value + 1)', '@frame_signal(*this, command_queue)'),
		], merged),
	}
	if pipeline:
		replay = read(lib / 'dx12_pipeline.h')
		_census(replay, _draws)
		args = 'indexed ? draw.index_count : 6, draw_count, draw.first_index' if 'struct s_dx12_draw_upload {' in replay else '6, draw_count, 0'
		call = f'\n\t\t\tlist->DrawIndexedInstanced({args}, 0, draw.first_instance);\n'
		files['dx12_pipeline.h'] = _edit(replay, [
			('#pragma once', '#pragma once\n#include "owned_probe.h"'),
			('list->SetGraphicsRootDescriptorTable(1, srv);', 'list->SetGraphicsRootDescriptorTable(1, @table(texture, srv));'),
			(call, '\n\t\t\t@draw(list, draw_count);' + call),
		])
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
