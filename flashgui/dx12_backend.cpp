#include "pch.h"
#include "dx12_backend.h"
#include "include/flashgui/window.h"

using namespace fgui;

#if defined(FLASHGUI_TEST_OWNED_PIXELS)
namespace fgui::tests {
	void read_owned_dx12(IDXGISwapChain* swapchain, ID3D12Device* device, ID3D12CommandQueue* queue);
}
#endif

static void throw_on_failure(HRESULT hr, const char* what) {
	if (FAILED(hr)) {
		std::string msg = std::string("Failed to ") + what + ", HRESULT: " + std::to_string(hr) + "\n";
		OutputDebugStringA(msg.c_str());
		throw std::runtime_error(msg);
	}
}

// texture creation reports instead of throwing, it runs mid-frame and inside host processes
static bool failed(HRESULT hr, const char* what, bool repeated = false) {
	if (SUCCEEDED(hr))
		return false;

	// no allocation, memory can be what failed
	char message[256];
	_snprintf_s(message, _TRUNCATE, "[flashgui] Failed to %s, HRESULT: %ld\n", what, hr);
	OutputDebugStringA(message);
	if (!repeated)
		std::cerr << message;
	return true;
}

static void log_error(const char* what, bool repeated = false) {
	char message[256];
	_snprintf_s(message, _TRUNCATE, "[flashgui] %s\n", what);
	OutputDebugStringA(message);
	if (!repeated)
		std::cerr << message;
}

// for paths that own work the gpu may still use, nothing there may throw
static void report_failure(HRESULT hr, const char* what) noexcept {
	char message[128];
	sprintf_s(message, "[flashgui] DX12: failed to %s, HRESULT: 0x%08X\n", what, static_cast<unsigned>(hr));
	OutputDebugStringA(message);
}

void c_dx12_backend::initialize(IDXGISwapChain3* swapchain, ID3D12CommandQueue* cmd_queue, UINT sync_interval) {
	hooked = swapchain != nullptr;
	this->sync_interval = sync_interval;

	m_custody = custody_entry(m_window.m_custody_slot);
	m_contained = m_custody != nullptr;
	if (m_contained) {
		m_custody->activate();
		m_limit = m_config.m_memory_limit;
	}

	if (hooked) {
		// fgui::initialize refuses a missing queue before it gets here
		if (!cmd_queue)
			throw std::runtime_error("An external swapchain needs the command queue it was created with");

		// the queue is referenced, the swapchain is not (see the member)
		this->swapchain = swapchain;
		this->cmd_queue = cmd_queue;

		throw_on_failure(swapchain->GetDevice(IID_PPV_ARGS(&device)), "get the device from the swapchain");
	} else {
		create_device_and_swapchain();
	}

	create_upload_objects();
	create_texture_heap();

	// rtv heap, back buffers, frame resources and the pipeline, all from the swapchain description
	create_targets();
	create_quad_geometry();

	// untextured draws sample this, so a valid srv is always bound
	const uint8_t white[4] = { 255, 255, 255, 255 };
	if (!upload_texture(white_texture, 1, 1, white))
		throw std::runtime_error("Failed to create the white texture");

	const uint8_t transparent[4] = { 0, 0, 0, 0 };
	if (!upload_texture(transparent_texture, 1, 1, transparent))
		throw std::runtime_error("Failed to create the transparent texture");

	m_advice = nullptr;
}

void c_dx12_backend::create_device_and_swapchain() {
	HRESULT hr = S_OK;
	UINT factory_flags = 0;

#ifdef _DEBUG
	// the application must enable the process-wide D3D12 layer before its first device
	factory_flags |= DXGI_CREATE_FACTORY_DEBUG;
#endif

	// create DXGI factory
	hr = CreateDXGIFactory2(factory_flags, IID_PPV_ARGS(&dxgi_factory));
	if (FAILED(hr) && factory_flags) {
		// the dxgi debug layer is a separate optional component
		hr = CreateDXGIFactory2(0, IID_PPV_ARGS(&dxgi_factory));
	}
	if (FAILED(hr)) {
		std::string msg = "Failed to create DXGI factory, HRESULT: " + std::to_string(hr) + "\n";
		OutputDebugStringA(msg.c_str());
		throw std::runtime_error(msg);
	}

	// new DXGI factory feature for DirectX 12, cleaner than enuming all adapters
	hr = dxgi_factory->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter));
	if (FAILED(hr) || !adapter) {
		std::string msg = "Failed to enumerate adapter, HRESULT: " + std::to_string(hr) + "\n";
		OutputDebugStringA(msg.c_str());
		throw std::runtime_error(msg);
	}

	// create D3D12 device
	const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_12_1, D3D_FEATURE_LEVEL_12_0, D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
	for (auto level : levels) {
		hr = D3D12CreateDevice(adapter.Get(), level, IID_PPV_ARGS(&device));
		if (SUCCEEDED(hr)) {
			feature_level = level;
			break;
		}
	}

	if (FAILED(hr)) {
		std::string msg = "Failed to create D3D12 device, HRESULT: " + std::to_string(hr) + "\n";
		OutputDebugStringA(msg.c_str());
		throw std::runtime_error(msg);
	}

	D3D12_COMMAND_QUEUE_DESC queue_desc = {};
	queue_desc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE; // no special flags
	queue_desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT; // direct command queue

	hr = device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&cmd_queue));
	if (FAILED(hr)) {
		std::string msg = "Failed to create command queue, HRESULT: " + std::to_string(hr) + "\n";
		OutputDebugStringA(msg.c_str());
		throw std::runtime_error(msg);
	}

	const HWND hwnd = backend_desc.hwnd ? backend_desc.hwnd : m_window.handle;
	const bool composition = backend_desc.per_pixel_alpha;

	// variable refresh displays need both the swapchain flag and the present flag, and only some systems support it.
	// a composition swapchain never tears
	BOOL allow_tearing = FALSE;
	tearing_supported = !composition && SUCCEEDED(dxgi_factory->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &allow_tearing, sizeof(allow_tearing))) && allow_tearing;
	swapchain_flags = tearing_supported ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;

	DXGI_SWAP_CHAIN_DESC1 swapchain_desc = {};
	swapchain_desc.BufferCount = buffer_count; // default buffer count
	swapchain_desc.Width = m_window.width; // set the width of the swapchain
	swapchain_desc.Height = m_window.height; // set the height of the swapchain
	swapchain_desc.Format = dxgiformat; // set the format of the swapchain
	swapchain_desc.Stereo = FALSE; // no stereo rendering
	swapchain_desc.SampleDesc.Count = sample_count; // no multisampling
	swapchain_desc.SampleDesc.Quality = num_quality_levels; // no multisampling quality
	swapchain_desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; // use the swapchain for rendering
	swapchain_desc.Scaling = DXGI_SCALING_STRETCH; // stretch the swapchain to fit the window
	swapchain_desc.Flags = swapchain_flags;
	swapchain_desc.AlphaMode = composition ? DXGI_ALPHA_MODE_PREMULTIPLIED : DXGI_ALPHA_MODE_UNSPECIFIED; // the shaders output premultiplied colour
	swapchain_desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD; // use flip discard for better performance

	ComPtr<IDXGISwapChain1> swapchain1;

	const UINT64 target_bytes = swapchain_size(swapchain_desc.Width, swapchain_desc.Height);
	require_room(target_bytes);
	m_target_bytes = target_bytes;
	charge(m_target_bytes);

	if (composition) {
		hr = dxgi_factory->CreateSwapChainForComposition(cmd_queue.Get(), &swapchain_desc, nullptr, &swapchain1);

		// older systems only take flip sequential for composition
		if (FAILED(hr)) {
			swapchain_desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
			hr = dxgi_factory->CreateSwapChainForComposition(cmd_queue.Get(), &swapchain_desc, nullptr, &swapchain1);
		}
	}
	else {
		// create the swapchain for the window
		hr = dxgi_factory->CreateSwapChainForHwnd(
			cmd_queue.Get(), // command queue for the swapchain
			hwnd, // handle to the window
			&swapchain_desc, // swapchain description
			nullptr, // no additional parameters
			nullptr, // no restrict to output
			&swapchain1 // output swapchain pointer
		);
	}

	if (FAILED(hr)) {
		std::string msg = "Failed to create swapchain, HRESULT: " + std::to_string(hr) + "\n";
		OutputDebugStringA(msg.c_str());
		throw std::runtime_error(msg);
	}

	// a composition swapchain has no window for dxgi to watch
	if (!composition) {
		hr = dxgi_factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER);
		if (FAILED(hr)) {
			std::string msg = "Failed to make window association, HRESULT: " + std::to_string(hr) + "\n";
			OutputDebugStringA(msg.c_str());
			throw std::runtime_error(msg);
		}
	}

	hr = swapchain1.As(&own_swapchain);
	if (FAILED(hr)) {
		std::string msg = "Failed to query IDXGISwapChain3 from IDXGISwapChain1, HRESULT: " + std::to_string(hr) + "\n";
		OutputDebugStringA(msg.c_str());
		throw std::runtime_error(msg);
	}

	swapchain = own_swapchain.Get();

	if (composition)
		create_composition_target(hwnd);
}

