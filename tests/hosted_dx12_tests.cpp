#include "hosted_dx12_cases.h"
#include <flashgui_dx11.h>
#include "../flashgui/backend.h"
#include "../flashgui/dx12_hosted_backend.h"
#include "../flashgui/resources.h"
#include "unpaced.h"
#include <crtdbg.h>
#include <d3dcompiler.h>
#include <malloc.h>
#include <cmath>
#include <iostream>
#include <thread>

// hosted d3d12 rendering against docs/hosted_rendering_design.md: setup, misuse, recording and pixels. completion and lifetime are
// in hosted_dx12_lifetime_tests.cpp. every case also fails for a native call that a hosted context may not make
namespace {
	using namespace fgui;
	using namespace fgui::tests;

	constexpr DXGI_FORMAT accepted[] = { DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_FORMAT_R10G10B10A2_UNORM };
	constexpr DXGI_FORMAT refused_formats[] = { DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, DXGI_FORMAT_B8G8R8A8_UNORM_SRGB, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R8G8B8A8_UINT,
		DXGI_FORMAT_R8G8B8A8_TYPELESS, DXGI_FORMAT_R8_UNORM, DXGI_FORMAT_B8G8R8X8_UNORM, DXGI_FORMAT_R11G11B10_FLOAT, DXGI_FORMAT_R16G16B16A16_UNORM };

	bool is_shader_model(void* const* a) { return UINT(UINT_PTR(a[1])) == UINT(D3D12_FEATURE_SHADER_MODEL); }
	UINT64 code(HRESULT hr) { return UINT64(UINT(hr)); }

	// a colored rectangle of the application, with a pipeline of its own
	class c_painter {
	public:
		explicit c_painter(const c_dx12_host& owner, bool blend_factor = false) {
			const c_host_scope host;
			constexpr char source[] = R"(
				cbuffer place : register(b0) { float4 rect; float4 color; };
				float4 vs(uint id : SV_VertexID) : SV_Position { return float4(lerp(rect.xy, rect.zw, float2(id & 1, id >> 1)), 0, 1); }
				float4 ps() : SV_Target { return color; }
			)";
			ComPtr<ID3DBlob> vs, ps, blob;
			FGUI_CHECK(D3DCompile(source, sizeof(source) - 1, nullptr, nullptr, nullptr, "vs", "vs_5_0", 0, 0, &vs, nullptr) == S_OK);
			FGUI_CHECK(D3DCompile(source, sizeof(source) - 1, nullptr, nullptr, nullptr, "ps", "ps_5_0", 0, 0, &ps, nullptr) == S_OK);
			D3D12_ROOT_PARAMETER constants{};
			constants.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
			constants.Constants.Num32BitValues = 8;
			const D3D12_ROOT_SIGNATURE_DESC root{ 1, &constants };
			FGUI_CHECK(D3D12SerializeRootSignature(&root, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr) == S_OK);
			FGUI_CHECK(owner.device()->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&m_root)) == S_OK);
			D3D12_GRAPHICS_PIPELINE_STATE_DESC desc{};
			desc.pRootSignature = m_root.Get();
			desc.VS = { vs->GetBufferPointer(), vs->GetBufferSize() };
			desc.PS = { ps->GetBufferPointer(), ps->GetBufferSize() };
			desc.SampleMask = UINT_MAX;
			desc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
			desc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
			desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
			desc.NumRenderTargets = 1;
			desc.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
			desc.SampleDesc.Count = 1;
			auto& blend = desc.BlendState.RenderTarget[0];
			blend.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
			if (blend_factor) {
				blend.BlendEnable = TRUE;
				blend.SrcBlend = blend.SrcBlendAlpha = D3D12_BLEND_BLEND_FACTOR;
				blend.DestBlend = blend.DestBlendAlpha = D3D12_BLEND_ZERO;
				blend.BlendOp = blend.BlendOpAlpha = D3D12_BLEND_OP_ADD;
			}
			FGUI_CHECK(owner.device()->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&m_pipeline)) == S_OK);
		}
		~c_painter() {
			const c_host_scope host;
			m_pipeline.Reset();
			m_root.Reset();
		}

		// binds everything of 7.5's first row that it needs, and nothing else
		void paint(const s_recording& recording, const s_dx12_target& target, const rgba& color, int x, int y, int width, int height) const {
			const c_host_scope host;
			auto* const list = recording.list();
			const float w = float(target.m_width), h = float(target.m_height);
			const float values[] = { x / w * 2 - 1, 1 - y / h * 2, (x + width) / w * 2 - 1, 1 - (y + height) / h * 2, color[0] / 255.f, color[1] / 255.f, color[2] / 255.f, color[3] / 255.f };
			const D3D12_VIEWPORT viewport{ 0, 0, w, h, 0, 1 };
			const D3D12_RECT scissor{ 0, 0, LONG(target.m_width), LONG(target.m_height) };
			list->OMSetRenderTargets(1, &target.m_view, FALSE, nullptr);
			list->SetGraphicsRootSignature(m_root.Get());
			list->SetPipelineState(m_pipeline.Get());
			list->SetGraphicsRoot32BitConstants(0, 8, values, 0);
			list->RSSetViewports(1, &viewport);
			list->RSSetScissorRects(1, &scissor);
			list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
			list->DrawInstanced(4, 1, 0, 0);
		}

	private:
		ComPtr<ID3D12RootSignature> m_root;
		ComPtr<ID3D12PipelineState> m_pipeline;
	};

	void fill(pixels& picture, const rgba& color, int x, int y, int width, int height, int stride = 96) {
		for (int row = y; row < y + height; ++row)
			std::fill_n(picture.begin() + size_t(row) * stride + x, width, color);
	}

	void check_empty(const c_context& context) {
		FGUI_CHECK(!context.get_renderer() && !context.get_window() && !is_window_alive(context) && !is_device_lost(context) && get_render_mode(context) == render_mode::none);
		const auto info = get_hosted_info(context);
		FGUI_CHECK(!info.m_frame_slots && !info.m_unreported && !info.m_in_flight && !info.m_unknown && !info.m_pending_uploads && !info.m_retiring_textures);
	}

	// every public drawing call, with alpha, overlaps, rotation, fractions, mirroring and clips
	void draw_everything(c_renderer& r) {
		const uint8_t texels[] = { 255, 0, 0, 255, 0, 0, 255, 128, 255, 255, 255, 64, 0, 255, 0, 255 };
		const auto image = r.load_image(texels, 2, 2);
		FGUI_CHECK(image);
		r.draw_quad({ 0, 0 }, { 60, 40 }, { .1f, .12f, .15f, .9f });
		r.draw_quad({ 30, 10 }, { 30, 14 }, { 1, .5f, 0, .5f }, .4f);
		r.draw_quad({ 60, 60 }, { -20, -12 }, { 0, .8f, 1, .3f });
		r.draw_quad_outline({ 4, 4 }, { 40, 30 }, { 1, 1, 0, .8f }, 2.f, .1f);
		r.draw_line({ 2, 60 }, { 90, 20 }, { .2f, .4f, 1, 1 }, 1.f);
		r.draw_line({ 10, 10 }, { 80, 50 }, { 1, 0, .4f, .6f }, 4.f);
		r.draw_circle({ 50, 20 }, { 30, 22 }, { 0, 1, 0, .4f }, .3f);
		r.draw_circle_outline({ 44, 8 }, { 26, 26 }, { 1, 1, 1, .7f }, 0.f, 3.f);
		r.draw_triangle({ 70, 40 }, { 92, 44 }, { 78, 62 }, { 1, 0, 0, .7f });
		r.draw_image(image, { 62, 2 }, { 24, 18 }, { 1, .8f, 1, .75f });
		r.draw_image(image, { 40, 44 }, { -18, 16 });
		r.push_clip_rect({ 6, 6 }, { 60, 40 });
		r.draw_text("Hg\n\tay", { 8, 8 }, L"Verdana", 13, { 1, 1, 1, .9f });
		r.push_clip_rect_f(s_rectf::from_edges(10.4f, 9.6f, 33.3f, 25.5f));
		r.draw_quad({ 0, 0 }, { 96, 64 }, { 0, 1, 1, .25f });
		r.push_clip_rect({ 200, 200 }, { 10, 10 });
		r.draw_quad({ 0, 0 }, { 300, 300 }, opaque);
		r.pop_clip_rect();
		r.pop_clip_rect();
		r.pop_clip_rect();
		r.draw_quad_desc({ s_rectf::from_edges(3.25f, 30.5f, 21.75f, 44.125f), { .3f, .9f, .4f, .5f }, .2f });
		r.draw_circle_desc({ s_rectf::from_edges(24.3f, 30.1f, 40.9f, 41.7f), { 1, 1, 1, .5f } });
		r.draw_line_desc({ { 1.5f, 1.25f }, { 47.75f, 31.5f }, { 1, 1, 0, .5f }, 1.75f });
		r.draw_image_desc({ image, s_rectf::from_edges(47.3f, 20.2f, 31.6f, 27.9f), { 1, 1, 1, .8f } });
		r.draw_text_desc("Fj 12", { L"Verdana", 11.5f, { 24.4f, 14.6f }, { .8f, 1, .8f, 1 } });
		r.unload_image(image);
	}
}

FGUI_DX12_TEST(hosted_initialize_dx12) {
	c_dx12_host host, other(c_dx12_host::kind::independent);
	auto& watch = c_dx12_watch::get();
	const auto refuse = [&](const s_hosted_dx12_config& config, hosted_status status, s_context_config resources = {}) -> s_answer {
		c_context context(resources);
		s_hosted_result result;
		{
			const c_quiet quiet;
			result = initialize_hosted(context, config);
		}
		FGUI_CHECK(returns(result, status) && !result.m_ticket);
		check_empty(context);
		check_custody(0, 0);
		FGUI_CHECK(!watch.live_total());
		FGUI_RESULT(shutdown_hosted(context), ok);
		watch.check();
		return result;
	};
	auto config = host.config();
	config.m_device = nullptr;
	refuse(config, hosted_status::invalid_argument);
	refuse({}, hosted_status::invalid_argument);
	for (const UINT frames : { 0u, 17u, UINT_MAX })
		refuse(host.config(frames), hosted_status::invalid_argument);
	refuse(host.config(3, DXGI_FORMAT_UNKNOWN), hosted_status::invalid_argument);
	for (const auto format : refused_formats)
		refuse(host.config(3, format), hosted_status::unsupported_format);
	for (const UINT samples : { 0u, 3u, 5u, 16u, 32u })
		refuse(host.config(3, DXGI_FORMAT_R8G8B8A8_UNORM, samples), hosted_status::unsupported_format);
	for (const UINT capacity : { 0u, 255u })
		refuse(host.config(), hosted_status::invalid_argument, { capacity });

	{
		// a device without shader model 6.0, as it answers and as an old runtime refuses the question
		const c_dx12_fault older(native::device, check_feature, 1, code(S_OK), true, [](void* const* a) {
			if (is_shader_model(a))
				static_cast<D3D12_FEATURE_DATA_SHADER_MODEL*>(a[2])->HighestShaderModel = D3D_SHADER_MODEL_5_1;
			return is_shader_model(a);
		});
		refuse(host.config(), hosted_status::unsupported_device);
		FGUI_CHECK(older.calls());
	}
	{
		const c_dx12_fault oldest(native::device, check_feature, 1, code(E_INVALIDARG), true, is_shader_model);
		refuse(host.config(), hosted_status::unsupported_device);
	}
	{
		const c_dx12_fault lost(native::device, removed_reason, 1, code(DXGI_ERROR_DEVICE_HUNG), true);
		FGUI_CHECK(refuse(host.config(), hosted_status::device_lost).m_error == DXGI_ERROR_DEVICE_HUNG);
	}

	// 4.6: only the device is retained, and given back
	const auto counts = host.references();
	for (const UINT frames : { 1u, 3u, 16u, 1u, 3u }) {
		c_dx12_ui ui(host, frames);
		ui.start();
		check_custody(1, 0);
		const auto held = host.references();
		FGUI_CHECK(held.front() > counts.front() && std::equal(held.begin() + 1, held.end(), counts.begin() + 1));
		FGUI_RESULT(initialize_hosted(ui.context(), host.config()), already_initialized);
		FGUI_RESULT(initialize_hosted(ui.context(), s_hosted_dx12_config{}), already_initialized);
		ui.shutdown();
		FGUI_RESULT(shutdown_hosted(ui.context()), ok);
		check_empty(ui.context());
		FGUI_CHECK(!watch.live_total() && host.references() == counts);
		check_custody(0, 0);
	}
	for (const auto format : accepted)
		for (const UINT samples : { 1u, 2u, 4u, 8u }) {
			if (!host.renders(format, samples)) {
				refuse(host.config(1, format, samples), hosted_status::unsupported_format);
				continue;
			}
			c_dx12_ui ui(host, 1, format, samples);
			ui.start();
			ui.shutdown();
		}

	// two on one device, one on another
	const auto target = host.make_target(), far_target = other.make_target();
	c_dx12_ui first(host), second(host), third(other);
	first.start();
	second.start();
	third.start();
	check_custody(3, 0);
	check_shared_scene(host, first, target);
	check_shared_scene(other, third, far_target);
	first.shutdown();
	check_shared_scene(host, second, target);
	second.shutdown();
	check_shared_scene(other, third, far_target);
	third.shutdown();
	finish(host);
	other.finish();
}

// each creation of a setup fails once. the real result has to come out, and nothing may stay
FGUI_DX12_TEST(hosted_setup_faults_dx12) {
	c_dx12_host host;
	auto& watch = c_dx12_watch::get();
	const auto counts = host.references();
	const std::pair<native, UINT> steps[] = { { native::import, import_serialize }, { native::device, create_root_signature }, { native::import, import_blob }, { native::device, create_pipeline }, { native::device, create_descriptors },
		{ native::device, create_resource }, { native::resource, resource_map } };
	UINT total = 0;
	for (const auto& [table, slot] : steps)
		for (const HRESULT hr : { E_OUTOFMEMORY, E_INVALIDARG })
			for (UINT nth = 1;; ++nth) {
				FGUI_CHECK(nth < 20);
				c_context context;
				s_hosted_result result;
				UINT calls = 0;
				{
					const c_quiet quiet;
					const c_dx12_fault fault(table, slot, nth, code(hr));
					result = initialize_hosted(context, host.config());
					calls = fault.calls();
				}
				if (calls < nth) {
					FGUI_CHECK(returns(result, hosted_status::ok) && calls == nth - 1);
					FGUI_RESULT(shutdown_hosted(context), ok);
					break;
				}
				++total;
				if (result.m_error != hr)
					std::printf("table %d slot %u call %u: error 0x%08x\n", int(table), slot, nth, unsigned(result.m_error));
				FGUI_CHECK(returns(result, hosted_status::failed) && result.m_error == hr);
				check_empty(context);
				check_custody(0, 0);
				FGUI_CHECK(!watch.live_total() && host.references() == counts);
				FGUI_CHECK(initialize_hosted(context, host.config()) && shutdown_hosted(context));
			}
	std::printf("%u refused calls\n", total);
	FGUI_CHECK(total >= 2 * 8); // serialization, root signature, two blobs, pipeline, heap, quad buffer and its mapping
	c_dx12_ui ui(host);
	ui.start();
	check_shared_scene(host, ui, host.make_target());
	ui.shutdown();
	finish(host);
}

// 10.3, 10.4: the device goes while a setup creates something. that is no ordinary failure
FGUI_DX12_TEST(hosted_setup_loss_dx12) {
	c_dx12_host host;
	const auto counts = host.references();
	for (const auto& [table, slot] : { std::pair<native, UINT>{ native::device, create_root_signature }, { native::device, create_pipeline }, { native::device, create_descriptors },
		{ native::device, create_resource }, { native::resource, resource_map } }) {
		c_context context;
		bool gone = false;
		s_hosted_result result;
		{
			const c_quiet quiet;
			const c_dx12_fault reason(native::device, removed_reason, 1, code(DXGI_ERROR_DEVICE_HUNG), true, [&](void* const*) { return gone; });
			const c_dx12_fault fault(table, slot, 1, code(DXGI_ERROR_DEVICE_REMOVED), true, [&](void* const*) { return gone = true; });
			result = initialize_hosted(context, host.config());
		}
		FGUI_CHECK(gone && returns(result, hosted_status::device_lost) && result.m_error == DXGI_ERROR_DEVICE_HUNG);
		check_empty(context);
		check_custody(0, 0);
		FGUI_CHECK(!c_dx12_watch::get().live_total() && host.references() == counts);
		FGUI_CHECK(initialize_hosted(context, host.config()) && shutdown_hosted(context));
	}
	finish(host);
}

