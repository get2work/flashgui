#include "hosted_dx12_fixture.h"
#include "test.h"
#include <d3d12sdklayers.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <exception>
#include <iostream>

namespace fgui::tests {
	namespace {
		void check_hr(HRESULT hr, const char* expression, int line) {
			if (FAILED(hr)) {
				std::printf("HRESULT 0x%08lx: %s\n", static_cast<unsigned long>(hr), expression);
				check(false, expression, __FILE__, line);
			}
		}

#define FGUI_HR(call) check_hr((call), #call, __LINE__)

		constexpr UINT view_count = 1024;
		constexpr ULONGLONG timeout_ms = 20000;
		UINT next_frame = 1;

		UINT bytes_of(const s_recording& recording) { return recording.m_layout.Footprint.RowPitch; }
	}

	bool returns(const s_hosted_result& result, hosted_status status) {
		if (result.m_status != status)
			std::printf("status %d instead of %d, error 0x%08x\n", int(result.m_status), int(status), unsigned(result.m_error));
		return result.m_status == status && bool(result) == (status == hosted_status::ok);
	}

	c_quiet::c_quiet() : m_narrow(std::cerr.rdbuf(&m_text)), m_wide(std::wcerr.rdbuf(&m_wide_text)) {}
	c_quiet::~c_quiet() {
		std::cerr.rdbuf(m_narrow);
		std::wcerr.rdbuf(m_wide);
	}