// the swapchain becomes the content of a visual over the window's client area. in a window of the host it sits above any gdi
// content, in ours there is none and it lies below child windows
void c_dx12_backend::create_composition_target(HWND hwnd) {
	// d3d12 has no dxgi device to hand over, the swapchain needs none
	throw_on_failure(DCompositionCreateDevice(nullptr, IID_PPV_ARGS(&dcomp_device)), "create the DirectComposition device");
	throw_on_failure(dcomp_device->CreateTargetForHwnd(hwnd, backend_desc.hwnd != nullptr, &dcomp_target), "create the DirectComposition target");
	throw_on_failure(dcomp_device->CreateVisual(&dcomp_visual), "create the DirectComposition visual");
	throw_on_failure(dcomp_visual->SetContent(own_swapchain.Get()), "set the swapchain as the visual's content");
	throw_on_failure(dcomp_target->SetRoot(dcomp_visual.Get()), "set the root visual");
	throw_on_failure(dcomp_device->Commit(), "commit the DirectComposition tree");
}

void c_dx12_backend::create_rtv_heap() {
	D3D12_DESCRIPTOR_HEAP_DESC rtv_heap_desc = {};
	rtv_heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
	rtv_heap_desc.NumDescriptors = buffer_count;
	rtv_heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;

	rtv_heap.Reset();
	charge_descriptors(rtv_heap_desc.Type, rtv_heap_desc.NumDescriptors);
	HRESULT hr = device->CreateDescriptorHeap(&rtv_heap_desc, IID_PPV_ARGS(&rtv_heap));

	if (FAILED(hr)) {
		std::string msg = "Failed to create RTV heap, HRESULT: " + std::to_string(hr) + "\n";
		OutputDebugStringA(msg.c_str());
		throw std::runtime_error(msg);
	}

	rtv_descriptor_size = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
}

void c_dx12_backend::create_texture_heap() {
	D3D12_DESCRIPTOR_HEAP_DESC heap_desc{};
	heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
	heap_desc.NumDescriptors = max_textures;
	heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;

	charge_descriptors(heap_desc.Type, heap_desc.NumDescriptors);
	throw_on_failure(device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&srv_heap)), "create the SRV heap");

	srv_descriptor_size = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

	textures.clear();
	textures.resize(max_textures);
}

void c_dx12_backend::create_upload_objects() {
	throw_on_failure(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&upload_allocator)), "create the upload allocator");
	throw_on_failure(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, upload_allocator.Get(), nullptr, IID_PPV_ARGS(&upload_list)), "create the upload list");

	// lists are created recording, begin_upload expects a closed one
	throw_on_failure(upload_list->Close(), "close the upload list");

	throw_on_failure(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&upload_fence)), "create the upload fence");
	upload_fence_value = 0;

	upload_event.m_handle = CreateEvent(nullptr, FALSE, FALSE, nullptr);
	if (!upload_event.m_handle)
		throw std::runtime_error("Failed to create the upload fence event");
}

// everything that follows the swapchain description. only with the queue flushed and no back buffer referenced
void c_dx12_backend::create_targets() {
	DXGI_SWAP_CHAIN_DESC1 desc{};
	latch_and_throw(swapchain->GetDesc1(&desc), "get the swapchain description");

	// what the swapchain has, whatever was asked for
	if (m_contained) {
		const UINT64 bytes = swapchain_size(desc.Width, desc.Height);
		if (bytes > m_target_bytes)
			charge(bytes - m_target_bytes);
		else
			credit(m_target_bytes - bytes);
		m_target_bytes = bytes;
	}

	targets_ready = false;

	if (desc.BufferCount == 0)
		throw std::runtime_error("The swapchain reports 0 buffers");

	if (!rtv_heap || desc.BufferCount != buffer_count) {
		buffer_count = desc.BufferCount;
		create_rtv_heap();
	}

	for (size_t i = buffer_count; i < frame_resources.size(); i++)
		frame_resources[i].release();

	frame_resources.resize(buffer_count);

	for (s_frame_resource& fr : frame_resources) {
		if (!fr.command_allocator) {
			const UINT64 heap_bytes = resource_size(CD3DX12_RESOURCE_DESC::Buffer(initial_upload_size));
			require_room(heap_bytes);
			s_byte_charge bytes(*this, heap_bytes);
			fr.initialize(device, D3D12_COMMAND_LIST_TYPE_DIRECT, initial_upload_size);
			bytes.keep();
		}
	}

	// the pso bakes in the render target format
	if (!pso_triangle || desc.Format != dxgiformat || desc.SampleDesc.Count != sample_count || desc.SampleDesc.Quality != num_quality_levels) {
		dxgiformat = desc.Format;
		sample_count = desc.SampleDesc.Count;
		num_quality_levels = desc.SampleDesc.Quality;
		create_pipeline();
	}

	width = 0;
	height = 0;
	back_buffers.clear();

	// an external swapchain's buffers are acquired in begin_frame
	if (!hooked) {
		back_buffers.assign(buffer_count, nullptr);

		D3D12_CPU_DESCRIPTOR_HANDLE rtv_handle = rtv_heap->GetCPUDescriptorHandleForHeapStart();

		for (UINT i = 0; i < buffer_count; ++i) {
			HRESULT hr = swapchain->GetBuffer(i, IID_PPV_ARGS(&back_buffers[i]));
			if (FAILED(hr)) {
				back_buffers.clear();
				if (m_contained)
					latch_removal(hr, "get a back buffer");
				std::string msg = "Failed to get back buffer " + std::to_string(i) + ", HRESULT: " + std::to_string(hr) + "\n";
				OutputDebugStringA(msg.c_str());
				throw std::runtime_error(msg);
			}
			device->CreateRenderTargetView(back_buffers[i].Get(), nullptr, rtv_handle);
			rtv_handle.ptr += rtv_descriptor_size; // move to the next descriptor handle
		}
	}

	frame_index = swapchain->GetCurrentBackBufferIndex();
	target_desc = desc;
	targets_ready = true;

	// begin_frame skips a 0x0 target, the projection would divide by zero
	if (desc.Width == 0 || desc.Height == 0)
		return;

	width = desc.Width;
	height = desc.Height;

	const float fwidth = static_cast<float>(width);
	const float fheight = static_cast<float>(height);

	viewport = {
		0.0f, 0.0f,
		fwidth, fheight,
		0.0f, 1.0f
	};

	scissor_rect = {
		0l, 0l,
		static_cast<long>(width),
		static_cast<long>(height)
	};

	DirectX::XMStoreFloat4x4(&projection, DirectX::XMMatrixOrthographicOffCenterLH(
		0.0f, fwidth,
		fheight, 0.0f,
		0.0f, 1.0f
	));
}

void c_dx12_backend::wait_for_gpu() {
	flush_queue();
}

void c_dx12_backend::create_quad_geometry() {
	// persistent quad vb/ib, uploaded once
	if (quad_vb)
		return;

	auto upload_static = [&](const void* data, size_t size, ComPtr<ID3D12Resource>& out_resource) {
		// Create default heap resource
		CD3DX12_HEAP_PROPERTIES default_heap(D3D12_HEAP_TYPE_DEFAULT);
		auto desc = CD3DX12_RESOURCE_DESC::Buffer(size);
		require_room(2 * resource_size(desc)); // with its upload buffer
		s_byte_charge bytes(*this, resource_size(desc));
		latch_and_throw(device->CreateCommittedResource(&default_heap, D3D12_HEAP_FLAG_NONE, &desc,
			D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&out_resource)), "create the quad buffer");
		bytes.keep();

		// Create upload buffer
		ComPtr<ID3D12Resource> upload;
		CD3DX12_HEAP_PROPERTIES upload_heap(D3D12_HEAP_TYPE_UPLOAD);
		s_byte_charge upload_bytes(*this, resource_size(desc));
		latch_and_throw(device->CreateCommittedResource(&upload_heap, D3D12_HEAP_FLAG_NONE, &desc,
			D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&upload)), "create the quad upload buffer");

		// Copy data to upload buffer
		void* mapped = nullptr;
		latch_and_throw(upload->Map(0, nullptr, &mapped), "map the quad upload buffer");
		memcpy(mapped, data, size);
		upload->Unmap(0, nullptr);

		// Record copy command
		ID3D12GraphicsCommandList* cmd = begin_upload();
		if (!cmd)
			throw std::runtime_error("Failed to record the quad upload");

		cmd->CopyBufferRegion(out_resource.Get(), 0, upload.Get(), 0, size);

		auto barrier = CD3DX12_RESOURCE_BARRIER::Transition(out_resource.Get(),
			D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER);
		cmd->ResourceBarrier(1, &barrier);

		if (!submit_copy(out_resource, upload)) {
			if (m_copy.m_issued)
				upload_bytes.keep();
			throw std::runtime_error("Failed to upload the quad geometry");
		}
	};

	upload_static(quad_vertices, sizeof(quad_vertices), quad_vb);
	upload_static(quad_indices, sizeof(quad_indices), quad_ib);

	quad_vbv.BufferLocation = quad_vb->GetGPUVirtualAddress();
	quad_vbv.SizeInBytes = sizeof(quad_vertices);
	quad_vbv.StrideInBytes = 8;

	quad_ibv.BufferLocation = quad_ib->GetGPUVirtualAddress();
	quad_ibv.SizeInBytes = sizeof(quad_indices);
	quad_ibv.Format = DXGI_FORMAT_R16_UINT;
}

