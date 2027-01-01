#include "pch.h"
#include "include/flashgui_dx11.h"
#include "frame_pacer.h"
#include "resources.h"
#include "dx11_backend.h"

using namespace fgui;

#if defined(FLASHGUI_TEST_OWNED_PIXELS)
namespace fgui::tests {
	void read_owned_dx11(IDXGISwapChain* swapchain);
}
#endif

void c_dx11_backend::initialize(HWND hwnd, UINT buffer_count, bool per_pixel_alpha, IDXGISwapChain* external) {
	if (m_device)
		throw std::runtime_error("DX11: backend is already initialized");
	if (!IsWindow(hwnd))
		throw std::runtime_error("DX11: initialization needs a valid window");

	m_hwnd = hwnd;
	m_device_lost = false;
	m_targets_released = false;
	try {
		if (external) {
			throw_on_failure(external->GetDevice(IID_PPV_ARGS(&m_device)), "get the swapchain's D3D11 device");
			m_device->GetImmediateContext(&m_immediate);
			m_swapchain = external;
		} else {
			create_owned_swapchain(buffer_count, per_pixel_alpha);
		}

		if (m_device->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_0)
			throw std::runtime_error("DX11: SM5 rendering needs feature level 11_0 or higher");
		throw_on_failure(m_device->CreateDeferredContext(0, &m_deferred), "create the deferred context");
		const D3D11_QUERY_DESC completion_desc{ D3D11_QUERY_EVENT, 0 };
		throw_on_failure(m_device->CreateQuery(&completion_desc, &m_completion_query), "create the GPU completion query");
		create_pipeline();

		const uint8_t white[4] = { 255, 255, 255, 255 };
		const uint8_t transparent[4] = {};
		throw_on_failure(upload_texture(white_texture, 1, 1, white), "create the white texture");
		throw_on_failure(upload_texture(transparent_texture, 1, 1, transparent), "create the transparent texture");

		ComPtr<ID3D11RenderTargetView> target;
		s_target_size size;
		throw_on_failure(make_target(target, size), "create the back buffer view");
		if (m_owned_swapchain)
			m_buffer_size = size;
		set_target_size(get_client_size().empty() ? s_target_size{} : size);
	} catch (...) {
		shutdown();
		throw;
	}
}

