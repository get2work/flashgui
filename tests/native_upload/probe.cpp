#include "probe.h"
#include "dx12_backend.h"
#include "gpu_fixture.h"
#include "gpu_watchdog.h"
#include "resources.h"
#include "test.h"
#include <flashgui_dx12.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <utility>

static_assert(sizeof(void*) == 8);

namespace fgui::tests::upload_probe {
	enum class fault { healthy, update_only, allocator_reset, list_reset, normal_close, cleanup_close };
	enum class phase { startup, seed, draw, exercise, retry, font, discard, drain, resize, unload, teardown };
	enum class stage { idle, prepared, allocated, open, update, cleanup, barrier, closed, issued, signalled, waited, srv, rejected };

	struct s_trace {
		const char* m_name;
		fault m_fault;
		c_gpu_fixture* m_host;
		c_dx12_backend* m_backend = nullptr;
		phase m_phase = phase::startup;
		stage m_stage = stage::idle;
		ComPtr<ID3D12Fence> m_proof;
		ComPtr<ID3D12CommandAllocator> m_allocator;
		ComPtr<ID3D12GraphicsCommandList> m_list;
		ID3D12Fence* m_upload = nullptr;
		ID3D12Fence* m_frame = nullptr;
		ID3D12DescriptorHeap* m_heap = nullptr;
		UINT64 m_prior_srv = 0; // what a draw of the prior image bound
		ID3D12Resource* m_staging = nullptr;
		ID3D12Resource* m_destination = nullptr;
		ID3D12Resource* m_textures[4]{};
		image_handle m_prior, m_candidate;
		UINT64 m_marker = 0, m_uploads = 0, m_frames = 0, m_hosts = 0, m_flushes = 0;
		UINT m_slot = UINT_MAX, m_published = 0;
		bool m_injected = false, m_poisoned = false, m_destroyed = false;
		UINT m_epoch = 1, m_fail_at = 6, m_frees = 0, m_calls = 0, m_allocations = 0, m_reports = 0, m_maps = 0;
		UINT64 m_expected_flushes = 0;
		ID3D12Resource* m_target = nullptr;
	};

	static s_trace trace{};

	[[noreturn]] void stop(const char* site) noexcept {
		std::fprintf(stderr, "UNSAFE case=%s site=%s\n", trace.m_name, site);
		std::fflush(nullptr);
		std::_Exit(43);
	}

	static void require(bool ok, const char* site) noexcept {
		if (!ok)
			stop(site);
	}

	template<typename... args>
	static void log(const char* format, args... values) noexcept {
		require(std::printf(format, values...) > 0 && !std::fflush(stdout), "log");
	}

	static void checked(HRESULT hr, const char* site) noexcept {
		if (hr != S_OK) {
			log("HRESULT=0x%08lx\n", static_cast<unsigned long>(hr));
			stop(site);
		}
	}

	static void diagnostics() noexcept {
		try {
			trace.m_host->check_device();
			trace.m_host->check_dxgi();
		} catch (...) {
			stop("debug queues");
		}
	}

	static void completed(ID3D12Fence* fence, UINT64 value) noexcept {
		require(fence && value != UINT64_MAX && fence->GetCompletedValue() == value, "fence mismatch");
		checked(trace.m_host->m_dx12->GetDeviceRemovedReason(), "device");
	}

	// Later on the creating queue, independently of every backend and fixture fence.
	static void cover(const char* site) noexcept {
		auto& host = *trace.m_host;
		auto* fence = trace.m_proof.Get();
		require(fence && host.m_queue && trace.m_marker < UINT64_MAX - 1, "marker");
		const auto value = ++trace.m_marker;
		checked(host.m_queue->Signal(fence, value), "proof Signal");
		const auto start = GetTickCount64();
		for (;;) {
			const auto done = fence->GetCompletedValue();
			require(done != UINT64_MAX && done <= value, "proof sentinel or overshoot");
			if (done == value)
				break;
			if (GetTickCount64() - start >= 10000)
				stop("proof timeout");
			Sleep(1);
		}
		completed(fence, value);
		log("proof after=%s queue=%p fence=%p Signal=S_OK reread=%llu device=S_OK\n", site, host.m_queue.Get(), fence, value);
	}

	static constexpr rgba seed_pixel{ 255, 64, 17, 255 }, test_pixel{ 32, 255, 128, 255 };

	void latch() noexcept {
#ifdef FGUI_UPLOAD_CANDIDATE
		const auto& b = *trace.m_backend;
		using failure = decltype(b.m_upload_failure);
		auto expected = failure::none;
		if (trace.m_poisoned) {
			switch (trace.m_fault) {
			case fault::allocator_reset: expected = failure::allocator_reset; break;
			case fault::list_reset: expected = failure::list_reset; break;
			case fault::normal_close: expected = failure::normal_close; break;
			case fault::cleanup_close: expected = failure::cleanup_close; break;
			default: stop("unexpected poison");
			}
		}
		const auto hr = !trace.m_poisoned ? S_OK : expected == failure::cleanup_close ? E_INVALIDARG : E_FAIL;
		require(b.m_upload_failure == expected && b.m_upload_hr == hr && !b.device_lost && !b.frame_result().terminal() &&
			b.upload_list == trace.m_list && b.upload_allocator == trace.m_allocator, "sticky upload state");
#endif
	}