void c_dx12_backend::release_resources() {
	abandon_frame();
	targets_ready = false;

	// ResizeBuffers fails while a back buffer is referenced or still used by queued work
	if (!flush_queue() && m_contained)
		return;
	back_buffers.clear();
}

void c_dx12_backend::resize(uint32_t new_width, uint32_t new_height) {
	if (shut_down || device_lost || !swapchain)
		return;

	// 0 is the window's client size. dxgi may not pick it, the limit is asked for exactly what is created. after a refusal the
	// window can be larger than it remembers, and minimized it has no client area
	if (m_contained && (!new_width || !new_height)) {
		const c_window* const window = window_gone() ? nullptr : &m_window;
		RECT client{};
		GetClientRect(window ? window->handle : nullptr, &client);
		const bool empty = client.right <= 0 || client.bottom <= 0;
		new_width = !empty ? static_cast<uint32_t>(client.right) : window ? window->width : target_desc.Width;
		new_height = !empty ? static_cast<uint32_t>(client.bottom) : window ? window->height : target_desc.Height;
	}

	const auto rejections = m_rejections;
	resize_targets(new_width, new_height);
	if (hooked) // its owner resizes it
		return;

	// a memory limit is no failure: the old size goes on until the window gets another one. after a stop recovery asks for the
	// size, and begin_frame compares that of a caller's window, for which 0 can still get here
	if (targets_ready && width == new_width && height == new_height)
		resize_fits();
	else if (stopped() || device_lost || (targets_ready && (m_rejections != rejections || !new_width || !new_height)))
		m_resize_retry.done();
	else
		m_resize_retry.failed(new_width, new_height, GetTickCount64());
}

void c_dx12_backend::resize_targets(uint32_t new_width, uint32_t new_height) {
	// the new buffers replace the old ones, so only what they need on top is new memory. asked while everything is still in
	// place: a refusal goes on with the old size, and without targets it picks up the buffers that exist
	const UINT64 target_bytes = hooked ? 0 : swapchain_size(new_width, new_height);
	const UINT64 added_bytes = target_bytes > m_target_bytes ? target_bytes - m_target_bytes : 0;
	const bool refused = added_bytes && !stopped() && !admit(added_bytes);
	if (refused && !back_buffers.empty())
		return;

	release_resources();
	if (stopped())
		return;

	// an external swapchain was already resized by its owner
	if (!hooked && !refused) {
		s_byte_charge bytes(*this, added_bytes);
		HRESULT hr = swapchain->ResizeBuffers(buffer_count, new_width, new_height, dxgiformat, swapchain_flags);
		if (SUCCEEDED(hr)) {
			bytes.keep();
			if (target_bytes < m_target_bytes)
				credit(m_target_bytes - target_bytes);
			m_target_bytes = target_bytes;
		}

		// a refused call leaves the old buffers in place, those are picked up again below. one that really failed has lost
		// them, then there are no targets until the next resize
		if (frame_failed(hr, "resize the swapchain buffers", resize_failing()) && (device_lost || stopped()))
			return;
	}

	try {
		create_targets();
	}
	catch (const std::exception& e) {
		// frames are skipped until the next successful resize
		targets_ready = false;
		back_buffers.clear();
		width = 0;
		height = 0;
		if (m_contained)
			latch_removal(S_OK, "recreate the render targets"); // without targets no later frame would ask
		log_error((std::string("Failed to recreate the render targets: ") + e.what()).c_str(), resize_failing());
	}
}

void c_dx12_backend::create_pipeline() {
	if (!device)
		throw std::runtime_error("D3D12 device is not initialized, cannot create root signature and PSO");

	if (!shaders)
		shaders = std::make_unique<c_shader_loader>();

	shaders->initialize();

	try {
		root_sig = c_root_sig_builder(device)
			.build_safe();
	}
	catch (const std::exception& ex) {
		std::string msg = "Failed to create root signature: ";
		msg += ex.what();
		msg += "\n";
		OutputDebugStringA(msg.c_str());
		std::cerr << msg;
		throw;
	}

	if (!root_sig)
		throw std::runtime_error("Failed to create root signature (unknown reason)");

	// verify backbuffer format is valid before creating PSO
	if (dxgiformat == DXGI_FORMAT_UNKNOWN) {
		std::string msg = "Backbuffer format is unknown, cannot create PSO\n";
		OutputDebugStringA(msg.c_str());
		throw std::runtime_error(msg);
	}

	try {
		pso_triangle = create_quad_pipeline(device.Get(), root_sig.Get(), *shaders, dxgiformat, { sample_count, num_quality_levels });
	}
	catch (const std::exception& ex) {
		std::string msg = "Failed to create PSO for triangles: ";
		msg += ex.what();
		msg += "\n";
		OutputDebugStringA(msg.c_str());
		std::cerr << msg;
		throw;
	}
}

bool c_dx12_backend::frame_failed(HRESULT hr, const char* what, bool repeated) {
	if (SUCCEEDED(hr))
		return false;

	if (m_contained) {
		if (latch_removal(hr, what))
			return true;

		// a quarantined recording alone stops the frames, everything already queued can still be proven
		if (m_frame_result.terminal())
			close_latch({ context_failure::recording_failed, hr, what, 0, 0, m_frame_result.m_slot });
		else
			failed(hr, what, repeated);
		return true;
	}

	// a failed close can come from destructor-driven discard; avoid allocating diagnostics there
	if (!m_frame_result.terminal())
		failed(hr, what, repeated);

	const HRESULT reason = device ? device->GetDeviceRemovedReason() : S_OK;
	const bool removed = hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET || hr == DXGI_ERROR_DEVICE_HUNG || FAILED(reason);

	if (m_frame_result.terminal()) {
		char message[240];
		sprintf_s(message, "[flashgui] DX12: failed to %s, HRESULT: 0x%08X, GetDeviceRemovedReason: 0x%08X\n",
			what, static_cast<unsigned>(hr), static_cast<unsigned>(reason));
		OutputDebugStringA(message);
	}

	if (removed && !device_lost) {
		device_lost = true;
		m_error = FAILED(reason) ? reason : hr;
		if (auto stats = frame_stats())
			discard_gpu_samples(*stats);
		if (recording || frame_target)
			abandon_frame();

		if (!m_frame_result.terminal()) {
			char buf[96];
			sprintf_s(buf, "Device lost, GetDeviceRemovedReason: 0x%08X", static_cast<unsigned>(reason));
			log_error(buf);
		}
	}

	return true;
}

static const char* failure_name(context_failure failure) noexcept {
	switch (failure) {
	case context_failure::recording_failed: return "recording_failed";
	case context_failure::wait_setup_failed: return "wait_setup_failed";
	case context_failure::wait_timeout: return "wait_timeout";
	case context_failure::completion_unknown: return "completion_unknown";
	case context_failure::signal_failed: return "signal_failed";
	case context_failure::recovery_exhausted: return "recovery_exhausted";
	case context_failure::counter_exhausted: return "counter_exhausted";
	case context_failure::event_unknown: return "event_unknown";
	case context_failure::device_unconfirmed: return "device_unconfirmed";
	case context_failure::device_lost: return "device_lost";
	default: return "none";
	}
}

void c_dx12_backend::close_latch(s_context_failure failure) noexcept {
	if (const HRESULT reason = device->GetDeviceRemovedReason(); FAILED(reason)) {
		failure.m_failure = loss_confirmed(device.Get()) ? context_failure::device_lost : context_failure::device_unconfirmed;
		failure.m_error = reason;
	}

	if (failure.m_failure <= m_failure)
		return report_failure(failure.m_error, failure.m_stage);

	// the state comes first, closing the open list below can fail and get here again
	const bool was_final = is_final(m_failure);
	m_failure = failure.m_failure;
	m_error = failure.m_error;
	if (m_first_failure.m_failure == context_failure::none)
		m_first_failure = failure;
	m_stopped = true;
	m_uploads_stopped = m_uploads_stopped || uncertain();
	device_lost = m_failure >= context_failure::device_unconfirmed;

	targets_ready = false;
	width = 0;
	height = 0;
	if (auto stats = frame_stats(); stats && device_lost)
		discard_gpu_samples(*stats);
	abandon_frame();

	// every other stop can still end without anything left behind, shutdown pins if it does not
	if (is_final(m_failure) && !was_final)
		m_custody->pin_module();

	char message[320];
	sprintf_s(message, "[flashgui] DX12: failed to %s, the context stopped (%s, error 0x%08X, slot %d, fence %llu of %llu, %llu bytes held). %s\n",
		failure.m_stage, failure_name(failure.m_failure), static_cast<unsigned>(failure.m_error), static_cast<int>(failure.m_slot),
		failure.m_observed, failure.m_target, m_bytes, m_advice ? m_advice : recoverable() ? "Call try_recover after end_frame" : "Shut it down and initialize again");
	OutputDebugStringA(message);
}

