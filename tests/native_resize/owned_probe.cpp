#include "owned_probe.h"
#include "owned_process.h"
#include "owned_pixels/readback.h"
#include "pixel_scene.h"
#include "dx12_backend.h"
#include "resources.h"
#include <cstring>
#include <tuple>

namespace fgui::tests::owned_probe {
	constexpr int healthy = -2, allocation = -1;
	enum class phase { startup, control, resize, retry, followup, shutdown };
	enum class step { idle, released, resizing, building, selecting, waiting, resetting, recording, closed,
		issued, signaled, copying, presented, proven, flushed, stopped };

	static auto identity(const s_frame_resource& fr) {
		return std::make_tuple(fr.command_allocator.Get(), fr.command_list.Get(), fr.fence.Get(), HANDLE(fr.fence_event),
			fr.upload_heap.Get(), fr.upload_ptr, fr.upload_size, fr.upload_gpu_base);
	}

	struct s_slot {
		decltype(identity(std::declval<s_frame_resource&>())) m_identity{};
		UINT64 m_signal = 0, m_frame = 0, m_next_upload = 0;
		ID3D12QueryHeap* m_heap = nullptr;
		ID3D12Resource* m_readback = nullptr;
		const UINT64* m_ticks = nullptr;
	};

	struct s_build {
		DXGI_SWAP_CHAIN_DESC1 m_desc{};
		bool m_assigned = false;
		UINT m_gets = 0, m_writes = 0;
		ID3D12Resource* m_buffers[3]{}; // borrowed only during this generation
	};

	struct s_trace {
		UINT m_count = 0;
		int m_ordinal = healthy;
		bool m_no_retry = false;
		bool m_stats = false, m_abandon = false, m_injected = false, m_partial = false, m_blocked = false;
		phase m_phase = phase::startup;
		step m_step = step::idle;
		HWND m_hwnd = nullptr;
		c_dx12_backend* m_backend = nullptr;
		ID3D12CommandQueue* m_queue = nullptr;
		ID3D12Fence* m_upload = nullptr;
		ID3D12DescriptorHeap* m_rtv = nullptr;
		ID3D12PipelineState* m_pso = nullptr;
		ID3D12RootSignature* m_root = nullptr;
		c_readback* m_capture = nullptr;
		UINT64 m_marker = 0, m_resolved = 0;
		bool m_upload_busy = false, m_marker_pending = false;
		UINT m_generations = 0, m_presents = 0, m_drains = 0, m_slot = UINT_MAX, m_validated = 0;
		UINT m_draws = 0, m_clears = 0, m_samples = 0;
		HRESULT m_present = E_PENDING;
		s_slot m_slots[3];
		s_build m_build;
		DXGI_SWAP_CHAIN_DESC1 m_original{};
	};

	static s_trace t;

	[[noreturn]] void stop(const char* site) {
		std::fprintf(stderr, "UNSAFE site=%s phase=%d step=%d\n", site, int(t.m_phase), int(t.m_step));
		std::fflush(nullptr);
		std::_Exit(1);
	}

	// guards may run under resize's catch or after Execute; never unwind on failure
#define REQUIRE(condition) do { if (!(condition)) stop(#condition); } while (false)

	static void advance(step from, step to) {
		REQUIRE(t.m_step == from);
		t.m_step = to;
	}

	HRESULT checked(HRESULT hr, const char* site) {
		if (hr != S_OK) {
			std::printf("%s HRESULT=0x%08lx\n", site, static_cast<unsigned long>(hr));
			stop(site);
		}
		return hr;
	}

	static void finished(ID3D12Fence* fence, UINT64 required) {
		REQUIRE(fence && required != UINT64_MAX);
		const auto completed = fence->GetCompletedValue();
		REQUIRE(required <= completed && completed < UINT64_MAX);
		checked(t.m_backend->device->GetDeviceRemovedReason(), "device");
	}

	ID3D12CommandQueue* binding(c_dx12_backend& b) {
		REQUIRE(!t.m_backend && !b.hooked && b.backend_desc.hwnd == t.m_hwnd && !b.backend_desc.per_pixel_alpha);
		DXGI_ADAPTER_DESC1 desc{};
		checked(b.adapter->GetDesc1(&desc), "adapter");
		const auto luid = b.device->GetAdapterLuid();
		REQUIRE((desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) && !std::memcmp(&desc.AdapterLuid, &luid, sizeof(luid)));
		ComPtr<ID3D12Device> device;
		checked(b.cmd_queue->GetDevice(IID_PPV_ARGS(&device)), "creating queue");
		REQUIRE(device.Get() == b.device.Get() && b.cmd_queue->GetDesc().Type == D3D12_COMMAND_LIST_TYPE_DIRECT);
		t.m_backend = &b;
		t.m_queue = b.cmd_queue.Get();
		return t.m_queue;
	}

