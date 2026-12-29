"""Private external DX12 controls. The launcher verifies the source and its matching archive."""


CASES = {'frame_healthy': 'none', 'frame_signal': 'reacquire', 'slot_healthy': 'none', 'slot_register': 'none'}
for fault in ('wait', 'early', 'removed'):
	CASES['slot_' + fault] = 'reset'
for target, boundary in [('upload', 'publish_srv'), ('explicit', 'wait_return'), ('recreate', 'create_targets')]:
	CASES[target + '_healthy'] = 'none'
	for fault in ('signal', 'register', 'wait', 'early', 'removed'):
		CASES[target + '_' + fault] = 'upload_unwind' if target == 'upload' and fault in ('signal', 'register') else boundary


_release = 'flush_queue();\n\tback_buffers.clear();'
_signal = 'cmd_queue->Signal(upload_fence.Get(), upload_fence_value + 1), "signal the {} fence"'
# old anchor: what replaces it since slice 1a. prove() and the latch are for the library's own window only
_merged = {
	'shutdown();\n\t\t}': [('shutdown();\n\t\t\t// the device goes', 'shutdown();\n\t\t\t@destruct(*this);\n\t\t\t// the device goes')],
	'fence->SetEventOnCompletion(fence_value, fence_event)': [
		('fence->SetEventOnCompletion(fence_value, fence_event.m_handle)', '@registration(fence.Get(), fence_value, fence_event)')],
	'WaitForSingleObject(fence_event, INFINITE)': [('WaitForSingleObject(fence_event.m_handle, INFINITE)', '@wake(fence_event)')],
	'command_queue->Signal(fence.Get(), fence_value + 1)': [
		('command_queue->Signal(fence.Get(), value)', '@signal(@issue::frame, command_queue, fence.Get(), value - 1)')],
	'CloseHandle(fence_event)': [('fence_event.close();', 'if (fence_event) { @close_event(fence_event); fence_event = {}; }'),
		('HANDLE m_handle = nullptr;', 'HANDLE m_handle = nullptr;\n\t\toperator HANDLE() const noexcept { return m_handle; }')],
	'CloseHandle(upload_event)': [('upload_event.close();', 'if (upload_event) { @close_event(upload_event); upload_event = {}; }')],
	'std::cerr << msg;\n\treturn true;': [
		('std::cerr << message;\n\treturn true;', 'std::cerr << message;\n\t@diagnostic(hr, what, std::cerr.good());\n\treturn true;')],
	_release: [('if (!flush_queue() && m_contained)\n\t\treturn;\n\tback_buffers.clear();',
		'@flushed(@caller::release, flush_queue());\n\tback_buffers.clear();')],
	'flush_queue();\n\ttextures[texture].Reset();': [
		('if (!flush_queue() && m_contained)\n\t\treturn;\n\n\tif (m_contained) {', '@stop("destroy_texture");\n\tif (m_contained) {')],
	'if (!end_upload())\n\t\t\tthrow std::runtime_error("Failed to upload the quad geometry");': [('if (!submit_copy(out_resource, upload)) {',
		'@s_upload_guard guard(upload.Get(), out_resource.Get(), UINT_MAX);\n\t\tif (!guard.finish(submit_copy(out_resource, upload))) {')],
	'if (!end_upload())\n\t\treturn false;': [('if (!submit_copy(texture, upload)) {',
		'@s_upload_guard guard(upload.Get(), texture.Get(), slot);\n\tif (!guard.finish(submit_copy(texture, upload))) {')],
	'if (failed(upload_allocator->Reset()': [
		('const HRESULT allocator_hr = upload_allocator->Reset();', '@begin_upload();\n\tconst HRESULT allocator_hr = upload_allocator->Reset();')],
	'if (failed(upload_list->Close(),': [
		('const HRESULT close_hr = upload_list->Close();', 'const HRESULT close_hr = @close(@issue::upload, upload_list.Get());')],
	_signal.format('upload'): [('hr = cmd_queue->Signal(upload_fence.Get(), value);', 'hr = @signal(strcmp(what, "signal the flush fence") ? '
		'@issue::upload : @issue::flush, cmd_queue.Get(), upload_fence.Get(), value - 1);')],
	_signal.format('flush'): [],
	'upload_fence->SetEventOnCompletion(upload_fence_value, upload_event)': [('upload_fence->SetEventOnCompletion(upload_fence_value, upload_event.m_handle)',
		'@registration(upload_fence.Get(), upload_fence_value, upload_event)')],
	'WaitForSingleObject(upload_event, INFINITE)': [('WaitForSingleObject(upload_event.m_handle, INFINITE)', '@wake(upload_event)')],
}