bool c_dx12_backend::latch_removal(HRESULT hr, const char* what) noexcept {
	const bool reported = hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET || hr == DXGI_ERROR_DEVICE_HUNG ||
		hr == DXGI_ERROR_DRIVER_INTERNAL_ERROR;
	if (!reported && SUCCEEDED(device->GetDeviceRemovedReason()))
		return false;

	close_latch({ context_failure::completion_unknown, hr, what });
	return true;
}

void c_dx12_backend::latch_and_throw(HRESULT hr, const char* what) {
	if (m_contained && FAILED(hr))
		latch_removal(hr, what);
	throw_on_failure(hr, what);
}

DWORD c_dx12_backend::wait_once(const s_fence_event& event, HRESULT& error) noexcept {
	c_wait_budget& budget = *m_custody->m_budget;
	s_frame_stats* stats = frame_stats();
	c_stats_timer timer(stats ? &stats->m_gpu_wait_ns : nullptr);

	// only the time in the wait counts, a deadline would also pass while a debugger holds the process
	const auto start = std::chrono::steady_clock::now();
	const DWORD result = WaitForSingleObject(event.m_handle, budget.left());
	if (result == WAIT_FAILED)
		error = HRESULT(GetLastError());
	budget.charge(std::chrono::steady_clock::now() - start, result == WAIT_OBJECT_0);
	return result;
}

DWORD c_dx12_backend::await_wake(s_fence_event& event, s_context_failure failure) noexcept {
	const DWORD result = wait_once(event, failure.m_error);
	// after a timeout the registration stays, the wake can still come
	if (result != WAIT_TIMEOUT)
		event.woken(result == WAIT_OBJECT_0);
	if (result != WAIT_TIMEOUT && result != WAIT_OBJECT_0) {
		failure.m_failure = context_failure::event_unknown;
		close_latch(failure);
	}
	return result;
}

bool c_dx12_backend::await_wakes() noexcept {
	bool settled = true;
	each_event([&](s_fence_event& event) {
		// the first one that does not come ends it, a stopped context waits for nothing
		if (!settled || event.m_delivery == s_fence_event::delivery::idle)
			return;

		const s_context_failure failure{ context_failure::wait_timeout, S_OK, "wait for a late fence event" };
		const DWORD result = event.m_delivery == s_fence_event::delivery::registered ? await_wake(event, failure) : WAIT_FAILED;
		if (result == WAIT_TIMEOUT)
			close_latch(failure);
		settled = result == WAIT_OBJECT_0;
	});
	return settled;
}

bool c_dx12_backend::prove(ID3D12Fence* fence, UINT64 value, s_fence_event& event, const char* what, uint32_t slot) noexcept {
	s_context_failure failure{ context_failure::completion_unknown, S_OK, what, value, 0, slot };
	if (fence_proven(device.Get(), fence, value, &failure.m_observed))
		return true;

	// a passed fence without proof, or a removed device: no wake could add anything
	if (failure.m_observed >= value || FAILED(device->GetDeviceRemovedReason())) {
		close_latch(failure);
		return false;
	}

	const auto own = share_waits(); // does nothing if the call has opened one

	// the budget is used up. what is registered stays so, the wake is owed also if the fence passed just now. only the fence
	// counts, never the time
	const auto run_out = [&] {
		if (fence_proven(device.Get(), fence, value, &failure.m_observed))
			return true;

		failure.m_failure = failure.m_observed >= value ? context_failure::completion_unknown : context_failure::wait_timeout;
		close_latch(failure);
		return false;
	};

	// nothing is registered while an earlier wake is owed, it would pass for the new one
	if (event.m_delivery == s_fence_event::delivery::registered) {
		const DWORD result = await_wake(event, failure);
		if (result != WAIT_OBJECT_0)
			return result == WAIT_TIMEOUT && run_out();
	}

	failure.m_failure = context_failure::event_unknown;
	if (event.m_delivery != s_fence_event::delivery::idle) {
		close_latch(failure);
		return false;
	}

	if (!m_custody->m_budget->left())
		return run_out();

	failure.m_error = fence->SetEventOnCompletion(value, event.m_handle);
	event.registered(failure.m_error);
	if (failure.m_error != S_OK) {
		if (failure.m_error == E_OUTOFMEMORY)
			failure.m_failure = context_failure::wait_setup_failed;
		close_latch(failure);
		return false;
	}

	const DWORD result = wait_once(event, failure.m_error);
	if (result == WAIT_TIMEOUT)
		return run_out();

	const bool proven = result == WAIT_OBJECT_0 && fence_proven(device.Get(), fence, value, &failure.m_observed);
	event.woken(proven || (result == WAIT_OBJECT_0 && loss_confirmed(device.Get())));

	// a stale or early wake is not answered with another wait
	if (!proven)
		close_latch(failure);
	return proven;
}

bool c_dx12_backend::prove_slot(s_frame_resource& fr) noexcept {
	// also a slot that was never issued
	if (fr.m_fence_reserved <= fr.m_fence_done)
		return true;

	// every issue reserves a value, so a newer one than the committed value was issued and never signaled
	if (fr.m_fence_reserved != fr.fence_value) {
		close_latch({ context_failure::signal_failed, S_OK, "reuse a frame slot without a fence point", fr.m_fence_reserved, 0, frame_index });
		return false;
	}
	return prove(fr.fence.Get(), fr.fence_value, fr.fence_event, "wait for the frame fence", frame_index);
}

bool c_dx12_backend::recover() noexcept {
	if (!m_contained)
		return c_backend::recover();
	if (shut_down || device_lost)
		return false;

	if (!m_custody->owned_here()) {
		if (!std::exchange(m_thread_reported, true))
			OutputDebugStringA("[flashgui] DX12: try_recover works only on the thread that called initialize (logged once)\n");
		return false;
	}

	if (window_gone() || latch_removal(S_OK, "recover the context"))
		return false;
	if (m_failure == context_failure::none)
		return true;
	if (!recoverable())
		return false;

	// one fresh point after everything that was issued. a value whose Signal failed proves nothing, also when it arrives, and
	// the fence then still reads less than this one
	if (m_committed_issue < m_last_issue) {
		--m_attempts_left;
		HRESULT error = S_OK;
		if (!signal_upload("signal for recovery", &error)) {
			if (!m_attempts_left && recoverable())
				close_latch({ context_failure::recovery_exhausted, error, "signal for recovery" });
			return false;
		}
	}

	if (!fence_proven(device.Get(), upload_fence.Get(), m_committed_value)) {
		latch_removal(S_OK, "recover the context");
		return false;
	}

	// nothing is given back before every wake is in, a handle may not be reused while one is owed
	HRESULT error = S_OK;
	if (!settle_events(&error)) {
		bool unknown = false;
		each_event([&](const s_fence_event& event) { unknown = unknown || event.m_delivery == s_fence_event::delivery::unknown; });
		if (unknown)
			close_latch({ context_failure::event_unknown, error, "settle a fence event" });
		return false;
	}

	discharge();
	restore_targets();
	reopen_latch();
	return m_failure == context_failure::none;
}

void c_dx12_backend::discharge() noexcept {
	// the fence values stay as they are, they may never repeat
	for (s_frame_resource& fr : frame_resources)
		fr.m_fence_done = fr.m_fence_reserved;

	// a failed upload is never published, its image has to be loaded again
	if (m_copy.m_issued) {
		credit(resource_size(m_copy.m_destination->GetDesc()));
		credit(resource_size(m_copy.m_staging->GetDesc()));
		m_copy = {};
	}

	for (size_t slot = first_texture_slot; slot < textures.size(); ++slot) {
		if (m_pending_destroy[slot])
			release_texture(slot);
	}
}

void c_dx12_backend::restore_targets() noexcept {
	if (window_closed())
		return;

	if (!back_buffers.empty()) {
		width = target_desc.Width;
		height = target_desc.Height;
		targets_ready = true;
	}

	// the renderer forgets a new size even in a frame that was skipped
	if (back_buffers.empty() || m_window.width != target_desc.Width || m_window.height != target_desc.Height)
		m_window.m_needs_resize = true;
}

