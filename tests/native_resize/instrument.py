"""Private DX12 construction faults in the external mode. The launcher pins the full tree and matching archive."""

import hashlib
import re


_growth = ['healthy_growth', 'rtv_heap', 'vector_growth', 'slot_allocator', 'slot_list',
	'slot_close', 'slot_fence', 'slot_heap', 'slot_map', 'slot_event']
_format = ['healthy_format', 'vs_blob', 'ps_blob', 'root_serialize', 'root_create', 'input_layout', 'input_layout_copy', 'graphics_pso']
CASES = _growth + _format + ['healthy_combined', 'combined_graphics_pso', 'healthy_regrow',
	'regrow_slot_list', 'regrow_slot_allocator', 'shutdown_slot_event', 'shutdown_graphics_pso']
FORMAT_CASES = set(_format) | {'shutdown_graphics_pso'}


def expected(case):
	"""What create_targets leaves behind by its own code: whether the old set is mixed with the new one, and what a retry does."""
	site = case.removeprefix('shutdown_').removeprefix('regrow_').removeprefix('combined_')
	if case.startswith('healthy_'):
		return '0', 'verified'
	# count, heap, slots and format are replaced in place, so every failure leaves a mixture
	if case.startswith('shutdown_'):
		return '1', 'shutdown'
	# a slot counts as complete once it has an allocator, and the format is stored before its pipeline exists
	return '1', 'verified' if site in ('rtv_heap', 'vector_growth', 'slot_allocator') else 'false_ready'


_pins = {
	'flashgui.cpp': '25623d71bcbb7cc64457c581a290dd689c629000e020c7fc9116824f7e2d6fbc',
	'dx12_backend.cpp': 'e04a8561f1f1081dee3df978663e7650c4d2773db2f4a9ccf6fb71910fe85f78',
	'dx12_backend.h': '8636d4b9c1574591891494e7ef1a19b6e9d08646efc769eea92d59e82c50cf46',
	'dx12_frame_resource.h': 'b962cf214104e2e558f31c20ae5c9cc9feff8ff61ef58400a414df9d7bee6194',
	'dx12_shader_loader.h': 'b20999354e572469bc7fce2b8ec433db76274b5fbf2a8ff5254d3d7ed89d246c',
	'dx12_root_sig_builder.h': 'd601068de50124d92a95999e925c85f3230b4116956e6ae1c89ef4cb8c7e5ed6',
	'dx12_pso_builder.h': '436ce0fc7ca33012944ef4a6901d001bc94d06518e75f54984b37a2c7f576d0f',
	'gpu_fixture.cpp': '2048b1ada865056947baa98a1acf69040195283abe3398be7b0d3303dea07187',
	'gpu_fixture.h': 'e62819914b5290c6511b5b1a89a80b2dbefd537809ce0569806c2e61b6adf122',
}

_calls = {
	'dx12_backend.cpp': '''CreateDescriptorHeap CreateDescriptorHeap CreateCommandAllocator CreateCommandList
		Close CreateFence CreateEvent GetBuffer CreateRenderTargetView CreateCommittedResource CreateCommittedResource
		Map ResizeBuffers CreateQueryHeap CreateCommittedResource Map EndQuery Close GetBuffer CreateRenderTargetView
		DrawIndexedInstanced EndQuery ResolveQueryData Close ExecuteCommandLists Present CreateCommittedResource
		CreateCommittedResource Close Reset Reset Close ExecuteCommandLists Signal SetEventOnCompletion WaitForSingleObject
		Signal CloseHandle''',
	'dx12_frame_resource.h': '''CreateCommandAllocator CreateCommandList Close CreateFence CreateEvent CreateCommittedResource
		Map CloseHandle Reset Reset SetEventOnCompletion WaitForSingleObject Signal''',
	'dx12_shader_loader.h': 'D3DCreateBlob D3DCreateBlob',
	'dx12_root_sig_builder.h': 'D3D12SerializeRootSignature CreateRootSignature',
	'dx12_pso_builder.h': 'CreateGraphicsPipelineState',
	'gpu_fixture.cpp': '''CreateFence CreateDescriptorHeap GetBuffer GetBuffer CreateRenderTargetView Present GetBuffer Map
		GetBuffer CreateCommittedResource Map CreateCommandAllocator CreateCommandList CreateRenderTargetView Close
		ExecuteCommandLists Signal GetBuffer ResizeBuffers ResizeBuffers''',
}