	void built(ID3D12PipelineState* pso, const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc) {
		REQUIRE(!t.m_pso && pso && desc.pRootSignature && desc.NumRenderTargets == 1);
		REQUIRE(desc.RTVFormats[0] == DXGI_FORMAT_R8G8B8A8_UNORM && desc.SampleDesc.Count == 1 && !desc.SampleDesc.Quality);
		t.m_pso = pso;
		t.m_root = desc.pRootSignature;
	}

	static void ring(c_dx12_backend& b, bool initial = false) {
		REQUIRE(&b == t.m_backend && !b.hooked && b.swapchain && b.swapchain == b.own_swapchain.Get());
		REQUIRE(!b.recording && !b.frame_target && !b.sampling() && !b.shut_down && !b.device_lost);
		REQUIRE(b.cmd_queue.Get() == t.m_queue && b.upload_fence.Get() == t.m_upload && b.upload_fence_value == t.m_marker);
		finished(t.m_upload, t.m_marker);
		REQUIRE(b.buffer_count == t.m_count && b.frame_resources.size() == t.m_count);
		REQUIRE(b.pso_triangle.Get() == t.m_pso && t.m_pso && b.root_sig.Get() == t.m_root && b.shaders);
		REQUIRE(b.dxgiformat == DXGI_FORMAT_R8G8B8A8_UNORM && b.sample_count == 1 && !b.num_quality_levels);
		for (UINT i = 0; i < t.m_count; ++i) {
			const auto& fr = b.frame_resources[i];
			auto& saved = t.m_slots[i];
			if (initial) {
				DWORD flags = 0;
				REQUIRE(fr.command_allocator && fr.command_list && fr.command_list->GetType() == D3D12_COMMAND_LIST_TYPE_DIRECT);
				REQUIRE(fr.fence && fr.fence.Get() != t.m_upload && fr.fence_event && GetHandleInformation(fr.fence_event, &flags));
				REQUIRE(fr.upload_ptr && fr.upload_heap && fr.upload_size == b.initial_upload_size && fr.retired_heaps.empty());
				REQUIRE(fr.upload_gpu_base && fr.upload_gpu_base == fr.upload_heap->GetGPUVirtualAddress());
				for (UINT j = 0; j < i; ++j)
					REQUIRE(fr.fence.Get() != b.frame_resources[j].fence.Get());
				saved.m_identity = identity(fr);
			}
			REQUIRE(identity(fr) == saved.m_identity && fr.fence_value == saved.m_signal);
			finished(fr.fence.Get(), fr.fence_value);
			const auto& sample = b.samples()[i];
			REQUIRE(!sample.m_failed && sample.m_frame_id == saved.m_frame && sample.m_next_upload == saved.m_next_upload);
			REQUIRE(sample.m_heap.Get() == saved.m_heap && sample.m_readback.Get() == saved.m_readback && sample.m_ticks == saved.m_ticks);
			REQUIRE(sample.m_fence_value == (saved.m_frame ? saved.m_signal : 0));
			REQUIRE(!saved.m_heap || (sample.m_fence.Get() == fr.fence.Get() && sample.m_frequency));
		}
	}

	void wait(HANDLE event) {
		REQUIRE(event && WaitForSingleObject(event, 10000) == WAIT_OBJECT_0);
	}

	HRESULT marker(c_dx12_backend& b, bool upload) {
		REQUIRE(&b == t.m_backend && b.cmd_queue.Get() == t.m_queue && b.upload_fence.Get() == t.m_upload && b.upload_event);
		REQUIRE(!t.m_marker_pending && upload == t.m_upload_busy && b.upload_fence_value == t.m_marker && t.m_marker < UINT64_MAX - 1);
		if (t.m_no_retry && t.m_injected)
			REQUIRE(!upload && t.m_phase == phase::shutdown && t.m_step == step::idle && t.m_blocked && t.m_marker == 6);
		finished(t.m_upload, t.m_marker);
		const auto hr = checked(b.cmd_queue->Signal(b.upload_fence.Get(), t.m_marker + 1), "marker");
		++t.m_marker;
		t.m_marker_pending = true;
		return hr;
	}