void c_dx12_backend::reopen_latch() noexcept {
	// a list or allocator that failed stays unusable
	const bool poisoned = m_frame_result.terminal();
	m_failure = poisoned ? context_failure::recording_failed : context_failure::none;
	m_error = poisoned ? recording_error() : S_OK;
	m_stopped = poisoned;
	m_uploads_stopped = m_upload_failure != upload_failure::none;
	m_attempts_left = m_config.m_recovery_attempts; // this stop is over, an upload can cause the next one
	if (!poisoned)
		m_first_failure = {};
}

s_context_status c_dx12_backend::status() const noexcept {
	s_context_status result = c_backend::status();
	result.m_uploads_stopped = result.m_uploads_stopped || m_upload_failure != upload_failure::none;
	if (device_lost)
		result.m_error = m_error;
	if (!m_contained)
		return result;

	result.m_failure = m_failure;
	result.m_first_failure = m_first_failure.m_failure;
	result.m_error = m_error;
	if (recoverable())
		result.m_state = m_committed_issue < m_last_issue ? context_state::recoverable : context_state::recovering;
	result.m_attempts_left = m_attempts_left;
	result.m_events = event_count();
	result.m_native_resources = resource_count();
	result.m_bytes = m_bytes;
	result.m_peak_bytes = m_peak_bytes;
	result.m_descriptor_bytes = m_descriptor_bytes;
	result.m_memory_limit = m_config.m_memory_limit;
	result.m_rejections = m_rejections;
	result.m_last_rejection = m_last_rejection;
	return result;
}

bool c_dx12_backend::counters_left(UINT64 next_value, const char* what, UINT64 issues) noexcept {
	// a frame counts an execute and a present
	if (next_value && next_value < UINT64_MAX && m_last_issue < UINT64_MAX - 1 - issues)
		return true;

	close_latch({ context_failure::counter_exhausted, S_OK, what, next_value });
	return false;
}

HRESULT s_dx12_inventory::s_gpu_sample::initialize(ID3D12Device* device, ID3D12CommandQueue* queue) noexcept {
	HRESULT hr = queue->GetTimestampFrequency(&m_frequency);
	if (FAILED(hr) || !m_frequency)
		return FAILED(hr) ? hr : E_FAIL;

	D3D12_QUERY_HEAP_DESC queries{};
	queries.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
	queries.Count = 2;
	ComPtr<ID3D12QueryHeap> heap;
	hr = device->CreateQueryHeap(&queries, IID_PPV_ARGS(&heap));
	if (FAILED(hr))
		return hr;

	const CD3DX12_HEAP_PROPERTIES props(D3D12_HEAP_TYPE_READBACK);
	const auto desc = CD3DX12_RESOURCE_DESC::Buffer(2 * sizeof(UINT64));
	ComPtr<ID3D12Resource> readback;
	hr = device->CreateCommittedResource(&props, D3D12_HEAP_FLAG_NONE, &desc,
		D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback));
	if (FAILED(hr))
		return hr;

	// persistently mapped, read only after this pair's draw fence passes
	void* mapped = nullptr;
	hr = readback->Map(0, nullptr, &mapped);
	if (FAILED(hr) || !mapped)
		return FAILED(hr) ? hr : E_FAIL;

	m_heap = std::move(heap);
	m_readback = std::move(readback);
	m_ticks = static_cast<const UINT64*>(mapped);
	return S_OK;
}

void c_dx12_backend::begin_gpu_sample(s_frame_resource& fr, s_frame_stats& stats) noexcept {
	if (frame_index >= m_gpu_samples.size() || !fr.fence)
		return;

	s_gpu_sample& sample = m_gpu_samples[frame_index];
	if (sample.m_failed)
		return;

	// an event wake alone isn't completion, and removal returns UINT64_MAX
	const UINT64 completed = fr.fence->GetCompletedValue();
	if (completed == UINT64_MAX)
		return discard_gpu_samples(stats);
	if (completed < fr.fence_value)
		return;

	// begin_frame proved this slot's committed point just now, what the pair needs has to be part of it
	if (m_contained && sample.m_fence_value && (sample.m_fence.Get() != fr.fence.Get() || sample.m_fence_value > fr.fence_value))
		return;

	if (sample.m_fence_value) {
		const UINT64 previous = sample.m_fence.Get() == fr.fence.Get() ? completed : sample.m_fence->GetCompletedValue();
		if (previous == UINT64_MAX)
			return discard_gpu_samples(stats);

		if (previous < sample.m_fence_value) {
			// a failed draw signal leaves the pair quarantined until a later queue marker passes
			if (sample.m_frame_id)
				return;
			const UINT64 uploaded = upload_fence->GetCompletedValue();
			if (uploaded == UINT64_MAX)
				return discard_gpu_samples(stats);
			if (uploaded < sample.m_next_upload)
				return;
		}

		if (sample.m_frame_id)
			resolve_gpu_sample(stats, sample.m_frame_id, sample.m_ticks[0], sample.m_ticks[1], sample.m_frequency);
		sample.m_fence_value = 0;
		sample.m_frame_id = 0;
	}

	if (!sample.m_heap) {
		const UINT64 readback_bytes = resource_size(CD3DX12_RESOURCE_DESC::Buffer(2 * sizeof(UINT64)));
		if (!admit(readback_bytes)) // the slot asks again in its next frame, end_frame counts the missing sample
			return;

		s_byte_charge bytes(*this, readback_bytes);
		const HRESULT hr = sample.initialize(device.Get(), cmd_queue.Get());
		if (FAILED(hr)) {
			OutputDebugStringA("[flashgui] DX12 timestamps unavailable for this frame slot\n");
			// removal stops the context, and after a recovery the pair can be created
			sample.m_failed = !m_contained || !latch_removal(hr, "create a timestamp pair");
			return;
		}
		bytes.keep();
	}

	if (sample.m_fence.Get() != fr.fence.Get())
		sample.m_fence = fr.fence;
	fr.command_list->EndQuery(sample.m_heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0);
	m_recording_sample = &sample;
}

void c_dx12_backend::discard_gpu_samples(s_frame_stats& stats) noexcept {
	for (s_gpu_sample& sample : m_gpu_samples) {
		if (sample.m_frame_id) {
			++stats.m_gpu_missing;
			sample.m_frame_id = 0;
		}
	}
}

void c_dx12_backend::release_gpu_samples() noexcept {
	const auto completed = [](ID3D12Fence* fence, UINT64 value) {
		const UINT64 done = fence->GetCompletedValue();
		return done != UINT64_MAX && done >= value;
	};

	for (s_gpu_sample& sample : m_gpu_samples) {
		if (sample.m_fence_value && !completed(sample.m_fence.Get(), sample.m_fence_value) &&
			!completed(upload_fence.Get(), sample.m_next_upload) && SUCCEEDED(device->GetDeviceRemovedReason())) {
			// neither the draw nor the shutdown flush proved completion on a live device
			OutputDebugStringA("[flashgui] Unknown DX12 completion at shutdown, retaining timestamp resources until process exit\n");
			sample.m_heap.Detach();
			sample.m_readback.Detach();
			sample.m_fence.Detach();
		}
		sample = {};
	}
}

// a failed Close poisons the list; also stop on either failed Reset even on a healthy device
static void quarantine_frame(c_dx12_backend& backend, s_frame_result& result, s_frame_result& last_failure,
	frame_recording failure, HRESULT hr) noexcept {
	result.m_recording = failure;
	result.m_quarantined = true;
	const char* what;
	if (failure == frame_recording::end_failed || failure == frame_recording::abandon_failed) {
		result.m_finish_error = static_cast<int32_t>(hr);
		last_failure = result;
		what = failure == frame_recording::end_failed ?
			"close the frame's command list" : "close an abandoned frame's command list";
	} else {
		result.m_reset_error = static_cast<int32_t>(hr);
		what = failure == frame_recording::allocator_reset_failed ?
			"reset the frame's command allocator" : "reset the frame's command list";
	}

	backend.targets_ready = false;
	backend.width = 0;
	backend.height = 0;
	backend.frame_target.Reset();
	backend.frame_failed(hr, what);
}

void c_dx12_backend::abandon_frame() {
	// nothing was submitted, so the back buffer is still in PRESENT
	if (recording) {
		s_frame_resource* saved = recording;
		recording = nullptr;
		m_recording_sample = nullptr;
		const HRESULT hr = saved->command_list->Close();
		if (FAILED(hr)) {
			quarantine_frame(*this, m_frame_result, m_last_finish_failure, frame_recording::abandon_failed, hr);
			return;
		}
		m_frame_result.m_recording = frame_recording::discarded;
	}

	frame_target.Reset();
}

bool c_dx12_backend::host_window_alive() {
	if (!backend_desc.hwnd)
		return true;

	if (!m_host_window_dead && !IsWindow(backend_desc.hwnd))
		m_host_window_dead = true;

	return !m_host_window_dead;
}

bool c_dx12_backend::window_empty() const noexcept {
	RECT client{};
	return IsIconic(m_window.handle) || !GetClientRect(m_window.handle, &client) || client.right <= 0 || client.bottom <= 0;
}