_probe = '::fgui::tests::resize_probe::'

# since slice 1a. prove() and the latch behind the additional calls are for the library's own window only
_merged_calls = _calls | {
	'dx12_backend.cpp': '''CreateDescriptorHeap CreateDescriptorHeap CreateCommandAllocator CreateCommandList
		Close CreateFence CreateEvent GetBuffer CreateRenderTargetView CreateCommittedResource CreateCommittedResource
		Map ResizeBuffers SetEventOnCompletion WaitForSingleObject CreateQueryHeap CreateCommittedResource Map EndQuery Close
		GetBuffer CreateRenderTargetView DrawIndexedInstanced EndQuery ResolveQueryData Close ExecuteCommandLists Present
		CreateCommittedResource CreateCommittedResource Close Reset Reset Close ExecuteCommandLists Signal SetEventOnCompletion
		WaitForSingleObject''',
	'dx12_frame_resource.h': '''CreateCommandAllocator CreateCommandList Close CreateFence CreateEvent CreateCommittedResource
		Map Reset Reset SetEventOnCompletion WaitForSingleObject Signal''',
}
# since hosted slice D the draw loop and the pipeline description are in dx12_pipeline.*
_pipeline_calls = _merged_calls | {
	'dx12_backend.cpp': _merged_calls['dx12_backend.cpp'].replace('DrawIndexedInstanced ', ''),
	# the instance heap became the base of the slot
	'dx12_frame_resource.h': '''CreateCommittedResource Map CreateCommandAllocator CreateCommandList Close CreateFence CreateEvent
		Reset Reset SetEventOnCompletion WaitForSingleObject Signal''',
	'dx12_pipeline.h': 'DrawIndexedInstanced',
}
# since slice 1b one function waits for the library's own window, and it stands before prove()
_budget_calls = _pipeline_calls | {
	'dx12_backend.cpp': _pipeline_calls['dx12_backend.cpp'].replace('ResizeBuffers SetEventOnCompletion WaitForSingleObject', 'ResizeBuffers WaitForSingleObject SetEventOnCompletion'),
}
_replay = '''IASetPrimitiveTopology IASetIndexBuffer IASetVertexBuffers SetGraphicsRootDescriptorTable RSSetScissorRects
	DrawIndexedInstanced'''.split()