void c_dx11_backend::create_owned_swapchain(UINT buffer_count, bool per_pixel_alpha) {
	if (buffer_count < 2 || buffer_count > DXGI_MAX_SWAP_CHAIN_BUFFERS)
		throw std::runtime_error("DX11: an owned flip swapchain needs 2 to 16 buffers");

	auto create_device = [&](D3D_DRIVER_TYPE driver) {
		const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
		return D3D11CreateDevice(nullptr, driver, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
			&level, 1, D3D11_SDK_VERSION, &m_device, nullptr, &m_immediate);
	};
	if (FAILED(create_device(D3D_DRIVER_TYPE_HARDWARE)))
		throw_on_failure(create_device(D3D_DRIVER_TYPE_WARP), "create a D3D11 device");

	ComPtr<IDXGIDevice> dxgi_device;
	ComPtr<IDXGIAdapter> adapter;
	ComPtr<IDXGIFactory2> factory;
	throw_on_failure(m_device.As(&dxgi_device), "get the DXGI device");
	throw_on_failure(dxgi_device->GetAdapter(&adapter), "get the DXGI adapter");
	throw_on_failure(adapter->GetParent(IID_PPV_ARGS(&factory)), "get the DXGI factory");

	ComPtr<IDXGIFactory5> factory5;
	BOOL allow_tearing = FALSE;
	if (!per_pixel_alpha && SUCCEEDED(factory.As(&factory5)) &&
		SUCCEEDED(factory5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &allow_tearing, sizeof(allow_tearing))) && allow_tearing)
		m_swapchain_flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;

	const auto size = get_client_size();
	DXGI_SWAP_CHAIN_DESC1 desc{};
	desc.Width = (std::max)(size.width, 1u);
	desc.Height = (std::max)(size.height, 1u);
	desc.Format = per_pixel_alpha ? DXGI_FORMAT_B8G8R8A8_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM;
	desc.SampleDesc.Count = 1;
	desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
	desc.BufferCount = buffer_count;
	desc.Scaling = DXGI_SCALING_STRETCH;
	desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
	desc.AlphaMode = per_pixel_alpha ? DXGI_ALPHA_MODE_PREMULTIPLIED : DXGI_ALPHA_MODE_UNSPECIFIED;
	desc.Flags = m_swapchain_flags;

	if (per_pixel_alpha) {
		throw_on_failure(factory->CreateSwapChainForComposition(m_device.Get(), &desc, nullptr, &m_owned_swapchain), "create the composition swapchain");
		throw_on_failure(DCompositionCreateDevice(dxgi_device.Get(), IID_PPV_ARGS(&m_dcomp_device)), "create the DirectComposition device");
		// above gdi content of the host's window. ours has none, and the picture lies below its child windows
		throw_on_failure(m_dcomp_device->CreateTargetForHwnd(m_hwnd, mode() != render_mode::standalone, &m_dcomp_target), "create the DirectComposition target");
		throw_on_failure(m_dcomp_device->CreateVisual(&m_dcomp_visual), "create the DirectComposition visual");
		throw_on_failure(m_dcomp_visual->SetContent(m_owned_swapchain.Get()), "set the composition swapchain content");
		throw_on_failure(m_dcomp_target->SetRoot(m_dcomp_visual.Get()), "set the root visual");
		throw_on_failure(m_dcomp_device->Commit(), "commit the composition tree");
	} else {
		throw_on_failure(factory->CreateSwapChainForHwnd(m_device.Get(), m_hwnd, &desc, nullptr, nullptr, &m_owned_swapchain), "create the window swapchain");
		throw_on_failure(factory->MakeWindowAssociation(m_hwnd, DXGI_MWA_NO_ALT_ENTER), "make the window association");
	}
	m_swapchain = m_owned_swapchain.Get();
}

HRESULT c_dx11_backend::make_target(ComPtr<ID3D11RenderTargetView>& target, s_target_size& size) const {
	// d3d11 uses buffer 0 even for flip model; the runtime rotates the buffers on present.
	ComPtr<ID3D11Texture2D> buffer;
	HRESULT hr = m_swapchain->GetBuffer(0, IID_PPV_ARGS(&buffer));
	if (FAILED(hr))
		return hr;

	D3D11_TEXTURE2D_DESC desc{};
	buffer->GetDesc(&desc);
	size = { desc.Width, desc.Height };
	return m_device->CreateRenderTargetView(buffer.Get(), nullptr, &target);
}

c_dx11_backend::s_target_size c_dx11_backend::get_client_size() const {
	RECT rect{};
	if (!GetClientRect(m_hwnd, &rect) || IsIconic(m_hwnd) || rect.right <= 0 || rect.bottom <= 0)
		return {};

	return { static_cast<UINT>(rect.right), static_cast<UINT>(rect.bottom) };
}

void c_dx11_backend::set_target_size(s_target_size size) {
	m_width = size.width;
	m_height = size.height;
}

bool c_dx11_backend::frame_failed(HRESULT hr, const char* what, bool tell) {
	if (SUCCEEDED(hr))
		return false;

	char message[240];
	sprintf_s(message, "[flashgui] DX11: failed to %s, HRESULT: 0x%08X\n", what, static_cast<unsigned>(hr));
	OutputDebugStringA(message);
	if (tell)
		std::cerr << message;

	if (!m_device_lost && (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET || hr == DXGI_ERROR_DEVICE_HUNG ||
		(m_device && FAILED(m_device->GetDeviceRemovedReason())))) {
		m_device_lost = true;
		if (auto stats = frame_stats()) {
			stats->m_gpu_missing += m_gpu_timing.m_pending;
			m_gpu_timing.m_pending = 0;
		}
		set_target_size({});
		abandon_frame();
	}
	return true;
}