void c_dx12_backend::begin_frame() {
	// a frame begun but never ended, an exception between the two
	abandon_frame();
	if (!m_frame_result.terminal()) {
		const auto attempt = m_frame_result.m_attempt + 1;
		m_frame_result = {};
		m_frame_result.m_attempt = attempt;
	}

	s_frame_stats* stats = frame_stats();
	if (shut_down || device_lost || stopped()) {
		// a context that stopped for another reason still notices when its device goes
		if (m_contained && !shut_down && !device_lost)
			latch_removal(S_OK, "keep the device");

		// removal may have been detected while profiling was off
		if (stats && device_lost)
			discard_gpu_samples(*stats);
		return;
	}

	if (window_closed())
		return;

	if (!hooked && backend_desc.hwnd) {
		// the user's window, its WM_SIZE never reaches us
		RECT client{};
		if (!host_window_alive() || !GetClientRect(backend_desc.hwnd, &client))
			return;

		if (IsIconic(backend_desc.hwnd) || client.right <= 0 || client.bottom <= 0) {
			if (!m_paced)
				Sleep(10);
			return;
		}

		const uint32_t client_width = static_cast<uint32_t>(client.right);
		const uint32_t client_height = static_cast<uint32_t>(client.bottom);

		// keep drawing into the old buffers if available, without flushing the queue every frame
		if (targets_ready && client_width == width && client_height == height)
			resize_fits();
		else if (m_resize_retry.due(client_width, client_height, GetTickCount64())) {
			resize(client_width, client_height);

			if (targets_ready)
				m_window.set_size(width, height);
		}
	}
	else if (!hooked) {
		if (m_window_resized) {
			resize(m_window.width, m_window.height);
			return;
		}

		// nothing is presented while minimised, so nothing would throttle the caller's loop either
		if (window_empty()) {
			if (!m_paced)
				Sleep(10);
			return;
		}

		// no second message comes for a size that failed
		if (resize_failing() && m_resize_retry.due(m_window.width, m_window.height, GetTickCount64()))
			resize(m_window.width, m_window.height);
	}
	else if (targets_ready) {
		// nothing of the host's is held between frames, so it may have resized or replaced its buffers without
		// release_swapchain_buffers. the targets follow its description
		DXGI_SWAP_CHAIN_DESC1 desc{};
		if (frame_failed(swapchain->GetDesc1(&desc), "get the swapchain description"))
			return;

		if (memcmp(&desc, &target_desc, sizeof(desc)) != 0) {
			resize(0, 0);

			if (width != 0 && height != 0)
				m_window.set_size(width, height);
		}
	}

	if (!targets_ready || width == 0 || height == 0)
		return;

	frame_index = swapchain->GetCurrentBackBufferIndex();
	if (frame_index >= frame_resources.size())
		return;

	if (hooked) {
		if (frame_failed(swapchain->GetBuffer(frame_index, IID_PPV_ARGS(&frame_target)), "get the back buffer"))
			return;

		// rtv descriptors are read when OMSetRenderTargets is recorded, rewriting the slot every frame is fine
		device->CreateRenderTargetView(frame_target.Get(), nullptr, get_rtv_handle(frame_index));
	}
	else {
		if (frame_index >= back_buffers.size())
			return;

		frame_target = back_buffers[frame_index];
	}

	s_frame_resource& fr = frame_resources[frame_index];

	// the only stall in the ring: the frame resource about to be reused may still be on the gpu
	if (m_contained ? !prove_slot(fr) : frame_failed(fr.wait_for_gpu(stats ? &stats->m_gpu_wait_ns : nullptr), "wait for the frame fence")) {
		frame_target.Reset();
		return;
	}

	m_frame_result.m_slot = frame_index;
	if (m_contained) {
		for (const auto& heap : fr.retired_heaps)
			credit(resource_size(heap->GetDesc()));
	}

	bool allocator_reset = false;
	const HRESULT reset_hr = fr.reset(pso_triangle.Get(), allocator_reset);
	if (FAILED(reset_hr)) {
		const auto failure = allocator_reset ? frame_recording::list_reset_failed : frame_recording::allocator_reset_failed;
		quarantine_frame(*this, m_frame_result, m_last_finish_failure, failure, reset_hr);
		return;
	}

	m_frame_result.m_recording = frame_recording::recording;
	recording = &fr;
	auto& cmd = fr.command_list;
	if (stats) {
		++stats->m_pipeline_binds; // initial pso passed to Reset
		begin_gpu_sample(fr, *stats);
		if (!recording) // the pair reported removal, the latch closed this list
			return;
	}

	// texture srvs, submit picks the table per draw command
	ID3D12DescriptorHeap* heaps[] = { srv_heap.Get() };
	cmd->SetDescriptorHeaps(1, heaps);

	cmd->SetGraphicsRootSignature(root_sig.Get());
	cmd->SetGraphicsRoot32BitConstants(0, 16, &projection, 0);
	cmd->RSSetViewports(1, &viewport);
	cmd->RSSetScissorRects(1, &scissor_rect);
	if (stats)
		++stats->m_scissor_sets;

	D3D12_RESOURCE_BARRIER to_rtv = CD3DX12_RESOURCE_BARRIER::Transition(
		frame_target.Get(),
		D3D12_RESOURCE_STATE_PRESENT,
		D3D12_RESOURCE_STATE_RENDER_TARGET
	);

	cmd->ResourceBarrier(1, &to_rtv);

	auto rtv_handle = get_rtv_handle(frame_index);
	cmd->OMSetRenderTargets(1, &rtv_handle, FALSE, nullptr);

	// clear owned buffers even for empty frames; external buffers contain the host's work
	if (!hooked) {
		const float transparent[4] = { 0.f, 0.f, 0.f, 0.f };
		cmd->ClearRenderTargetView(rtv_handle, transparent, 0, nullptr);
	}
}

void c_dx12_backend::submit(const s_draw_list& list) {
	s_frame_stats* stats = frame_stats();
	if (stats)
		stats->m_dropped_instances += list.instances.size();

	if (!recording || list.instances.empty())
		return;

	s_frame_resource& fr = *recording;

	// one contiguous block for the whole stream, the commands address it through the start instance
	const size_t stride = sizeof(s_shape_instance);
	const size_t alignment = 16;
	size_t instance_count = list.instances.size();

	if (fr.remaining(alignment) < instance_count * stride) {
		// the bigger heap is used from the next push on, the old one stays alive until this frame resource is reset
		const UINT64 heap_bytes = resource_size(CD3DX12_RESOURCE_DESC::Buffer(fr.grown_size(instance_count * stride + alignment)));
		const bool admitted = admit(heap_bytes);
		HRESULT hr = E_OUTOFMEMORY;
		if (admitted) {
			s_byte_charge bytes(*this, heap_bytes);
			hr = fr.grow(device.Get(), instance_count * stride + alignment);
			if (SUCCEEDED(hr))
				bytes.keep();
		}
		if (FAILED(hr)) {
			if (admitted && frame_failed(hr, "grow the instance upload heap") && (device_lost || stopped()))
				return;

			instance_count = fr.remaining(alignment) / stride;

			if (!upload_overflow_logged) {
				upload_overflow_logged = true;
				char message[160];
				sprintf_s(message, "The instance upload heap could not grow, drawing %zu of %zu instances (logged once)",
					instance_count, list.instances.size());
				log_error(message);
			}
		}
		else if (stats) {
			++stats->m_buffer_growths;
		}
	}

	if (instance_count == 0)
		return;

	const size_t total_bytes = instance_count * stride;

	D3D12_VERTEX_BUFFER_VIEW vbv_inst = {};
	vbv_inst.BufferLocation = fr.push_bytes(list.instances.data(), total_bytes, alignment);
	vbv_inst.SizeInBytes = static_cast<UINT>(total_bytes);
	vbv_inst.StrideInBytes = static_cast<UINT>(stride);

	if (!vbv_inst.BufferLocation)
		return;

	const auto drawn_before = stats ? stats->m_drawn_instances : 0;
	if (stats)
		stats->m_upload_bytes += total_bytes;

	// quad geometry is persistent
	const s_quad_geometry geometry{ { quad_vbv, vbv_inst }, quad_ibv, srv_heap.Get(), srv_descriptor_size };

	// a destroyed texture binds the transparent one: its instances vanish, while untextured shapes sharing the
	// command still draw because they do not sample
	const auto pick_texture = [this](texture_handle texture) -> UINT {
		const bool dead = texture >= textures.size() || !textures[texture];
		return dead ? transparent_texture : texture;
	};
	replay_draw_list(fr.command_list.Get(), geometry, list, instance_count, pick_texture, stats);

	if (stats)
		stats->m_dropped_instances -= (std::min)(uint64_t(list.instances.size()), stats->m_drawn_instances - drawn_before);
}

