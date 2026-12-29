#include "pch.h"
#include "dx11_hosted_backend.h"

using namespace fgui;
using Microsoft::WRL::ComPtr;

static bool same_device(const ComPtr<ID3D11Device>& a, const ComPtr<ID3D11Device>& b) {
	if (a == b)
		return true;

	ComPtr<IUnknown> first, second;
	return a && b && SUCCEEDED(a.As(&first)) && SUCCEEDED(b.As(&second)) && first == second;
}

// slots up to the last bound one
template <typename t_view>
static UINT count_bound(t_view* const* views, UINT slots) {
	while (slots && !views[slots - 1])
		--slots;
	return slots;
}

template <typename t_object>
static void release(t_object* const* objects, UINT count) {
	for (UINT i = 0; i < count; ++i)
		ComPtr<t_object>().Attach(objects[i]);
}

static void unbind_texture(ID3D11DeviceContext* context) noexcept {
	ID3D11ShaderResourceView* empty = nullptr;
	context->PSSetShaderResources(0, 1, &empty);
}

void c_dx11_saved_state::capture(ID3D11DeviceContext* context, ID3D11DeviceContext1* ranged, ID3D11RenderTargetView* target,
	UINT uav_slots, bool multiple_targets) noexcept {
	context->OMGetRenderTargets(target_slots, m_targets, &m_depth);
	context->OMGetRenderTargetsAndUnorderedAccessViews(0, nullptr, nullptr, 0, uav_slots, m_output_uavs);
	m_output_uav_count = count_bound(m_output_uavs, uav_slots);
	context->OMGetBlendState(&m_blend, m_blend_factor, &m_sample_mask);
	context->OMGetDepthStencilState(&m_depth_stencil, &m_stencil_reference);

	context->RSGetState(&m_rasterizer);
	m_viewport_count = m_scissor_count = viewport_slots;
	context->RSGetViewports(&m_viewport_count, m_viewports);
	context->RSGetScissorRects(&m_scissor_count, m_scissors);

	context->IAGetInputLayout(&m_input_layout);
	context->IAGetPrimitiveTopology(&m_topology);
	context->IAGetIndexBuffer(&m_indices, &m_index_format, &m_index_offset);
	context->IAGetVertexBuffers(0, 2, m_vertices, m_strides, m_offsets);

	m_vs.m_count = m_hs.m_count = m_ds.m_count = m_gs.m_count = m_ps.m_count = _countof(m_vs.m_instances);
	context->VSGetShader(&m_vs.m_shader, m_vs.m_instances, &m_vs.m_count);
	context->HSGetShader(&m_hs.m_shader, m_hs.m_instances, &m_hs.m_count);
	context->DSGetShader(&m_ds.m_shader, m_ds.m_instances, &m_ds.m_count);
	context->GSGetShader(&m_gs.m_shader, m_gs.m_instances, &m_gs.m_count);
	context->PSGetShader(&m_ps.m_shader, m_ps.m_instances, &m_ps.m_count);

	// a plain get and set would lose the range the host bound
	if (ranged)
		ranged->VSGetConstantBuffers1(0, 1, &m_constants, &m_first_constant, &m_constant_count);
	else
		context->VSGetConstantBuffers(0, 1, &m_constants);
	context->PSGetSamplers(0, 2, m_samplers);
	context->GetPredication(&m_predicate, &m_predicate_value);

	for (auto& count : m_resource_counts)
		count = 0;
	m_compute_uav_count = 0;
	m_multiple_targets = multiple_targets;
	m_scanned = multiple_targets || std::find(std::begin(m_targets), std::end(m_targets), target) == std::end(m_targets);
	if (!m_scanned) {
		context->PSGetShaderResources(0, 1, m_resources[ps]);
		m_resource_counts[ps] = 1;
		return;
	}

	// the target cannot be bound together with another view of its texture
	context->VSGetShaderResources(0, resource_slots, m_resources[vs]);
	context->HSGetShaderResources(0, resource_slots, m_resources[hs]);
	context->DSGetShaderResources(0, resource_slots, m_resources[ds]);
	context->GSGetShaderResources(0, resource_slots, m_resources[gs]);
	context->PSGetShaderResources(0, resource_slots, m_resources[ps]);
	context->CSGetShaderResources(0, resource_slots, m_resources[cs]);
	for (size_t i = 0; i < stage_count; ++i)
		m_resource_counts[i] = count_bound(m_resources[i], resource_slots);
	m_resource_counts[ps] = (std::max)(m_resource_counts[ps], 1u); // slot 0 gets replaced, also if it was empty
	context->CSGetUnorderedAccessViews(0, uav_slots, m_compute_uavs);
	m_compute_uav_count = count_bound(m_compute_uavs, uav_slots);
}

