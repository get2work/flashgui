"""Private call-site substitutions. Keep the census of each frozen source separate."""

import re


census = {
	'dx12_backend.cpp': {
		'upload_allocator': 4, 'upload_list': 7, 'begin_upload': 3, 'end_upload': 3, 'cmd': 30,
		'UpdateSubresources': 1, 'CopyBufferRegion': 1, 'ResourceBarrier': 4, 'Close': 5,
		'ExecuteCommandLists': 2, 'Signal': 2, 'wait_for_upload': 3, 'SetEventOnCompletion': 1,
		'WaitForSingleObject': 1, 'CreateShaderResourceView': 1, 'Present': 1,
	},
	'dx12_frame_resource.h': {'Close': 1, 'Signal': 1, 'WaitForSingleObject': 1},
	'gpu_fixture.cpp': {'Close': 1, 'ExecuteCommandLists': 1, 'Signal': 1, 'Present': 1},
}


candidate_census = {
	**census,
	'dx12_backend.cpp': {
		**census['dx12_backend.cpp'], 'CreateCommittedResource': 5, 'CreateCommandAllocator': 1,
		'CreateCommandList': 1, 'OutputDebugStringA': 20, 'm_upload_failure': 5, 'm_upload_hr': 1,
		'quarantine_upload': 5, 'upload_texture': 4,
	},
	'fonts.cpp': {'create_texture': 1, 'rollback': 3},
}


# since slice 1a one function signals for uploads and flushes. prove() waits too, but only for the library's own window
merged_census = {
	**candidate_census,
	'dx12_backend.cpp': {
		**candidate_census['dx12_backend.cpp'], 'end_upload': 2, 'submit_copy': 3, 'signal_upload': 3, 'Signal': 1,
		'SetEventOnCompletion': 2, 'WaitForSingleObject': 2, 'OutputDebugStringA': 21,
	},
	'dx12_frame_resource.h': {'Close': 1, 'Signal': 2, 'WaitForSingleObject': 1},
}

# since hosted slice D the draw loop is in dx12_pipeline.h, which uses the list for nothing else
pipeline_census = {
	**merged_census,
	'dx12_backend.cpp': {**merged_census['dx12_backend.cpp'], 'cmd': 23},
	'dx12_pipeline.h': {'list': 8, 'SetGraphicsRootDescriptorTable': 1, 'DrawIndexedInstanced': 1, 'ResourceBarrier': 0, 'Close': 0, 'Reset': 0,
		'ExecuteCommandLists': 0, 'Signal': 0},
}

# since slice 1b. one more signal is for recovery and one more line for try_recover on another thread, 'Present' is also a word in a
# message, and the status and the recovery read m_upload_failure
budget_census = {
	**pipeline_census,
	'dx12_backend.cpp': {**pipeline_census['dx12_backend.cpp'], 'Present': 2, 'OutputDebugStringA': 22, 'm_upload_failure': 7, 'signal_upload': 4},
}

_report = 'OutputDebugStringA(message);\n}\n\nbool c_dx12_backend::upload_texture'
_creates = [(old, new, heap) for heap in ('default_heap', 'upload_heap')
	for old, new in (('throw_on_failure(', 'latch_and_throw('), ('if (failed(', 'if (resource_failed('))]
# old anchor: what the merged source has in its place
renamed = {
	'shutdown();\n\t\t}': 'shutdown();\n\t\t\t// the device goes',
	'command_queue->Signal(fence.Get(), fence_value + 1)': 'command_queue->Signal(fence.Get(), value)',
	'if (failed(upload_fence->SetEventOnCompletion(': 'const HRESULT hr = upload_fence->SetEventOnCompletion(',
	**{f'{old}device->CreateCommittedResource(&{heap},': f'{new}device->CreateCommittedResource(&{heap},' for old, new, heap in _creates},
}
replaced = {
	renamed['shutdown();\n\t\t}']: 'shutdown();\n\t\t\t@destroy(*this);\n\t\t\t// the device goes',
	renamed['command_queue->Signal(fence.Get(), fence_value + 1)']: '@signal(@issue::frame, command_queue, fence.Get(), value)',
	renamed['if (failed(upload_fence->SetEventOnCompletion(']: '@stop("unexpected registration");\n\tconst HRESULT hr = upload_fence->SetEventOnCompletion(',
}