// 9: the device is asked once for each pair, for every ability that the pair needs, and its answer counts
FGUI_DX12_TEST(hosted_format_support_dx12) {
	enum class lack { target, blending, multisampling, levels, answer, count };
	c_dx12_host host;
	auto& watch = c_dx12_watch::get();
	const auto target = host.make_target(), smooth = host.make_target(96, 64, DXGI_FORMAT_R8G8B8A8_UNORM, 4);
	const auto answer = [&](lack what) {
		// native calls of a hook go straight through
		return [&, what](void* const* a) {
			const auto feature = D3D12_FEATURE(UINT(UINT_PTR(a[1])));
			if (feature != D3D12_FEATURE_FORMAT_SUPPORT && feature != D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS)
				return false;
			const c_host_scope scope;
			FGUI_CHECK(host.device()->CheckFeatureSupport(feature, a[2], UINT(UINT_PTR(a[3]))) == S_OK);
			if (feature == D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS) {
				if (what == lack::levels)
					static_cast<D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS*>(a[2])->NumQualityLevels = 0;
				return true;
			}
			auto& support = static_cast<D3D12_FEATURE_DATA_FORMAT_SUPPORT*>(a[2])->Support1;
			if (what == lack::target)
				support &= ~D3D12_FORMAT_SUPPORT1_RENDER_TARGET;
			if (what == lack::blending)
				support &= ~D3D12_FORMAT_SUPPORT1_BLENDABLE;
			if (what == lack::multisampling)
				support &= ~D3D12_FORMAT_SUPPORT1_MULTISAMPLE_RENDERTARGET;
			return true;
		};
	};
	for (int i = 0; i < int(lack::count); ++i)
		for (const UINT samples : { 1u, 4u }) {
			const auto what = lack(i);
			std::printf("lack %d, %u samples\n", i, samples);
			const bool matters = what == lack::target || what == lack::blending || what == lack::answer || samples > 1;
			const auto expected = matters ? hosted_status::unsupported_format : hosted_status::ok;
			const c_quiet quiet;
			c_dx12_ui later(host); // configured with a pair that works
			later.start();
			c_context context;
			const auto change = answer(what);
			const c_dx12_fault device(native::device, check_feature, 1, code(what == lack::answer ? E_FAIL : S_OK), true, [&](void* const* a) {
				return what == lack::answer ? !is_shader_model(a) : change(a);
			});
			FGUI_CHECK(returns(initialize_hosted(context, host.config(1, DXGI_FORMAT_R8G8B8A8_UNORM, samples)), expected));
			FGUI_CHECK(shutdown_hosted(context));

			const auto recording = host.record();
			auto frame = c_dx12_host::frame(recording, target);
			frame.m_format = DXGI_FORMAT_B8G8R8A8_UNORM;
			frame.m_sample_count = samples;
			for (int k = 0; k < 3; ++k) {
				watch.reset_calls();
				const auto begun = begin_frame_hosted(later.context(), frame);
				FGUI_CHECK(returns(begun, expected) && (!k || !watch.calls(native::device, check_feature)));
				if (begun) {
					later.renderer().abandon_frame();
					FGUI_RESULT(report_discarded(later.context(), begun.m_ticket), ok);
				}
			}
			host.close(recording);
			later.shutdown();
		}
	finish(host);
}

// 9: each pair has an answer of its own, whatever was asked before it in the same context
FGUI_DX12_TEST(hosted_pair_support_dx12) {
	c_dx12_host host;
	const auto target = host.make_target();
	const auto recording = host.record();
	// a device that has these counts. no two formats and no two counts agree
	const std::pair<DXGI_FORMAT, std::set<UINT>> device[] = { { DXGI_FORMAT_R8G8B8A8_UNORM, { 1, 4 } }, { DXGI_FORMAT_B8G8R8A8_UNORM, { 1, 2, 8 } }, { DXGI_FORMAT_R10G10B10A2_UNORM, { 1, 2, 4 } } };
	const c_dx12_fault levels(native::device, check_feature, 1, code(S_OK), true, [&](void* const* a) {
		if (D3D12_FEATURE(UINT(UINT_PTR(a[1]))) != D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS)
			return false;
		auto& asked = *static_cast<D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS*>(a[2]);
		asked.NumQualityLevels = 0;
		for (const auto& [format, counts] : device)
			asked.NumQualityLevels += format == asked.Format && counts.count(asked.SampleCount);
		return true;
	});
	std::vector<std::pair<DXGI_FORMAT, UINT>> order;
	for (const auto& each : device)
		for (const UINT samples : { 1u, 2u, 4u, 8u })
			order.emplace_back(each.first, samples);
	for (const bool backwards : { false, true }) {
		c_dx12_ui ui(host);
		ui.start();
		for (int round = 0; round < 2; ++round)
			for (const auto& [format, samples] : order) {
				const auto& counts = std::find_if(std::begin(device), std::end(device), [format = format](const auto& each) { return each.first == format; })->second;
				std::printf("backwards %d, format %d with %u samples\n", backwards, int(format), samples);
				auto frame = c_dx12_host::frame(recording, target);
				frame.m_format = format;
				frame.m_sample_count = samples;
				const c_quiet quiet;
				const auto begun = begin_frame_hosted(ui.context(), frame);
				FGUI_CHECK(returns(begun, counts.count(samples) ? hosted_status::ok : hosted_status::unsupported_format));
				if (begun) {
					ui.renderer().abandon_frame();
					FGUI_RESULT(report_discarded(ui.context(), begun.m_ticket), ok);
				}
			}
		ui.shutdown();
		std::reverse(order.begin(), order.end());
	}
	host.close(recording);
	finish(host);
}

FGUI_DX12_TEST(hosted_lifecycle_dx12) {
	c_dx12_host host;
	const auto target = host.make_target();
	const auto recording = host.record();
	const auto frame = c_dx12_host::frame(recording, target);
	c_hosted_ticket old;
	c_dx12_ui ui(host);
	auto& context = ui.context();
	const auto check_uninitialized = [&] {
		FGUI_RESULT(begin_frame_hosted(context, frame), not_initialized);
		FGUI_RESULT(begin_frame_hosted(context, s_hosted_dx12_frame{}), not_initialized);
		FGUI_RESULT(record_uploads_hosted(context, recording.list()), not_initialized);
		FGUI_RESULT(end_frame_hosted(context), not_initialized);
		FGUI_RESULT(report_idle(context), not_initialized);
		FGUI_RESULT(shutdown_hosted(context), ok);
		// an empty ticket is fine wherever it goes
		FGUI_RESULT(report_submitted(context, {}, host.fence(), 1), ok);
		FGUI_RESULT(report_submitted(context, {}, nullptr, 0), ok);
		FGUI_RESULT(report_completed(context, {}), ok);
		FGUI_RESULT(report_discarded(context, {}), ok);
		if (old) {
			FGUI_RESULT(report_submitted(context, old, host.fence(), 1), not_initialized);
			FGUI_RESULT(report_completed(context, old), not_initialized);
			FGUI_RESULT(report_discarded(context, old), not_initialized);
		}
		check_empty(context);
	};
	check_uninitialized();
	ui.start();
	auto& renderer = ui.renderer();
	auto& source = context.get_input();
	renderer.draw_quad({ 0, 0 }, { 96, 64 }, opaque); // 11: outside of a frame it leaves no trace, as the pixels below show
	FGUI_RESULT(end_frame_hosted(context), no_frame);
	FGUI_RESULT(record_uploads_hosted(context, recording.list()), no_frame);
	FGUI_RESULT(record_uploads_hosted(context, nullptr), no_frame);

	// nested begin: refused, the first frame goes on
	host.clear(recording, target, background);
	ui.begin(recording, target);
	old = ui.ticket(0);
	ui.quad(red, 0, 0, 48, 64);
	const auto frames = source.get_frame();
	ui.begin(recording, target);
	FGUI_RESULT(begin_frame_hosted(context, s_hosted_dx12_frame{}), frame_open);
	ui.idle();
	ui.shutdown();
	ui.unknown(0);
	ui.completed(0);
	ui.discarded(0);
	ui.submitted(0, 1);
	FGUI_CHECK(source.get_frame() == frames);
	ui.quad(blue, 48, 0, 48, 64);
	ui.end();
	FGUI_RESULT(end_frame_hosted(context), no_frame);
	auto copy = host.record();
	host.capture(copy, target);
	host.execute({ &recording, &copy });
	const auto value = host.signal();
	host.wait(value);
	ui.submitted(0, value);
	compare("nested", host.read(copy), ui.picture(0, background), 96, 64);

	// zero sizes open nothing, whatever else is wrong
	for (const auto& [width, height] : { std::pair<UINT, UINT>{ 0, 64 }, { 96, 0 }, { 0, 0 } }) {
		s_hosted_dx12_frame empty;
		empty.m_width = width;
		empty.m_height = height;
		const auto skipped = begin_frame_hosted(context, empty);
		FGUI_CHECK(returns(skipped, hosted_status::skipped) && !skipped.m_ticket);
		FGUI_RESULT(end_frame_hosted(context), no_frame);
	}

	// a plain begin gives a skipped frame. input goes on, nothing is drawn, and end_frame_hosted closes it
	const auto published = source.get_frame();
	renderer.begin_frame();
	renderer.draw_quad({ 0, 0 }, { 96, 64 }, opaque);
	FGUI_CHECK(source.get_frame() == published);
	FGUI_RESULT(end_frame_hosted(context), no_frame);
	FGUI_CHECK(source.get_frame() == published + 1);
	c_dx12_watch::get().check(); // nothing was recorded

	// a plain begin abandons an open hosted frame, whose ticket stays reportable
	auto second = host.record();
	ui.begin(second, target);
	ui.quad(red, 0, 0, 96, 64);
	ui.abandon();
	FGUI_RESULT(end_frame_hosted(context), no_frame);
	ui.discarded(ui.frame());
	for (const bool by_renderer : { true, false }) {
		ui.begin(second, target);
		renderer.begin_frame();
		renderer.draw_quad({ 0, 0 }, { 96, 64 }, opaque); // belongs to the skipped frame, so to no list
		FGUI_RESULT(report_discarded(context, ui.ticket(ui.frame())), ok); // from the plain begin on
		FGUI_RESULT(report_discarded(context, ui.ticket(ui.frame())), already_reported);
		c_dx12_watch::get().reset_calls();
		if (by_renderer)
			renderer.end_frame();
		FGUI_RESULT(end_frame_hosted(context), no_frame);
		FGUI_CHECK(!c_dx12_watch::get().all_calls(native::list) && !get_hosted_info(context).m_unreported);
		ui.forget();
	}

	// the swapchain and presentation calls of the other modes
	{
		const c_quiet quiet;
		release_swapchain_buffers(context);
		FGUI_CHECK(!recreate_swapchain_buffers(context));
		set_vsync(context, false);
		renderer.post_present();
		renderer.wait_for_gpu();
	}
	FGUI_CHECK(context.get_renderer() == &renderer && !is_device_lost(context));
	host.close(second);
	const auto empty = shutdown_hosted(context);
	FGUI_CHECK(returns(empty, hosted_status::ok));
	ui.forget();
	check_uninitialized();

	// another lifetime does not know the old tickets
	ui.start();
	FGUI_RESULT(report_submitted(context, old, host.fence(), 1), invalid_ticket);
	FGUI_RESULT(report_completed(context, old), invalid_ticket);
	FGUI_RESULT(report_discarded(context, old), invalid_ticket);
	check_shared_scene(host, ui, target);
	ui.shutdown();
	finish(host);
}

// render->end_frame() is as good as end_frame_hosted, only its result is lost
FGUI_DX12_TEST(hosted_renderer_end_dx12) {
	c_dx12_host host;
	const auto target = host.make_target();
	auto& watch = c_dx12_watch::get();
	c_dx12_ui ui(host);
	ui.start();
	auto recording = host.record();
	host.clear(recording, target, background);
	const auto begun = begin_frame_hosted(ui.context(), c_dx12_host::frame(recording, target));
	FGUI_CHECK(begun);
	watch.open(100000, recording.list(), target.m_view);
	ui.renderer().draw_quad({ 0, 0 }, { 96, 64 }, { 0, 0, 1, 1 });
	watch.set_phase(phase::end);
	ui.renderer().end_frame();
	watch.set_phase(phase::other);
	watch.check();
	FGUI_RESULT(end_frame_hosted(ui.context()), no_frame);
	host.capture(recording, target);
	FGUI_RESULT(shutdown_hosted(ui.context()), unreported);
	const auto value = host.submit(recording);
	FGUI_RESULT(report_submitted(ui.context(), begun.m_ticket, host.fence(), value), ok);
	host.wait(value);
	compare("renderer end", host.read(recording), pixels(96 * 64, blue), 96, 64);
	watch.resolve(100000);
	ui.shutdown();
	finish(host);
}

namespace {
	// what is wrong with a call, in the order in which 11 looks at it, and 5.2 for the reports
	struct s_judge {
		hosted_status m_status = hosted_status::ok;
		void look(bool wrong, hosted_status status) {
			if (m_status == hosted_status::ok && wrong)
				m_status = status;
		}
	};

	// frames that are only recorded: a sent one waits for a value that never comes
	struct s_order_case {
		c_dx12_ui m_ui;
		s_recording m_open;
		std::vector<s_recording> m_closed;

		s_order_case(c_dx12_host& host, UINT slots) : m_ui(host, slots), m_open(host.record()) {
			// every setup prints a line, and the isolated runner limits the log
			std::stringbuf text;
			auto* const shown = std::cout.rdbuf(&text);
			m_ui.start();
			std::cout.rdbuf(shown);
		}
	};
}