void c_dx11_saved_state::unbind_views(ID3D11DeviceContext* context) const noexcept {
	if (!m_scanned)
		return;

	static constexpr ID3D11ShaderResourceView* no_resources[resource_slots]{};
	static constexpr ID3D11UnorderedAccessView* no_uavs[max_uav_slots]{};
	if (const UINT count = m_resource_counts[vs])
		context->VSSetShaderResources(0, count, no_resources);
	if (const UINT count = m_resource_counts[hs])
		context->HSSetShaderResources(0, count, no_resources);
	if (const UINT count = m_resource_counts[ds])
		context->DSSetShaderResources(0, count, no_resources);
	if (const UINT count = m_resource_counts[gs])
		context->GSSetShaderResources(0, count, no_resources);
	context->PSSetShaderResources(0, m_resource_counts[ps], no_resources);
	if (const UINT count = m_resource_counts[cs])
		context->CSSetShaderResources(0, count, no_resources);
	if (m_compute_uav_count)
		context->CSSetUnorderedAccessViews(0, m_compute_uav_count, no_uavs, nullptr);
}

void c_dx11_saved_state::restore(ID3D11DeviceContext* context, ID3D11DeviceContext1* ranged) noexcept {
	// -1 keeps the hidden counter of an append or consume view
	static constexpr auto keep_counters = [] {
		std::array<UINT, max_uav_slots> counts{};
		counts.fill(UINT_MAX);
		return counts;
	}();

	context->IASetInputLayout(m_input_layout);
	context->IASetPrimitiveTopology(m_topology);
	context->IASetIndexBuffer(m_indices, m_index_format, m_index_offset);
	context->IASetVertexBuffers(0, 2, m_vertices, m_strides, m_offsets);

	context->VSSetShader(m_vs.m_shader, m_vs.m_instances, m_vs.m_count);
	context->HSSetShader(m_hs.m_shader, m_hs.m_instances, m_hs.m_count);
	context->DSSetShader(m_ds.m_shader, m_ds.m_instances, m_ds.m_count);
	context->GSSetShader(m_gs.m_shader, m_gs.m_instances, m_gs.m_count);
	context->PSSetShader(m_ps.m_shader, m_ps.m_instances, m_ps.m_count);
	if (ranged && m_constants)
		ranged->VSSetConstantBuffers1(0, 1, &m_constants, &m_first_constant, &m_constant_count);
	else
		context->VSSetConstantBuffers(0, 1, &m_constants);
	context->PSSetSamplers(0, 2, m_samplers);

	context->RSSetState(m_rasterizer);
	context->RSSetViewports(m_viewport_count, m_viewports);
	context->RSSetScissorRects(m_scissor_count, m_scissors);
	context->OMSetBlendState(m_blend, m_blend_factor, m_sample_mask);
	context->OMSetDepthStencilState(m_depth_stencil, m_stencil_reference);

	if (m_multiple_targets)
		unbind_texture(context);

	// before the views below, d3d11 refuses those that conflict with a bound target
	if (m_output_uav_count) {
		// d3d11 does not tell where the host's uavs started, the first bound one stands for it
		UINT first = 0;
		while (!m_output_uavs[first])
			++first;
		context->OMSetRenderTargetsAndUnorderedAccessViews((std::min)(first, target_slots), m_targets, m_depth,
			first, m_output_uav_count - first, m_output_uavs + first, keep_counters.data());
	} else {
		context->OMSetRenderTargets(target_slots, m_targets, m_depth);
	}

	if (const UINT count = m_resource_counts[vs])
		context->VSSetShaderResources(0, count, m_resources[vs]);
	if (const UINT count = m_resource_counts[hs])
		context->HSSetShaderResources(0, count, m_resources[hs]);
	if (const UINT count = m_resource_counts[ds])
		context->DSSetShaderResources(0, count, m_resources[ds]);
	if (const UINT count = m_resource_counts[gs])
		context->GSSetShaderResources(0, count, m_resources[gs]);
	context->PSSetShaderResources(0, m_resource_counts[ps], m_resources[ps]);
	if (const UINT count = m_resource_counts[cs])
		context->CSSetShaderResources(0, count, m_resources[cs]);
	if (m_compute_uav_count)
		context->CSSetUnorderedAccessViews(0, m_compute_uav_count, m_compute_uavs, keep_counters.data());
	context->SetPredication(m_predicate, m_predicate_value);

	release(m_targets, target_slots);
	release(&m_depth, 1);
	release(m_output_uavs, m_output_uav_count);
	release(&m_blend, 1);
	release(&m_depth_stencil, 1);
	release(&m_rasterizer, 1);
	release(&m_input_layout, 1);
	release(&m_indices, 1);
	release(m_vertices, 2);
	const auto release_stage = [](const auto& stage) {
		release(&stage.m_shader, 1);
		release(stage.m_instances, stage.m_count);
	};
	release_stage(m_vs);
	release_stage(m_hs);
	release_stage(m_ds);
	release_stage(m_gs);
	release_stage(m_ps);
	release(&m_constants, 1);
	release(m_samplers, 2);
	release(&m_predicate, 1);
	for (size_t i = 0; i < stage_count; ++i)
		release(m_resources[i], m_resource_counts[i]);
	release(m_compute_uavs, m_compute_uav_count);
}