	HRESULT construction(c_dx12_backend& b) noexcept {
		auto& host = *trace.m_host;
		require(!trace.m_backend && trace.m_phase == phase::startup && b.hooked && b.cmd_queue == host.m_queue &&
			b.swapchain == host.m_swapchain.Get() && b.device == host.m_dx12 && b.upload_allocator && b.upload_list &&
			b.upload_list->GetType() == D3D12_COMMAND_LIST_TYPE_DIRECT, "construction");
		require(b.upload_list != trace.m_list && b.upload_allocator != trace.m_allocator, "pair recycled");
		trace.m_backend = &b;
		// Exclude address recycling without holding any local upload resources.
		trace.m_allocator = b.upload_allocator;
		trace.m_list = b.upload_list;
		latch();
		checked(b.upload_list->Close(), "construction Close");
		log("epoch=%u construction Close=S_OK allocator=%p list=%p\n", trace.m_epoch, trace.m_allocator.Get(), trace.m_list.Get());
		return S_OK;
	}

	void startup(c_dx12_backend& b) noexcept {
		require(trace.m_backend == &b && b.upload_allocator == trace.m_allocator && b.upload_list == trace.m_list &&
			b.upload_fence && b.upload_fence != trace.m_host->m_fence && b.upload_fence != trace.m_proof && b.upload_event &&
			!b.upload_fence_value && b.srv_heap && b.srv_descriptor_size && b.textures.size() == b.max_textures, "binding");
		trace.m_upload = b.upload_fence.Get();
		trace.m_heap = b.srv_heap.Get();
		log("binding allocator=%p list=%p upload=%p heap=%p\n", trace.m_allocator.Get(), trace.m_list.Get(), trace.m_upload, trace.m_heap);
	}

	static UINT64 descriptor(UINT slot) noexcept {
		const auto& b = *trace.m_backend;
		return b.srv_heap->GetGPUDescriptorHandleForHeapStart().ptr + UINT64(slot) * b.srv_descriptor_size;
	}

	static void identity() noexcept {
		latch();
		const auto& b = *trace.m_backend;
		require(b.upload_allocator == trace.m_allocator && b.upload_list == trace.m_list && b.upload_fence.Get() == trace.m_upload &&
			b.upload_fence_value == trace.m_uploads + trace.m_flushes && b.srv_heap.Get() == trace.m_heap && b.cmd_queue == trace.m_host->m_queue &&
			b.device == trace.m_host->m_dx12 && b.swapchain == trace.m_host->m_swapchain.Get() && !b.shut_down && !b.device_lost &&
			b.frame_target.Get() == trace.m_target && b.recording == (trace.m_target ? &b.frame_resources.at(0) : nullptr) &&
			b.texture_free_count() == trace.m_frees && b.targets_ready && b.textures.size() == b.max_textures, "identity");
		completed(trace.m_upload, trace.m_uploads + trace.m_flushes);
	}

	static void resources(UINT count) noexcept {
		identity();
		const auto stats = render->get_resource_stats();
		require(trace.m_published == count + 2 + trace.m_frees && stats.m_capacity == texture_capacity && stats.m_live_images == count &&
			!stats.m_live_fonts && !stats.m_pending_releases && !stats.m_exhausted_slots, "resource stats");
		const auto& textures = trace.m_backend->textures;
		for (size_t i = 0; i < textures.size(); ++i)
			require(textures[i].Get() == (i < trace.m_published ? trace.m_textures[i] : nullptr), "texture table");
		if (count)
			require(render->is_valid(trace.m_prior) && s_backend_access::resources(*render).resolve(trace.m_prior) == 2 &&
				(!trace.m_prior_srv || descriptor(2) == trace.m_prior_srv), "prior image");
	}

	static void prior() noexcept {
		if (trace.m_phase == phase::startup) {
			identity();
			require(!render && !window && !trace.m_frames && !trace.m_hosts && !trace.m_flushes &&
				trace.m_uploads + 1 == trace.m_fail_at && trace.m_published == (trace.m_fail_at == 4 ? 1u : 0u), "partial startup");
			const auto& textures = trace.m_backend->textures;
			for (size_t i = 0; i < textures.size(); ++i)
				require(textures[i].Get() == (i < trace.m_published ? trace.m_textures[i] : nullptr), "startup textures");
			completed(trace.m_proof.Get(), trace.m_marker);
			return;
		}
		resources(1);
		const auto& b = *trace.m_backend;
		const auto& host = *trace.m_host;
		const auto& table = s_backend_access::resources(*render);
		const auto& frame = b.frame_result();
		UINT presents = 0;
		checked(host.m_swapchain->GetLastPresentCount(&presents), "present count");
		require(b.width == 96 && b.height == 64 && window && window->width == b.width && window->height == b.height &&
			b.frame_resources.size() == 2 && b.frame_index == 0 && b.back_buffers.empty() && presents == host.m_present_count &&
			trace.m_prior_srv && descriptor(2) == trace.m_prior_srv && frame.m_slot == 0 && !frame.m_signal_error && !frame.m_finish_error &&
			!frame.m_reset_error && !frame.m_present_hr && !frame.terminal() && (trace.m_target ?
				frame.m_attempt == 2 && !frame.m_issued && frame.m_recording == frame_recording::recording &&
				frame.m_present == frame_present::not_attempted && input.state().scroll_delta == 1 :
				frame.m_attempt == 1 && frame.m_issued && frame.m_recording == frame_recording::closed && frame.m_present == frame_present::external),
			"frame changed");
		s_frame_stats stats{};
		require(s_backend_access::get(render.get()) == &b && !is_device_lost() && is_window_alive() &&
			trace.m_candidate && trace.m_candidate == table.candidate<image_handle>() && !render->is_valid(trace.m_candidate) &&
			!table.resolve(trace.m_candidate) && trace.m_uploads == 5 && trace.m_frames == 1 && trace.m_hosts == (trace.m_target ? 3u : 2u) &&
			!trace.m_flushes && host.m_value == trace.m_hosts && host.m_swapchain->GetCurrentBackBufferIndex() == 0 &&
			b.frame_resources[0].fence.Get() == trace.m_frame && b.frame_resources[0].fence_value == 1 &&
			(trace.m_target ? !render->get_frame_stats(stats) : render->get_frame_stats(stats) && stats.m_frame_id == 1 &&
			stats.m_draw_calls == 1 && stats.m_submitted && !stats.m_skipped && !stats.m_presented && !stats.m_abandoned), "pre-fault state");
		completed(trace.m_frame, trace.m_frames);
		completed(host.m_fence.Get(), trace.m_hosts);
		completed(trace.m_proof.Get(), trace.m_marker);
	}