// every combination of mistakes against the order of checks. a call that is refused leaves everything as it was
FGUI_DX12_TEST(hosted_check_order_dx12) {
	c_dx12_host host, other(c_dx12_host::kind::independent);
	auto& watch = c_dx12_watch::get();
	const auto target = host.make_target();
	const auto far_recording = other.record(), bundle = host.record(D3D12_COMMAND_LIST_TYPE_BUNDLE);
	const auto far_fence = other.make_fence(), never = host.make_fence();
	c_dx12_ui neighbor(host);
	neighbor.start();
	const auto foreign_recording = host.record();
	neighbor.begin(foreign_recording, target);
	neighbor.end();
	host.close(foreign_recording);
	const HRESULT reason = DXGI_ERROR_DEVICE_RESET;
	const auto record = [&](s_order_case& now) {
		auto recording = host.record();
		now.m_ui.begin(recording, target);
		now.m_ui.quad(red, 0, 0, 4, 4);
		now.m_ui.end();
		host.close(recording);
		now.m_closed.push_back(recording);
	};
	const auto lose = [&](bool lost) {
		return lost ? std::make_unique<c_dx12_fault>(native::device, removed_reason, 1, code(reason), true) : nullptr;
	};
	const auto same = [](const s_hosted_info& a, const s_hosted_info& b) {
		return a.m_unreported == b.m_unreported && a.m_in_flight == b.m_in_flight && a.m_unknown == b.m_unknown && a.m_pending_uploads == b.m_pending_uploads;
	};
	// nothing of it was ever executed, so all of it may go
	const auto leave = [&](s_order_case& now, bool lost) {
		auto& context = now.m_ui.context();
		const c_quiet quiet;
		for (UINT i = 0; i <= now.m_ui.frame() && now.m_ui.frame() != UINT_MAX; ++i)
			watch.resolve(now.m_ui.watch_id(i));
		const auto claim = lose(lost);
		context.get_renderer()->abandon_frame();
		if (lost) {
			FGUI_RESULT(shutdown_hosted(context), ok);
		} else {
			for (UINT i = 0; i <= now.m_ui.frame() && now.m_ui.frame() != UINT_MAX; ++i)
				(void)report_submitted(context, now.m_ui.ticket(i), nullptr, 0);
			FGUI_CHECK(report_idle(context) && shutdown_hosted(context));
		}
		now.m_ui.forget();
		watch.check();
	};
	UINT combinations = 0;

	enum class argument { good, no_list, bundle_list, no_target, too_wide, far_list, format, samples, count };
	constexpr hosted_status argument_status[] = { hosted_status::ok, hosted_status::invalid_argument, hosted_status::invalid_argument, hosted_status::invalid_argument,
		hosted_status::invalid_argument, hosted_status::device_mismatch, hosted_status::unsupported_format, hosted_status::unsupported_format };
	for (const bool open : { false, true })
		for (const bool lost : { false, true })
			for (const bool empty : { false, true })
				for (const bool full : { false, true })
					for (int i = 0; i < int(argument::count); ++i) {
						s_order_case now(host, open ? 2 : 1);
						if (full)
							record(now);
						if (open)
							now.m_ui.begin(now.m_open, target);
						auto frame = c_dx12_host::frame(now.m_open, target);
						switch (argument(i)) {
						case argument::no_list: frame.m_list = nullptr; break;
						case argument::bundle_list: frame.m_list = bundle.list(); break;
						case argument::no_target: frame.m_target = {}; break;
						case argument::too_wide: frame.m_width = 16385; break;
						case argument::far_list: frame.m_list = far_recording.list(); break;
						case argument::format: frame.m_format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB; break;
						case argument::samples: frame.m_sample_count = 3; break;
						default: break;
						}
						if (empty)
							frame.m_height = 0;
						s_judge judge;
						judge.look(open, hosted_status::frame_open);
						judge.look(lost, hosted_status::device_lost);
						judge.look(empty, hosted_status::skipped);
						judge.look(true, argument_status[i]);
						judge.look(full, hosted_status::unreported);

						auto& context = now.m_ui.context();
						const auto before = get_hosted_info(context);
						const auto frames = context.get_input().get_frame();
						s_hosted_result result;
						{
							const c_quiet quiet;
							const auto claim = lose(lost);
							result = begin_frame_hosted(context, frame);
						}
						if (result.m_status != judge.m_status)
							std::printf("begin: open %d lost %d empty %d full %d argument %d\n", open, lost, empty, full, i);
						FGUI_CHECK(returns(result, judge.m_status) && result.m_error == (judge.m_status == hosted_status::device_lost ? reason : S_OK));
						const bool began = judge.m_status == hosted_status::ok;
						FGUI_CHECK(bool(result.m_ticket) == began && context.get_input().get_frame() == frames && same(get_hosted_info(context), before));
						if (began) {
							context.get_renderer()->abandon_frame();
							FGUI_RESULT(report_discarded(context, result.m_ticket), ok);
						}
						leave(now, lost);
						++combinations;
					}

	enum class which { empty, foreign, open, resolved, recorded, sent, count };
	enum class report { point, zero_value, no_fence, largest, far_point, no_point, completed, discarded, idle, count };
	for (const bool lost : { false, true })
		for (int w = 0; w < int(which::count); ++w)
			for (int r = 0; r < int(report::count); ++r) {
				s_order_case now(host, 3);
				record(now);
				now.m_ui.discarded(0);
				record(now);
				record(now);
				auto& context = now.m_ui.context();
				FGUI_RESULT(report_submitted(context, now.m_ui.ticket(2), never.Get(), 7), ok);
				s_hosted_result opened;
				if (which(w) == which::open)
					opened = begin_frame_hosted(context, c_dx12_host::frame(now.m_open, target));
				const c_hosted_ticket tickets[] = { {}, neighbor.ticket(0), opened.m_ticket, now.m_ui.ticket(0), now.m_ui.ticket(1), now.m_ui.ticket(2) };
				const auto& ticket = tickets[w];
				const auto what = report(r);
				const bool idle = what == report::idle;
				s_judge judge;
				if (!idle && which(w) == which::empty) {
					judge.m_status = hosted_status::ok;
				} else {
					judge.look(!idle && which(w) == which::foreign, hosted_status::invalid_ticket);
					judge.look(which(w) == which::open, hosted_status::frame_open);
					judge.look(lost, hosted_status::device_lost);
					judge.look(what == report::zero_value || what == report::no_fence || what == report::largest, hosted_status::invalid_argument);
					judge.look(what == report::far_point, hosted_status::device_mismatch);
					judge.look(idle, hosted_status::busy); // the third frame's value has not passed
					judge.look(!idle && which(w) == which::resolved, hosted_status::already_reported);
					judge.look(which(w) == which::sent && (what == report::completed || what == report::discarded), hosted_status::already_reported);
				}

				const auto before = get_hosted_info(context);
				s_hosted_result result;
				{
					const c_quiet quiet;
					const auto claim = lose(lost);
					switch (what) {
					case report::point: result = report_submitted(context, ticket, never.Get(), 9); break;
					case report::zero_value: result = report_submitted(context, ticket, never.Get(), 0); break;
					case report::no_fence: result = report_submitted(context, ticket, nullptr, 9); break;
					case report::largest: result = report_submitted(context, ticket, never.Get(), UINT64_MAX); break;
					case report::far_point: result = report_submitted(context, ticket, far_fence.Get(), 9); break;
					case report::no_point: result = report_submitted(context, ticket, nullptr, 0); break;
					case report::completed: result = report_completed(context, ticket); break;
					case report::discarded: result = report_discarded(context, ticket); break;
					default: result = report_idle(context);
					}
				}
				if (result.m_status != judge.m_status)
					std::printf("report %d: lost %d ticket %d\n", r, lost, w);
				FGUI_CHECK(returns(result, judge.m_status) && result.m_error == (judge.m_status == hosted_status::device_lost ? reason : S_OK));
				if (judge.m_status != hosted_status::ok || which(w) == which::empty)
					FGUI_CHECK(same(get_hosted_info(context), before));
				if (opened) {
					context.get_renderer()->abandon_frame();
					const auto claim = lose(lost);
					(void)report_discarded(context, opened.m_ticket);
				}
				leave(now, lost);
				++combinations;
			}

	// record_uploads_hosted refuses without closing the frame, and after a loss it records nothing. 6.3, 10.3
	const s_recording* const lists[] = { nullptr, &bundle, &far_recording, nullptr };
	for (const bool open : { false, true })
		for (const bool lost : { false, true })
			for (int i = 0; i < 4; ++i) {
				s_order_case now(host, 1);
				auto& context = now.m_ui.context();
				const auto image = now.m_ui.image(red);
				if (open) {
					now.m_ui.begin(now.m_open, target, hosted_pass::native);
					now.m_ui.draw(image, 0, 0, 8, 8);
				}
				s_judge judge;
				judge.look(!open, hosted_status::no_frame);
				judge.look(lost, hosted_status::device_lost);
				judge.look(i < 2, hosted_status::invalid_argument);
				judge.look(i == 2, hosted_status::device_mismatch);
				watch.reset_calls();
				watch.set_phase(phase::uploads);
				const c_quiet quiet;
				const auto claim = lose(lost);
				const auto result = record_uploads_hosted(context, i == 3 ? now.m_open.list() : lists[i] ? lists[i]->list() : nullptr);
				watch.set_phase(phase::other);
				if (result.m_status != judge.m_status)
					std::printf("uploads: open %d lost %d list %d\n", open, lost, i);
				const bool recorded = judge.m_status == hosted_status::ok;
				FGUI_CHECK(returns(result, judge.m_status) && result.m_error == (judge.m_status == hosted_status::device_lost ? reason : S_OK));
				FGUI_CHECK(result.m_uploads == UINT(recorded) && watch.list_calls(list_copy_texture) == UINT(recorded) && watch.list_calls(list_barrier) == UINT(recorded));
				watch.set_phase(phase::native_end);
				const auto ended = end_frame_hosted(context);
				watch.set_phase(phase::other);
				FGUI_CHECK(returns(ended, !open ? hosted_status::no_frame : lost ? hosted_status::device_lost : hosted_status::ok));
				FGUI_CHECK(!open || (ended.m_ticket == now.m_ui.ticket(0) && ended.m_uploads == UINT(recorded) && (lost || ended.m_missing_draws == UINT(!recorded))));
				if (lost && open)
					FGUI_CHECK(!watch.all_calls(native::list));
				host.close(now.m_open);
				leave(now, lost);
				++combinations;
			}
	std::printf("%u combinations\n", combinations);
	neighbor.discarded(0);
	neighbor.shutdown();
	host.close(bundle);
	other.close(far_recording);
	host.drop_messages(); // bundles that recorded nothing and lists that were left open
	finish(host);
	other.finish();
}

FGUI_DX12_TEST(hosted_arguments_dx12) {
	c_dx12_host host, other(c_dx12_host::kind::independent);
	const auto target = host.make_target();
	const auto recording = host.record(), far_recording = other.record();
	const auto bundle = host.record(D3D12_COMMAND_LIST_TYPE_BUNDLE), compute = host.record(D3D12_COMMAND_LIST_TYPE_COMPUTE), copy = host.record(D3D12_COMMAND_LIST_TYPE_COPY);
	c_dx12_ui ui(host, 1);
	ui.start();
	auto& context = ui.context();
	auto& source = context.get_input();
	const auto good = c_dx12_host::frame(recording, target);
	const auto refuse = [&](const char* what, const std::function<void(s_hosted_dx12_frame&)>& change, hosted_status status) {
		auto frame = good;
		change(frame);
		const auto before = source.get_frame();
		const c_quiet quiet;
		const auto result = begin_frame_hosted(context, frame);
		if (result.m_status != status)
			std::printf("%s: ", what);
		FGUI_CHECK(returns(result, status) && !result.m_ticket && source.get_frame() == before);
		FGUI_CHECK(returns(end_frame_hosted(context), hosted_status::no_frame) && get_hosted_info(context).m_unreported == 0);
	};
	refuse("no list", [](auto& f) { f.m_list = nullptr; }, hosted_status::invalid_argument);
	refuse("no target", [](auto& f) { f.m_target = {}; }, hosted_status::invalid_argument);
	refuse("bundle", [&](auto& f) { f.m_list = bundle.list(); }, hosted_status::invalid_argument);
	refuse("compute list", [&](auto& f) { f.m_list = compute.list(); }, hosted_status::invalid_argument);
	refuse("copy list", [&](auto& f) { f.m_list = copy.list(); }, hosted_status::invalid_argument);
	refuse("other device", [&](auto& f) { f.m_list = far_recording.list(); }, hosted_status::device_mismatch);
	for (const UINT size : { 16385u, UINT_MAX }) {
		refuse("width", [&](auto& f) { f.m_width = size; }, hosted_status::invalid_argument);
		refuse("height", [&](auto& f) { f.m_height = size; }, hosted_status::invalid_argument);
	}
	for (const auto format : refused_formats)
		refuse("format", [&](auto& f) { f.m_format = format; }, hosted_status::unsupported_format);
	for (const UINT samples : { 3u, 5u, 16u })
		refuse("samples", [&](auto& f) { f.m_sample_count = samples; }, hosted_status::unsupported_format);

	// 11: the order. an open frame, then device loss, then a zero size, then arguments, then a free slot, then the pipeline
	auto wrong = good;
	wrong.m_list = nullptr;
	ui.begin(recording, target);
	FGUI_RESULT(begin_frame_hosted(context, wrong), frame_open);
	ui.quad(red, 0, 0, 1, 1);

	// lists for uploads follow the same rules, and refuse without closing the frame
	const auto refuse_uploads = [&](const s_recording* list, hosted_status status) {
		const c_quiet quiet;
		const auto result = record_uploads_hosted(context, list ? list->list() : nullptr);
		FGUI_CHECK(returns(result, status) && !result.m_uploads);
	};
	refuse_uploads(nullptr, hosted_status::invalid_argument);
	for (const auto* list : { &bundle, &compute, &copy })
		refuse_uploads(list, hosted_status::invalid_argument);
	refuse_uploads(&far_recording, hosted_status::device_mismatch);
	ui.end();
	FGUI_RESULT(begin_frame_hosted(context, wrong), invalid_argument);
	FGUI_RESULT(begin_frame_hosted(context, s_hosted_dx12_frame{}), skipped);
	{
		// a new pipeline is only made when there is a slot for the frame
		c_dx12_watch::get().reset_calls();
		auto deep = good;
		deep.m_format = DXGI_FORMAT_R10G10B10A2_UNORM;
		const c_quiet quiet;
		FGUI_RESULT(begin_frame_hosted(context, deep), unreported);
		FGUI_CHECK(!c_dx12_watch::get().calls(native::device, create_pipeline));
	}
	for (const auto* each : { &recording, &bundle, &compute, &copy })
		host.close(*each);
	ui.discarded(ui.frame());
	other.close(far_recording);

	// the largest size that is accepted. only a corner exists, which is all that is drawn
	auto large = host.record();
	auto huge = c_dx12_host::frame(large, target);
	huge.m_width = huge.m_height = 16384;
	const auto opened = begin_frame_hosted(context, huge);
	FGUI_CHECK(opened);
	ui.renderer().abandon_frame();
	FGUI_RESULT(report_discarded(context, opened.m_ticket), ok);
	host.close(large);
	check_shared_scene(host, ui, target);
	ui.shutdown();
	finish(host);
	other.finish();
}

// 11: the other modes and the other api refuse, and change nothing
FGUI_DX12_TEST(hosted_wrong_mode_dx12) {
	const c_warp_windows warp;
	c_dx12_host host;
	const auto eleven_host = make_dx11_host(true);
	auto& other = *eleven_host;
	const auto target = host.make_target();
	const auto far_target = other.make_target(96, 64);
	const auto recording = host.record();
	const auto frame = c_dx12_host::frame(recording, target);
	c_dx12_ui ui(host);
	ui.start();
	const auto image = ui.image(red);
	auto& context = ui.context();

	// d3d11 frames and the older initializers on it
	auto chain = host.make_swapchain(96, 64);
	auto first = host.record();
	const auto refuse = [&] {
		auto* const renderer = context.get_renderer();
		const auto entries = get_retention_stats().m_entries;
		{
			const c_quiet quiet;
			FGUI_RESULT(begin_frame_hosted(context, far_target.frame()), wrong_mode);
			FGUI_RESULT(begin_frame_hosted(context, s_hosted_dx11_frame{}), wrong_mode);
			FGUI_RESULT(initialize_hosted(context, other.config()), already_initialized);
			FGUI_CHECK(!initialize(context, 2) && !initialize_dx11(context, 2) && !initialize_dx11(context, 2, other.swapchain()));
			FGUI_CHECK(!initialize(context, 2, chain.Get(), host.queue()) && !initialize(context, 2, chain.Get(), nullptr));
		}
		FGUI_CHECK(context.get_renderer() == renderer && !context.get_window() && get_retention_stats().m_entries == entries);
		FGUI_CHECK(ui.renderer().is_valid(ui.handle(image)));
		c_dx12_watch::get().check();
	};
	refuse();
	host.clear(first, target, background);
	ui.begin(first, target);
	ui.draw(image, 0, 0, 40, 40);
	refuse();
	ui.end();
	host.capture(first, target);
	const auto value = host.submit(first);
	ui.submitted(ui.frame(), value);
	refuse();
	host.wait(value);
	compare("after refusals", host.read(first), ui.picture(ui.frame(), background), 96, 64);

	// d3d12 calls on a hosted d3d11 context
	c_context elsewhere;
	FGUI_RESULT(initialize_hosted(elsewhere, other.config()), ok);
	const auto ticket = ui.ticket(ui.frame());
	const auto check_dx11 = [&](bool open) {
		FGUI_RESULT(begin_frame_hosted(elsewhere, frame), wrong_mode);
		FGUI_RESULT(begin_frame_hosted(elsewhere, s_hosted_dx12_frame{}), wrong_mode);
		FGUI_RESULT(record_uploads_hosted(elsewhere, recording.list()), wrong_mode);
		FGUI_RESULT(report_submitted(elsewhere, ticket, host.fence(), 1), invalid_ticket);
		FGUI_RESULT(report_submitted(elsewhere, ticket, nullptr, 0), invalid_ticket);
		FGUI_RESULT(report_submitted(elsewhere, {}, host.fence(), 1), ok);
		FGUI_CHECK(returns(report_idle(elsewhere), open ? hosted_status::frame_open : hosted_status::ok));
	};
	check_dx11(false);
	other.clear(far_target, background);
	FGUI_RESULT(begin_frame_hosted(elsewhere, far_target.frame()), ok);
	check_dx11(true);
	shared_scene(*elsewhere.get_renderer());
	FGUI_RESULT(end_frame_hosted(elsewhere), ok);
	check_scene(other.read(far_target), background);
	FGUI_RESULT(shutdown_hosted(elsewhere), ok);

	// on a window and an external context
	const auto check_older = [&](c_context& older) {
		auto* const renderer = older.get_renderer();
		FGUI_RESULT(initialize_hosted(older, host.config()), already_initialized);
		FGUI_RESULT(begin_frame_hosted(older, frame), wrong_mode);
		FGUI_RESULT(record_uploads_hosted(older, recording.list()), wrong_mode);
		FGUI_RESULT(end_frame_hosted(older), wrong_mode);
		FGUI_RESULT(report_submitted(older, ticket, host.fence(), 1), wrong_mode);
		FGUI_RESULT(report_completed(older, ticket), wrong_mode);
		FGUI_RESULT(report_discarded(older, ticket), wrong_mode);
		FGUI_RESULT(report_submitted(older, {}, host.fence(), 1), ok);
		FGUI_RESULT(report_idle(older), wrong_mode);
		FGUI_RESULT(shutdown_hosted(older), wrong_mode);
		FGUI_CHECK(older.get_renderer() == renderer && renderer);
	};
	{
		c_context window_context, external, attached;
		std::unique_ptr<HWND__, decltype(&DestroyWindow)> popup(nullptr, DestroyWindow);
		{
			const c_host_scope scope;
			popup.reset(CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 96, 64, nullptr, nullptr, nullptr, nullptr));
			FGUI_CHECK(popup && initialize(attached, popup.get(), 2) && get_render_mode(attached) == render_mode::caller_window);
			FGUI_CHECK(initialize_unpaced(window_context, 2) && initialize(external, 2, chain.Get(), host.queue()));
		}
		check_older(window_context);
		check_older(external);
		check_older(attached);
		const c_host_scope scope;
		external.get_renderer()->wait_for_gpu();
		external.shutdown();
		window_context.shutdown();
		attached.shutdown();
		popup.reset();
	}
	host.close(recording);
	ui.shutdown();
	// 10.4: the same object, now in every other mode and back
	for (int i = 0; i < 2; ++i) {
		FGUI_RESULT(initialize_hosted(context, other.config()), ok);
		FGUI_CHECK(get_render_mode(context) == render_mode::hosted);
		FGUI_RESULT(shutdown_hosted(context), ok);
		{
			const c_host_scope scope;
			FGUI_CHECK(initialize_unpaced(context, 2) && get_render_mode(context) == render_mode::standalone);
			context.shutdown();
			FGUI_CHECK(initialize(context, 2, chain.Get(), host.queue()) && get_render_mode(context) == render_mode::external);
			context.get_renderer()->wait_for_gpu();
			context.shutdown();
		}
		ui.start();
		check_shared_scene(host, ui, target);
		ui.shutdown();
	}
	{
		const c_host_scope scope;
		chain.Reset();
	}
	finish(other);
	finish(host);
}

