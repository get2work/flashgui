#include "pch.h"
#include "dx11_pipeline.h"
#include "shaders/dx11_shaders.h"

using namespace fgui;

static HRESULT make_buffer(ID3D11Device* device, UINT bind_flags, UINT bytes, const void* data, ID3D11Buffer** buffer) {
	D3D11_BUFFER_DESC desc{};
	desc.ByteWidth = bytes;
	desc.BindFlags = bind_flags;
	desc.Usage = data ? D3D11_USAGE_IMMUTABLE : D3D11_USAGE_DYNAMIC;
	desc.CPUAccessFlags = data ? 0 : D3D11_CPU_ACCESS_WRITE;
	D3D11_SUBRESOURCE_DATA init{ data, 0, 0 };
	return device->CreateBuffer(&desc, data ? &init : nullptr, buffer);
}

void c_dx11_pipeline::throw_on_failure(HRESULT hr, const char* what) {
	if (FAILED(hr))
		throw s_dx11_failure(hr, std::string("DX11: failed to ") + what + ", HRESULT: " + std::to_string(hr));
}

HRESULT c_dx11_pipeline::s_pass_buffers::create_projection(ID3D11Device* device) {
	return make_buffer(device, D3D11_BIND_CONSTANT_BUFFER, sizeof(DirectX::XMFLOAT4X4), nullptr, &m_projection);
}

