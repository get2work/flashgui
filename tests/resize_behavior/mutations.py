"""Single-site faults in the reviewed candidate or its retry class."""

mutations = {
	'zero_admit': ('if (growth && !admit(growth))', 'if (!admit(growth))'),
	'exclude_equal': ('if (growth >= heap_bytes)', 'if (growth > heap_bytes)'),
	'all_growth': ('if (growth >= heap_bytes)', 'if (growth)'),
	'one_dimension': ('requested_width == m_resize_width && requested_height == m_resize_height',
					  'requested_width == m_resize_width || requested_height == m_resize_height'),
	'no_refresh': ('if (!dx12 || !dx12->keep_window_size())', 'if (!dx12)'),
	'reset_delay': ('m_resize_retry.failed(requested_width, requested_height, GetTickCount64());',
					'{ m_resize_retry.done(); m_resize_retry.failed(requested_width, requested_height, GetTickCount64()); }'),
	'stale_charge': ('m_target_bytes = requested;', 'if (!growth) m_target_bytes = requested;'),
	'readmit_total': ('!admit(growth)', '!admit(targets_ready ? growth : requested)'),
	'replace_again': ('if (growth >= heap_bytes)', 'if (growth >= heap_bytes || (resize_failing() && !targets_ready))'),
	'reuse_on_growth': ('if (growth >= heap_bytes)', 'if (growth >= heap_bytes && !resize_failing())'),
	'keep_subtotal': ('m_descriptor_bytes -= heap_bytes;', 'if (hr == S_OK) m_descriptor_bytes -= heap_bytes;'),
	'index_mask': ('if (actual > m_target_bytes)', 'if (valid_views && actual > m_target_bytes)'),
	'repeat_flush': ('m_resize_refused = true;', 'm_resize_refused = true;\n\t\tdrain_targets();'),
	'forget_refusal': ('if (!automatic || !same)', 'if (!automatic || !same || m_resize_refused)'),
	'ignore_change': ('if (!automatic || !same)', 'if (!automatic || (!same && !m_resize_refused))'),
	'early_latch': ('if (!resize_failing() || m_resize_retry.due(w, h, GetTickCount64()))', 'if (true)'),
	'early_timer': ('due(m_resize_width, m_resize_height, GetTickCount64())', 'due(m_resize_width, m_resize_height, GetTickCount64() + 1)'),
	'wrong_key': ('resize_contained(m_resize_width, m_resize_height, true);', 'resize_contained(m_window.width, m_window.height, true);'),
	'lose_nested': ('m_resize_refused || (!window_gone() && m_window.needs_resize())', 'm_resize_refused'),
	'lose_refused': ('m_resize_refused || (!window_gone() && m_window.needs_resize())', '!window_gone() && m_window.needs_resize()'),
	'prefix': ('const HRESULT acquired = swapchain->GetBuffer(i, IID_PPV_ARGS(&buffers[i]));',
			   'if (i) device->CreateRenderTargetView(buffers[0].Get(), nullptr, rtv_heap->GetCPUDescriptorHandleForHeapStart());\n'
			   '\t\t\tconst HRESULT acquired = swapchain->GetBuffer(i, IID_PPV_ARGS(&buffers[i]));'),
	'keep_overlap': ('replacement.Reset();', 'replacement.Reset();\n\t\t\tif (hr != S_OK) overlap.keep();'),
	'keep_delta': ('s_byte_charge delta(*this, growth);', 's_byte_charge delta(*this, growth);\n\t\tdelta.keep();'),
}

retry_faults = {
	'uncapped': ('(std::min)(m_delay * 2, 1000u)', 'm_delay * 2'),
	'sticky_delay': ('m_delay && width == m_width && height == m_height ?', 'm_delay ?'),
	'late_due': ('now >= m_at', 'now > m_at'),
}