	static bool armed(fault site) noexcept {
		return trace.m_epoch == 1 && (trace.m_phase == phase::exercise || trace.m_phase == phase::startup) &&
			trace.m_uploads + 1 == trace.m_fail_at && trace.m_fault == site;
	}

	static void inject(bool poison) noexcept {
		prior();
		require(!trace.m_injected && (trace.m_phase == phase::startup || (trace.m_phase == phase::exercise && trace.m_slot == 3)), "duplicate injection");
		trace.m_injected = true;
		trace.m_poisoned = poison;
		log("INJECT case=%s upload=%u allocator=%p list=%p\n", trace.m_name, trace.m_fail_at, trace.m_allocator.Get(), trace.m_list.Get());
	}

#ifdef FGUI_UPLOAD_CANDIDATE
	void creating(const c_dx12_backend& b, bool list) noexcept {
		require(!trace.m_backend && trace.m_phase == phase::startup && !trace.m_poisoned && !b.upload_list &&
			(b.upload_allocator != nullptr) == list && b.cmd_queue == trace.m_host->m_queue, "upload pair replacement");
		completed(trace.m_proof.Get(), trace.m_marker);
	}

	void other_list(ID3D12CommandAllocator* allocator, ID3D12GraphicsCommandList* list) noexcept {
		latch();
		require(allocator && allocator != trace.m_allocator.Get() && list && list != trace.m_list.Get(), "upload pair alias");
		completed(trace.m_proof.Get(), trace.m_marker);
		if (trace.m_frame) {
			const auto& frames = trace.m_backend->frame_resources;
			require(frames.size() == 2 && frames[0].fence.Get() == trace.m_frame, "unexpected frame fence");
			completed(trace.m_frame, trace.m_frames);
		}
	}

	void reporting(const char* message) noexcept {
		require(trace.m_stage == stage::rejected && trace.m_injected && message && ++trace.m_reports <=
			(trace.m_fault == fault::cleanup_close ? 2u : 1u), "unexpected diagnostic");
		prior();
		const auto& b = *trace.m_backend;
		using failure = decltype(b.m_upload_failure);
		const char* site = "none";
		switch (b.m_upload_failure) {
		case failure::none: break;
		case failure::allocator_reset: site = "allocator_reset"; break;
		case failure::list_reset: site = "list_reset"; break;
		case failure::normal_close: site = "normal_close"; break;
		case failure::cleanup_close: site = "cleanup_close"; break;
		}
		log("before diagnostic latch=%s stage=%s hr=0x%08X %s", trace.m_poisoned ? "sticky" : "none",
			site, static_cast<unsigned>(b.m_upload_hr), message);
	}

	void maps(bool rollback, bool valid) noexcept {
		require(trace.m_phase == phase::font && valid && trace.m_poisoned && (trace.m_maps % 2 != 0) == rollback,
			"atlas rollback");
		++trace.m_maps;
		log("atlas maps=%s frees=%u\n", rollback ? "rolled_back" : "staged", trace.m_frees);
	}

	void attempt(UINT slot, UINT width, UINT height, const unsigned char* pixels) noexcept {
		identity();
		require(pixels && trace.m_stage == stage::idle && !trace.m_allocations && slot == trace.m_published - trace.m_frees &&
			slot < 4 && !trace.m_backend->textures[slot], "texture request");
		if (trace.m_phase == phase::font) {
			require(trace.m_poisoned && trace.m_maps % 2 && width == height && width >= 128, "atlas request");
		} else {
			require(width == 1 && height == 1, "image size");
			if (slot >= 2) {
				const auto& pixel = trace.m_phase == phase::seed && trace.m_epoch == 1 ? seed_pixel : test_pixel;
				require(!std::memcmp(pixels, pixel.data(), 4), "image data");
			}
		}
		++trace.m_calls;
		if (trace.m_poisoned) {
			require(trace.m_phase == phase::retry || trace.m_phase == phase::font, "unexpected stopped attempt");
			log("stopped request=%s slot=%u frees=%u\n", trace.m_phase == phase::font ? "font" : "image", slot, trace.m_frees);
		}
	}

	void allocation(bool staging, UINT slot) noexcept {
		identity();
		require(!trace.m_poisoned && trace.m_stage == stage::idle && trace.m_allocations == (staging ? 1u : 0u) &&
			(trace.m_uploads < 2 ? trace.m_phase == phase::startup && slot == UINT_MAX : slot == trace.m_published),
			"unexpected GPU allocation");
		++trace.m_allocations;
	}
#endif