s_hosted_result c_dx11_hosted_backend::initialize(const s_hosted_dx11_config& config) {
	if (m_device)
		return { hosted_status::already_initialized };
	if (!config.m_device || !config.m_context)
		return { hosted_status::invalid_argument };
	if (const HRESULT reason = config.m_device->GetDeviceRemovedReason(); FAILED(reason))
		return { hosted_status::device_lost, reason };
	if (config.m_context->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE)
		return { hosted_status::invalid_argument };

	ComPtr<ID3D11Device> owner;
	config.m_context->GetDevice(&owner);
	if (!same_device(owner, config.m_device))
		return { hosted_status::device_mismatch };

	if (config.m_device->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_0)
		return { hosted_status::unsupported_device };

	m_device = config.m_device;
	m_immediate = config.m_context;

	// without driver support the runtime drops ranged calls, and a restore would leave our buffer bound
	D3D11_FEATURE_DATA_D3D11_OPTIONS options{};
	if (SUCCEEDED(m_device->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS, &options, sizeof(options))) &&
		options.ConstantBufferOffsetting && FAILED(m_immediate.As(&m_ranged)))
		m_ranged.Reset();

	create_pipeline();
	const uint8_t white[4] = { 255, 255, 255, 255 };
	const uint8_t transparent[4] = {};
	throw_on_failure(upload_texture(white_texture, 1, 1, white), "create the white texture");
	throw_on_failure(upload_texture(transparent_texture, 1, 1, transparent), "create the transparent texture");
	return { hosted_status::ok };
}

bool c_dx11_hosted_backend::failed(HRESULT hr, const char* what) noexcept {
	if (SUCCEEDED(hr))
		return false;

	char message[240];
	sprintf_s(message, "[flashgui] DX11 hosted: failed to %s, HRESULT: 0x%08X\n", what, static_cast<unsigned>(hr));
	OutputDebugStringA(message);

	if (!lost() && (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET || hr == DXGI_ERROR_DEVICE_HUNG))
		lose(hr);
	return true;
}

