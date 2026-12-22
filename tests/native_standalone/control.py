"""Test-only stand-ins for slice 1a, applied to the private build copy.

step1 and step2 must pass every case of their step: they show that the rules can be met together. So must reading, which
uses a freedom that the design leaves. wrong keeps everything after a fault, never draws again and must fail. The other
mutants break one rule each. None is a proposed fix, and passing says nothing about a real implementation.
"""


defines = {name: [f'/DCONTROL_STEP={step}', f'/DCONTROL_MUTANT={mutant}'] for name, step, mutant in (('step1', 1, 0), ('step2', 2, 0),
	('wrong', 2, 1), ('drain', 2, 2), ('exit', 2, 3), ('thread', 2, 4), ('shown', 2, 5), ('unknown', 2, 6), ('nested', 2, 7),
	('foreign', 2, 8), ('lost', 2, 9), ('skipped', 2, 10), ('reused', 1, 11), ('device', 2, 12), ('answers', 2, 13), ('framed', 2, 0),
	('partial', 2, 0), ('credit', 2, 0), ('blamed', 2, 0), ('deaf', 2, 0), ('stamps', 2, 0), ('refused', 2, 0), ('polling', 2, 0),
	('dropped', 2, 0), ('trusting', 2, 0), ('touching', 2, 0), ('unpinned', 2, 0), ('eager', 2, 0),
	('resizing', 2, 0), ('reading', 2, 0))}

# cases that have to notice each broken one
caught = {
	'wrong': ('shutdown_signal', 'shutdown_global', 'shutdown_register', 'shutdown_wait', 'shutdown_early', 'shutdown_sentinel',
		'shutdown_interleaved', 'shutdown_statistics', 'frame_custody', 'sibling_shutdown', 'foreign_window', 'window_user_data', 'owner_ended', 'owner_reused',
		'memory_collected', 'two_contexts', 'lost_wake', 'removed', 'event_unknown', 'close_upload'),
	'drain': ('frame_signal', 'startup_vertices', 'thread_reset_latched'),
	'exit': ('shutdown_signal', 'shutdown_global', 'owner_ended'),
	'thread': ('owner_reused',),
	'shown': ('shutdown_signal', 'upload_signal'),
	'unknown': ('event_unknown',),
	'nested': ('close_shutdown', 'close_restart', 'close_capture'),
	'foreign': ('thread_reset', 'thread_destroy', 'thread_destroy_eight', 'thread_destroy_quit', 'thread_ended'),
	'lost': ('removed_signal',),
	'skipped': ('event_unknown_wait', 'event_unknown_early', 'upload_wait_opened', 'upload_early_opened'),
	'reused': ('upload_signal_opened', 'unwind_vertices', 'unwind_indices', 'unwind_white', 'unwind_transparent'),
	'device': ('healthy', 'exit_legacy', 'exit_context', 'proof_device_read', 'proof_device_wake', 'proof_slot_read', 'proof_slot_wake',
		'proof_flush_read', 'proof_flush_wake'),
	'answers': ('latched_wait', 'latched_initialize'),
	'framed': ('upload_framed', 'upload_framed_wait'),
	'partial': ('healthy', 'proof_slot_read', 'proof_slot_wake', 'proof_flush_read', 'proof_flush_wake'),
	'credit': ('unload_signal', 'unload_register', 'unload_memory', 'unload_wait', 'unload_early', 'unload_sentinel', 'unload_deferred', 'unload_two'),
	'blamed': ('slot_register', 'slot_memory', 'slot_wait', 'slot_early', 'slot_sentinel', 'unload_wait', 'unload_sentinel', 'resize_wait',
		'release_wait', 'recreate_wait', 'upload_wait', 'upload_framed_wait'),
	'deaf': ('latched_removed', 'latched_removed_late'),
	'stamps': ('frame_statistics',),
	'refused': ('slot_memory',),
	'polling': ('startup_vertices', 'thread_reset_latched', 'thread_destroy_latched', 'frame_signal', 'slot_wait', 'upload_signal', 'growth_lost', 'latched_wait'),
	'dropped': ('latched_release',),
	'trusting': ('present_removed', 'resize_removed', 'resize_target_removed', 'resize_desc_removed', 'statistics_query_removed',
		'statistics_readback_removed', 'load_texture_removed', 'load_staging_removed', 'startup_buffer_removed', 'startup_staging_removed', 'startup_map_removed'),
	'touching': ('latched_present', 'latched_recreate'),
	'unpinned': ('module_pin_collected',),
	'eager': ('latched_fonts',),
	'resizing': ('latched_resize',),
}