	bool completed(c_dx12_backend& b, bool ok, point site) {
		REQUIRE(ok && site != point::unload && t.m_marker_pending && t.m_upload_busy == (site == point::upload));
		t.m_marker_pending = t.m_upload_busy = false;
		ring(b);
		if (site == point::upload) {
			REQUIRE(t.m_phase == phase::startup && t.m_marker <= 4);
			return ok;
		}
		std::printf("flush=%s value=%llu\n", site == point::drain ? "drain" : site == point::release ? "release" : "shutdown", t.m_marker);
		if (site == point::drain) {
			advance(step::proven, step::idle);
			REQUIRE(++t.m_drains == t.m_presents);
		} else if (site == point::release) {
			REQUIRE(!b.targets_ready && t.m_drains == 1 && t.m_presents == 1);
			REQUIRE((t.m_phase == phase::resize && b.back_buffers.size() == t.m_count) ||
				(t.m_phase == phase::retry && t.m_blocked && b.back_buffers.empty()));
			t.m_build = {};
			t.m_validated = 0;
			advance(step::idle, step::released);
		} else {
			REQUIRE(t.m_phase == phase::shutdown && t.m_drains == t.m_presents && t.m_presents == (t.m_no_retry ? 1u : 2u));
			if (t.m_no_retry) {
				const auto& r = b.frame_result();
				REQUIRE(t.m_marker == 7 && t.m_blocked && t.m_generations == 1 && t.m_capture->samples() == 1);
				REQUIRE(!b.targets_ready && !b.width && !b.height && b.back_buffers.empty() && !t.m_validated);
				REQUIRE(r.m_attempt == 2 && r.m_recording == frame_recording::skipped && !r.m_issued && !r.terminal());
			}
			advance(step::idle, step::flushed);
		}
		return ok;
	}

	void teardown(c_dx12_backend& b) {
		advance(step::flushed, step::stopped);
		REQUIRE(&b == t.m_backend && b.shut_down && !b.upload_event && b.back_buffers.empty() && b.textures.empty());
		REQUIRE(b.frame_resources.size() == t.m_count && !b.recording && !b.frame_target && !b.sampling());
		for (const auto& fr : b.frame_resources) {
			REQUIRE(!fr.fence_event && !fr.fence && !fr.command_list && !fr.command_allocator);
			REQUIRE(!fr.upload_ptr && !fr.upload_heap && fr.retired_heaps.empty());
		}
		for (const auto& sample : b.samples())
			REQUIRE(!sample.m_heap && !sample.m_readback && !sample.m_fence && !sample.m_ticks);
	}

	static DXGI_SWAP_CHAIN_DESC1 description(c_dx12_backend& b) {
		DXGI_SWAP_CHAIN_DESC1 d{};
		checked(b.swapchain->GetDesc1(&d), "swapchain");
		REQUIRE(d.Width == (t.m_generations ? 160u : 128u) && d.Height == (t.m_generations ? 96u : 80u));
		REQUIRE(d.BufferCount == t.m_count && d.Format == b.dxgiformat && d.Flags == b.swapchain_flags);
		REQUIRE(!d.Stereo && d.SampleDesc.Count == 1 && !d.SampleDesc.Quality && d.SwapEffect == DXGI_SWAP_EFFECT_FLIP_DISCARD);
		return d;
	}

	void before_resize(c_dx12_backend& b, UINT width, UINT height) {
		advance(step::released, step::resizing);
		ring(b);
		REQUIRE(b.back_buffers.empty() && !b.targets_ready && width == 160 && height == 96);
		REQUIRE(t.m_generations == UINT(t.m_phase == phase::retry));
		++t.m_generations;
	}

	void targets(c_dx12_backend& b) {
		REQUIRE(&b == t.m_backend && !b.hooked && b.swapchain && b.swapchain == b.own_swapchain.Get());
		advance(t.m_phase == phase::startup ? step::idle : step::resizing, step::building);
		t.m_build.m_desc = description(b);
	}

	bool assign(c_dx12_backend& b) {
		REQUIRE(t.m_step == step::building && !t.m_build.m_assigned && b.back_buffers.empty() && !b.targets_ready);
		REQUIRE(t.m_phase == phase::startup || !std::memcmp(&b.target_desc, &t.m_original, sizeof(t.m_original)));
		const bool initial = t.m_phase == phase::startup;
		if (initial) {
			t.m_upload = b.upload_fence.Get();
			t.m_rtv = b.rtv_heap.Get();
		}
		ring(b, initial);
		REQUIRE(t.m_rtv && b.rtv_heap.Get() == t.m_rtv);
		if (t.m_phase != phase::resize || t.m_ordinal != allocation)
			return false;
		REQUIRE(!t.m_injected);
		t.m_injected = true;
		std::puts("inject assign");
		return true;
	}

	void assigned(c_dx12_backend& b) {
		REQUIRE(!t.m_build.m_assigned && b.back_buffers.size() == t.m_count);
		t.m_build.m_assigned = true;
	}

