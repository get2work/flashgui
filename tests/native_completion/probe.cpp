#include "probe.h"
#include "dx12_backend.h"
#include "gpu_fixture.h"
#include "gpu_watchdog.h"
#include "resources.h"
#include "test.h"
#include <flashgui.h>
#include <cstdio>
#include <cstdlib>
#include <tuple>

static_assert(sizeof(void*) == 8);

namespace fgui::tests::completion_probe {
	enum class target { frame, slot, upload, explicit_wait, recreate };
	enum class fault { healthy, signal, registration, wait, early, removed };
	enum class phase { startup, seed, exercise, retry, release, shutdown };

	struct s_point {
		ID3D12Fence* m_fence = nullptr;
		HANDLE m_event = nullptr;
		UINT64 m_value = 0;
	};

	struct s_trace {
		const char* m_name;
		target m_target;
		fault m_fault;
		c_gpu_fixture* m_host;
		FILE* m_log = nullptr;
		phase m_phase = phase::startup;
		c_dx12_backend* m_backend = nullptr;
		ComPtr<ID3D12Fence> m_physical;
		UINT64 m_marker = 0, m_next_upload = 0;
		UINT m_index = UINT_MAX;
		s_point m_frame, m_upload;
		ID3D12CommandList* m_closed = nullptr;
		issue m_kind = issue::host;
		s_upload_guard* m_guard = nullptr;
		UINT m_uploads = 0, m_flushes = 0, m_events = 0;
		UINT m_acquires = 0, m_resets = 0, m_draws = 0, m_frames = 0;
		UINT m_reads = 0, m_registrations = 0, m_wakes = 0;
		bool m_issued = false, m_injected = false, m_skipped = false, m_diagnostic = false;
		bool m_release = false, m_resized = false, m_recreated = false;
		bool m_shutdown = false, m_destructed = false;
	};

	static s_trace trace{};

	[[noreturn]] void stop(const char* site) noexcept {
		std::fprintf(stderr, "UNSAFE case=%s site=%s\n", trace.m_name, site);
		std::fflush(nullptr);
		std::_Exit(1);
	}

	static void require(bool ok, const char* site) noexcept {
		if (!ok)
			stop(site);
	}

	template<typename... args>
	static void log(const char* format, args... values) noexcept {
		require(std::fprintf(trace.m_log, format, values...) > 0 && !std::fflush(trace.m_log), "trace");
	}

	static HRESULT checked(HRESULT hr, const char* site) noexcept {
		if (hr != S_OK) {
			std::fprintf(stderr, "HRESULT=0x%08lx\n", static_cast<unsigned long>(hr));
			stop(site);
		}
		return hr;
	}

	static void diagnostics() noexcept {
		try {
			trace.m_host->check_device();
			trace.m_host->check_dxgi();
		} catch (...) {
			stop("debug queues");
		}
	}

	// This fence never belongs to the renderer or to the fixture's own host waits.
	static void cover(const char* site) noexcept {
		auto& host = *trace.m_host;
		auto* fence = trace.m_physical.Get();
		require(fence && host.m_queue && host.m_dx12 && trace.m_marker < UINT64_MAX - 1, site);
		checked(host.m_queue->Signal(fence, ++trace.m_marker), "physical Signal");
		const auto start = GetTickCount64();
		while (fence->GetCompletedValue() < trace.m_marker) {
			require(GetTickCount64() - start < 10000, "physical timeout");
			Sleep(1);
		}
		const auto done = fence->GetCompletedValue();
		require(done == trace.m_marker, "physical completion");
		checked(host.m_dx12->GetDeviceRemovedReason(), site);
		log("physical site=%s queue=%p fence=%p Signal=S_OK need=%llu done=%llu device=S_OK\n",
			site, host.m_queue.Get(), fence, trace.m_marker, done);
	}

	static void actual(const s_point& point) noexcept {
		require(point.m_fence && point.m_fence != trace.m_physical.Get() && point.m_value != UINT64_MAX &&
			point.m_fence->GetCompletedValue() == point.m_value, "real fence mismatch");
		checked(trace.m_host->m_dx12->GetDeviceRemovedReason(), "actual device");
	}