_flush_signal = 'cmd_queue->Signal(upload_fence.Get(), upload_fence_value + 1), "signal the {} fence"))\n\t\treturn false;\n\n\t++upload_fence_value;\n\treturn wait_for_upload();'
_start_slot = 'fr.initialize(device, D3D12_COMMAND_LIST_TYPE_DIRECT, initial_upload_size);'
# old anchor: what replaces it in the merged source
_merged = {
	'if (!fr.command_allocator)\n\t\t\t' + _start_slot: [(_start_slot, '@starting_slot(size_t(&fr - frame_resources.data()));\n\t\t\t' + _start_slot)],
	'CloseHandle(fence_event)': [('fence_event.close();', 'if (fence_event) { @close_event(fence_event, false); fence_event = {}; }'),
		('HANDLE m_handle = nullptr;', 'HANDLE m_handle = nullptr;\n\t\toperator HANDLE() const noexcept { return m_handle; }')],
	'CloseHandle(upload_event)': [('upload_event.close();', 'if (upload_event) { @close_event(upload_event, true); upload_event = {}; }')],
	'upload_fence->SetEventOnCompletion(upload_fence_value, upload_event)': [
		('upload_fence->SetEventOnCompletion(upload_fence_value, upload_event.m_handle)',
			'@checked("upload SetEventOnCompletion", upload_fence->SetEventOnCompletion(upload_fence_value, upload_event.m_handle))')],
	'WaitForSingleObject(upload_event, INFINITE);': [
		('WaitForSingleObject(upload_event.m_handle, INFINITE);', '@wait(upload_event, "upload WaitForSingleObject");')],
	'flush_queue();\n\tback_buffers.clear();': [
		('if (!flush_queue() && m_contained)\n\t\treturn;\n\tback_buffers.clear();', '@flushed(*this, flush_queue(), "release");\n\tback_buffers.clear();')],
	_flush_signal.format('upload'): [
		('hr = cmd_queue->Signal(upload_fence.Get(), value);', 'hr = @marker(*this, !strcmp(what, "signal the flush fence"));'),
		('signal_upload("signal the upload fence") && wait_for_upload();',
			'signal_upload("signal the upload fence") && @completed(*this, wait_for_upload(), false);')],
	_flush_signal.format('flush'): [
		('signal_upload("signal the flush fence") && wait_for_upload();',
			'signal_upload("signal the flush fence") && @completed(*this, wait_for_upload(), true);')],
	'fence->SetEventOnCompletion(fence_value, fence_event)': [('fence->SetEventOnCompletion(fence_value, fence_event.m_handle)',
		'@checked("frame SetEventOnCompletion", fence->SetEventOnCompletion(fence_value, fence_event.m_handle))')],
	'WaitForSingleObject(fence_event, INFINITE);': [
		('WaitForSingleObject(fence_event.m_handle, INFINITE);', '@wait(fence_event, "frame WaitForSingleObject");')],
	'command_queue->Signal(fence.Get(), fence_value + 1)': [('command_queue->Signal(fence.Get(), value)', '@signal(*this, command_queue)')],
}


def _is_merged(source):
	return (source / 'flashgui/dx12_custody.h').is_file()


def _load(source):
	texts = {}
	merged = _is_merged(source)
	pipeline = [name for name in ('dx12_pipeline.h', 'dx12_pipeline.cpp') if (source / 'flashgui' / name).is_file()]
	budget = 'class c_wait_budget' in (source / 'flashgui/backend.h').read_text(encoding='utf-8-sig')
	counts = _budget_calls if budget else _pipeline_calls if pipeline else _merged_calls if merged else _calls
	methods = sorted({word for words in _calls.values() for word in words.split()} | {'Present1'})
	pattern = re.compile(r'(?<![\w.])(' + '|'.join(methods) + r')\s*\(')
	for name in [*_pins, *pipeline]:
		folder = 'tests' if name.startswith('gpu_fixture') else 'flashgui'
		data = (source / folder / name).read_bytes()
		# the launcher checked the manifest, which covers the merged files
		if not merged and hashlib.sha256(data).hexdigest() != _pins[name]:
			raise SystemExit(f'{name}: review changed native resize input before instrumenting')
		text = data.decode('utf-8-sig').replace('\r\n', '\n')
		calls = pattern.findall(re.sub(r'//[^\n]*|"[^"\n]*"', '', text))
		if calls != counts.get(name, '').split():
			raise SystemExit(f'{name}: native call census changed: {calls}')
		texts[name] = text
	if merged:
		# both include the slot, so they have to be compiled with the same private copy
		for name in ('dx12_custody.h', 'dx12_custody.cpp'):
			texts[name] = (source / 'flashgui' / name).read_text(encoding='utf-8-sig')
		if (source / 'flashgui/dx12_hosted_inventory.h').is_file(): # the unit includes it, and from its own folder it would find the original custody
			texts['dx12_hosted_inventory.h'] = (source / 'flashgui/dx12_hosted_inventory.h').read_text(encoding='utf-8-sig')
		for name in ('dx12_custody.h', *pipeline[:1]):
			_edit(texts, name, [('#pragma once', '#pragma once\n#include "probe.h"')])
	return texts


def _edit(texts, name, edits):
	if 'dx12_custody.h' in texts:
		edits = [change for old, new in edits for change in _merged.get(old, [(old, new)])]
	for old, new in edits:
		if texts[name].count(old) != 1:
			raise SystemExit(f'{name}: expected one {old!r}')
		texts[name] = texts[name].replace(old, new.replace('@', _probe))


