#include "hosted_fixture.h"
#include "test.h"
#include <d3d11sdklayers.h>
#include <d3dcompiler.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <exception>
#include <string_view>

namespace {
	using namespace fgui::tests;
	constexpr UINT stages = 6;
	constexpr UINT constant_slots = D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT;
	constexpr UINT resource_slots = D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT;
	constexpr UINT sampler_slots = D3D11_COMMONSHADER_SAMPLER_SLOT_COUNT;
	constexpr UINT vertex_slots = D3D11_IA_VERTEX_INPUT_RESOURCE_SLOT_COUNT;
	constexpr UINT counter_value = 7;
	constexpr UINT stream_stride = 16;

	void check_hr(HRESULT hr, const char* expression, int line) {
		if (FAILED(hr)) {
			std::printf("HRESULT 0x%08lx: %s\n", static_cast<unsigned long>(hr), expression);
			check(false, expression, __FILE__, line);
		}
	}

#define FGUI_HR(call) check_hr((call), #call, __LINE__)

	bool unavailable(HRESULT hr) {
		return hr == DXGI_ERROR_SDK_COMPONENT_MISSING || hr == E_NOINTERFACE || hr == HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND);
	}

	UINT uav_slots(ID3D11DeviceContext* context) {
		ComPtr<ID3D11Device> device;
		context->GetDevice(&device);
		return device->GetFeatureLevel() >= D3D_FEATURE_LEVEL_11_1 ? D3D11_1_UAV_SLOT_COUNT : D3D11_PS_CS_UAV_REGISTER_COUNT;
	}

	ComPtr<ID3D11DeviceContext1> ranged(ID3D11DeviceContext* context) {
		ComPtr<ID3D11DeviceContext1> result;
		FGUI_HR(context->QueryInterface(IID_PPV_ARGS(&result)));
		return result;
	}

	template <typename t, size_t n>
	using com_array = std::array<ComPtr<t>, n>; // one pointer each, the runtime fills or reads it as t*[n]

	template <typename t, size_t n>
	t** out(com_array<t, n>& items) {
		static_assert(sizeof(ComPtr<t>) == sizeof(t*));
		return items.front().GetAddressOf();
	}

	template <typename t>
	void append(std::string& bytes, const t& value) {
		bytes.append(reinterpret_cast<const char*>(&value), sizeof(value));
	}

	template <typename t>
	void append(std::string& bytes, const ComPtr<t>& value) {
		append(bytes, value.Get());
	}

	template <typename t, size_t n>
	void append(std::string& bytes, const std::array<t, n>& values) {
		for (const auto& value : values)
			append(bytes, value);
	}

	// every stage draws its color from a dynamically linked class
	constexpr char stage_source[] = R"(
		interface i_shade { float4 shade(); };
		class c_flat : i_shade { float4 m_value; float4 shade() { return m_value; } };
		class c_twice : i_shade { float4 m_value; float4 shade() { return m_value * 2; } };
		cbuffer c_values : register(b0) { c_flat flat_one; c_twice twice; };
		i_shade selected;
		struct s_vertex { float4 pos : SV_Position; };
		struct s_factors { float edges[3] : SV_TessFactor; float inside : SV_InsideTessFactor; };

		s_vertex vs(float2 pos : POSITION) {
			s_vertex o;
			o.pos = float4(pos, 0, 1) + selected.shade();
			return o;
		}
		s_factors factors() {
			s_factors o;
			o.edges[0] = o.edges[1] = o.edges[2] = o.inside = 1;
			return o;
		}
		[domain("tri")] [partitioning("integer")] [outputtopology("triangle_cw")] [outputcontrolpoints(3)] [patchconstantfunc("factors")]
		s_vertex hs(InputPatch<s_vertex, 9> i, uint id : SV_OutputControlPointID) {
			s_vertex o;
			o.pos = i[id].pos + selected.shade();
			return o;
		}
		[domain("tri")]
		s_vertex ds(s_factors f, float3 at : SV_DomainLocation, const OutputPatch<s_vertex, 3> i) {
			s_vertex o;
			o.pos = i[0].pos * at.x + i[1].pos * at.y + i[2].pos * at.z + selected.shade();
			return o;
		}
		[maxvertexcount(1)]
		void gs(triangle s_vertex i[3], inout PointStream<s_vertex> o) {
			s_vertex v;
			v.pos = i[0].pos + selected.shade();
			o.Append(v);
		}
		float4 ps() : SV_Target { return selected.shade(); }
		RWBuffer<float4> result : register(u0);
		[numthreads(1, 1, 1)] void cs() { result[0] = selected.shade(); }
	)";

	// the host's own drawing: colors come from vertex buffer 1 or a wrapped texture, places from a constant buffer range
	constexpr char draw_source[] = R"(
		cbuffer c_place : register(b0) { float2 scale; float2 offset; };
		struct s_vertex { float4 pos : SV_Position; float4 color : COLOR; };
		s_vertex vs(float2 pos : POSITION, float4 color : COLOR) {
			s_vertex o;
			o.pos = float4(pos * scale + offset, 0, 1);
			o.color = color;
			return o;
		}
		Texture2D<float4> image : register(t0);
		SamplerState wrapped : register(s0);
		float4 ps(s_vertex i) : SV_Target {
			return float4(i.color.a > 0 ? i.color.rgb : image.Sample(wrapped, float2(1.25, .5)).rgb, 1);
		}
	)";

	constexpr char stream_source[] = "float4 vs(float4 value : POSITION) : SV_Position { return value; }";

	ComPtr<ID3DBlob> compile(const char* source, const char* entry, const char* target) {
		ComPtr<ID3DBlob> code, errors;
		const auto hr = D3DCompile(source, std::strlen(source), nullptr, nullptr, nullptr, entry, target, D3DCOMPILE_ENABLE_STRICTNESS, 0, &code, &errors);
		if (errors)
			std::printf("%s: %s\n", entry, static_cast<const char*>(errors->GetBufferPointer()));
		FGUI_HR(hr);
		return code;
	}

	template <typename t_queue, typename t_print>
	UINT64 read_queue(t_queue read, UINT64 count, t_print print) {
		UINT64 problems = 0;
		std::vector<uint8_t> data;
		for (UINT64 i = 0; i < count; ++i) {
			SIZE_T size = 0;
			FGUI_HR(read(i, nullptr, &size));
			data.resize(size);
			FGUI_HR(read(i, data.data(), &size));
			problems += print(data.data());
		}
		return problems;
	}

	constexpr rgba clear_color{ 1, 81, 3, 255 };
	constexpr rgba quad_color{ 201, 21, 51, 255 };
	constexpr rgba image_color{ 55, 155, 205, 255 };
}

