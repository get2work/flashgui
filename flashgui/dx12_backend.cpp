#include "pch.h"
#include "dx12_backend.h"
#include "include/flashgui.h"

using namespace fgui;

static void throw_on_failure(HRESULT hr, const char* what) {
	if (FAILED(hr)) {
		std::string msg = std::string("Failed to ") + what + ", HRESULT: " + std::to_string(hr) + "\n";
		OutputDebugStringA(msg.c_str());
		throw std::runtime_error(msg);
	}
}

// texture creation reports instead of throwing, it runs mid-frame and inside host processes
static bool failed(HRESULT hr, const char* what) {
	if (SUCCEEDED(hr))
		return false;

	std::string msg = std::string("[flashgui] Failed to ") + what + ", HRESULT: " + std::to_string(hr) + "\n";
	OutputDebugStringA(msg.c_str());
	std::cerr << msg;
	return true;
}

static void log_error(const std::string& what) {
	const std::string msg = "[flashgui] " + what + "\n";
	OutputDebugStringA(msg.c_str());
	std::cerr << msg;
}

void c_dx12_backend::initialize(IDXGISwapChain3* swapchain, ID3D12CommandQueue* cmd_queue, UINT sync_interval) {
	hooked = swapchain != nullptr;
	this->sync_interval = sync_interval;

	if (hooked) {
		// fgui::initialize resolves the queue, a swapchain is always created from one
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
}

void c_dx12_backend::create_device_and_swapchain() {
	HRESULT hr = S_OK;
	UINT factory_flags = 0;

#ifdef _DEBUG
	// only ever on the library's own device, enabling it in a host process removes the host's device
	ComPtr<ID3D12Debug> debug;
	if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) {
		debug->EnableDebugLayer();
		factory_flags |= DXGI_CREATE_FACTORY_DEBUG;
	}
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

	const HWND hwnd = backend_desc.hwnd ? backend_desc.hwnd : window->handle;
	const bool composition = backend_desc.per_pixel_alpha;

	// variable refresh displays need both the swapchain flag and the present flag, and only some systems support it.
	// a composition swapchain never tears
	BOOL allow_tearing = FALSE;
	tearing_supported = !composition && SUCCEEDED(dxgi_factory->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &allow_tearing, sizeof(allow_tearing))) && allow_tearing;
	swapchain_flags = tearing_supported ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;

	DXGI_SWAP_CHAIN_DESC1 swapchain_desc = {};
	swapchain_desc.BufferCount = buffer_count; // default buffer count
	swapchain_desc.Width = window->width; // set the width of the swapchain
	swapchain_desc.Height = window->height; // set the height of the swapchain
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

// the swapchain becomes the content of a visual over the window's client area, topmost so it sits above any gdi content
void c_dx12_backend::create_composition_target(HWND hwnd) {
	// d3d12 has no dxgi device to hand over, the swapchain needs none
	throw_on_failure(DCompositionCreateDevice(nullptr, IID_PPV_ARGS(&dcomp_device)), "create the DirectComposition device");
	throw_on_failure(dcomp_device->CreateTargetForHwnd(hwnd, TRUE, &dcomp_target), "create the DirectComposition target");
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

	upload_event = CreateEvent(nullptr, FALSE, FALSE, nullptr);
	if (!upload_event)
		throw std::runtime_error("Failed to create the upload fence event");
}

// everything that follows the swapchain description. only with the queue flushed and no back buffer referenced
void c_dx12_backend::create_targets() {
	DXGI_SWAP_CHAIN_DESC1 desc{};
	throw_on_failure(swapchain->GetDesc1(&desc), "get the swapchain description");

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
		if (!fr.command_allocator)
			fr.initialize(device, D3D12_COMMAND_LIST_TYPE_DIRECT, initial_upload_size);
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
		throw_on_failure(device->CreateCommittedResource(&default_heap, D3D12_HEAP_FLAG_NONE, &desc,
			D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&out_resource)), "create the quad buffer");

		// Create upload buffer
		ComPtr<ID3D12Resource> upload;
		CD3DX12_HEAP_PROPERTIES upload_heap(D3D12_HEAP_TYPE_UPLOAD);
		throw_on_failure(device->CreateCommittedResource(&upload_heap, D3D12_HEAP_FLAG_NONE, &desc,
			D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&upload)), "create the quad upload buffer");

		// Copy data to upload buffer
		void* mapped = nullptr;
		throw_on_failure(upload->Map(0, nullptr, &mapped), "map the quad upload buffer");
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

		if (!end_upload())
			throw std::runtime_error("Failed to upload the quad geometry");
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
	flush_queue();
	back_buffers.clear();
}