bool c_dx11_hosted_backend::supports(DXGI_FORMAT format, UINT samples) noexcept {
	size_t row = 0, column = 0;
	switch (format) {
	case DXGI_FORMAT_R8G8B8A8_UNORM: row = 0; break;
	case DXGI_FORMAT_B8G8R8A8_UNORM: row = 1; break;
	case DXGI_FORMAT_R10G10B10A2_UNORM: row = 2; break;
	default: return false;
	}
	switch (samples) {
	case 1: column = 0; break;
	case 2: column = 1; break;
	case 4: column = 2; break;
	case 8: column = 3; break;
	default: return false;
	}

	auto& known = m_support[row][column];
	if (known == support::unknown) {
		const UINT needed = D3D11_FORMAT_SUPPORT_RENDER_TARGET | D3D11_FORMAT_SUPPORT_BLENDABLE |
			(samples > 1 ? D3D11_FORMAT_SUPPORT_MULTISAMPLE_RENDERTARGET : 0);
		UINT flags = 0, qualities = 0;
		const bool ok = SUCCEEDED(m_device->CheckFormatSupport(format, &flags)) && (flags & needed) == needed &&
			(samples == 1 || (SUCCEEDED(m_device->CheckMultisampleQualityLevels(format, samples, &qualities)) && qualities));
		known = ok ? support::yes : support::no;
	}
	return known == support::yes;
}

s_hosted_result c_dx11_hosted_backend::arm(const s_hosted_dx11_frame& frame) noexcept {
	constexpr uint32_t max_size = D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION;
	if (!frame.m_target || frame.m_width > max_size || frame.m_height > max_size)
		return { hosted_status::invalid_argument };

	ComPtr<ID3D11Device> owner;
	frame.m_target->GetDevice(&owner);
	if (!same_device(owner, m_device))
		return { hosted_status::device_mismatch };

	D3D11_RENDER_TARGET_VIEW_DESC view{};
	frame.m_target->GetDesc(&view);
	UINT mip = 0, slices = 1;
	switch (view.ViewDimension) {
	case D3D11_RTV_DIMENSION_TEXTURE2D:
		mip = view.Texture2D.MipSlice;
		break;
	case D3D11_RTV_DIMENSION_TEXTURE2DARRAY:
		mip = view.Texture2DArray.MipSlice;
		slices = view.Texture2DArray.ArraySize;
		break;
	case D3D11_RTV_DIMENSION_TEXTURE2DMS:
		break;
	case D3D11_RTV_DIMENSION_TEXTURE2DMSARRAY:
		slices = view.Texture2DMSArray.ArraySize;
		break;
	default:
		return { hosted_status::invalid_argument };
	}

	ComPtr<ID3D11Resource> resource;
	ComPtr<ID3D11Texture2D> texture;
	frame.m_target->GetResource(&resource);
	if (slices != 1 || FAILED(resource.As(&texture)))
		return { hosted_status::invalid_argument };

	D3D11_TEXTURE2D_DESC desc{};
	texture->GetDesc(&desc);
	if (frame.m_width > (std::max)(desc.Width >> mip, 1u) || frame.m_height > (std::max)(desc.Height >> mip, 1u))
		return { hosted_status::invalid_argument };
	if (desc.SampleDesc.Quality != 0 || !supports(view.Format, desc.SampleDesc.Count))
		return { hosted_status::unsupported_format };

	m_target = frame.m_target;
	m_target_width = frame.m_width;
	m_target_height = frame.m_height;
	m_armed = true;
	return { hosted_status::ok };
}

void c_dx11_hosted_backend::begin_frame() {
	auto* target = m_target;
	const bool armed = std::exchange(m_armed, false);
	abandon_frame();
	const auto attempt = m_frame_result.m_attempt + 1;
	m_frame_result = {};
	m_frame_result.m_attempt = attempt;
	if (!armed) {
		set_size(0, 0);
		return;
	}

	m_target = target; // abandon_frame dropped it
	set_size(m_target_width, m_target_height);
	m_recording = true;
	m_frame_result.m_recording = frame_recording::recording;
	m_result = { hosted_status::ok };
}

void c_dx11_hosted_backend::fail_frame(HRESULT hr) noexcept {
	const bool removed = is_device_lost();
	m_result.m_status = removed ? hosted_status::device_lost : hosted_status::failed;
	m_result.m_error = removed ? device_error() : hr;
	abandon_frame();
	m_frame_result.m_finish_error = m_result.m_error;
}