	bool dx12_layer() {
		static const bool enabled = [] {
			const c_host_scope host;
			ComPtr<ID3D12Debug> debug;
			if (FAILED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug))))
				return false;
			debug->EnableDebugLayer();
			return true;
		}();
		return enabled;
	}

	c_dx12_host::c_dx12_host(kind which) {
		auto& watch = c_dx12_watch::get();
		const c_host_scope host;
		FGUI_CHECK(dx12_layer()); // without it most of these cases would see nothing
		ComPtr<IDXGIFactory6> factory;
		ComPtr<IDXGIAdapter1> adapter;
		FGUI_HR(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)));
		if (which == kind::hardware)
			FGUI_HR(factory->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter)));
		else
			FGUI_HR(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter)));
		DXGI_ADAPTER_DESC1 desc{};
		FGUI_HR(adapter->GetDesc1(&desc));
		FGUI_CHECK(bool(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) == (which != kind::hardware));
		if (which == kind::independent) {
			// D3D12CreateDevice returns the same device for the same adapter
			ComPtr<ID3D12DeviceFactory> devices;
			ComPtr<ID3D12Debug> debug;
			if (FAILED(D3D12GetInterface(CLSID_D3D12DeviceFactory, IID_PPV_ARGS(&devices))))
				tests::check(false, "this Windows is too old for the case: its d3d12.dll has no ID3D12DeviceFactory. nothing is said about the library", __FILE__, __LINE__);
			FGUI_HR(devices->SetFlags(D3D12_DEVICE_FACTORY_FLAG_DISALLOW_STORING_NEW_DEVICE_AS_SINGLETON));
			if (SUCCEEDED(devices->GetConfigurationInterface(CLSID_D3D12Debug, IID_PPV_ARGS(&debug))))
				debug->EnableDebugLayer();
			FGUI_HR(devices->CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&m_device)));
		} else {
			FGUI_HR(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&m_device)));
		}

		const D3D12_COMMAND_QUEUE_DESC direct{ D3D12_COMMAND_LIST_TYPE_DIRECT };
		FGUI_HR(m_device->CreateCommandQueue(&direct, IID_PPV_ARGS(&m_queue)));
		FGUI_HR(m_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_fence)));
		FGUI_HR(m_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_gate)));
		const D3D12_DESCRIPTOR_HEAP_DESC views{ D3D12_DESCRIPTOR_HEAP_TYPE_RTV, view_count };
		FGUI_HR(m_device->CreateDescriptorHeap(&views, IID_PPV_ARGS(&m_views)));
		allow_message(D3D12_MESSAGE_ID_CLEARRENDERTARGETVIEW_MISMATCHINGCLEARVALUE); // our own, about speed

		const auto sample = record();
		const auto target = make_target(1, 1);
		watch.attach(m_device.Get(), native::device);
		watch.attach(m_queue.Get(), native::queue);
		watch.attach(sample.m_allocator.Get(), native::allocator);
		watch.attach(sample.m_list.Get(), native::list);
		watch.attach(m_fence.Get(), native::fence);
		watch.attach(target.m_texture.Get(), native::resource);
		FGUI_HR(sample.m_list->Close());
	}

	c_dx12_host::~c_dx12_host() {
		if (!m_queue)
			return;
		if (std::uncaught_exceptions()) {
			try {
				check();
			} catch (...) {
				std::puts("problems were found before the case failed");
			}
			c_dx12_watch::get().mute();
		}
		// nothing the queue still needs may go
		const c_host_scope host;
		m_gate->Signal(UINT64_MAX - 1);
		const auto start = GetTickCount64();
		if (m_queue->Signal(m_fence.Get(), ++m_value) == S_OK)
			while (m_fence->GetCompletedValue() < m_value && GetTickCount64() - start < timeout_ms)
				Sleep(1);
	}

	s_hosted_dx12_config c_dx12_host::config(UINT frames, DXGI_FORMAT format, UINT samples) const {
		s_hosted_dx12_config config;
		config.m_device = m_device.Get();
		config.m_frame_count = frames;
		config.m_format = format;
		config.m_sample_count = samples;
		return config;
	}

	s_hosted_dx12_frame c_dx12_host::frame(const s_recording& recording, const s_dx12_target& target, hosted_pass pass) {
		s_hosted_dx12_frame frame;
		frame.m_list = recording.m_list.Get();
		frame.m_target = target.m_view;
		frame.m_width = target.m_width;
		frame.m_height = target.m_height;
		frame.m_pass = pass;
		return frame;
	}

	bool c_dx12_host::renders(DXGI_FORMAT format, UINT samples) const {
		const c_host_scope host;
		constexpr UINT needed = D3D12_FORMAT_SUPPORT1_RENDER_TARGET | D3D12_FORMAT_SUPPORT1_BLENDABLE;
		D3D12_FEATURE_DATA_FORMAT_SUPPORT usage{ format };
		D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS levels{ format, samples };
		FGUI_HR(m_device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &usage, sizeof(usage)));
		if ((usage.Support1 & needed) != needed || samples == 1)
			return (usage.Support1 & needed) == needed;
		return (usage.Support1 & D3D12_FORMAT_SUPPORT1_MULTISAMPLE_RENDERTARGET) &&
			SUCCEEDED(m_device->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &levels, sizeof(levels))) && levels.NumQualityLevels;
	}

	s_dx12_target c_dx12_host::make_target(UINT width, UINT height, DXGI_FORMAT format, UINT samples) {
		const c_host_scope host;
		D3D12_HEAP_PROPERTIES heap{ D3D12_HEAP_TYPE_DEFAULT };
		D3D12_RESOURCE_DESC desc{};
		desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
		desc.Width = width;
		desc.Height = height;
		desc.DepthOrArraySize = desc.MipLevels = 1;
		desc.Format = format;
		desc.SampleDesc.Count = samples;
		desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
		ComPtr<ID3D12Resource> texture;
		FGUI_HR(m_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr, IID_PPV_ARGS(&texture)));
		m_objects.push_back(texture);
		return adopt(texture.Get());
	}

	s_dx12_target c_dx12_host::adopt(ID3D12Resource* texture) {
		const c_host_scope host;
		const auto desc = texture->GetDesc();
		FGUI_CHECK(m_used_views < view_count);
		s_dx12_target target;
		target.m_texture = texture;
		target.m_view = m_views->GetCPUDescriptorHandleForHeapStart();
		target.m_view.ptr += SIZE_T(m_used_views++) * m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
		m_device->CreateRenderTargetView(texture, nullptr, target.m_view);
		target.m_width = UINT(desc.Width);
		target.m_height = desc.Height;
		target.m_format = desc.Format;
		target.m_samples = desc.SampleDesc.Count;
		return target;
	}

	ComPtr<ID3D12Fence> c_dx12_host::make_fence(UINT64 value) {
		const c_host_scope host;
		ComPtr<ID3D12Fence> fence;
		FGUI_HR(m_device->CreateFence(value, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)));
		return fence;
	}

	ComPtr<IDXGISwapChain3> c_dx12_host::make_swapchain(UINT width, UINT height) {
		const c_host_scope host;
		m_windows.emplace_back(CreateWindowExW(WS_EX_NOACTIVATE, L"STATIC", nullptr, WS_POPUP, 0, 0, 96, 64, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr), DestroyWindow);
		FGUI_CHECK(m_windows.back() && !IsWindowVisible(m_windows.back().get()));
		ComPtr<IDXGIFactory4> factory;
		FGUI_HR(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)));
		DXGI_SWAP_CHAIN_DESC1 desc{};
		desc.Width = width;
		desc.Height = height;
		desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		desc.SampleDesc.Count = 1;
		desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
		desc.BufferCount = 2;
		desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
		ComPtr<IDXGISwapChain1> chain;
		ComPtr<IDXGISwapChain3> result;
		FGUI_HR(factory->CreateSwapChainForHwnd(m_queue.Get(), m_windows.back().get(), &desc, nullptr, nullptr, &chain));
		FGUI_HR(chain.As(&result));
		return result;
	}

	s_recording c_dx12_host::record(D3D12_COMMAND_LIST_TYPE type) {
		const c_host_scope host;
		s_recording recording;
		FGUI_HR(m_device->CreateCommandAllocator(type, IID_PPV_ARGS(&recording.m_allocator)));
		FGUI_HR(m_device->CreateCommandList(0, type, recording.m_allocator.Get(), nullptr, IID_PPV_ARGS(&recording.m_list)));
		m_objects.push_back(recording.m_allocator);
		m_objects.push_back(recording.m_list);
		m_open_lists.insert(recording.m_list.Get());
		return recording;
	}

	void c_dx12_host::clear(const s_recording& recording, const s_dx12_target& target, const rgba& color) {
		const c_host_scope host;
		const float values[] = { color[0] / 255.f, color[1] / 255.f, color[2] / 255.f, color[3] / 255.f };
		recording.m_list->ClearRenderTargetView(target.m_view, values, 0, nullptr);
	}

	void c_dx12_host::barrier(const s_recording& recording, ID3D12Resource* resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
		const c_host_scope host;
		D3D12_RESOURCE_BARRIER barrier{};
		barrier.Transition = { resource, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after };
		recording.m_list->ResourceBarrier(1, &barrier);
	}

	void c_dx12_host::capture(s_recording& recording, const s_dx12_target& target) {
		const c_host_scope host;
		auto desc = target.m_texture->GetDesc();
		ComPtr<ID3D12Resource> source = target.m_texture;
		const D3D12_HEAP_PROPERTIES local{ D3D12_HEAP_TYPE_DEFAULT }, back{ D3D12_HEAP_TYPE_READBACK };
		const auto state = desc.SampleDesc.Count > 1 ? D3D12_RESOURCE_STATE_RESOLVE_SOURCE : D3D12_RESOURCE_STATE_COPY_SOURCE;
		barrier(recording, target.m_texture.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, state);
		if (desc.SampleDesc.Count > 1) {
			desc.SampleDesc.Count = 1;
			desc.Alignment = 0;
			desc.Flags = D3D12_RESOURCE_FLAG_NONE;
			FGUI_HR(m_device->CreateCommittedResource(&local, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_RESOLVE_DEST, nullptr, IID_PPV_ARGS(&source)));
			m_objects.push_back(source);
			recording.m_list->ResolveSubresource(source.Get(), 0, target.m_texture.Get(), 0, desc.Format);
			barrier(recording, source.Get(), D3D12_RESOURCE_STATE_RESOLVE_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE);
		}
		D3D12_RESOURCE_DESC buffer{};
		m_device->GetCopyableFootprints(&desc, 0, 1, 0, &recording.m_layout, nullptr, nullptr, &buffer.Width);
		buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
		buffer.Height = buffer.DepthOrArraySize = buffer.MipLevels = 1;
		buffer.SampleDesc.Count = 1;
		buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
		FGUI_HR(m_device->CreateCommittedResource(&back, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&recording.m_readback)));
		m_objects.push_back(recording.m_readback);
		recording.m_format = desc.Format;
		D3D12_TEXTURE_COPY_LOCATION from{}, to{};
		from.pResource = source.Get();
		from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
		to.pResource = recording.m_readback.Get();
		to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
		to.PlacedFootprint = recording.m_layout;
		recording.m_list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
		barrier(recording, target.m_texture.Get(), state, D3D12_RESOURCE_STATE_RENDER_TARGET);
	}

	void c_dx12_host::begin_pass(const s_recording& recording, const s_dx12_target& target) {
		const c_host_scope host;
		ComPtr<ID3D12GraphicsCommandList4> list;
		FGUI_HR(recording.m_list.As(&list));
		D3D12_RENDER_PASS_RENDER_TARGET_DESC desc{};
		desc.cpuDescriptor = target.m_view;
		desc.BeginningAccess.Type = D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE_PRESERVE;
		desc.EndingAccess.Type = D3D12_RENDER_PASS_ENDING_ACCESS_TYPE_PRESERVE;
		list->BeginRenderPass(1, &desc, nullptr, D3D12_RENDER_PASS_FLAG_NONE);
	}

	void c_dx12_host::end_pass(const s_recording& recording) {
		const c_host_scope host;
		ComPtr<ID3D12GraphicsCommandList4> list;
		FGUI_HR(recording.m_list.As(&list));
		list->EndRenderPass();
	}

	void c_dx12_host::close(const s_recording& recording) {
		const c_host_scope host;
		FGUI_HR(recording.m_list->Close());
		m_open_lists.erase(recording.m_list.Get());
	}

	void c_dx12_host::execute(const std::vector<const s_recording*>& recordings, bool closed) {
		const c_host_scope host;
		std::vector<ID3D12CommandList*> lists;
		for (const auto* recording : recordings) {
			if (!closed)
				close(*recording);
			lists.push_back(recording->m_list.Get());
		}
		m_queue->ExecuteCommandLists(UINT(lists.size()), lists.data());
	}

	UINT64 c_dx12_host::signal() {
		const c_host_scope host;
		FGUI_HR(m_queue->Signal(m_fence.Get(), ++m_value));
		m_gates.push_back(m_held);
		return m_value;
	}

	UINT64 c_dx12_host::submit(const s_recording& recording) {
		execute({ &recording });
		return signal();
	}

	UINT64 c_dx12_host::hold() {
		const c_host_scope host;
		FGUI_HR(m_queue->Wait(m_gate.Get(), ++m_held));
		return m_held;
	}

	void c_dx12_host::open(UINT64 value) {
		const c_host_scope host;
		FGUI_CHECK(value <= m_held);
		if (value > m_opened)
			FGUI_HR(m_gate->Signal(m_opened = value));
	}

	void c_dx12_host::open() { open(m_held); }

	void c_dx12_host::wait(UINT64 value) {
		const c_host_scope host;
		const auto start = GetTickCount64();
		while (m_fence->GetCompletedValue() < value) {
			FGUI_CHECK(GetTickCount64() - start < timeout_ms);
			Sleep(0);
		}
	}

	void c_dx12_host::finish_work() {
		open();
		wait(signal());
	}

	void c_dx12_host::settle_work() {
		wait(UINT64(std::upper_bound(m_gates.begin(), m_gates.end(), m_opened) - m_gates.begin()));
	}

	std::vector<UINT> c_dx12_host::words(const s_recording& recording) const {
		const c_host_scope host;
		const auto& size = recording.m_layout.Footprint;
		std::vector<UINT> out(size_t(size.Width) * size.Height);
		void* data = nullptr;
		FGUI_HR(recording.m_readback->Map(0, nullptr, &data));
		for (UINT y = 0; y < size.Height; ++y)
			std::memcpy(out.data() + size_t(y) * size.Width, static_cast<const BYTE*>(data) + size_t(y) * bytes_of(recording), size.Width * sizeof(UINT));
		const D3D12_RANGE nothing{};
		recording.m_readback->Unmap(0, &nothing);
		return out;
	}

	pixels c_dx12_host::read(const s_recording& recording) const {
		const auto data = words(recording);
		FGUI_CHECK(recording.m_format == DXGI_FORMAT_R8G8B8A8_UNORM || recording.m_format == DXGI_FORMAT_B8G8R8A8_UNORM);
		pixels out(data.size());
		std::memcpy(out.data(), data.data(), data.size() * sizeof(UINT));
		if (recording.m_format == DXGI_FORMAT_B8G8R8A8_UNORM)
			for (auto& pixel : out)
				std::swap(pixel[0], pixel[2]);
		return out;
	}

	void c_dx12_host::remove_device() {
		const c_host_scope host;
		ComPtr<ID3D12Device5> device;
		FGUI_HR(m_device.As(&device));
		device->RemoveDevice();
		FGUI_CHECK(FAILED(m_device->GetDeviceRemovedReason()));
	}

	void c_dx12_host::release_queue() {
		const c_host_scope host;
		FGUI_CHECK(m_queue.Reset() == 0);
	}

	bool c_dx12_host::lost() const {
		const c_host_scope host;
		return m_device->GetDeviceRemovedReason() != S_OK;
	}

	std::vector<ULONG> c_dx12_host::references() const {
		const c_host_scope host;
		std::vector<ULONG> counts;
		const auto add = [&](IUnknown* object) {
			object->AddRef();
			counts.push_back(object->Release());
		};
		add(m_device.Get());
		add(m_queue.Get());
		add(m_fence.Get());
		add(m_views.Get());
		for (const auto& object : m_objects)
			add(object.Get());
		return counts;
	}

	void c_dx12_host::allow_message(D3D12_MESSAGE_ID id) {
		const c_host_scope host;
		ComPtr<ID3D12InfoQueue> queue;
		FGUI_HR(m_device.As(&queue));
		D3D12_INFO_QUEUE_FILTER filter{};
		filter.DenyList.NumIDs = 1;
		filter.DenyList.pIDList = &id;
		FGUI_HR(queue->AddStorageFilterEntries(&filter));
	}

	void c_dx12_host::drop_messages() {
		const c_host_scope host;
		ComPtr<ID3D12InfoQueue> queue;
		FGUI_HR(m_device.As(&queue));
		queue->ClearStoredMessages();
	}

	void c_dx12_host::check_messages() {
		const c_host_scope host;
		ComPtr<ID3D12InfoQueue> queue;
		FGUI_HR(m_device.As(&queue));
		UINT problems = 0;
		const auto count = queue->GetNumStoredMessages();
		for (UINT64 i = 0; i < count; ++i) {
			SIZE_T size = 0;
			FGUI_HR(queue->GetMessage(i, nullptr, &size));
			std::vector<BYTE> data(size);
			auto* const message = reinterpret_cast<D3D12_MESSAGE*>(data.data());
			FGUI_HR(queue->GetMessage(i, message, &size));
			if (message->Severity > D3D12_MESSAGE_SEVERITY_WARNING)
				continue;
			if (++problems <= 4)
				std::printf("D3D12 #%d: %.260s\n", int(message->ID), message->pDescription);
		}
		const bool complete = !queue->GetNumMessagesDiscardedByMessageCountLimit();
		queue->ClearStoredMessages();
		FGUI_CHECK(!problems && complete);
	}

	void c_dx12_host::check() {
		auto& watch = c_dx12_watch::get();
		watch.verify();
		if (watch.violations())
			watch.check();
		check_messages();
	}

	void c_dx12_host::finish() {
		if (!lost())
			finish_work();
		check();
		const c_host_scope host;
		m_objects.clear();
		m_views.Reset();
		m_gate.Reset();
		m_fence.Reset();
		m_queue.Reset();
		check_messages();
		m_device.Reset();
		m_windows.clear();
	}

	c_dx12_ui::c_dx12_ui(c_dx12_host& host, UINT frames, DXGI_FORMAT format, UINT samples, const s_context_config& context)
		: m_host(host), m_config(host.config(frames, format, samples)), m_context(context) {}

	c_dx12_ui::~c_dx12_ui() {
		// only the test's own exceptions get here, those of the library end inside of its calls and are judged
		if (std::uncaught_exceptions())
			c_dx12_watch::get().mute();
	}

	void c_dx12_ui::start() {
		const auto result = initialize_hosted(m_context, m_config);
		FGUI_CHECK(returns(result, hosted_status::ok) && !result.m_ticket && !result.m_uploads);
		FGUI_CHECK(m_context.get_renderer() && !m_context.get_window() && !is_window_alive(m_context) && !is_device_lost(m_context));
		FGUI_CHECK(get_render_mode(m_context) == render_mode::hosted);
		forget();
		compare_info();
	}

	bool c_dx12_ui::prepare_load() {
		size_t taken = 0;
		for (UINT i = 0; i < m_images.size(); ++i)
			taken += m_images[i].m_loaded || m_images[i].m_deferred ||
				std::any_of(m_frames.begin(), m_frames.end(), [&](const s_frame& frame) { return unresolved(frame) && frame.m_used.count(i); });
		const bool full = taken == texture_capacity;
		if (full)
			settle();
		c_dx12_watch::get().set_phase(full || m_loose ? phase::other : phase::load);
		return full;
	}

	void c_dx12_ui::finish_load() {
		auto& watch = c_dx12_watch::get();
		watch.set_phase(phase::other);
		if (watch.violations())
			std::printf("in a load or an unload ");
		watch.check();
		compare_info();
	}

	UINT c_dx12_ui::image(const rgba& color) {
		prepare_load();
		s_image image;
		image.m_color = color;
		pixels texels(16, color);
		image.m_image = renderer().load_image(texels.front().data(), 4, 4);
		std::fill(texels.begin(), texels.end(), rgba{ 9, 9, 9, 9 }); // 6.1: no longer needed
		FGUI_CHECK(image.m_image);
		m_images.push_back(image);
		finish_load();
		return UINT(m_images.size()) - 1;
	}

	UINT c_dx12_ui::font(int size) {
		prepare_load();
		s_image image;
		image.m_font = renderer().get_font(L"Verdana", size);
		FGUI_CHECK(image.m_font && renderer().measure_text("H", image.m_font).x > 0);
		m_images.push_back(image);
		finish_load();
		return UINT(m_images.size()) - 1;
	}

	void c_dx12_ui::unload(UINT index) {
		auto& image = m_images[index];
		c_dx12_watch::get().set_phase(phase::load);
		if (image.m_font)
			renderer().unload_font(image.m_font);
		else
			renderer().unload_image(image.m_image);
		image.m_loaded = false;
		image.m_deferred = m_open != none;
		finish_load();
	}

	bool c_dx12_ui::pending(UINT index) const {
		const auto& image = m_images[index];
		const bool actual = image.m_font ? is_upload_pending(m_context, image.m_font) : is_upload_pending(m_context, image.m_image);
		if (actual != (image.m_loaded && !image.m_resident))
			std::printf("image %u pending %d\n", index, actual);
		FGUI_CHECK(actual == (image.m_loaded && !image.m_resident));
		return actual;
	}

	bool c_dx12_ui::unresolved(const s_frame& frame) const {
		return frame.m_state == state::submitted || frame.m_state == state::unknown || (frame.m_state == state::recorded && frame.m_in_list);
	}

	bool c_dx12_ui::proven(const s_frame& frame) const {
		if (frame.m_state != state::submitted || frame.m_fence.Get() == m_unreadable)
			return false;
		const c_host_scope host;
		const auto passed = frame.m_fence->GetCompletedValue();
		return frame.m_value && frame.m_value <= passed && passed != UINT64_MAX && !m_host.lost();
	}

	void c_dx12_ui::resolve(s_frame& frame, bool unsent) {
		c_dx12_watch::get().resolve(frame.m_id, unsent);
		frame.m_state = state::resolved;
		const c_host_scope host;
		frame.m_fence.Reset();
	}

	bool c_dx12_ui::settle() {
		m_host.settle_work();
		c_dx12_watch::get().verify();
		bool any = false;
		for (auto& frame : m_frames)
			if (proven(frame)) {
				resolve(frame);
				any = true;
			}
		return any;
	}

	void c_dx12_ui::check_closed(const s_frame& frame) const {
		FGUI_CHECK(!frame.m_in_list || std::all_of(frame.m_lists.begin(), frame.m_lists.end(), [&](const void* list) { return m_host.closed(list); }));
	}

	void c_dx12_ui::execute(s_frame& frame) {
		for (const auto index : frame.m_copied)
			m_images[index].m_resident = true;
		c_dx12_watch::get().executed(frame.m_id);
	}

	hosted_status c_dx12_ui::blocked() const {
		return std::any_of(m_frames.begin(), m_frames.end(), [](const s_frame& frame) { return frame.m_state == state::submitted; }) ?
			hosted_status::busy : hosted_status::unreported;
	}

	UINT c_dx12_ui::blocking() const {
		return UINT(std::count_if(m_frames.begin(), m_frames.end(), [&](const s_frame& frame) { return unresolved(frame); }));
	}

	// 4.1: the counts follow every call at once, only a point that has passed waits for a call that looks at fences
	void c_dx12_ui::compare_info() {
		const auto info = get_hosted_info(m_context);
		s_hosted_info expected;
		expected.m_frame_slots = m_config.m_frame_count;
		for (const auto& frame : m_frames) {
			expected.m_unreported += frame.m_state == state::recorded;
			expected.m_in_flight += frame.m_state == state::submitted;
			expected.m_unknown += frame.m_state == state::unknown;
			expected.m_retiring_textures += frame.m_retiring && unresolved(frame);
		}
		for (UINT i = 0; i < m_images.size(); ++i) {
			const auto& image = m_images[i];
			const bool there = image.m_loaded || image.m_deferred;
			expected.m_pending_uploads += there && !image.m_resident;
			// 5.4: a draw that is missing its texture does not use it
			expected.m_retiring_textures += !there && std::any_of(m_frames.begin(), m_frames.end(), [&](const s_frame& frame) { return unresolved(frame) && frame.m_used.count(i); });
			if (!m_loose)
				(void)pending(i);
		}
		if (m_loose) {
			expected.m_pending_uploads = info.m_pending_uploads;
			expected.m_retiring_textures = info.m_retiring_textures;
		}
		const bool same = info.m_frame_slots == expected.m_frame_slots && info.m_unreported == expected.m_unreported && info.m_in_flight == expected.m_in_flight &&
			info.m_unknown == expected.m_unknown && info.m_pending_uploads == expected.m_pending_uploads && info.m_retiring_textures == expected.m_retiring_textures;
		if (!same)
			std::printf("slots, unreported, in flight, unknown, pending, retiring: %u %u %u %u %u %u instead of %u %u %u %u %u %u\n", info.m_frame_slots, info.m_unreported,
				info.m_in_flight, info.m_unknown, info.m_pending_uploads, info.m_retiring_textures, expected.m_frame_slots, expected.m_unreported, expected.m_in_flight,
				expected.m_unknown, expected.m_pending_uploads, expected.m_retiring_textures);
		FGUI_CHECK(same);
	}

	void c_dx12_ui::after(const char* call, const s_hosted_result& result, hosted_status expected) const {
		auto& watch = c_dx12_watch::get();
		watch.set_phase(phase::other);
		if (result.m_status != expected)
			std::printf("%s: ", call);
		FGUI_CHECK(returns(result, expected));
		watch.verify();
		if (watch.violations())
			std::printf("in %s ", call);
		watch.check();
	}

	s_answer c_dx12_ui::begin(const s_recording& recording, const s_dx12_target& target, hosted_pass pass, std::optional<hosted_status> other) {
		auto& watch = c_dx12_watch::get();
		settle();
		auto request = c_dx12_host::frame(recording, target, pass);
		if (target.m_format != m_config.m_format)
			request.m_format = target.m_format;
		if (target.m_samples != m_config.m_sample_count)
			request.m_sample_count = target.m_samples;
		UINT taken = 0;
		for (const auto& frame : m_frames)
			taken += frame.m_state != state::resolved;
		const auto expected = other ? *other : m_open != none ? hosted_status::frame_open : taken == m_config.m_frame_count ? blocked() : hosted_status::ok;
		watch.set_phase(phase::begin);
		s_hosted_result result;
		{
			std::optional<c_quiet> quiet;
			if (expected != hosted_status::ok)
				quiet.emplace();
			result = begin_frame_hosted(m_context, request);
		}
		after("begin", result, expected);
		FGUI_CHECK(bool(result.m_ticket) == (expected == hosted_status::ok) && !result.m_uploads && !result.m_missing_draws && !result.m_dropped_instances);
		if (expected == hosted_status::ok) {
			for (const auto& frame : m_frames)
				FGUI_CHECK(frame.m_ticket != result.m_ticket);
			s_frame frame;
			frame.m_id = next_frame++;
			frame.m_ticket = result.m_ticket;
			frame.m_native = pass == hosted_pass::native;
			frame.m_list = recording.m_list.Get();
			frame.m_target = target.m_view;
			m_frames.push_back(frame);
			m_open = UINT(m_frames.size()) - 1;
			watch.open(frame.m_id, recording.m_list.Get(), target.m_view);
		}
		compare_info();
		return result;
	}

	void c_dx12_ui::draw(UINT index, int x, int y, int width, int height) {
		s_paint paint;
		paint.m_image = index;
		paint.m_color = m_images[index].m_color;
		paint.m_x = x;
		paint.m_y = y;
		paint.m_width = width;
		paint.m_height = height;
		renderer().draw_image(m_images[index].m_image, { x, y }, { width, height });
		if (m_open != none)
			m_frames[m_open].m_paints.push_back(paint);
	}

	void c_dx12_ui::quad(const rgba& color, int x, int y, int width, int height) {
		s_paint paint;
		paint.m_color = color;
		paint.m_x = x;
		paint.m_y = y;
		paint.m_width = width;
		paint.m_height = height;
		renderer().draw_quad({ x, y }, { width, height }, { color[0] / 255.f, color[1] / 255.f, color[2] / 255.f, color[3] / 255.f });
		if (m_open != none)
			m_frames[m_open].m_paints.push_back(paint);
	}

	void c_dx12_ui::text(UINT index, int x, int y) {
		s_paint paint;
		paint.m_image = index;
		renderer().draw_text("H", { x, y }, m_images[index].m_font, { 1, 1, 1, 1 });
		if (m_open != none)
			m_frames[m_open].m_paints.push_back(paint);
	}

	void c_dx12_ui::expect_optional_refusal(UINT image) {
		FGUI_CHECK(!m_loose && m_open != none && image < m_images.size() && pending(image));
		auto& frame = m_frames[m_open];
		FGUI_CHECK(frame.m_refused == none && !frame.m_copied.count(image));
		frame.m_refused = image;
	}

	// 6.2: what it draws, or what no other unreported frame has copied
	UINT c_dx12_ui::copy_missing(s_frame& frame) {
		for (UINT i = 0; i < m_images.size(); ++i) {
			auto& image = m_images[i];
			const bool drawn = std::any_of(frame.m_paints.begin(), frame.m_paints.end(), [&](const s_paint& paint) { return paint.m_image == i; });
			if (image.m_resident || (!image.m_loaded && !image.m_deferred && !drawn) || frame.m_copied.count(i))
				continue;
			const bool elsewhere = std::any_of(m_frames.begin(), m_frames.end(), [&](const s_frame& each) { return each.m_state == state::recorded && each.m_copied.count(i); });
			if (!drawn && (elsewhere || i == frame.m_refused))
				continue;
			frame.m_copied.insert(i);
			frame.m_used.insert(i);
			frame.m_in_list = true;
		}
		return UINT(frame.m_copied.size());
	}

	void c_dx12_ui::check_calls(UINT copies, bool drawn, bool producer) const {
		const auto& watch = c_dx12_watch::get();
		const auto barriers = watch.list_calls(list_barrier) - m_calls[1];
		const auto copied = watch.list_calls(list_copy_texture) - m_calls[2];
		const auto others = watch.all_calls(native::list) - m_calls[0] - barriers - copied - (watch.list_calls(list_type) - m_calls[3]);
		const UINT expected = UINT(copies != 0) + (producer ? 2u : 0u);
		if (copied != copies || barriers != expected || (others && !drawn && !producer))
			std::printf("%u copies with %u barrier calls, %u calls that bind or draw\n", copied, barriers, others);
		FGUI_CHECK(copied == copies && barriers == expected); // one call for all copies, two for a producer
		FGUI_CHECK(!others || drawn || producer); // even an empty producer must clear
	}

	void c_dx12_ui::count_calls() {
		const auto& watch = c_dx12_watch::get();
		m_calls = { watch.all_calls(native::list), watch.list_calls(list_barrier), watch.list_calls(list_copy_texture), watch.list_calls(list_type) };
	}

	s_answer c_dx12_ui::uploads(const s_recording& recording, std::optional<s_expected> other) {
		auto& watch = c_dx12_watch::get();
		FGUI_CHECK(m_open != none);
		auto& frame = m_frames[m_open];
		{
			// it may be another list than the one for the draws
			const c_host_scope host;
			watch.open(frame.m_id, recording.m_list.Get(), frame.m_target);
		}
		watch.set_phase(phase::uploads);
		const auto before = watch.copies(frame.m_id);
		count_calls();
		const auto result = record_uploads_hosted(m_context, recording.m_list.Get());
		check_calls(watch.copies(frame.m_id) - before, false);
		auto expected = other ? *other : s_expected{ hosted_status::ok, m_loose ? result.m_uploads : copy_missing(frame) };
		after("record_uploads", result, expected.m_status);
		if (result.m_uploads)
			frame.m_lists.insert(recording.m_list.Get());
		if (m_loose && watch.copies(frame.m_id))
			frame.m_in_list = true;
		if (result.m_uploads != expected.m_uploads || watch.copies(frame.m_id) != expected.m_uploads)
			std::printf("copies: %u, really %u, expected %u\n", result.m_uploads, watch.copies(frame.m_id), expected.m_uploads);
		FGUI_CHECK(result.m_uploads == expected.m_uploads && watch.copies(frame.m_id) == expected.m_uploads);
		compare_info();
		return result;
	}

	void c_dx12_ui::expect_target(target_draws draws, bool retiring) {
		FGUI_CHECK(m_open != none && !m_loose);
		auto& frame = m_frames[m_open];
		FGUI_CHECK(!frame.m_native && !frame.m_producer);
		frame.m_producer = true;
		frame.m_retiring = retiring;
		c_dx12_watch::get().expect_target(frame.m_id, draws);
	}

	s_answer c_dx12_ui::end(std::optional<s_expected> other) {
		auto& watch = c_dx12_watch::get();
		FGUI_CHECK(m_open != none);
		auto& frame = m_frames[m_open];
		watch.open(frame.m_id, frame.m_list, frame.m_target);
		if (!m_loose && !frame.m_native && !other)
			copy_missing(frame);
		UINT missing = 0, last = none;
		for (auto& paint : frame.m_paints) {
			if (paint.m_image == none)
				continue; // joins the command before it
			paint.m_missing = !m_images[paint.m_image].m_resident && !frame.m_copied.count(paint.m_image);
			missing += paint.m_missing && paint.m_image != last;
			last = paint.m_image;
			if (!paint.m_missing)
				frame.m_used.insert(paint.m_image);
		}
		watch.set_phase(frame.m_native ? phase::native_end : phase::end);
		const auto before = watch.copies(frame.m_id);
		count_calls();
		const auto result = end_frame_hosted(m_context);
		check_calls(watch.copies(frame.m_id) - before, m_loose || !frame.m_paints.empty() || other, frame.m_producer);
		auto expected = other ? *other : s_expected{ hosted_status::ok, UINT(frame.m_copied.size()), missing };
		if (m_loose && !other)
			expected.m_uploads = result.m_uploads;
		after("end", result, expected.m_status);
		if (result.m_uploads != expected.m_uploads || result.m_missing_draws != expected.m_missing || watch.copies(frame.m_id) != expected.m_uploads)
			std::printf("copies, missing: %u %u, really %u copies, expected %u %u\n", result.m_uploads, result.m_missing_draws, watch.copies(frame.m_id), expected.m_uploads, expected.m_missing);
		FGUI_CHECK(result.m_uploads == expected.m_uploads && result.m_missing_draws == expected.m_missing && watch.copies(frame.m_id) == expected.m_uploads);
		FGUI_CHECK(result.m_ticket == frame.m_ticket);
		close_frame(frame, m_loose || expected.m_status != hosted_status::ok ? watch.recorded(frame.m_id) : frame.m_producer || !frame.m_paints.empty());
		return result;
	}

	void c_dx12_ui::ended() {
		FGUI_CHECK(m_open != none);
		auto& frame = m_frames[m_open];
		close_frame(frame, c_dx12_watch::get().recorded(frame.m_id));
	}

	void c_dx12_ui::close_frame(s_frame& frame, bool recorded) {
		frame.m_in_list = frame.m_in_list || recorded;
		if (recorded)
			frame.m_lists.insert(frame.m_list);
		frame.m_state = state::recorded;
		m_open = none;
		for (auto& image : m_images)
			image.m_deferred = false;
		if (!frame.m_in_list)
			frame.m_used.clear();
		auto& watch = c_dx12_watch::get();
		FGUI_CHECK(frame.m_in_list == watch.recorded(frame.m_id));
		watch.seal(frame.m_id);
		compare_info();
	}

	void c_dx12_ui::abandon() {
		auto& watch = c_dx12_watch::get();
		FGUI_CHECK(m_open != none);
		auto& frame = m_frames[m_open];
		frame.m_used = frame.m_copied;
		renderer().abandon_frame();
		watch.check();
		close_frame(frame, false);
	}

	s_answer c_dx12_ui::submitted(UINT index, ID3D12Fence* fence, UINT64 value) {
		settle();
		auto& frame = m_frames[index];
		auto expected = hosted_status::ok;
		if (frame.m_state == state::recording)
			expected = hosted_status::frame_open;
		else if (!fence != !value || value == UINT64_MAX)
			expected = hosted_status::invalid_argument;
		else if (frame.m_state == state::resolved || (frame.m_state == state::unknown && !fence))
			expected = hosted_status::already_reported;
		else {
			if (frame.m_state == state::recorded)
				execute(frame);
			frame.m_state = fence ? state::submitted : state::unknown;
			frame.m_value = value;
			const c_host_scope host;
			frame.m_fence = fence;
			if (!frame.m_in_list)
				resolve(frame);
		}
		const auto result = report_submitted(m_context, frame.m_ticket, fence, value);
		after("report_submitted", result, expected);
		if (expected != hosted_status::invalid_argument)
			compare_info();
		return result;
	}

	s_answer c_dx12_ui::completed(UINT index) {
		settle();
		auto& frame = m_frames[index];
		auto expected = hosted_status::ok;
		if (frame.m_state == state::recording)
			expected = hosted_status::frame_open;
		else if (frame.m_state == state::resolved || frame.m_state == state::submitted)
			expected = hosted_status::already_reported;
		else {
			check_closed(frame);
			if (frame.m_state == state::recorded)
				execute(frame);
			resolve(frame);
		}
		const auto result = report_completed(m_context, frame.m_ticket);
		after("report_completed", result, expected);
		compare_info();
		return result;
	}

	s_answer c_dx12_ui::discarded(UINT index) {
		settle();
		auto& frame = m_frames[index];
		auto expected = hosted_status::ok;
		if (frame.m_state == state::recording)
			expected = hosted_status::frame_open;
		else if (frame.m_state != state::recorded)
			expected = hosted_status::already_reported;
		else {
			check_closed(frame);
			resolve(frame, true);
		}
		const auto result = report_discarded(m_context, frame.m_ticket);
		after("report_discarded", result, expected);
		compare_info();
		return result;
	}

	s_answer c_dx12_ui::idle() {
		settle();
		auto expected = hosted_status::ok;
		if (m_open != none)
			expected = hosted_status::frame_open;
		else if (blocked() == hosted_status::busy)
			expected = hosted_status::busy;
		else
			for (auto& frame : m_frames)
				if (frame.m_state != state::resolved) {
					check_closed(frame);
					resolve(frame);
				}
		const auto result = report_idle(m_context);
		after("report_idle", result, expected);
		compare_info();
		return result;
	}

	s_answer c_dx12_ui::shutdown() {
		auto& watch = c_dx12_watch::get();
		const bool passed = settle();
		const auto expected = m_open != none ? hosted_status::frame_open : blocking() ? blocked() : hosted_status::ok;
		const auto live = watch.live_total();
		if (expected == hosted_status::ok)
			for (auto& frame : m_frames)
				resolve(frame);
		auto* const before = m_context.get_renderer();
		const auto result = shutdown_hosted(m_context);
		after("shutdown_hosted", result, expected);
		if (expected == hosted_status::ok) {
			FGUI_CHECK(!m_context.get_renderer() && !is_device_lost(m_context));
			forget();
		} else {
			FGUI_CHECK(before && m_context.get_renderer() == before && (passed || watch.live_total() == live));
			compare_info();
		}
		return result;
	}

	std::vector<UINT> c_dx12_ui::drop(bool collected) {
		settle();
		if (m_open != none) {
			auto& frame = m_frames[m_open];
			frame.m_used = frame.m_copied;
			frame.m_state = state::recorded;
			c_dx12_watch::get().seal(frame.m_id);
		}
		for (auto& frame : m_frames)
			if (collected || !unresolved(frame))
				resolve(frame);
		std::vector<UINT> kept;
		for (const auto& frame : m_frames)
			if (frame.m_state != state::resolved)
				kept.push_back(frame.m_id);
		m_context.shutdown();
		c_dx12_watch::get().check();
		FGUI_CHECK(!m_context.get_renderer() && !m_context.get_window());
		forget();
		return kept;
	}

	pixels c_dx12_ui::picture(UINT index, const rgba& background) const {
		pixels out(96 * 64, background);
		for (const auto& paint : m_frames[index].m_paints)
			for (int y = paint.m_y; !paint.m_missing && y < paint.m_y + paint.m_height; ++y)
				std::fill_n(out.begin() + y * 96 + paint.m_x, paint.m_width, paint.m_color);
		return out;
	}
}