void c_dx12_backend::resize(uint32_t new_width, uint32_t new_height) {
	if (shut_down || device_lost || !swapchain)
		return;

	release_resources();

	// an external swapchain was already resized by its owner
	if (!hooked) {
		HRESULT hr = swapchain->ResizeBuffers(buffer_count, new_width, new_height, dxgiformat, swapchain_flags);

		// a failed resize leaves the old buffers in place, those are picked up again below
		if (frame_failed(hr, "resize the swapchain buffers") && device_lost)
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
		log_error(std::string("Failed to recreate the render targets: ") + e.what());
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

	std::vector<D3D12_INPUT_ELEMENT_DESC> input_layout = {
		{ "POSITION",   0, DXGI_FORMAT_R32G32_FLOAT,    0, 0,  D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,   0 },
		{ "TEXCOORD",   1, DXGI_FORMAT_R32G32_FLOAT,    1, 0,  D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, 1 },
		{ "TEXCOORD",   2, DXGI_FORMAT_R32G32_FLOAT,    1, 8,  D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, 1 },
		{ "TEXCOORD",   3, DXGI_FORMAT_R32_FLOAT,       1, 16, D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, 1 },
		{ "TEXCOORD",   4, DXGI_FORMAT_R32_FLOAT,       1, 20, D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, 1 },
		{ "TEXCOORD",   5, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 24, D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, 1 },
		{ "TEXCOORD",   6, DXGI_FORMAT_R32_UINT,        1, 40, D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, 1 },
		{ "TEXCOORD",   7, DXGI_FORMAT_R32G32B32A32_FLOAT,    1, 44, D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, 1 },
		{ "TEXCOORD",   8, DXGI_FORMAT_R32G32B32A32_FLOAT,    1, 60, D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, 1 }
	};

	static_assert(offsetof(s_shape_instance, uv) == 44 && offsetof(s_shape_instance, params) == 60 && sizeof(s_shape_instance) == 76,
		"input layout offsets have to follow s_shape_instance");

	// verify backbuffer format is valid before creating PSO
	if (dxgiformat == DXGI_FORMAT_UNKNOWN) {
		std::string msg = "Backbuffer format is unknown, cannot create PSO\n";
		OutputDebugStringA(msg.c_str());
		throw std::runtime_error(msg);
	}

	try {
		pso_triangle = c_pso_builder(device)
			.set_root_signature(root_sig.Get())
			.set_vertex_shader(shaders->get_vs_blob())
			.set_pixel_shader(shaders->get_ps_blob())
			.set_input_layout(input_layout)
			.set_rtv_format(0, dxgiformat)
			.disable_depth()
			.set_cull_none() // a mirrored image (one negative size) flips the winding, c_renderer normalises the sdf shapes' boxes
			.enable_alpha_blending(true) // <- enable premultiplied blending
			.set_primitive_topology(D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE)
			.set_dsv_format(DXGI_FORMAT_UNKNOWN)
			.set_num_render_targets(1)
			.set_sample_desc({ sample_count, num_quality_levels })
			.allow_empty_input_layout(true) // tolerate missing input layout in certain environments
			.build();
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

bool c_dx12_backend::frame_failed(HRESULT hr, const char* what) {
	if (SUCCEEDED(hr))
		return false;

	failed(hr, what);

	const HRESULT reason = device ? device->GetDeviceRemovedReason() : S_OK;
	const bool removed = hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET || hr == DXGI_ERROR_DEVICE_HUNG || FAILED(reason);

	if (removed && !device_lost) {
		device_lost = true;
		abandon_frame();

		char buf[96];
		sprintf_s(buf, "Device lost, GetDeviceRemovedReason: 0x%08X", static_cast<unsigned>(reason));
		log_error(buf);
	}

	return true;
}

void c_dx12_backend::abandon_frame() {
	// nothing was submitted, so the back buffer is still in PRESENT. the list only has to be closed for its next reset
	if (recording) {
		failed(recording->command_list->Close(), "close an abandoned frame's command list");
		recording = nullptr;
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

void c_dx12_backend::begin_frame() {
	// a frame begun but never ended, an exception between the two
	abandon_frame();

	if (shut_down || device_lost)
		return;

	if (!hooked && backend_desc.hwnd) {
		// the user's window, its WM_SIZE never reaches us
		RECT client{};
		if (!host_window_alive() || !GetClientRect(backend_desc.hwnd, &client))
			return;

		if (IsIconic(backend_desc.hwnd) || client.right <= 0 || client.bottom <= 0) {
			Sleep(10);
			return;
		}

		const uint32_t client_width = static_cast<uint32_t>(client.right);
		const uint32_t client_height = static_cast<uint32_t>(client.bottom);

		if (client_width != m_resize_width || client_height != m_resize_height) {
			m_resize_width = client_width;
			m_resize_height = client_height;
			m_resize_delay = 0;
			m_resize_retry_at = 0;
		}

		if ((!targets_ready || client_width != width || client_height != height) && GetTickCount64() >= m_resize_retry_at) {
			resize(client_width, client_height);

			if (window && targets_ready)
				window->set_size(width, height);

			// keep drawing into the old buffers if available, without flushing the queue every frame
			if (!targets_ready || client_width != width || client_height != height) {
				m_resize_delay = m_resize_delay ? (std::min)(m_resize_delay * 2, 1000UL) : 50;
				m_resize_retry_at = GetTickCount64() + m_resize_delay;
			}
		}
	}
	else if (!hooked) {
		if (window->needs_resize()) {
			resize(window->width, window->height);
			return;
		}

		// nothing is presented while minimised, so nothing would throttle the caller's loop either
		if (IsIconic(window->handle)) {
			Sleep(10);
			return;
		}
	}
	else if (targets_ready) {
		// nothing of the host's is held between frames, so it may have resized or replaced its buffers without
		// release_swapchain_buffers. the targets follow its description
		DXGI_SWAP_CHAIN_DESC1 desc{};
		if (frame_failed(swapchain->GetDesc1(&desc), "get the swapchain description"))
			return;

		if (memcmp(&desc, &target_desc, sizeof(desc)) != 0) {
			resize(0, 0);

			if (window && width != 0 && height != 0)
				window->set_size(width, height);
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
	if (frame_failed(fr.wait_for_gpu(), "wait for the frame fence") ||
		frame_failed(fr.reset(pso_triangle.Get()), "reset the frame's command list")) {
		frame_target.Reset();
		return;
	}

	recording = &fr;
	auto& cmd = fr.command_list;

	// texture srvs, submit picks the table per draw command
	ID3D12DescriptorHeap* heaps[] = { srv_heap.Get() };
	cmd->SetDescriptorHeaps(1, heaps);

	cmd->SetGraphicsRootSignature(root_sig.Get());
	cmd->SetGraphicsRoot32BitConstants(0, 16, &projection, 0);
	cmd->RSSetViewports(1, &viewport);
	cmd->RSSetScissorRects(1, &scissor_rect);

	D3D12_RESOURCE_BARRIER to_rtv = CD3DX12_RESOURCE_BARRIER::Transition(
		frame_target.Get(),
		D3D12_RESOURCE_STATE_PRESENT,
		D3D12_RESOURCE_STATE_RENDER_TARGET
	);

	cmd->ResourceBarrier(1, &to_rtv);

	auto rtv_handle = get_rtv_handle(frame_index);
	cmd->OMSetRenderTargets(1, &rtv_handle, FALSE, nullptr);

	// nothing else draws into the user's window, and with per_pixel_alpha what is not drawn shows what lies under it
	if (backend_desc.hwnd) {
		const float transparent[4] = { 0.f, 0.f, 0.f, 0.f };
		cmd->ClearRenderTargetView(rtv_handle, transparent, 0, nullptr);
	}
}

void c_dx12_backend::submit(const s_draw_list& list) {
	if (!recording || list.instances.empty())
		return;

	s_frame_resource& fr = *recording;
	auto& cmd = fr.command_list;

	// one contiguous block for the whole stream, the commands address it through the start instance
	const size_t stride = sizeof(s_shape_instance);
	const size_t alignment = 16;
	size_t instance_count = list.instances.size();

	if (fr.remaining(alignment) < instance_count * stride) {
		// the bigger heap is used from the next push on, the old one stays alive until this frame resource is reset
		HRESULT hr = fr.grow(device.Get(), instance_count * stride + alignment);
		if (FAILED(hr)) {
			if (frame_failed(hr, "grow the instance upload heap") && device_lost)
				return;

			instance_count = fr.remaining(alignment) / stride;

			if (!upload_overflow_logged) {
				upload_overflow_logged = true;
				log_error("The instance upload heap could not grow, drawing " + std::to_string(instance_count) + " of " +
					std::to_string(list.instances.size()) + " instances (logged once)");
			}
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

	// Quad geometry is persistent
	D3D12_VERTEX_BUFFER_VIEW vbvs[2] = { quad_vbv, vbv_inst };
	cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	cmd->IASetIndexBuffer(&quad_ibv);
	cmd->IASetVertexBuffers(0, 2, vbvs);

	// commands replay in submission order, the srv table and scissor are only set when they change
	bool first = true;
	texture_handle bound_texture = 0;
	s_rect bound_scissor;

	for (const s_draw_cmd& draw : list.cmds) {
		if (draw.instance_count == 0)
			continue;

		// instances dropped because the heap could not grow
		if (draw.first_instance >= instance_count)
			continue;

		const UINT draw_count = static_cast<UINT>((std::min)(size_t(draw.instance_count), instance_count - draw.first_instance));

		// a destroyed texture binds the transparent one: its instances vanish, while untextured shapes sharing the
		// command still draw because they do not sample
		const bool dead = draw.texture >= textures.size() || !textures[draw.texture];
		const texture_handle texture = dead ? transparent_texture : draw.texture;

		if (first || texture != bound_texture) {
			cmd->SetGraphicsRootDescriptorTable(1, get_texture_srv(texture));
			bound_texture = texture;
		}

		if (first || draw.scissor != bound_scissor) {
			const D3D12_RECT rect = { draw.scissor.left, draw.scissor.top, draw.scissor.right, draw.scissor.bottom };
			cmd->RSSetScissorRects(1, &rect);
			bound_scissor = draw.scissor;
		}

		first = false;
		cmd->DrawIndexedInstanced(6, draw_count, 0, 0, draw.first_instance);
	}
}

void c_dx12_backend::end_frame() {
	if (!recording)
		return;

	if (!host_window_alive()) {
		abandon_frame();
		return;
	}

	s_frame_resource& fr = *recording;
	recording = nullptr;

	auto& cmd = fr.command_list;

	//Transition and present
	D3D12_RESOURCE_BARRIER to_present = CD3DX12_RESOURCE_BARRIER::Transition(
		frame_target.Get(),
		D3D12_RESOURCE_STATE_RENDER_TARGET,
		D3D12_RESOURCE_STATE_PRESENT
	);
	cmd->ResourceBarrier(1, &to_present);

	if (frame_failed(cmd->Close(), "close the frame's command list")) {
		frame_target.Reset();
		return;
	}

	ID3D12CommandList* cmd_lists[] = { cmd.Get() };
	cmd_queue->ExecuteCommandLists(1, cmd_lists);

	// the swapchain keeps its buffer alive while the gpu uses it, our reference is not needed past the submit
	frame_target.Reset();

	// begin_frame waits on this before the frame resource is reused
	if (frame_failed(fr.signal(cmd_queue.Get()), "signal the frame fence"))
		return;

	if (hooked)
		return;

	UINT present_flags = 0;
	if (tearing_supported && sync_interval == 0) {
		// tearing is only allowed in windowed mode
		BOOL fullscreen = FALSE;
		if (SUCCEEDED(swapchain->GetFullscreenState(&fullscreen, nullptr)) && !fullscreen)
			present_flags |= DXGI_PRESENT_ALLOW_TEARING;
	}

	if (host_window_alive())
		frame_failed(swapchain->Present(sync_interval, present_flags), "present the swapchain");
}

void c_dx12_backend::post_present() {
	// begin_frame reads the index again, this only keeps it current between frames
	if (swapchain && !device_lost && !shut_down)
		frame_index = swapchain->GetCurrentBackBufferIndex();
}

texture_handle c_dx12_backend::create_texture(uint32_t width, uint32_t height, const uint8_t* rgba_pixels) {
	if (!rgba_pixels || width == 0 || height == 0 ||
		width > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION || height > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION) {
		std::cerr << "[flashgui] create_texture: invalid size " << width << "x" << height << " or no pixels" << std::endl;
		return 0;
	}

	if (shut_down || device_lost)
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

	// frames in flight may still sample it, and reusing the slot rewrites its descriptor
	flush_queue();
	textures[texture].Reset();
	++freed_textures;
}

bool c_dx12_backend::upload_texture(texture_handle slot, uint32_t width, uint32_t height, const uint8_t* rgba_pixels) {
	D3D12_RESOURCE_DESC tex_desc = {};
	tex_desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
	tex_desc.Width = width;
	tex_desc.Height = height;
	tex_desc.DepthOrArraySize = 1;
	tex_desc.MipLevels = 1;
	tex_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	tex_desc.SampleDesc.Count = 1;
	tex_desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;

	ComPtr<ID3D12Resource> texture;
	CD3DX12_HEAP_PROPERTIES default_heap(D3D12_HEAP_TYPE_DEFAULT);
	if (failed(device->CreateCommittedResource(&default_heap, D3D12_HEAP_FLAG_NONE, &tex_desc,
		D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&texture)), "create a texture"))
		return false;

	// a local staging buffer is enough, end_upload waits for the copy
	ComPtr<ID3D12Resource> upload;
	CD3DX12_HEAP_PROPERTIES upload_heap(D3D12_HEAP_TYPE_UPLOAD);
	auto upload_desc = CD3DX12_RESOURCE_DESC::Buffer(GetRequiredIntermediateSize(texture.Get(), 0, 1));
	if (failed(device->CreateCommittedResource(&upload_heap, D3D12_HEAP_FLAG_NONE, &upload_desc,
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
		failed(E_FAIL, "record a texture upload");
		upload_list->Close();
		return false;
	}

	auto barrier = CD3DX12_RESOURCE_BARRIER::Transition(texture.Get(),
		D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
	cmd->ResourceBarrier(1, &barrier);

	if (!end_upload())
		return false;

	D3D12_SHADER_RESOURCE_VIEW_DESC srv_desc{};
	srv_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	srv_desc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
	srv_desc.Texture2D.MipLevels = 1;
	srv_desc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;

	D3D12_CPU_DESCRIPTOR_HANDLE cpu = srv_heap->GetCPUDescriptorHandleForHeapStart();
	cpu.ptr += SIZE_T(slot) * srv_descriptor_size;
	device->CreateShaderResourceView(texture.Get(), &srv_desc, cpu);

	textures[slot] = texture;
	return true;
}

D3D12_GPU_DESCRIPTOR_HANDLE c_dx12_backend::get_texture_srv(texture_handle texture) const {
	D3D12_GPU_DESCRIPTOR_HANDLE gpu = srv_heap->GetGPUDescriptorHandleForHeapStart();
	gpu.ptr += UINT64(texture) * srv_descriptor_size;
	return gpu;
}

ID3D12GraphicsCommandList* c_dx12_backend::begin_upload() {
	// end_upload waited for the previous copy, so the allocator is free again
	if (failed(upload_allocator->Reset(), "reset the upload allocator") ||
		failed(upload_list->Reset(upload_allocator.Get(), nullptr), "reset the upload list"))
		return nullptr;

	return upload_list.Get();
}

bool c_dx12_backend::end_upload() {
	if (failed(upload_list->Close(), "close the upload list"))
		return false;

	ID3D12CommandList* lists[] = { upload_list.Get() };
	cmd_queue->ExecuteCommandLists(1, lists);

	// only count the value once it is signalled, wait_for_upload would block forever on one that never was
	if (failed(cmd_queue->Signal(upload_fence.Get(), upload_fence_value + 1), "signal the upload fence"))
		return false;

	++upload_fence_value;
	return wait_for_upload();
}

bool c_dx12_backend::wait_for_upload() {
	if (!upload_fence || upload_fence->GetCompletedValue() >= upload_fence_value)
		return true;

	if (failed(upload_fence->SetEventOnCompletion(upload_fence_value, upload_event), "wait for the upload fence"))
		return false;

	WaitForSingleObject(upload_event, INFINITE);
	return true;
}

bool c_dx12_backend::flush_queue() {
	if (!cmd_queue || !upload_fence || !upload_event)
		return false;

	// the queue runs in order, so this value passing means every frame fence and the last Present passed too
	if (failed(cmd_queue->Signal(upload_fence.Get(), upload_fence_value + 1), "signal the flush fence"))
		return false;

	++upload_fence_value;
	return wait_for_upload();
}

void c_dx12_backend::shutdown() {
	if (shut_down)
		return;

	abandon_frame();
	targets_ready = false;

	// nothing may be released while queued work still references it
	flush_queue();
	shut_down = true;

	textures.clear();
	back_buffers.clear();

	for (s_frame_resource& fr : frame_resources)
		fr.release();

	if (upload_event) {
		CloseHandle(upload_event);
		upload_event = nullptr;
	}

	// the window loses our visual, the window itself is the user's
	dcomp_target.Reset();
	dcomp_visual.Reset();
	dcomp_device.Reset();
}
