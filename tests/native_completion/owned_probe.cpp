#include "owned_probe.h"
#include "owned_process.h"
#include "owned_pixels/readback.h"
#include "dx12_backend.h"
#include "resources.h"
#include <flashgui.h>
#include <cstdlib>
#include <cstring>
#include <tuple>

namespace fgui::tests::owned_probe {
	enum class target { release, resize, shutdown, destroy };
	enum class fault { healthy, signal, registration, wait, early, removed };
	enum class step { setup, uploading, staged, selecting, recording, bound, drawn, copying, closed, issued,
		signaled, copied, presented, flushing, decision, allowed, resizing, resized, teardown, destructing, stopped };

	constexpr UINT count = 2, image_slot = c_dx12_backend::first_texture_slot;
	constexpr rgba color{ 255, 0, 255, 255 };
	constexpr const char* signal_message = "[flashgui] Failed to signal the flush fence, HRESULT: -2147467259\n";
	constexpr const char* register_message = "[flashgui] Failed to wait for the upload fence, HRESULT: -2147467259\n";

	static auto identity(const s_frame_resource& fr) noexcept {
		return std::make_tuple(fr.command_allocator.Get(), fr.command_list.Get(), fr.upload_heap.Get(), fr.upload_ptr,
			fr.upload_size, fr.upload_gpu_base, fr.fence.Get(), HANDLE(fr.fence_event));
	}

	static auto resources(const c_dx12_backend& b) noexcept {
		return std::make_tuple(b.upload_allocator.Get(), b.upload_list.Get(), b.upload_fence.Get(), HANDLE(b.upload_event),
			b.rtv_heap.Get(), b.srv_heap.Get(), b.pso_triangle.Get(), b.root_sig.Get());
	}

	// identities are borrowed; the independent proof fence never belongs to the backend
	struct s_trace {
		const char* m_case = nullptr;
		const char* m_boundary = nullptr;
		target m_target{};
		fault m_fault{};
		step m_step = step::setup;
		FILE* m_log = nullptr;
		HWND m_hwnd = nullptr;
		c_readback* m_capture = nullptr;
		c_dx12_backend* m_backend = nullptr;
		ID3D12Device* m_device = nullptr;
		ID3D12CommandQueue* m_queue = nullptr;
		IDXGISwapChain3* m_chain = nullptr;
		ComPtr<ID3D12Fence> m_proof;
		UINT64 m_physical = 0;
		decltype(resources(std::declval<c_dx12_backend&>())) m_resources{};
		decltype(identity(std::declval<s_frame_resource&>())) m_slots[count]{};
		ID3D12Resource* m_buffers[count]{};
		UINT64 m_values[count]{};
		ID3D12Resource* m_dest[5]{};
		ID3D12Resource* m_staging = nullptr;
		ID3D12CommandList* m_list = nullptr;
		issue m_issue{};
		image_handle m_image{};
		UINT m_generations = 0, m_uploads = 0, m_views = 0, m_draws = 0, m_frames = 0, m_index = UINT_MAX;
		HRESULT m_present = E_PENDING;
		bool m_resize_request = false, m_resetting_renderer = false;
		site m_site{};
		UINT m_flushes = 0, m_events = 0, m_releases = 0;
		UINT64 m_signals = 0;
		bool m_injected = false, m_registered = false, m_woke = false, m_diagnostic = false, m_ok = false;
		UINT m_reads = 0;
	};

	static s_trace t;

	[[noreturn]] void stop(const char* where) noexcept {
		std::fprintf(stderr, "UNSAFE case=%s step=%d site=%s\n", t.m_case, int(t.m_step), where);
		std::fflush(nullptr);
		std::_Exit(1);
	}

#define REQUIRE(condition) do { if (!(condition)) stop(#condition); } while (false)

	FILE* trace() noexcept {
		REQUIRE(t.m_log && !std::ferror(t.m_log));
		return t.m_log;
	}

	template<typename... args>
	static void log(const char* format, args... values) noexcept {
		REQUIRE(std::fprintf(trace(), format, values...) > 0 && !std::fflush(trace()));
	}

	static HRESULT checked(HRESULT hr, const char* where) noexcept {
		if (hr != S_OK) {
			std::fprintf(stderr, "HRESULT=0x%08lx\n", static_cast<unsigned long>(hr));
			stop(where);
		}
		return hr;
	}

	static void advance(step from, step to) noexcept {
		REQUIRE(t.m_step == from);
		t.m_step = to;
	}

	static void diagnostics() noexcept {
		try {
			REQUIRE(t.m_capture->has_dx12_layer());
			t.m_capture->check_messages();
		} catch (...) {
			stop("debug queues");
		}
	}

	static void physical() noexcept {
		REQUIRE(t.m_physical && t.m_physical < UINT64_MAX && t.m_proof->GetCompletedValue() == t.m_physical);
		checked(t.m_device->GetDeviceRemovedReason(), "device");
	}

	static void cover(const char* operation) noexcept {
		REQUIRE(t.m_queue && t.m_queue == t.m_backend->cmd_queue.Get() && t.m_physical < UINT64_MAX - 1);
		auto* fence = t.m_proof.Get();
		checked(t.m_queue->Signal(fence, ++t.m_physical), "independent signal");
		const auto start = GetTickCount64();
		while (fence->GetCompletedValue() < t.m_physical) {
			checked(t.m_device->GetDeviceRemovedReason(), "independent poll");
			REQUIRE(GetTickCount64() - start < 10000);
			Sleep(1);
		}
		physical();
		log("physical after=%s queue=%p fence=%p Signal=S_OK need=%llu done=%llu device=S_OK\n",
			operation, t.m_queue, fence, t.m_physical, fence->GetCompletedValue());
	}