	void prepare(ID3D12Resource* staging, ID3D12Resource* destination, UINT slot) noexcept {
#ifdef FGUI_UPLOAD_CANDIDATE
		require(!trace.m_poisoned && trace.m_allocations == 2, "allocation guards");
		trace.m_allocations = 0;
#endif
		identity();
		const auto n = trace.m_uploads;
		const auto& b = *trace.m_backend;
		require(trace.m_stage == stage::idle && staging && destination && staging != destination &&
			(n < 4 ? trace.m_phase == phase::startup : n == 4 ? trace.m_phase == phase::seed : n == 5 &&
			(trace.m_phase == phase::exercise || trace.m_phase == phase::retry)), "upload order");
		require(n < 2 ? slot == UINT_MAX && destination == (n ? b.quad_ib.Get() : b.quad_vb.Get()) :
			slot == n - 2 && slot == trace.m_published && !b.textures[slot], "upload owners");
		trace.m_staging = staging;
		trace.m_destination = destination;
		trace.m_slot = slot;
		trace.m_stage = stage::prepared;
		log("prepare ordinal=%llu slot=%u\n", n + 1, slot);
	}

	HRESULT reset_allocator(ID3D12CommandAllocator* allocator) noexcept {
		require(trace.m_stage == stage::prepared && allocator == trace.m_allocator.Get(), "allocator Reset order");
		if (trace.m_uploads)
			completed(trace.m_proof.Get(), trace.m_marker);
		if (trace.m_poisoned) {
			require(trace.m_phase == phase::retry && trace.m_injected, "poisoned Reset");
			prior();
			diagnostics();
			log("UPLOAD case=%s result=would_reuse before=allocator_reset allocator=%p list=%p debug=clean\n",
				trace.m_name, allocator, trace.m_list.Get());
			std::_Exit(42);
		}
		if (armed(fault::allocator_reset)) {
			inject(true);
			trace.m_stage = stage::rejected;
			log("allocator Reset=not_called shown=E_FAIL\n");
			return E_FAIL;
		}
		checked(allocator->Reset(), "allocator Reset");
		trace.m_stage = stage::allocated;
		log("allocator Reset=S_OK\n");
		return S_OK;
	}

	HRESULT reset_list(ID3D12GraphicsCommandList* list, ID3D12CommandAllocator* allocator) noexcept {
		require(!trace.m_poisoned && trace.m_stage == stage::allocated && list == trace.m_list.Get() &&
			allocator == trace.m_allocator.Get(), "list Reset order");
		if (armed(fault::list_reset)) {
			inject(true);
			trace.m_stage = stage::rejected;
			log("list Reset=not_called shown=E_FAIL\n");
			return E_FAIL;
		}
		checked(list->Reset(allocator, nullptr), "list Reset");
		trace.m_stage = stage::open;
		log("list Reset=S_OK\n");
		return S_OK;
	}

	bool update(ID3D12GraphicsCommandList* list, ID3D12Resource* destination, ID3D12Resource* staging) noexcept {
		require(!trace.m_poisoned && trace.m_stage == stage::open && list == trace.m_list.Get() &&
			destination == trace.m_destination && staging == trace.m_staging &&
			(trace.m_slot != UINT_MAX || trace.m_phase == phase::startup), "record copy");
		if (armed(fault::update_only) || armed(fault::cleanup_close)) {
			inject(false);
			trace.m_stage = stage::cleanup;
			log("UpdateSubresources=not_called shown=0\n");
			return false;
		}
		trace.m_stage = stage::update;
		return true;
	}

	void barrier(ID3D12GraphicsCommandList* list, ID3D12Resource* destination) noexcept {
		require(!trace.m_poisoned && trace.m_stage == stage::update && list == trace.m_list.Get() &&
			destination == trace.m_destination, "barrier");
		trace.m_stage = stage::barrier;
		log(trace.m_slot == UINT_MAX ? "CopyBufferRegion=returned\n" : "UpdateSubresources=nonzero\n");
	}

	HRESULT close(ID3D12GraphicsCommandList* list, bool cleanup) noexcept {
		const auto expected = cleanup ? stage::cleanup : stage::barrier;
		require(!trace.m_poisoned && list == trace.m_list.Get() && trace.m_stage == expected, "Close order");
		checked(list->Close(), "native Close");
		const bool mask = cleanup ? armed(fault::cleanup_close) : armed(fault::normal_close);
		if (cleanup) {
			prior();
			require(trace.m_injected && (mask || armed(fault::update_only)), "cleanup fault");
			trace.m_poisoned = mask;
		} else if (mask) {
			inject(true);
		}
		trace.m_stage = mask || cleanup ? stage::rejected : stage::closed;
#ifdef FGUI_UPLOAD_CANDIDATE
		if (mask && cleanup) {
			log("cleanup Close=S_OK shown=E_INVALIDARG\n");
			return E_INVALIDARG;
		}
#endif
		log("%s Close=S_OK shown=%s\n", cleanup ? "cleanup" : "normal", mask ? "E_FAIL" : "S_OK");
		return mask ? E_FAIL : S_OK;
	}

	static const char* label(issue kind) noexcept {
		switch (kind) {
		case issue::upload: return "upload";
		case issue::frame: return "frame";
		case issue::host: return "host";
		case issue::flush: return "flush";
		}
		stop("issue");
	}