void c_dx12_backend::end_frame() {
	if (!recording)
		return;

	if (!host_window_alive() || window_closed() || (!hooked && !backend_desc.hwnd && window_empty())) {
		abandon_frame();
		return;
	}

	s_frame_resource& fr = *recording;
	if (m_contained && !counters_left(fr.next_fence_value(), "count another frame"))
		return;
	recording = nullptr;

	auto& cmd = fr.command_list;

	//Transition and present
	D3D12_RESOURCE_BARRIER to_present = CD3DX12_RESOURCE_BARRIER::Transition(
		frame_target.Get(),
		D3D12_RESOURCE_STATE_RENDER_TARGET,
		D3D12_RESOURCE_STATE_PRESENT
	);
	cmd->ResourceBarrier(1, &to_present);

	s_gpu_sample* sample = m_recording_sample;
	if (sample) {
		cmd->EndQuery(sample->m_heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 1);
		cmd->ResolveQueryData(sample->m_heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0, 2, sample->m_readback.Get(), 0);
		m_recording_sample = nullptr;
	}

	const HRESULT close_hr = cmd->Close();
	if (FAILED(close_hr)) {
		quarantine_frame(*this, m_frame_result, m_last_finish_failure, frame_recording::end_failed, close_hr);
		return;
	}
	m_frame_result.m_recording = frame_recording::closed;

	ID3D12CommandList* cmd_lists[] = { cmd.Get() };
	cmd_queue->ExecuteCommandLists(1, cmd_lists);
	count_issue();
	m_frame_result.m_issued = true;
	s_frame_stats* stats = frame_stats();
	if (stats)
		stats->m_submitted = true;
	if (sample) {
		// retain the required values, not the last successful signals before this execution
		sample->m_fence_value = fr.next_fence_value();
		sample->m_next_upload = next_upload_value();
	}

	// the swapchain keeps its buffer alive while the gpu uses it, our reference is not needed past the submit
	frame_target.Reset();

	// begin_frame waits on this before the frame resource is reused
	const HRESULT signal_hr = fr.signal(cmd_queue.Get(), m_contained);
	const bool signaled = m_contained ? signal_hr == S_OK : SUCCEEDED(signal_hr);
	if (!signaled)
		m_frame_result.m_signal_error = static_cast<int32_t>(signal_hr);
	if (stats) {
		if (sample && signaled)
			sample->m_frame_id = stats->m_frame_id;
		else
			++stats->m_gpu_missing;
	}
	if (m_contained && !signaled)
		return close_latch({ context_failure::signal_failed, signal_hr, "signal the frame fence", fr.m_fence_reserved, 0, frame_index });
	if (frame_failed(signal_hr, "signal the frame fence"))
		return;

	if (hooked) {
		m_frame_result.m_present = frame_present::external;
		return;
	}

	UINT present_flags = 0;
	if (tearing_supported && sync_interval == 0) {
		// tearing is only allowed in windowed mode
		BOOL fullscreen = FALSE;
		if (SUCCEEDED(swapchain->GetFullscreenState(&fullscreen, nullptr)) && !fullscreen)
			present_flags |= DXGI_PRESENT_ALLOW_TEARING;
	}

	if (host_window_alive()) {
		// the device can go while the frame is open, execute and Signal may still succeed then
		if (m_contained && latch_removal(S_OK, "keep the device for Present"))
			return;

#if defined(FLASHGUI_TEST_OWNED_PIXELS)
		tests::read_owned_dx12(swapchain, device.Get(), cmd_queue.Get());
#endif
		HRESULT hr;
		{
			c_stats_timer timer(stats ? &stats->m_present_ns : nullptr);
			hr = swapchain->Present(sync_interval, present_flags);
		}
		count_issue();
		m_frame_result.m_present_hr = static_cast<int32_t>(hr);
		m_frame_result.m_present = FAILED(hr) ? frame_present::failed :
			hr == S_OK ? frame_present::presented : frame_present::other_status;
		if (stats)
			stats->m_presented = hr == S_OK;
		frame_failed(hr, "present the swapchain");
	}
}

void c_dx12_backend::post_present() {
	// begin_frame reads the index again, this only keeps it current between frames
	if (swapchain && !device_lost && !shut_down && !uncertain())
		frame_index = swapchain->GetCurrentBackBufferIndex();
}

texture_handle c_dx12_backend::create_texture(uint32_t width, uint32_t height, const uint8_t* rgba_pixels) {
	const UINT64 rejections = m_rejections;
	const texture_handle texture = add_texture(width, height, rgba_pixels);
	if (!texture && m_rejections == rejections)
		await_free();
	return texture;
}

texture_handle c_dx12_backend::add_texture(uint32_t width, uint32_t height, const uint8_t* rgba_pixels) {
	if (!rgba_pixels || width == 0 || height == 0 ||
		width > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION || height > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION) {
		std::cerr << "[flashgui] create_texture: invalid size " << width << "x" << height << " or no pixels" << std::endl;
		return 0;
	}

	if (shut_down || device_lost || uncertain())
		return 0;

	// the white and transparent textures sit below first_texture_slot
	for (uint32_t slot = first_texture_slot; slot < textures.size(); slot++) {
		if (textures[slot])
			continue;

		const texture_handle handle = static_cast<texture_handle>(slot);
		return upload_texture(handle, width, height, rgba_pixels) ? handle : 0;
	}

	std::cerr << "[flashgui] create_texture: all " << texture_capacity << " texture slots are in use" << std::endl;
	return 0;
}

void c_dx12_backend::destroy_texture(texture_handle texture) {
	if (texture < first_texture_slot || texture >= textures.size() || !textures[texture])
		return;

	// without proof the texture stays in its slot, and the renderer has already forgotten it
	if (m_contained)
		m_pending_destroy.set(texture);

	// frames in flight may still sample it, and reusing the slot rewrites its descriptor
	if (!flush_queue() && m_contained)
		return;

	if (m_contained)
		return release_texture(texture);

	textures[texture].Reset();
	++freed_textures;
}

void c_dx12_backend::release_texture(size_t slot) noexcept {
	credit(resource_size(textures[slot]->GetDesc()));
	m_pending_destroy.reset(slot);
	textures[slot].Reset();
	freed_textures += counts_free();
}

// stop only the upload pair; the fence and event still serve queue flushes
void c_dx12_backend::quarantine_upload(upload_failure failure, HRESULT hr, const char* what) noexcept {
	if (m_upload_failure != upload_failure::none)
		return;

	m_upload_failure = failure;
	m_upload_hr = hr;
	if (m_contained) {
		m_uploads_stopped = true;
		if (latch_removal(hr, what))
			return;
	}
	report_failure(hr, what);
}

bool c_dx12_backend::upload_texture(texture_handle slot, uint32_t width, uint32_t height, const uint8_t* rgba_pixels) {
	if (m_upload_failure != upload_failure::none || m_copy.m_issued)
		return false;

	D3D12_RESOURCE_DESC tex_desc = {};
	tex_desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
	tex_desc.Width = width;
	tex_desc.Height = height;
	tex_desc.DepthOrArraySize = 1;
	tex_desc.MipLevels = 1;
	tex_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	tex_desc.SampleDesc.Count = 1;
	tex_desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;

	// both together, a refusal creates neither
	if (m_contained) {
		UINT64 staging_size = 0;
		device->GetCopyableFootprints(&tex_desc, 0, 1, 0, nullptr, nullptr, nullptr, &staging_size);
		const UINT64 upload_bytes = resource_size(tex_desc) + resource_size(CD3DX12_RESOURCE_DESC::Buffer(staging_size));
		if (!admit(upload_bytes)) {
			await_room(upload_bytes);
			return false;
		}
	}

	ComPtr<ID3D12Resource> texture;
	CD3DX12_HEAP_PROPERTIES default_heap(D3D12_HEAP_TYPE_DEFAULT);
	s_byte_charge texture_bytes(*this, resource_size(tex_desc));
	if (resource_failed(device->CreateCommittedResource(&default_heap, D3D12_HEAP_FLAG_NONE, &tex_desc,
		D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&texture)), "create a texture"))
		return false;

	// a local staging buffer is enough, submit_copy waits for the copy or keeps the pair
	ComPtr<ID3D12Resource> upload;
	CD3DX12_HEAP_PROPERTIES upload_heap(D3D12_HEAP_TYPE_UPLOAD);
	auto upload_desc = CD3DX12_RESOURCE_DESC::Buffer(GetRequiredIntermediateSize(texture.Get(), 0, 1));
	s_byte_charge upload_bytes(*this, resource_size(upload_desc));
	if (resource_failed(device->CreateCommittedResource(&upload_heap, D3D12_HEAP_FLAG_NONE, &upload_desc,
		D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&upload)), "create a texture upload buffer"))
		return false;

	ID3D12GraphicsCommandList* cmd = begin_upload();
	if (!cmd)
		return false;

	D3D12_SUBRESOURCE_DATA sub{};
	sub.pData = rgba_pixels;
	sub.RowPitch = size_t(width) * 4ull;
	sub.SlicePitch = sub.RowPitch * size_t(height);

	if (!UpdateSubresources(cmd, texture.Get(), upload.Get(), 0, 0, 1, &sub)) {
		const HRESULT cleanup_hr = upload_list->Close();
		if (FAILED(cleanup_hr))
			quarantine_upload(upload_failure::cleanup_close, cleanup_hr, "close the upload list during cleanup");

		const char message[] = "[flashgui] DX12: texture update returned zero\n";
		OutputDebugStringA(message);
		return false;
	}

	auto barrier = CD3DX12_RESOURCE_BARRIER::Transition(texture.Get(),
		D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
	cmd->ResourceBarrier(1, &barrier);

	if (!submit_copy(texture, upload)) {
		if (m_copy.m_issued) {
			texture_bytes.keep();
			upload_bytes.keep();
		}
		return false;
	}

	D3D12_SHADER_RESOURCE_VIEW_DESC srv_desc{};
	srv_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	srv_desc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
	srv_desc.Texture2D.MipLevels = 1;
	srv_desc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;

	D3D12_CPU_DESCRIPTOR_HANDLE cpu = srv_heap->GetCPUDescriptorHandleForHeapStart();
	cpu.ptr += SIZE_T(slot) * srv_descriptor_size;
	device->CreateShaderResourceView(texture.Get(), &srv_desc, cpu);

	textures[slot] = texture;
	texture_bytes.keep();
	return true;
}