def _create(site, output, call):
	return call, f'@construct("{site}", {output}, [&] {{ return {call}; }})'


def _allocation(site, line):
	return line, f'if (@inject("{site}")) throw std::bad_alloc{{}};\n\t{line}'


def _construction(texts):
	_edit(texts, 'dx12_backend.cpp', [
		('void c_dx12_backend::create_targets() {', 'void c_dx12_backend::create_targets() {\n\t@targets(*this);'),
		('frame_resources[i].release();', '(@shrinking(*this, i), frame_resources[i].release());'),
		('// frames are skipped until the next successful resize', '@construction_failed();'),
		_create('rtv_heap', 'rtv_heap', 'device->CreateDescriptorHeap(&rtv_heap_desc, IID_PPV_ARGS(&rtv_heap))'),
		_allocation('vector_growth', 'frame_resources.resize(buffer_count);'),
		('if (!fr.command_allocator)\n\t\t\tfr.initialize(device, D3D12_COMMAND_LIST_TYPE_DIRECT, initial_upload_size);',
			'if (!fr.command_allocator) {\n\t\t\t@starting_slot(size_t(&fr - frame_resources.data()));\n'
			'\t\t\tfr.initialize(device, D3D12_COMMAND_LIST_TYPE_DIRECT, initial_upload_size);\n\t\t}'),
	])
	_edit(texts, 'dx12_pipeline.cpp' if 'dx12_pipeline.cpp' in texts else 'dx12_backend.cpp', [
		_allocation('input_layout', 'std::vector<D3D12_INPUT_ELEMENT_DESC> input_layout = {')])
	_edit(texts, 'dx12_frame_resource.h', [
		_create('slot_allocator', 'command_allocator', 'device->CreateCommandAllocator(type, IID_PPV_ARGS(&command_allocator))'),
		_create('slot_list', 'command_list', 'device->CreateCommandList(0, type, command_allocator.Get(), nullptr, IID_PPV_ARGS(&command_list))'),
		('command_list->Close()', '@initial_close(command_list.Get())'),
		_create('slot_fence', 'fence', 'device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))'),
		_create('slot_heap', 'heap', 'device->CreateCommittedResource(&heap_props, D3D12_HEAP_FLAG_NONE, &desc,\n'
			'\t\t\t\tD3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&heap))'),
		('hr = heap->Map(0, nullptr, reinterpret_cast<void**>(&ptr));',
			'hr = @inject("slot_map") ? E_FAIL : @checked("slot_map", heap->Map(0, nullptr, reinterpret_cast<void**>(&ptr)));\n'
			'\t\t\tif (SUCCEEDED(hr)) @mapped(heap.Get(), ptr, size);'),
		('CreateEvent(nullptr, FALSE, FALSE, nullptr)', '@new_event(false)'),
		('CloseHandle(fence_event)', '@close_event(fence_event, false)'),
	])
	_edit(texts, 'dx12_shader_loader.h', [
		_create(f'{stage}_blob', f'm_{stage}_blob', f'D3DCreateBlob(g_quad_{stage}_length, &m_{stage}_blob)')
		for stage in ('vs', 'ps')])
	_edit(texts, 'dx12_root_sig_builder.h', [
		_create('root_serialize', 'sig', 'D3D12SerializeRootSignature(\n\t\t\t\t&desc,\n\t\t\t\tD3D_ROOT_SIGNATURE_VERSION_1,\n'
			'\t\t\t\t&sig,\n\t\t\t\t&error\n\t\t\t)'),
		_create('root_create', 'root_signature', 'm_device->CreateRootSignature(\n\t\t\t\t0,\n\t\t\t\tsig->GetBufferPointer(),\n'
			'\t\t\t\tsig->GetBufferSize(),\n\t\t\t\tIID_PPV_ARGS(&root_signature)\n\t\t\t)'),
	])
	_edit(texts, 'dx12_pso_builder.h', [
		_allocation('input_layout_copy', 'm_input_elements = input_elements;'),
		('ComPtr<ID3D12PipelineState> pipeline_state;', 'ComPtr<ID3D12PipelineState> pipeline_state;\n\t\t\t@building(pso_desc);'),
		_create('graphics_pso', 'pipeline_state', 'm_device->CreateGraphicsPipelineState(&pso_desc, IID_PPV_ARGS(&pipeline_state))'),
		('return pipeline_state;', '@built(pipeline_state.Get(), pso_desc);\n\t\t\treturn pipeline_state;'),
	])