	bool inject(c_dx12_backend& b, UINT index) {
		REQUIRE(t.m_step == step::building && t.m_build.m_assigned && index == t.m_build.m_gets);
		REQUIRE(index < t.m_count && index < b.back_buffers.size() && !b.back_buffers[index]);
		REQUIRE(t.m_phase != phase::resize || !t.m_injected);
		if (t.m_phase != phase::resize || int(index) != t.m_ordinal)
			return false;
		t.m_injected = true;
		std::printf("inject GetBuffer(%u)\n", index);
		return true;
	}

	HRESULT acquired(c_dx12_backend& b, UINT index, HRESULT hr) {
		checked(hr, "GetBuffer");
		auto* buffer = b.back_buffers[index].Get();
		REQUIRE(buffer);
		const auto desc = buffer->GetDesc();
		REQUIRE(desc.Width == t.m_build.m_desc.Width && desc.Height == t.m_build.m_desc.Height && desc.Format == b.dxgiformat);
		REQUIRE(desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D && (desc.Flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET));
		REQUIRE(desc.SampleDesc.Count == 1 && !desc.SampleDesc.Quality && desc.DepthOrArraySize == 1 && desc.MipLevels == 1);
		t.m_build.m_buffers[index] = buffer;
		++t.m_build.m_gets;
		return hr;
	}

	void view(c_dx12_backend& b, UINT index, D3D12_CPU_DESCRIPTOR_HANDLE handle) {
		REQUIRE(t.m_step == step::building && (t.m_phase != phase::resize || !t.m_injected));
		REQUIRE(index == t.m_build.m_writes && index < t.m_build.m_gets && b.rtv_heap.Get() == t.m_rtv);
		REQUIRE(index < b.back_buffers.size() && b.back_buffers[index].Get() == t.m_build.m_buffers[index]);
		const auto heap = t.m_rtv->GetDesc();
		const auto stride = b.device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
		const auto base = t.m_rtv->GetCPUDescriptorHandleForHeapStart().ptr;
		REQUIRE(heap.Type == D3D12_DESCRIPTOR_HEAP_TYPE_RTV && !heap.Flags && heap.NumDescriptors == t.m_count);
		REQUIRE(base && stride && stride == b.rtv_descriptor_size && handle.ptr == base + SIZE_T(index) * stride);
		checked(b.device->GetDeviceRemovedReason(), "before RTV");
		b.device->CreateRenderTargetView(b.back_buffers[index].Get(), nullptr, handle);
		++t.m_build.m_writes;
	}

	// retry can reach selection inside the same public begin that recreated the buffers
	void select_target(c_dx12_backend& b) {
		REQUIRE(t.m_phase == phase::control || (t.m_phase == phase::resize && t.m_ordinal == healthy) ||
			(t.m_phase == phase::retry && t.m_blocked) || t.m_phase == phase::followup);
		advance(t.m_phase == phase::followup ? step::idle : step::building, step::selecting);
		ring(b);
		const auto& r = b.frame_result();
		REQUIRE(!r.terminal() && !r.m_issued && r.m_slot == UINT32_MAX && r.m_recording == frame_recording::skipped);
		const auto d = description(b);
		REQUIRE(!std::memcmp(&b.target_desc, &d, sizeof(d)) && !std::memcmp(&t.m_build.m_desc, &d, sizeof(d)));
		REQUIRE(b.targets_ready && b.width == d.Width && b.height == d.Height && window->width == d.Width && window->height == d.Height);
		REQUIRE(b.rtv_heap.Get() == t.m_rtv && b.back_buffers.size() == t.m_count);
		REQUIRE(t.m_build.m_gets == t.m_count && t.m_build.m_writes == t.m_count);
		t.m_validated = 0;
		for (UINT i = 0; i < d.BufferCount; ++i) {
			REQUIRE(b.back_buffers[i] && b.back_buffers[i].Get() == t.m_build.m_buffers[i]);
			++t.m_validated;
		}
		t.m_slot = b.swapchain->GetCurrentBackBufferIndex();
		REQUIRE(t.m_slot < t.m_count && b.frame_index == t.m_slot);
		t.m_samples = t.m_clears = t.m_draws = 0;
		t.m_resolved = t.m_slots[t.m_slot].m_frame;
	}

	void select_slot(c_dx12_backend& b) {
		REQUIRE(t.m_step == step::selecting && b.frame_index == t.m_slot);
		advance(step::selecting, step::waiting);
	}