def merge(changes):
	"""The candidate's edits on the anchors of the merged source."""
	for name, edits in changes.items():
		result = []
		for old, new in edits:
			if old == _report or old.startswith('cmd_queue->Signal(upload_fence.Get(), upload_fence_value + 1)'):
				continue
			if old in renamed:
				anchor = renamed[old]
				old, new = anchor, replaced.get(anchor, new.replace(old, anchor))
			result.append((old, new))
		edits[:] = result
	changes['dx12_backend.cpp'].extend([
		('hr = cmd_queue->Signal(upload_fence.Get(), value);', 'hr = @signal(strcmp(what, "signal the flush fence") ? @issue::upload : '
			'@issue::flush, cmd_queue.Get(), upload_fence.Get(), value);'),
		('what, static_cast<unsigned>(hr));\n\tOutputDebugStringA(message);', 'what, static_cast<unsigned>(hr));\n\t@reporting(message);\n\tOutputDebugStringA(message);'),
	])
	changes['dx12_frame_resource.h'].append(('HANDLE m_handle = nullptr;', 'HANDLE m_handle = nullptr;\n\t\toperator HANDLE() const noexcept { return m_handle; }'))
	# both include the slot, so they have to be compiled with the same private copy
	changes['dx12_custody.h'] = [('#pragma once', '#pragma once\n#include "probe.h"')]
	changes['dx12_custody.cpp'] = []


def edit(text, name, changes, before=True, merged=False, pipeline=False, budget=False):
	code = re.sub(r'//.*', '', text)
	checks = (census if before else budget_census if budget else pipeline_census if pipeline else merged_census if merged else candidate_census).get(name, {})
	if name == 'dx12_pipeline.h' and pipeline and not before:
		indexed = 'struct s_dx12_draw_upload {' in code
		args = 'indexed ? draw.index_count : 6, draw_count, draw.first_index' if indexed else '6, draw_count, 0'
		if code.count(f'\n\t\t\tlist->DrawIndexedInstanced({args}, 0, draw.first_instance);\n') != 1:
			raise ValueError('expected one pipeline draw')
		if indexed:
			# the old instance_count parameter comment also contained the word list
			checks = checks | {'list': 7}
	for word, count in checks.items():
		actual = len(re.findall(fr'\b{word}\b', code))
		if actual != count:
			raise ValueError(f'{name}: expected {count} {word}, found {actual}')
	if name == 'dx12_backend.cpp' and len(re.findall(r'->\s*Reset\s*\(', code)) != 2:
		raise ValueError('expected two native Reset calls')
	if not before and name == 'dx12_frame_resource.h' and len(re.findall(r'->\s*Reset\s*\(', code)) != 2:
		raise ValueError('expected two native frame Reset calls')
	for old, new in changes:
		if text.count(old) != 1:
			raise ValueError(f'{name}: expected one {old!r}')
		text = text.replace(old, new.replace('@', '::fgui::tests::upload_probe::'))
	return text


def issue(kind, queue, lists):
	return f'{queue}->ExecuteCommandLists(1, {lists});', f'@execute(@issue::{kind}, {queue}.Get(), {lists});'


