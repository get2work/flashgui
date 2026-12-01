#include "pch.h"
#include "dx11_backend.h"
#include "shaders/dx11_shaders.h"

using namespace fgui;

static void throw_on_failure(HRESULT hr, const char* what) {
	if (FAILED(hr))
		throw std::runtime_error(std::string("DX11: failed to ") + what + ", HRESULT: " + std::to_string(hr));
}

static HRESULT make_buffer(ID3D11Device* device, UINT bind_flags, UINT bytes, const void* data, ID3D11Buffer** buffer) {
	D3D11_BUFFER_DESC desc{};
	desc.ByteWidth = bytes;
	desc.BindFlags = bind_flags;
	desc.Usage = data ? D3D11_USAGE_IMMUTABLE : D3D11_USAGE_DYNAMIC;
	desc.CPUAccessFlags = data ? 0 : D3D11_CPU_ACCESS_WRITE;
	D3D11_SUBRESOURCE_DATA init{ data, 0, 0 };
	return device->CreateBuffer(&desc, data ? &init : nullptr, buffer);
}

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
		throw_on_failure(m_dcomp_device->CreateTargetForHwnd(m_hwnd, TRUE, &m_dcomp_target), "create the DirectComposition target");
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

void c_dx11_backend::create_pipeline() {
	throw_on_failure(m_device->CreateVertexShader(dx11_quad_vs, sizeof(dx11_quad_vs), nullptr, &m_vertex_shader), "create the vertex shader");
	throw_on_failure(m_device->CreatePixelShader(dx11_quad_ps, sizeof(dx11_quad_ps), nullptr, &m_pixel_shader), "create the pixel shader");

	const D3D11_INPUT_ELEMENT_DESC layout[] = {
		{ "POSITION", 0, DXGI_FORMAT_R32G32_FLOAT,       0, 0,                                             D3D11_INPUT_PER_VERTEX_DATA,   0 },
		{ "TEXCOORD", 1, DXGI_FORMAT_R32G32_FLOAT,       1, offsetof(s_shape_instance, pos),               D3D11_INPUT_PER_INSTANCE_DATA, 1 },
		{ "TEXCOORD", 2, DXGI_FORMAT_R32G32_FLOAT,       1, offsetof(s_shape_instance, size),              D3D11_INPUT_PER_INSTANCE_DATA, 1 },
		{ "TEXCOORD", 3, DXGI_FORMAT_R32_FLOAT,          1, offsetof(s_shape_instance, rotation),          D3D11_INPUT_PER_INSTANCE_DATA, 1 },
		{ "TEXCOORD", 4, DXGI_FORMAT_R32_FLOAT,          1, offsetof(s_shape_instance, stroke_width),      D3D11_INPUT_PER_INSTANCE_DATA, 1 },
		{ "TEXCOORD", 5, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, offsetof(s_shape_instance, clr),               D3D11_INPUT_PER_INSTANCE_DATA, 1 },
		{ "TEXCOORD", 6, DXGI_FORMAT_R32_UINT,           1, offsetof(s_shape_instance, shape_type),        D3D11_INPUT_PER_INSTANCE_DATA, 1 },
		{ "TEXCOORD", 7, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, offsetof(s_shape_instance, uv),                D3D11_INPUT_PER_INSTANCE_DATA, 1 },
		{ "TEXCOORD", 8, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, offsetof(s_shape_instance, params),            D3D11_INPUT_PER_INSTANCE_DATA, 1 }
	};
	static_assert(sizeof(s_shape_instance) == 76, "input layout must match the instance stream");
	throw_on_failure(m_device->CreateInputLayout(layout, _countof(layout), dx11_quad_vs, sizeof(dx11_quad_vs), &m_input_layout), "create the instance input layout");

	const float vertices[4][2] = { { 0.f, 0.f }, { 1.f, 0.f }, { 1.f, 1.f }, { 0.f, 1.f } };
	const uint16_t indices[6] = { 0, 1, 2, 0, 2, 3 };
	throw_on_failure(make_buffer(m_device.Get(), D3D11_BIND_VERTEX_BUFFER, sizeof(vertices), vertices, &m_quad_vertices), "create the quad vertex buffer");
	throw_on_failure(make_buffer(m_device.Get(), D3D11_BIND_INDEX_BUFFER, sizeof(indices), indices, &m_quad_indices), "create the quad index buffer");
	throw_on_failure(make_buffer(m_device.Get(), D3D11_BIND_CONSTANT_BUFFER, sizeof(DirectX::XMFLOAT4X4), nullptr, &m_projection), "create the projection buffer");

	D3D11_BLEND_DESC blend{};
	auto& rt = blend.RenderTarget[0];
	rt.BlendEnable = TRUE;
	rt.SrcBlend = rt.SrcBlendAlpha = D3D11_BLEND_ONE;
	rt.DestBlend = rt.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
	rt.BlendOp = rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
	rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
	throw_on_failure(m_device->CreateBlendState(&blend, &m_blend), "create the premultiplied blend state");

	D3D11_RASTERIZER_DESC rasterizer{};
	rasterizer.FillMode = D3D11_FILL_SOLID;
	rasterizer.CullMode = D3D11_CULL_NONE; // mirrored images flip the winding
	rasterizer.DepthClipEnable = TRUE;
	rasterizer.ScissorEnable = TRUE;
	rasterizer.MultisampleEnable = TRUE;
	throw_on_failure(m_device->CreateRasterizerState(&rasterizer, &m_rasterizer), "create the rasterizer state");

	D3D11_DEPTH_STENCIL_DESC depth_stencil{};
	depth_stencil.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
	depth_stencil.DepthFunc = D3D11_COMPARISON_ALWAYS;
	throw_on_failure(m_device->CreateDepthStencilState(&depth_stencil, &m_depth_stencil), "create the depth stencil state");

	D3D11_SAMPLER_DESC sampler{};
	sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
	sampler.ComparisonFunc = D3D11_COMPARISON_NEVER;
	sampler.MaxAnisotropy = 1;
	sampler.MaxLOD = D3D11_FLOAT32_MAX;
	sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
	throw_on_failure(m_device->CreateSamplerState(&sampler, &m_point_sampler), "create the point sampler");
	sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
	throw_on_failure(m_device->CreateSamplerState(&sampler, &m_linear_sampler), "create the linear sampler");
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

bool c_dx11_backend::frame_failed(HRESULT hr, const char* what) {
	if (SUCCEEDED(hr))
		return false;

	char message[240];
	sprintf_s(message, "[flashgui] DX11: failed to %s, HRESULT: 0x%08X\n", what, static_cast<unsigned>(hr));
	OutputDebugStringA(message);

	if (!m_device_lost && (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET || hr == DXGI_ERROR_DEVICE_HUNG ||
		(m_device && FAILED(m_device->GetDeviceRemovedReason())))) {
		m_device_lost = true;
		set_target_size({});
		abandon_frame();
	}
	return true;
}

void c_dx11_backend::begin_frame() {
	abandon_frame();
	set_target_size({});
	if (!m_swapchain || m_targets_released || m_device_lost || frame_failed(m_device->GetDeviceRemovedReason(), "check the device"))
		return;

	RECT rect{};
	if (!GetClientRect(m_hwnd, &rect))
		return;
	if (IsIconic(m_hwnd) || rect.right <= 0 || rect.bottom <= 0) {
		// without a present, nothing else throttles the owned swapchain's loop
		if (m_owned_swapchain && IsWindow(m_hwnd))
			Sleep(10);
		return;
	}

	const s_target_size client{ static_cast<UINT>(rect.right), static_cast<UINT>(rect.bottom) };
	if (m_owned_swapchain && !(client == m_buffer_size)) {
		if ((client == m_failed_size && GetTickCount64() < m_resize_retry) || !resize_owned(client))
			return;
	}

	if (!m_deferred && frame_failed(m_device->CreateDeferredContext(0, &m_deferred), "recreate the deferred context"))
		return;

	ComPtr<ID3D11RenderTargetView> target;
	s_target_size size;
	if (frame_failed(make_target(target, size), "create the frame's back buffer view"))
		return;

	const float width = static_cast<float>(size.width);
	const float height = static_cast<float>(size.height);
	DirectX::XMFLOAT4X4 projection;
	DirectX::XMStoreFloat4x4(&projection, DirectX::XMMatrixOrthographicOffCenterLH(0.f, width, height, 0.f, 0.f, 1.f));
	if (frame_failed(upload_buffer(m_projection.Get(), &projection, sizeof(projection)), "upload the projection")) {
		m_deferred.Reset();
		return;
	}

	const D3D11_VIEWPORT viewport{ 0.f, 0.f, width, height, 0.f, 1.f };
	ID3D11RenderTargetView* rtv = target.Get();
	ID3D11Buffer* cb = m_projection.Get();
	ID3D11SamplerState* samplers[] = { m_point_sampler.Get(), m_linear_sampler.Get() };
	m_deferred->OMSetRenderTargets(1, &rtv, nullptr);
	m_deferred->OMSetBlendState(m_blend.Get(), nullptr, UINT_MAX);
	m_deferred->OMSetDepthStencilState(m_depth_stencil.Get(), 0);
	m_deferred->RSSetState(m_rasterizer.Get());
	m_deferred->RSSetViewports(1, &viewport);
	m_deferred->IASetInputLayout(m_input_layout.Get());
	m_deferred->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	m_deferred->IASetIndexBuffer(m_quad_indices.Get(), DXGI_FORMAT_R16_UINT, 0);
	m_deferred->VSSetShader(m_vertex_shader.Get(), nullptr, 0);
	m_deferred->VSSetConstantBuffers(0, 1, &cb);
	m_deferred->PSSetShader(m_pixel_shader.Get(), nullptr, 0);
	m_deferred->PSSetSamplers(0, _countof(samplers), samplers);

	if (m_owned_swapchain) {
		const float transparent[4] = {};
		m_deferred->ClearRenderTargetView(rtv, transparent);
	}

	set_target_size(size);
	m_recording = true;
}

HRESULT c_dx11_backend::upload_buffer(ID3D11Buffer* buffer, const void* data, size_t bytes) {
	D3D11_MAPPED_SUBRESOURCE mapped{};
	HRESULT hr = m_deferred->Map(buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
	if (SUCCEEDED(hr)) {
		memcpy(mapped.pData, data, bytes);
		m_deferred->Unmap(buffer, 0);
	}
	return hr;
}

bool c_dx11_backend::prepare_instances(size_t bytes) {
	if (bytes <= m_instance_bytes)
		return true;

	const size_t grown = (std::max)(size_t(64 * 1024), size_t(m_instance_bytes) * 2);
	const UINT capacity = static_cast<UINT>((std::max)(bytes, (std::min)(grown, size_t(UINT_MAX))));
	ComPtr<ID3D11Buffer> buffer;
	if (frame_failed(make_buffer(m_device.Get(), D3D11_BIND_VERTEX_BUFFER, capacity, nullptr, &buffer), "grow the instance buffer"))
		return false;

	m_instances = std::move(buffer);
	m_instance_bytes = capacity;
	return true;
}

void c_dx11_backend::submit(const s_draw_list& list) {
	const size_t count = list.instances.size();
	if (!m_recording || count == 0 || count > (UINT_MAX / sizeof(s_shape_instance)))
		return;

	const size_t bytes = count * sizeof(s_shape_instance);
	if (!prepare_instances(bytes) || frame_failed(upload_buffer(m_instances.Get(), list.instances.data(), bytes), "upload the instances"))
		return;

	ID3D11Buffer* buffers[] = { m_quad_vertices.Get(), m_instances.Get() };
	const UINT strides[] = { 2 * sizeof(float), sizeof(s_shape_instance) };
	const UINT offsets[] = { 0, 0 };
	m_deferred->IASetVertexBuffers(0, _countof(buffers), buffers, strides, offsets);

	ID3D11ShaderResourceView* bound_texture = nullptr;
	s_rect bound_scissor{};
	const s_rect full{ 0, 0, static_cast<int32_t>(m_width), static_cast<int32_t>(m_height) };
	for (const auto& draw : list.cmds) {
		const s_rect scissor = draw.scissor.intersect(full);
		if (draw.instance_count == 0 || draw.first_instance >= count || scissor.empty())
			continue;

		const bool dead = draw.texture >= m_textures.size() || !m_textures[draw.texture];
		ID3D11ShaderResourceView* texture = m_textures[dead ? transparent_texture : draw.texture].Get();
		if (texture != bound_texture) {
			m_deferred->PSSetShaderResources(0, 1, &texture);
			bound_texture = texture;
		}
		if (scissor != bound_scissor) {
			const D3D11_RECT rect{ scissor.left, scissor.top, scissor.right, scissor.bottom };
			m_deferred->RSSetScissorRects(1, &rect);
			bound_scissor = scissor;
		}
		const UINT draw_count = static_cast<UINT>((std::min)(size_t(draw.instance_count), count - draw.first_instance));
		m_deferred->DrawIndexedInstanced(6, draw_count, 0, 0, draw.first_instance);
	}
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
	if (frame_failed(m_deferred->FinishCommandList(FALSE, &commands), "finish the command list")) {
		set_target_size({});
		m_deferred.Reset();
		return;
	}

	// restore the whole context, including bindings the rtv may have displaced through hazards.
	m_immediate->ExecuteCommandList(commands.Get(), m_owned_swapchain ? FALSE : TRUE);
	commands.Reset();
	m_submitted = true;
	if (!m_owned_swapchain) {
		frame_failed(m_device->GetDeviceRemovedReason(), "execute the command list");
		return;
	}

	UINT flags = 0;
	if (m_sync_interval == 0 && (m_swapchain_flags & DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING)) {
		BOOL fullscreen = FALSE;
		if (SUCCEEDED(m_swapchain->GetFullscreenState(&fullscreen, nullptr)) && !fullscreen)
			flags = DXGI_PRESENT_ALLOW_TEARING;
	}
	if (frame_failed(m_swapchain->Present(m_sync_interval, flags), "present the swapchain"))
		set_target_size({});
}

void c_dx11_backend::abandon_frame() {
	if (!m_recording)
		return;

	m_recording = false;
	ComPtr<ID3D11CommandList> discarded;
	if (frame_failed(m_deferred->FinishCommandList(FALSE, &discarded), "discard the command list"))
		m_deferred.Reset();
}

void c_dx11_backend::post_present() {
	if (m_device && !m_device_lost)
		frame_failed(m_device->GetDeviceRemovedReason(), "check the device after present");
	if (get_client_size().empty())
		set_target_size({});
}

HRESULT c_dx11_backend::upload_texture(texture_handle slot, UINT width, UINT height, const uint8_t* rgba_pixels) {
	D3D11_TEXTURE2D_DESC desc{};
	desc.Width = width;
	desc.Height = height;
	desc.MipLevels = 1;
	desc.ArraySize = 1;
	desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	desc.SampleDesc.Count = 1;
	desc.Usage = D3D11_USAGE_IMMUTABLE;
	desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
	const D3D11_SUBRESOURCE_DATA init{ rgba_pixels, width * 4, 0 };
	ComPtr<ID3D11Texture2D> texture;
	HRESULT hr = m_device->CreateTexture2D(&desc, &init, &texture);
	if (FAILED(hr))
		return hr;
	return m_device->CreateShaderResourceView(texture.Get(), nullptr, &m_textures[slot]);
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
	if (size == m_buffer_size)
		return true;

	// no back buffer or command list survives end_frame or abandon_frame; dxgi synchronizes the resize.
	const HRESULT hr = m_swapchain->ResizeBuffers(0, size.width, size.height, DXGI_FORMAT_UNKNOWN, m_swapchain_flags);
	if (frame_failed(hr, "resize the swapchain buffers")) {
		m_failed_size = size;
		m_resize_retry = GetTickCount64() + 250;
		return false;
	}

	m_buffer_size = size;
	m_failed_size = {};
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
	if (!frame_failed(make_target(target, size), "refresh the back buffer view"))
		set_target_size(size);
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

	m_immediate->End(m_completion_query.Get());
	m_immediate->Flush();

	for (;;) {
		if (frame_failed(m_device->GetDeviceRemovedReason(), "check the device while waiting"))
			return m_device_lost;
		const HRESULT hr = m_immediate->GetData(m_completion_query.Get(), nullptr, 0, D3D11_ASYNC_GETDATA_DONOTFLUSH);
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
	m_failed_size = {};

	for (auto& texture : m_textures)
		texture.Reset();
	m_instances.Reset();
	m_instance_bytes = 0;
	m_projection.Reset();
	m_quad_indices.Reset();
	m_quad_vertices.Reset();
	m_linear_sampler.Reset();
	m_point_sampler.Reset();
	m_depth_stencil.Reset();
	m_rasterizer.Reset();
	m_blend.Reset();
	m_input_layout.Reset();
	m_pixel_shader.Reset();
	m_vertex_shader.Reset();
	m_completion_query.Reset();
	m_deferred.Reset();
	m_immediate.Reset();
	m_device.Reset();
}