	static auto& slot() noexcept {
		auto& b = *trace.m_backend;
		require(trace.m_index < b.frame_resources.size() && b.frame_index == trace.m_index &&
			b.swapchain->GetCurrentBackBufferIndex() == trace.m_index, "same slot");
		return b.frame_resources[trace.m_index];
	}

	// No observer-held references to renderer objects. Compare through retry and up to shutdown release.
	static auto identities() noexcept {
		const auto& b = *trace.m_backend;
		const auto& fr = slot();
		const auto& sample = b.sample_at(trace.m_index);
		require(b.hooked && !b.device_lost && !b.shut_down && b.swapchain == trace.m_host->m_swapchain.Get() &&
			b.device == trace.m_host->m_dx12 && b.cmd_queue == trace.m_host->m_queue && b.back_buffers.empty() &&
			b.textures.size() == b.max_textures && b.textures[0] && b.textures[1] && !b.freed_textures &&
			fr.command_allocator && fr.command_list && fr.upload_heap && fr.upload_ptr && fr.retired_heaps.empty() &&
			fr.fence.Get() == trace.m_frame.m_fence && fr.fence_value == trace.m_frame.m_value &&
			fr.fence_event == trace.m_frame.m_event && b.upload_fence.Get() == trace.m_upload.m_fence &&
			b.upload_event == trace.m_upload.m_event && b.upload_fence_value == trace.m_upload.m_value, "backend ownership");
		DWORD flags = 0;
		require(GetHandleInformation(fr.fence_event, &flags) && GetHandleInformation(b.upload_event, &flags), "event lifetime");
		log("slot=%u allocator=%p list=%p fence=%p:%llu event=%p heap=%p map=%p cursor=%zu retired=0 "
			"rtv=%p srv=%p white=%p transparent=%p pso=%p root=%p vb=%p ib=%p upload=%p:%llu event=%p allocator=%p list=%p "
			"sample=%p readback=%p tag=%llu:%llu id=%llu\n", trace.m_index, fr.command_allocator.Get(), fr.command_list.Get(),
			fr.fence.Get(), fr.fence_value, HANDLE(fr.fence_event), fr.upload_heap.Get(), fr.upload_ptr, fr.upload_cursor,
			b.rtv_heap.Get(), b.srv_heap.Get(), b.textures[0].Get(), b.textures[1].Get(), b.pso_triangle.Get(), b.root_sig.Get(),
			b.quad_vb.Get(), b.quad_ib.Get(), b.upload_fence.Get(), b.upload_fence_value, HANDLE(b.upload_event),
			b.upload_allocator.Get(), b.upload_list.Get(), sample.m_heap.Get(), sample.m_readback.Get(), sample.m_fence_value,
			sample.m_next_upload, sample.m_frame_id);
		return std::make_tuple(fr.command_allocator.Get(), fr.command_list.Get(), fr.upload_heap.Get(), fr.upload_ptr,
			fr.upload_cursor, b.rtv_heap.Get(), b.srv_heap.Get(), b.textures[0].Get(), b.textures[1].Get(), b.pso_triangle.Get(),
			b.root_sig.Get(), b.quad_vb.Get(), b.quad_ib.Get(), b.upload_allocator.Get(), b.upload_list.Get(),
			sample.m_heap.Get(), sample.m_readback.Get(), sample.m_ticks, sample.m_fence.Get());
	}

	static decltype(identities()) seed;

	static void retained() noexcept {
		require(identities() == seed, "changed dependencies");
		const auto& sample = trace.m_backend->sample_at(trace.m_index);
		require(sample.m_heap && sample.m_readback && sample.m_ticks && sample.m_fence.Get() == trace.m_frame.m_fence &&
			sample.m_fence_value == trace.m_frames && sample.m_frame_id == (trace.m_frames == trace.m_frame.m_value ?
			trace.m_frames : 0) && sample.m_next_upload == trace.m_next_upload, "sample retention");
		actual(trace.m_frame);
		actual(trace.m_upload);
	}

	static bool failed_call() noexcept {
		return trace.m_fault == fault::signal || trace.m_fault == fault::registration;
	}