FGUI_DX12_TEST(hosted_scene_dx12) {
	c_dx12_host host;
	c_dx12_ui ui(host);
	ui.start();
	for (const auto format : { DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_B8G8R8A8_UNORM })
		for (int i = 0; i < 4; ++i) // every slot, and once more
			check_shared_scene(host, ui, host.make_target(96, 64, format));
	ui.shutdown();
	finish(host);
}

// the same pixels and the same commands as external mode, which draws into its swapchain
FGUI_DX12_TEST(hosted_parity_dx12) {
	c_dx12_host host;
	for (const auto& [width, height] : { std::pair<UINT, UINT>{ 96, 64 }, { 1, 1 }, { 129, 129 }, { 33, 200 } }) {
		auto chain = host.make_swapchain(width, height);
		c_dx12_ui ui(host);
		const auto start = [&] {
			ui.start();
			ui.loose();
			ui.renderer().set_frame_stats(true);
		};
		start();
		const auto target = host.make_target(width, height);
		const auto external = [&](c_context& reference, float scale, s_frame_stats& stats) {
			const c_host_scope scope;
			ComPtr<ID3D12Resource> buffer;
			FGUI_CHECK(chain->GetBuffer(chain->GetCurrentBackBufferIndex(), IID_PPV_ARGS(&buffer)) == S_OK);
			const auto view = host.adopt(buffer.Get());
			const auto before = host.record();
			c_dx12_host::barrier(before, buffer.Get(), D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
			host.clear(before, view, background);
			c_dx12_host::barrier(before, buffer.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
			host.submit(before);
			auto& renderer = *reference.get_renderer();
			FGUI_CHECK(renderer.set_dpi_scale(scale));
			renderer.begin_frame();
			draw_everything(renderer);
			renderer.end_frame();
			FGUI_CHECK(renderer.get_frame_stats(stats) && stats.m_submitted);
			auto after = host.record();
			c_dx12_host::barrier(after, buffer.Get(), D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
			host.capture(after, view);
			c_dx12_host::barrier(after, buffer.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
			host.wait(host.submit(after));
			return host.read(after);
		};
		// each picture by a context that has no glyphs yet
		const auto fresh = [&](float scale, s_frame_stats& stats) {
			const c_host_scope scope;
			c_context reference;
			FGUI_CHECK(initialize(reference, 2, chain.Get(), host.queue()));
			reference.get_renderer()->set_frame_stats(true);
			auto picture = external(reference, scale, stats);
			reference.get_renderer()->wait_for_gpu();
			reference.shutdown();
			return picture;
		};
		int changes = 0;
		constexpr float scales[] = { 1.f, 1.25f, 1.5f, 2.f };
		for (size_t i = 0; i < std::size(scales);) {
			const float scale = scales[i];
			std::printf("%ux%u at %.2f\n", width, height, scale);
			s_frame_stats e{}, a{}, unused{};
			const auto expected = fresh(scale, e);
			FGUI_CHECK(ui.renderer().set_dpi_scale(scale));
			const auto actual = host.read(show(host, ui, target, [&] { draw_everything(ui.renderer()); }));
			FGUI_CHECK(ui.renderer().get_frame_stats(a));
			// while windows fills its font cache, new glyphs of external mode do not even match each other. both start again then
			if (fresh(scale, unused) != expected) {
				std::printf("restart %d: new external glyphs changed\n", ++changes);
				FGUI_CHECK(changes < 5);
				ui.shutdown();
				start();
				continue;
			}
			compare("parity", actual, expected, width, height);
			FGUI_CHECK(a.m_instances == e.m_instances && a.m_commands == e.m_commands && a.m_draw_calls == e.m_draw_calls && a.m_drawn_instances == e.m_drawn_instances);
			FGUI_CHECK(a.m_texture_binds == e.m_texture_binds && a.m_scissor_sets <= e.m_scissor_sets && a.m_pipeline_binds == e.m_pipeline_binds);
			FGUI_CHECK(a.m_upload_bytes == e.m_upload_bytes && !a.m_dropped_instances);
			++i;
		}
		ui.shutdown();
		{
			const c_host_scope scope;
			chain.Reset();
		}
		host.check();
	}
	finish(host);
}

namespace {
	// 9: exact in 8 bits, within one step otherwise. two translucent layers against the same arithmetic without rounding
	void check_layers(c_dx12_host& host, c_dx12_ui& ui, const s_dx12_target& target) {
		const double under[] = { 0, 81 / 255., 0, 156 / 255. };
		const double layers[][4] = { { .9, .35, .1, .4 }, { .2, .65, .8, .7 } };
		ui.loose();
		const auto recording = show(host, ui, target, [&] {
			for (int i = 0; i < 2; ++i)
				ui.renderer().draw_quad({ i * 32, 0 }, { 64, 64 }, { float(layers[i][0]), float(layers[i][1]), float(layers[i][2]), float(layers[i][3]) });
		});
		const auto words = host.words(recording);
		const bool deep = target.m_format == DXGI_FORMAT_R10G10B10A2_UNORM, swapped = target.m_format == DXGI_FORMAT_B8G8R8A8_UNORM;
		for (int x = 0; x < 96; ++x) {
			double ideal[4];
			std::copy_n(under, 4, ideal);
			for (int i = 0; i < 2; ++i)
				for (int c = 0; c < 4 && x >= i * 32 && x < i * 32 + 64; ++c)
					ideal[c] = (c < 3 ? layers[i][c] * layers[i][3] : layers[i][3]) + ideal[c] * (1 - layers[i][3]);
			for (int y = 0; y < 64; ++y)
				for (int c = 0; c < 4; ++c) {
					const UINT word = words[size_t(y) * 96 + x];
					const double limit = !deep ? 255 : c < 3 ? 1023 : 3;
					const double value = (word >> ((swapped && c < 3 ? 2 - c : c) * (deep ? 10 : 8))) & UINT(limit);
					if (std::abs(value - ideal[c] * limit) > 1)
						std::printf("(%d,%d) channel %d: %g instead of %g\n", x, y, c, value, ideal[c] * limit);
					FGUI_CHECK(std::abs(value - ideal[c] * limit) <= 1);
				}
		}
		host.check();
	}
}

// every format with every count, all in one context, so each frame names what differs from the setup
FGUI_DX12_TEST(hosted_formats_dx12) {
	c_dx12_host host;
	auto& watch = c_dx12_watch::get();
	c_dx12_ui ui(host);
	ui.start();
	ui.loose();
	const auto single = host.read(show(host, ui, host.make_target(), [&] { shared_scene(ui.renderer()); }));
	check_scene(single, background);
	watch.reset_calls();
	UINT pairs = 0;
	for (int round = 0; round < 2; ++round)
		for (const auto format : accepted)
			for (const UINT samples : { 1u, 2u, 4u, 8u }) {
				const bool possible = host.renders(format, samples);
				std::printf("format %d with %u samples%s\n", int(format), samples, possible ? "" : ": not on this device");
				FGUI_CHECK(possible || samples == 2 || samples == 8); // 1 and 4 are the ones that every device has
				if (!possible) {
					const auto recording = host.record();
					auto frame = c_dx12_host::frame(recording, host.make_target());
					frame.m_format = format;
					frame.m_sample_count = samples;
					FGUI_RESULT(begin_frame_hosted(ui.context(), frame), unsupported_format);
					host.close(recording);
					continue;
				}
				pairs += round == 0;
				const auto target = host.make_target(96, 64, format, samples);
				check_layers(host, ui, target);
				if (format != DXGI_FORMAT_R10G10B10A2_UNORM)
					compare("samples", host.read(show(host, ui, target, [&] { shared_scene(ui.renderer()); })), single, 96, 64);
			}
	// 9: a pipeline is made at its first use and stays
	FGUI_CHECK(watch.calls(native::device, create_pipeline) == pairs - 1); // the setup made the first
	ui.shutdown();

	// configured instead of named by the frame
	for (const auto format : accepted)
		for (const UINT samples : { 1u, 4u }) {
			c_dx12_ui configured(host, 2, format, samples);
			configured.start();
			watch.reset_calls();
			check_layers(host, configured, host.make_target(96, 64, format, samples));
			FGUI_CHECK(!watch.calls(native::device, create_pipeline));
			configured.shutdown();
		}
	finish(host);
}

// 4.2, 9: a frame names only what differs from the config, here from configs that are not the default one. what it leaves out stays
// configured
FGUI_DX12_TEST(hosted_override_dx12) {
	c_dx12_host host;
	for (const auto& [format, samples] : { std::pair<DXGI_FORMAT, UINT>{ DXGI_FORMAT_B8G8R8A8_UNORM, 4 }, { DXGI_FORMAT_R8G8B8A8_UNORM, 4 }, { DXGI_FORMAT_B8G8R8A8_UNORM, 1 } }) {
		c_dx12_ui ui(host, 2, format, samples);
		ui.start();
		const auto other_format = format == DXGI_FORMAT_R8G8B8A8_UNORM ? DXGI_FORMAT_B8G8R8A8_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM;
		const UINT other_samples = samples == 1 ? 4 : 1;
		// the format alone, the count alone, neither, both. c_dx12_ui::begin leaves out what is configured
		for (const auto& [drawn, count] : { std::pair<DXGI_FORMAT, UINT>{ other_format, samples }, { format, other_samples }, { format, samples }, { other_format, other_samples } }) {
			std::printf("config %d with %u samples, frame %d with %u\n", int(format), samples, int(drawn), count);
			const auto recording = show(host, ui, host.make_target(96, 64, drawn, count), [&] { ui.quad(red, 0, 0, 96, 64); });
			host.check(); // the debug layer compares pipeline and target
			FGUI_CHECK(host.read(recording) == pixels(96 * 64, red));
		}
		ui.shutdown();
	}
	finish(host);
}

// 6.1: images whose rows do not fit the pitch of the device by themselves, up to the largest texture there is. each texel differs
FGUI_DX12_TEST(hosted_large_images_dx12) {
	c_dx12_host host;
	const auto target = host.make_target();
	c_dx12_ui ui(host);
	ui.start();
	ui.loose();
	for (const auto& [width, height] : { std::pair<int, int>{ 3, 5 }, { 64, 7 }, { 65, 7 }, { 200, 50 }, { 16384, 2 }, { 2, 16384 } }) {
		std::printf("%d x %d\n", width, height);
		pixels texels(size_t(width) * height);
		for (size_t i = 0; i < texels.size(); ++i)
			texels[i] = { uint8_t(i), uint8_t(i >> 8), uint8_t(i / width * 3), 255 };
		const auto image = ui.renderer().load_image(texels.front().data(), width, height);
		FGUI_CHECK(image);
		// its last corner in the last corner of the target
		const int x = 96 - width, y = 64 - height;
		const auto picture = host.read(show(host, ui, target, [&] { ui.renderer().draw_image(image, { x, y }, { width, height }); }));
		pixels expected(96 * 64, background);
		for (int row = std::max(y, 0); row < 64; ++row)
			for (int column = std::max(x, 0); column < 96; ++column)
				expected[size_t(row) * 96 + column] = texels[size_t(row - y) * width + (column - x)];
		compare("image", picture, expected, 96, 64);
		ui.renderer().unload_image(image);
	}
	{
		const c_quiet quiet;
		const pixels texels(16385, red);
		FGUI_CHECK(!ui.renderer().load_image(texels.front().data(), 16385, 1) && !ui.renderer().load_image(texels.front().data(), 1, 16385));
		c_dx12_watch::get().check();
	}
	ui.shutdown();
	finish(host);
}

// size, target and place change with every frame
FGUI_DX12_TEST(hosted_sizes_dx12) {
	c_dx12_host host;
	c_dx12_ui ui(host);
	ui.start();
	const auto image = ui.image(red);
	for (const auto& [width, height] : { std::pair<UINT, UINT>{ 1, 1 }, { 96, 64 }, { 129, 129 }, { 2048, 3 }, { 96, 64 }, { 3, 1100 }, { 1, 1 } }) {
		const auto target = host.make_target(width, height);
		const auto recording = show(host, ui, target, [&] {
			release_swapchain_buffers(ui.context()); // 2.2: clears the reported size, the frame keeps its own
			ui.renderer().push_clip_rect({ 0, 0 }, { 5000, 5000 });
			ui.draw(image, 0, 0, int(width), int(height));
			ui.quad(blue, int(width) - 1, int(height) - 1, 1, 1);
			ui.renderer().pop_clip_rect();
		});
		pixels expected(size_t(width) * height, red);
		expected.back() = blue;
		compare("size", host.read(recording), expected, width, height);
		FGUI_CHECK(ui.renderer().is_valid(ui.handle(image)));
	}

	// a frame smaller than its target keeps to its size
	const auto target = host.make_target();
	auto recording = host.record();
	host.clear(recording, target, background);
	auto part = target;
	part.m_width = 30;
	part.m_height = 20;
	ui.begin(recording, part);
	ui.quad(red, 0, 0, 30, 20);
	ui.renderer().draw_quad({ 20, 10 }, { 76, 54 }, { 1, 0, 0, 1 });
	ui.end();
	host.capture(recording, target);
	const auto value = host.submit(recording);
	host.wait(value);
	ui.submitted(ui.frame(), value);
	pixels expected(96 * 64, background);
	fill(expected, red, 0, 0, 30, 20);
	compare("part", host.read(recording), expected, 96, 64);
	ui.shutdown();
	finish(host);
}

// 7.1, 4.4: an empty frame records nothing, and its report frees it whatever it says
FGUI_DX12_TEST(hosted_empty_dx12) {
	c_dx12_host host;
	auto& watch = c_dx12_watch::get();
	const auto target = host.make_target();
	c_dx12_ui ui(host, 1);
	ui.start();
	for (int i = 0; i < 6; ++i) {
		auto recording = host.record();
		host.clear(recording, target, background);
		ui.begin(recording, target, i % 2 ? hosted_pass::native : hosted_pass::none);
		watch.reset_calls();
		if (i == 4)
			ui.abandon();
		else
			ui.end();
		FGUI_CHECK(!watch.all_calls(native::list));
		if (i == 5) {
			// never reported, and still no reason to stay
			auto again = host.record();
			ui.begin(again, target);
			ui.shutdown();
			ui.start();
			host.close(again);
		}
		host.capture(recording, target);
		host.wait(host.submit(recording));
		compare("empty", host.read(recording), pixels(96 * 64, background), 96, 64);
		if (i == 0)
			ui.submitted(0, host.make_fence().Get(), 77); // a point that never passes
		else if (i == 1)
			ui.unknown(1);
		else if (i == 2)
			ui.completed(2);
		else if (i < 5)
			ui.discarded(i);
	}
	// an image nobody draws is still brought over, so this one is not empty
	ui.image(red);
	auto recording = host.record();
	ui.begin(recording, target);
	FGUI_CHECK(ui.end().m_uploads == 1);
	ui.shutdown();
	const auto value = host.submit(recording);
	host.wait(value);
	ui.submitted(ui.frame(), value);
	ui.shutdown();
	finish(host);
}

// 7.2: inside of a native pass only what is allowed there is recorded
FGUI_DX12_TEST(hosted_native_pass_dx12) {
	c_dx12_host host;
	auto& watch = c_dx12_watch::get();
	const auto target = host.make_target();
	c_dx12_ui ui(host, 2);
	ui.start();
	const auto first = ui.image(red), second = ui.image(blue);
	enum class order { before_all, between, separate_list, never };
	for (const auto when : { order::never, order::before_all, order::between, order::separate_list, order::never }) {
		auto recording = host.record();
		const auto early = host.record();
		host.clear(recording, target, background);
		watch.reset_calls();
		auto unnamed = target;
		if (ui.frame() % 2) // 4.2: the host's pass has bound it, so it need not be named
			unnamed.m_view = {};
		ui.begin(recording, unnamed, hosted_pass::native);
		if (when == order::before_all)
			FGUI_CHECK(ui.uploads(recording).m_uploads == 2);
		if (when == order::before_all) {
			// 4.1: the count is there whatever the status is
			const auto refused = record_uploads_hosted(ui.context(), nullptr);
			FGUI_CHECK(returns(refused, hosted_status::invalid_argument) && refused.m_uploads == 2);
		}
		ui.draw(first, 0, 0, 30, 30);
		ui.quad(green, 30, 0, 10, 10);
		if (when == order::between) {
			// only what is new is added, and a third call adds nothing
			ui.uploads(recording);
			const auto late = ui.image(yellow);
			ui.draw(late, 50, 0, 10, 10);
			const auto before = watch.list_calls(list_copy_texture);
			FGUI_CHECK(ui.uploads(recording).m_uploads == before + 1 && watch.list_calls(list_copy_texture) == before + 1);
			ui.uploads(recording);
			FGUI_CHECK(watch.list_calls(list_copy_texture) == before + 1);
		}
		ui.draw(second, 60, 30, 30, 30);
		if (when == order::separate_list) {
			ui.image(green);
			ui.uploads(early);
		}
		host.begin_pass(recording, target);
		const auto result = ui.end();
		host.end_pass(recording);
		FGUI_CHECK(!watch.list_calls(list_targets));
		if (when == order::never && ui.frame() == 0)
			FGUI_CHECK(result.m_missing_draws == 2 && !result.m_uploads);
		host.capture(recording, target);
		host.execute({ &early, &recording });
		const auto value = host.signal();
		host.wait(value);
		ui.submitted(ui.frame(), value);
		compare("native", host.read(recording), ui.picture(ui.frame(), background), 96, 64);
		host.check();
	}

	{
		// a frame outside of a native pass may use it too, end adds what came later
		const auto early = ui.image(red), late = ui.image(green);
		auto recording = host.record();
		host.clear(recording, target, background);
		ui.begin(recording, target);
		ui.draw(early, 0, 0, 30, 30);
		FGUI_CHECK(ui.uploads(recording).m_uploads == 2);
		const auto last = ui.image(blue);
		ui.draw(late, 30, 0, 30, 30);
		ui.draw(last, 60, 0, 30, 30);
		FGUI_CHECK(ui.end().m_uploads == 3);
		host.capture(recording, target);
		const auto value = host.submit(recording);
		host.wait(value);
		ui.submitted(ui.frame(), value);
		compare("plain", host.read(recording), ui.picture(ui.frame(), background), 96, 64);
	}

	// text and images from the shared scene, uploaded in the list that also draws them
	ui.loose();
	auto recording = host.record();
	host.clear(recording, target, background);
	ui.begin(recording, target, hosted_pass::native);
	shared_scene(ui.renderer());
	const auto uploaded = ui.uploads(recording).m_uploads;
	host.begin_pass(recording, target);
	FGUI_CHECK(uploaded == 3 && ui.end().m_uploads == uploaded);
	host.end_pass(recording);
	host.capture(recording, target);
	const auto value = host.submit(recording);
	host.wait(value);
	ui.submitted(ui.frame(), value);
	check_scene(host.read(recording), background);
	ui.shutdown();
	finish(host);
}

// 7.5: the host sets the first row again and nothing else, uses enhanced barriers, and draws before and after
FGUI_DX12_TEST(hosted_host_draws_dx12) {
	c_dx12_host host;
	const auto target = host.make_target();
	const c_painter painter(host), factor(host, true);
	c_dx12_ui ui(host);
	ui.start();
	const auto image = ui.image(red);
	// the host keeps its target with the newer kind of barriers while the ui draws, and changes kinds in the common state
	const auto newer_layout = [&](const s_recording& recording, bool enter) {
		const c_host_scope scope;
		D3D12_FEATURE_DATA_D3D12_OPTIONS12 options{};
		ComPtr<ID3D12GraphicsCommandList7> list;
		FGUI_CHECK(host.device()->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS12, &options, sizeof(options)) == S_OK && options.EnhancedBarriersSupported);
		FGUI_CHECK(recording.m_list.As(&list) == S_OK);
		D3D12_TEXTURE_BARRIER texture{ D3D12_BARRIER_SYNC_ALL, D3D12_BARRIER_SYNC_RENDER_TARGET, D3D12_BARRIER_ACCESS_COMMON, D3D12_BARRIER_ACCESS_RENDER_TARGET,
			D3D12_BARRIER_LAYOUT_COMMON, D3D12_BARRIER_LAYOUT_RENDER_TARGET, target.m_texture.Get() };
		if (!enter) {
			std::swap(texture.SyncBefore, texture.SyncAfter);
			std::swap(texture.AccessBefore, texture.AccessAfter);
			std::swap(texture.LayoutBefore, texture.LayoutAfter);
		}
		D3D12_BARRIER_GROUP group{ D3D12_BARRIER_TYPE_TEXTURE, 1 };
		group.pTextureBarriers = &texture;
		if (enter)
			c_dx12_host::barrier(recording, target.m_texture.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COMMON);
		list->Barrier(1, &group);
		if (!enter)
			c_dx12_host::barrier(recording, target.m_texture.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_RENDER_TARGET);
	};
	for (int i = 0; i < 4; ++i) {
		auto recording = host.record();
		host.clear(recording, target, background);
		painter.paint(recording, target, green, 0, 0, 40, 64);
		{
			const c_host_scope scope;
			const float half[] = { .5f, .5f, .5f, 1 };
			recording.list()->OMSetBlendFactor(half);
			recording.list()->OMSetStencilRef(7);
		}
		newer_layout(recording, true);
		ui.begin(recording, target);
		ui.draw(image, 20, 10, 40, 40);
		ui.quad(blue, 50, 20, 30, 20);
		ui.end();
		newer_layout(recording, false);
		factor.paint(recording, target, { 255, 255, 255, 255 }, 70, 0, 26, 64); // needs the factor from above
		painter.paint(recording, target, yellow, 0, 50, 96, 14);
		host.capture(recording, target);
		const auto value = host.submit(recording);
		host.wait(value);
		ui.submitted(ui.frame(), value);
		pixels expected(96 * 64, background);
		fill(expected, green, 0, 0, 40, 64);
		fill(expected, red, 20, 10, 40, 40);
		fill(expected, blue, 50, 20, 30, 20);
		auto actual = host.read(recording);
		FGUI_CHECK(std::abs(actual[90][0] - 128) <= 1 && actual[90][3] == 255);
		fill(expected, actual[90], 70, 0, 26, 64);
		fill(expected, yellow, 0, 50, 96, 14);
		compare("host draws", actual, expected, 96, 64);
		host.check();
	}

	// several uis and several frames of one ui in one list
	c_dx12_ui second(host);
	second.start();
	const auto other_image = second.image(blue);
	auto recording = host.record();
	host.clear(recording, target, background);
	ui.begin(recording, target);
	second.begin(recording, target);
	ui.draw(image, 0, 0, 96, 32);
	second.draw(other_image, 0, 16, 96, 32);
	ui.end();
	second.end();
	// binds everything of its own, so the next frame in the same list cannot rely on the first
	painter.paint(recording, target, yellow, 60, 40, 20, 10);
	ui.begin(recording, target);
	ui.draw(image, 40, 20, 10, 10);
	ui.end();
	host.capture(recording, target);
	const auto value = host.submit(recording);
	host.wait(value);
	ui.submitted(ui.frame() - 1, value);
	ui.submitted(ui.frame(), value);
	second.submitted(0, value);
	pixels expected(96 * 64, background);
	fill(expected, red, 0, 0, 96, 32);
	fill(expected, blue, 0, 16, 96, 32);
	fill(expected, yellow, 60, 40, 20, 10);
	fill(expected, red, 40, 20, 10, 10);
	compare("one list", host.read(recording), expected, 96, 64);

	// the host goes on without the ui
	ui.shutdown();
	second.shutdown();
	auto last = host.record();
	host.clear(last, target, background);
	painter.paint(last, target, green, 0, 0, 96, 64);
	host.capture(last, target);
	host.wait(host.submit(last));
	compare("after shutdown", host.read(last), pixels(96 * 64, green), 96, 64);
	finish(host);
}

FGUI_DX12_TEST(hosted_indexed_dx12) {
	c_dx12_host host;
	const auto target = host.make_target();
	const c_painter painter(host);
	c_dx12_ui ui(host);
	ui.start();
	ui.loose();
	s_path_mesh ring, plate, mark;
	FGUI_CHECK(fill_path({
		{ { 12, 8 }, { 56, 8 }, { 56, 40 }, { 12, 40 } },
		{ { 20, 16 }, { 28, 16 }, { 28, 32 }, { 20, 32 } }
	}, fill_rule::even_odd, ring));
	FGUI_CHECK(fill_path({ { { 48, 24 }, { 84, 24 }, { 84, 56 }, { 48, 56 } } }, fill_rule::nonzero, plate));
	FGUI_CHECK(fill_path({ { { 72, 28 }, { 88, 28 }, { 88, 48 }, { 72, 48 } } }, fill_rule::nonzero, mark));

	for (const auto pass : { hosted_pass::none, hosted_pass::native }) {
		auto recording = host.record();
		const auto end_frame = [&] {
			if (pass == hosted_pass::native) {
				FGUI_CHECK(!ui.uploads(recording).m_uploads);
				host.begin_pass(recording, target);
			}
			const auto result = ui.end();
			if (pass == hosted_pass::native)
				host.end_pass(recording);
			FGUI_CHECK(result && !result.m_uploads && !result.m_missing_draws && !result.m_dropped_instances);
		};
		host.clear(recording, target, background);
		painter.paint(recording, target, green, 4, 4, 48, 56);
		FGUI_CHECK(ui.begin(recording, target, pass));
		const auto first = ui.frame();
		auto& renderer = ui.renderer();
		FGUI_CHECK(renderer.draw_path(ring, { 1, 0, 0 }));
		renderer.draw_quad({ 36, 16 }, { 32, 32 }, { 0, 0, 1, 1 });
		renderer.push_clip_rect({ 48, 24 }, { 32, 28 });
		FGUI_CHECK(renderer.draw_path(plate, { 1, 1, 0 }));
		renderer.pop_clip_rect();
		end_frame();

		// both the host and the next frame must draw beyond the last scissor
		const int stripe = pass == hosted_pass::native ? 36 : 32;
		painter.paint(recording, target, white, 4, stripe, 88, 8);
		FGUI_CHECK(ui.begin(recording, target, pass));
		FGUI_CHECK(renderer.draw_path(mark, { 1, 0, 1 }));
		end_frame();
		host.capture(recording, target);
		const auto value = submit_checked(host, recording);
		FGUI_CHECK(ui.submitted(first, value));
		FGUI_CHECK(ui.submitted(ui.frame(), value));
		host.check();

		pixels expected(96 * 64, background);
		fill(expected, green, 4, 4, 48, 56);
		fill(expected, red, 12, 8, 44, 32);
		fill(expected, green, 20, 16, 8, 16);
		fill(expected, blue, 36, 16, 32, 32);
		fill(expected, yellow, 48, 24, 32, 28);
		fill(expected, white, 4, stripe, 88, 8);
		fill(expected, { 255, 0, 255, 255 }, 72, 28, 16, 20);
		compare(pass == hosted_pass::native ? "indexed native" : "indexed none", host.read(recording), expected, 96, 64);
	}

	FGUI_CHECK(ui.shutdown());
	check_empty(ui.context());
	auto last = host.record();
	host.clear(last, target, background);
	painter.paint(last, target, green, 0, 0, 96, 64);
	host.capture(last, target);
	submit_checked(host, last);
	host.check();
	compare("after shutdown", host.read(last), pixels(96 * 64, green), 96, 64);
	finish_checked(host);
	std::puts("indexed dx12 rebind none native ok");
}

FGUI_DX12_TEST(hosted_target_dx12) {
	c_dx12_host host;
	const auto root = host.make_target();
	c_dx12_ui ui(host, 1);
	ui.start();
	auto& renderer = ui.renderer();
	auto& watch = c_dx12_watch::get();
	const auto setup = get_context_status(ui.context());
	const auto storage = [&](bool retained) {
		const auto status = get_context_status(ui.context());
		FGUI_CHECK(status.m_bytes == watch.live_bytes() && status.m_native_resources == setup.m_native_resources + retained);
		FGUI_CHECK(watch.live(made::texture) == UINT(retained) && watch.live(made::descriptors) == 1u + retained);
		FGUI_CHECK(retained ? status.m_descriptor_bytes > setup.m_descriptor_bytes : status.m_descriptor_bytes == setup.m_descriptor_bytes);
		FGUI_CHECK(retained ? status.m_bytes > setup.m_bytes : status.m_bytes == setup.m_bytes);
	};
	const auto submit = [&](s_recording& recording, bool retiring) {
		host.capture(recording, root);
		host.check();
		const auto value = submit_checked(host, recording);
		FGUI_RESULT(ui.submitted(ui.frame(), value), ok);
		if (retiring)
			storage(true);
		FGUI_RESULT(ui.idle(), ok);
		host.check();
		if (retiring)
			storage(false);
		return host.read(recording);
	};
	const auto end = [&](target_draws draws, bool retiring = false) {
		ui.expect_target(draws, retiring);
		const auto result = ui.end();
		FGUI_CHECK(result && !result.m_error && !result.m_missing_draws && !result.m_dropped_instances);
		FGUI_CHECK(ui.blocking() == 1 && !renderer.get_resource_stats().m_pending_releases);
		if (retiring) {
			FGUI_RESULT(ui.shutdown(), unreported);
			storage(true);
		}
	};

	const s_target_desc desc{ 32, 16 };
	const auto bounds = s_rectf::from_edges(8, 8, 40, 24);
	FGUI_CHECK(!renderer.create_target({ 0, 1 }) && !renderer.create_target({ 1, 0 }));
	FGUI_CHECK(!renderer.create_target({ 1, 16385 }) && !renderer.create_target({ 16385, 1 }));
	const auto target = watch.create_target(renderer, desc);
	FGUI_CHECK(renderer.get_resource_stats().m_live_targets == 1 && !renderer.begin_target(target));
	storage(true);

	// a rejected producer must leave native recording alone
	auto native_list = host.record();
	host.clear(native_list, root, background);
	FGUI_CHECK(ui.begin(native_list, root, hosted_pass::native));
	FGUI_CHECK(!renderer.begin_target(target) && !renderer.draw_target(target, bounds));
	ui.quad(blue, 0, 0, 8, 8);
	host.begin_pass(native_list, root);
	const auto native_result = ui.end();
	host.end_pass(native_list);
	FGUI_CHECK(native_result && !native_result.m_dropped_instances);
	host.close(native_list);
	FGUI_RESULT(ui.discarded(ui.frame()), ok);
	host.check();

	// the discarded producer's upload must be retried on the same frame slot
	const auto image = ui.image(white);
	const auto paint = [&] {
		auto recording = host.record();
		host.clear(recording, root, background);
		FGUI_CHECK(ui.begin(recording, root));
		FGUI_CHECK(!renderer.create_target(desc) && !renderer.draw_target(target, bounds));
		FGUI_CHECK(renderer.begin_target(target));
		FGUI_CHECK(!renderer.begin_target(target) && !renderer.draw_target(target, bounds));
		ui.quad({ 216, 0, 0, 85 }, 0, 0, 16, 16);
		ui.draw(image, 16, 0, 16, 8);
		FGUI_CHECK(renderer.end_target() && !renderer.end_target() && !renderer.begin_target(target));
		FGUI_CHECK(renderer.draw_target(target, bounds));
		FGUI_CHECK(renderer.draw_target(target, s_rectf::from_edges(48, 32, 80, 48), { 0, 0, 1 }));
		ui.quad(yellow, 76, 44, 12, 12);
		end(target_draws::paint_and_sample);
		return recording;
	};

	// drawing only into the producer must still rebind the host target
	const auto producer = host.record();
	FGUI_CHECK(ui.begin(producer, root));
	FGUI_CHECK(renderer.begin_target(target));
	ui.draw(image, 0, 0, 16, 8);
	FGUI_CHECK(renderer.end_target());
	end(target_draws::paint_only);
	host.close(producer);
	FGUI_RESULT(ui.discarded(ui.frame()), ok);
	FGUI_CHECK(ui.pending(image) && renderer.is_valid(target));
	host.check();

	// discard freed the destination, so the pending upload needs another allocation
	const auto destination = [](void* const* args) {
		const auto& resource = *static_cast<const D3D12_RESOURCE_DESC*>(args[3]);
		return resource.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D && UINT(UINT_PTR(args[4])) == D3D12_RESOURCE_STATE_COPY_DEST;
	};
	const pixels untouched(96 * 64, background);
	auto optional = host.record();
	host.clear(optional, root, background);
	FGUI_CHECK(ui.begin(optional, root));
	FGUI_CHECK(renderer.begin_target(target) && renderer.end_target());
	ui.expect_target(target_draws::clear_only);
	{
		const c_quiet quiet;
		const c_dx12_fault fault(native::device, create_resource, 1, code(E_OUTOFMEMORY), true, destination);
		const auto result = ui.end({ { hosted_status::ok, 0, 0 } });
		FGUI_CHECK(fault.calls() == 1 && !result.m_error && !result.m_dropped_instances && ui.blocking() == 1);
	}
	compare("managed optional upload refused", submit(optional, false), untouched, 96, 64);
	FGUI_CHECK(ui.pending(image));

	// the same failure on a required input must leave the host list untouched
	const auto required = host.record();
	FGUI_CHECK(ui.begin(required, root));
	FGUI_CHECK(renderer.begin_target(target));
	ui.draw(image, 0, 0, 16, 8);
	FGUI_CHECK(renderer.end_target() && renderer.draw_target(target, bounds));
	{
		const c_quiet quiet;
		const c_dx12_fault fault(native::device, create_resource, 1, code(E_OUTOFMEMORY), true, destination);
		const auto calls = watch.all_calls(native::list);
		const auto result = ui.end({ { hosted_status::failed, 0, 0 } });
		FGUI_CHECK(fault.calls() == 1 && result.m_error == E_OUTOFMEMORY);
		FGUI_CHECK(watch.all_calls(native::list) == calls && !ui.blocking());
	}
	host.close(required);
	FGUI_RESULT(ui.discarded(ui.frame()), ok);
	FGUI_CHECK(ui.pending(image) && renderer.is_valid(target));
	host.check();

	const auto discarded = paint();
	host.close(discarded);
	FGUI_RESULT(ui.discarded(ui.frame()), ok);
	FGUI_CHECK(ui.pending(image) && renderer.is_valid(target));
	host.check();
	auto painted = paint();
	pixels expected(96 * 64, background);
	fill(expected, { 72, 54, 0, 189 }, 8, 8, 16, 16);
	fill(expected, white, 24, 8, 16, 8);
	fill(expected, { 0, 54, 0, 189 }, 48, 32, 16, 16);
	fill(expected, blue, 64, 32, 16, 8);
	fill(expected, yellow, 76, 44, 12, 12);
	compare("managed producer", submit(painted, false), expected, 96, 64);
	FGUI_CHECK(!ui.pending(image));
	ui.unload(image);
	storage(true);

	// both 4x4 images need new destinations, but only the second is drawn
	const auto a = ui.image(red);
	const auto b = ui.image(blue);
	const auto seed = host.record();
	FGUI_CHECK(ui.begin(seed, root));
	FGUI_CHECK(ui.uploads(seed).m_uploads == 2 && ui.end().m_uploads == 2);
	host.close(seed);
	FGUI_RESULT(ui.discarded(ui.frame()), ok);
	FGUI_CHECK(ui.pending(a) && ui.pending(b) && watch.live_staging() == 2 && watch.live(made::texture) == 1);
	host.check();

	auto priority = host.record();
	host.clear(priority, root, background);
	FGUI_CHECK(ui.begin(priority, root));
	FGUI_CHECK(renderer.begin_target(target));
	ui.draw(b, 0, 0, 32, 16);
	FGUI_CHECK(renderer.end_target() && renderer.draw_target(target, bounds));
	ui.expect_optional_refusal(a);
	{
		const c_quiet quiet;
		const c_dx12_fault fault(native::device, create_resource, 2, code(E_OUTOFMEMORY), true, destination);
		const auto invalid = record_uploads_hosted(ui.context(), nullptr);
		FGUI_CHECK(returns(invalid, hosted_status::invalid_argument) && !invalid.m_uploads && !fault.calls());
		const auto result = ui.uploads(priority);
		FGUI_CHECK(fault.calls() == 2 && result.m_ticket == ui.ticket(ui.frame()) && !result.m_error && result.m_uploads == 1);
		end(target_draws::paint_and_sample);
	}
	FGUI_CHECK(ui.pending(a) && ui.pending(b) && watch.live(made::texture) == 2);
	auto blue_only = untouched;
	fill(blue_only, blue, 8, 8, 32, 16);
	compare("managed upload priority", submit(priority, false), blue_only, 96, 64);
	FGUI_CHECK(ui.pending(a) && !ui.pending(b) && watch.live_staging() == 1);
	ui.unload(b);

	// a one-shot required failure must survive a retry and preserve the earlier copy on this ticket
	const auto commands = [&] { return watch.all_calls(native::list) - watch.list_calls(list_type); };
	enum class cleanup { end_open, end_closed, abandon };
	for (const auto how : { cleanup::end_open, cleanup::end_closed, cleanup::abandon }) {
		const auto prior = ui.image(green);
		const auto recording = host.record();
		FGUI_CHECK(ui.begin(recording, root));
		ui.expect_optional_refusal(a);
		{
			const c_quiet quiet;
			const c_dx12_fault fault(native::device, create_resource, 1, code(E_OUTOFMEMORY), true, destination);
			const auto result = ui.uploads(recording);
			FGUI_CHECK(fault.calls() == 1 && result.m_ticket == ui.ticket(ui.frame()) && !result.m_error && result.m_uploads == 1);
		}
		FGUI_CHECK(renderer.begin_target(target));
		ui.draw(a, 0, 0, 32, 16);
		if (how == cleanup::end_closed)
			FGUI_CHECK(renderer.end_target() && renderer.draw_target(target, bounds));
		const auto before = commands();
		{
			const c_quiet quiet;
			const c_dx12_fault fault(native::device, create_resource, 1, code(E_INVALIDARG), false, destination);
			for (int attempt = 0; attempt < 2; ++attempt) {
				const auto result = ui.uploads(recording, { { hosted_status::failed, 1, 0 } });
				FGUI_CHECK(result.m_ticket == ui.ticket(ui.frame()) && result.m_error == E_INVALIDARG);
				FGUI_CHECK(fault.calls() == 1 && commands() == before);
			}
			if (how == cleanup::abandon)
				ui.abandon();
			else
				FGUI_CHECK(ui.end({ { hosted_status::failed, 1, 0 } }).m_error == E_INVALIDARG);
			FGUI_CHECK(fault.calls() == 1 && commands() == before && ui.blocking() == 1);
		}
		host.close(recording);
		FGUI_RESULT(ui.discarded(ui.frame()), ok);
		FGUI_CHECK(ui.pending(a) && ui.pending(prior) && renderer.is_valid(target));
		ui.unload(prior);
		host.check();
	}
	ui.unload(a);
	FGUI_CHECK(!watch.live_staging());
	storage(true);

	// an empty producer must erase previous content, even when destroyed before the list is recorded
	auto empty = host.record();
	host.clear(empty, root, background);
	FGUI_CHECK(ui.begin(empty, root));
	FGUI_CHECK(!renderer.draw_target(target, bounds) && renderer.begin_target(target) && renderer.end_target());
	FGUI_CHECK(renderer.draw_target(target, bounds) && renderer.destroy_target(target));
	FGUI_CHECK(!renderer.is_valid(target) && !renderer.draw_target(target, bounds) && !renderer.destroy_target(target));
	FGUI_CHECK(renderer.get_resource_stats().m_pending_releases == 1 && !renderer.get_resource_stats().m_live_targets);
	end(target_draws::sample_only, true);
	compare("managed empty", submit(empty, true), untouched, 96, 64);

	// no draw on either side: only the write can keep this ticket and its texture alive
	const auto next = watch.create_target(renderer, desc);
	FGUI_CHECK(next != target && !renderer.is_valid(target));
	auto clear = host.record();
	host.clear(clear, root, background);
	FGUI_CHECK(ui.begin(clear, root));
	FGUI_CHECK(!renderer.begin_target(target) && renderer.begin_target(next));
	FGUI_CHECK(renderer.destroy_target(next) && renderer.end_target());
	end(target_draws::clear_only, true);
	compare("managed clear only", submit(clear, true), untouched, 96, 64);
	FGUI_RESULT(ui.shutdown(), ok);
	check_empty(ui.context());
	finish_checked(host);
	std::puts("managed dx12 native refusal discard reuse sample clear retire ok");
}

// the host presents and resizes by itself, nothing of the ui is in its way
FGUI_DX12_TEST(hosted_swapchain_dx12) {
	c_dx12_host host;
	c_dx12_ui ui(host);
	ui.start();
	auto chain = host.make_swapchain(96, 64);
	for (const auto& [width, height] : { std::pair<UINT, UINT>{ 96, 64 }, { 200, 100 }, { 33, 17 } }) {
		{
			const c_host_scope scope;
			host.finish_work();
			FGUI_CHECK(chain->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0) == S_OK);
		}
		for (int i = 0; i < 3; ++i) {
			ComPtr<ID3D12Resource> buffer;
			s_recording recording = host.record();
			{
				const c_host_scope scope;
				FGUI_CHECK(chain->GetBuffer(chain->GetCurrentBackBufferIndex(), IID_PPV_ARGS(&buffer)) == S_OK);
			}
			const auto target = host.adopt(buffer.Get());
			c_dx12_host::barrier(recording, buffer.Get(), D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
			host.clear(recording, target, background);
			ui.begin(recording, target);
			ui.quad(red, 1, 1, int(width) - 2, int(height) - 2);
			ui.end();
			host.capture(recording, target);
			c_dx12_host::barrier(recording, buffer.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
			const auto value = host.submit(recording);
			ui.submitted(ui.frame(), value);
			host.wait(value);
			pixels expected(size_t(width) * height, background);
			fill(expected, red, 1, 1, int(width) - 2, int(height) - 2, int(width));
			compare("back buffer", host.read(recording), expected, width, height);
			const c_host_scope scope;
			const auto hr = chain->Present(0, 0);
			FGUI_CHECK(hr == S_OK || hr == DXGI_STATUS_OCCLUDED);
			buffer.Reset();
		}
	}
	host.finish_work();
	{
		const c_host_scope scope;
		chain.Reset();
	}
	ui.shutdown();
	finish(host);
}

FGUI_DX12_TEST(hosted_stats_dx12) {
	c_dx12_host host;
	const auto target = host.make_target();
	c_dx12_ui ui(host);
	ui.start();
	auto& renderer = ui.renderer();
	const auto image = ui.image(red);
	s_frame_stats stats{};
	FGUI_CHECK(!renderer.get_frame_stats(stats));
	renderer.set_frame_stats(true);
	const auto clean = [&] { return !stats.m_presented && !stats.m_gpu_valid && !stats.m_gpu_wait_ns && !stats.m_present_ns; };
	for (uint64_t i = 1; i <= 3; ++i) {
		show(host, ui, target, [&] {
			ui.draw(image, 0, 0, 8, 8);
			ui.quad(blue, 8, 0, 8, 8);
		});
		FGUI_CHECK(renderer.get_frame_stats(stats) && stats.m_frame_id == i && stats.m_submitted && !stats.m_skipped && !stats.m_abandoned && clean());
		FGUI_CHECK(stats.m_gpu_missing == i && stats.m_drawn_instances == 2 && stats.m_instances == 2 && stats.m_draw_calls == 1 && !stats.m_dropped_instances);
		const auto& result = s_backend_access::get(&renderer)->frame_result();
		FGUI_CHECK(result.m_recording == frame_recording::closed && !result.m_issued && result.m_present == frame_present::external && !result.m_quarantined);
	}
	// empty counts as submitted
	show(host, ui, target, [] {});
	FGUI_CHECK(renderer.get_frame_stats(stats) && stats.m_frame_id == 4 && stats.m_submitted && !stats.m_skipped && !stats.m_draw_calls && stats.m_gpu_missing == 4 && clean());

	auto recording = host.record();
	ui.begin(recording, target);
	ui.quad(red, 0, 0, 8, 8);
	FGUI_CHECK(s_backend_access::get(&renderer)->frame_result().m_recording == frame_recording::recording);
	ui.abandon();
	FGUI_CHECK(renderer.get_frame_stats(stats) && stats.m_frame_id == 5 && stats.m_abandoned && !stats.m_submitted && !stats.m_draw_calls);
	FGUI_CHECK(s_backend_access::get(&renderer)->frame_result().m_recording == frame_recording::discarded);
	ui.discarded(ui.frame());
	host.close(recording);

	// device loss closes the frame as skipped
	const auto lost = host.record();
	const auto begun = begin_frame_hosted(ui.context(), c_dx12_host::frame(lost, target));
	FGUI_CHECK(begun);
	renderer.draw_quad({ 0, 0 }, { 8, 8 }, opaque);
	{
		const c_quiet quiet;
		const c_dx12_fault reason(native::device, removed_reason, 1, code(DXGI_ERROR_DEVICE_REMOVED), true);
		FGUI_RESULT(end_frame_hosted(ui.context()), device_lost);
		FGUI_CHECK(renderer.get_frame_stats(stats) && stats.m_frame_id == 6 && stats.m_skipped && !stats.m_submitted && !stats.m_abandoned && !stats.m_draw_calls);
		FGUI_RESULT(shutdown_hosted(ui.context()), ok);
	}
	host.close(lost);
	finish(host);
}

// refused and skipped begins publish nothing
FGUI_DX12_TEST(hosted_input_dx12) {
	c_dx12_host host;
	const auto target = host.make_target();
	c_dx12_ui ui(host, 1);
	auto& source = ui.context().get_input();
	ui.start();
	source.set_key('K', true);
	source.add_text(L'x');
	source.set_mouse_position({ 60, 30 });
	const auto recording = host.record();
	auto wrong = c_dx12_host::frame(recording, target);
	wrong.m_width = 16385;
	FGUI_RESULT(begin_frame_hosted(ui.context(), wrong), invalid_argument);
	FGUI_RESULT(begin_frame_hosted(ui.context(), s_hosted_dx12_frame{}), skipped);
	const auto& state = source.state();
	FGUI_CHECK(!state.key_down['K'] && !state.has_mouse && state.text_input.empty() && !source.get_frame());

	FGUI_CHECK(ui.renderer().set_dpi_scale(1.5f) && ui.renderer().dpi_scale() == 1);
	ui.begin(recording, target);
	const auto at = ui.renderer().logical_mouse_position();
	FGUI_CHECK(state.key_pressed['K'] && state.text_input == L"x" && ui.renderer().dpi_scale() == 1.5f && at.m_x == 40 && at.m_y == 20);
	ui.end();
	source.add_text(L'y');
	const auto frames = source.get_frame();
	ui.begin(recording, target); // no free slot
	FGUI_CHECK(source.get_frame() == frames && state.text_input.empty());
	ui.discarded(0);
	ui.begin(recording, target);
	FGUI_CHECK(state.text_input == L"y");
	ui.abandon();
	ui.discarded(1);
	host.close(recording);
	ui.shutdown();
	finish(host);
}

// more than a megabyte of instances while the smaller frame before it is still queued. then growing fails
FGUI_DX12_TEST(hosted_growth_dx12) {
	c_dx12_host host;
	const auto target = host.make_target(129, 129);
	c_dx12_ui ui(host, 2);
	ui.start();
	const auto many = [&](int count) {
		for (int i = 0; i < count; ++i)
			ui.quad(i % 2 ? white : red, i % 128, i / 128, 1, 1);
		ui.quad(blue, 128, 128, 1, 1);
	};
	const auto expect = [&](int count) {
		pixels expected(129 * 129, background);
		for (int i = 0; i < count; ++i)
			expected[size_t(i) / 128 * 129 + i % 128] = i % 2 ? white : red;
		return expected;
	};
	const auto draw = [&](int count) {
		auto recording = host.record();
		host.clear(recording, target, background);
		ui.begin(recording, target);
		many(count);
		ui.end();
		host.capture(recording, target);
		return recording;
	};
	host.hold();
	const auto small_one = draw(10);
	const auto first = host.submit(small_one);
	ui.submitted(0, first);
	const auto big = draw(128 * 128);
	const auto second = host.submit(big);
	ui.submitted(1, second);
	host.open();
	host.wait(second);
	auto expected = expect(10);
	expected.back() = blue;
	compare("small", host.read(small_one), expected, 129, 129);
	expected = expect(128 * 128);
	expected.back() = blue;
	compare("big", host.read(big), expected, 129, 129);
	// the same slot shrinks and grows without another allocation
	auto& watch = c_dx12_watch::get();
	for (int i = 0; i < 2; ++i)
		show(host, ui, target, [&] { many(128 * 128); });
	const auto created = watch.created();
	for (int i = 0; i < 4; ++i)
		show(host, ui, target, [&] { many(i % 2 ? 5 : 128 * 128); });
	FGUI_CHECK(watch.created() == created);
	ui.shutdown();

	// refused: the prefix that fits is drawn and the rest counted
	for (const bool mapping : { false, true }) {
		ui.start();
		auto recording = host.record();
		host.clear(recording, target, background);
		ui.begin(recording, target);
		many(128 * 128);
		watch.set_phase(phase::end);
		s_hosted_result result;
		{
			const c_quiet quiet;
			const c_dx12_fault fault(mapping ? native::resource : native::device, mapping ? resource_map : create_resource, 1, code(E_OUTOFMEMORY), true);
			watch.set_phase(phase::end);
			result = end_frame_hosted(ui.context());
			FGUI_CHECK(fault.calls());
		}
		watch.set_phase(phase::other);
		watch.check();
		FGUI_CHECK(result.m_ticket == ui.ticket(0));
		ui.ended();
		std::printf("growth refused at %s: dropped %llu\n", mapping ? "Map" : "creation", static_cast<unsigned long long>(result.m_dropped_instances));
		host.capture(recording, target);
		const auto value = host.submit(recording);
		host.wait(value);
		const auto picture = host.read(recording);
		const auto drawn = size_t(std::count_if(picture.begin(), picture.end(), [](const rgba& pixel) { return pixel != background; }));
		// 7.1: the frame is recorded with the prefix that fits, only the count tells. a heap that cannot be mapped has not grown either
		FGUI_CHECK(returns(result, hosted_status::ok) && result.m_dropped_instances && drawn && drawn + result.m_dropped_instances == 128 * 128 + 1);
		compare("prefix", picture, expect(int(drawn)), 129, 129);
		ui.submitted(0, value);
		ui.shutdown();
		ui.start();
		const auto again = show(host, ui, target, [&] { many(128 * 128); });
		auto whole = expect(128 * 128);
		whole.back() = blue;
		compare("after refusal", host.read(again), whole, 129, 129);
		ui.shutdown();
	}
	finish(host);
}

// a warmed frame makes no native object, and its lists may run again
FGUI_DX12_TEST(hosted_steady_dx12) {
	c_dx12_host host;
	auto& watch = c_dx12_watch::get();
	const auto target = host.make_target();
	c_dx12_ui ui(host);
	ui.start();
	ui.loose();
	const auto image = ui.renderer().load_image(red.data(), 1, 1);
	const auto warmed = [&] {
		ui.renderer().draw_quad({ 0, 0 }, { 40, 40 }, opaque);
		ui.renderer().draw_image(image, { 40, 0 }, { 10, 10 });
		ui.renderer().draw_text("warm", { 4, 4 }, L"Verdana", 14, { 1, 0, 0, 1 });
	};
	for (int i = 0; i < 4; ++i)
		show(host, ui, target, warmed);
	const auto created = watch.created();
	for (int i = 0; i < 9; ++i) {
		watch.reset_calls();
		show(host, ui, target, warmed);
		for (const UINT slot : { create_pipeline, create_descriptors, create_root_signature, create_view, create_resource, create_heap, create_placed })
			FGUI_CHECK(!watch.calls(native::device, slot));
		FGUI_CHECK(watch.list_calls(list_descriptors) == 1 && watch.list_calls(list_root) == 1 && watch.list_calls(list_pipeline) == 1 && !watch.list_calls(list_barrier));
	}

	// more than half of what a slot's buffer holds, so every frame has to start at its beginning again
	for (int i = 0; i < 9; ++i) {
		const auto recording = show(host, ui, target, [&] {
			for (int k = 0; k < 9000; ++k)
				ui.renderer().draw_quad({ 0, 0 }, { 8, 8 }, { 0, 0, 1, 1 });
			ui.renderer().draw_quad({ 0, 0 }, { 96, 64 }, { 1, 0, 0, 1 });
		});
		FGUI_CHECK(host.read(recording) == pixels(96 * 64, red));
		host.check();
	}
	FGUI_CHECK(watch.created() == created);
	ui.shutdown();
	finish(host);
}

#ifdef _DEBUG
namespace {
	long countdown = 0;
	DWORD refused_thread = 0;
	size_t smallest = 0;

	// refuses one allocation of the library. the watch's own do not count
	struct s_refusal {
		explicit s_refusal(long nth, size_t above = 0) {
			countdown = nth;
			smallest = above;
			refused_thread = GetCurrentThreadId();
			_CrtSetAllocHook([](int operation, void*, size_t size, int type, long, const unsigned char*, int) -> int {
				return operation != _HOOK_ALLOC || type == _CRT_BLOCK || size <= smallest || GetCurrentThreadId() != refused_thread || c_dx12_watch::busy() || --countdown != 0;
			});
		}
		~s_refusal() { _CrtSetAllocHook(nullptr); }
	};
}
#endif

FGUI_DX12_TEST(hosted_out_of_memory_dx12) {
#ifdef _DEBUG
	c_dx12_host host;
	auto& watch = c_dx12_watch::get();
	const auto target = host.make_target();
	c_context context;
	UINT refused = 0;

	// not the setup: the debug containers of the compiler allocate in constructors that may not throw
	FGUI_RESULT(initialize_hosted(context, host.config(1)), ok);
	auto& source = context.get_input();
	auto& renderer = *context.get_renderer();
	const auto assets = load_scene(renderer);
	size_t length = 64;
	for (long nth = 1;; ++nth) {
		FGUI_CHECK(nth < 100);
		const auto recording = host.record();
		source.add_text(std::wstring(length *= 2, L'x')); // publishing it has to allocate
		s_hosted_result result;
		{
			const c_quiet quiet;
			const s_refusal refusal(nth);
			result = begin_frame_hosted(context, c_dx12_host::frame(recording, target));
		}
		host.close(recording);
		if (countdown > 0) {
			FGUI_CHECK(result);
			renderer.abandon_frame();
			FGUI_RESULT(report_discarded(context, result.m_ticket), ok);
			break;
		}
		++refused;
		// no frame is open and no report is owed, or the only slot would be gone
		FGUI_CHECK(returns(result, hosted_status::failed) && !result.m_ticket);
		FGUI_RESULT(end_frame_hosted(context), no_frame);
	}
	FGUI_CHECK(refused);

	// loading: an empty handle or an exception, but nothing half done
	for (const bool font : { false, true }) {
		refused = 0;
		for (long nth = 1;; ++nth) {
			FGUI_CHECK(nth < 2000);
			const auto live = watch.live_total();
			const auto resources = renderer.get_resource_stats();
			image_handle image;
			font_handle letters;
			bool thrown = false;
			{
				const c_quiet quiet;
				// text needs containers whose debug iterators take 16 bytes in constructors that may not throw
				const s_refusal refusal(nth, font ? 16 : 0);
				try {
					if (font)
						letters = renderer.get_font(L"Verdana", 40);
					else
						image = renderer.load_image(red.data(), 1, 1);
				} catch (const std::bad_alloc&) {
					thrown = true;
				}
			}
			watch.check();
			if (countdown > 0) {
				FGUI_CHECK(!thrown && (font ? bool(letters) : bool(image)));
				renderer.unload_font(letters);
				renderer.unload_image(image);
				break;
			}
			++refused;
			if (image || letters) { // it could do without that one
				renderer.unload_font(letters);
				renderer.unload_image(image);
			}
			const auto after = renderer.get_resource_stats();
			FGUI_CHECK(watch.live_total() == live && after.m_live_fonts == resources.m_live_fonts && after.m_live_images == resources.m_live_images);
		}
		std::printf("%s: %u\n", font ? "font" : "image", refused);
		FGUI_CHECK(refused);
	}

	// 13.5: a warmed frame allocates nothing from begin to end, so nothing is left to refuse there. what end asks the device for
	// is refused in hosted_frame_faults_dx12
	const auto draw_warm = [&](UINT frame, bool counted) {
		auto recording = host.record();
		host.clear(recording, target, background);
		const auto ask = c_dx12_host::frame(recording, target);
		s_hosted_result begun, result;
		long allocations = 0;
		{
			const s_refusal counter(LONG_MAX);
			begun = begin_frame_hosted(context, ask);
			allocations = LONG_MAX - countdown;
		}
		FGUI_CHECK(begun);
		watch.open(frame, recording.list(), target.m_view);
		draw_scene(assets, renderer);
		watch.set_phase(phase::end);
		{
			const s_refusal counter(LONG_MAX);
			result = end_frame_hosted(context);
			allocations += LONG_MAX - countdown;
		}
		watch.set_phase(phase::other);
		FGUI_CHECK(result);
		if (allocations && counted)
			std::printf("%ld allocations\n", allocations);
		FGUI_CHECK(!allocations || !counted);
		watch.seal(frame);
		host.capture(recording, target);
		const auto value = host.submit(recording);
		host.wait(value);
		check_scene(host.read(recording), background);
		watch.executed(frame);
		watch.resolve(frame);
		FGUI_RESULT(report_submitted(context, begun.m_ticket, host.fence(), value), ok);
		FGUI_RESULT(report_idle(context), ok);
		watch.check();
	};
	for (UINT i = 0; i < 8; ++i)
		draw_warm(200000 + i, i >= 4);
	FGUI_RESULT(shutdown_hosted(context), ok);
	finish(host);
#else
	FGUI_SKIP("allocation failures need the debug heap");
#endif
}

namespace {
	// what no caller can cause in this version: every native call of end is noexcept and nothing in it allocates
	enum class thrown { nothing, before_recording, after_recording, in_end } throwing = thrown::nothing;

	class c_throwing_backend : public c_dx12_hosted_backend {
	public:
		void submit(const s_draw_list& list) override {
			if (throwing == thrown::before_recording)
				throw std::bad_alloc();
			c_dx12_hosted_backend::submit(list);
			if (throwing == thrown::after_recording)
				throw std::runtime_error("after the draws");
		}
		void end_frame() override {
			if (throwing == thrown::in_end)
				throw s_dx12_failure(E_ABORT, "in end");
			c_dx12_hosted_backend::end_frame();
		}
	};

	// the way into a private member that the language leaves open: an explicit instantiation may name it
	std::unique_ptr<c_renderer>& renderer_of(c_context& context);
	template <std::unique_ptr<c_renderer> c_context::* member>
	struct s_opened {
		friend std::unique_ptr<c_renderer>& renderer_of(c_context& context) { return context.*member; }
	};
	template struct s_opened<&c_context::m_render>;
}

// 5.2, 10.3: an exception in end closes the frame, and the host still owes its report
FGUI_DX12_TEST(hosted_end_exception_dx12) {
	c_dx12_host host;
	auto& watch = c_dx12_watch::get();
	const auto target = host.make_target();
	c_context context;
	{
		// as initialize_hosted does it
		auto backend = std::make_unique<c_throwing_backend>();
		FGUI_RESULT(backend->initialize(host.config(1)), ok); // one slot, so a lost one is seen at once
		renderer_of(context) = s_backend_access::make_renderer(std::move(backend), context.get_input(), {});
	}
	auto& renderer = *context.get_renderer();
	renderer.initialize();
	renderer.set_frame_stats(true);

	UINT frame = 300000;
	for (const auto where : { thrown::before_recording, thrown::after_recording, thrown::in_end, thrown::nothing }) {
		const auto image = renderer.load_image(red.data(), 1, 1);
		auto recording = host.record();
		host.clear(recording, target, background);
		const auto begun = begin_frame_hosted(context, c_dx12_host::frame(recording, target));
		FGUI_CHECK(begun && image);
		watch.open(++frame, recording.list(), target.m_view);
		renderer.draw_image(image, { 0, 0 }, { 96, 64 });
		throwing = where;
		s_hosted_result result;
		{
			const c_quiet quiet;
			watch.set_phase(phase::end);
			result = end_frame_hosted(context);
			watch.set_phase(phase::other);
		}
		throwing = thrown::nothing;
		watch.seal(frame);
		std::printf("thrown %d: status %d error 0x%08lx uploads %u\n", int(where), int(result.m_status), static_cast<unsigned long>(result.m_error), result.m_uploads);
		const bool drawn = where != thrown::before_recording;
		const HRESULT error = where == thrown::before_recording ? E_OUTOFMEMORY : where == thrown::after_recording ? E_FAIL : where == thrown::in_end ? E_ABORT : S_OK;
		FGUI_CHECK(result.m_status == (error ? hosted_status::failed : hosted_status::ok) && result.m_error == error);
		FGUI_CHECK(result.m_ticket == begun.m_ticket && result.m_uploads == (drawn ? 1u : 0u));
		FGUI_RESULT(end_frame_hosted(context), no_frame);
		FGUI_CHECK(get_hosted_info(context).m_unreported == 1 && is_upload_pending(context, image));
		s_frame_stats stats{};
		FGUI_CHECK(renderer.get_frame_stats(stats) && stats.m_abandoned == (error != S_OK) && stats.m_submitted == !error); // 4.4
		FGUI_RESULT(begin_frame_hosted(context, c_dx12_host::frame(recording, target)), unreported);
		if (drawn) // a frame that reached no list holds nothing up
			FGUI_RESULT(shutdown_hosted(context), unreported);

		host.capture(recording, target);
		const auto value = host.submit(recording);
		host.wait(value);
		FGUI_CHECK(host.read(recording) == pixels(96 * 64, drawn ? red : background));
		watch.executed(frame);
		FGUI_RESULT(report_submitted(context, begun.m_ticket, host.fence(), value), ok);
		watch.resolve(frame);
		FGUI_RESULT(report_idle(context), ok);
		FGUI_CHECK(is_upload_pending(context, image) == !drawn && !get_hosted_info(context).m_unreported);
		renderer.unload_image(image);
		watch.check();
		host.check();
	}
	FGUI_RESULT(shutdown_hosted(context), ok);
	finish(host);
}

// 13.3: the rules themselves. today's external backend breaks them, and so does each forbidden call made by the test
FGUI_DX12_TEST(hosted_rules_dx12) {
	c_dx12_host host;
	auto& watch = c_dx12_watch::get();
	const auto recording = host.record(), closed = host.record();
	host.close(closed);
	const auto fence = host.make_fence();
	const auto found = [&](const char* name, const std::function<void()>& call) {
		call();
		const auto broken = watch.take_violations();
		std::printf("%s: %s\n", name, broken.empty() ? "not found" : broken.front().c_str());
		FGUI_CHECK(!broken.empty());
		return broken.front();
	};
	auto* const device = host.device();
	auto* const queue = host.queue();
	auto* const list = recording.list();
	ID3D12CommandList* const lists[] = { closed.list() };
	const D3D12_COMMAND_QUEUE_DESC direct{ D3D12_COMMAND_LIST_TYPE_DIRECT };
	const D3D12_DESCRIPTOR_HEAP_DESC views{ D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1 };
	const auto target = host.make_target();
	ComPtr<IUnknown> made;
	ComPtr<ID3D12DescriptorHeap> heap;
	ComPtr<ID3D12CommandAllocator> allocator;
	const float color[4]{};
	found("CreateCommandQueue", [&] { (void)device->CreateCommandQueue(&direct, __uuidof(ID3D12CommandQueue), &made); });
	found("CreateCommandAllocator", [&] { (void)device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)); });
	found("CreateCommandList", [&] { (void)device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, __uuidof(ID3D12GraphicsCommandList), &made); });
	found("CreateFence", [&] { (void)device->CreateFence(0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence), &made); });
	found("RTV heap", [&] { (void)device->CreateDescriptorHeap(&views, IID_PPV_ARGS(&heap)); });
	found("CreateRenderTargetView", [&] { device->CreateRenderTargetView(target.m_texture.Get(), nullptr, heap->GetCPUDescriptorHandleForHeapStart()); });
	found("ExecuteCommandLists", [&] { queue->ExecuteCommandLists(1, lists); });
	found("queue Signal", [&] { (void)queue->Signal(fence.Get(), 1); });
	found("queue Wait", [&] { (void)queue->Wait(fence.Get(), 1); });
	found("fence Signal", [&] { (void)fence->Signal(2); });
	found("SetEventOnCompletion", [&] { (void)fence->SetEventOnCompletion(1, nullptr); });
	found("ClearRenderTargetView", [&] { list->ClearRenderTargetView(target.m_view, color, 0, nullptr); });
	found("a draw outside of end", [&] { list->DrawInstanced(0, 0, 0, 0); });
	found("list Close", [&] { (void)list->Close(); });
	host.finish_work();
	found("allocator Reset", [&] { (void)recording.m_allocator->Reset(); });
	found("list Reset", [&] { (void)list->Reset(recording.m_allocator.Get(), nullptr); });
	host.close(recording);
	{
		// asking for a newer interface is no offence, what is called through it is seen
		ComPtr<ID3D12Device4> newer;
		ComPtr<ID3D12InfoQueue> messages;
		FGUI_CHECK(device->QueryInterface(IID_PPV_ARGS(&newer)) == S_OK);
		watch.check();
		found("CreateCommandList1", [&] { (void)newer->CreateCommandList1(0, D3D12_COMMAND_LIST_TYPE_DIRECT, D3D12_COMMAND_LIST_FLAG_NONE, __uuidof(ID3D12GraphicsCommandList), &made); });
		found("an unknown interface", [&] { (void)device->QueryInterface(IID_PPV_ARGS(&messages)); });
	}
	found("DestroyWindow", [] { DestroyWindow(nullptr); });
	found("UnregisterClassW", [] { UnregisterClassW(L"flashgui no such class", nullptr); });
	found("PostMessageW", [] { PostMessageW(HWND_MESSAGE, WM_NULL, 0, 0); });
	found("SetWindowLongPtrW", [] { SetWindowLongPtrW(nullptr, GWLP_USERDATA, 0); });
	found("Sleep", [] { Sleep(0); });
	found("CreateEventW", [] { CloseHandle(CreateEventW(nullptr, FALSE, FALSE, nullptr)); });
	found("WaitForSingleObject", [] { WaitForSingleObject(GetCurrentProcess(), 0); });
	found("CreateDXGIFactory2", [&] { (void)CreateDXGIFactory2(0, __uuidof(IDXGIFactory4), &made); });
	found("D3D12CreateDevice", [] { (void)D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), nullptr); });
	for (const auto fence_reading : { phase::uploads, phase::end, phase::native_end })
		found("a fence read while recording", [&] {
			watch.set_phase(fence_reading);
			(void)fence->GetCompletedValue();
			watch.set_phase(phase::other);
		});

	// the same work through external mode
	auto chain = host.make_swapchain(96, 64);
	c_context external;
	const auto first = found("external mode", [&] { FGUI_CHECK(initialize(external, 2, chain.Get(), host.queue())); });
	FGUI_CHECK(first.find("table 0 slot 9 ") != std::string::npos); // CreateCommandAllocator
	const c_host_scope scope;
	external.get_renderer()->wait_for_gpu();
	external.shutdown();
	chain.Reset();
	made.Reset();
	heap.Reset();
	allocator.Reset();
	watch.take_violations();
	host.drop_messages();
	host.finish();
}