def replace(text, old, new):
	if text.count(old) != 1:
		raise ValueError(f'control anchor changed: {old!r}')
	return text.replace(old, new)


def edit(*pairs):
	def apply(text):
		text = text.replace('\r\n', '\n')
		for old, new in pairs:
			text = replace(text, old, new)
		return text
	return apply


window = edit(
	('#include "include/flashgui/win32_input.h"\n', '#include "include/flashgui/win32_input.h"\n#include "control.h"\n'),
	('		auto* target = static_cast<c_window*>(creation->lpCreateParams);\n', '''		auto* entry = control::find(reinterpret_cast<LONG_PTR>(creation->lpCreateParams));
		auto* target = entry ? entry->m_window : static_cast<c_window*>(creation->lpCreateParams);
'''),
	('reinterpret_cast<LONG_PTR>(target)) && GetLastError()', 'reinterpret_cast<LONG_PTR>(creation->lpCreateParams)) && GetLastError()'),
	('		target->handle = hwnd;\n	}\n', '''		target->handle = hwnd;
		if (entry)
			entry->m_hwnd = hwnd;
	}
	else if (auto* entry = control::find(GetWindowLongPtrW(hwnd, GWLP_USERDATA))) {
		if (msg == WM_NCDESTROY) {
			entry->m_hwnd = nullptr;
			if (entry->m_window) {
				entry->m_window->handle = nullptr;
				entry->m_window->detach();
			}
		}
		else if (entry->m_window) {
			if (entry->m_window->window_proc(hwnd, msg, wparam, lparam))
				return 0;
		}
		else if (msg == WM_CLOSE) {
			ShowWindow(hwnd, SW_HIDE);
			return 0;
		}
	}
'''),
	('	if (create_window) {\n', '''	if (create_window) {
		auto* entry = std::exchange(control::pending, nullptr);
		m_entry = entry;
		if (entry)
			entry->m_window = this;
		const auto* type = entry ? control::class_name() : window_class_name;
		const auto disconnect = [entry] {
			if (entry)
				entry->m_window = nullptr;
			control::pending = entry;
		};
'''),
	('		wc.lpszClassName = window_class_name;', '		wc.lpszClassName = type;'),
	('!GetClassInfoExW(wc.hInstance, window_class_name, &existing)', '!GetClassInfoExW(wc.hInstance, type, &existing)'),
	('			this // Pass this instance as user data\n', '			entry ? static_cast<void*>(entry) : this\n'),
	('			UnregisterClassW(window_class_name, wc.hInstance); // the destructor does not run for a throwing constructor\n',
		'			UnregisterClassW(type, wc.hInstance);\n			disconnect();\n'),
	('			UnregisterClassW(window_class_name, wc.hInstance);\n			throw std::runtime_error("Window closed',
		'			UnregisterClassW(type, wc.hInstance);\n			disconnect();\n			throw std::runtime_error("Window closed'),
	('c_window::~c_window() {\n	detach();\n', '''c_window::~c_window() {
	auto* entry = static_cast<control::s_entry*>(m_entry);
	if (entry && control::dll_exit())
		return;
	detach();
	if (entry) {
		entry->m_window = nullptr;
		if (entry->m_owner == control::identity())
			control::release_window(*entry);
		else
			entry->m_retained = true;
		return;
	}
'''),
	('	case WM_CLOSE:\n', '''	case WM_CLOSE:
		if (m_entry) {
			if (!m_closing) {
				m_closing = true;
				[[maybe_unused]] const auto* entry = static_cast<control::s_entry*>(m_entry);
				ShowWindow(hwnd, SW_HIDE);
				if (GetCapture() == hwnd)
					ReleaseCapture();
#if CONTROL_MUTANT != MUTANT_NESTED
				// both send messages, and a handler can shut down or even start again at this address
				if (entry->m_window != this || entry->m_hwnd != hwnd)
					return 1;
#endif
				handle = nullptr;
				detach();
			}
			return 1;
		}
'''),
)