	void diagnostic(HRESULT hr, const char* action, bool sent) noexcept {
		const bool frame = trace.m_target == target::frame || trace.m_target == target::slot;
		const char* expected = trace.m_fault == fault::registration ?
			(frame ? "wait for the frame fence" : "wait for the upload fence") :
			(frame ? "signal the frame fence" : trace.m_target == target::upload ? "signal the upload fence" : "signal the flush fence");
		require(trace.m_injected && !trace.m_diagnostic && failed_call() && hr == E_FAIL && sent &&
			std::string_view(action) == expected, "backend diagnostic");
		trace.m_diagnostic = true;
	}

	static void report(const char* boundary = nullptr) noexcept {
		require(trace.m_diagnostic == failed_call(), "missing diagnostic");
		require(trace.m_injected == (trace.m_fault != fault::healthy) && !trace.m_issued && !trace.m_closed &&
			(trace.m_injected ? trace.m_skipped == !boundary : !boundary), "outcome");
		const char* observed = !trace.m_injected ? "complete" : trace.m_fault == fault::removed ? "sentinel" : "unknown";
		const char* result = !boundary ? "verified" : failed_call() ? "ignored" : "false_success";
		log("case=%s observed=%s result=%s boundary=%s markers=%llu\n", trace.m_name, observed, result,
			boundary ? boundary : "none", trace.m_marker);
		require(!std::fclose(trace.m_log), "close trace");
		require(std::printf("COMPLETION case=%s injected=%d physical=1 observed=%s result=%s boundary=%s\n",
			trace.m_name, int(trace.m_injected), observed, result, boundary ? boundary : "none") > 0 &&
			!std::fflush(nullptr), "marker");
	}

	[[noreturn]] static void boundary(const char* site) noexcept {
		require(trace.m_injected && !trace.m_skipped && !trace.m_backend->frame_result().terminal(), "unexpected boundary");
		retained();
		cover(site);
		diagnostics();
		report(site);
		std::_Exit(42);
	}

	static void inject() noexcept {
		require(!trace.m_injected && trace.m_phase == phase::exercise && trace.m_fault != fault::healthy, "injection");
		require(trace.m_marker && trace.m_physical->GetCompletedValue() == trace.m_marker, "pre-injection physical proof");
		actual(trace.m_frame);
		actual(trace.m_upload);
		trace.m_injected = true;
		require(std::printf("INJECT case=%s\n", trace.m_name) > 0 && !std::fflush(stdout), "injection marker");
	}

	HRESULT close(issue kind, ID3D12GraphicsCommandList* list) noexcept {
		require(list && !trace.m_closed && !trace.m_issued && !trace.m_injected, "Close order");
		checked(list->Close(), "Close");
		trace.m_kind = kind;
		trace.m_closed = list;
		log("Close=S_OK kind=%d list=%p\n", int(kind), list);
		return S_OK;
	}

	void execute(issue kind, ID3D12CommandQueue* queue, ID3D12CommandList** lists) noexcept {
		require(queue == trace.m_host->m_queue.Get() && trace.m_kind == kind && trace.m_closed &&
			trace.m_closed == lists[0] && !trace.m_issued && !trace.m_injected, "Execute identity");
		if (kind == issue::upload) {
			require(trace.m_guard && lists[0] == trace.m_backend->upload_list.Get(), "upload Execute");
			++trace.m_uploads;
		} else if (kind == issue::frame) {
			require(lists[0] == slot().command_list.Get() && trace.m_draws == trace.m_frames + 1 &&
				trace.m_backend->frame_target && slot().upload_cursor, "frame Execute");
			++trace.m_frames;
			trace.m_next_upload = trace.m_upload.m_value + 1;
		}
		queue->ExecuteCommandLists(1, lists);
		cover(kind == issue::host ? "host-Execute" : kind == issue::upload ? "upload-Execute" : "frame-Execute");
		trace.m_closed = nullptr;
		trace.m_issued = true;
	}