	void execute(issue kind, ID3D12CommandQueue* queue, ID3D12CommandList** lists) noexcept {
		require(queue == trace.m_host->m_queue.Get() && lists && lists[0], "Execute queue");
#ifdef FGUI_UPLOAD_CANDIDATE
		latch();
		completed(trace.m_proof.Get(), trace.m_marker);
#endif
		if (kind == issue::upload) {
			require(!trace.m_poisoned && trace.m_stage == stage::closed && lists[0] == trace.m_list.Get(), "upload Execute");
			trace.m_stage = stage::issued;
		} else {
			require(trace.m_phase == phase::draw && trace.m_stage == stage::idle && lists[0] != trace.m_list.Get() &&
				(kind == issue::host || (kind == issue::frame && lists[0] == trace.m_backend->frame_resources[0].command_list.Get())),
				"draw Execute");
		}
		queue->ExecuteCommandLists(1, lists);
		cover(label(kind));
	}

	HRESULT signal(issue kind, ID3D12CommandQueue* queue, ID3D12Fence* fence, UINT64 value) noexcept {
		require(queue == trace.m_host->m_queue.Get() && fence && fence != trace.m_proof.Get() && value && value != UINT64_MAX,
			"Signal identity");
		switch (kind) {
		case issue::upload:
			require(!trace.m_poisoned && trace.m_stage == stage::issued && fence == trace.m_upload &&
				value == ++trace.m_uploads, "upload Signal");
			trace.m_stage = stage::signalled;
			break;
		case issue::flush:
			latch();
			if (trace.m_phase == phase::startup) {
				require(!render && !window && trace.m_poisoned && trace.m_injected && trace.m_stage == stage::rejected &&
					trace.m_uploads + 1 == trace.m_fail_at && !trace.m_flushes &&
					trace.m_reports == (trace.m_fault == fault::cleanup_close ? 2u : 1u), "startup unwind");
				trace.m_stage = stage::idle;
				trace.m_phase = phase::teardown;
			}
			require((trace.m_phase == phase::teardown || trace.m_phase == phase::drain || trace.m_phase == phase::resize ||
				trace.m_phase == phase::unload) && trace.m_stage == stage::idle && fence == trace.m_upload &&
				value == trace.m_uploads + ++trace.m_flushes && trace.m_flushes <= trace.m_expected_flushes, "flush Signal");
			trace.m_stage = stage::signalled;
			break;
		case issue::frame:
			require(trace.m_phase == phase::draw && fence == trace.m_frame && value == ++trace.m_frames, "frame Signal");
			break;
		case issue::host:
			require((trace.m_phase == phase::draw || trace.m_phase == phase::resize || trace.m_destroyed) && fence == trace.m_host->m_fence.Get() &&
				value == ++trace.m_hosts, "host Signal");
			break;
		}
		completed(fence, value - 1);
		checked(queue->Signal(fence, value), "native Signal");
		cover("Signal");
		completed(fence, value);
		log("%s Signal=S_OK fence=%p completed=%llu\n", label(kind), fence, value);
		if (trace.m_destroyed)
			trace.m_proof.Reset();
		return S_OK;
	}

	void wait(ID3D12Fence* fence, UINT64 value) noexcept {
		require(trace.m_stage == stage::signalled && fence == trace.m_upload && value == trace.m_uploads + trace.m_flushes,
			"upload wait");
		completed(fence, value);
		trace.m_stage = trace.m_flushes || trace.m_slot == UINT_MAX ? stage::idle : stage::waited;
		log("wait completed=%llu\n", value);
	}

	void publish(ID3D12Resource* destination, UINT slot, D3D12_CPU_DESCRIPTOR_HANDLE cpu) noexcept {
		const auto& b = *trace.m_backend;
		require(trace.m_stage == stage::waited && destination == trace.m_destination && slot == trace.m_slot &&
			slot == trace.m_published && slot < 4 && !b.textures[slot] && b.srv_heap.Get() == trace.m_heap &&
			cpu.ptr == trace.m_heap->GetCPUDescriptorHandleForHeapStart().ptr + SIZE_T(slot) * b.srv_descriptor_size, "publish SRV");
		trace.m_stage = stage::srv;
	}

	D3D12_GPU_DESCRIPTOR_HANDLE bind(UINT slot, D3D12_GPU_DESCRIPTOR_HANDLE gpu) noexcept {
		require(trace.m_backend->frame_target && slot < trace.m_backend->textures.size() && gpu.ptr == descriptor(slot), "bound descriptor");
		if (slot == 2) {
			require(!trace.m_prior_srv || gpu.ptr == trace.m_prior_srv, "prior descriptor");
			trace.m_prior_srv = gpu.ptr;
		}
		return gpu;
	}

	void commit(ID3D12Resource* destination, UINT slot) noexcept {
		require(trace.m_stage == stage::srv && destination == trace.m_destination && slot == trace.m_slot &&
			slot == trace.m_published && slot < 4 && !trace.m_backend->textures[slot], "publish texture");
		trace.m_textures[trace.m_published++] = destination;
		trace.m_stage = stage::idle;
		log("SRV and texture slot=%u resource=%p\n", slot, destination);
	}

	void destroy(c_dx12_backend& b) noexcept {
		require(trace.m_phase == phase::teardown && !trace.m_destroyed && trace.m_backend == &b && b.shut_down &&
			b.upload_fence.Get() == trace.m_upload && b.upload_fence_value == trace.m_uploads + trace.m_flushes &&
			trace.m_flushes == trace.m_expected_flushes && trace.m_stage == stage::idle && b.textures.empty() &&
			!b.upload_event && !b.recording && !b.frame_target && !trace.m_allocations, "backend teardown");
		latch();
		completed(b.upload_fence.Get(), trace.m_uploads + trace.m_flushes);
		trace.m_destroyed = true;
		if (trace.m_poisoned)
			return;
		trace.m_list.Reset();
		trace.m_allocator.Reset();
	}