void c_dx11_pipeline::create_pipeline() {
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
	static_assert(sizeof(s_pointf) == 2 * sizeof(float) && offsetof(s_pointf, m_y) == sizeof(float));
	static_assert(sizeof(s_shape_instance) == 76, "input layout must match the instance stream");
	throw_on_failure(m_device->CreateInputLayout(layout, _countof(layout), dx11_quad_vs, sizeof(dx11_quad_vs), &m_input_layout), "create the instance input layout");

	const float vertices[4][2] = { { 0.f, 0.f }, { 1.f, 0.f }, { 1.f, 1.f }, { 0.f, 1.f } };
	const uint16_t indices[6] = { 0, 1, 2, 0, 2, 3 };
	throw_on_failure(make_buffer(m_device.Get(), D3D11_BIND_VERTEX_BUFFER, sizeof(vertices), vertices, &m_quad_vertices), "create the quad vertex buffer");
	throw_on_failure(make_buffer(m_device.Get(), D3D11_BIND_INDEX_BUFFER, sizeof(indices), indices, &m_quad_indices), "create the quad index buffer");
	throw_on_failure(m_root.create_projection(m_device.Get()), "create the projection buffer");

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

void c_dx11_pipeline::s_pass_buffers::reset() {
	m_instances.Reset();
	m_instance_bytes = 0;
	m_projection.Reset();
}

void c_dx11_pipeline::release_pipeline() {
	for (auto& texture : m_textures)
		texture.Reset();
	m_root.reset();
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
}

HRESULT c_dx11_pipeline::upload_texture(texture_handle slot, UINT width, UINT height, const uint8_t* rgba_pixels) {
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

template <typename fn>
static HRESULT write_discard(ID3D11DeviceContext* context, ID3D11Buffer* buffer, fn write) {
	D3D11_MAPPED_SUBRESOURCE mapped{};
	HRESULT hr = context->Map(buffer, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
	if (SUCCEEDED(hr)) {
		write(static_cast<uint8_t*>(mapped.pData));
		context->Unmap(buffer, 0);
	}
	return hr;
}

HRESULT c_dx11_pipeline::s_pass_buffers::upload_buffer(ID3D11DeviceContext* context, const s_draw_list& list) {
	return write_discard(context, m_instances.Get(), [&list](uint8_t* dest) noexcept {
		memcpy(dest, list.instances.data(), list.vertex_offset());
		if (!list.vertices.empty())
			memcpy(dest + list.vertex_offset(), list.vertices.data(), list.vertices.size() * sizeof(s_pointf));
		if (!list.indices.empty())
			memcpy(dest + list.index_offset(), list.indices.data(), list.indices.size() * sizeof(uint32_t));
	});
}

HRESULT c_dx11_pipeline::s_pass_buffers::upload_projection(ID3D11DeviceContext* context, UINT width, UINT height) {
	DirectX::XMFLOAT4X4 projection;
	DirectX::XMStoreFloat4x4(&projection, DirectX::XMMatrixOrthographicOffCenterLH(0.f, static_cast<float>(width), static_cast<float>(height), 0.f, 0.f, 1.f));
	return write_discard(context, m_projection.Get(), [&projection](uint8_t* dest) noexcept {
		memcpy(dest, &projection, sizeof(projection));
	});
}

void c_dx11_pipeline::bind(ID3D11DeviceContext* context, ID3D11RenderTargetView* target, UINT width, UINT height, s_frame_stats* stats, const s_pass_buffers& pass) {
	const D3D11_VIEWPORT viewport{ 0.f, 0.f, static_cast<float>(width), static_cast<float>(height), 0.f, 1.f };
	ID3D11Buffer* cb = pass.m_projection.Get();
	ID3D11SamplerState* samplers[] = { m_point_sampler.Get(), m_linear_sampler.Get() };
	context->OMSetRenderTargets(1, &target, nullptr);
	context->OMSetBlendState(m_blend.Get(), nullptr, UINT_MAX);
	context->OMSetDepthStencilState(m_depth_stencil.Get(), 0);
	context->RSSetState(m_rasterizer.Get());
	context->RSSetViewports(1, &viewport);
	context->IASetInputLayout(m_input_layout.Get());
	context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	context->IASetIndexBuffer(m_quad_indices.Get(), DXGI_FORMAT_R16_UINT, 0);
	context->VSSetShader(m_vertex_shader.Get(), nullptr, 0);
	context->VSSetConstantBuffers(0, 1, &cb);
	context->PSSetShader(m_pixel_shader.Get(), nullptr, 0);
	context->PSSetSamplers(0, _countof(samplers), samplers);
	if (stats)
		++stats->m_pipeline_binds;
}

HRESULT c_dx11_pipeline::s_pass_buffers::reserve_instances(ID3D11Device* device, size_t bytes, s_frame_stats* stats) {
	if (bytes == SIZE_MAX)
		return E_OUTOFMEMORY;
	if (bytes <= m_instance_bytes)
		return S_OK;

	const size_t grown = (std::max)(size_t(64 * 1024), size_t(m_instance_bytes) * 2);
	const UINT capacity = static_cast<UINT>((std::max)(bytes, (std::min)(grown, size_t(UINT_MAX))));
	ComPtr<ID3D11Buffer> buffer;
	const HRESULT hr = make_buffer(device, D3D11_BIND_VERTEX_BUFFER | D3D11_BIND_INDEX_BUFFER, capacity, nullptr, &buffer);
	if (FAILED(hr))
		return hr;

	m_instances = std::move(buffer);
	m_instance_bytes = capacity;
	if (stats)
		++stats->m_buffer_growths;
	return hr;
}

void c_dx11_pipeline::replay(ID3D11DeviceContext* context, const s_draw_list& list, UINT width, UINT height, s_frame_stats* stats, const s_pass_buffers& pass) {
	const size_t count = list.instances.size();
	ID3D11Buffer* buffers[] = { m_quad_vertices.Get(), pass.m_instances.Get() };
	const UINT strides[] = { 2 * sizeof(float), sizeof(s_shape_instance) };
	const UINT offsets[] = { 0, 0 };
	context->IASetVertexBuffers(0, _countof(buffers), buffers, strides, offsets);

	bool bound_indexed = false;
	ID3D11ShaderResourceView* bound_texture = nullptr;
	s_rect bound_scissor{};
	const s_rect full{ 0, 0, static_cast<int32_t>(width), static_cast<int32_t>(height) };
	for (const auto& draw : list.cmds) {
		const s_rect scissor = draw.scissor.intersect(full);
		if (draw.instance_count == 0 || draw.first_instance >= count || scissor.empty())
			continue;

		const bool indexed = draw.index_count != 0;
		if (!list.valid_indices(draw))
			continue;
		if (indexed != bound_indexed) {
			ID3D11Buffer* vertices = indexed ? pass.m_instances.Get() : m_quad_vertices.Get();
			const UINT offset = indexed ? static_cast<UINT>(list.vertex_offset()) : 0;
			context->IASetVertexBuffers(0, 1, &vertices, strides, &offset);
			if (indexed)
				context->IASetIndexBuffer(pass.m_instances.Get(), DXGI_FORMAT_R32_UINT, static_cast<UINT>(list.index_offset()));
			else
				context->IASetIndexBuffer(m_quad_indices.Get(), DXGI_FORMAT_R16_UINT, 0);
			bound_indexed = indexed;
		}

		const bool dead = draw.texture >= m_textures.size() || !m_textures[draw.texture];
		ID3D11ShaderResourceView* texture = m_textures[dead ? transparent_texture : draw.texture].Get();
		if (texture != bound_texture) {
			context->PSSetShaderResources(0, 1, &texture);
			bound_texture = texture;
			if (stats)
				++stats->m_texture_binds;
		}
		if (scissor != bound_scissor) {
			const D3D11_RECT rect{ scissor.left, scissor.top, scissor.right, scissor.bottom };
			context->RSSetScissorRects(1, &rect);
			bound_scissor = scissor;
			if (stats)
				++stats->m_scissor_sets;
		}
		const UINT draw_count = static_cast<UINT>((std::min)(size_t(draw.instance_count), count - draw.first_instance));
		context->DrawIndexedInstanced(indexed ? draw.index_count : 6, draw_count, draw.first_index, 0, draw.first_instance);
		if (stats) {
			++stats->m_draw_calls;
			stats->m_drawn_instances += draw_count;
		}
	}
}