def _guards(texts):
	name = 'dx12_backend.cpp'
	start, end = 'void c_dx12_backend::begin_frame()', 'void c_dx12_backend::post_present()'
	if any(texts[name].count(token) != 1 for token in (start, end)):
		raise SystemExit('cannot isolate frame command list')
	first, last = texts[name].index(start), texts[name].index(end)
	frames = texts[name][first:last]
	methods = '''SetDescriptorHeaps SetGraphicsRootSignature SetGraphicsRoot32BitConstants RSSetViewports
		RSSetScissorRects ResourceBarrier OMSetRenderTargets ClearRenderTargetView'''.split()
	if 'dx12_pipeline.h' in texts:
		replay = texts['dx12_pipeline.h']
		if re.findall(r'list->(\w+)\(', replay) != _replay:
			raise SystemExit('replayed command list census changed')
		texts['dx12_pipeline.h'] = re.sub(r'list->(\w+)\(', _probe + r'command(list, "\1")->\1(', replay)
	else:
		methods += _replay
	methods += 'ResourceBarrier EndQuery ResolveQueryData Close'.split()
	if re.findall(r'cmd->(\w+)\(', frames) != methods:
		raise SystemExit('frame command list census changed')
	frames = re.sub(r'cmd->(\w+)\(', _probe + r'command(cmd.Get(), "\1")->\1(', frames)
	texts[name] = texts[name][:first] + frames + texts[name][last:]
	target = 'swapchain->GetBuffer(frame_index, IID_PPV_ARGS(&frame_target))'
	signal = 'cmd_queue->Signal(upload_fence.Get(), upload_fence_value + 1)'
	registration = 'upload_fence->SetEventOnCompletion(upload_fence_value, upload_event)'
	_edit(texts, name, [
		(target, f'(@frame("GetBuffer"), @checked("GetBuffer", {target}))'),
		('device->CreateRenderTargetView(frame_target.Get()', '@frame("CreateRenderTargetView"); device->CreateRenderTargetView(frame_target.Get()'),
		('HRESULT hr = swapchain->GetBuffer(i,', '@stop("owned GetBuffer"); HRESULT hr = swapchain->GetBuffer(i,'),
		('HRESULT hr = swapchain->ResizeBuffers(', '@stop("renderer ResizeBuffers"); HRESULT hr = swapchain->ResizeBuffers('),
		('frame_target = back_buffers[frame_index];', '@stop("owned target"); frame_target = back_buffers[frame_index];'),
		('begin_gpu_sample(fr, *stats);', '@frame("begin_gpu_sample"); begin_gpu_sample(fr, *stats);'),
		('resolve_gpu_sample(stats, sample.m_frame_id,', '@resolving(*this, previous), resolve_gpu_sample(stats, sample.m_frame_id,'),
		('fr.command_list->EndQuery(', '@command(fr.command_list.Get(), "timestamp start")->EndQuery('),
		('saved->command_list->Close()', '@command(saved->command_list.Get(), "abandon Close")->Close()'),
		('cmd_queue->ExecuteCommandLists(1, cmd_lists);', '@execute(*this, cmd_lists[0], false); cmd_queue->ExecuteCommandLists(1, cmd_lists);'),
		('hr = swapchain->Present(', '@stop("renderer Present"); hr = swapchain->Present('),
		('CreateEvent(nullptr, FALSE, FALSE, nullptr)', '@new_event(true)'),
		('CloseHandle(upload_event)', '@close_event(upload_event, true)'),
		('ID3D12GraphicsCommandList* c_dx12_backend::begin_upload() {',
			'ID3D12GraphicsCommandList* c_dx12_backend::begin_upload() { @before_upload(*this);'),
		('cmd_queue->ExecuteCommandLists(1, lists);', '@execute(*this, lists[0], true); cmd_queue->ExecuteCommandLists(1, lists);'),
		(registration, f'@checked("upload SetEventOnCompletion", {registration})'),
		('WaitForSingleObject(upload_event, INFINITE);', '@wait(upload_event, "upload WaitForSingleObject");'),
		('flush_queue();\n\tback_buffers.clear();', '@flushed(*this, flush_queue(), "release");\n\tback_buffers.clear();'),
		('flush_queue();\n\trelease_gpu_samples();', '@flushed(*this, flush_queue(), "shutdown");\n\trelease_gpu_samples(); @samples_released(*this);'),
	])
	for kind, flush in [('upload', 'false'), ('flush', 'true')]:
		body = f'{signal}, "signal the {kind} fence"))\n\t\treturn false;\n\n\t++upload_fence_value;\n\treturn wait_for_upload();'
		_edit(texts, name, [(body, body.replace(signal, f'@marker(*this, {flush})').replace('wait_for_upload();',
			f'@completed(*this, wait_for_upload(), {flush});'))])
	registration = 'fence->SetEventOnCompletion(fence_value, fence_event)'
	_edit(texts, 'dx12_frame_resource.h', [
		('HRESULT wait_for_gpu(uint64_t* wait_ns = nullptr) const {',
			'HRESULT wait_for_gpu(uint64_t* wait_ns = nullptr) const { @slot(*this, false);'),
		('HRESULT reset(ID3D12PipelineState* pso, bool& allocator_reset) {',
			'HRESULT reset(ID3D12PipelineState* pso, bool& allocator_reset) { @slot(*this, true, pso);'),
		(registration, f'@checked("frame SetEventOnCompletion", {registration})'),
		('WaitForSingleObject(fence_event, INFINITE);', '@wait(fence_event, "frame WaitForSingleObject");'),
		('command_queue->Signal(fence.Get(), fence_value + 1)', '@signal(*this, command_queue)'),
	])