void c_dx11_backend::poll_gpu_sample(s_frame_stats& stats) {
	auto& timing = m_gpu_timing;
	if (m_device_lost) {
		// loss may have been detected while profiling was off
		stats.m_gpu_missing += timing.m_pending;
		timing.m_pending = 0;
		return;
	}

	// consume at most one older frame and keep all three queries until the entire sample is ready
	const auto& sample = timing.m_samples[timing.m_first];
	D3D11_QUERY_DATA_TIMESTAMP_DISJOINT clock{};
	UINT64 start = 0, end = 0;
	constexpr UINT flags = D3D11_ASYNC_GETDATA_DONOTFLUSH;
	HRESULT hr = m_immediate->GetData(sample.m_disjoint.Get(), &clock, sizeof(clock), flags);
	if (hr == S_OK)
		hr = m_immediate->GetData(sample.m_start.Get(), &start, sizeof(start), flags);
	if (hr == S_OK)
		hr = m_immediate->GetData(sample.m_end.Get(), &end, sizeof(end), flags);
	if (hr == S_FALSE)
		return;
	if (hr != S_OK) {
		// never reuse a query after an uncertain completion
		stats.m_gpu_missing += timing.m_pending;
		timing.m_pending = 0;
		timing.m_failed = true;
		frame_failed(hr, "read GPU timestamps");
		return;
	}

	resolve_gpu_sample(stats, sample.m_frame_id, start, end, clock.Frequency, clock.Disjoint != FALSE);
	timing.m_first = (timing.m_first + 1) % timing.m_samples.size();
	--timing.m_pending;
}

c_dx11_backend::s_gpu_sample* c_dx11_backend::begin_gpu_sample(s_frame_stats& stats) {
	auto& timing = m_gpu_timing;
	// an external immediate context may already have an open disjoint query
	if (!m_owned_swapchain || timing.m_failed || timing.m_pending == timing.m_samples.size())
		return nullptr;

	auto& sample = timing.m_samples[(timing.m_first + timing.m_pending) % timing.m_samples.size()];
	if (!sample.m_disjoint) {
		const D3D11_QUERY_DESC disjoint{ D3D11_QUERY_TIMESTAMP_DISJOINT, 0 };
		const D3D11_QUERY_DESC timestamp{ D3D11_QUERY_TIMESTAMP, 0 };
		if (frame_failed(m_device->CreateQuery(&disjoint, &sample.m_disjoint), "create a disjoint query") ||
			frame_failed(m_device->CreateQuery(&timestamp, &sample.m_start), "create a start timestamp") ||
			frame_failed(m_device->CreateQuery(&timestamp, &sample.m_end), "create an end timestamp")) {
			sample = {};
			timing.m_failed = true;
			return nullptr;
		}
	}

	sample.m_frame_id = stats.m_frame_id;
	m_immediate->Begin(sample.m_disjoint.Get());
	m_immediate->End(sample.m_start.Get());
	return &sample;
}

void c_dx11_backend::begin_frame() {
	abandon_frame();
	const auto attempt = m_frame_result.m_attempt + 1;
	m_frame_result = {};
	m_frame_result.m_attempt = attempt;
	set_target_size({});
	if (auto stats = frame_stats(); stats && m_gpu_timing.m_pending)
		poll_gpu_sample(*stats);
	if (!m_swapchain || m_targets_released || m_device_lost || frame_failed(m_device->GetDeviceRemovedReason(), "check the device"))
		return;

	RECT rect{};
	if (!GetClientRect(m_hwnd, &rect))
		return;
	if (IsIconic(m_hwnd) || rect.right <= 0 || rect.bottom <= 0) {
		// without a present, nothing else throttles the owned swapchain's loop
		if (m_owned_swapchain && !m_paced && IsWindow(m_hwnd))
			Sleep(10);
		return;
	}

	const s_target_size client{ static_cast<UINT>(rect.right), static_cast<UINT>(rect.bottom) };
	if (m_owned_swapchain && (!m_resize_retry.due(client.width, client.height, GetTickCount64()) || !resize_owned(client)))
		return;

	if (!m_deferred && frame_failed(m_device->CreateDeferredContext(0, &m_deferred), "recreate the deferred context"))
		return;

	ComPtr<ID3D11RenderTargetView> target;
	s_target_size size;
	if (frame_failed(make_target(target, size), "create the frame's back buffer view"))
		return;

	if (frame_failed(upload_projection(m_deferred.Get(), size.width, size.height), "upload the projection")) {
		m_deferred.Reset();
		return;
	}
	bind(m_deferred.Get(), target.Get(), size.width, size.height, frame_stats());

	if (m_owned_swapchain) {
		const float transparent[4] = {};
		m_deferred->ClearRenderTargetView(target.Get(), transparent);
	}

	set_target_size(size);
	m_recording = true;
	m_frame_result.m_recording = frame_recording::recording;
}