namespace {
	// what every one of the public functions does to a hosted context, in all its states. the watch judges
	void call_everything(c_dx12_host& host, c_dx12_ui& ui, const s_dx12_target& target) {
		auto& context = ui.context();
		auto& r = ui.renderer();
		const c_quiet quiet;
		(void)r.measure_text("measure", L"Verdana", 12);
		s_text_desc text;
		text.m_family = L"Verdana";
		(void)r.measure_text_desc("measure", text);
		(void)r.get_font_families();
		(void)r.get_fps();
		(void)r.get_resource_stats();
		(void)r.client_to_logical({ 1, 1 });
		r.use_window_dpi();
		(void)r.set_dpi_scale(1.f);
		r.set_frame_stats(true);
		r.post_present();
		r.wait_for_gpu();
		r.release_resources();
		r.create_resources();
		FGUI_CHECK(!recreate_swapchain_buffers(context)); // 11
		release_swapchain_buffers(context);
		FGUI_CHECK(!recreate_swapchain_buffers(context));
		set_vsync(context, true);
		FGUI_CHECK(!is_window_alive(context) && !is_device_lost(context));
		(void)get_hosted_info(context);
		(void)is_upload_pending(context, image_handle{});
		(void)is_upload_pending(context, font_handle{});
		(void)initialize_hosted(context, host.config());
		(void)report_submitted(context, {}, nullptr, 0);
		(void)report_completed(context, {});
		(void)report_discarded(context, {});
		(void)shutdown_hosted(context);
		(void)begin_frame_hosted(context, s_hosted_dx12_frame{});
		(void)target;
		c_dx12_watch::get().check();
	}
}