	ID3D12CommandQueue* binding(c_dx12_backend& b) noexcept {
		REQUIRE(!t.m_backend && !b.hooked && b.backend_desc.hwnd == t.m_hwnd && !b.backend_desc.per_pixel_alpha);
		DXGI_ADAPTER_DESC1 desc{};
		checked(b.adapter->GetDesc1(&desc), "WARP adapter");
		const auto luid = b.device->GetAdapterLuid();
		REQUIRE((desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) && !std::memcmp(&luid, &desc.AdapterLuid, sizeof(luid)));
		ComPtr<ID3D12Device> device;
		checked(b.cmd_queue->GetDevice(IID_PPV_ARGS(&device)), "creating queue");
		REQUIRE(device == b.device && b.cmd_queue->GetDesc().Type == D3D12_COMMAND_LIST_TYPE_DIRECT);
		ComPtr<ID3D12InfoQueue> info;
		checked(device.As(&info), "D3D12 debug layer");
		REQUIRE(info && !info->GetNumMessagesDiscardedByMessageCountLimit());
		t.m_device = b.device.Get();
		t.m_queue = b.cmd_queue.Get();
		t.m_backend = &b;
		checked(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&t.m_proof)), "independent fence");
		REQUIRE(t.m_proof && !t.m_proof->GetCompletedValue());
		log("case=%s WARP DIRECT creating_queue=%p device=%p\n", t.m_case, t.m_queue, t.m_device);
		return t.m_queue;
	}

	static void owners(const c_dx12_backend& b) noexcept {
		REQUIRE(&b == t.m_backend && !b.hooked && !b.device_lost && b.device.Get() == t.m_device && b.cmd_queue.Get() == t.m_queue);
		REQUIRE(t.m_chain && b.swapchain == t.m_chain && b.own_swapchain.Get() == t.m_chain && b.backend_desc.hwnd == t.m_hwnd);
		REQUIRE(resources(b) == t.m_resources && b.upload_fence_value == t.m_signals && b.upload_fence->GetCompletedValue() == t.m_signals);
		DWORD flags = 0;
		REQUIRE(GetHandleInformation(b.upload_event, &flags) && b.frame_resources.size() == count && b.buffer_count == count);
		for (UINT i = 0; i < count; ++i) {
			const auto& fr = b.frame_resources[i];
			REQUIRE(identity(fr) == t.m_slots[i] && fr.retired_heaps.empty() && GetHandleInformation(fr.fence_event, &flags));
			REQUIRE(fr.fence_value == t.m_values[i] && fr.fence->GetCompletedValue() == t.m_values[i]);
		}
		checked(t.m_device->GetDeviceRemovedReason(), "backend device");
	}

	void building(c_dx12_backend& b) noexcept {
		REQUIRE(&b == t.m_backend && b.back_buffers.empty() && !b.targets_ready);
		if (t.m_generations) {
			REQUIRE(t.m_target == target::resize && t.m_step == step::resized && t.m_flushes == 1 && t.m_ok);
			owners(b);
			physical();
		} else {
			REQUIRE(t.m_step == step::setup && !t.m_uploads);
			t.m_chain = b.own_swapchain.Get();
		}
	}

	void targets(c_dx12_backend& b) noexcept {
		const auto& desc = b.target_desc;
		REQUIRE(b.targets_ready && b.back_buffers.size() == count && b.frame_resources.size() == count);
		REQUIRE(desc.BufferCount == count && desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM && desc.SampleDesc.Count == 1);
		REQUIRE(desc.Width == (t.m_generations ? 160u : 128u) && desc.Height == (t.m_generations ? 96u : 80u));
		REQUIRE(b.upload_allocator && b.upload_list && b.upload_fence && b.upload_fence != t.m_proof && b.upload_event);
		REQUIRE(b.srv_heap && b.rtv_heap && b.pso_triangle && b.root_sig && b.shaders);
		if (!t.m_generations)
			t.m_resources = resources(b);
		for (UINT i = 0; i < count; ++i) {
			const auto& fr = b.frame_resources[i];
			REQUIRE(fr.command_allocator && fr.command_list && fr.upload_heap && fr.upload_ptr && fr.upload_size == b.initial_upload_size);
			REQUIRE(fr.upload_gpu_base && fr.upload_gpu_base == fr.upload_heap->GetGPUVirtualAddress());
			REQUIRE(fr.fence && fr.fence != b.upload_fence && fr.fence != t.m_proof && fr.fence_event && fr.fence_event != b.upload_event);
			REQUIRE(b.back_buffers[i] && b.back_buffers[i]->GetDesc().Width == desc.Width && b.back_buffers[i]->GetDesc().Height == desc.Height);
			if (!t.m_generations)
				t.m_slots[i] = identity(fr);
			t.m_buffers[i] = b.back_buffers[i].Get();
		}
		REQUIRE(b.frame_resources[0].fence != b.frame_resources[1].fence && t.m_buffers[0] != t.m_buffers[1]);
		owners(b);
		log("generation=%u chain=%p buffers=%p,%p size=%ux%u\n", ++t.m_generations, b.swapchain,
			t.m_buffers[0], t.m_buffers[1], desc.Width, desc.Height);
	}

	void begin_upload(c_dx12_backend& b) noexcept {
		advance(step::setup, step::uploading);
		REQUIRE(t.m_generations == 1 && t.m_uploads < 5 && t.m_signals == t.m_uploads && !t.m_staging && !t.m_list);
		owners(b);
		if (t.m_uploads)
			physical();
	}

	void staging(c_dx12_backend& b, ID3D12Resource* upload, ID3D12Resource* dest, UINT slot) noexcept {
		advance(step::uploading, step::staged);
		REQUIRE(&b == t.m_backend && upload && dest && upload != dest && slot == (t.m_uploads < 2 ? UINT_MAX : t.m_uploads - 2));
		t.m_staging = upload;
		t.m_dest[t.m_uploads] = dest;
		log("upload=%u staging=%p destination=%p slot=%u\n", t.m_uploads, upload, dest, slot);
	}

	bool uploaded(c_dx12_backend& b, bool ok) noexcept {
		advance(step::signaled, step::setup);
		REQUIRE(ok && t.m_issue == issue::upload && t.m_signals == t.m_uploads + 1 && t.m_staging && t.m_reads == 1);
		owners(b);
		physical();
		t.m_staging = nullptr;
		++t.m_uploads;
		return ok;
	}

	void publish(c_dx12_backend& b, ID3D12Resource* dest, UINT slot, D3D12_CPU_DESCRIPTOR_HANDLE cpu) noexcept {
		REQUIRE(t.m_step == step::setup && slot == t.m_views && slot <= image_slot && !b.textures[slot]);
		REQUIRE(t.m_uploads == slot + 3 && t.m_dest[slot + 2] == dest && b.srv_descriptor_size);
		REQUIRE(cpu.ptr == b.srv_heap->GetCPUDescriptorHandleForHeapStart().ptr + SIZE_T(slot) * b.srv_descriptor_size);
		physical();
		log("srv=%p slot=%u cpu=%llu resource=%p\n", b.srv_heap.Get(), slot, cpu.ptr, dest);
		++t.m_views;
	}

	// no profiling: release_gpu_samples must not give shutdown another covering observation
	void empty_samples(c_dx12_backend& b) noexcept {
		REQUIRE(!b.sampling());
		for (const auto& sample : b.samples()) {
			REQUIRE(!sample.m_heap && !sample.m_readback && !sample.m_ticks && !sample.m_fence);
			REQUIRE(!sample.m_frame_id && !sample.m_fence_value && !sample.m_next_upload && !sample.m_failed);
		}
	}

	static void retained(c_dx12_backend& b) noexcept {
		owners(b);
		physical();
		empty_samples(b);
		REQUIRE(!b.recording && !b.frame_target && !t.m_list && !t.m_staging);
		REQUIRE(t.m_uploads == 5 && t.m_views == 3 && b.quad_vb.Get() == t.m_dest[0] && b.quad_ib.Get() == t.m_dest[1]);
		const bool released = t.m_target == target::release && t.m_flushes;
		const bool unloaded = t.m_target == target::destroy && t.m_flushes;
		REQUIRE(b.back_buffers.size() == (released ? 0u : count) && b.textures.size() == b.max_textures);
		for (UINT i = 0; i < b.back_buffers.size(); ++i)
			REQUIRE(b.back_buffers[i].Get() == t.m_buffers[i]);
		for (UINT i = 0; i < b.textures.size(); ++i) {
			const auto expected = i < image_slot || (i == image_slot && !unloaded) ? t.m_dest[i + 2] : nullptr;
			REQUIRE(b.textures[i].Get() == expected);
		}
		REQUIRE(b.freed_textures == UINT(unloaded));
	}

	void select(c_dx12_backend& b) noexcept {
		advance(t.m_frames ? step::resized : step::setup, step::selecting);
		retained(b);
		REQUIRE(t.m_frames == t.m_flushes && t.m_generations == t.m_frames + 1 && !t.m_injected);
		REQUIRE(b.targets_ready && !b.shut_down && b.width == b.target_desc.Width && b.height == b.target_desc.Height);
		t.m_index = b.swapchain->GetCurrentBackBufferIndex();
		REQUIRE(t.m_index < count && b.frame_index == t.m_index);
	}

	void reset(const s_frame_resource& fr, ID3D12PipelineState* pso) noexcept {
		advance(step::selecting, step::recording);
		auto& b = *t.m_backend;
		REQUIRE(&fr == &b.frame_resources[t.m_index] && b.frame_target.Get() == t.m_buffers[t.m_index]);
		REQUIRE(pso == b.pso_triangle.Get() && b.frame_result().m_slot == t.m_index);
		owners(b);
		physical();
	}

	D3D12_GPU_DESCRIPTOR_HANDLE table(UINT slot, D3D12_GPU_DESCRIPTOR_HANDLE gpu) noexcept {
		const auto& b = *t.m_backend;
		advance(step::recording, step::bound);
		REQUIRE(slot == image_slot && b.textures[slot].Get() == t.m_dest[4] && b.srv_heap->GetDesc().Flags == D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE);
		REQUIRE(gpu.ptr && gpu.ptr == b.srv_heap->GetGPUDescriptorHandleForHeapStart().ptr + UINT64(slot) * b.srv_descriptor_size);
		log("bind slot=%u resource=%p heap=%p gpu=%llu\n", slot, t.m_dest[4], b.srv_heap.Get(), gpu.ptr);
		return gpu;
	}

	void draw(ID3D12GraphicsCommandList* cmd, UINT instances) noexcept {
		const auto& b = *t.m_backend;
		advance(step::bound, step::drawn);
		const auto& fr = b.frame_resources[t.m_index];
		REQUIRE(b.recording == &fr && cmd == fr.command_list.Get() && instances == 1);
		REQUIRE(fr.upload_cursor == sizeof(s_shape_instance) && ++t.m_draws == t.m_frames + 1);
	}

	HRESULT close(issue kind, ID3D12GraphicsCommandList* cmd) noexcept {
		auto& b = *t.m_backend;
		REQUIRE(!t.m_list && cmd && cmd->GetType() == D3D12_COMMAND_LIST_TYPE_DIRECT);
		if (kind == issue::upload) {
			advance(step::staged, step::closed);
			REQUIRE(cmd == b.upload_list.Get() && t.m_staging);
		} else if (kind == issue::frame) {
			advance(step::drawn, step::closed);
			REQUIRE(cmd == b.frame_resources[t.m_index].command_list.Get() && b.frame_target.Get() == t.m_buffers[t.m_index]);
		} else {
			advance(step::copying, step::closed);
			REQUIRE(cmd != b.frame_resources[t.m_index].command_list.Get() && cmd != b.upload_list.Get());
		}
		t.m_issue = kind;
		t.m_list = cmd;
		return checked(cmd->Close(), "command list close");
	}

	void execute(issue kind, ID3D12CommandQueue* queue, ID3D12CommandList* const* lists) noexcept {
		advance(step::closed, step::issued);
		REQUIRE(kind == t.m_issue && queue == t.m_queue && t.m_list && lists[0] == t.m_list);
		if (kind == issue::frame) {
			const auto& r = t.m_backend->frame_result();
			REQUIRE(r.m_recording == frame_recording::closed && r.m_slot == t.m_index && !r.m_issued);
		}
		queue->ExecuteCommandLists(1, lists);
		cover(kind == issue::upload ? "upload_execute" : kind == issue::frame ? "frame_execute" : "host_execute");
		log("list=%p Close=S_OK ExecuteCommandLists=returned\n", t.m_list);
		t.m_list = nullptr;
	}

	HRESULT frame_signal(const s_frame_resource& fr, ID3D12CommandQueue* queue) noexcept {
		advance(step::issued, step::signaled);
		auto& b = *t.m_backend;
		REQUIRE(t.m_issue == issue::frame && queue == t.m_queue && &fr == &b.frame_resources[t.m_index]);
		REQUIRE(b.frame_result().m_issued && !b.frame_target && !b.recording);
		owners(b);
		auto& value = t.m_values[t.m_index];
		REQUIRE(value < UINT64_MAX - 1);
		const auto hr = checked(queue->Signal(fr.fence.Get(), ++value), "frame signal");
		cover("frame_signal");
		REQUIRE(fr.fence->GetCompletedValue() == value);
		log("frame slot=%u fence=%p real_signal=0x%08lx value=%llu\n", t.m_index, fr.fence.Get(), hr, value);
		return hr;
	}

	void copy_target(ID3D12Device* device, IDXGISwapChain3* chain, UINT index, ID3D12Resource* buffer) noexcept {
		advance(step::signaled, step::copying);
		REQUIRE(device == t.m_device && chain == t.m_chain && index == t.m_index && buffer == t.m_buffers[index]);
		owners(*t.m_backend);
	}

	HRESULT copy_signal(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12Fence* fence) noexcept {
		advance(step::issued, step::copied);
		REQUIRE(t.m_issue == issue::copy && queue == t.m_queue && device == t.m_device);
		REQUIRE(fence && fence != t.m_proof.Get() && !fence->GetCompletedValue());
		const auto hr = checked(queue->Signal(fence, 1), "host signal");
		cover("host_signal");
		REQUIRE(fence->GetCompletedValue() == 1);
		log("host fence=%p real_signal=0x%08lx value=1\n", fence, hr);
		return hr;
	}

	HRESULT present(c_dx12_backend& b, UINT interval, UINT flags) noexcept {
		advance(step::copied, step::presented);
		retained(b);
		REQUIRE(interval == 1 && !flags && t.m_capture->samples() == t.m_frames + 1 && t.m_draws == t.m_frames + 1);
		const auto& pixels = t.m_capture->frame();
		REQUIRE(pixels.size() == size_t(b.width) * b.height);
		for (const auto& pixel : pixels)
			REQUIRE(pixel == color);
		t.m_present = b.swapchain->Present(interval, flags);
		cover("present");
		REQUIRE(t.m_present == S_OK || t.m_present == DXGI_STATUS_OCCLUDED);
		log("frame=%u slot=%u pixels=%zu exact=magenta Present=0x%08lx\n", ++t.m_frames, t.m_index, pixels.size(), t.m_present);
		diagnostics();
		return t.m_present;
	}

	void resize_request(c_dx12_backend& b, UINT width, UINT height) noexcept {
		REQUIRE(t.m_step == step::presented && t.m_target == target::resize && !t.m_resize_request && !t.m_flushes);
		REQUIRE(width == 160 && height == 96 && b.width == 128 && b.height == 80 && b.targets_ready);
		REQUIRE(b.frame_result().m_attempt == 2 && b.frame_result().m_recording == frame_recording::skipped && !b.frame_result().m_issued);
		t.m_resize_request = true;
		log("host poll requested=%ux%u original=%ux%u\n", width, height, b.width, b.height);
	}

	void before_resize(c_dx12_backend& b, UINT width, UINT height) noexcept {
		advance(step::allowed, step::resizing);
		REQUIRE(t.m_resize_request && t.m_site == site::release && t.m_flushes == 1 && t.m_ok && !t.m_injected);
		REQUIRE(b.back_buffers.empty() && !b.targets_ready && width == 160 && height == 96);
		owners(b);
		physical();
	}

	HRESULT resized(HRESULT hr) noexcept {
		advance(step::resizing, step::resized);
		cover("resize_buffers");
		return checked(hr, "ResizeBuffers");
	}

	static void evidence(c_dx12_backend& b) noexcept {
		retained(b);
		const auto& fr = b.frame_resources[t.m_index];
		REQUIRE(fr.upload_cursor == sizeof(s_shape_instance) && fr.fence_value && b.upload_fence_value == t.m_signals);
		log("retained queue=%p chain=%p device=%p buffers=%zu frame=%u allocator=%p list=%p heap=%p map=%p cursor=%zu "
			"retired=0 fence=%p:%llu event=%p samples=empty rtv=%p srv=%p image=%p credit=%u pso=%p root=%p vb=%p ib=%p "
			"upload_allocator=%p upload_list=%p upload_fence=%p:%llu upload_event=%p physical=%llu\n",
			b.cmd_queue.Get(), b.swapchain, b.device.Get(), b.back_buffers.size(), t.m_index, fr.command_allocator.Get(),
			fr.command_list.Get(), fr.upload_heap.Get(), fr.upload_ptr, fr.upload_cursor, fr.fence.Get(), fr.fence_value, HANDLE(fr.fence_event),
			b.rtv_heap.Get(), b.srv_heap.Get(), b.textures[image_slot].Get(), b.freed_textures, b.pso_triangle.Get(), b.root_sig.Get(),
			b.quad_vb.Get(), b.quad_ib.Get(), b.upload_allocator.Get(), b.upload_list.Get(), b.upload_fence.Get(),
			b.upload_fence_value, HANDLE(b.upload_event), t.m_physical);
	}

	void begin_flush(c_dx12_backend& b, site caller, UINT slot) noexcept {
		const bool cleanup = t.m_flushes == 1;
		REQUIRE(t.m_flushes <= 1 && !t.m_injected && !b.shut_down && !b.frame_result().terminal());
		REQUIRE(t.m_resetting_renderer == (caller == site::shutdown) && b.targets_ready == (caller == site::destroy));
		if (cleanup) {
			REQUIRE(t.m_fault == fault::healthy && t.m_target != target::shutdown && t.m_ok && caller == site::shutdown);
			advance(t.m_target == target::resize ? step::presented : step::allowed, step::flushing);
		} else {
			advance(step::presented, step::flushing);
			const auto expected = t.m_target == target::destroy ? site::destroy : t.m_target == target::shutdown ? site::shutdown : site::release;
			REQUIRE(caller == expected && t.m_physical == 15 && t.m_resize_request == (t.m_target == target::resize));
		}
		REQUIRE(t.m_frames == 1 + UINT(cleanup && t.m_target == target::resize) && t.m_capture->samples() == t.m_frames);
		REQUIRE(t.m_signals == 5 + t.m_flushes && t.m_signals == b.upload_fence_value);
		if (caller == site::destroy) {
			REQUIRE(slot == image_slot && render && !render->is_valid(t.m_image));
			REQUIRE(render->get_resource_stats().m_pending_releases == 1 && !render->get_resource_stats().m_live_images);
			log("deferred unload logical=dead pending=1 sampled_slot=%u\n", slot);
		}
		if (!t.m_resize_request || cleanup) {
			const auto& r = b.frame_result();
			REQUIRE(r.m_attempt == t.m_frames && r.m_recording == frame_recording::closed && r.m_issued && r.m_slot == t.m_index);
			REQUIRE(!r.m_finish_error && !r.m_reset_error && !r.m_signal_error && r.m_present_hr == t.m_present);
			REQUIRE(r.m_present == (t.m_present == S_OK ? frame_present::presented : frame_present::other_status));
		}
		t.m_site = caller;
		log("flush ordinal=%u caller=%s need=%llu\n", t.m_flushes + 1,
			caller == site::release ? "release_resources" : caller == site::shutdown ? "shutdown" : "destroy_texture", t.m_signals + 1);
		evidence(b);
	}

	static bool ignored() noexcept {
		return t.m_fault == fault::signal || t.m_fault == fault::registration;
	}

	static void inject() noexcept {
		REQUIRE(t.m_step == step::flushing && !t.m_flushes && !t.m_injected && t.m_fault != fault::healthy);
		physical();
		t.m_injected = true;
		log("injection case=%s physical=%llu\n", t.m_case, t.m_physical);
		REQUIRE(std::printf("INJECT case=%s\n", t.m_case) > 0 && !std::fflush(stdout));
	}

	HRESULT signal(c_dx12_backend& b, bool flush) noexcept {
		owners(b);
		physical();
		t.m_reads = 0;
		if (!flush) {
			advance(step::issued, step::signaled);
			REQUIRE(t.m_issue == issue::upload && t.m_staging && t.m_signals == t.m_uploads);
		} else {
			REQUIRE(t.m_step == step::flushing && t.m_signals == 5 + t.m_flushes);
			if (t.m_fault == fault::signal) {
				inject();
				log("flush real_signal=not_issued simulated_signal=0x%08lx counter=%llu\n", E_FAIL, t.m_signals);
				return E_FAIL;
			}
		}
		REQUIRE(t.m_signals < UINT64_MAX - 1);
		const auto hr = checked(b.cmd_queue->Signal(b.upload_fence.Get(), ++t.m_signals), "native signal");
		cover(flush ? "flush_signal" : "upload_signal");
		REQUIRE(b.upload_fence->GetCompletedValue() == t.m_signals);
		log("%s real_signal=0x%08lx value=%llu\n", flush ? "flush" : "upload", hr, t.m_signals);
		return hr;
	}

	UINT64 completed(c_dx12_backend& b) noexcept {
		owners(b);
		physical();
		const auto done = b.upload_fence->GetCompletedValue();
		REQUIRE(done == t.m_signals && done && done < UINT64_MAX);
		++t.m_reads;
		if (t.m_step == step::signaled || t.m_fault == fault::healthy) {
			REQUIRE(t.m_step == step::signaled || t.m_step == step::flushing);
			log("read real=%llu exposed=%llu\n", done, done);
			return done;
		}
		REQUIRE(t.m_step == step::flushing && t.m_fault != fault::signal && t.m_signals == 6);
		if (!t.m_injected)
			inject();
		const auto exposed = t.m_fault == fault::removed ? UINT64_MAX : t.m_signals - 1;
		log("read real=%llu simulated=%llu target=%llu device=S_OK\n", done, exposed, t.m_signals);
		return exposed;
	}

	HRESULT registration(c_dx12_backend& b) noexcept {
		owners(b);
		physical();
		REQUIRE(t.m_step == step::flushing && t.m_injected && t.m_reads == 1 && !t.m_registered && t.m_signals == 6);
		REQUIRE(t.m_fault == fault::registration || t.m_fault == fault::wait || t.m_fault == fault::early);
		t.m_registered = true;
		const auto hr = t.m_fault == fault::registration ? E_FAIL : S_OK;
		log("real_register=not_armed simulated_register=0x%08lx event=%p\n", hr, HANDLE(b.upload_event));
		return hr;
	}

	DWORD wake(c_dx12_backend& b) noexcept {
		owners(b);
		physical();
		REQUIRE(t.m_step == step::flushing && t.m_injected && t.m_registered && !t.m_woke);
		REQUIRE(t.m_fault == fault::wait || t.m_fault == fault::early);
		t.m_woke = true;
		const DWORD result = t.m_fault == fault::wait ? WAIT_FAILED : WAIT_OBJECT_0;
		log("real_wait=not_called simulated_wait=0x%08lx simulated_done=%llu need=%llu\n", result, t.m_signals - 1, t.m_signals);
		return result;
	}

	void diagnostic(HRESULT hr, const std::string& message) noexcept {
		REQUIRE(t.m_injected && ignored() && hr == E_FAIL && !t.m_diagnostic && t.m_step == step::flushing);
		REQUIRE(message == (t.m_fault == fault::signal ? signal_message : register_message));
		t.m_diagnostic = true;
	}

	void returned(c_dx12_backend& b, bool ok) noexcept {
		advance(step::flushing, step::decision);
		owners(b);
		physical();
		const bool wake_case = t.m_fault == fault::wait || t.m_fault == fault::early;
		REQUIRE(ok == !ignored() && t.m_injected == (t.m_fault != fault::healthy) && t.m_diagnostic == ignored());
		REQUIRE(t.m_reads == UINT(t.m_fault != fault::signal) && t.m_registered == (wake_case || t.m_fault == fault::registration));
		REQUIRE(t.m_woke == wake_case && t.m_signals == 5 + t.m_flushes + UINT(t.m_fault != fault::signal));
		REQUIRE(t.m_flushes || t.m_physical == 15 + UINT(t.m_fault != fault::signal));
		t.m_ok = ok;
		log("flush returned=%s counter=%llu backend_reads=%u registrations=%u wakes=%u diagnostic=%u\n",
			ok ? "true" : "false", b.upload_fence_value, t.m_reads, UINT(t.m_registered), UINT(t.m_woke), UINT(t.m_diagnostic));
	}

	static int marker(char (&line)[256]) noexcept {
		const bool healthy = t.m_fault == fault::healthy;
		const int length = std::snprintf(line, sizeof(line),
			"COMPLETION case=%s injected=%d physical=1 observed=%s result=%s boundary=%s\n", t.m_case, int(!healthy),
			healthy ? "complete" : t.m_fault == fault::removed ? "sentinel" : "unknown",
			healthy ? "verified" : ignored() ? "ignored" : "false_success", t.m_boundary);
		REQUIRE(length > 0 && length < int(sizeof(line)));
		return length;
	}

	static void report() noexcept {
		char line[256];
		marker(line);
		log("%s", line);
		REQUIRE(!std::fclose(trace()));
		t.m_log = nullptr;
		REQUIRE(std::fputs(line, stdout) >= 0 && !std::fflush(nullptr));
	}

	void boundary(c_dx12_backend& b, site caller) noexcept {
		REQUIRE(t.m_step == step::decision && t.m_site == caller && b.shut_down == (caller == site::shutdown));
		evidence(b);
		diagnostics();
		const char* action = caller == site::release ? "back_buffers_clear" : caller == site::destroy ? "texture_reset" : "textures_clear";
		log("guard before=%s ordinal=%u allowed=%d\n", action, t.m_flushes + 1, int(!t.m_injected));
		if (t.m_injected) {
			REQUIRE(!t.m_flushes && t.m_frames == 1 && b.back_buffers.size() == count && b.textures[image_slot]);
			REQUIRE(t.m_ok == !ignored() && std::string_view(action) == t.m_boundary && !t.m_events && !t.m_releases);
			physical();
			report();
			std::_Exit(42);
		}
		REQUIRE(t.m_fault == fault::healthy && t.m_ok && b.upload_fence_value == 6 + t.m_flushes);
		++t.m_flushes;
		advance(step::decision, step::allowed);
	}

	void credit(c_dx12_backend& b, UINT slot) noexcept {
		REQUIRE(t.m_step == step::allowed && t.m_ok && t.m_site == site::destroy && !t.m_injected);
		REQUIRE(slot == image_slot && !b.textures[slot] && !b.freed_textures);
		physical();
	}

	void release_slot(const s_frame_resource& fr) noexcept {
		// since slice 1a the destructor passes over the inventory once more, which shutdown has to have emptied
		if (t.m_step == step::stopped) {
			REQUIRE(!fr.command_allocator && !fr.command_list && !fr.fence && !fr.fence_event && !fr.upload_heap && !fr.upload_ptr && fr.retired_heaps.empty());
			return;
		}
		REQUIRE(t.m_step == step::allowed && t.m_site == site::shutdown && t.m_ok && !t.m_injected);
		REQUIRE(t.m_releases < count && identity(fr) == t.m_slots[t.m_releases] && t.m_events == t.m_releases);
		physical();
		++t.m_releases;
	}

	void close_event(HANDLE event) noexcept {
		REQUIRE(t.m_step == step::allowed && t.m_site == site::shutdown && t.m_ok && !t.m_injected && t.m_events <= count);
		REQUIRE(event == (t.m_events < count ? t.m_backend->frame_resources[t.m_events].fence_event : t.m_backend->upload_event));
		physical();
		REQUIRE(CloseHandle(event));
		++t.m_events;
	}

	void teardown(c_dx12_backend& b) noexcept {
		advance(step::allowed, step::teardown);
		REQUIRE(t.m_site == site::shutdown && t.m_ok && b.shut_down && !b.upload_event && t.m_events == count + 1 && t.m_releases == count);
		REQUIRE(b.textures.empty() && b.back_buffers.empty() && !b.frame_target && !b.recording);
		for (const auto& fr : b.frame_resources) {
			REQUIRE(!fr.command_allocator && !fr.command_list && !fr.fence && !fr.fence_event);
			REQUIRE(!fr.upload_heap && !fr.upload_ptr && fr.retired_heaps.empty());
		}
	}

	void destructor(c_dx12_backend& b, bool leaving) noexcept {
		advance(leaving ? step::destructing : step::teardown, leaving ? step::stopped : step::destructing);
		REQUIRE(t.m_resetting_renderer && b.shut_down && !t.m_injected && t.m_ok && t.m_site == site::shutdown);
		REQUIRE(b.device.Get() == t.m_device && b.cmd_queue.Get() == t.m_queue && b.own_swapchain.Get() == t.m_chain);
		REQUIRE(b.upload_fence->GetCompletedValue() == t.m_signals && t.m_signals == 5 + t.m_flushes);
		physical();
		log("destructor leaving=%d member_release_proven=1 events_closed=%u\n", int(leaving), t.m_events);
	}

	static void client(int width, int height) noexcept {
		MSG message{};
		while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
			REQUIRE(message.message != WM_QUIT);
			TranslateMessage(&message);
			DispatchMessageW(&message);
		}
		RECT rect{};
		REQUIRE(GetWindowThreadProcessId(t.m_hwnd, nullptr) == GetCurrentThreadId());
		REQUIRE(!IsWindowVisible(t.m_hwnd) && !IsIconic(t.m_hwnd));
		REQUIRE(GetClientRect(t.m_hwnd, &rect) && rect.right == width && rect.bottom == height);
	}

	static void frame() {
		auto& b = *t.m_backend;
		const auto prior = t.m_frames;
		render->begin_frame();
		REQUIRE(t.m_step == step::recording && b.recording && b.frame_result().m_recording == frame_recording::recording);
		REQUIRE(b.width == (prior ? 160u : 128u) && b.height == (prior ? 96u : 80u));
		REQUIRE(window->width == b.width && window->height == b.height && render->is_valid(t.m_image));
		render->draw_image(t.m_image, { 0, 0 }, window->get_size());
		if (t.m_target == target::destroy) {
			render->unload_image(t.m_image);
			REQUIRE(!render->is_valid(t.m_image) && render->get_resource_stats().m_pending_releases == 1);
			REQUIRE(!t.m_flushes && b.textures[image_slot].Get() == t.m_dest[4]);
		}
		render->end_frame();
		REQUIRE(t.m_frames == prior + 1 && !render->get_resource_stats().m_pending_releases);
		REQUIRE(t.m_step == (t.m_target == target::destroy ? step::allowed : step::presented));
		retained(b);
	}

	static void run() {
		client(128, 80);
		REQUIRE(!render && !window && initialize(t.m_hwnd, count, false));
		REQUIRE(render && window && window->handle == t.m_hwnd && t.m_backend == s_backend_access::get(render.get()));
		auto& b = *t.m_backend;
		REQUIRE(t.m_uploads == 4 && t.m_step == step::setup && t.m_signals == 4);
		t.m_image = render->load_image(color.data(), 1, 1);
		REQUIRE(t.m_image && s_backend_access::resources(*render).resolve(t.m_image) == image_slot);
		frame();
		const bool resize = t.m_target == target::resize;
		if (resize) {
			REQUIRE(SetWindowPos(t.m_hwnd, nullptr, 0, 0, 160, 96, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE));
			client(160, 96);
			frame();
			REQUIRE(t.m_resize_request && t.m_generations == 2 && t.m_frames == 2);
		} else if (t.m_target == target::release) {
			release_swapchain_buffers();
			REQUIRE(t.m_step == step::allowed && b.back_buffers.empty() && !b.targets_ready);
		} else if (t.m_target == target::destroy) {
			REQUIRE(!b.textures[image_slot] && b.freed_textures == 1 && !render->is_valid(t.m_image));
		}
		REQUIRE(t.m_flushes == UINT(t.m_target != target::shutdown));
		t.m_resetting_renderer = true;
		render.reset();
		REQUIRE(t.m_step == step::stopped && t.m_fault == fault::healthy && !t.m_injected);
		REQUIRE(t.m_flushes == 1 + UINT(t.m_target != target::shutdown) && window && window->handle == t.m_hwnd);
		t.m_backend = nullptr;
		t.m_proof.Reset();
		window.reset();
		client(resize ? 160 : 128, resize ? 96 : 80);
		diagnostics();
		log("healthy renderer_reset=1 caller_alive=1 draws=%u flushes=%u debug_queues=clean\n", t.m_draws, t.m_flushes);
	}

	static bool missing(HRESULT hr) noexcept {
		return hr == DXGI_ERROR_SDK_COMPONENT_MISSING || hr == E_NOINTERFACE || hr == HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND);
	}

	static void prerequisites() {
		ComPtr<ID3D12Debug> debug;
		ComPtr<IDXGIInfoQueue> info;
		ComPtr<IDXGIFactory4> factory;
		ComPtr<IDXGIAdapter1> warp;
		const auto layer = D3D12GetDebugInterface(IID_PPV_ARGS(&debug));
		if (missing(layer))
			FGUI_SKIP("D3D12 layer unavailable");
		checked(layer, "debug interface");
		debug->EnableDebugLayer();
		const auto queue = DXGIGetDebugInterface1(0, IID_PPV_ARGS(&info));
		if (missing(queue))
			FGUI_SKIP("DXGI layer unavailable");
		checked(queue, "DXGI info queue");
		const auto creation = CreateDXGIFactory2(DXGI_CREATE_FACTORY_DEBUG, IID_PPV_ARGS(&factory));
		if (missing(creation))
			FGUI_SKIP("DXGI layer unavailable");
		checked(creation, "DXGI debug factory");
		const auto adapter = factory->EnumWarpAdapter(IID_PPV_ARGS(&warp));
		if (adapter == DXGI_ERROR_NOT_FOUND || adapter == DXGI_ERROR_UNSUPPORTED)
			FGUI_SKIP("WARP unavailable");
		checked(adapter, "WARP");
		const auto support = D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), nullptr);
		if (support == DXGI_ERROR_UNSUPPORTED)
			FGUI_SKIP("WARP unavailable");
		REQUIRE(support == S_FALSE);
	}

	void worker_result(const std::string& test, const std::string& output, DWORD code) {
		REQUIRE(test == t.m_case);
		if (code == 3) {
			const auto prefix = "SKIP " + test + ": owned_probe.cpp:";
			const auto pos = output.find_first_not_of("0123456789", prefix.size());
			if (output.starts_with(prefix) && pos != std::string::npos && pos > prefix.size()) {
				for (auto reason : { "DXGI layer unavailable", "D3D12 layer unavailable", "WARP unavailable" })
					if (output.substr(pos) == std::string(": ") + reason + "\nTotal: 1, passed: 0, failed: 0, skipped: 1\n")
						FGUI_SKIP(reason);
			}
		}
		const bool healthy = t.m_fault == fault::healthy;
		std::string expected = "[Shader Loader] Bytecode loaded: VS=6536B PS=6592B\n";
		if (!healthy)
			expected += "INJECT case=" + test + "\n";
		if (ignored())
			expected += t.m_fault == fault::signal ? signal_message : register_message;
		char line[256];
		marker(line);
		expected += line;
		const auto size = expected.size();
		if (healthy)
			expected += "PASS " + test + "\nTotal: 1, passed: 1, failed: 0, skipped: 0\n";
		if (code != (healthy ? 0u : 42u) || output != expected) {
			std::fwrite(output.data(), 1, output.size(), stderr);
			std::fprintf(stderr, "child_exit=%lu\n", code);
			stop("private desktop transcript");
		}
		REQUIRE(std::fwrite(output.data(), 1, size, stdout) == size && !std::fflush(stdout));
		if (!healthy)
			std::_Exit(42);
	}

	static void exercise(const char* name, target action, fault mode, const char* first_boundary) {
		t = {};
		t.m_case = name;
		t.m_target = action;
		t.m_fault = mode;
		t.m_boundary = first_boundary;
		if (!owned_worker(name))
			return;
		prerequisites();
		char path[100];
		REQUIRE(sprintf_s(path, "%s.trace", name) > 0 && !fopen_s(&t.m_log, path, "wbx"));
		try {
			c_readback capture(gpu_api::dx12, count, false);
			t.m_capture = &capture;
			std::unique_ptr<HWND__, decltype(&DestroyWindow)> caller(CreateWindowExW(WS_EX_NOACTIVATE, L"STATIC", nullptr,
				WS_POPUP, 0, 0, 128, 80, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr), DestroyWindow);
			t.m_hwnd = caller.get();
			run();
			REQUIRE(DestroyWindow(caller.release()));
			diagnostics();
		} catch (...) {
			stop("worker exception");
		}
		report();
	}

#include "owned_cases.inc"
}