	HRESULT host_signal(const char* operation, UINT64 value) noexcept {
		auto& host = *trace.m_host;
		const bool shutdown = trace.m_phase == phase::shutdown;
		require((!trace.m_injected || trace.m_skipped) && (trace.m_issued ? trace.m_kind == issue::host :
			shutdown || trace.m_phase == phase::release) && value && value < UINT64_MAX, "host signal order");
		checked(host.m_queue->Signal(host.m_fence.Get(), value), "host Signal");
		cover(operation);
		actual({ host.m_fence.Get(), nullptr, value });
		trace.m_issued = false;
		if (shutdown) {
			require(trace.m_destructed, "host teardown");
			trace.m_physical.Reset();
		}
		return S_OK;
	}

	void resize(UINT count, UINT width, UINT height, DXGI_FORMAT format) noexcept {
		require(trace.m_phase == phase::release && trace.m_release && !trace.m_resized && !trace.m_injected &&
			!trace.m_backend->targets_ready && count == 2, "host resize");
		checked(trace.m_host->m_swapchain->ResizeBuffers(count, width, height, format, 0), "host ResizeBuffers");
		cover("ResizeBuffers");
		trace.m_resized = true;
	}

	static bool armed(issue kind) noexcept {
		if (trace.m_phase != phase::exercise || trace.m_fault == fault::healthy)
			return false;
		if (kind == issue::frame)
			return trace.m_target == target::frame;
		if (kind == issue::upload)
			return trace.m_target == target::upload;
		return trace.m_target == target::explicit_wait || trace.m_target == target::recreate;
	}

	HRESULT signal(issue kind, ID3D12CommandQueue* queue, ID3D12Fence* fence, UINT64 old) noexcept {
		auto& point = kind == issue::frame ? trace.m_frame : trace.m_upload;
		require(queue == trace.m_host->m_queue.Get() && fence == point.m_fence && old == point.m_value &&
			old < UINT64_MAX - 1 && (!trace.m_injected || trace.m_skipped) && !trace.m_closed, "Signal identity");
		if (kind == issue::flush) {
			require(!trace.m_issued && !trace.m_guard && (trace.m_phase == phase::release || trace.m_phase == phase::shutdown ||
				(trace.m_phase == phase::exercise && (trace.m_target == target::explicit_wait || trace.m_target == target::recreate))),
				"flush order");
			++trace.m_flushes;
		} else {
			require(trace.m_issued && trace.m_kind == kind, "Signal after Execute");
			trace.m_issued = false;
		}
		trace.m_reads = trace.m_registrations = trace.m_wakes = 0;
		actual(point);
		if (armed(kind) && trace.m_fault == fault::signal) {
			inject();
			log("synthetic Signal=E_FAIL kind=%d fence=%p real=%llu requested=%llu\n", int(kind), fence, old, old + 1);
			return E_FAIL;
		}
		checked(queue->Signal(fence, old + 1), "backend Signal");
		cover(kind == issue::frame ? "frame-Signal" : kind == issue::upload ? "upload-Signal" : "flush-Signal");
		++point.m_value;
		actual(point);
		log("real Signal=S_OK fence=%p done=%llu\n", fence, point.m_value);
		return S_OK;
	}

	static bool simulated(bool frame) noexcept {
		return frame ? (trace.m_phase == phase::exercise && trace.m_target == target::slot && trace.m_fault != fault::healthy) :
			armed(trace.m_target == target::upload ? issue::upload : issue::flush);
	}

	UINT64 read(ID3D12Fence* fence, UINT64 value, HANDLE event) noexcept {
		const bool frame = fence == trace.m_frame.m_fence;
		const auto& point = frame ? trace.m_frame : trace.m_upload;
		require(point.m_fence == fence && point.m_event == event && event && point.m_value == value &&
			!trace.m_issued && !trace.m_reads++, "wait identity");
		actual(point);
		const bool substitute = simulated(frame);
		if (substitute) {
			require(value && trace.m_fault != fault::signal, "wait on unsignaled value");
			inject();
		}
		const UINT64 shown = !substitute ? value : trace.m_fault == fault::removed ? UINT64_MAX : value - 1;
		log("read fence=%p event=%p target=%llu real=%llu synthetic=%d shown=%llu\n", fence, event, value, value, int(substitute), shown);
		return shown;
	}

