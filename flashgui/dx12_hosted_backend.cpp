#include "pch.h"
#include "dx12_hosted_backend.h"
#include "dx12_pipeline.h"
#include "dx12_root_sig_builder.h"
#include "resources.h"

using namespace fgui;

static constexpr DXGI_FORMAT target_format = DXGI_FORMAT_R8G8B8A8_UNORM;
static constexpr size_t initial_instance_bytes = 1024 * 1024; // per slot, grows on demand

static bool same_device(const ComPtr<ID3D12Device>& a, const ComPtr<ID3D12Device>& b) noexcept {
	if (a == b)
		return true;

	ComPtr<IUnknown> first, second;
	return a && b && SUCCEEDED(a.As(&first)) && SUCCEEDED(b.As(&second)) && first == second;
}

static void throw_on_failure(HRESULT hr, const char* what) {
	if (FAILED(hr))
		throw s_dx12_failure(hr, std::string("Failed to ") + what);
}

s_hosted_result c_dx12_hosted_backend::initialize(const s_hosted_dx12_config& config) {
	if (m_device)
		return { hosted_status::already_initialized };
	if (!config.m_device || !config.m_frame_count || config.m_frame_count > c_hosted_frames::capacity || config.m_format == DXGI_FORMAT_UNKNOWN)
		return { hosted_status::invalid_argument };
	if (const HRESULT reason = config.m_device->GetDeviceRemovedReason(); FAILED(reason)) {
		// what a dropped context left can hold this device, then the adapter gives the host no new one
		collect_retained(custody_kind::hosted);
		return { hosted_status::device_lost, reason };
	}

	// the call also fails on a runtime that does not know the asked model
	D3D12_FEATURE_DATA_SHADER_MODEL model{ D3D_SHADER_MODEL_6_0 };
	if (FAILED(config.m_device->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &model, sizeof(model))) || model.HighestShaderModel < D3D_SHADER_MODEL_6_0)
		return { hosted_status::unsupported_device };

	m_device = config.m_device;
	m_format = config.m_format;
	m_sample_count = config.m_sample_count;
	const auto pipeline = find_pipeline(m_format, m_sample_count);
	if (!pipeline)
		return { hosted_status::unsupported_format };

	// before anything can be recorded, so that the handover at shutdown cannot fail
	c_custody_guard custody;
	if (!custody.reserve(custody_kind::hosted))
		return custody.limited() ? s_hosted_result{ hosted_status::limit_reached } : s_hosted_result{ hosted_status::failed, E_FAIL };
	m_limit = m_config.m_memory_limit;

	m_frames.emplace(acquire_owner(), config.m_frame_count);
	m_root_signature = c_root_sig_builder(m_device).build_safe();
	m_shaders.initialize();
	create_pipeline(*pipeline, m_format, m_sample_count);

	const auto quad_desc = CD3DX12_RESOURCE_DESC::Buffer(sizeof(quad_vertices) + sizeof(quad_indices));
	require_room(resource_size(quad_desc));
	throw_on_failure(create_resource(D3D12_HEAP_TYPE_UPLOAD, quad_desc, D3D12_RESOURCE_STATE_GENERIC_READ, m_quad), "create the quad buffer");
	uint8_t* quad = nullptr;
	const D3D12_RANGE no_reads{};
	throw_on_failure(m_quad->Map(0, &no_reads, reinterpret_cast<void**>(&quad)), "map the quad buffer");
	memcpy(quad, quad_vertices, sizeof(quad_vertices));
	memcpy(quad + sizeof(quad_vertices), quad_indices, sizeof(quad_indices));
	m_quad->Unmap(0, nullptr);

	D3D12_DESCRIPTOR_HEAP_DESC heap{};
	heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
	heap.NumDescriptors = (1 + config.m_frame_count) * region_size;
	heap.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
	m_descriptor_size = m_device->GetDescriptorHandleIncrementSize(heap.Type);
	const UINT64 descriptor_bytes = UINT64(heap.NumDescriptors) * m_descriptor_size;
	require_room(descriptor_bytes);
	s_byte_charge descriptors(*this, descriptor_bytes);
	throw_on_failure(m_device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&m_descriptors)), "create the texture descriptor heap");
	descriptors.keep();

	// untextured draws bind the first and never sample it
	for (UINT i = 0; i < c_hosted_uploads::first_texture; ++i)
		describe(i, nullptr);

	m_textures.resize(c_hosted_uploads::capacity);
	m_slots.resize(config.m_frame_count);
	for (auto& slot : m_slots) {
		slot.m_copies.resize(c_hosted_uploads::capacity);
		require_room(resource_size(CD3DX12_RESOURCE_DESC::Buffer(initial_instance_bytes)));
		throw_on_failure(create_instances(slot.m_instances, initial_instance_bytes), "create an instance buffer");
	}

	m_custody = custody.release();
	m_custody->activate();
	return { hosted_status::ok };
}