	void slot(const s_frame_resource& resource, ID3D12PipelineState* pso) {
		auto& b = *t.m_backend;
		advance(pso ? step::resetting : step::waiting, pso ? step::recording : step::resetting);
		REQUIRE(&resource == &b.frame_resources[t.m_slot] && b.frame_target.Get() == t.m_build.m_buffers[t.m_slot]);
		REQUIRE(!pso || (pso == t.m_pso && b.frame_result().m_slot == t.m_slot));
		finished(resource.fence.Get(), resource.fence_value);
	}

	void sample() {
		REQUIRE(t.m_step == step::recording && t.m_stats && ++t.m_samples == 1);
	}

	ID3D12GraphicsCommandList* command(ID3D12GraphicsCommandList* list, const char* site) {
		if (t.m_step != step::recording || !list || list != t.m_backend->frame_resources[t.m_slot].command_list.Get())
			stop(site);
		const std::string_view op(site);
		if (op == "start") {
			REQUIRE(t.m_samples == 1);
			const auto& sample = t.m_backend->samples()[t.m_slot];
			auto& saved = t.m_slots[t.m_slot];
			REQUIRE(sample.m_heap && sample.m_readback && sample.m_ticks);
			saved.m_frame = 0;
			saved.m_heap = sample.m_heap.Get();
			saved.m_ticks = sample.m_ticks;
			saved.m_readback = sample.m_readback.Get();
		} else if (op == "ClearRenderTargetView") {
			REQUIRE(++t.m_clears == 1);
		} else if (op == "DrawIndexedInstanced") {
			REQUIRE(t.m_clears == 1 && ++t.m_draws == 1);
		} else if (op == "Close") {
			REQUIRE(t.m_draws == 1);
			advance(step::recording, step::closed);
		}
		return list;
	}

	HRESULT discard(ID3D12GraphicsCommandList* list) {
		REQUIRE(t.m_phase == phase::resize && t.m_ordinal == healthy && t.m_abandon && !t.m_draws);
		auto* saved = command(list, "discard");
		advance(step::recording, step::idle);
		return checked(saved->Close(), "discard");
	}

	void execute(c_dx12_backend& b, ID3D12CommandList* list, bool upload) {
		REQUIRE(&b == t.m_backend && b.cmd_queue.Get() == t.m_queue && !t.m_marker_pending && !t.m_upload_busy);
		if (upload) {
			REQUIRE(t.m_phase == phase::startup && t.m_marker < 4 && list == b.upload_list.Get());
			t.m_upload_busy = true;
		} else {
			advance(step::closed, step::issued);
			REQUIRE(list == b.frame_resources[t.m_slot].command_list.Get() && !b.sampling());
			REQUIRE(b.frame_result().m_recording == frame_recording::closed && b.frame_target.Get() == t.m_build.m_buffers[t.m_slot]);
		}
	}

	HRESULT signal(const s_frame_resource& resource, ID3D12CommandQueue* queue) {
		advance(step::issued, step::signaled);
		REQUIRE(queue == t.m_queue && &resource == &t.m_backend->frame_resources[t.m_slot]);
		auto& saved = t.m_slots[t.m_slot];
		REQUIRE(identity(resource) == saved.m_identity && saved.m_signal == resource.fence_value && saved.m_signal < UINT64_MAX - 1);
		const auto hr = checked(queue->Signal(resource.fence.Get(), saved.m_signal + 1), "frame fence");
		++saved.m_signal;
		if (t.m_stats) {
			saved.m_frame = t.m_backend->frame_result().m_attempt;
			saved.m_next_upload = t.m_marker + 1;
		}
		return hr;
	}

	void readback(c_dx12_backend& b) {
		advance(step::signaled, step::copying);
		REQUIRE(b.frame_result().m_issued && !b.frame_target && b.cmd_queue.Get() == t.m_queue);
		REQUIRE(b.swapchain->GetCurrentBackBufferIndex() == t.m_slot && t.m_capture->samples() == t.m_presents);
	}

	HRESULT present(c_dx12_backend& b, UINT interval, UINT flags) {
		advance(step::copying, step::presented);
		ring(b); // the same-queue copy completed after the frame signal
		REQUIRE(t.m_capture->samples() == t.m_presents + 1 && t.m_capture->has_dx12_layer());
		REQUIRE(interval == 1 && !flags && t.m_presents == t.m_drains);
		t.m_present = b.swapchain->Present(interval, flags);
		REQUIRE(t.m_present == S_OK || t.m_present == DXGI_STATUS_OCCLUDED);
		++t.m_presents;
		return t.m_present;
	}