	HRESULT registration(ID3D12Fence* fence, UINT64 value, HANDLE event) noexcept {
		const auto& point = trace.m_target == target::slot ? trace.m_frame : trace.m_upload;
		require(trace.m_injected && trace.m_reads == 1 && !trace.m_registrations++ && trace.m_fault != fault::removed &&
			point.m_event == event && point.m_fence == fence && value == point.m_value && value, "event registration");
		actual(point);
		const bool fail = trace.m_fault == fault::registration;
		log("synthetic SetEventOnCompletion=%s armed=0 event=%p shown=%llu\n", fail ? "E_FAIL" : "S_OK", event, value - 1);
		return fail ? E_FAIL : S_OK;
	}

	DWORD wake(HANDLE event) noexcept {
		const auto& point = trace.m_target == target::slot ? trace.m_frame : trace.m_upload;
		require(trace.m_injected && point.m_event == event && trace.m_registrations == 1 && !trace.m_wakes++ &&
			(trace.m_fault == fault::wait || trace.m_fault == fault::early), "event wait");
		actual(point);
		const DWORD result = trace.m_fault == fault::wait ? WAIT_FAILED : WAIT_OBJECT_0;
		log("synthetic wake=%lu event=%p real=%llu still_incomplete=%llu\n", result, event, point.m_value, point.m_value - 1);
		return result;
	}

	static void outcome(bool success, bool substitute) noexcept {
		const auto f = substitute ? trace.m_fault : fault::healthy;
		require((!substitute || trace.m_injected) && success == !(substitute && failed_call()) &&
			trace.m_reads == UINT(f != fault::signal) && trace.m_registrations == UINT(f == fault::registration ||
			f == fault::early || f == fault::wait) && trace.m_wakes == UINT(f == fault::early || f == fault::wait), "wait outcome");
		log("backend success=%d reads=%u registrations=%u wakes=%u\n", int(success), trace.m_reads, trace.m_registrations, trace.m_wakes);
	}

	void acquire() noexcept {
		const auto& b = *trace.m_backend;
		const auto& result = b.frame_result();
		require(!b.frame_target && !b.recording && result.m_attempt == ++trace.m_acquires && !result.m_issued &&
			result.m_recording == frame_recording::skipped && b.targets_ready, "acquire state");
		if (trace.m_frames)
			retained();
		if (trace.m_injected) {
			require(trace.m_phase == phase::retry && trace.m_target == target::frame && trace.m_frames == 2 &&
				trace.m_acquires == 3 && trace.m_frame.m_value == 1 && !trace.m_flushes, "failed Signal retry");
			boundary("reacquire");
		}
		trace.m_reads = trace.m_registrations = trace.m_wakes = 0;
	}

	HRESULT waited(const s_frame_resource& fr, HRESULT hr) noexcept {
		require(&fr == &slot() && trace.m_backend->frame_target && (hr == S_OK || hr == E_FAIL), "slot wait");
		outcome(hr == S_OK, simulated(true));
		return hr;
	}

	void reset(const s_frame_resource& fr) noexcept {
		require(&fr == &slot() && trace.m_reads == 1 && trace.m_acquires == trace.m_resets + 1 &&
			trace.m_backend->frame_result().m_slot == trace.m_index, "reset entry");
		if (trace.m_injected) {
			require(simulated(true) && !failed_call() && trace.m_resets == 1 && trace.m_frames == 1, "slot reset");
			boundary("reset");
		}
		actual(trace.m_frame);
		++trace.m_resets;
	}

	void draw(ID3D12GraphicsCommandList* list, UINT texture, UINT count) noexcept {
		require(list == slot().command_list.Get() && count == 1 && trace.m_draws + 1 == trace.m_resets &&
			texture == (trace.m_uploads == 5 ? 2u : 0u) && !trace.m_injected, "DrawIndexedInstanced");
		++trace.m_draws;
		log("DrawIndexedInstanced slot=%u list=%p target=%p texture=%u resource=%p\n", trace.m_index, list,
			trace.m_backend->frame_target.Get(), texture, trace.m_backend->textures[texture].Get());
	}