bool c_dx12_hosted_backend::failed(HRESULT hr, const char* what) noexcept {
	if (SUCCEEDED(hr))
		return false;

	char message[240];
	sprintf_s(message, "[flashgui] DX12 hosted: failed to %s, HRESULT: 0x%08X\n", what, static_cast<unsigned>(hr));
	OutputDebugStringA(message);

	if (!lost() && (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET || hr == DXGI_ERROR_DEVICE_HUNG))
		lose(hr);
	return true;
}

ComPtr<ID3D12PipelineState>* c_dx12_hosted_backend::find_pipeline(DXGI_FORMAT format, UINT samples) noexcept {
	size_t row = 0, column = 0;
	switch (format) {
	case DXGI_FORMAT_R8G8B8A8_UNORM: row = 0; break;
	case DXGI_FORMAT_B8G8R8A8_UNORM: row = 1; break;
	case DXGI_FORMAT_R10G10B10A2_UNORM: row = 2; break;
	default: return nullptr;
	}
	switch (samples) {
	case 1: column = 0; break;
	case 2: column = 1; break;
	case 4: column = 2; break;
	case 8: column = 3; break;
	default: return nullptr;
	}

	auto& known = m_support[row][column];
	if (known == support::unknown) {
		const UINT needed = D3D12_FORMAT_SUPPORT1_RENDER_TARGET | D3D12_FORMAT_SUPPORT1_BLENDABLE |
			(samples > 1 ? D3D12_FORMAT_SUPPORT1_MULTISAMPLE_RENDERTARGET : 0);
		D3D12_FEATURE_DATA_FORMAT_SUPPORT usage{ format };
		D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS levels{ format, samples };
		const bool ok = SUCCEEDED(m_device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &usage, sizeof(usage))) && (usage.Support1 & needed) == needed &&
			(samples == 1 || (SUCCEEDED(m_device->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &levels, sizeof(levels))) && levels.NumQualityLevels));
		known = ok ? support::yes : support::no;
	}
	// ComPtr's own operator& would release a pipeline that recorded lists use
	return known == support::yes ? std::addressof(m_pipelines[row][column]) : nullptr;
}

void c_dx12_hosted_backend::create_pipeline(ComPtr<ID3D12PipelineState>& pipeline, DXGI_FORMAT format, UINT samples) {
	if (!pipeline)
		pipeline = create_quad_pipeline(m_device.Get(), m_root_signature.Get(), m_shaders, format, { samples, 0 });
}

void c_dx12_hosted_backend::require_room(UINT64 bytes) {
	if (!admit(bytes))
		throw s_dx12_refusal("A memory limit refused what the setup needs");
}

UINT64 c_dx12_hosted_backend::resource_size(const D3D12_RESOURCE_DESC& desc) const noexcept {
	// UINT64_MAX for a description that cannot be created either
	const UINT64 size = m_device->GetResourceAllocationInfo(0, 1, &desc).SizeInBytes;
	return size == UINT64_MAX ? 0 : size;
}

HRESULT c_dx12_hosted_backend::create_resource(D3D12_HEAP_TYPE type, const D3D12_RESOURCE_DESC& desc, D3D12_RESOURCE_STATES state,
	ComPtr<ID3D12Resource>& resource) noexcept {
	const CD3DX12_HEAP_PROPERTIES heap(type);
	s_byte_charge bytes(*this, resource_size(desc));
	const HRESULT hr = m_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr, IID_PPV_ARGS(&resource));
	if (SUCCEEDED(hr))
		bytes.keep();
	return hr;
}

void c_dx12_hosted_backend::release_resource(ComPtr<ID3D12Resource>& resource) noexcept {
	if (!resource)
		return;

	credit(resource_size(resource->GetDesc()));
	resource.Reset();
}

// only for a slot that no list refers to, the old heap goes at once
HRESULT c_dx12_hosted_backend::create_instances(s_instance_heap& heap, size_t size) noexcept {
	const UINT64 replaced = heap.upload_heap ? resource_size(heap.upload_heap->GetDesc()) : 0;
	s_byte_charge bytes(*this, resource_size(CD3DX12_RESOURCE_DESC::Buffer(size)));
	const HRESULT hr = heap.create_upload_heap(m_device.Get(), size);
	if (SUCCEEDED(hr)) {
		bytes.keep();
		credit(replaced);
	}
	return hr;
}

void c_dx12_hosted_backend::describe(UINT index, ID3D12Resource* resource) noexcept {
	D3D12_SHADER_RESOURCE_VIEW_DESC desc{};
	desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	desc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
	desc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
	desc.Texture2D.MipLevels = 1;
	m_device->CreateShaderResourceView(resource, &desc,
		CD3DX12_CPU_DESCRIPTOR_HANDLE(m_descriptors->GetCPUDescriptorHandleForHeapStart(), static_cast<INT>(index), m_descriptor_size));
}