# since slice 1b the library's own window releases a texture in a function of its own
_freed = 'if (!flush_queue() && m_contained)\n\t\treturn;\n\n\tif (m_contained)\n\t\treturn release_texture(texture);'
_budget = {'flush_queue();\n\ttextures[texture].Reset();': [(_freed, '@stop("destroy_texture");\n\tif (m_contained)\n\t\treturn release_texture(texture);')]}


def _edit(text, name, edits, merged=False):
	if merged:
		anchors = _merged | _budget if _freed in text else _merged
		edits = [change for old, new in edits for change in anchors.get(old, [(old, new)])]
	for old, new in edits:
		if text.count(old) != 1:
			raise ValueError(f'{name}: expected one {old!r}')
		text = text.replace(old, new.replace('@', '::fgui::tests::completion_probe::'))
	return text


def _issue(queue, lists, kind):
	call = f'{queue}->ExecuteCommandLists(1, {lists});'
	return call, f'@execute(@issue::{kind}, {queue}.Get(), {lists});'


def _upload(owner, slot, indent):
	line = 'if (!end_upload())'
	tail = '\n' + indent + '\t' + ('return false;' if slot == 'slot' else 'throw std::runtime_error("Failed to upload the quad geometry");')
	return line + tail, (f'@s_upload_guard guard(upload.Get(), {owner}.Get(), {slot});\n{indent}'
		'if (!guard.finish(end_upload()))' + tail)


