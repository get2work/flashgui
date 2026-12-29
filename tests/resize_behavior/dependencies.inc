	void* m_recording_sample = nullptr;
	const char* m_advice = nullptr;
	void create_pipeline() { unexpected(); }
	void begin_gpu_sample(s_frame_resource&, s_frame_stats&) { unexpected(); }
	void discard_gpu_samples(s_frame_stats&) { unexpected(); }

	// observe the actual delta, even if retained pressure short-circuits the byte comparison
	bool admit(UINT64 bytes) noexcept {
		seen.event('a');
		++seen.m_admits;
		seen.m_ask = bytes;
		seen.m_at_admit = m_bytes;
		return s_byte_account::admit(bytes);
	}

	c_dx12_backend(c_window& window, s_custody_entry& entry, IDXGISwapChain3& chain) : m_window(window) {
		m_contained = true;
		m_custody = &entry;
		entry.m_record.m_window = &window;
		window.handle = &window;
		swapchain = &chain;
		device.Attach(new ID3D12Device);
		device->inv = chain.inv = {this, &m_descriptor_bytes, &back_buffers, &targets_ready, &window, std::addressof(rtv_heap)};
		cmd_queue.Attach(new ID3D12CommandQueue);
		upload_fence.Attach(new ID3D12Fence);
		upload_event.m_handle = &entry;
		m_last_issue = 7;
		upload_fence->point = upload_fence_value = m_upload_reserved = 5;
		m_limit = fixed_bytes + c.bytes();
		m_descriptor_bytes = descriptors;
		m_target_bytes = old.bytes();
		charge(fixed_bytes + old.bytes());
		root_sig.Attach(new ID3D12RootSignature);
		pso_triangle.Attach(new ID3D12PipelineState);
		buffer_count = 2;
		swapchain_flags = chain.desc.Flags;
		frame_resources.resize(2);
		rtv_descriptor_size = 32;
		rtv_heap.Attach(new ID3D12DescriptorHeap({D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 2, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0}, 4096, this, &m_descriptor_bytes));
		create_targets();
		if (!targets_ready || resources != 2 || seen.m_gets != 2 || seen.m_writes != 2 || seen.m_signals || seen.m_admits) unexpected();
		seen = {};
	}