// the six stages share their method names apart from the prefix
#define FGUI_STAGES(apply) apply(0, VS, ID3D11VertexShader) apply(1, HS, ID3D11HullShader) apply(2, DS, ID3D11DomainShader) \
	apply(3, GS, ID3D11GeometryShader) apply(4, PS, ID3D11PixelShader) apply(5, CS, ID3D11ComputeShader)

namespace fgui::tests {
	template <typename t>
	void c_dx11_state::add(const std::string& name, const t& value) {
		if (m_rows.empty() || m_rows.back().first != name)
			m_rows.emplace_back(name, std::string{});
		append(m_rows.back().second, value);
	}

	c_dx11_state::c_dx11_state(ID3D11DeviceContext* context) {
		const auto context1 = ranged(context);
		const UINT uavs = uav_slots(context);

		com_array<ID3D11RenderTargetView, D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT> targets;
		ComPtr<ID3D11DepthStencilView> depth;
		context->OMGetRenderTargets(UINT(targets.size()), out(targets), &depth);
		add("render targets", targets);
		add("depth view", depth);
		com_array<ID3D11UnorderedAccessView, D3D11_1_UAV_SLOT_COUNT> written;
		context->OMGetRenderTargetsAndUnorderedAccessViews(0, nullptr, nullptr, 0, uavs, out(written));
		add("output unordered access views", written);

		ComPtr<ID3D11BlendState> blend;
		std::array<float, 4> factor{};
		UINT mask = 0;
		context->OMGetBlendState(&blend, factor.data(), &mask);
		add("blend state", blend);
		add("blend factor", factor);
		add("sample mask", mask);
		ComPtr<ID3D11DepthStencilState> depth_stencil;
		UINT reference = 0;
		context->OMGetDepthStencilState(&depth_stencil, &reference);
		add("depth stencil state", depth_stencil);
		add("stencil reference", reference);

		ComPtr<ID3D11RasterizerState> rasterizer;
		context->RSGetState(&rasterizer);
		add("rasterizer state", rasterizer);
		UINT count = 0;
		context->RSGetViewports(&count, nullptr);
		std::array<D3D11_VIEWPORT, D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE> viewports{};
		add("viewport count", count);
		context->RSGetViewports(&count, viewports.data());
		add("viewports", viewports);
		context->RSGetScissorRects(&count, nullptr);
		std::array<D3D11_RECT, D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE> scissors{};
		add("scissor count", count);
		context->RSGetScissorRects(&count, scissors.data());
		add("scissors", scissors);

		ComPtr<ID3D11InputLayout> layout;
		context->IAGetInputLayout(&layout);
		add("input layout", layout);
		D3D11_PRIMITIVE_TOPOLOGY topology{};
		context->IAGetPrimitiveTopology(&topology);
		add("topology", topology);
		ComPtr<ID3D11Buffer> indices;
		DXGI_FORMAT format{};
		UINT offset = 0;
		context->IAGetIndexBuffer(&indices, &format, &offset);
		add("index buffer", indices);
		add("index format and offset", format);
		add("index format and offset", offset);
		com_array<ID3D11Buffer, vertex_slots> vertices;
		std::array<UINT, vertex_slots> strides{}, offsets{};
		context->IAGetVertexBuffers(0, vertex_slots, out(vertices), strides.data(), offsets.data());
		add("vertex buffers", vertices);
		add("vertex strides", strides);
		add("vertex offsets", offsets);

#define FGUI_CAPTURE(index, stage, type) { \
		ComPtr<type> shader; \
		com_array<ID3D11ClassInstance, 4> instances; \
		UINT used = UINT(instances.size()); \
		context->stage##GetShader(&shader, out(instances), &used); \
		add(#stage " shader", shader); \
		add(#stage " class instances", used); \
		add(#stage " class instances", instances); \
		com_array<ID3D11Buffer, constant_slots> constants; \
		std::array<UINT, constant_slots> first{}, size{}; \
		context1->stage##GetConstantBuffers1(0, constant_slots, out(constants), first.data(), size.data()); \
		add(#stage " constant buffers", constants); \
		add(#stage " constant buffer ranges", first); \
		add(#stage " constant buffer ranges", size); \
		com_array<ID3D11ShaderResourceView, resource_slots> resources; \
		context->stage##GetShaderResources(0, resource_slots, out(resources)); \
		add(#stage " shader resources", resources); \
		com_array<ID3D11SamplerState, sampler_slots> samplers; \
		context->stage##GetSamplers(0, sampler_slots, out(samplers)); \
		add(#stage " samplers", samplers); \
	}
		FGUI_STAGES(FGUI_CAPTURE)
#undef FGUI_CAPTURE

		com_array<ID3D11UnorderedAccessView, D3D11_1_UAV_SLOT_COUNT> compute;
		context->CSGetUnorderedAccessViews(0, uavs, out(compute));
		add("CS unordered access views", compute);
		com_array<ID3D11Buffer, D3D11_SO_BUFFER_SLOT_COUNT> streams;
		context->SOGetTargets(D3D11_SO_BUFFER_SLOT_COUNT, out(streams));
		add("stream output targets", streams);
		ComPtr<ID3D11Predicate> predicate;
		BOOL value = FALSE;
		context->GetPredication(&predicate, &value);
		add("predicate", predicate);
		add("predicate value", value);
	}

	bool c_dx11_state::matches(const c_dx11_state& expected, const char* label) const {
		FGUI_CHECK(m_rows.size() == expected.m_rows.size());
		bool same = true;
		for (size_t i = 0; i < m_rows.size(); ++i) {
			if (m_rows[i] == expected.m_rows[i])
				continue;
			std::printf("%s changed: %s\n", label, m_rows[i].first.c_str());
			same = false;
		}
		std::fflush(stdout); // the runtime can crash on what a wrong restore left behind
		return same;
	}

	template <typename t>
	const ComPtr<t>& c_dx11_host::keep(const ComPtr<t>& object) {
		m_objects.push_back(object);
		return object;
	}

	c_dx11_host::c_dx11_host(D3D_FEATURE_LEVEL level, D3D_DRIVER_TYPE driver, UINT flags) {
		const auto debug = DXGIGetDebugInterface1(0, IID_PPV_ARGS(&m_debug));
		if (!unavailable(debug))
			FGUI_HR(debug);
		auto create = [&](UINT layer) {
			return D3D11CreateDevice(nullptr, driver, nullptr, flags | layer, &level, 1, D3D11_SDK_VERSION, &m_device, nullptr, &m_context);
		};
		auto hr = create(D3D11_CREATE_DEVICE_DEBUG);
		m_layer = hr != DXGI_ERROR_SDK_COMPONENT_MISSING;
		if (!m_layer)
			hr = create(0);
		if (hr == DXGI_ERROR_UNSUPPORTED || hr == E_INVALIDARG)
			FGUI_SKIP("no DX11 device for this driver type and feature level");
		FGUI_HR(hr);
	}

	c_dx11_host::~c_dx11_host() {
		if (m_context)
			m_context->ClearState();
		if (std::uncaught_exceptions()) {
			try {
				check_messages();
			} catch (...) {
				std::fprintf(stderr, "debug queue check failed during unwind\n");
			}
		}
	}

	s_hosted_dx11_config c_dx11_host::config() const {
		s_hosted_dx11_config config;
		config.m_device = m_device.Get();
		config.m_context = m_context.Get();
		return config;
	}

	ComPtr<ID3D11Texture2D> c_dx11_host::make_texture(const D3D11_TEXTURE2D_DESC& desc) {
		ComPtr<ID3D11Texture2D> texture;
		FGUI_HR(m_device->CreateTexture2D(&desc, nullptr, &texture));
		return keep(texture);
	}

	ComPtr<ID3D11RenderTargetView> c_dx11_host::make_view(ID3D11Resource* resource, const D3D11_RENDER_TARGET_VIEW_DESC& desc) {
		ComPtr<ID3D11RenderTargetView> view;
		FGUI_HR(m_device->CreateRenderTargetView(resource, &desc, &view));
		return keep(view);
	}

	s_host_target c_dx11_host::make_target(UINT width, UINT height, DXGI_FORMAT format, UINT samples) {
		D3D11_TEXTURE2D_DESC desc{};
		desc.Width = width;
		desc.Height = height;
		desc.MipLevels = desc.ArraySize = 1;
		desc.Format = format;
		desc.SampleDesc.Count = samples;
		desc.BindFlags = D3D11_BIND_RENDER_TARGET;
		if (samples == 1 && format == DXGI_FORMAT_R8G8B8A8_UNORM && m_device->GetFeatureLevel() >= D3D_FEATURE_LEVEL_11_0)
			desc.BindFlags |= D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
		s_host_target target;
		target.m_texture = make_texture(desc);
		target.m_width = width;
		target.m_height = height;
		FGUI_HR(m_device->CreateRenderTargetView(target.m_texture.Get(), nullptr, &target.m_view));
		keep(target.m_view);
		return target;
	}

	void c_dx11_host::create_window() {
		m_hwnd.reset(CreateWindowExW(WS_EX_NOACTIVATE, L"STATIC", nullptr, WS_POPUP, 0, 0, 96, 64, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr));
		FGUI_CHECK(m_hwnd && !IsWindowVisible(m_hwnd.get()));
	}

	void c_dx11_host::make_swapchain(UINT width, UINT height) {
		create_window();
		ComPtr<IDXGIDevice> dxgi;
		ComPtr<IDXGIAdapter> adapter;
		ComPtr<IDXGIFactory2> factory;
		FGUI_HR(m_device.As(&dxgi));
		FGUI_HR(dxgi->GetAdapter(&adapter));
		FGUI_HR(adapter->GetParent(IID_PPV_ARGS(&factory)));
		DXGI_SWAP_CHAIN_DESC1 desc{};
		desc.Width = width;
		desc.Height = height;
		desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		desc.SampleDesc.Count = 1;
		desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT | DXGI_USAGE_SHADER_INPUT;
		desc.BufferCount = 2;
		desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
		ComPtr<IDXGISwapChain1> chain;
		FGUI_HR(factory->CreateSwapChainForHwnd(m_device.Get(), m_hwnd.get(), &desc, nullptr, nullptr, &chain));
		FGUI_HR(chain.As(&m_swapchain));
	}

	void c_dx11_host::resize_swapchain(UINT width, UINT height, DXGI_FORMAT format) {
		m_context->ClearState();
		FGUI_HR(m_swapchain->ResizeBuffers(0, width, height, format, 0));
	}

	s_host_target c_dx11_host::back_buffer() {
		s_host_target target;
		FGUI_HR(m_swapchain->GetBuffer(0, IID_PPV_ARGS(&target.m_texture)));
		D3D11_TEXTURE2D_DESC desc{};
		target.m_texture->GetDesc(&desc);
		target.m_width = desc.Width;
		target.m_height = desc.Height;
		FGUI_HR(m_device->CreateRenderTargetView(target.m_texture.Get(), nullptr, &target.m_view));
		return target;
	}

	void c_dx11_host::present() {
		const auto hr = m_swapchain->Present(0, 0);
		FGUI_CHECK(hr == S_OK || hr == DXGI_STATUS_OCCLUDED);
	}

	void c_dx11_host::clear(const s_host_target& target, const rgba& color) {
		const float values[] = { color[0] / 255.f, color[1] / 255.f, color[2] / 255.f, color[3] / 255.f };
		m_context->ClearRenderTargetView(target.m_view.Get(), values);
	}

	std::vector<UINT> c_dx11_host::read_words(const s_host_target& target) {
		D3D11_TEXTURE2D_DESC desc{};
		D3D11_RENDER_TARGET_VIEW_DESC view{};
		target.m_texture->GetDesc(&desc);
		target.m_view->GetDesc(&view);
		desc.Width = target.m_width;
		desc.Height = target.m_height;
		desc.MipLevels = desc.ArraySize = 1;
		desc.MiscFlags = desc.BindFlags = 0;
		desc.Format = view.Format;
		ComPtr<ID3D11Texture2D> source = target.m_texture, staging;
		UINT subresource = target.m_subresource;
		if (desc.SampleDesc.Count > 1) {
			desc.SampleDesc = { 1, 0 };
			FGUI_HR(m_device->CreateTexture2D(&desc, nullptr, &source));
			m_context->ResolveSubresource(source.Get(), 0, target.m_texture.Get(), subresource, view.Format);
			subresource = 0;
		}
		desc.Usage = D3D11_USAGE_STAGING;
		desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		FGUI_HR(m_device->CreateTexture2D(&desc, nullptr, &staging));
		m_context->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, source.Get(), subresource, nullptr);
		D3D11_MAPPED_SUBRESOURCE mapped{};
		FGUI_HR(m_context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped));
		std::vector<UINT> words(size_t(desc.Width) * desc.Height);
		for (UINT y = 0; y < desc.Height; ++y)
			std::memcpy(words.data() + size_t(y) * desc.Width, static_cast<const uint8_t*>(mapped.pData) + size_t(y) * mapped.RowPitch, desc.Width * sizeof(UINT));
		m_context->Unmap(staging.Get(), 0);
		FGUI_HR(m_device->GetDeviceRemovedReason());
		return words;
	}

	pixels c_dx11_host::read(const s_host_target& target) {
		const auto words = read_words(target);
		pixels result(words.size());
		std::memcpy(result.data(), words.data(), words.size() * sizeof(UINT));
		D3D11_RENDER_TARGET_VIEW_DESC view{};
		target.m_view->GetDesc(&view);
		if (view.Format == DXGI_FORMAT_B8G8R8A8_UNORM) {
			for (auto& pixel : result)
				std::swap(pixel[0], pixel[2]);
		}
		return result;
	}

	ComPtr<ID3D11Buffer> c_dx11_host::make_buffer(UINT bytes, UINT bind, const void* data, UINT stride) {
		D3D11_BUFFER_DESC desc{};
		desc.ByteWidth = bytes;
		desc.BindFlags = bind;
		desc.StructureByteStride = stride;
		desc.MiscFlags = stride ? D3D11_RESOURCE_MISC_BUFFER_STRUCTURED : 0;
		const std::vector<uint8_t> zeros(bytes);
		const D3D11_SUBRESOURCE_DATA init{ data ? data : zeros.data(), 0, 0 };
		ComPtr<ID3D11Buffer> buffer;
		FGUI_HR(m_device->CreateBuffer(&desc, &init, &buffer));
		return keep(buffer);
	}

	ComPtr<ID3D11UnorderedAccessView> c_dx11_host::make_uav(UINT flags) {
		const auto buffer = make_buffer(64, D3D11_BIND_UNORDERED_ACCESS, nullptr, 16);
		D3D11_UNORDERED_ACCESS_VIEW_DESC desc{};
		desc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
		desc.Buffer.NumElements = 4;
		desc.Buffer.Flags = flags;
		ComPtr<ID3D11UnorderedAccessView> view;
		FGUI_HR(m_device->CreateUnorderedAccessView(buffer.Get(), &desc, &view));
		return keep(view);
	}

	ComPtr<ID3D11Buffer> c_dx11_host::make_staging(UINT bytes) {
		D3D11_BUFFER_DESC desc{};
		desc.ByteWidth = bytes;
		desc.Usage = D3D11_USAGE_STAGING;
		desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		ComPtr<ID3D11Buffer> staging;
		FGUI_HR(m_device->CreateBuffer(&desc, nullptr, &staging));
		return staging;
	}

	void c_dx11_host::create_stage_state(UINT stage, const char* source) {
		static constexpr const char* entries[] = { "vs", "hs", "ds", "gs", "ps", "cs" };
		static constexpr const char* targets[] = { "vs_5_0", "hs_5_0", "ds_5_0", "gs_5_0", "ps_5_0", "cs_5_0" };
		const auto code = compile(source, entries[stage], targets[stage]);
		const auto data = code->GetBufferPointer();
		const auto size = code->GetBufferSize();
		ComPtr<ID3D11ClassLinkage> linkage;
		FGUI_HR(m_device->CreateClassLinkage(&linkage));
		keep(linkage);
		ComPtr<ID3D11ClassInstance> instance;
		const auto link = [&] {
			FGUI_HR(linkage->GetClassInstance("flat_one", 0, &instance));
			keep(instance);
		};
		switch (stage) {
		case 0: {
			ComPtr<ID3D11VertexShader> shader;
			FGUI_HR(m_device->CreateVertexShader(data, size, linkage.Get(), &shader));
			link();
			m_context->VSSetShader(keep(shader).Get(), instance.GetAddressOf(), 1);
			const D3D11_INPUT_ELEMENT_DESC element{ "POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 5, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 };
			ComPtr<ID3D11InputLayout> layout;
			FGUI_HR(m_device->CreateInputLayout(&element, 1, data, size, &layout));
			m_context->IASetInputLayout(keep(layout).Get());
			break;
		}
		case 1: {
			ComPtr<ID3D11HullShader> shader;
			FGUI_HR(m_device->CreateHullShader(data, size, linkage.Get(), &shader));
			link();
			m_context->HSSetShader(keep(shader).Get(), instance.GetAddressOf(), 1);
			break;
		}
		case 2: {
			ComPtr<ID3D11DomainShader> shader;
			FGUI_HR(m_device->CreateDomainShader(data, size, linkage.Get(), &shader));
			link();
			m_context->DSSetShader(keep(shader).Get(), instance.GetAddressOf(), 1);
			break;
		}
		case 3: {
			// writes to the bound stream output target as well
			const D3D11_SO_DECLARATION_ENTRY entry{ 0, "SV_Position", 0, 0, 4, 0 };
			ComPtr<ID3D11GeometryShader> shader;
			FGUI_HR(m_device->CreateGeometryShaderWithStreamOutput(data, size, &entry, 1, &stream_stride, 1, 0, linkage.Get(), &shader));
			link();
			m_context->GSSetShader(keep(shader).Get(), instance.GetAddressOf(), 1);
			break;
		}
		case 4: {
			ComPtr<ID3D11PixelShader> shader;
			FGUI_HR(m_device->CreatePixelShader(data, size, linkage.Get(), &shader));
			link();
			m_context->PSSetShader(keep(shader).Get(), instance.GetAddressOf(), 1);
			break;
		}
		default: {
			ComPtr<ID3D11ComputeShader> shader;
			FGUI_HR(m_device->CreateComputeShader(data, size, linkage.Get(), &shader));
			link();
			m_context->CSSetShader(keep(shader).Get(), instance.GetAddressOf(), 1);
		}
		}
	}

	void c_dx11_host::bind_everything(const s_host_target& target, target_use use, bool offsets) {
		auto* const c = m_context.Get();
		const auto c1 = ranged(c);
		for (UINT stage = 0; stage < stages; ++stage)
			create_stage_state(stage, stage_source);

		// slot 1 stays empty between two targets. unordered access views begin behind them, and with a gap
		const auto first = make_target(target.m_width, target.m_height), second = make_target(target.m_width, target.m_height);
		ID3D11RenderTargetView* targets[] = { use == target_use::output ? target.m_view.Get() : first.m_view.Get(), nullptr, second.m_view.Get() };
		D3D11_TEXTURE2D_DESC depth_desc{};
		depth_desc.Width = target.m_width;
		depth_desc.Height = target.m_height;
		depth_desc.MipLevels = depth_desc.ArraySize = 1;
		depth_desc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
		depth_desc.SampleDesc.Count = 1;
		depth_desc.BindFlags = D3D11_BIND_DEPTH_STENCIL;
		ComPtr<ID3D11DepthStencilView> depth;
		FGUI_HR(m_device->CreateDepthStencilView(make_texture(depth_desc).Get(), nullptr, &depth));
		keep(depth);
		constexpr UINT first_uav = 5;
		m_counters = { make_uav(D3D11_BUFFER_UAV_FLAG_COUNTER), make_uav(D3D11_BUFFER_UAV_FLAG_COUNTER) };
		std::array<ID3D11UnorderedAccessView*, D3D11_1_UAV_SLOT_COUNT> written{};
		std::array<UINT, D3D11_1_UAV_SLOT_COUNT> counts{};
		counts.fill(counter_value);
		const UINT uavs = uav_slots(c) - first_uav;
		written[0] = m_counters[0].Get();
		written[uavs - 1] = make_uav(D3D11_BUFFER_UAV_FLAG_APPEND).Get();
		c->OMSetRenderTargetsAndUnorderedAccessViews(3, targets, depth.Get(), first_uav, uavs, written.data(), counts.data());

		D3D11_BLEND_DESC blend{};
		blend.IndependentBlendEnable = TRUE;
		for (auto& rt : blend.RenderTarget)
			rt = { TRUE, D3D11_BLEND_BLEND_FACTOR, D3D11_BLEND_ONE, D3D11_BLEND_OP_REV_SUBTRACT, D3D11_BLEND_ZERO, D3D11_BLEND_ONE, D3D11_BLEND_OP_MAX, 5 };
		ComPtr<ID3D11BlendState> blend_state;
		FGUI_HR(m_device->CreateBlendState(&blend, &blend_state));
		const float factor[] = { .1f, .2f, .3f, .4f };
		c->OMSetBlendState(keep(blend_state).Get(), factor, 0x5a5a5a5a);
		D3D11_DEPTH_STENCIL_DESC depth_stencil{};
		depth_stencil.DepthEnable = depth_stencil.StencilEnable = TRUE;
		depth_stencil.DepthFunc = D3D11_COMPARISON_NEVER;
		depth_stencil.FrontFace = depth_stencil.BackFace = { D3D11_STENCIL_OP_INCR, D3D11_STENCIL_OP_DECR, D3D11_STENCIL_OP_ZERO, D3D11_COMPARISON_LESS };
		ComPtr<ID3D11DepthStencilState> depth_state;
		FGUI_HR(m_device->CreateDepthStencilState(&depth_stencil, &depth_state));
		c->OMSetDepthStencilState(keep(depth_state).Get(), 0x3c);

		const D3D11_RASTERIZER_DESC rasterizer{ D3D11_FILL_WIREFRAME, D3D11_CULL_FRONT, TRUE, 3, .5f, 2.f, FALSE, TRUE, FALSE, TRUE };
		ComPtr<ID3D11RasterizerState> raster_state;
		FGUI_HR(m_device->CreateRasterizerState(&rasterizer, &raster_state));
		c->RSSetState(keep(raster_state).Get());
		std::array<D3D11_VIEWPORT, 11> viewports;
		std::array<D3D11_RECT, 13> scissors;
		for (UINT i = 0; i < viewports.size(); ++i)
			viewports[i] = { 2.f + i, 7.f + i, 20.f + i, 12.f + i, .1f + .01f * i, .7f };
		for (int i = 0; i < int(scissors.size()); ++i)
			scissors[i] = { 3 + i, 5 + i, 11 + i, 13 + i };
		c->RSSetViewports(UINT(viewports.size()), viewports.data());
		c->RSSetScissorRects(UINT(scissors.size()), scissors.data());

		// the input layout came with the vertex shader
		c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_9_CONTROL_POINT_PATCHLIST);
		std::array<ComPtr<ID3D11Buffer>, 3> buffers;
		for (auto& buffer : buffers)
			buffer = make_buffer(1024, D3D11_BIND_VERTEX_BUFFER | D3D11_BIND_INDEX_BUFFER);
		c->IASetIndexBuffer(buffers[1].Get(), DXGI_FORMAT_R32_UINT, 64);
		ID3D11Buffer* vertices[vertex_slots];
		UINT strides[vertex_slots], vertex_offsets[vertex_slots];
		for (UINT i = 0; i < vertex_slots; ++i) {
			vertices[i] = buffers[i % 3].Get();
			strides[i] = 4 + i * 4;
			vertex_offsets[i] = 16 + i * 8;
		}
		c->IASetVertexBuffers(0, vertex_slots, vertices, strides, vertex_offsets);

		std::array<ComPtr<ID3D11ShaderResourceView>, 5> views;
		for (auto& view : views) {
			D3D11_TEXTURE2D_DESC desc{};
			desc.Width = desc.Height = desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
			desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
			desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
			FGUI_HR(m_device->CreateShaderResourceView(make_texture(desc).Get(), nullptr, &view));
			keep(view);
		}
		ComPtr<ID3D11ShaderResourceView> alias;
		if (use == target_use::input) {
			FGUI_HR(m_device->CreateShaderResourceView(target.m_texture.Get(), nullptr, &alias));
			keep(alias);
		}
		std::array<ComPtr<ID3D11SamplerState>, 3> samplers;
		for (UINT i = 0; i < samplers.size(); ++i) {
			const D3D11_SAMPLER_DESC desc{ D3D11_FILTER_ANISOTROPIC, D3D11_TEXTURE_ADDRESS_WRAP, D3D11_TEXTURE_ADDRESS_MIRROR, D3D11_TEXTURE_ADDRESS_WRAP,
				.5f, 4 + i, D3D11_COMPARISON_NEVER, {}, 0, 3 };
			FGUI_HR(m_device->CreateSamplerState(&desc, &samplers[i]));
			keep(samplers[i]);
		}
		const auto constants = make_buffer(32768, D3D11_BIND_CONSTANT_BUFFER);
		const auto other_constants = make_buffer(256, D3D11_BIND_CONSTANT_BUFFER);

#define FGUI_BIND(index, stage, type) { \
		ID3D11Buffer* blocks[constant_slots]; \
		UINT starts[constant_slots], sizes[constant_slots]; \
		for (UINT i = 0; i < constant_slots; ++i) { \
			blocks[i] = offsets || i % 2 ? constants.Get() : other_constants.Get(); \
			starts[i] = 16 * (1 + index * constant_slots + i); \
			sizes[i] = 16 * (1 + i % 3); \
		} \
		if (offsets) \
			c1->stage##SetConstantBuffers1(0, constant_slots, blocks, starts, sizes); \
		else \
			c->stage##SetConstantBuffers(0, constant_slots, blocks); \
		ID3D11ShaderResourceView* inputs[resource_slots]; \
		for (UINT i = 0; i < resource_slots; ++i) \
			inputs[i] = i % 11 == 3 ? nullptr : views[(i + index) % views.size()].Get(); \
		if (alias) \
			inputs[0] = inputs[6 + index] = inputs[resource_slots - 1] = alias.Get(); \
		c->stage##SetShaderResources(0, resource_slots, inputs); \
		ID3D11SamplerState* filters[sampler_slots]; \
		for (UINT i = 0; i < sampler_slots; ++i) \
			filters[i] = samplers[(i + index) % samplers.size()].Get(); \
		c->stage##SetSamplers(0, sampler_slots, filters); \
	}
		FGUI_STAGES(FGUI_BIND)
#undef FGUI_BIND

		std::array<ID3D11UnorderedAccessView*, D3D11_1_UAV_SLOT_COUNT> compute{};
		ComPtr<ID3D11UnorderedAccessView> image;
		if (use == target_use::written) {
			FGUI_HR(m_device->CreateUnorderedAccessView(target.m_texture.Get(), nullptr, &image));
			keep(image);
		}
		compute[1] = m_counters[1].Get();
		compute[3] = image.Get();
		compute[uav_slots(c) - 1] = image ? nullptr : make_uav(0).Get();
		c->CSSetUnorderedAccessViews(0, uav_slots(c), compute.data(), counts.data());

		ID3D11Buffer* streams[] = { make_buffer(256, D3D11_BIND_STREAM_OUTPUT).Get(), nullptr, make_buffer(256, D3D11_BIND_STREAM_OUTPUT).Get() };
		const UINT stream_offsets[] = { 32, 0, 48 };
		c->SOSetTargets(3, streams, stream_offsets);

		// nothing was drawn inside this query, so its result is false and drawing is skipped while it is compared with false
		const D3D11_QUERY_DESC query{ D3D11_QUERY_OCCLUSION_PREDICATE, 0 };
		ComPtr<ID3D11Predicate> predicate;
		FGUI_HR(m_device->CreatePredicate(&query, &predicate));
		keep(predicate);
		c->Begin(predicate.Get());
		c->End(predicate.Get());
		c->SetPredication(predicate.Get(), FALSE);
	}

	void c_dx11_host::release_predicate() {
		// control: it did suppress drawing until now
		const auto probe = make_target(1, 1);
		ComPtr<ID3D11Predicate> predicate;
		BOOL value = FALSE;
		m_context->GetPredication(&predicate, &value);
		m_context->SetPredication(nullptr, FALSE);
		clear(probe, { 1, 2, 3, 4 });
		m_context->SetPredication(predicate.Get(), value);
		clear(probe, { 5, 6, 7, 8 });
		m_context->SetPredication(nullptr, FALSE);
		FGUI_CHECK(read(probe).front() == (rgba{ 1, 2, 3, 4 }));
	}

	void c_dx11_host::check_counters() {
		FGUI_CHECK(m_counters.size() == 2);
		const auto copy = make_staging(sizeof(UINT));
		for (size_t i = 0; i < m_counters.size(); ++i) {
			m_context->CopyStructureCount(copy.Get(), 0, m_counters[i].Get());
			D3D11_MAPPED_SUBRESOURCE mapped{};
			FGUI_HR(m_context->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &mapped));
			const UINT value = *static_cast<const UINT*>(mapped.pData);
			m_context->Unmap(copy.Get(), 0);
			if (value != counter_value)
				std::printf("%s hidden counter %u instead of %u\n", i ? "CS" : "output", value, counter_value);
			FGUI_CHECK(value == counter_value);
		}
	}

	void c_dx11_host::draw_background(const s_host_target& target) {
		FGUI_CHECK(target.m_width == 96 && target.m_height == 64);
		clear(target, clear_color);
		const auto vertex_code = compile(draw_source, "vs", "vs_5_0"), pixel_code = compile(draw_source, "ps", "ps_5_0");
		ComPtr<ID3D11VertexShader> vertex_shader;
		ComPtr<ID3D11PixelShader> pixel_shader;
		ComPtr<ID3D11InputLayout> layout;
		FGUI_HR(m_device->CreateVertexShader(vertex_code->GetBufferPointer(), vertex_code->GetBufferSize(), nullptr, &vertex_shader));
		FGUI_HR(m_device->CreatePixelShader(pixel_code->GetBufferPointer(), pixel_code->GetBufferSize(), nullptr, &pixel_shader));
		const D3D11_INPUT_ELEMENT_DESC elements[] = {
			{ "POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
			{ "COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 }
		};
		FGUI_HR(m_device->CreateInputLayout(elements, 2, vertex_code->GetBufferPointer(), vertex_code->GetBufferSize(), &layout));

		// both quads in one buffer, behind an unused vertex
		const float places[] = { -9, -9, 0, 0, 80, 0, 80, 56, 0, 56, 30, 20, 70, 20, 70, 44, 30, 44 };
		std::array<float, 9 * 4> colors{};
		for (size_t i = 1; i < 5; ++i)
			for (size_t k = 0; k < 4; ++k)
				colors[i * 4 + k] = quad_color[k] / 255.f;
		const uint16_t indices[] = { 8, 8, 0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7 };
		std::array<float, 128> constants{};
		const float place[] = { 2.f / 80, -2.f / 56, -1, 1 };
		std::copy_n(place, 4, constants.begin() + 64);
		const std::array<ComPtr<ID3D11Buffer>, 2> vertices{ make_buffer(sizeof(places), D3D11_BIND_VERTEX_BUFFER, places),
			make_buffer(sizeof(colors), D3D11_BIND_VERTEX_BUFFER, colors.data()) };
		const auto index = make_buffer(sizeof(indices), D3D11_BIND_INDEX_BUFFER, indices);
		const auto block = make_buffer(sizeof(constants), D3D11_BIND_CONSTANT_BUFFER, constants.data());
		const UINT strides[] = { 8, 16 }, offsets[] = { 8, 16 };

		const rgba texels[] = { image_color, { 0, 0, 0, 255 } };
		D3D11_TEXTURE2D_DESC desc{};
		desc.Width = 2;
		desc.Height = desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
		desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		desc.Usage = D3D11_USAGE_IMMUTABLE;
		desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		const D3D11_SUBRESOURCE_DATA init{ texels, sizeof(texels), 0 };
		ComPtr<ID3D11Texture2D> texture;
		ComPtr<ID3D11ShaderResourceView> image;
		FGUI_HR(m_device->CreateTexture2D(&desc, &init, &texture));
		FGUI_HR(m_device->CreateShaderResourceView(texture.Get(), nullptr, &image));
		const D3D11_SAMPLER_DESC sampler{ D3D11_FILTER_MIN_MAG_MIP_POINT, D3D11_TEXTURE_ADDRESS_WRAP, D3D11_TEXTURE_ADDRESS_WRAP, D3D11_TEXTURE_ADDRESS_WRAP,
			0, 1, D3D11_COMPARISON_NEVER, {}, 0, 0 };
		ComPtr<ID3D11SamplerState> wrapped;
		FGUI_HR(m_device->CreateSamplerState(&sampler, &wrapped));

		// colors are averaged with the target through the blend factor, alpha is replaced
		D3D11_BLEND_DESC blend{};
		blend.RenderTarget[0] = { TRUE, D3D11_BLEND_BLEND_FACTOR, D3D11_BLEND_INV_BLEND_FACTOR, D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE, D3D11_BLEND_ZERO,
			D3D11_BLEND_OP_ADD, D3D11_COLOR_WRITE_ENABLE_ALL };
		ComPtr<ID3D11BlendState> mixed;
		FGUI_HR(m_device->CreateBlendState(&blend, &mixed));
		const D3D11_RASTERIZER_DESC rasterizer{ D3D11_FILL_SOLID, D3D11_CULL_BACK, FALSE, 0, 0, 0, TRUE, TRUE, FALSE, FALSE };
		ComPtr<ID3D11RasterizerState> clipped;
		FGUI_HR(m_device->CreateRasterizerState(&rasterizer, &clipped));

		auto* const c = m_context.Get();
		const float half[] = { .5f, .5f, .5f, .5f };
		const D3D11_VIEWPORT viewport{ 8, 4, 80, 56, 0, 1 };
		const D3D11_RECT scissor{ 0, 0, 60, 64 };
		const UINT first = 16, size = 16;
		c->IASetInputLayout(layout.Get());
		c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		c->IASetVertexBuffers(0, 2, vertices[0].GetAddressOf(), strides, offsets);
		c->IASetIndexBuffer(index.Get(), DXGI_FORMAT_R16_UINT, 4);
		c->VSSetShader(vertex_shader.Get(), nullptr, 0);
		ranged(c)->VSSetConstantBuffers1(0, 1, block.GetAddressOf(), &first, &size);
		c->PSSetShader(pixel_shader.Get(), nullptr, 0);
		c->PSSetShaderResources(0, 1, image.GetAddressOf());
		c->PSSetSamplers(0, 1, wrapped.GetAddressOf());
		c->OMSetBlendState(mixed.Get(), half, UINT_MAX);
		c->RSSetState(clipped.Get());
		c->RSSetViewports(1, &viewport);
		c->RSSetScissorRects(1, &scissor);
		c->OMSetRenderTargets(1, target.m_view.GetAddressOf(), nullptr);
		c->DrawIndexed(6, 0, 0);
	}

	void c_dx11_host::draw_foreground() {
		m_context->DrawIndexed(6, 6, 0);
	}

	pixels c_dx11_host::scene(bool foreground, const std::function<void(pixels&)>& between) {
		pixels result(96 * 64, clear_color);
		const auto mix = [&](int left, int top, int right, int bottom, const rgba& color) {
			for (int y = top; y < bottom; ++y) {
				for (int x = left; x < right; ++x) {
					auto& pixel = result[size_t(y) * 96 + x];
					for (size_t c = 0; c < 3; ++c) {
						FGUI_CHECK((pixel[c] + color[c]) % 2 == 0); // no rounding to argue about
						pixel[c] = uint8_t((pixel[c] + color[c]) / 2);
					}
				}
			}
		};
		mix(8, 4, 60, 60, quad_color);
		if (between)
			between(result);
		if (foreground)
			mix(38, 24, 60, 48, image_color);
		return result;
	}

	void c_dx11_host::stream_vertex() {
		if (!m_stream) {
			const auto code = compile(stream_source, "vs", "vs_5_0");
			ComPtr<ID3D11VertexShader> vertex_shader;
			ComPtr<ID3D11GeometryShader> stream_shader;
			ComPtr<ID3D11InputLayout> layout;
			const D3D11_SO_DECLARATION_ENTRY entry{ 0, "SV_Position", 0, 0, 4, 0 };
			const D3D11_INPUT_ELEMENT_DESC element{ "POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 };
			FGUI_HR(m_device->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &vertex_shader));
			FGUI_HR(m_device->CreateGeometryShaderWithStreamOutput(code->GetBufferPointer(), code->GetBufferSize(), &entry, 1, &stream_stride, 1,
				D3D11_SO_NO_RASTERIZED_STREAM, nullptr, &stream_shader));
			FGUI_HR(m_device->CreateInputLayout(&element, 1, code->GetBufferPointer(), code->GetBufferSize(), &layout));
			float values[4 * 4];
			for (int i = 0; i < 16; ++i)
				values[i] = i + 1.f;
			const auto vertices = make_buffer(sizeof(values), D3D11_BIND_VERTEX_BUFFER, values);
			m_stream = make_buffer(4096, D3D11_BIND_STREAM_OUTPUT);
			const UINT offset = 0;
			m_context->IASetInputLayout(layout.Get());
			m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_POINTLIST);
			m_context->IASetVertexBuffers(0, 1, vertices.GetAddressOf(), &stream_stride, &offset);
			m_context->VSSetShader(vertex_shader.Get(), nullptr, 0);
			m_context->GSSetShader(stream_shader.Get(), nullptr, 0);
			m_context->SOSetTargets(1, m_stream.GetAddressOf(), &offset);
		}
		FGUI_CHECK(m_streamed < 4);
		m_context->Draw(1, m_streamed++);
	}

	void c_dx11_host::check_stream() {
		const auto copy = make_staging(4096);
		m_context->CopyResource(copy.Get(), m_stream.Get());
		D3D11_MAPPED_SUBRESOURCE mapped{};
		FGUI_HR(m_context->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &mapped));
		std::array<float, 1024> values;
		std::memcpy(values.data(), mapped.pData, sizeof(values));
		m_context->Unmap(copy.Get(), 0);
		for (UINT i = 0; i < values.size(); ++i) {
			const float expected = i < m_streamed * 4 ? i + 1.f : 0.f;
			if (values[i] != expected)
				std::printf("stream output value %u: %g instead of %g\n", i, values[i], expected);
			FGUI_CHECK(values[i] == expected);
		}
	}

	std::vector<ULONG> c_dx11_host::references() const {
		std::vector<ULONG> counts;
		for (const auto& object : m_objects) {
			object->AddRef();
			counts.push_back(object->Release());
		}
		return counts;
	}

	std::vector<std::string> c_dx11_host::live_objects() {
		std::vector<std::string> found;
		if (!m_layer)
			return found;
		check_messages();
		ComPtr<ID3D11Debug> debug;
		ComPtr<ID3D11InfoQueue> queue;
		FGUI_HR(m_device.As(&debug));
		FGUI_HR(m_device.As(&queue));
		m_context->Flush(); // released objects are destroyed late
		queue->ClearStoredMessages();
		FGUI_HR(debug->ReportLiveDeviceObjects(D3D11_RLDO_DETAIL));
		const auto read = [&](UINT64 i, void* data, SIZE_T* size) { return queue->GetMessage(i, static_cast<D3D11_MESSAGE*>(data), size); };
		read_queue(read, queue->GetNumStoredMessages(), [&](const void* data) {
			const std::string text = static_cast<const D3D11_MESSAGE*>(data)->pDescription;
			const auto refs = text.find("Refcount: ");
			// what only the runtime still refers to is on its way out
			if (refs != std::string::npos && text.compare(refs + 10, 1, "0") != 0)
				found.push_back(text.substr(0, text.find(", IntRef")));
			return false;
		});
		FGUI_CHECK(queue->GetNumMessagesDiscardedByMessageCountLimit() == 0 && !found.empty());
		queue->ClearStoredMessages();
		if (m_debug)
			m_debug->ClearStoredMessages(DXGI_DEBUG_ALL);
		std::sort(found.begin(), found.end());
		return found;
	}

	void c_dx11_host::check_messages() {
		if (!m_layer || !m_device)
			return;
		ComPtr<ID3D11InfoQueue> queue;
		FGUI_HR(m_device.As(&queue));
		const auto read = [&](UINT64 i, void* data, SIZE_T* size) { return queue->GetMessage(i, static_cast<D3D11_MESSAGE*>(data), size); };
		UINT printed = 0; // a host without its state gets hundreds of messages, more than the log of a child may hold
		const auto problems = read_queue(read, queue->GetNumStoredMessages(), [&](const void* data) {
			const auto& message = *static_cast<const D3D11_MESSAGE*>(data);
			if (message.Severity > D3D11_MESSAGE_SEVERITY_WARNING || (m_locked_out && message.ID == D3D11_MESSAGE_ID_DEVICE_LOCKEDOUT_INTERFACE))
				return false;
			if (++printed <= 5)
				std::printf("D3D11 #%d: %.300s\n", int(message.ID), message.pDescription);
			return true;
		});
		if (printed > 5)
			std::printf("%u more messages\n", printed - 5);
		FGUI_CHECK(problems == 0 && queue->GetNumMessagesDiscardedByMessageCountLimit() == 0);
		queue->ClearStoredMessages();
	}

	void c_dx11_host::finish() {
		m_context->ClearState();
		m_objects.clear();
		m_counters.clear();
		m_stream.Reset();
		m_swapchain.Reset();
		m_context->Flush();
		FGUI_HR(m_device->GetDeviceRemovedReason());
		check_messages();
		m_context.Reset();
		m_device.Reset();
		FGUI_CHECK(!m_hwnd || (IsWindow(m_hwnd.get()) && !IsWindowVisible(m_hwnd.get())));
		m_hwnd.reset();
		if (!m_layer || !m_debug)
			FGUI_SKIP("rendered but missing D3D or DXGI debug layer");
		const auto read = [&](UINT64 i, void* data, SIZE_T* size) {
			return m_debug->GetMessage(DXGI_DEBUG_ALL, i, static_cast<DXGI_INFO_QUEUE_MESSAGE*>(data), size);
		};
		const auto problems = read_queue(read, m_debug->GetNumStoredMessages(DXGI_DEBUG_ALL), [&](const void* data) {
			const auto& message = *static_cast<const DXGI_INFO_QUEUE_MESSAGE*>(data);
			// the device's own messages were judged above
			if (message.Severity > DXGI_INFO_QUEUE_MESSAGE_SEVERITY_WARNING || message.Producer != DXGI_DEBUG_DXGI)
				return false;
			std::printf("DXGI #%d: %s\n", message.ID, message.pDescription);
			return true;
		});
		m_debug->ClearStoredMessages(DXGI_DEBUG_ALL);
		FGUI_CHECK(problems == 0);
	}

	namespace {
		constexpr size_t hook_limit = 32;
		std::array<c_dx11_hook*, hook_limit> hooks{};

		// integer arguments pass through unread, so one replacement serves every method with at most eight of them
		template <size_t index>
		HRESULT STDMETHODCALLTYPE replaced(void* self, void* a, void* b, void* c, void* d, void* e, void* f, void* g) {
			void* const arguments[] = { self, a, b, c, d, e, f, g };
			return hooks[index]->call(index, arguments);
		}

		template <size_t... index>
		constexpr std::array<void*, hook_limit> replacements(std::index_sequence<index...>) {
			return { reinterpret_cast<void*>(&replaced<index>)... };
		}

		void write_entry(void** address, void* value) {
			DWORD access = 0;
			FGUI_CHECK(VirtualProtect(address, sizeof(void*), PAGE_READWRITE, &access));
			InterlockedExchangePointer(address, value);
			FGUI_CHECK(VirtualProtect(address, sizeof(void*), access, &access));
		}
	}

	c_dx11_hook::c_dx11_hook(IUnknown* object, const std::vector<UINT>& slots, handler action)
		: m_action(std::move(action)) {
		static const auto table = replacements(std::make_index_sequence<hook_limit>{});
		for (const auto slot : slots) {
			const size_t index = std::find(hooks.begin(), hooks.end(), nullptr) - hooks.begin();
			FGUI_CHECK(index < hook_limit);
			void** address = *reinterpret_cast<void***>(object) + slot;
			hooks[index] = this;
			m_entries.push_back({ address, *address, index });
			write_entry(address, table[index]);
		}
	}

	c_dx11_hook::~c_dx11_hook() {
		for (auto entry = m_entries.rbegin(); entry != m_entries.rend(); ++entry) {
			DWORD access = 0;
			if (VirtualProtect(entry->m_address, sizeof(void*), PAGE_READWRITE, &access)) {
				InterlockedExchangePointer(entry->m_address, entry->m_original);
				VirtualProtect(entry->m_address, sizeof(void*), access, &access);
			}
			hooks[entry->m_index] = nullptr;
		}
	}

	HRESULT c_dx11_hook::call(size_t index, void* const* a) const {
		const auto entry = std::find_if(m_entries.begin(), m_entries.end(), [&](const s_entry& e) { return e.m_index == index; });
		using method = HRESULT(STDMETHODCALLTYPE*)(void*, void*, void*, void*, void*, void*, void*, void*);
		const auto native = reinterpret_cast<method>(entry->m_original);
		return m_action([&] { return native(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7]); }, a);
	}

	c_dx11_hook::handler c_dx11_hook::refuse(UINT nth, HRESULT result, UINT& calls, bool all) {
		calls = 0;
		return [nth, result, &calls, all](const std::function<HRESULT()>& native, void* const*) {
			++calls;
			return calls == nth || (all && calls > nth) ? result : native();
		};
	}

	std::vector<UINT> creation_slots() {
		std::vector<UINT> slots;
		for (UINT slot = create_buffer; slot <= last_creation; ++slot) {
			if (slot != 14) // stream output shaders take ten arguments and flashgui has none
				slots.push_back(slot);
		}
		return slots;
	}
}