hosted_status c_dx12_hosted_backend::check_list(ID3D12GraphicsCommandList* list) const noexcept {
	if (!list || list->GetType() != D3D12_COMMAND_LIST_TYPE_DIRECT)
		return hosted_status::invalid_argument;

	ComPtr<ID3D12Device> owner;
	return SUCCEEDED(list->GetDevice(IID_PPV_ARGS(&owner))) && same_device(owner, m_device) ? hosted_status::ok : hosted_status::device_mismatch;
}

void c_dx12_hosted_backend::log_unreported() noexcept {
	if (std::exchange(m_unreported_logged, true))
		return;
	OutputDebugStringA("[flashgui] DX12 hosted: frames wait for report_submitted, report_completed or report_discarded (logged once)\n");
}

s_hosted_result c_dx12_hosted_backend::arm(const s_hosted_dx12_frame& frame) {
	constexpr uint32_t max_size = D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION;
	const bool native = frame.m_pass == hosted_pass::native;
	if (frame.m_width > max_size || frame.m_height > max_size || (!native && (frame.m_pass != hosted_pass::none || !frame.m_target.ptr)))
		return { hosted_status::invalid_argument };
	if (const auto checked = check_list(frame.m_list); checked != hosted_status::ok)
		return { checked };

	const DXGI_FORMAT format = frame.m_format == DXGI_FORMAT_UNKNOWN ? m_format : frame.m_format;
	const UINT samples = frame.m_sample_count ? frame.m_sample_count : m_sample_count;
	const auto pipeline = find_pipeline(format, samples);
	if (!pipeline)
		return { hosted_status::unsupported_format };

	const auto status = m_frames->begin(m_slot, m_ticket);
	if (status == hosted_status::unreported)
		log_unreported();
	if (status != hosted_status::ok)
		return { status, status == hosted_status::failed ? HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW) : S_OK };

	m_armed = true;
	create_pipeline(*pipeline, format, samples);
	m_root = { pipeline->Get(), frame.m_target, frame.m_width, frame.m_height };
	m_list = frame.m_list;
	m_native_pass = native;
	return { hosted_status::ok };
}

void c_dx12_hosted_backend::disarm() noexcept {
	if (std::exchange(m_armed, false))
		m_frames->cancel(m_slot);
	m_list = nullptr;
}

void c_dx12_hosted_backend::begin_frame() {
	const bool armed = std::exchange(m_armed, false);
	abandon_frame();
	const auto attempt = m_frame_result.m_attempt + 1;
	m_frame_result = {};
	m_frame_result.m_attempt = attempt;
	if (!armed) {
		set_size(0, 0);
		return;
	}

	set_size(m_root.m_width, m_root.m_height);
	m_slots[m_slot].m_instances.upload_cursor = 0;
	m_produced = 0;
	m_recording = true;
	m_frame_result.m_recording = frame_recording::recording;
	m_frame_result.m_slot = m_slot;
	m_result = { hosted_status::ok };
	m_result.m_ticket = m_ticket;
}

// its report is owed from here on, whatever it recorded
void c_dx12_hosted_backend::close_frame() noexcept {
	m_recording = false;
	m_list = nullptr;
	m_frames->end(m_slot, m_listed & (1u << m_slot));
}

void c_dx12_hosted_backend::abandon_frame() {
	if (!m_recording)
		return;

	close_frame();
	m_frame_result.m_recording = frame_recording::discarded;
}

void c_dx12_hosted_backend::fail_frame(HRESULT hr) noexcept {
	const bool removed = is_device_lost();
	m_result.m_status = removed ? hosted_status::device_lost : hosted_status::failed;
	m_result.m_error = removed ? device_error() : hr;
	abandon_frame();
	m_frame_result.m_finish_error = m_result.m_error;
}

HRESULT c_dx12_hosted_backend::reserve_instances(size_t bytes, s_frame_stats* stats) noexcept {
	auto& heap = m_slots[m_slot].m_instances;
	if (bytes <= heap.upload_size)
		return S_OK;

	const size_t size = heap.grown_size(bytes);
	const UINT64 charge_bytes = resource_size(CD3DX12_RESOURCE_DESC::Buffer(size));
	if (size < bytes || !charge_bytes || !admit(charge_bytes))
		return E_OUTOFMEMORY;
	const HRESULT hr = create_instances(heap, size);
	if (!failed(hr, "grow the instance buffer") && stats)
		++stats->m_buffer_growths;
	return hr;
}