	static void read_pixels(UINT draws) {
		auto& host = *trace.m_host;
		trace.m_phase = phase::draw;
		const auto pixels = host.readback();
		const auto width = host.m_desc.Width;
		require((width == 96 || width == 112) && host.m_desc.Height == 64 && pixels.size() == width * 64, "size");
		for (size_t y = 0; y < 64; ++y) {
			for (size_t x = 0; x < width; ++x) {
				rgba expected{ 0, 81, 0, 156 };
				if (y >= 12 && y < 28) {
					if (draws && x >= 8 && x < 32)
						expected = trace.m_epoch == 1 ? seed_pixel : test_pixel;
					if (draws == 2 && x >= 40 && x < 64)
						expected = test_pixel;
				}
				require(pixels[y * width + x] == expected, "pixel mismatch");
			}
		}
		diagnostics();
		log("readback exact=%ux64 draws=%u debug=clean\n", width, draws);
	}

	static void draw(image_handle image = {}) {
		auto& host = *trace.m_host;
		trace.m_phase = phase::draw;
		host.clear();
		render->begin_frame();
		render->draw_image(trace.m_prior, { 8, 12 }, { 24, 16 });
		if (image)
			render->draw_image(image, { 40, 12 }, { 24, 16 });
		render->end_frame();
		const auto& result = trace.m_backend->frame_result();
		s_frame_stats stats{};
		require(render->get_frame_stats(stats) && stats.m_frame_id == trace.m_frames && stats.m_submitted &&
			!stats.m_abandoned && !stats.m_skipped && !stats.m_presented && stats.m_draw_calls == (image ? 2u : 1u) &&
			result.m_attempt == trace.m_frames && result.m_slot == 0 && result.m_recording == frame_recording::closed &&
			result.m_issued && !result.m_signal_error && !result.terminal() && result.m_present == frame_present::external, "frame");
		read_pixels(static_cast<UINT>(stats.m_draw_calls));
	}

	static void attach(c_gpu_fixture& host) {
		host.attach();
		require(trace.m_backend && trace.m_backend == s_backend_access::get(render.get()) && trace.m_uploads == 4 &&
			trace.m_backend->frame_resources.size() == 2 && host.m_swapchain->GetCurrentBackBufferIndex() == 0, "startup");
		resources(0);
		trace.m_frame = trace.m_backend->frame_resources[0].fence.Get();
		require(trace.m_frame && trace.m_frame != trace.m_upload && trace.m_frame != trace.m_proof.Get() &&
			trace.m_frame != host.m_fence.Get(), "distinct frame");
		trace.m_phase = phase::seed;
		trace.m_prior = render->load_image((trace.m_epoch == 1 ? seed_pixel : test_pixel).data(), 1, 1);
		resources(1);
		trace.m_candidate = s_backend_access::resources(*render).candidate<image_handle>();
		render->set_frame_stats(true);
		draw();
		require(trace.m_prior_srv, "prior image was not bound");
	}

#ifdef FGUI_UPLOAD_CANDIDATE
	static void recover(c_gpu_fixture& host) {
		require(trace.m_destroyed && !render && !window && trace.m_list && trace.m_allocator && trace.m_proof &&
			trace.m_poisoned && trace.m_epoch == 1, "detach");
		diagnostics();
		cover("detach");
		const auto old = trace.m_prior;
		s_trace next{ trace.m_name, fault::healthy, &host };
		next.m_epoch = 2;
		next.m_hosts = trace.m_hosts;
		next.m_marker = trace.m_marker;
		next.m_proof = std::move(trace.m_proof);
		next.m_list = std::move(trace.m_list);
		next.m_allocator = std::move(trace.m_allocator);
		trace = std::move(next);
		attach(host);
		require(trace.m_prior != old && !render->is_valid(old) && trace.m_uploads == 5 && trace.m_frames == 1 &&
			trace.m_calls == 3 && !trace.m_injected && !trace.m_reports, "fresh renderer");
		trace.m_phase = phase::teardown;
		trace.m_expected_flushes = 2;
		host.finish();
		require(trace.m_destroyed && !trace.m_proof && !trace.m_allocator && !trace.m_list && !render && !window, "recovery teardown");
		log("UPLOAD case=%s result=verified epoch=2 fresh_image=1 teardown=clean\n", trace.m_name);
	}

	// A stream write must not be able to interrupt cleanup or the public return.
	class c_throwing_sink : public std::streambuf {
		std::streambuf* m_previous = std::cerr.rdbuf(this);
		std::ios::iostate m_mask = std::cerr.exceptions();
		int_type overflow(int_type) override { throw std::runtime_error("diagnostic stream write"); }
	public:
		c_throwing_sink() { std::cerr.exceptions(std::ios::badbit | std::ios::failbit); }
		~c_throwing_sink() override {
			std::cerr.exceptions(std::ios::goodbit);
			std::cerr.rdbuf(m_previous);
			std::cerr.exceptions(m_mask);
		}
	};

	static image_handle load() {
		c_throwing_sink sink;
		const auto calls = trace.m_calls;
		const auto image = render->load_image(test_pixel.data(), 1, 1);
		require(std::cerr.good() && trace.m_calls == calls + 1, "image request or damaged diagnostic stream");
		return image;
	}