bool c_dx11_backend::prepare_instances(size_t bytes) {
	return !frame_failed(reserve_instances(bytes, frame_stats()), "grow the instance buffer");
}

void c_dx11_backend::submit(const s_draw_list& list) {
	const size_t count = list.instances.size();
	auto stats = frame_stats();
	if (stats)
		stats->m_dropped_instances += count;
	if (!m_recording || count == 0)
		return;

	const size_t bytes = list.upload_bytes();
	if (!prepare_instances(bytes) || frame_failed(upload_buffer(m_deferred.Get(), list), "upload the instances"))
		return;

	const auto drawn_before = stats ? stats->m_drawn_instances : 0;
	if (stats)
		stats->m_upload_bytes += bytes;

	replay(m_deferred.Get(), list, m_width, m_height, stats);
	if (stats)
		stats->m_dropped_instances -= (std::min)(uint64_t(count), stats->m_drawn_instances - drawn_before);
}

void c_dx11_backend::end_frame() {
	if (!m_recording)
		return;
	if (get_client_size().empty()) {
		abandon_frame();
		set_target_size({});
		return;
	}

	m_recording = false;
	ComPtr<ID3D11CommandList> commands;
	const HRESULT finish_hr = m_deferred->FinishCommandList(FALSE, &commands);
	if (FAILED(finish_hr)) {
		m_frame_result.m_recording = frame_recording::end_failed;
		m_frame_result.m_finish_error = static_cast<int32_t>(finish_hr);
		m_last_finish_failure = m_frame_result;
		set_target_size({});
		commands.Reset();
		m_deferred.Reset();
		frame_failed(finish_hr, "finish the command list");
		return;
	}
	m_frame_result.m_recording = frame_recording::closed;

	auto stats = frame_stats();
	auto sample = stats ? begin_gpu_sample(*stats) : nullptr;
	if (m_device_lost)
		return;

	// restore the whole context, including bindings the rtv may have displaced through hazards.
	m_immediate->ExecuteCommandList(commands.Get(), m_owned_swapchain ? FALSE : TRUE);
	m_frame_result.m_issued = true;
	if (sample) {
		m_immediate->End(sample->m_end.Get());
		m_immediate->End(sample->m_disjoint.Get());
		++m_gpu_timing.m_pending;
	} else if (stats) {
		++stats->m_gpu_missing;
	}
	if (stats)
		stats->m_submitted = true;
	commands.Reset();
	m_submitted = true;
	if (!m_owned_swapchain) {
		m_frame_result.m_present = frame_present::external;
		frame_failed(m_device->GetDeviceRemovedReason(), "execute the command list");
		return;
	}

	UINT flags = 0;
	if (m_sync_interval == 0 && (m_swapchain_flags & DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING)) {
		BOOL fullscreen = FALSE;
		if (SUCCEEDED(m_swapchain->GetFullscreenState(&fullscreen, nullptr)) && !fullscreen)
			flags = DXGI_PRESENT_ALLOW_TEARING;
	}
#if defined(FLASHGUI_TEST_OWNED_PIXELS)
	tests::read_owned_dx11(m_swapchain);
#endif
	HRESULT hr;
	{
		c_stats_timer timer(stats ? &stats->m_present_ns : nullptr);
		hr = m_swapchain->Present(m_sync_interval, flags);
	}
	m_frame_result.m_present_hr = static_cast<int32_t>(hr);
	m_frame_result.m_present = FAILED(hr) ? frame_present::failed :
		hr == S_OK ? frame_present::presented : frame_present::other_status;
	if (stats)
		stats->m_presented = hr == S_OK;
	if (frame_failed(hr, "present the swapchain"))
		set_target_size({});
}