	void begin_upload() noexcept {
		require(!trace.m_guard && !trace.m_injected && trace.m_upload.m_value == trace.m_uploads &&
			((trace.m_phase == phase::startup && trace.m_uploads < 4) || (trace.m_phase == phase::exercise &&
			trace.m_target == target::upload && trace.m_uploads == 4)), "upload allocator reset");
		actual(trace.m_upload);
	}

	s_upload_guard::s_upload_guard(ID3D12Resource* staging, ID3D12Resource* destination, UINT slot) noexcept
		: m_staging(staging), m_destination(destination), m_slot(slot) {
		require(!trace.m_guard && staging && destination && staging != destination &&
			slot == (trace.m_uploads < 2 ? UINT_MAX : trace.m_uploads - 2), "upload owners");
		trace.m_guard = this;
		log("upload ordinal=%u slot=%u staging=%p destination=%p\n", trace.m_uploads + 1, slot, staging, destination);
	}

	bool s_upload_guard::finish(bool success) noexcept {
		const auto& b = *trace.m_backend;
		require(trace.m_guard == this && !trace.m_issued && b.upload_fence_value == trace.m_upload.m_value &&
			(m_slot == UINT_MAX || (m_slot < b.textures.size() && !b.textures[m_slot])), "upload ownership before publish");
		outcome(success, armed(issue::upload));
		actual(trace.m_upload);
		if (trace.m_injected) {
			require(trace.m_uploads == 5 && m_slot == 2 && !trace.m_flushes && m_staging && m_destination, "runtime upload");
			boundary(success ? "publish_srv" : "upload_unwind");
		}
		trace.m_guard = nullptr;
		return success;
	}

	s_upload_guard::~s_upload_guard() noexcept {
		if (trace.m_guard || trace.m_issued || trace.m_injected)
			stop("implicit upload unwind");
	}

	void targets(c_dx12_backend& b) noexcept {
		if (trace.m_phase == phase::startup) {
			require(!trace.m_backend && b.hooked && b.cmd_queue == trace.m_host->m_queue && b.device == trace.m_host->m_dx12 &&
				b.swapchain == trace.m_host->m_swapchain.Get() && b.upload_fence && b.upload_event && !b.upload_fence_value,
				"external startup");
			trace.m_backend = &b;
			trace.m_upload = { b.upload_fence.Get(), b.upload_event };
			return;
		}
		require(trace.m_backend == &b && trace.m_phase == phase::exercise && trace.m_target == target::recreate &&
			trace.m_resized && trace.m_flushes == 2 && !b.targets_ready && !trace.m_recreated, "recreate path");
		if (trace.m_injected)
			boundary("create_targets");
		require(trace.m_fault == fault::healthy, "missed recreate injection");
		trace.m_recreated = true;
	}

	void flushed(caller from, bool success) noexcept {
		require(!trace.m_backend->frame_target && trace.m_backend->back_buffers.empty(), "external release");
		outcome(success, armed(issue::flush));
		retained();
		log("flush caller=%d ordinal=%u\n", int(from), trace.m_flushes);
		if (trace.m_phase == phase::exercise) {
			if (trace.m_target == target::explicit_wait) {
				require(from == caller::wait && trace.m_flushes == 1, "explicit wait");
				if (trace.m_injected)
					boundary("wait_return");
			} else {
				require(from == caller::release && trace.m_resized && trace.m_flushes == 2, "internal recreate release");
			}
		} else if (trace.m_phase == phase::release) {
			require(from == caller::release && trace.m_flushes == 1 && success, "release before host resize");
			trace.m_release = true;
		} else {
			require(trace.m_phase == phase::shutdown && success && !trace.m_shutdown, "shutdown flush");
			const UINT count = trace.m_recreated ? 2 : trace.m_target == target::explicit_wait ? 1 : 0;
			trace.m_shutdown = from == caller::shutdown;
			require(from != caller::release && trace.m_flushes == count + 1 + UINT(trace.m_shutdown), "shutdown order");
		}
	}