def candidate(changes):
	def guard(site, check, depth=1):
		return site, check + '\n' + '\t' * depth + site

	changes['dx12_backend.h'].extend([
		guard('#include "probe.h"', '#define FGUI_UPLOAD_CANDIDATE', 0),
		guard('enum class upload_failure', 'friend void tests::upload_probe::latch() noexcept;\n\t\t'
			'friend void tests::upload_probe::reporting(const char*) noexcept;', 2),
	])
	other = '@other_list(command_allocator.Get(), command_list.Get());'
	changes['dx12_frame_resource.h'].extend([
		guard('if (FAILED(command_list->Close()))', other, 3),
		guard('HRESULT hr = command_allocator->Reset();', other, 3),
		guard('return command_list->Reset(', other, 3),
	])
	changes['gpu_fixture.cpp'].append(guard('FGUI_HR(commands->Close());', '@other_list(allocator.Get(), commands.Get());', 2))
	texture = 'bool c_dx12_backend::upload_texture(texture_handle slot, uint32_t width, uint32_t height, const uint8_t* rgba_pixels) {'
	changes['dx12_backend.cpp'].extend([
		guard('throw_on_failure(device->CreateCommandAllocator(', '@creating(*this, false);'),
		guard('throw_on_failure(device->CreateCommandList(', '@creating(*this, true);'),
		('cleanup_hr = upload_list->Close();', 'cleanup_hr = @close(upload_list.Get(), true);'),
		('close_hr = upload_list->Close();', 'close_hr = @close(upload_list.Get(), false);'),
		guard('const HRESULT hr = saved->command_list->Close();', '@other_list(saved->command_allocator.Get(), saved->command_list.Get());', 2),
		guard('const HRESULT close_hr = cmd->Close();', '@other_list(fr.command_allocator.Get(), cmd.Get());'),
		(texture, texture + '\n\t@attempt(slot, width, height, rgba_pixels);'),
		guard('char message[128];', '@latch();'),
		('OutputDebugStringA(message);\n}\n\nbool c_dx12_backend::upload_texture',
			'@reporting(message);\n\tOutputDebugStringA(message);\n}\n\nbool c_dx12_backend::upload_texture'),
		guard('OutputDebugStringA(message);\n\t\treturn false;', '@reporting(message);', 2),
	])
	for heap, staging in [('default_heap', 'false'), ('upload_heap', 'true')]:
		create = 'device->CreateCommittedResource(&' + heap + ','
		changes['dx12_backend.cpp'].extend([
			guard('throw_on_failure(' + create, f'@allocation({staging}, UINT_MAX);', 2),
			guard('if (failed(' + create, f'@allocation({staging}, slot);'),
		])
	# Compile the original font path with flashgui.cpp, observing both sides of rollback.
	changes['fonts.cpp'] = [
		guard('staged.texture = m_backend->create_texture(',
			'@maps(false, m_atlases.size() == 1 && m_key_to_handle.size() == 1 && m_texture_failures.empty() && '
			'!m_resources->resolve(fh) && !atlas_data.empty());', 2),
		('rollback();\n\treturn 0;', 'rollback();\n\t@maps(true, m_atlases.empty() && m_key_to_handle.empty() && '
			'm_texture_failures.contains(view) && !m_resources->resolve(fh));\n\treturn 0;'),
	]