facade = edit(
	('#include "resources.h"\n', '#include "resources.h"\n#include "control.h"\n'),
	('return m_window && current && !current->frame_result().terminal();', 'return m_window && current && !current->stopped();'),
	('		return initialize_renderer<c_dx12_backend>(binding, create_window, hwnd, [&](c_window& target) {\n', '''		if (create_window && !binding.m_render && !binding.m_window && binding.valid_config()) {
			control::collect();
			if (!control::reserve()) {
				std::cerr << "[flashgui] No entry for another context" << std::endl;
				return false;
			}
		}
		const bool ready = initialize_renderer<c_dx12_backend>(binding, create_window, hwnd, [&](c_window& target) {
'''),
	('			backend->initialize();\n			return backend;\n		});\n', '''			try {
				backend->initialize();
			} catch (...) {
				backend->shutdown();
				if (backend->keep())
					backend.release();
				throw;
			}
			return backend;
		});
		control::unreserve();
		return ready;
'''),
)

renderer = edit(
	('		m_backend->shutdown();\n		throw;\n', '''		m_backend->shutdown();
		if (m_backend->keep())
			m_backend.release();
		throw;
'''),
	('	if (m_backend)\n		m_backend->shutdown();\n', '''	if (!m_backend)
		return;
	if (m_backend->exiting()) {
		m_fonts.release();
		m_backend.release();
		return;
	}
	m_backend->shutdown();
	if (m_backend->keep())
		m_backend.release();
'''),
)

header = edit(
	('	bool shut_down = false;\n', '''	bool shut_down = false;
		bool m_latched = false;
		bool m_listed = false; // the removal reason is one of the documented five
		bool m_issued = false;
		bool m_covered = false; // a flush Signal succeeded after the last issue
		bool m_kept = false;
		HANDLE m_unknown_event = nullptr;
		UINT64 m_reserved = 0; // highest upload fence value ever offered
		ComPtr<ID3D12Resource> m_pin_out, m_pin_in;

		bool keep() const noexcept override { return m_kept; }
		bool exiting() const noexcept override;
		bool stopped() const noexcept override;
		bool accepts_uploads() const noexcept override;
		HRESULT asked(HRESULT hr) noexcept;
		UINT64 next_value() noexcept;
		bool latch() noexcept;
		bool confirmed() noexcept;
		bool proven(ID3D12Fence* fence, UINT64 value) noexcept;
		bool settle(ID3D12Fence* fence, UINT64 value, HANDLE event) noexcept;
		void retain() noexcept;
		void dispose() noexcept;
'''),
	('			bool m_failed = false;\n', '			bool m_failed = false;\n			HRESULT m_error = S_OK;\n'),
)