	static void drain(c_dx12_backend& b) {
		REQUIRE(t.m_step == step::presented && b.cmd_queue.Get() == t.m_queue);
		ComPtr<ID3D12Fence> fence;
		checked(b.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)), "independent fence");
		REQUIRE(fence && !fence->GetCompletedValue());
		checked(b.cmd_queue->Signal(fence.Get(), 1), "post-Present");
		const auto start = GetTickCount64();
		while (!fence->GetCompletedValue()) {
			checked(b.device->GetDeviceRemovedReason(), "post-Present device");
			REQUIRE(GetTickCount64() - start < 10000);
			Sleep(1);
		}
		finished(fence.Get(), 1);
		advance(step::presented, step::proven);
		render->wait_for_gpu();
		REQUIRE(t.m_step == step::idle);
	}

	static void check_client(int width, int height) {
		MSG message{};
		while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
			REQUIRE(message.message != WM_QUIT);
			TranslateMessage(&message);
			DispatchMessageW(&message);
		}
		RECT client{};
		REQUIRE(IsWindow(t.m_hwnd) && !IsWindowVisible(t.m_hwnd) && !IsIconic(t.m_hwnd));
		REQUIRE(GetWindowThreadProcessId(t.m_hwnd, nullptr) == GetCurrentThreadId());
		REQUIRE(GetClientRect(t.m_hwnd, &client) && client.right == width && client.bottom == height);
	}

	static void check_skip(c_dx12_backend& b) {
		ring(b);
		const auto& r = b.frame_result();
		REQUIRE(r.m_attempt == 2 && r.m_slot == UINT32_MAX && r.m_recording == frame_recording::skipped);
		REQUIRE(!r.terminal() && !r.m_issued && r.m_present == frame_present::not_attempted && !r.m_present_hr);
		REQUIRE(!r.m_signal_error && !r.m_reset_error && !r.m_finish_error && !is_device_lost());
		REQUIRE(!b.targets_ready && !b.width && !b.height && b.back_buffers.empty() && b.rtv_heap.Get() == t.m_rtv);
		REQUIRE(!std::memcmp(&b.target_desc, &t.m_original, sizeof(t.m_original)) && window->width == 128 && window->height == 80);
		REQUIRE(t.m_injected && t.m_step == step::building && t.m_generations == 1 && t.m_presents == 1 && t.m_capture->samples() == 1);
		REQUIRE(t.m_build.m_assigned == (t.m_ordinal != allocation) && t.m_build.m_gets == UINT((std::max)(0, t.m_ordinal)));
	}

	static void check_stats(UINT64 id, bool skipped, bool abandon) {
		s_frame_stats stats{};
		REQUIRE(render->get_frame_stats(stats) == t.m_stats);
		if (!t.m_stats)
			return;
		const bool issued = !skipped && !abandon;
		REQUIRE(stats.m_frame_id == id && stats.m_abandoned == abandon && stats.m_skipped == (skipped && !abandon));
		REQUIRE(stats.m_submitted == issued && stats.m_presented == (issued && t.m_present == S_OK));
		REQUIRE(stats.m_instances == UINT(!skipped) && stats.m_commands == UINT(!skipped) && !stats.m_dropped_instances);
		REQUIRE(stats.m_draw_calls == UINT(issued) && stats.m_drawn_instances == UINT(issued) && stats.m_pipeline_binds == UINT(!skipped));
		REQUIRE(stats.m_texture_binds == UINT(issued) && stats.m_upload_bytes == (issued ? sizeof(s_shape_instance) : 0));
		REQUIRE(stats.m_scissor_sets == UINT(!skipped) + UINT(issued) && (issued || !stats.m_present_ns));
		const auto resolved = skipped ? 0 : t.m_resolved;
		REQUIRE(stats.m_gpu_frame_id == resolved && stats.m_gpu_valid == bool(resolved) && !stats.m_gpu_missing);
	}

	static void frame(phase mode) {
		using namespace pixel_scene;
		auto& b = *t.m_backend;
		t.m_phase = mode;
		const bool control = mode == phase::control;
		const bool skipped = mode == phase::resize && t.m_ordinal != healthy;
		const bool abandon = mode == phase::resize && t.m_abandon;
		const auto id = input.get_frame() + 1;
		REQUIRE(!render->get_resource_stats().m_pending_releases && !window->needs_resize());
		render->begin_frame();
		const auto& r = b.frame_result();
		REQUIRE(!r.terminal() && !r.m_issued && r.m_attempt == id && r.m_present == frame_present::not_attempted);
		if (skipped) {
			check_skip(b);
		} else {
			REQUIRE(t.m_step == step::recording && b.recording == &b.frame_resources[t.m_slot] && b.sampling() == t.m_stats);
			REQUIRE(r.m_slot == t.m_slot && r.m_recording == frame_recording::recording && t.m_clears == 1 && t.m_samples == UINT(t.m_stats));
		}
		if (control || skipped || abandon)
			render->draw_quad({ 0, 0 }, window->get_size(), opaque);
		else
			render->draw_quad({ 133, 81 }, { 17, 11 }, { 1, 0.25f, 0, 1 });
		if (abandon)
			render->abandon_frame();
		else
			render->end_frame();
		REQUIRE(input.get_frame() == id && !render->get_resource_stats().m_pending_releases);
		REQUIRE(!r.terminal() && !r.m_finish_error && !r.m_reset_error && !r.m_signal_error);
		if (skipped) {
			check_skip(b);
			t.m_partial = t.m_build.m_writes != 0;
			std::printf("skipped %s generation=%u assigned=%d gets=%u reused_rtv_prefix=%u\n", abandon ? "abandon" : "end",
				t.m_generations, int(t.m_build.m_assigned), t.m_build.m_gets, t.m_build.m_writes);
			t.m_blocked = true;
			advance(step::building, step::idle);
		} else if (abandon) {
			REQUIRE(!r.m_issued && r.m_recording == frame_recording::discarded && r.m_present == frame_present::not_attempted);
			REQUIRE(t.m_step == step::idle && t.m_capture->samples() == 1);
		} else {
			drain(b);
			REQUIRE(r.m_issued && r.m_recording == frame_recording::closed && r.m_present_hr == t.m_present);
			REQUIRE(r.m_present == (t.m_present == S_OK ? frame_present::presented : frame_present::other_status));
			pixels expected(size_t(b.width) * b.height, control ? white : transparent);
			if (!control)
				for (UINT y = 81; y < 92; ++y)
					for (UINT x = 133; x < 150; ++x)
						expected[y * b.width + x] = { 255, 64, 0, 255 };
			compare(control ? "white" : "sparse", t.m_capture->frame(), expected, b.width, b.height);
			std::printf("generation=%u size=%ux%u acquired=%u writes=%u drawn_index=%u pixels=exact Present=0x%08lx\n",
				t.m_generations, b.width, b.height, t.m_build.m_gets, t.m_build.m_writes, t.m_slot, static_cast<unsigned long>(t.m_present));
		}
		ring(b);
		check_stats(id, skipped, abandon);
		t.m_capture->check_messages();
	}

	static void run(c_readback& capture) {
		t.m_capture = &capture;
		check_client(128, 80);
		REQUIRE(!render && !window && initialize(t.m_hwnd, t.m_count, false));
		REQUIRE(window && window->handle == t.m_hwnd && render && s_backend_access::get(render.get()) == t.m_backend);
		auto& b = *t.m_backend;
		REQUIRE(t.m_marker == 4 && !t.m_marker_pending && !t.m_upload_busy && !input.get_frame());
		t.m_original = b.target_desc;
		render->set_frame_stats(t.m_stats);
		frame(phase::control);
		REQUIRE(SetWindowPos(t.m_hwnd, nullptr, 0, 0, 160, 96, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE));
		check_client(160, 96);
		frame(phase::resize);
		if (t.m_no_retry) {
			REQUIRE(t.m_blocked && t.m_injected && !t.m_validated && t.m_generations == 1 && t.m_marker == 6);
			REQUIRE(b.m_resize_delay == 50 && b.m_resize_retry_at && input.get_frame() == 2);
		} else if (t.m_ordinal != healthy) {
			const auto deadline = b.m_resize_retry_at;
			REQUIRE(b.m_resize_delay == 50 && deadline && deadline <= GetTickCount64() + 50);
			while (GetTickCount64() < deadline)
				Sleep(1);
			check_client(160, 96);
			frame(phase::retry);
		} else if (t.m_abandon) {
			frame(phase::followup);
		}
		if (!t.m_no_retry) {
			REQUIRE(t.m_injected == (t.m_ordinal != healthy) && t.m_generations == 1 + UINT(t.m_injected));
			REQUIRE(t.m_validated == t.m_count && capture.samples() == 2 && t.m_drains == 2);
		}
		t.m_phase = phase::shutdown;
		render.reset();
		REQUIRE(t.m_step == step::stopped && t.m_marker == (t.m_no_retry ? 7 : 7 + t.m_generations));
		REQUIRE(window && window->handle == t.m_hwnd);
		window.reset();
		check_client(160, 96);
		capture.check_messages();
		if (t.m_no_retry)
			std::puts("teardown complete caller=alive");
	}

	static std::string result(const std::string& test, bool injected, bool partial, bool blocked, UINT slots) {
		return "RESIZE case=" + test + " injected=" + std::to_string(injected) + " partial=" + std::to_string(partial) +
			" blocked=" + std::to_string(blocked) + (t.m_no_retry ? " retry=shutdown slots=" : " retry=verified slots=") +
			std::to_string(slots) + "\n";
	}

	void worker_result(const std::string& test, const std::string& log, DWORD code) {
		const auto failed = log.find("UNSAFE ");
		if (code == 1 && failed != std::string::npos) {
			std::fwrite(log.data(), 1, log.size(), stdout);
			std::fflush(stdout);
			std::_Exit(1);
		}
		const bool fault = t.m_ordinal != healthy;
		const bool partial = code == 1;
		const auto diagnostic = log.find("[flashgui]");
		bool valid = diagnostic == std::string::npos && log.find("inject ") == std::string::npos;
		if (fault) {
			const auto ordinal = std::to_string(t.m_ordinal);
			const std::string injection = t.m_ordinal == allocation ? "inject assign" : "inject GetBuffer(" + ordinal + ")";
			const std::string reason = t.m_ordinal == allocation ? std::bad_alloc{}.what() :
				"Failed to get back buffer " + ordinal + ", HRESULT: " + std::to_string(E_FAIL) + "\n";
			const auto expected = "\n" + injection + "\n[flashgui] Failed to recreate the render targets: " + reason + "\n";
			valid = log.find(expected) != std::string::npos && diagnostic == log.rfind("[flashgui]") && log.find("inject ") == log.rfind("inject ");
			if (t.m_no_retry) {
				const auto trace = "\nflush=release value=6" + expected + "skipped " + (t.m_abandon ? "abandon" : "end") +
					" generation=1 assigned=" + std::to_string(t.m_ordinal != allocation) + " gets=" + std::to_string((std::max)(0, t.m_ordinal)) +
					" reused_rtv_prefix=" + (partial ? ordinal : "0") + "\nflush=shutdown value=7\nteardown complete caller=alive\nRESIZE ";
				valid = valid && (!partial || t.m_ordinal > 0) && log.find(trace) != std::string::npos;
			}
		}
		const auto marker = log.find("RESIZE ");
		const auto line = result(test, fault, partial, fault, t.m_no_retry ? 0 : t.m_count);
		const auto pass = line + "PASS " + test + "\nTotal: 1, passed: 1, failed: 0, skipped: 0\n";
		const auto fail = line + "FAIL " + test + ": owned_probe.cpp:";
		const auto tail = marker == std::string::npos ? std::string_view{} : std::string_view(log).substr(marker);
		const auto detail = tail.find_first_not_of("0123456789", fail.size());
		valid = valid && marker && marker != std::string::npos && marker == log.rfind("RESIZE ") && log[marker - 1] == '\n' &&
			log.find_first_of("\r\0", 0, 2) == std::string::npos &&
			((code == 0 && tail == pass) || (partial && fault && tail.starts_with(fail) && detail != std::string::npos &&
			 detail > fail.size() && tail.substr(detail) == ": !t.m_partial\nTotal: 1, passed: 0, failed: 1, skipped: 0\n"));
		if (!valid) {
			std::fwrite(log.data(), 1, log.size(), stdout);
			stop("invalid diagnostic or worker result");
		}
		std::fwrite(log.data(), 1, marker + line.size(), stdout);
		FGUI_CHECK(!partial);
	}

	static void exercise(const char* name, UINT count, int ordinal, bool abandon, bool stats) {
		t = {};
		t.m_count = count;
		t.m_ordinal = ordinal;
		t.m_abandon = abandon;
		t.m_stats = stats;
		t.m_no_retry = std::string_view(name).starts_with("shutdown_");
		if (!owned_worker(name))
			return;
		ComPtr<ID3D12Debug> layer;
		checked(D3D12GetDebugInterface(IID_PPV_ARGS(&layer)), "D3D12 debug layer");
		layer->EnableDebugLayer();
		c_readback capture(gpu_api::dx12, count, false);
		std::unique_ptr<HWND__, decltype(&DestroyWindow)> caller(CreateWindowExW(WS_EX_NOACTIVATE, L"STATIC", nullptr,
			WS_POPUP, 0, 0, 128, 80, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr), DestroyWindow);
		t.m_hwnd = caller.get();
		try {
			run(capture);
		} catch (...) {
			stop("unexpected worker exception");
		}
		std::fputs(result(name, t.m_injected, t.m_partial, t.m_blocked, t.m_validated).c_str(), stdout);
		FGUI_CHECK(!t.m_partial);
	}

#include "owned_cases.inc"
}