def instrument(source, work):
	# flashgui.cpp is the other TU that includes the backend and inline slot methods.
	lib = source / 'flashgui'
	fixture = source / 'tests'
	edits = {
		'flashgui.cpp': [],
		'dx12_backend.h': [
			('#include "backend.h"', '#include "probe.h"\n#include "backend.h"'),
			('private:\n\t\tc_window& m_window;', 'const auto& sample_at(size_t i) const { return m_gpu_samples[i]; }\n\tprivate:\n\t\tc_window& m_window;'),
			('shutdown();\n\t\t}', 'shutdown();\n\t\t\t@destruct(*this);\n\t\t}'),
		],
		'dx12_frame_resource.h': [
			('retired_heaps.clear();\n\t\t\tupload_cursor', '@reset(*this);\n\t\t\tretired_heaps.clear();\n\t\t\tupload_cursor'),
			('fence->GetCompletedValue()', '@read(fence.Get(), fence_value, fence_event)'),
			('fence->SetEventOnCompletion(fence_value, fence_event)', '@registration(fence.Get(), fence_value, fence_event)'),
			('WaitForSingleObject(fence_event, INFINITE)', '@wake(fence_event)'),
			('command_queue->Signal(fence.Get(), fence_value + 1)', '@signal(@issue::frame, command_queue, fence.Get(), fence_value)'),
			('CloseHandle(fence_event)', '@close_event(fence_event)'),
		],
		'dx12_backend.cpp': [
			('std::cerr << msg;\n\treturn true;', 'std::cerr << msg;\n\t@diagnostic(hr, what, std::cerr.good());\n\treturn true;'),
			('void c_dx12_backend::create_targets() {', 'void c_dx12_backend::create_targets() {\n\t@targets(*this);'),
			('flush_queue();\n}', '@flushed(@caller::wait, flush_queue());\n}'),
			('flush_queue();\n\tback_buffers.clear();', '@flushed(@caller::release, flush_queue());\n\tback_buffers.clear();'),
			('flush_queue();\n\trelease_gpu_samples();', '@flushed(@caller::shutdown, flush_queue());\n\trelease_gpu_samples();'),
			('flush_queue();\n\ttextures[texture].Reset();', '@stop("destroy_texture");\n\ttextures[texture].Reset();'),
			('CloseHandle(upload_event)', '@close_event(upload_event)'),
			('HRESULT hr = swapchain->ResizeBuffers(', '@stop("owned resize");\n\t\tHRESULT hr = swapchain->ResizeBuffers('),
			('hr = swapchain->Present(', '@stop("owned present");\n\t\t\thr = swapchain->Present('),
			('if (frame_failed(swapchain->GetBuffer(frame_index,', '@acquire();\n\t\tif (frame_failed(swapchain->GetBuffer(frame_index,'),
			('frame_target = back_buffers[frame_index];', '@stop("owned target");'),
			('fr.wait_for_gpu(stats ? &stats->m_gpu_wait_ns : nullptr)', '@waited(fr, fr.wait_for_gpu(stats ? &stats->m_gpu_wait_ns : nullptr))'),
			('cmd->DrawIndexedInstanced(6,', '@draw(cmd.Get(), texture, draw_count);\n\t\tcmd->DrawIndexedInstanced(6,'),
			('const HRESULT close_hr = cmd->Close();', 'const HRESULT close_hr = @close(@issue::frame, cmd.Get());'),
			_issue('cmd_queue', 'cmd_lists', 'frame'),
			_upload('out_resource', 'UINT_MAX', '\t\t'),
			_upload('texture', 'slot', '\t'),
			('if (failed(upload_allocator->Reset()', '@begin_upload();\n\tif (failed(upload_allocator->Reset()'),
			('if (failed(upload_list->Close(),', 'if (failed(@close(@issue::upload, upload_list.Get()),'),
			_issue('cmd_queue', 'lists', 'upload'),
			*[(f'cmd_queue->Signal(upload_fence.Get(), upload_fence_value + 1), "signal the {kind} fence"',
				f'@signal(@issue::{kind}, cmd_queue.Get(), upload_fence.Get(), upload_fence_value), "signal the {kind} fence"')
				for kind in ('upload', 'flush')],
			('!upload_fence || upload_fence->GetCompletedValue() >= upload_fence_value',
				'!upload_fence || @read(upload_fence.Get(), upload_fence_value, upload_event) >= upload_fence_value'),
			('upload_fence->SetEventOnCompletion(upload_fence_value, upload_event)', '@registration(upload_fence.Get(), upload_fence_value, upload_event)'),
			('WaitForSingleObject(upload_event, INFINITE)', '@wake(upload_event)'),
		],
		'gpu_fixture.h': [('private:', 'public:')],
		'gpu_fixture.cpp': [
			('#include "gpu_fixture.h"', '#include "gpu_fixture.h"\n#include "probe.h"'),
			('m_layer = layer;', 'm_layer = layer;\n\t\tif (!m_layer || !m_debug) FGUI_SKIP("DX12 and DXGI debug layers required");'),
			('FGUI_HR(commands->Close());', '@close(@issue::host, commands.Get());'),
			_issue('m_queue', 'lists', 'host'),
			('const auto hr = m_queue->Signal(m_fence.Get(), ++m_value);', 'const auto hr = @host_signal(operation, ++m_value);'),
			('FAIL DX12 host completion', 'UNSAFE DX12 host completion'),
			('FGUI_HR(m_swapchain->ResizeBuffers(count, width, height, format, 0));', '@resize(count, width, height, format);'),
			('FGUI_CHECK(m_swapchain->Present(0, 0) == S_OK);', '@stop("host present");'),
		],
	}
	merged = (lib / 'dx12_custody.h').is_file()
	if merged:
		# both include the slot, so they have to be compiled with the same private copy
		edits |= {'dx12_custody.h': [('#pragma once', '#pragma once\n#include "probe.h"')], 'dx12_custody.cpp': []}
		if (lib / 'dx12_hosted_inventory.h').is_file(): # the unit includes it, and from its own folder it would find the original custody
			edits['dx12_hosted_inventory.h'] = []
	if (lib / 'dx12_pipeline.h').is_file():
		# since hosted slice D the draw loop is there
		draw = next(change for change in edits['dx12_backend.cpp'] if change[0].startswith('cmd->DrawIndexedInstanced('))
		edits['dx12_backend.cpp'].remove(draw)
		edits['dx12_pipeline.h'] = [('#pragma once', '#pragma once\n#include "probe.h"')]
	units = []
	for name, changes in edits.items():
		folder = fixture if name.startswith('gpu_fixture') else lib
		text = (folder / name).read_text(encoding='utf-8-sig')
		if name == 'dx12_pipeline.h':
			if text.count('DrawIndexedInstanced') != 1:
				raise ValueError('expected one pipeline draw')
			args = 'indexed ? draw.index_count : 6, draw_count, draw.first_index' if 'struct s_dx12_draw_upload {' in text else '6, draw_count, 0'
			call = f'\n\t\t\tlist->DrawIndexedInstanced({args}, 0, draw.first_instance);\n'
			changes.append((call, '\n\t\t\t@draw(list, texture, draw_count);' + call))
		text = _edit(text, name, changes, merged)
		with (work / name).open('x', encoding='utf-8', newline='\n') as output:
			output.write(text)
		if name.endswith('.cpp'):
			units.append(work / name)
	return units