void c_dx11_backend::abandon_frame() {
	if (!m_recording)
		return;

	m_recording = false;
	ComPtr<ID3D11CommandList> discarded;
	const HRESULT hr = m_deferred->FinishCommandList(FALSE, &discarded);
	if (FAILED(hr)) {
		m_frame_result.m_recording = frame_recording::abandon_failed;
		m_frame_result.m_finish_error = static_cast<int32_t>(hr);
		m_last_finish_failure = m_frame_result;
		set_target_size({});
		discarded.Reset();
		m_deferred.Reset();
		frame_failed(hr, "discard the command list");
		return;
	}
	m_frame_result.m_recording = frame_recording::discarded;
}

void c_dx11_backend::post_present() {
	if (m_device && !m_device_lost)
		frame_failed(m_device->GetDeviceRemovedReason(), "check the device after present");
	if (get_client_size().empty())
		set_target_size({});
}

static c_dx11_backend* interop_backend(c_renderer& renderer) noexcept {
	// resize and present can dispatch window messages even outside the open-frame interval
	if (s_backend_access::pacer(renderer)->use().now().any())
		return nullptr;
	return dynamic_cast<c_dx11_backend*>(s_backend_access::get(&renderer));
}

ID3D11Device* fgui::dx11_device(c_renderer& renderer) noexcept {
	auto* backend = interop_backend(renderer);
	return backend ? backend->standalone_device() : nullptr;
}

image_handle fgui::import_dx11_image(c_renderer& renderer, ID3D11ShaderResourceView* view) {
	auto* backend = interop_backend(renderer);
	if (!backend || !view || !backend->standalone_device())
		return {};
	return backend->import_image(s_backend_access::writable_resources(renderer), view);
}

ID3D11Device* c_dx11_backend::standalone_device() noexcept {
	if (mode() != render_mode::standalone || !m_owned_swapchain || !m_device || m_recording || stopped() || m_device_lost ||
		frame_failed(m_device->GetDeviceRemovedReason(), "check the device before native rendering"))
		return nullptr;
	return m_device.Get();
}

image_handle c_dx11_backend::import_image(c_resources& resources, ID3D11ShaderResourceView* view) {
	ComPtr<ID3D11Device> owner;
	view->GetDevice(&owner);
	if (owner != m_device) {
		ComPtr<IUnknown> first, second;
		if (!owner || FAILED(owner.As(&first)) || FAILED(m_device.As(&second)) || first != second)
			return {};
	}

	D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
	view->GetDesc(&srv);
	if (srv.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2D || srv.Format != DXGI_FORMAT_R8G8B8A8_UNORM)
		return {};

	ComPtr<ID3D11Resource> resource;
	ComPtr<ID3D11Texture2D> texture;
	view->GetResource(&resource);
	if (!resource || FAILED(resource.As(&texture)))
		return {};

	D3D11_TEXTURE2D_DESC desc{};
	texture->GetDesc(&desc);
	const auto mip = srv.Texture2D.MostDetailedMip;
	if (!desc.Width || !desc.Height || desc.ArraySize != 1 || desc.SampleDesc.Count != 1 ||
		!(desc.BindFlags & D3D11_BIND_SHADER_RESOURCE) || mip >= desc.MipLevels || mip >= D3D11_REQ_MIP_LEVELS)
		return {};

	const auto image = resources.candidate<image_handle>();
	if (!image)
		return {};
	for (texture_handle slot = first_texture_slot; slot < m_textures.size(); ++slot) {
		if (m_textures[slot])
			continue;
		m_textures[slot] = view;
		resources.commit(image, slot, (std::max)(desc.Width >> mip, 1u), (std::max)(desc.Height >> mip, 1u));
		if (resources.resolve(image) == slot)
			return image;
		m_textures[slot].Reset();
		return {};
	}
	return {};
}