// the only part of a frame that can fail, and it leaves the host's state alone
bool c_dx11_hosted_backend::upload(s_pass_buffers& pass, const s_draw_list& list, UINT width, UINT height,
	uint64_t frame_count, s_frame_stats* stats) noexcept {
	if (list.instances.empty())
		return true;

	const size_t bytes = list.upload_bytes();
	const HRESULT grown = pass.reserve_instances(m_device.Get(), bytes, stats);
	if (failed(grown, "grow the instance buffer")) {
		m_result.m_dropped_instances = frame_count;
		fail_frame(grown);
		return false;
	}

	HRESULT hr = pass.upload_projection(m_immediate.Get(), width, height);
	if (failed(hr, "upload the projection")) {
		fail_frame(hr);
		return false;
	}
	hr = pass.upload_buffer(m_immediate.Get(), list);
	if (failed(hr, "upload the instances")) {
		fail_frame(hr);
		return false;
	}
	if (stats)
		stats->m_upload_bytes += bytes;
	return true;
}

void c_dx11_hosted_backend::submit(const s_draw_list& list) {
	submit_passes(list, nullptr, 0);
}

void c_dx11_hosted_backend::submit_target(texture_handle target, const s_draw_list& producer, const s_draw_list& root) {
	submit_passes(root, &producer, target);
}

void c_dx11_hosted_backend::submit_passes(const s_draw_list& root, const s_draw_list* producer, texture_handle target) {
	const uint64_t count = uint64_t(root.instances.size()) + (producer ? producer->instances.size() : 0);
	auto stats = frame_stats();
	if (stats)
		stats->m_dropped_instances += count;
	if (!m_recording)
		return;
	if (lost()) {
		fail_frame(device_error());
		return;
	}
	if (producer) {
		const auto valid = [this](const s_draw_list& draws, texture_handle allowed) {
			for (const auto& draw : draws.cmds) {
				if (!draw.instance_count)
					continue;
				if (draw.texture >= m_managed.size() || (m_managed[draw.texture].m_view && draw.texture != allowed) ||
					draw.first_instance >= draws.instances.size() || draw.instance_count > draws.instances.size() - draw.first_instance ||
					!draws.valid_indices(draw))
					return false;
			}
			return true;
		};
		if (target >= m_managed.size() || !m_managed[target].m_view || !m_textures[target] || !valid(*producer, 0) || !valid(root, target))
			return fail_frame(E_INVALIDARG);

		const auto& surface = m_managed[target];
		ComPtr<ID3D11Resource> output, input;
		m_target->GetResource(&output);
		surface.m_view->GetResource(&input);
		if (output == input)
			return fail_frame(E_INVALIDARG);
		if (!upload(m_producer, *producer, surface.m_width, surface.m_height, count, stats))
			return;
	} else if (!count) {
		return;
	}
	if (!upload(m_root, root, m_target_width, m_target_height, count, stats))
		return;

	struct s_restore {
		c_dx11_hosted_backend& m_owner;
		s_frame_stats* m_stats;
		uint64_t m_count, m_drawn_before;
		~s_restore() {
			m_owner.m_saved.restore(m_owner.m_immediate.Get(), m_owner.m_ranged.Get());
			if (m_stats)
				m_stats->m_dropped_instances -= (std::min)(m_count, m_stats->m_drawn_instances - m_drawn_before);
		}
	};
	// the host may have swapped its context state since the last frame: other slot counts, and getters that write nothing
	const UINT uav_slots = m_device->GetFeatureLevel() >= D3D_FEATURE_LEVEL_11_1 ? D3D11_1_UAV_SLOT_COUNT : D3D11_PS_CS_UAV_REGISTER_COUNT;
	m_saved = {};
	m_saved.capture(m_immediate.Get(), m_ranged.Get(), m_target, uav_slots, producer != nullptr);
	const s_restore restore{ *this, stats, count, stats ? stats->m_drawn_instances : 0 };

	m_immediate->HSSetShader(nullptr, nullptr, 0);
	m_immediate->DSSetShader(nullptr, nullptr, 0);
	m_immediate->GSSetShader(nullptr, nullptr, 0);
	m_immediate->SetPredication(nullptr, FALSE);
	m_saved.unbind_views(m_immediate.Get());
	if (producer) {
		const auto& surface = m_managed[target];
		constexpr float transparent[4]{};
		m_immediate->ClearRenderTargetView(surface.m_view.Get(), transparent);
		if (!producer->instances.empty()) {
			bind(m_immediate.Get(), surface.m_view.Get(), surface.m_width, surface.m_height, stats, m_producer);
			replay(m_immediate.Get(), *producer, surface.m_width, surface.m_height, stats, m_producer);
			unbind_texture(m_immediate.Get());
		}
	}
	if (!root.instances.empty()) {
		// bind replaces the producer RTV before replay can sample it
		bind(m_immediate.Get(), m_target, m_target_width, m_target_height, stats);
		replay(m_immediate.Get(), root, m_target_width, m_target_height, stats);
	}
}