	void close_event(HANDLE event) noexcept {
		require(trace.m_shutdown && trace.m_events < 3 && event && CloseHandle(event), "event release");
		log("closed event=%p\n", event);
		++trace.m_events;
	}

	void destruct(c_dx12_backend& b) noexcept {
		require(trace.m_backend == &b && b.shut_down && trace.m_shutdown && trace.m_events == 3 && !b.upload_event &&
			b.textures.empty() && !b.sample_at(trace.m_index).m_heap, "destructor");
		for (const auto& fr : b.frame_resources)
			require(!fr.upload_heap && !fr.command_allocator && !fr.command_list && !fr.fence && !fr.fence_event, "slot release");
		log("destruct events=%u flushes=%u frames=%u uploads=%u\n", trace.m_events, trace.m_flushes, trace.m_frames, trace.m_uploads);
		trace.m_destructed = true;
	}

	static void pixels_match() {
		auto& host = *trace.m_host;
		const auto data = host.readback();
		const auto& desc = host.m_desc;
		require(data.size() == size_t(desc.Width) * desc.Height, "readback size");
		for (UINT y = 0; y < desc.Height; ++y) {
			for (UINT x = 0; x < desc.Width; ++x) {
				const bool inside = x >= 8 && x < 32 && y >= 12 && y < 28;
				const rgba expected = inside ? rgba{ 255, 64, 17, 255 } : rgba{ 0, 81, 0, 156 };
				require(data[size_t(y) * desc.Width + x] == expected, "pixel mismatch");
			}
		}
		log("exact readback=%ux%u\n", desc.Width, desc.Height);
	}

	static void record(image_handle image = {}) {
		auto& b = *trace.m_backend;
		const auto prior = b.frame_result().m_attempt;
		render->begin_frame();
		if (image)
			render->draw_image(image, { 8, 12 }, { 24, 16 });
		else
			render->draw_quad({ 8, 12 }, { 24, 16 }, { 1.f, 64.f / 255, 17.f / 255, 1.f });
		render->end_frame();
		const auto result = b.frame_result();
		s_frame_stats stats{};
		require(render->get_frame_stats(stats) && stats.m_frame_id == result.m_attempt && result.m_attempt == prior + 1 &&
			!stats.m_presented && !stats.m_abandoned && !result.terminal() && !b.recording && !b.frame_target && !b.device_lost,
			"end frame");
		log("attempt=%llu slot=%u issued=%d signal_error=%ld present=%d skipped=%d resets=%u frames=%u\n", result.m_attempt,
			result.m_slot, int(result.m_issued), long(result.m_signal_error), int(result.m_present), int(stats.m_skipped),
			trace.m_resets, trace.m_frames);
		if (trace.m_injected && trace.m_target == target::slot) {
			require(trace.m_fault == fault::registration && stats.m_skipped && !stats.m_submitted && !stats.m_draw_calls &&
				!result.m_issued && result.m_slot == UINT_MAX && result.m_recording == frame_recording::skipped &&
				result.m_present == frame_present::not_attempted && trace.m_resets == 1 && trace.m_frames == 1, "slot skip");
			trace.m_skipped = true;
			return;
		}
		const bool failed = armed(issue::frame);
		require(result.m_slot == trace.m_index && result.m_issued && result.m_recording == frame_recording::closed &&
			result.m_signal_error == (failed ? E_FAIL : S_OK) && result.m_present == (failed ? frame_present::not_attempted :
			frame_present::external) && stats.m_submitted && stats.m_draw_calls == 1 && !stats.m_skipped &&
			trace.m_frames == result.m_attempt && trace.m_frame.m_value + UINT(failed) == trace.m_frames, "draw outcome");
	}