// everything here can fail, nothing is recorded yet
HRESULT c_dx12_hosted_backend::prepare_copies(const s_draw_list& draws, s_copies& copies, const s_draw_list* producer) noexcept {
	if (!m_uploads.pending_count())
		return S_OK;

	std::bitset<c_hosted_uploads::capacity> drawn;
	const auto include = [&](const s_draw_list& list) {
		for (const auto& draw : list.cmds) {
			if (draw.instance_count && draw.texture < drawn.size())
				drawn.set(draw.texture);
		}
	};
	include(draws);
	if (producer)
		include(*producer);

	auto& slot = m_slots[m_slot];
	const auto prepare = [&](UINT i) -> HRESULT {
		auto& texture = m_textures[i];
		auto& copy = slot.m_copies[i];
		if (!texture.m_resource && !copy) {
			const auto& size = texture.m_layout.Footprint;
			const auto desc = CD3DX12_RESOURCE_DESC::Tex2D(size.Format, size.Width, size.Height, 1, 1);
			const UINT64 bytes = resource_size(desc);
			HRESULT hr = E_OUTOFMEMORY;
			if (bytes && admit(bytes)) {
				hr = create_resource(D3D12_HEAP_TYPE_DEFAULT, desc, D3D12_RESOURCE_STATE_COPY_DEST, copy);
				failed(hr, "create a texture copy");
			}
			if (FAILED(hr))
				return hr;
		}

		describe((m_slot + 1) * region_size + i, texture.m_resource ? texture.m_resource.Get() : copy.Get());
		copies.m_textures[copies.m_count++] = static_cast<texture_handle>(i);
		return S_OK;
	};

	// a discarded upload can need another destination. reserve both passes' inputs before unrelated retries
	if (producer) {
		for (UINT i = c_hosted_uploads::first_texture; i < c_hosted_uploads::capacity; ++i) {
			if (!drawn[i] || !m_uploads.needs_copy(i, m_slot, true))
				continue;
			if (const HRESULT hr = prepare(i); FAILED(hr))
				return hr;
		}
	}

	for (UINT i = c_hosted_uploads::first_texture; i < c_hosted_uploads::capacity; ++i) {
		if ((producer && drawn[i]) || !m_uploads.needs_copy(i, m_slot, drawn[i]))
			continue;
		if (const HRESULT hr = prepare(i); FAILED(hr) && producer && is_device_lost())
			return hr;
	}
	return S_OK;
}

void c_dx12_hosted_backend::cancel_copies(const s_copies& copies) noexcept {
	// the original destinations stay on their textures until recording. only extra copies need undoing
	for (UINT i = 0; i < copies.m_count; ++i)
		release_resource(m_slots[m_slot].m_copies[copies.m_textures[i]]);
}