ID3D12GraphicsCommandList* c_dx12_backend::begin_upload() {
	if (m_upload_failure != upload_failure::none || m_copy.m_issued || uncertain())
		return nullptr;

	if (m_contained && !counters_left(next_upload_value(), "count another upload", 1))
		return nullptr;

	const HRESULT allocator_hr = upload_allocator->Reset();
	if (FAILED(allocator_hr)) {
		quarantine_upload(upload_failure::allocator_reset, allocator_hr, "reset the upload allocator");
		return nullptr;
	}

	const HRESULT list_hr = upload_list->Reset(upload_allocator.Get(), nullptr);
	if (FAILED(list_hr)) {
		quarantine_upload(upload_failure::list_reset, list_hr, "reset the upload list");
		return nullptr;
	}

	return upload_list.Get();
}

bool c_dx12_backend::end_upload() {
	if (m_upload_failure != upload_failure::none)
		return false;

	const HRESULT close_hr = upload_list->Close();
	if (FAILED(close_hr)) {
		quarantine_upload(upload_failure::normal_close, close_hr, "close the upload list");
		return false;
	}

	ID3D12CommandList* lists[] = { upload_list.Get() };
	cmd_queue->ExecuteCommandLists(1, lists);
	count_issue();
	m_copy.m_issued = m_contained;

	return signal_upload("signal the upload fence") && wait_for_upload();
}

bool c_dx12_backend::submit_copy(const ComPtr<ID3D12Resource>& destination, const ComPtr<ID3D12Resource>& staging) {
	if (m_contained)
		m_copy = { destination, staging };

	const bool copied = end_upload();
	if (copied || !m_copy.m_issued)
		m_copy = {};
	return copied;
}

void c_dx12_backend::count_issue() noexcept {
	if (++m_last_issue == 1 && m_contained)
		m_custody->m_record.m_issued = true;
}

bool c_dx12_backend::resource_failed(HRESULT hr, const char* what) {
	if (SUCCEEDED(hr))
		return false;

	return (m_contained && latch_removal(hr, what)) || failed(hr, what);
}

// only count the value once it is signalled, wait_for_upload would block forever on one that never was.
// a failed signal may still arrive, so a contained context never offers its value again
bool c_dx12_backend::signal_upload(const char* what, HRESULT* error) {
	const UINT64 value = next_upload_value();
	if (m_contained) {
		if (!counters_left(value, what))
			return false;
		m_upload_reserved = value;
	}

	const HRESULT hr = cmd_queue->Signal(upload_fence.Get(), value);
	if (m_contained) {
		if (hr != S_OK) {
			if (error)
				*error = hr;
			close_latch({ context_failure::signal_failed, hr, what, value });
			return false;
		}
		m_committed_value = value;
		m_committed_issue = m_last_issue;
	}
	else if (failed(hr, what))
		return false;

	upload_fence_value = value;
	return true;
}

bool c_dx12_backend::wait_for_upload() {
	if (m_contained)
		return prove(upload_fence.Get(), upload_fence_value, upload_event, "wait for the upload fence");

	if (!upload_fence || upload_fence->GetCompletedValue() >= upload_fence_value)
		return true;

	const HRESULT hr = upload_fence->SetEventOnCompletion(upload_fence_value, upload_event.m_handle);
	if (failed(hr, "wait for the upload fence"))
		return false;

	s_frame_stats* stats = frame_stats();
	c_stats_timer timer(stats ? &stats->m_gpu_wait_ns : nullptr);
	WaitForSingleObject(upload_event.m_handle, INFINITE);
	return true;
}

bool c_dx12_backend::flush_queue() {
	if (uncertain() || !cmd_queue || !upload_fence || !upload_event.m_handle)
		return false;

	// the queue runs in order, so this value passing means every frame fence and the last Present passed too
	return signal_upload("signal the flush fence") && wait_for_upload();
}

UINT64 c_dx12_backend::resource_size(const D3D12_RESOURCE_DESC& desc) const {
	if (!m_contained)
		return 0;

	// UINT64_MAX for a description that cannot be created either
	const UINT64 size = device->GetResourceAllocationInfo(0, 1, &desc).SizeInBytes;
	return size == UINT64_MAX ? 0 : size;
}

UINT64 c_dx12_backend::swapchain_size(UINT buffer_width, UINT buffer_height) const {
	return buffer_count * resource_size(CD3DX12_RESOURCE_DESC::Tex2D(dxgiformat, buffer_width, buffer_height, 1, 1, sample_count,
		num_quality_levels, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET));
}

void c_dx12_backend::require_room(UINT64 bytes) {
	if (!admit(bytes))
		throw std::runtime_error("A memory limit refused what the setup needs");
}

void c_dx12_backend::charge_descriptors(D3D12_DESCRIPTOR_HEAP_TYPE type, UINT count) {
	if (!m_contained)
		return;

	const UINT64 bytes = UINT64(count) * device->GetDescriptorHandleIncrementSize(type);
	require_room(bytes);
	m_descriptor_bytes += bytes;
	charge(bytes);
}

void c_dx12_backend::shutdown_contained() noexcept {
	m_advice = "It is shutting down, a later initialize frees what is left";
	abandon_frame();

	// nothing may be released while queued work still references it or a fence may still signal one of our events.
	// any thread may drain and release, only the window belongs to its owner thread. after a known failure flush_queue does
	// nothing, so everything is handed over as it is
	bool proven = !m_last_issue;
	if (!proven) {
		// ends before the handover, from then on the window's thread can finish the entry
		const auto waits = share_waits();
		proven = flush_queue() && await_wakes();
	}

	// holding a lost device would block the next one on that adapter
	const bool transfer = !proven && !loss_confirmed(device.Get());
	if (transfer)
		m_custody->pin_module(); // the window's thread reads whether that failed
	else
		release_gpu_samples();

	targets_ready = false;
	shut_down = true;
	recording = nullptr;
	m_recording_sample = nullptr;
	swapchain = nullptr;

	// a transparent window: its visual shows the swapchain, which the entry may keep. so the window loses it first. commit only
	// queues that, dwm may read the last buffer until its next frame, as it may with the swapchain of an ordinary window
	if (dcomp_target) {
		const HRESULT hr[] = { dcomp_visual ? dcomp_visual->SetContent(nullptr) : S_OK, dcomp_target->SetRoot(nullptr), dcomp_device->Commit() };
		// what they answer once the window is destroyed is not documented, and it shows nothing then
		if (!m_custody->m_record.m_destroyed && (FAILED(hr[0]) || FAILED(hr[1]) || FAILED(hr[2]))) {
			char message[160];
			sprintf_s(message, "Failed to detach the DirectComposition tree, HRESULT of content 0x%08X, root 0x%08X, commit 0x%08X",
				static_cast<unsigned>(hr[0]), static_cast<unsigned>(hr[1]), static_cast<unsigned>(hr[2]));
			log_error(message);
		}
	}
	dcomp_visual.Reset();
	dcomp_target.Reset();
	dcomp_device.Reset();

	std::exchange(m_custody, nullptr)->detach_backend(*this, transfer, m_failure);
}

void c_dx12_backend::shutdown() {
	if (shut_down)
		return;

	if (m_contained)
		return shutdown_contained();

	abandon_frame();
	targets_ready = false;

	// nothing may be released while queued work still references it
	flush_queue();
	release_gpu_samples();
	shut_down = true;

	textures.clear();
	back_buffers.clear();

	for (s_frame_resource& fr : frame_resources)
		fr.release();

	upload_event.close();

	// the window loses our visual, the window itself is the user's
	dcomp_target.Reset();
	dcomp_visual.Reset();
	dcomp_device.Reset();
}