FGUI_DX12_TEST(hosted_ownership_dx12) {
	c_dx12_host host;
	auto& watch = c_dx12_watch::get();
	const auto target = host.make_target();
	c_dx12_ui ui(host);
	ui.start();
	const auto counts = host.references();
	host.hold();
	std::vector<s_recording> recordings;
	for (int i = 0; i < 3; ++i) {
		recordings.push_back(host.record());
		auto& recording = recordings.back();
		host.clear(recording, target, background);
		ui.loose();
		ui.begin(recording, target);
		draw_everything(ui.renderer());
		ui.end();
		ui.renderer().set_frame_stats(i == 1);
		host.capture(recording, target);
		// unreported, unknown, in flight: a shutdown is refused each time
		if (i == 0)
			call_everything(host, ui, target);
		const auto value = host.submit(recording);
		if (i == 1) {
			ui.unknown(ui.frame());
			call_everything(host, ui, target);
		}
		ui.submitted(ui.frame(), value);
		call_everything(host, ui, target);
	}
	host.open();
	host.finish_work();
	ui.idle();
	const auto after = host.references();
	FGUI_CHECK(std::equal(counts.begin() + 1, counts.end(), after.begin() + 1)); // no fence, list or target is held any more
	for (const UINT slot : { queue_execute, queue_signal, queue_wait })
		FGUI_CHECK(!watch.calls(native::queue, slot));
	ui.shutdown();
	finish(host);
}