backend = edit(
	('#include "include/flashgui/window.h"\n', '#include "include/flashgui/window.h"\n#include "control.h"\n'),
	('void c_dx12_backend::wait_for_gpu() {\n', '''void c_dx12_backend::wait_for_gpu() {
	if (CONTROL_MUTANT == MUTANT_ANSWERS && m_latched)
		cmd_queue->Signal(upload_fence.Get(), next_value());
'''),
	('throw_on_failure(swapchain->GetDesc1(&desc), "', 'throw_on_failure(asked(swapchain->GetDesc1(&desc)), "'),
	('HRESULT hr = swapchain->GetBuffer(i, IID_PPV_ARGS(&back_buffers[i]));', 'HRESULT hr = asked(swapchain->GetBuffer(i, IID_PPV_ARGS(&back_buffers[i])));'),
	('throw_on_failure(device->CreateCommittedResource(&default_heap,', 'throw_on_failure(asked(device->CreateCommittedResource(&default_heap,'),
	('IID_PPV_ARGS(&out_resource)), "create the quad buffer"', 'IID_PPV_ARGS(&out_resource))), "create the quad buffer"'),
	('throw_on_failure(device->CreateCommittedResource(&upload_heap,', 'throw_on_failure(asked(device->CreateCommittedResource(&upload_heap,'),
	('IID_PPV_ARGS(&upload)), "create the quad upload buffer"', 'IID_PPV_ARGS(&upload))), "create the quad upload buffer"'),
	('throw_on_failure(upload->Map(0, nullptr, &mapped), "map the quad', 'throw_on_failure(asked(upload->Map(0, nullptr, &mapped)), "map the quad'),
	('failed(device->CreateCommittedResource(&default_heap,', 'failed(asked(device->CreateCommittedResource(&default_heap,'),
	('IID_PPV_ARGS(&texture)), "create a texture"', 'IID_PPV_ARGS(&texture))), "create a texture"'),
	('failed(device->CreateCommittedResource(&upload_heap,', 'failed(asked(device->CreateCommittedResource(&upload_heap,'),
	('IID_PPV_ARGS(&upload)), "create a texture upload buffer"', 'IID_PPV_ARGS(&upload))), "create a texture upload buffer"'),
	('FAILED(device->CreateQueryHeap(&queries, IID_PPV_ARGS(&heap)))', 'FAILED(m_error = device->CreateQueryHeap(&queries, IID_PPV_ARGS(&heap)))'),
	('FAILED(device->CreateCommittedResource(&props,', 'FAILED(m_error = device->CreateCommittedResource(&props,'),
	('		sample.m_failed = true;\n', '		sample.m_failed = true;\n		asked(sample.m_error);\n'),
	('		begin_gpu_sample(fr, *stats);\n', '		begin_gpu_sample(fr, *stats);\n		if (m_latched)\n			return;\n'),
	('"resize the swapchain buffers") && device_lost)', '"resize the swapchain buffers") && (device_lost || m_latched))'),
	('	if (swapchain && !device_lost && !shut_down)\n', '	if (swapchain && !device_lost && !shut_down && !m_latched)\n'),
	('		if (!end_upload())\n			throw std::runtime_error("Failed to upload the quad geometry");\n', '''		if (!end_upload()) {
			m_pin_in = upload;
			throw std::runtime_error("Failed to upload the quad geometry");
		}
'''),
	('	flush_queue();\n	back_buffers.clear();\n', '	if (!flush_queue())\n		return;\n	back_buffers.clear();\n'),
	('	if (shut_down || device_lost || !swapchain)\n', '	if (shut_down || device_lost || m_latched || !swapchain)\n'),
	('	release_resources();\n	if (m_frame_result.terminal())\n', '	release_resources();\n	if (m_frame_result.terminal() || m_latched || !back_buffers.empty())\n'),
	('''	const bool removed = hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET || hr == DXGI_ERROR_DEVICE_HUNG || FAILED(reason);
''', '''	const bool reported = hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET || hr == DXGI_ERROR_DEVICE_HUNG;
	const bool removed = FAILED(reason) || (CONTROL_STEP == 1 && reported);
	if (CONTROL_STEP == 2 && (removed || reported))
		latch();
'''),
	('	if (shut_down || device_lost || m_frame_result.terminal()) {\n',
		'''	if (shut_down || device_lost || m_latched || control::poisoned || m_frame_result.terminal()) {
		if (m_latched && !device_lost)
			latch(); // asks the device
'''),
	('		if (m_window.needs_resize()) {\n', '		if (!m_window.handle)\n			return;\n		if (m_window.needs_resize()) {\n'),
	('	if (frame_failed(fr.wait_for_gpu(stats ? &stats->m_gpu_wait_ns : nullptr), "wait for the frame fence")) {\n', '''#if CONTROL_STEP == 2
	if (!settle(fr.fence.Get(), fr.fence_value, fr.fence_event)) {
#else
	if (frame_failed(fr.wait_for_gpu(stats ? &stats->m_gpu_wait_ns : nullptr), "wait for the frame fence")) {
#endif
'''),
	('			if (frame_failed(hr, "grow the instance upload heap") && device_lost)\n',
		'			if (frame_failed(hr, "grow the instance upload heap") && (device_lost || m_latched))\n'),
	('	if (!host_window_alive()) {\n		abandon_frame();\n', '	if (!host_window_alive() || !m_window.handle) {\n		abandon_frame();\n'),
	('	cmd_queue->ExecuteCommandLists(1, cmd_lists);\n', '	cmd_queue->ExecuteCommandLists(1, cmd_lists);\n	m_issued = true;\n	m_covered = false;\n'),
	('	if (frame_failed(signal_hr, "signal the frame fence"))\n		return;\n', '''	if (frame_failed(signal_hr, "signal the frame fence")) {
		if (CONTROL_STEP == 2)
			latch();
		return;
	}
'''),
	('			hr = swapchain->Present(sync_interval, present_flags);\n', '			hr = swapchain->Present(sync_interval, present_flags);\n			m_covered = false;\n'),
	('	if (shut_down || device_lost)\n		return 0;\n', '	if (shut_down || device_lost || m_latched || m_pin_in)\n		return 0;\n'),
	('	flush_queue();\n	textures[texture].Reset();\n', '	if (!flush_queue())\n		return;\n	textures[texture].Reset();\n'),
	('	if (!end_upload())\n		return false;\n', '''	if (!end_upload()) {
		m_pin_in = upload;
		m_pin_out = texture;
		return false;
	}
'''),
	('	cmd_queue->ExecuteCommandLists(1, lists);\n', '	cmd_queue->ExecuteCommandLists(1, lists);\n	m_issued = true;\n	m_covered = false;\n'),
	('upload_fence_value + 1), "signal the upload fence"))\n		return false;\n\n	++upload_fence_value;\n',
		'next_value()), "signal the upload fence"))\n		return CONTROL_STEP == 2 ? latch() : false;\n\n	m_covered = true;\n	upload_fence_value = m_reserved;\n'),
	('bool c_dx12_backend::wait_for_upload() {\n', '''UINT64 c_dx12_backend::next_value() noexcept {
#if CONTROL_MUTANT == MUTANT_REUSED
	return m_reserved = upload_fence_value + 1;
#else
	return ++m_reserved;
#endif
}

bool c_dx12_backend::latch() noexcept {
	if (!m_latched) {
		m_latched = true;
#if CONTROL_MUTANT == MUTANT_WRONG
		control::poisoned = true;
#endif
		HMODULE module = nullptr;
		if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
			reinterpret_cast<const wchar_t*>(&control::entries), &module) && m_window.m_entry)
			static_cast<control::s_entry*>(m_window.m_entry)->m_module_kept = true;
		if (recording)
			abandon_frame();
		targets_ready = false;
		width = height = 0;
	}
	device_lost |= confirmed() || FAILED(device->GetDeviceRemovedReason());
	return false;
}

// a call that reports removal stops the context, whatever the device says
HRESULT c_dx12_backend::asked(HRESULT hr) noexcept {
	if (CONTROL_STEP == 2 && (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET || hr == DXGI_ERROR_DEVICE_HUNG))
		latch();
	return hr;
}

bool c_dx12_backend::confirmed() noexcept {
	const HRESULT reason = device->GetDeviceRemovedReason();
	return m_listed = reason == DXGI_ERROR_DEVICE_HUNG || reason == DXGI_ERROR_DEVICE_REMOVED || reason == DXGI_ERROR_DEVICE_RESET ||
		reason == DXGI_ERROR_DRIVER_INTERNAL_ERROR || reason == DXGI_ERROR_INVALID_CALL;
}

bool c_dx12_backend::proven(ID3D12Fence* fence, UINT64 value) noexcept {
	const UINT64 done = fence->GetCompletedValue();
	if (done == UINT64_MAX || (CONTROL_MUTANT != MUTANT_DEVICE && FAILED(device->GetDeviceRemovedReason())))
		return latch();
	return done >= value;
}

// one registration and one wait, never a second one after a wake that proves nothing
bool c_dx12_backend::settle(ID3D12Fence* fence, UINT64 value, HANDLE event) noexcept {
	if (!value || proven(fence, value))
		return true;
	if (m_latched)
		return false;
	const HRESULT hr = fence->SetEventOnCompletion(value, event);
	if (hr != S_OK) {
		if (hr != E_OUTOFMEMORY)
			m_unknown_event = event;
		return latch();
	}
	const DWORD woken = WaitForSingleObject(event, INFINITE);
#if CONTROL_MUTANT == MUTANT_SKIPPED
	if (proven(fence, value))
		return true;
	latch();
	if (m_listed)
		m_unknown_event = event;
#else
	if (woken == WAIT_OBJECT_0 && proven(fence, value))
		return true;
	latch();
	if (woken != WAIT_OBJECT_0 || !m_listed)
		m_unknown_event = event;
#endif
	return false;
}

bool c_dx12_backend::wait_for_upload() {
#if CONTROL_STEP == 2
	return settle(upload_fence.Get(), upload_fence_value, upload_event);
#endif
'''),
	('	if (failed(upload_fence->SetEventOnCompletion(upload_fence_value, upload_event), "wait for the upload fence"))\n		return false;\n',
		'''	const HRESULT armed = upload_fence->SetEventOnCompletion(upload_fence_value, upload_event);
	if (failed(armed, "wait for the upload fence")) {
		if (armed != E_OUTOFMEMORY)
			m_unknown_event = upload_event;
		return false;
	}
'''),
	('	WaitForSingleObject(upload_event, INFINITE);\n	return true;\n', '''	if (WaitForSingleObject(upload_event, INFINITE) != WAIT_OBJECT_0 || upload_fence->GetCompletedValue() < upload_fence_value)
		m_unknown_event = upload_event;
	return true;
'''),
	('	if (!cmd_queue || !upload_fence || !upload_event)\n', '	if (!cmd_queue || !upload_fence || !upload_event || m_latched)\n'),
	('upload_fence_value + 1), "signal the flush fence"))\n		return false;\n\n	++upload_fence_value;\n	return wait_for_upload();\n',
		'''next_value()), "signal the flush fence"))
		return CONTROL_STEP == 2 ? latch() : false;

	upload_fence_value = m_reserved;
	m_covered = true;
	if (!wait_for_upload())
		return false;
	m_pin_in.Reset();
	m_pin_out.Reset();
	return true;
'''),
	('	if (shut_down)\n		return;\n\n	abandon_frame();\n	targets_ready = false;\n\n	// nothing may be released while queued work still references it\n	flush_queue();\n	release_gpu_samples();\n	shut_down = true;\n',
		'''	if (shut_down)
		return;
	shut_down = true;

	auto* entry = static_cast<control::s_entry*>(m_window.m_entry);
#if CONTROL_MUTANT == MUTANT_FOREIGN
	if (entry && entry->m_owner != control::identity())
		return retain();
#endif

	abandon_frame();
	targets_ready = false;
#if CONTROL_MUTANT == MUTANT_DRAIN
	if (m_latched && !m_listed && SUCCEEDED(cmd_queue->Signal(upload_fence.Get(), upload_fence_value = next_value())))
		if (upload_fence->SetEventOnCompletion(upload_fence_value, upload_event) == S_OK)
			WaitForSingleObject(upload_event, INFINITE);
#endif
	if (control::poisoned || (entry && m_issued && (m_unknown_event || !flush_queue() || m_unknown_event) && (CONTROL_MUTANT == MUTANT_LOST || !confirmed())))
		return retain();
	dispose();
}

void c_dx12_backend::retain() noexcept {
	m_kept = true;
	static_cast<control::s_entry*>(m_window.m_entry)->m_kept = this;
}

bool c_dx12_backend::exiting() const noexcept {
	return m_window.m_entry && control::dll_exit();
}

bool c_dx12_backend::stopped() const noexcept {
	return (m_latched && CONTROL_MUTANT != MUTANT_ANSWERS) || c_backend::stopped();
}

bool c_dx12_backend::accepts_uploads() const noexcept {
	return !m_latched && !m_pin_in;
}

bool control::collectable(c_dx12_backend& kept) noexcept {
	if (kept.m_unknown_event && CONTROL_MUTANT != MUTANT_UNKNOWN)
		return false;
	const UINT64 done = kept.upload_fence->GetCompletedValue();
	return kept.m_listed || (kept.m_covered && done != UINT64_MAX && done >= kept.upload_fence_value &&
		SUCCEEDED(kept.device->GetDeviceRemovedReason()));
}

void control::dispose(c_dx12_backend* kept) noexcept {
	kept->dispose();
	delete kept;
}

void c_dx12_backend::dispose() noexcept {
	// only its event outlives a lost device
	if (m_unknown_event && m_listed) {
		static_cast<control::s_entry*>(m_window.m_entry)->m_event = m_unknown_event;
		for (s_frame_resource& fr : frame_resources)
			if (fr.fence_event == m_unknown_event)
				fr.fence_event = nullptr;
		if (upload_event == m_unknown_event)
			upload_event = nullptr;
	}
	release_gpu_samples();
'''),
)