texture_handle c_dx11_backend::create_texture(uint32_t width, uint32_t height, const uint8_t* rgba_pixels) {
	if (!m_device || m_device_lost || !rgba_pixels || width == 0 || height == 0 ||
		width > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION || height > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION)
		return 0;

	for (texture_handle slot = first_texture_slot; slot < m_textures.size(); ++slot) {
		if (!m_textures[slot])
			return frame_failed(upload_texture(slot, width, height, rgba_pixels), "create a texture") ? 0 : slot;
	}
	return 0;
}

void c_dx11_backend::destroy_texture(texture_handle texture) {
	if (texture < first_texture_slot || texture >= m_textures.size() || !m_textures[texture])
		return;

	// submitted frames may still sample it; keep the slot occupied until they finish.
	if (!flush_queue())
		return;

	m_textures[texture].Reset();
	++m_freed_textures;
}

bool c_dx11_backend::resize_owned(s_target_size size) {
	if (size == m_buffer_size) {
		resize_fits();
		return true;
	}

	// no back buffer or command list survives end_frame or abandon_frame; dxgi synchronizes the resize.
	const HRESULT hr = m_swapchain->ResizeBuffers(0, size.width, size.height, DXGI_FORMAT_UNKNOWN, m_swapchain_flags);
	if (frame_failed(hr, "resize the swapchain buffers", !resize_failing())) {
		m_resize_retry.failed(size.width, size.height, GetTickCount64());
		return false;
	}

	m_buffer_size = size;
	resize_fits();
	return true;
}

void c_dx11_backend::release_resources() {
	abandon_frame();
	m_targets_released = true;
	set_target_size({});
	wait_for_gpu();
}

void c_dx11_backend::resize(uint32_t width, uint32_t height) {
	abandon_frame();
	set_target_size({});
	if (m_owned_swapchain)
		m_targets_released = false;
	if (!m_swapchain || m_device_lost)
		return;

	const auto client = get_client_size();
	if (client.empty())
		return;
	if (m_owned_swapchain && !resize_owned({ width ? width : client.width, height ? height : client.height }))
		return;

	ComPtr<ID3D11RenderTargetView> target;
	s_target_size size;
	if (!frame_failed(make_target(target, size), "refresh the back buffer view") && !size.empty()) {
		set_target_size(size);
		m_targets_released = false;
	}
}

void c_dx11_backend::wait_for_gpu() {
	flush_queue();
}

bool c_dx11_backend::flush_queue() {
	if (m_device_lost)
		return true;
	if (!m_completion_query)
		return false;
	if (frame_failed(m_device->GetDeviceRemovedReason(), "check the device before waiting"))
		return m_device_lost;

	auto stats = frame_stats();
	c_stats_timer timer(stats ? &stats->m_gpu_wait_ns : nullptr);
	m_immediate->End(m_completion_query.Get());
	m_immediate->Flush();

	for (;;) {
		if (frame_failed(m_device->GetDeviceRemovedReason(), "check the device while waiting"))
			return m_device_lost;
		// allow progress on an idle context even after the explicit flush.
		const HRESULT hr = m_immediate->GetData(m_completion_query.Get(), nullptr, 0, 0);
		if (hr == S_OK) {
			m_submitted = false;
			return true;
		}
		if (frame_failed(hr, "wait for GPU completion"))
			return m_device_lost;
		Sleep(1);
	}
}

void c_dx11_backend::shutdown() {
	abandon_frame();
	if (m_submitted)
		wait_for_gpu();
	m_submitted = false;
	set_target_size({});
	m_swapchain = nullptr;
	m_hwnd = nullptr;

	if (m_dcomp_target) {
		m_dcomp_target->SetRoot(nullptr);
		m_dcomp_device->Commit();
	}
	m_dcomp_visual.Reset();
	m_dcomp_target.Reset();
	m_dcomp_device.Reset();
	m_owned_swapchain.Reset();
	m_swapchain_flags = 0;
	m_buffer_size = {};
	m_resize_retry.done();

	release_pipeline();
	m_gpu_timing = {};
	m_completion_query.Reset();
	m_deferred.Reset();
	m_immediate.Reset();
	m_device.Reset();
}