namespace {
	// left out of ordinary runs: the owner decides when a real driver may be used
	void hardware(const std::function<void(c_dx12_host&)>& run) {
		wchar_t allowed[8]{};
		if (!GetEnvironmentVariableW(L"FGUI_HARDWARE", allowed, 8) || allowed[0] != L'1')
			FGUI_SKIP("not run: needs a hardware adapter, set FGUI_HARDWARE=1 to allow it");
		c_dx12_host host(c_dx12_host::kind::hardware);
		run(host);
		finish(host);
	}

	void hardware_format(DXGI_FORMAT format) {
		hardware([&](c_dx12_host& host) {
			for (const UINT samples : { 1u, 4u }) {
				c_dx12_ui ui(host, 3, format, samples);
				ui.start();
				const auto target = host.make_target(96, 64, format, samples);
				check_layers(host, ui, target);
				if (format != DXGI_FORMAT_R10G10B10A2_UNORM && samples == 1)
					check_shared_scene(host, ui, target);
				ui.shutdown();
			}
		});
	}

	// 6.1: a texture without a copy is a null descriptor, which has to sample as transparent black
	void check_null_descriptor(c_dx12_host& host) {
		const auto target = host.make_target();
		c_dx12_ui ui(host);
		ui.start();
		const auto image = ui.image(red);
		auto recording = host.record();
		host.clear(recording, target, background);
		ui.begin(recording, target, hosted_pass::native);
		ui.draw(image, 0, 0, 96, 64);
		host.begin_pass(recording, target);
		FGUI_CHECK(ui.end().m_missing_draws == 1);
		host.end_pass(recording);
		host.capture(recording, target);
		const auto value = host.submit(recording);
		host.wait(value);
		ui.submitted(0, value);
		compare("null descriptor", host.read(recording), pixels(96 * 64, background), 96, 64);
		ui.shutdown();
	}
}