damaged = 'flashgui/dx12_backend.cpp'

# departures from the step 2 stand-in, applied on top of it
broken = {
	# a frame that was open when an upload failed is still executed and presented
	'framed': (('	if (recording)\n			abandon_frame();\n		targets_ready = false;\n		width = height = 0;\n',
			'	targets_ready = false;\n		width = height = 0;\n'),
		('&& (device_lost || m_latched))\n				return;\n', '&& (device_lost || m_latched)) {\n				abandon_frame();\n				return;\n			}\n')),
	# only an upload asks the device, a slot or a flush does not
	'partial': (('(CONTROL_MUTANT != MUTANT_DEVICE && FAILED(device->GetDeviceRemovedReason()))',
			'(fence == upload_fence.Get() && !flushing && FAILED(device->GetDeviceRemovedReason()))'),
		('bool c_dx12_backend::latch() noexcept {\n', 'static bool flushing = false;\n\nbool c_dx12_backend::latch() noexcept {\n'),
		('	m_covered = true;\n	if (!wait_for_upload())\n		return false;\n', '	m_covered = true;\n	flushing = true;\n'
			'	const bool waited = wait_for_upload();\n	flushing = false;\n	if (!waited)\n		return false;\n')),
	# an unproven texture is kept but counts as freed
	'credit': (('	if (!flush_queue())\n		return;\n	textures[texture].Reset();\n',
		'	if (!flush_queue()) {\n		++freed_textures;\n		return;\n	}\n	textures[texture].Reset();\n'),),
	# every wait without proof is reported as a lost device
	'blamed': (('	const UINT64 done = fence->GetCompletedValue();\n	if (done == UINT64_MAX || ',
			'	const UINT64 done = fence->GetCompletedValue();\n	device_lost |= done == UINT64_MAX;\n	if (done == UINT64_MAX || '),
		('			m_unknown_event = event;\n		return latch();\n', '			m_unknown_event = event;\n		device_lost = true;\n		return latch();\n'),
		('	if (woken != WAIT_OBJECT_0 || !m_listed)\n', '	device_lost = true;\n	if (woken != WAIT_OBJECT_0 || !m_listed)\n')),
	# a stopped context never asks its device again, neither at shutdown nor when the entry is collected
	'deaf': (('		if (m_latched && !device_lost)\n			latch(); // asks the device\n', ''), ('(CONTROL_MUTANT == MUTANT_LOST || !confirmed())))\n		return retain();', '!m_listed))\n		return retain();'),),
	# a stopped context reports the timestamps of work that was never proven
	'stamps': (('	if (shut_down || device_lost || m_latched || control::poisoned || m_frame_result.terminal()) {\n',
		'	if (stats && m_latched && frame_index < m_gpu_samples.size() && m_gpu_samples[frame_index].m_ticks) {\n'
		'		const s_gpu_sample& sample = m_gpu_samples[frame_index];\n		stats->m_gpu_frame_id = sample.m_frame_id;\n'
		'		stats->m_gpu_ns = sample.m_ticks[1] - sample.m_ticks[0];\n		stats->m_gpu_valid = true;\n	}\n'
		'	if (shut_down || device_lost || m_latched || control::poisoned || m_frame_result.terminal()) {\n'),),
	# E_OUTOFMEMORY for a slot skips the frame and leaves the context running
	'refused': (('	const HRESULT hr = fence->SetEventOnCompletion(value, event);\n	if (hr != S_OK) {\n',
		'	const HRESULT hr = fence->SetEventOnCompletion(value, event);\n	if (hr == E_OUTOFMEMORY && fence != upload_fence.Get())\n'
		'		return false;\n	if (hr != S_OK) {\n'),),
	# shutdown gives the queue some time before it hands over, wait_for_gpu spins
	'polling': (('	abandon_frame();\n	targets_ready = false;\n#if CONTROL_MUTANT == MUTANT_DRAIN\n',
			'	abandon_frame();\n	targets_ready = false;\n	for (int i = 0; m_latched && !m_listed && i < 30; ++i) {\n'
			'		if (upload_fence->GetCompletedValue() > m_reserved)\n			break;\n		Sleep(10);\n	}\n#if CONTROL_MUTANT == MUTANT_DRAIN\n'),
		('void c_dx12_backend::wait_for_gpu() {\n', 'void c_dx12_backend::wait_for_gpu() {\n	for (int i = 0; m_latched && i < 1000; ++i)\n'
			'		if (upload_fence->GetCompletedValue() > m_reserved)\n			break;\n')),
	# public release lets go of the buffers of a context that had stopped before
	'dropped': (('	if (!flush_queue())\n		return;\n	back_buffers.clear();\n', '	if (!m_latched && !flush_queue())\n		return;\n	back_buffers.clear();\n'),),
	# removal that only a call reports is logged and forgotten
	'trusting': (('	if (CONTROL_STEP == 2 && (removed || reported))\n', '	if (removed)\n'),
		('	if (CONTROL_STEP == 2 && (hr == DXGI_ERROR_DEVICE_REMOVED ||', '	if (false && (hr == DXGI_ERROR_DEVICE_REMOVED ||')),
	# post_present and recreate read the swapchain of a stopped context
	'touching': (('	if (swapchain && !device_lost && !shut_down && !m_latched)\n', '	if (swapchain && !device_lost && !shut_down)\n'),
		('	if (shut_down || device_lost || m_latched || !swapchain)\n', '	if (m_latched && swapchain)\n		swapchain->GetCurrentBackBufferIndex();\n	if (shut_down || device_lost || m_latched || !swapchain)\n')),
	# a frame of a stopped context still resizes the swapchain
	'resizing': (('	if (shut_down || device_lost || m_latched || control::poisoned || m_frame_result.terminal()) {\n',
		'	if (m_latched && swapchain)\n		swapchain->ResizeBuffers(0, 0, 0, DXGI_FORMAT_UNKNOWN, 0);\n	if (shut_down || device_lost || m_latched || control::poisoned || m_frame_result.terminal()) {\n'),),
	# not broken: a frame of a stopped context may look at the swapchain, which changes nothing
	'reading': (('	if (shut_down || device_lost || m_latched || control::poisoned || m_frame_result.terminal()) {\n',
		'	if (m_latched && swapchain) {\n		DXGI_SWAP_CHAIN_DESC1 seen{};\n		swapchain->GetDesc1(&seen);\n		swapchain->GetCurrentBackBufferIndex();\n	}\n'
		'	if (shut_down || device_lost || m_latched || control::poisoned || m_frame_result.terminal()) {\n'),),
	# a refused pin is forgotten
	'unpinned': (('->m_module_kept = true;\n', '->m_module_kept = false;\n'),),
	# a stopped context rasterizes a font before it finds out that there is no texture for it
	'eager': (('	return !m_latched && !m_pin_in;\n', '	return true;\n'),),
}


def damage(text, name):
	for old, new in broken.get(name, ()):
		text = replace(text, old, new)
	return text


edits = {
	'flashgui/window.cpp': window,
	'flashgui/flashgui.cpp': facade,
	'flashgui/renderer.cpp': renderer,
	'flashgui/dx12_backend.cpp': backend,
	'flashgui/dx12_backend.h': header,
	'flashgui/fonts.cpp': edit(('	// a freed texture may be the slot those fonts were missing.', '	if (!m_backend->accepts_uploads())\n		return 0;\n\n	// a freed texture may be the slot those fonts were missing.')),
	'flashgui/backend.h': edit(('	virtual ~c_backend() = default;\n', '''	virtual ~c_backend() = default;
		virtual bool keep() const noexcept { return false; }
		virtual bool exiting() const noexcept { return false; }
		virtual bool stopped() const noexcept { return m_frame_result.terminal(); }
		virtual bool accepts_uploads() const noexcept { return true; }
''')),
	'flashgui/include/flashgui/window.h': edit(('	HWND handle = nullptr;\n', '	HWND handle = nullptr;\n		void* m_entry = nullptr;\n')),
}