void c_dx11_hosted_backend::end_frame() {
	if (!m_recording)
		return;
	if (lost()) { // while the frame was drawn, the host's state is back already
		fail_frame(device_error());
		return;
	}

	m_recording = false;
	m_target = nullptr;
	m_frame_result.m_recording = frame_recording::closed;
	m_frame_result.m_issued = true;
	m_frame_result.m_present = frame_present::external;
	if (auto stats = frame_stats()) {
		stats->m_submitted = true;
		++stats->m_gpu_missing; // the host may have a disjoint query open
	}
}

void c_dx11_hosted_backend::abandon_frame() {
	if (!m_recording)
		return;

	m_recording = false;
	m_target = nullptr;
	m_frame_result.m_recording = frame_recording::discarded;
}

texture_handle c_dx11_hosted_backend::create_texture(uint32_t width, uint32_t height, const uint8_t* rgba_pixels) {
	if (!m_device || is_device_lost() || !rgba_pixels || width == 0 || height == 0 ||
		width > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION || height > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION)
		return 0;

	for (texture_handle slot = first_texture_slot; slot < m_textures.size(); ++slot) {
		if (!m_textures[slot])
			return failed(upload_texture(slot, width, height, rgba_pixels), "create a texture") ? 0 : slot;
	}
	return 0;
}

texture_handle c_dx11_hosted_backend::create_target(uint32_t width, uint32_t height) {
	constexpr UINT max_size = D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION;
	if (!m_device || m_armed || m_recording || !width || !height || width > max_size || height > max_size || lost())
		return 0;

	texture_handle slot = first_texture_slot;
	while (slot < m_textures.size() && m_textures[slot])
		++slot;
	if (slot == m_textures.size())
		return 0;

	D3D11_TEXTURE2D_DESC desc{};
	desc.Width = width;
	desc.Height = height;
	desc.MipLevels = 1;
	desc.ArraySize = 1;
	desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	desc.SampleDesc.Count = 1;
	desc.Usage = D3D11_USAGE_DEFAULT;
	desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
	ComPtr<ID3D11Texture2D> texture;
	ComPtr<ID3D11RenderTargetView> view;
	ComPtr<ID3D11ShaderResourceView> resource;
	if (failed(m_device->CreateTexture2D(&desc, nullptr, &texture), "create a target texture") ||
		failed(m_device->CreateRenderTargetView(texture.Get(), nullptr, &view), "create a target view") ||
		failed(m_device->CreateShaderResourceView(texture.Get(), nullptr, &resource), "create a target shader resource view"))
		return 0;
	if (!m_producer.m_projection && failed(m_producer.create_projection(m_device.Get()), "create the target projection buffer"))
		return 0;
	if (lost())
		return 0;

	m_managed[slot] = { std::move(view), width, height };
	m_textures[slot] = std::move(resource);
	return slot;
}

void c_dx11_hosted_backend::destroy_texture(texture_handle texture) {
	if (texture < first_texture_slot || texture >= m_textures.size() || !m_textures[texture])
		return;

	m_managed[texture] = {};
	m_textures[texture].Reset();
	++m_freed_textures;
}

void c_dx11_hosted_backend::shutdown() {
	abandon_frame();
	set_size(0, 0);
	for (auto& target : m_managed)
		target = {};
	m_producer.reset();
	release_pipeline();
	m_ranged.Reset();
	m_immediate.Reset();
	m_device.Reset();
}