	static void retry() {
		trace.m_phase = phase::retry;
		const auto& table = s_backend_access::resources(*render);
		const auto candidate = table.candidate<image_handle>();
		require(trace.m_poisoned && candidate && load() == image_handle{} && table.candidate<image_handle>() == candidate &&
			!table.resolve(candidate) && !trace.m_allocations && trace.m_stage == stage::idle, "poisoned image retry");
		resources(1 - trace.m_frees);
	}

	static void atlas(bool cached) {
		trace.m_phase = phase::font;
		const auto& table = s_backend_access::resources(*render);
		const auto candidate = table.candidate<font_handle>();
		const auto calls = trace.m_calls, events = trace.m_maps;
		const auto font = render->get_font(L"Verdana", 16);
		require(candidate && font == font_handle{} && !render->is_valid(font) && !table.resolve(candidate) &&
			table.candidate<font_handle>() == candidate && trace.m_calls == calls + (cached ? 0u : 1u) &&
			trace.m_maps == events + (cached ? 0u : 2u), "uncached atlas or rollback");
		resources(1 - trace.m_frees);
		log("font handle=empty cached=%u live=0 pending=0\n", unsigned(cached));
	}

	static void begin(UINT attempt, bool stats, bool restart = false) {
		trace.m_phase = restart ? phase::discard : phase::draw;
		if (!restart)
			trace.m_host->clear();
		input.add_scroll(1);
		render->set_frame_stats(stats);
		render->begin_frame();
		const auto& b = *trace.m_backend;
		const auto& frame = b.frame_result();
		trace.m_target = b.frame_target.Get();
		require(trace.m_target && frame.m_attempt == attempt && frame.m_slot == 0 && !frame.m_issued &&
			frame.m_recording == frame_recording::recording && input.get_frame() == attempt - 1 && input.state().scroll_delta == 1,
			"open frame");
		resources(1);
		render->draw_image(trace.m_prior, { 8, 12 }, { 24, 16 });
		log("open attempt=%u stats=%u input=1\n", attempt, unsigned(stats));
	}

	static void drained(UINT attempt, bool discard) {
		const auto& b = *trace.m_backend;
		const auto& frame = b.frame_result();
		trace.m_target = nullptr;
		require(frame.m_attempt == attempt && frame.m_slot == 0 && frame.m_issued != discard && !frame.m_signal_error &&
			!frame.m_finish_error && !frame.m_reset_error && !frame.m_present_hr && !frame.terminal() &&
			frame.m_recording == (discard ? frame_recording::discarded : frame_recording::closed) &&
			frame.m_present == (discard ? frame_present::not_attempted : frame_present::external) &&
			input.get_frame() == attempt && !input.state().scroll_delta && b.frame_resources[0].fence_value == trace.m_frames,
			"frame drain");
		completed(trace.m_frame, trace.m_frames);
		s_frame_stats stats{};
		if (attempt == 2)
			require(!render->get_frame_stats(stats), "stats off");
		else
			require(render->get_frame_stats(stats) && stats.m_frame_id == attempt && stats.m_abandoned == discard &&
				stats.m_submitted != discard && !stats.m_skipped && !stats.m_presented && stats.m_draw_calls == (discard ? 0u : 1u),
				"stats on");
		resources(1);
		log("drain attempt=%u discard=%u input=0\n", attempt, unsigned(discard));
		read_pixels(discard ? 0 : 1);
	}

	static void stopped(c_gpu_fixture& host) {
		retry();
		prior();
		trace.m_phase = phase::draw;
		render->end_frame();
		drained(2, false);
		trace.m_phase = phase::drain;
		++trace.m_expected_flushes;
		render->wait_for_gpu();
		require(trace.m_flushes == 1 && initialize(4, host.m_swapchain.Get(), host.m_queue.Get()) &&
			s_backend_access::get(render.get()) == trace.m_backend && is_window_alive() && !is_device_lost(), "active binding");
		log("active epoch=1 unchanged\n");
		retry();
		atlas(false);
		atlas(true);

		begin(3, true);
		retry();
		trace.m_phase = phase::discard;
		render->abandon_frame();
		drained(3, true);
		begin(4, true);
		retry();
		// The forgotten CPU list must not be replayed by the replacement frame.
		render->draw_image(trace.m_prior, { 40, 12 }, { 24, 16 });
		begin(5, true, true);
		s_frame_stats stats{};
		require(render->get_frame_stats(stats) && stats.m_frame_id == 4 && stats.m_abandoned && !stats.m_submitted &&
			!stats.m_draw_calls && trace.m_frames == 2, "forgotten frame");
		read_pixels(0);
		render->end_frame();
		drained(5, false);

		trace.m_phase = phase::resize;
		++trace.m_expected_flushes;
		release_swapchain_buffers();
		require(trace.m_flushes == 2 && !trace.m_backend->targets_ready, "release");
		host.resize(112, 64, 2, DXGI_FORMAT_R8G8B8A8_UNORM);
		++trace.m_expected_flushes;
		require(recreate_swapchain_buffers() && trace.m_flushes == 3 && window->width == 112 && window->height == 64 &&
			trace.m_backend->width == 112 && trace.m_backend->height == 64, "resize");
		retry();
		begin(6, true);
		render->end_frame();
		drained(6, false);

		trace.m_phase = phase::unload;
		++trace.m_expected_flushes;
		render->unload_image(trace.m_prior);
		trace.m_textures[2] = nullptr;
		++trace.m_frees;
		require(trace.m_flushes == 4 && !render->is_valid(trace.m_prior), "image unload");
		resources(0);
		retry();
		atlas(false);
		require(trace.m_uploads == 5 && trace.m_frames == 4 && trace.m_maps == 4, "stopped coverage");
		trace.m_phase = phase::teardown;
		trace.m_expected_flushes += 2;
		host.detach();
		recover(host);
	}
#endif