void c_dx12_hosted_backend::record_copies(ID3D12GraphicsCommandList* list, const s_copies& copies) noexcept {
	if (!copies.m_count)
		return;

	D3D12_RESOURCE_BARRIER barriers[texture_capacity];
	for (UINT i = 0; i < copies.m_count; ++i) {
		const auto handle = copies.m_textures[i];
		auto& destination = m_slots[m_slot].m_copies[handle];
		if (m_textures[handle].m_resource)
			destination = std::move(m_textures[handle].m_resource);
		const auto copy = destination.Get();
		const CD3DX12_TEXTURE_COPY_LOCATION to(copy, 0), from(m_textures[handle].m_staging.Get(), m_textures[handle].m_layout);
		list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
		barriers[i] = CD3DX12_RESOURCE_BARRIER::Transition(copy, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
		m_uploads.copied(handle, m_slot);
	}
	list->ResourceBarrier(copies.m_count, barriers);
	m_listed |= 1u << m_slot;
	m_result.m_uploads += copies.m_count;
}

s_hosted_result c_dx12_hosted_backend::record_uploads(ID3D12GraphicsCommandList* list, const s_draw_list& root, const s_draw_list* producer) noexcept {
	if (!m_result)
		return m_result;

	auto result = m_result;
	bool removed = lost();
	if (!removed) {
		result.m_status = check_list(list);
		if (!result)
			return result;

		s_copies copies;
		const HRESULT hr = prepare_copies(root, copies, producer);
		removed = producer ? lost() : is_device_lost();
		if (!removed && SUCCEEDED(hr)) {
			record_copies(list, copies);
			return m_result;
		}
		cancel_copies(copies);
		result.m_error = hr;
	}

	result.m_status = removed ? hosted_status::device_lost : hosted_status::failed;
	if (removed)
		result.m_error = device_error();
	if (producer) {
		// keep the frame open for cleanup and the ticket responsible for any earlier uploads
		m_result = result;
		m_frame_result.m_finish_error = result.m_error;
	}
	return result;
}

void c_dx12_hosted_backend::record_draws(const s_pass& pass, const s_dx12_draw_upload& upload, s_frame_stats* stats) noexcept {
	m_listed |= 1u << m_slot;

	// nothing of the last frame counts, the host has used the list since and may have changed its state
	if (!m_native_pass)
		m_list->OMSetRenderTargets(1, &pass.m_target, FALSE, nullptr);
	if (!upload.m_count)
		return;

	ID3D12DescriptorHeap* heaps[] = { m_descriptors.Get() };
	m_list->SetDescriptorHeaps(1, heaps);
	m_list->SetGraphicsRootSignature(m_root_signature.Get());
	m_list->SetPipelineState(pass.m_pipeline);
	if (stats)
		++stats->m_pipeline_binds;

	// top-left origin, y grows downwards
	DirectX::XMFLOAT4X4 projection;
	DirectX::XMStoreFloat4x4(&projection, DirectX::XMMatrixOrthographicOffCenterLH(0.0f, static_cast<float>(pass.m_width), static_cast<float>(pass.m_height), 0.0f, 0.0f, 1.0f));
	m_list->SetGraphicsRoot32BitConstants(0, 16, &projection, 0);
	const D3D12_VIEWPORT viewport{ 0.0f, 0.0f, static_cast<float>(pass.m_width), static_cast<float>(pass.m_height), 0.0f, 1.0f };
	m_list->RSSetViewports(1, &viewport);

	const auto quad = m_quad->GetGPUVirtualAddress();
	const s_quad_geometry geometry{
		{ quad, sizeof(quad_vertices), sizeof(quad_vertices[0]) },
		{ quad + sizeof(quad_vertices), sizeof(quad_indices), DXGI_FORMAT_R16_UINT }, m_descriptors.Get(), m_descriptor_size
	};
	const auto pick_texture = [this](texture_handle texture) -> UINT {
		if (!texture)
			return 0;

		switch (m_uploads.draw(texture, m_slot)) {
		case c_hosted_uploads::source::resident:
			return m_textures[texture].m_rtv && texture != m_produced ? transparent_texture : texture;
		case c_hosted_uploads::source::own_copy:
			return (m_slot + 1) * region_size + texture;
		case c_hosted_uploads::source::missing:
			++m_result.m_missing_draws;
			break;
		default:
			break;
		}
		return transparent_texture;
	};
	replay_draw_list(m_list, geometry, upload, pick_texture, stats);
}

void c_dx12_hosted_backend::submit(const s_draw_list& list) {
	const size_t count = list.instances.size();
	auto stats = frame_stats();
	if (stats)
		stats->m_dropped_instances += count;
	if (!m_recording)
		return;
	if (lost()) {
		fail_frame(device_error());
		return;
	}

	// what can fail comes first, so that a failure leaves nothing half recorded
	s_dx12_draw_upload upload(list);
	if (FAILED(reserve_instances(upload.m_bytes, stats)))
		upload.truncate(m_slots[m_slot].m_instances.upload_size);
	m_result.m_dropped_instances = count - upload.m_count;
	s_copies copies;
	if (!m_native_pass)
		prepare_copies(list, copies);
	if (is_device_lost()) {
		fail_frame(device_error());
		return;
	}

	const bool ready = upload.push(m_slots[m_slot].m_instances, stats);
	record_copies(m_list, copies);
	if (!ready) {
		m_result.m_dropped_instances = count;
		return;
	}

	const auto drawn_before = stats ? stats->m_drawn_instances : 0;
	record_draws(m_root, upload, stats);
	if (stats)
		stats->m_dropped_instances -= (std::min)(uint64_t(count), stats->m_drawn_instances - drawn_before);
}

void c_dx12_hosted_backend::submit_target(texture_handle target, const s_draw_list& producer, const s_draw_list& root) {
	const uint64_t count = producer.instances.size() + uint64_t(root.instances.size());
	auto stats = frame_stats();
	if (stats)
		stats->m_dropped_instances += count;
	if (!m_recording)
		return;
	if (!m_result) // direct renderer end after an explicit upload failure
		return abandon_frame();
	if (lost())
		return fail_frame(device_error());

	const auto valid = [this](const s_draw_list& draws, texture_handle allowed) {
		for (const auto& draw : draws.cmds) {
			if (!draw.instance_count)
				continue;
			if (draw.texture >= m_textures.size() || (m_textures[draw.texture].m_rtv && draw.texture != allowed) ||
				draw.first_instance >= draws.instances.size() || draw.instance_count > draws.instances.size() - draw.first_instance ||
				!draws.valid_indices(draw))
				return false;
		}
		return true;
	};
	if (!accepts_target() || target >= m_textures.size() || !m_textures[target].m_rtv || !valid(producer, 0) || !valid(root, target))
		return fail_frame(E_INVALIDARG);
	const auto pipeline = find_pipeline(target_format, 1);
	if (!pipeline || !*pipeline)
		return fail_frame(E_FAIL);
	const auto& texture = m_textures[target];
	const s_pass pass{ pipeline->Get(), texture.m_rtv->GetCPUDescriptorHandleForHeapStart(), texture.m_width, texture.m_height };
	if (pass.m_target.ptr == m_root.m_target.ptr)
		return fail_frame(E_INVALIDARG);

	// both lists share one slot. grow once, before either range has an address in the heap
	auto& heap = m_slots[m_slot].m_instances;
	const size_t first = producer.upload_bytes();
	const size_t second = root.upload_bytes();
	constexpr size_t alignment = s_dx12_draw_upload::alignment;
	if (heap.upload_cursor || first > SIZE_MAX - (alignment - 1) || second == SIZE_MAX)
		return fail_frame(E_INVALIDARG);
	const size_t offset = second ? s_instance_heap::align_up(first, alignment) : first;
	if (second > SIZE_MAX - offset)
		return fail_frame(E_INVALIDARG);
	if (const HRESULT hr = reserve_instances(offset + second, stats); FAILED(hr)) {
		m_result.m_dropped_instances = count;
		return fail_frame(hr);
	}

	s_copies copies;
	const auto cancel = [&](HRESULT hr) {
		cancel_copies(copies);
		fail_frame(hr);
	};
	const HRESULT hr = prepare_copies(root, copies, &producer);
	if (lost() || FAILED(hr))
		return cancel(hr);
	s_dx12_draw_upload before(producer), after(root);
	if ((first && !before.push(heap, stats)) || (second && !after.push(heap, stats)))
		return cancel(E_FAIL);

	// every list starts and ends in the same state, even if another ticket executes first or is discarded
	if (m_uploads.draw(target, m_slot) != c_hosted_uploads::source::resident)
		return cancel(E_INVALIDARG);
	const auto drawn_before = stats ? stats->m_drawn_instances : 0;
	m_listed |= 1u << m_slot;
	record_copies(m_list, copies);
	const auto write = CD3DX12_RESOURCE_BARRIER::Transition(texture.m_resource.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
	const auto sample = CD3DX12_RESOURCE_BARRIER::Transition(texture.m_resource.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
	const float clear[4]{};
	m_list->ResourceBarrier(1, &write);
	m_list->ClearRenderTargetView(pass.m_target, clear, 0, nullptr);
	if (before.m_count)
		record_draws(pass, before, stats);
	m_list->ResourceBarrier(1, &sample);
	m_produced = target;
	if (before.m_count || after.m_count)
		record_draws(m_root, after, stats);
	if (stats)
		stats->m_dropped_instances -= (std::min)(count, stats->m_drawn_instances - drawn_before);
}

void c_dx12_hosted_backend::end_frame() {
	if (!m_recording)
		return;
	if (lost()) { // while the frame was recorded
		fail_frame(device_error());
		return;
	}

	close_frame();
	m_frame_result.m_recording = frame_recording::closed;
	m_frame_result.m_present = frame_present::external;
	if (auto stats = frame_stats()) {
		stats->m_submitted = true;
		++stats->m_gpu_missing; // the host's queue and its timing are not ours
	}
}

uint32_t c_dx12_hosted_backend::free_texture() noexcept {
	if (const auto slot = m_uploads.find_free())
		return slot;

	// an unloaded texture may only wait for a fence that has passed by now
	collect();
	return m_uploads.find_free();
}

texture_handle c_dx12_hosted_backend::create_target(uint32_t width, uint32_t height) {
	constexpr UINT max_size = D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION;
	if (!m_custody || m_armed || m_recording || !width || !height || width > max_size || height > max_size || lost())
		return 0;

	const auto slot = free_texture();
	if (!slot)
		return 0;
	const auto pipeline = find_pipeline(target_format, 1);
	if (!pipeline)
		return 0;

	auto desc = CD3DX12_RESOURCE_DESC::Tex2D(target_format, width, height, 1, 1);
	desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
	const UINT64 bytes = resource_size(desc);
	D3D12_DESCRIPTOR_HEAP_DESC rtv{};
	rtv.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
	rtv.NumDescriptors = 1;
	if (!m_rtv_size)
		m_rtv_size = m_device->GetDescriptorHandleIncrementSize(rtv.Type);
	if (!m_rtv_size || !bytes || bytes > UINT64_MAX - m_rtv_size || !admit(bytes + m_rtv_size))
		return 0;

	// the resident srv was charged at setup. keep the texture and cpu view together until the last writer or reader retires
	s_byte_charge charge_bytes(*this, bytes + m_rtv_size);
	s_texture texture;
	texture.m_width = width;
	texture.m_height = height;
	texture.m_target_bytes = bytes;
	const CD3DX12_HEAP_PROPERTIES heap(D3D12_HEAP_TYPE_DEFAULT);
	D3D12_CLEAR_VALUE clear{};
	clear.Format = target_format;
	if (failed(m_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE,
		&clear, IID_PPV_ARGS(&texture.m_resource)), "create a managed target") ||
		failed(m_device->CreateDescriptorHeap(&rtv, IID_PPV_ARGS(&texture.m_rtv)), "create a managed target view heap"))
		return 0;

	try {
		create_pipeline(*pipeline, target_format, 1);
	} catch (const s_dx12_failure& error) {
		failed(error.m_error, "create the managed target pipeline");
		return 0;
	} catch (const std::exception&) {
		return 0;
	}
	m_device->CreateRenderTargetView(texture.m_resource.Get(), nullptr, texture.m_rtv->GetCPUDescriptorHandleForHeapStart());
	describe(slot, texture.m_resource.Get());
	if (lost())
		return 0;

	m_textures[slot] = std::move(texture);
	m_uploads.load_resident(slot);
	m_rtv_bytes += m_rtv_size;
	charge_bytes.keep();
	return static_cast<texture_handle>(slot);
}

texture_handle c_dx12_hosted_backend::create_texture(uint32_t width, uint32_t height, const uint8_t* rgba_pixels) {
	const UINT64 rejections = m_rejections;
	const texture_handle texture = add_texture(width, height, rgba_pixels);
	if (!texture && m_rejections == rejections)
		await_free();
	return texture;
}

texture_handle c_dx12_hosted_backend::add_texture(uint32_t width, uint32_t height, const uint8_t* rgba_pixels) {
	if (!m_device || is_device_lost() || !rgba_pixels || width == 0 || height == 0 ||
		width > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION || height > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION)
		return 0;

	const auto slot = free_texture();
	if (!slot)
		return 0;

	const auto desc = CD3DX12_RESOURCE_DESC::Tex2D(DXGI_FORMAT_R8G8B8A8_UNORM, width, height, 1, 1);
	auto& texture = m_textures[slot];
	UINT64 bytes = 0;
	m_device->GetCopyableFootprints(&desc, 0, 1, 0, &texture.m_layout, nullptr, nullptr, &bytes);

	// both together, a refusal creates neither
	const auto staging_desc = CD3DX12_RESOURCE_DESC::Buffer(bytes);
	const UINT64 upload_bytes = resource_size(desc) + resource_size(staging_desc);
	if (!admit(upload_bytes)) {
		await_room(upload_bytes);
		return 0;
	}

	uint8_t* staging = nullptr;
	const D3D12_RANGE no_reads{};
	if (failed(create_resource(D3D12_HEAP_TYPE_DEFAULT, desc, D3D12_RESOURCE_STATE_COPY_DEST, texture.m_resource), "create a texture") ||
		failed(create_resource(D3D12_HEAP_TYPE_UPLOAD, staging_desc, D3D12_RESOURCE_STATE_GENERIC_READ, texture.m_staging), "create a texture upload buffer") ||
		failed(texture.m_staging->Map(0, &no_reads, reinterpret_cast<void**>(&staging)), "map a texture upload buffer")) {
		release_resource(texture.m_staging);
		release_resource(texture.m_resource);
		return 0;
	}

	const size_t row_bytes = size_t(width) * 4;
	for (size_t y = 0; y < height; ++y)
		memcpy(staging + texture.m_layout.Offset + y * texture.m_layout.Footprint.RowPitch, rgba_pixels + y * row_bytes, row_bytes);
	texture.m_staging->Unmap(0, nullptr);
	m_uploads.load(slot);
	return static_cast<texture_handle>(slot);
}

void c_dx12_hosted_backend::release_texture(uint32_t texture, uint32_t slot, const c_hosted_uploads::s_released& released) noexcept {
	if (released.m_copy)
		release_resource(m_slots[slot].m_copies[texture]);
	if (released.m_staging)
		release_resource(m_textures[texture].m_staging);
	if (released.m_texture) {
		auto& entry = m_textures[texture];
		if (entry.m_rtv) {
			credit(entry.m_target_bytes + m_rtv_size);
			m_rtv_bytes -= m_rtv_size;
			entry = {};
		} else {
			release_resource(entry.m_resource);
		}
		m_freed_textures += counts_free();
	}
}

void c_dx12_hosted_backend::destroy_texture(texture_handle texture) {
	if (m_device)
		release_texture(texture, 0, m_uploads.unload(texture));
}

void c_dx12_hosted_backend::resolve(uint32_t slot) noexcept {
	m_slots[slot].m_fence.Reset();
	m_slots[slot].m_value = 0;
	m_listed &= ~(1u << slot);
	m_uploads.resolved(slot, [&](uint32_t texture, const c_hosted_uploads::s_released& released) { release_texture(texture, slot, released); });
}

void c_dx12_hosted_backend::collect() noexcept {
	if (is_device_lost())
		return;

	for (uint32_t i = 0; i < m_slots.size(); ++i) {
		const auto& slot = m_slots[i];
		if (m_frames->get_state(i) == c_hosted_frames::state::submitted && fence_proven(m_device.Get(), slot.m_fence.Get(), slot.m_value)) {
			m_frames->passed(i);
			resolve(i);
		}
	}
}

// a foreign ticket is refused before the device or a fence is asked
hosted_status c_dx12_hosted_backend::check_report(c_hosted_ticket ticket) noexcept {
	if (!m_frames->owns(ticket))
		return hosted_status::invalid_ticket;

	collect();
	if (m_frames->get_state(m_frames->find(ticket)) == c_hosted_frames::state::recording)
		return hosted_status::frame_open;
	return lost() ? hosted_status::device_lost : hosted_status::ok;
}

s_hosted_result c_dx12_hosted_backend::apply(const c_hosted_frames::s_change& change) noexcept {
	for (uint32_t i = 0; i < m_slots.size(); ++i) {
		if (change.m_executed & (1u << i)) {
			m_uploads.executed(i, [&](uint32_t texture) {
				// no list can refer to this entry yet
				m_textures[texture].m_resource = std::move(m_slots[i].m_copies[texture]);
				describe(texture, m_textures[texture].m_resource.Get());
			});
		}
		if (change.m_resolved & (1u << i))
			resolve(i);
	}
	return { change.m_status };
}

s_hosted_result c_dx12_hosted_backend::report_submitted(c_hosted_ticket ticket, ID3D12Fence* fence, UINT64 value) noexcept {
	if (const auto checked = check_report(ticket); checked != hosted_status::ok)
		return { checked, checked == hosted_status::device_lost ? device_error() : S_OK };

	if (fence ? !value || value == UINT64_MAX : value != 0)
		return { hosted_status::invalid_argument };
	ComPtr<ID3D12Device> owner;
	if (fence && (FAILED(fence->GetDevice(IID_PPV_ARGS(&owner))) || !same_device(owner, m_device)))
		return { hosted_status::device_mismatch };

	const auto slot = m_frames->find(ticket);
	const auto change = m_frames->submit(ticket, fence != nullptr);
	if (change.m_status == hosted_status::ok && !change.m_resolved) {
		m_slots[slot].m_fence = fence;
		m_slots[slot].m_value = value;
	}
	return apply(change);
}

s_hosted_result c_dx12_hosted_backend::report_completed(c_hosted_ticket ticket) noexcept {
	if (const auto checked = check_report(ticket); checked != hosted_status::ok)
		return { checked, checked == hosted_status::device_lost ? device_error() : S_OK };
	return apply(m_frames->complete(ticket));
}

s_hosted_result c_dx12_hosted_backend::report_discarded(c_hosted_ticket ticket) noexcept {
	if (const auto checked = check_report(ticket); checked != hosted_status::ok)
		return { checked, checked == hosted_status::device_lost ? device_error() : S_OK };
	return apply(m_frames->discard(ticket));
}

s_hosted_result c_dx12_hosted_backend::report_idle() noexcept {
	collect();
	if (lost())
		return { hosted_status::device_lost, device_error() };
	return apply(m_frames->idle());
}

s_hosted_result c_dx12_hosted_backend::check_shutdown() noexcept {
	collect();
	const auto status = m_frames->shutdown_status();
	if (status == hosted_status::ok)
		return { status };
	if (lost())
		return loss_confirmed(m_device.Get()) ? s_hosted_result{ hosted_status::ok } : s_hosted_result{ hosted_status::device_lost, device_error() };

	if (status == hosted_status::unreported)
		log_unreported();
	return { status };
}

s_hosted_info c_dx12_hosted_backend::info() const noexcept {
	s_hosted_info result;
	result.m_frame_slots = static_cast<uint32_t>(m_slots.size());
	for (uint32_t i = 0; i < m_slots.size(); ++i) {
		const auto state = m_frames->get_state(i);
		result.m_unreported += state == c_hosted_frames::state::recorded;
		result.m_in_flight += state == c_hosted_frames::state::submitted;
		result.m_unknown += state == c_hosted_frames::state::unknown;
	}
	result.m_pending_uploads = m_uploads.pending_count();
	result.m_retiring_textures = m_uploads.retired_count();
	return result;
}

s_context_status c_dx12_hosted_backend::status() const noexcept {
	s_context_status result = c_hosted_backend::status();
	result.m_native_resources = resource_count();
	result.m_bytes = m_bytes;
	result.m_peak_bytes = m_peak_bytes;
	result.m_descriptor_bytes = UINT64(1 + m_slots.size()) * region_size * m_descriptor_size + m_rtv_bytes;
	result.m_memory_limit = m_config.m_memory_limit;
	result.m_rejections = m_rejections;
	result.m_last_rejection = m_last_rejection;
	return result;
}

void c_dx12_hosted_backend::shutdown() {
	abandon_frame();
	set_size(0, 0);
	if (!m_device)
		return;

	// a setup that failed has recorded nothing and still leaves its entry to the guard
	if (!m_custody)
		return release_all();

	collect();
	const bool transfer = m_listed && !loss_confirmed(m_device.Get());
	std::exchange(m_custody, nullptr)->detach_hosted(*this, transfer);
}