	static void run(c_gpu_fixture& host) {
		require(host.m_queue && host.m_queue->GetDesc().Type == D3D12_COMMAND_LIST_TYPE_DIRECT, "DIRECT queue");
		checked(host.m_dx12->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&trace.m_physical)), "physical fence");
		cover("startup");
		host.attach();
		require(trace.m_backend && trace.m_backend == s_backend_access::get(render.get()) && trace.m_uploads == 4 &&
			trace.m_upload.m_value == 4 && trace.m_backend->frame_resources.size() == 2, "startup uploads");
		trace.m_index = host.m_swapchain->GetCurrentBackBufferIndex();
		auto& fr = slot();
		trace.m_frame = { fr.fence.Get(), fr.fence_event };
		trace.m_phase = phase::seed;
		render->set_frame_stats(true);
		host.clear();
		record();
		seed = identities();
		retained();
		pixels_match();
		diagnostics();

		trace.m_phase = phase::exercise;
		switch (trace.m_target) {
		case target::frame:
			record();
			retained();
			trace.m_phase = phase::retry;
			record();
			break;
		case target::slot:
			record();
			break;
		case target::upload: {
			const uint8_t texel[] = { 255, 64, 17, 255 };
			const auto image = render->load_image(texel, 1, 1);
			require(!trace.m_injected && image && render->is_valid(image) && trace.m_uploads == 5, "published image");
			host.clear();
			record(image);
			pixels_match();
			break;
		}
		case target::explicit_wait:
			render->wait_for_gpu();
			require(trace.m_flushes == 1, "explicit wait missing");
			break;
		case target::recreate:
			trace.m_phase = phase::release;
			release_swapchain_buffers();
			host.resize(112, 80, 2, DXGI_FORMAT_R8G8B8A8_UNORM);
			trace.m_phase = phase::exercise;
			require(recreate_swapchain_buffers() && trace.m_recreated && window->width == 112 && window->height == 80,
				"public recreate");
			break;
		}
		require(trace.m_fault == fault::healthy || trace.m_skipped, "missing stop");
		retained();
		cover("before-teardown");
		trace.m_phase = phase::shutdown;
		host.finish();
		require(trace.m_destructed && !trace.m_physical && !render && !window, "orderly teardown");
		report();
	}

	static void exercise(const char* name, target mode, fault failure) {
		c_gpu_watchdog watchdog("UNSAFE completion");
		c_gpu_fixture host(gpu_api::dx12);
		trace = { name, mode, failure, &host };
		require(host.m_layer && host.m_debug, "debug layers");
		char path[64];
		require(sprintf_s(path, "%s.trace", name) > 0 && !fopen_s(&trace.m_log, path, "wbx"), "open trace");
		try {
			run(host);
		} catch (...) {
			stop("unexpected unwind");
		}
	}
}

using namespace fgui::tests::completion_probe;

#define COMPLETION_CASE(name, mode, failure) FGUI_TEST(name) { exercise(#name, target::mode, fault::failure); }
COMPLETION_CASE(frame_healthy, frame, healthy)
COMPLETION_CASE(frame_signal, frame, signal)
COMPLETION_CASE(slot_healthy, slot, healthy)
COMPLETION_CASE(slot_register, slot, registration)
COMPLETION_CASE(slot_wait, slot, wait)
COMPLETION_CASE(slot_early, slot, early)
COMPLETION_CASE(slot_removed, slot, removed)
COMPLETION_CASE(upload_healthy, upload, healthy)
COMPLETION_CASE(upload_signal, upload, signal)
COMPLETION_CASE(upload_register, upload, registration)
COMPLETION_CASE(upload_wait, upload, wait)
COMPLETION_CASE(upload_early, upload, early)
COMPLETION_CASE(upload_removed, upload, removed)
COMPLETION_CASE(explicit_healthy, explicit_wait, healthy)
COMPLETION_CASE(explicit_signal, explicit_wait, signal)
COMPLETION_CASE(explicit_register, explicit_wait, registration)
COMPLETION_CASE(explicit_wait, explicit_wait, wait)
COMPLETION_CASE(explicit_early, explicit_wait, early)
COMPLETION_CASE(explicit_removed, explicit_wait, removed)
COMPLETION_CASE(recreate_healthy, recreate, healthy)
COMPLETION_CASE(recreate_signal, recreate, signal)
COMPLETION_CASE(recreate_register, recreate, registration)
COMPLETION_CASE(recreate_wait, recreate, wait)
COMPLETION_CASE(recreate_early, recreate, early)
COMPLETION_CASE(recreate_removed, recreate, removed)