FGUI_DX12_TEST(hosted_null_descriptor_dx12) {
	c_dx12_host host;
	check_null_descriptor(host);
	finish(host);
}

FGUI_DX12_TEST(hosted_hardware_null_descriptor_dx12) { hardware(check_null_descriptor); }
FGUI_DX12_TEST(hosted_hardware_rgba8_dx12) { hardware_format(DXGI_FORMAT_R8G8B8A8_UNORM); }
FGUI_DX12_TEST(hosted_hardware_bgra8_dx12) { hardware_format(DXGI_FORMAT_B8G8R8A8_UNORM); }
FGUI_DX12_TEST(hosted_hardware_rgb10_dx12) { hardware_format(DXGI_FORMAT_R10G10B10A2_UNORM); }

// a d3d11 ui, a window of its own and a hosted d3d12 one, frame inside of frame
FGUI_DX12_TEST(combined_hosted_dx12) {
	const c_warp_windows warp;
	c_dx12_host host;
	const auto eleven_host = make_dx11_host();
	auto& other = *eleven_host;
	const auto target = host.make_target();
	const auto far_target = other.make_target(96, 64);
	c_dx12_ui ui(host, 2);
	c_context eleven, standalone;
	ui.start();
	FGUI_RESULT(initialize_hosted(eleven, other.config()), ok);
	{
		const c_host_scope scope;
		FGUI_CHECK(initialize_unpaced(standalone, 2));
	}
	check_custody(2, 0);
	const auto draw_window = [&] {
		const c_host_scope scope;
		auto& r = *standalone.get_renderer();
		r.set_frame_stats(true);
		r.begin_frame();
		shared_scene(r);
		r.end_frame();
		s_frame_stats stats{};
		FGUI_CHECK(r.get_frame_stats(stats) && stats.m_submitted && !stats.m_dropped_instances && !is_device_lost(standalone));
	};
	const auto image = ui.image(red);
	for (int i = 0; i < 6; ++i) {
		other.clear(far_target, background);
		auto recording = host.record();
		host.clear(recording, target, background);
		FGUI_RESULT(begin_frame_hosted(eleven, far_target.frame()), ok);
		ui.begin(recording, target);
		draw_window();
		shared_scene(*eleven.get_renderer());
		ui.draw(image, i, i, 40, 20);
		FGUI_RESULT(end_frame_hosted(eleven), ok);
		check_scene(other.read(far_target), background);
		draw_window();
		ui.end();
		host.capture(recording, target);
		host.hold();
		const auto value = host.submit(recording);
		ui.submitted(ui.frame(), value);
		draw_window(); // the other queue does not wait for ours
		host.open();
		host.wait(value);
		compare("combined", host.read(recording), ui.picture(ui.frame(), background), 96, 64);
		if (i == 3) {
			const c_host_scope scope;
			standalone.shutdown();
			check_custody(1, 0);
			FGUI_CHECK(initialize_unpaced(standalone, 2));
		}
	}
	// each goes in turn, the rest stays
	FGUI_RESULT(shutdown_hosted(eleven), ok);
	draw_window();
	show(host, ui, target, [&] { ui.draw(image, 0, 0, 5, 5); });
	ui.shutdown();
	draw_window();
	{
		const c_host_scope scope;
		standalone.shutdown();
	}
	finish(other);
	finish(host);
}

// reports and drawing on other threads, one after the other
FGUI_DX12_TEST(hosted_threads_dx12) {
	c_dx12_host host;
	const auto target = host.make_target();
	c_dx12_ui ui(host, 2);
	const auto elsewhere = [](const std::function<void()>& work) {
		std::exception_ptr failure;
		const c_host_scope scope; // for the thread itself
		std::thread([&] {
			try {
				work();
			} catch (...) {
				failure = std::current_exception();
			}
		}).join();
		if (failure)
			std::rethrow_exception(failure);
	};
	elsewhere([&] { ui.start(); });
	UINT image = 0;
	elsewhere([&] { image = ui.image(red); });
	auto recording = host.record();
	host.clear(recording, target, background);
	elsewhere([&] {
		ui.begin(recording, target);
		ui.draw(image, 0, 0, 50, 50);
	});
	ui.end();
	host.capture(recording, target);
	const auto value = host.submit(recording);
	elsewhere([&] { ui.submitted(0, value); });
	host.wait(value);
	compare("threads", host.read(recording), ui.picture(0, background), 96, 64);
	elsewhere([&] { ui.shutdown(); });
	ui.start();
	check_shared_scene(host, ui, target);
	elsewhere([&] { ui.drop(true); });
	finish(host);
}

// 2.4: contexts are independent, also on one device. the watch follows one thread at a time, so here the pictures, the debug layer
// and the table of entries judge
FGUI_DX12_TEST(hosted_parallel_dx12) {
	c_dx12_host host;
	std::vector<std::unique_ptr<c_dx12_host>> hosts;
	hosts.push_back(std::make_unique<c_dx12_host>(c_dx12_host::kind::independent));
	hosts.push_back(std::make_unique<c_dx12_host>(c_dx12_host::kind::independent));
	std::exception_ptr failures[2];
	const auto work = [&](int index) {
		const c_host_scope unwatched;
		try {
			auto& own = *hosts[index];
			const auto target = own.make_target();
			const rgba color = index ? blue : red;
			for (int round = 0; round < 12; ++round) {
				// both on one device, whose creating calls are free-threaded. lists and queues are each thread's own
				c_context context, shared;
				FGUI_CHECK(initialize_hosted(context, own.config()) && initialize_hosted(shared, host.config(1)));
				for (int i = 0; i < 5; ++i) {
					auto& renderer = *context.get_renderer();
					const auto image = renderer.load_image(color.data(), 1, 1);
					auto recording = own.record();
					const auto begun = begin_frame_hosted(context, c_dx12_host::frame(recording, target));
					FGUI_CHECK(begun && image);
					renderer.draw_image(image, { 0, 0 }, { 96, 64 });
					FGUI_CHECK(end_frame_hosted(context));
					renderer.unload_image(image);
					own.capture(recording, target);
					const auto value = own.submit(recording);
					FGUI_CHECK(report_submitted(context, begun.m_ticket, own.fence(), value));
					own.wait(value);
					FGUI_CHECK(own.read(recording) == pixels(96 * 64, color));
					FGUI_CHECK(shared.get_renderer()->load_image(color.data(), 1, 1));
				}
				if (round % 3 == 0)
					shared.shutdown();
				else
					FGUI_CHECK(shutdown_hosted(shared));
				FGUI_CHECK(shutdown_hosted(context));
			}
		} catch (...) {
			failures[index] = std::current_exception();
		}
	};
	{
		const c_host_scope scope;
		std::thread first(work, 0), second(work, 1);
		first.join();
		second.join();
	}
	for (const auto& failure : failures)
		if (failure)
			std::rethrow_exception(failure);
	check_custody(0, 0);
	for (const auto& each : hosts)
		each->finish();
	finish(host);
}

// C2 of the memory review: after the last serial comes none, 0 marks a free slot
FGUI_DX12_TEST(hosted_serial_dx12) {
	c_dx12_host host;
	const auto target = host.make_target();
	c_dx12_ui ui(host, 2);
	ui.start();
	const auto recording = host.record();
	const auto frame = c_dx12_host::frame(recording, target);
	auto& renderer = ui.renderer();

	// no public call gets there. a few hundred frames give the serial a value that nothing else has, frame counts included, and that
	// value is then moved wherever the backend keeps it, itself or in a block that it points to
	for (int i = 0; i < 7; ++i) {
		renderer.begin_frame();
		renderer.end_frame();
	}
	s_hosted_result first;
	for (int i = 0; i < 700; ++i) {
		if (first)
			FGUI_RESULT(report_discarded(ui.context(), first.m_ticket), ok);
		first = begin_frame_hosted(ui.context(), frame);
		FGUI_CHECK(first);
		renderer.abandon_frame();
	}
	FGUI_RESULT(report_discarded(ui.context(), first.m_ticket), ok); // no slot keeps it
	uint64_t pair[2]; // owner and serial, the header is frozen
	static_assert(sizeof(first.m_ticket) == sizeof(pair));
	std::memcpy(pair, &first.m_ticket, sizeof(pair));
	const auto move_serial = [&](void* block, size_t size) {
		UINT moved = 0;
		for (size_t i = 0; i + sizeof(uint64_t) <= size; i += sizeof(uint64_t))
			if (auto& value = *reinterpret_cast<uint64_t*>(static_cast<BYTE*>(block) + i); value == pair[1]) {
				value = UINT64_MAX - 1;
				++moved;
			}
		return moved;
	};
	const auto size_of = [](void* block) {
#ifdef _DEBUG
		return _CrtIsValidHeapPointer(block) ? _msize_dbg(block, _NORMAL_BLOCK) : 0;
#else
		return HeapValidate(GetProcessHeap(), 0, block) ? _msize(block) : 0;
#endif
	};
	auto* const backend = dynamic_cast<void*>(s_backend_access::get(&renderer));
	const auto size = size_of(backend);
	UINT found = move_serial(backend, size);
	for (size_t i = 0; !found && i + sizeof(void*) <= size; i += sizeof(void*))
		if (void* const other = *reinterpret_cast<void**>(static_cast<BYTE*>(backend) + i); other && !(UINT_PTR(other) % 16) && size_of(other))
			found = move_serial(other, size_of(other));
	if (!found)
		std::puts("the serial is kept in a way that this test does not know, nothing is said about the library");
	FGUI_CHECK(found);
	const auto final_one = begin_frame_hosted(ui.context(), frame);
	FGUI_CHECK(final_one && final_one.m_ticket && final_one.m_ticket != first.m_ticket);
	renderer.abandon_frame();
	for (int i = 0; i < 3; ++i) {
		const c_quiet quiet;
		const auto none = begin_frame_hosted(ui.context(), frame);
		FGUI_CHECK(returns(none, hosted_status::failed) && !none.m_ticket); // 5.2
		FGUI_RESULT(end_frame_hosted(ui.context()), no_frame);
	}
	FGUI_RESULT(report_discarded(ui.context(), final_one.m_ticket), ok);
	FGUI_RESULT(report_discarded(ui.context(), final_one.m_ticket), already_reported);
	host.close(recording);
	ui.shutdown();
	ui.start(); // a new lifetime counts from the beginning
	check_shared_scene(host, ui, target);
	ui.shutdown();
	finish(host);
}