def instrument(source, work):
	texts = _load(source)
	_edit(texts, 'dx12_backend.h', [
		('#include "backend.h"', '#include "probe.h"\n#include "backend.h"'),
		('private:\n\t\tc_window& m_window;', 'bool has_sample() const { return m_recording_sample != nullptr; }\n'
			'\t\tconst auto& sample_at(size_t i) const { return m_gpu_samples[i]; }\n\tprivate:\n\t\tc_window& m_window;'),
	])
	_construction(texts)
	_guards(texts)
	_edit(texts, 'gpu_fixture.h', [('private:', 'public:')])
	_edit(texts, 'gpu_fixture.cpp', [
		('#include "gpu_fixture.h"', '#include "gpu_fixture.h"\n#include "probe.h"'),
		('FAIL DX12 host completion', 'UNSAFE DX12 host completion'),
		# the frozen fixture was written for the user's desktop. on the private one every Present says occluded
		('FGUI_CHECK(m_swapchain->Present(0, 0) == S_OK);',
			'{ const auto shown = m_swapchain->Present(0, 0); FGUI_CHECK(shown == S_OK || shown == DXGI_STATUS_OCCLUDED); }'),
		('const auto hr = m_queue->Signal(m_fence.Get(), ++m_value);',
			'const auto hr = @checked(operation, m_queue->Signal(m_fence.Get(), ++m_value));'),
		('FGUI_HR(m_dx12->GetDeviceRemovedReason());\n\t\tFGUI_CHECK(m_fence->GetCompletedValue() != UINT64_MAX);',
			'@host_completed(operation, m_dx12.Get(), m_fence.Get(), m_value);'),
	])
	for name, text in texts.items():
		with (work / name).open('x', encoding='utf-8', newline='\n') as output:
			output.write(text)
	return [work / name for name in texts if name.endswith('.cpp')]