def instrument(source, work, before=True):
	table = 'cmd->SetGraphicsRootDescriptorTable(1, get_texture_srv(texture));'
	begin = 'ID3D12GraphicsCommandList* cmd = begin_upload();'
	changes = {
		'flashgui.cpp': [],
		'dx12_backend.h': [
			('#include "backend.h"', '#include "probe.h"\n#include "backend.h"'),
			('shutdown();\n\t\t}', 'shutdown();\n\t\t\t@destroy(*this);\n\t\t}'),
		],
		'dx12_frame_resource.h': [
			('command_queue->Signal(fence.Get(), fence_value + 1)', '@signal(@issue::frame, command_queue, fence.Get(), fence_value + 1)'),
		],
		'dx12_backend.cpp': [
			('throw_on_failure(upload_list->Close(),', 'throw_on_failure(@construction(*this),'),
			('create_texture_heap();', 'create_texture_heap();\n\t@startup(*this);'),
			('\n\t\t' + begin, '\n\t\t@prepare(upload.Get(), out_resource.Get(), UINT_MAX);\n\t\t' + begin),
			('\n\t' + begin, '\n\t@prepare(upload.Get(), texture.Get(), slot);\n\t' + begin),
			('cmd->CopyBufferRegion(out_resource.Get(), 0, upload.Get(), 0, size);',
				'@update(cmd, out_resource.Get(), upload.Get());\n\t\tcmd->CopyBufferRegion(out_resource.Get(), 0, upload.Get(), 0, size);'),
			('\n\t\tcmd->ResourceBarrier(1, &barrier);', '\n\t\t@barrier(cmd, out_resource.Get());\n\t\tcmd->ResourceBarrier(1, &barrier);'),
			('upload_allocator->Reset()', '@reset_allocator(upload_allocator.Get())'),
			('upload_list->Reset(upload_allocator.Get(), nullptr)', '@reset_list(upload_list.Get(), upload_allocator.Get())'),
			('if (!UpdateSubresources(cmd, texture.Get(), upload.Get(), 0, 0, 1, &sub))',
				'if (!(@update(cmd, texture.Get(), upload.Get()) ? UpdateSubresources(cmd, texture.Get(), upload.Get(), 0, 0, 1, &sub) : 0))'),
			*([('upload_list->Close();', '@close(upload_list.Get(), true);'),
				('if (failed(upload_list->Close(),', 'if (failed(@close(upload_list.Get(), false),')] if before else []),
			('\n\tcmd->ResourceBarrier(1, &barrier);', '\n\t@barrier(cmd, texture.Get());\n\tcmd->ResourceBarrier(1, &barrier);'),
			issue('upload', 'cmd_queue', 'lists'),
			issue('frame', 'cmd_queue', 'cmd_lists'),
			(table, 'cmd->SetGraphicsRootDescriptorTable(1, @bind(texture, get_texture_srv(texture)));'),
			*[(f'cmd_queue->Signal(upload_fence.Get(), upload_fence_value + 1), "signal the {kind} fence"',
				f'@signal(@issue::{kind}, cmd_queue.Get(), upload_fence.Get(), upload_fence_value + 1), "signal the {kind} fence"')
				for kind in ('upload', 'flush')],
			('bool c_dx12_backend::wait_for_upload() {', 'bool c_dx12_backend::wait_for_upload() {\n\t@wait(upload_fence.Get(), upload_fence_value);'),
			('if (failed(upload_fence->SetEventOnCompletion(', '@stop("unexpected registration");\n\tif (failed(upload_fence->SetEventOnCompletion('),
			('device->CreateShaderResourceView(texture.Get(), &srv_desc, cpu);',
				'@publish(texture.Get(), slot, cpu);\n\tdevice->CreateShaderResourceView(texture.Get(), &srv_desc, cpu);'),
			('textures[slot] = texture;', '@commit(texture.Get(), slot);\n\ttextures[slot] = texture;'),
			('hr = swapchain->Present(', '@stop("renderer present");\n\t\t\thr = swapchain->Present('),
		],
		'gpu_fixture.h': [('private:', 'public:')],
		'gpu_fixture.cpp': [
			('#include "gpu_fixture.h"', '#include "gpu_fixture.h"\n#include "probe.h"'),
			('m_layer = layer;', 'm_layer = layer;\n\t\tif (!m_layer || !m_debug) FGUI_SKIP("DX12 and DXGI debug layers required");'),
			issue('host', 'm_queue', 'lists'),
			('m_queue->Signal(m_fence.Get(), ++m_value)', '@signal(@issue::host, m_queue.Get(), m_fence.Get(), ++m_value)'),
			('FAIL DX12 host completion', 'UNSAFE DX12 host completion'),
			('FGUI_CHECK(m_swapchain->Present(0, 0) == S_OK);', '@stop("host present");'),
		],
	}
	merged = not before and (source / 'flashgui/dx12_custody.h').is_file()
	if not before:
		candidate(changes)
	if merged:
		merge(changes)
		if (source / 'flashgui/dx12_hosted_inventory.h').is_file(): # the unit includes it, and from its own folder it would find the original custody
			changes['dx12_hosted_inventory.h'] = []
	pipeline = merged and (source / 'flashgui/dx12_pipeline.h').is_file()
	if pipeline:
		changes['dx12_backend.cpp'][:] = [change for change in changes['dx12_backend.cpp'] if change[0] != table]
		changes['dx12_pipeline.h'] = [('#pragma once', '#pragma once\n#include "probe.h"'),
			('list->SetGraphicsRootDescriptorTable(1, srv);', 'list->SetGraphicsRootDescriptorTable(1, @bind(texture, srv));')]
	budget = pipeline and 'class c_wait_budget' in (source / 'flashgui/backend.h').read_text(encoding='utf-8-sig')
	units = []
	for name, edits in changes.items():
		folder = 'tests' if name.startswith('gpu_fixture') else 'flashgui'
		text = edit((source / folder / name).read_text(encoding='utf-8-sig'), name, edits, before, merged, pipeline, budget)
		if name == 'flashgui.cpp' and not before:
			text += '\n#include "fonts.cpp"\n'
		with (work / name).open('x', encoding='utf-8', newline='\n') as output:
			output.write(text)
		if name.endswith('.cpp') and name != 'fonts.cpp':
			units.append(work / name)
	return units