	static void run(c_gpu_fixture& host) {
		require(host.m_layer && host.m_debug && host.m_queue && host.m_queue->GetDesc().Type == D3D12_COMMAND_LIST_TYPE_DIRECT,
			"WARP DIRECT");
		ComPtr<ID3D12Device> device;
		checked(host.m_queue->GetDevice(IID_PPV_ARGS(&device)), "queue device");
		require(device == host.m_dx12, "originating device");
		device.Reset();
		checked(host.m_dx12->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&trace.m_proof)), "proof fence");
		require(trace.m_proof != host.m_fence, "distinct proof");
#ifdef FGUI_UPLOAD_CANDIDATE
		if (trace.m_fail_at < 5) {
			trace.m_expected_flushes = 1;
			cover("startup");
			require(!initialize(4, host.m_swapchain.Get(), host.m_queue.Get()), "startup unexpectedly succeeded");
			require(trace.m_destroyed && !render && !window && trace.m_uploads + 1 == trace.m_fail_at &&
				trace.m_injected && trace.m_poisoned && trace.m_published == (trace.m_fail_at == 4 ? 1u : 0u), "startup unwind");
			log("startup rejected ordinal=%u published=0\n", trace.m_fail_at);
			recover(host);
			return;
		}
#endif
		attach(host);
		cover("preflight");
		prior();
		log("armed case=%s DIRECT upload=5 frame=1 host=2 live=1 free_slot=3\n", trace.m_name);
#ifdef FGUI_UPLOAD_CANDIDATE
		if (trace.m_fault == fault::healthy) {
			require(render->load_image(test_pixel.data(), 0, 1) == image_handle{} && trace.m_calls == 3 &&
				trace.m_stage == stage::idle && !trace.m_allocations, "pre-record rejection");
			prior();
			log("validation rejected pair=healthy\n");
		} else if (trace.m_fault != fault::update_only) {
			begin(2, false);
		}
		trace.m_phase = phase::exercise;
		auto image = load();
		require(trace.m_reports == (trace.m_fault == fault::healthy ? 0u : trace.m_fault == fault::cleanup_close ? 2u : 1u),
			"diagnostic count");
		log("throwing cerr intact reports=%u\n", trace.m_reports);
#else
		trace.m_phase = phase::exercise;
		auto image = render->load_image(test_pixel.data(), 1, 1);
#endif
		if (trace.m_fault != fault::healthy) {
			require(trace.m_injected && trace.m_stage == stage::rejected && image == image_handle{} && !render->is_valid(image) &&
				trace.m_poisoned == (trace.m_fault != fault::update_only), "failed load_image");
			prior();
			diagnostics();
			log("rejected handle=empty candidate=unchanged live=1 pending=0 executed=0 signal=0 wait=0 srv=0 texture=0\n");
			trace.m_phase = phase::retry;
			trace.m_stage = stage::idle;
#ifdef FGUI_UPLOAD_CANDIDATE
			if (trace.m_poisoned) {
				stopped(host);
				return;
			}
#endif
			image = render->load_image(test_pixel.data(), 1, 1);
		}
		require(!trace.m_poisoned && image == trace.m_candidate && render->is_valid(image) &&
			s_backend_access::resources(*render).resolve(image) == 3 && trace.m_uploads == 6, "successful image");
		resources(2);
		draw(image);
		resources(2);
		require(trace.m_frames == 2 && trace.m_hosts == 4, "draw coverage");
		trace.m_phase = phase::teardown;
		trace.m_expected_flushes = 2;
		host.finish();
		require(trace.m_destroyed && !trace.m_proof && !render && !window && trace.m_hosts == 5, "teardown");
		log("UPLOAD case=%s result=verified live=2 draws=2 teardown=clean\n", trace.m_name);
	}

	static void exercise(const char* name, fault site, UINT ordinal = 6) {
		c_gpu_watchdog watchdog("upload");
		c_gpu_fixture host(gpu_api::dx12);
		trace = { name, site, &host };
		trace.m_fail_at = ordinal;
		try {
			run(host);
		} catch (...) {
			stop("unexpected unwind");
		}
	}
}

using namespace fgui::tests::upload_probe;

#define UPLOAD_CASE(name) FGUI_TEST(name) { exercise(#name, fault::name); }
UPLOAD_CASE(healthy)
UPLOAD_CASE(update_only)
UPLOAD_CASE(allocator_reset)
UPLOAD_CASE(list_reset)
UPLOAD_CASE(normal_close)
UPLOAD_CASE(cleanup_close)
#ifdef FGUI_UPLOAD_CANDIDATE
FGUI_TEST(startup_vb) { exercise("startup_vb", fault::allocator_reset, 1); }
FGUI_TEST(startup_ib) { exercise("startup_ib", fault::normal_close, 2); }
FGUI_TEST(startup_white) { exercise("startup_white", fault::list_reset, 3); }
FGUI_TEST(startup_transparent) { exercise("startup_transparent", fault::cleanup_close, 4); }
#endif
