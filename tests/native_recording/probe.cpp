#include "probe.h"
#include "gpu_watchdog.h"
#include "pixel_scene.h"
#if !defined(FLASHGUI_TEST_BEFORE)
#include "backend.h"
#include "resources.h"
#endif
#if defined(FLASHGUI_TEST_RESET)
#include "dx12_backend.h"
#include "owned_pixels/readback.h"
#include "owned_process.h"
#endif

static_assert(sizeof(void*) == 8);

namespace fgui::tests::probe {
	enum class path { end, abandon, forgotten };

	struct s_trace {
		path m_path = path::end;
		bool m_armed = false;
		bool m_permit_execute = false;
		bool m_stats = false;
		unsigned m_deferred = 0;
		unsigned m_resets = 0;
		unsigned m_signals = 0;
		UINT m_slot = UINT32_MAX;
		uint64_t m_input_frame = 0;
		unsigned m_injections = 0;
		unsigned m_executions = 0;
		unsigned m_ends = 0;
		unsigned m_discards = 0;
		// keep the original objects alive so address recycling cannot look like reuse
		ComPtr<ID3D11DeviceContext> m_context;
		ComPtr<ID3D12CommandAllocator> m_allocator;
		ComPtr<ID3D12GraphicsCommandList> m_list;
	};

	static s_trace trace;

#if defined(FLASHGUI_TEST_RESET_BEFORE) || defined(FLASHGUI_TEST_RESET)
	enum class reset_stage { allocator, list };

	struct s_reset_trace {
		reset_stage m_stage = reset_stage::allocator;
		unsigned m_waits = 0;
		unsigned m_allocator_calls = 0;
		unsigned m_list_calls = 0;
		UINT64 m_value = 1;
		bool m_fresh = false;
		bool m_owned = false;
		unsigned m_presents = 0;
		HRESULT m_native_present = E_PENDING;
		unsigned m_flushes = 0;
		unsigned m_diagnostics = 0;
		unsigned m_samples = 0;
		UINT m_control_slot = UINT32_MAX;
		UINT m_slot = UINT32_MAX;
		ComPtr<ID3D12Fence> m_fence;
		ComPtr<ID3D12CommandAllocator> m_allocator;
		ComPtr<ID3D12GraphicsCommandList> m_list;
	};

	static s_reset_trace resets;
#endif

	[[noreturn]] static void stop(const char* reason) {
		// a teardown during unwinding might itself attempt another native call
		std::fflush(stdout);
		std::fprintf(stderr, "FAIL %s; injections=%u executions=%u\n", reason, trace.m_injections, trace.m_executions);
		std::fflush(stderr);
		std::_Exit(1);
	}

	void before_deferred() {
		++trace.m_deferred;
	}

	void before_target(UINT index) {
#if defined(FLASHGUI_TEST_RESET_BEFORE) || defined(FLASHGUI_TEST_RESET)
		if (trace.m_injections)
			stop("blocked DX12 retry at GetBuffer after Reset failure, before reset entry");
#endif
#if !defined(FLASHGUI_TEST_BEFORE)
		if (trace.m_list)
			stop("blocked DX12 target acquisition after Close failure");
#endif
		trace.m_slot = index;
	}

	void before_reset() {
#if defined(FLASHGUI_TEST_RESET)
		const auto* current = s_backend_access::get(render.get());
		if (trace.m_injections || !current)
			stop("blocked DX12 reset entry before heap or cursor mutation");
		const auto& result = current->frame_result();
		if (result.m_slot != trace.m_slot || result.terminal() || result.m_recording != frame_recording::skipped)
			stop("wrong DX12 outcome on entry to frame Reset");
#endif
#if defined(FLASHGUI_TEST_RESET_BEFORE) || defined(FLASHGUI_TEST_RESET)
		if (trace.m_injections || resets.m_waits != trace.m_resets + 1)
			stop("blocked DX12 reset entry before heap or cursor mutation");
#endif
#if !defined(FLASHGUI_TEST_BEFORE)
		if (trace.m_list)
			stop("blocked DX12 frame resource reset after Close failure");
#endif
		++trace.m_resets;
	}

	ID3D11DeviceContext* checked(ID3D11DeviceContext* context) {
		if (!context || context == trace.m_context.Get())
			stop("blocked DX11 deferred context reuse before native call");
		return context;
	}

	ID3D12CommandAllocator* checked(ID3D12CommandAllocator* allocator) {
		if (!allocator || trace.m_allocator)
			stop("blocked DX12 allocator reuse before Reset");
		return allocator;
	}

	ID3D12GraphicsCommandList* checked(ID3D12GraphicsCommandList* list) {
		if (!list || trace.m_list)
			stop("blocked DX12 list reuse before native call");
		return list;
	}

#if defined(FLASHGUI_TEST_RESET_BEFORE) || defined(FLASHGUI_TEST_RESET)
	static void require_completed(ID3D12Fence* fence, UINT64 value) {
		const auto done = fence ? fence->GetCompletedValue() : UINT64_MAX;
		if (done == UINT64_MAX || done < value)
			stop("DX12 frame fence incomplete or removed");
	}

#if defined(FLASHGUI_TEST_RESET)
	HRESULT observe_present(HRESULT hr) {
		if (resets.m_presents != 1 || resets.m_native_present != E_PENDING)
			stop("unexpected DX12 Present return");
		if (hr != S_OK && hr != DXGI_STATUS_OCCLUDED) {
			std::fprintf(stderr, "owned native Present=0x%08lx\n", static_cast<unsigned long>(hr));
			stop("unexpected DX12 Present status");
		}
		resets.m_native_present = hr;
		return hr;
	}

	void before_wait() {
		if (trace.m_injections || resets.m_waits != trace.m_resets || trace.m_slot == UINT32_MAX)
			stop("blocked unexpected DX12 slot wait");
	}

	void before_targets() {
		if (trace.m_injections)
			stop("blocked DX12 target recreation after Reset failure");
	}

	void before_sample() {
		if (trace.m_injections || trace.m_armed)
			stop("blocked DX12 timestamp setup after Reset failure");
		++resets.m_samples;
	}

	bool completed(bool ok, ID3D12Fence* fence, UINT64 value, bool flush) {
		if (!ok)
			stop("real DX12 upload or flush wait failed");
		require_completed(fence, value);
		if (flush)
			++resets.m_flushes;
		return ok;
	}
#endif

	HRESULT waited(HRESULT hr, ID3D12Fence* fence, UINT64 value) {
		if (hr != S_OK)
			stop("real DX12 frame wait failed, not a Reset failure");
		require_completed(fence, value);
		const auto expected = trace.m_armed ? resets.m_value : trace.m_signals;
		if (trace.m_slot == UINT32_MAX || value != expected || trace.m_injections)
			stop("unexpected DX12 frame wait");
		if (!resets.m_waits) {
			resets.m_fence = fence;
			resets.m_slot = trace.m_slot;
		} else if ((!trace.m_armed && !resets.m_fresh) || resets.m_slot != trace.m_slot || resets.m_fence.Get() != fence) {
			stop("wrong DX12 slot or fence before Reset");
		}
		++resets.m_waits;
		return hr;
	}

	static HRESULT fail_reset() {
		if (!trace.m_armed || trace.m_injections || trace.m_resets != 2 || resets.m_waits != 2 ||
			trace.m_ends != 1 || trace.m_executions != 1 || trace.m_signals != 1 || resets.m_list_calls != 1)
			stop("unexpected DX12 Reset fault site");
		trace.m_armed = false;
		++trace.m_injections;
		trace.m_list = resets.m_list;
		trace.m_allocator = resets.m_allocator;
		std::printf("slot=%u wait=S_OK fence=%llu complete; synthetic E_FAIL before %s Reset; native allocator=%u list=%u\n",
			resets.m_slot, resets.m_value, resets.m_stage == reset_stage::allocator ? "allocator" : "list",
			resets.m_allocator_calls, resets.m_list_calls);
		return E_FAIL;
	}

	HRESULT reset_allocator(ID3D12CommandAllocator* allocator, ID3D12GraphicsCommandList* list) {
		checked(allocator);
		checked(list);
		if (trace.m_armed) {
			if (allocator != resets.m_allocator.Get() || list != resets.m_list.Get() || resets.m_allocator_calls != 1)
				stop("unexpected DX12 allocator or closed list");
			if (resets.m_stage == reset_stage::allocator)
				return fail_reset();
		}
		const auto hr = allocator->Reset();
		if (hr != S_OK)
			stop("real DX12 allocator Reset failed");
		++resets.m_allocator_calls;
		return hr;
	}

	HRESULT reset_list(ID3D12GraphicsCommandList* list, ID3D12CommandAllocator* allocator, ID3D12PipelineState* pso) {
		checked(list);
		checked(allocator);
		if (trace.m_armed) {
			if (resets.m_stage != reset_stage::list || resets.m_allocator_calls != 2 ||
				allocator != resets.m_allocator.Get() || list != resets.m_list.Get())
				stop("unexpected DX12 list Reset");
			return fail_reset();
		}
		const auto hr = list->Reset(allocator, pso);
		if (hr != S_OK)
			stop("real DX12 list Reset failed");
		++resets.m_list_calls;
		return hr;
	}
#endif

	static bool inject(HRESULT hr, bool discard) {
		if (hr != S_OK)
			stop("real native close/finish did not return S_OK");
		if (discard)
			++trace.m_discards;
		else
			++trace.m_ends;
		if (!trace.m_armed)
			return false;
		if (discard != (trace.m_path != path::end))
			stop("wrong fault site");
#if !defined(FLASHGUI_TEST_BEFORE)
		// forgotten frames drain on the renderer before the backend discards the list
		const bool drained = trace.m_path == path::forgotten;
		if (input.get_frame() != trace.m_input_frame + drained || input.state().key_pressed['A'] == drained ||
			render->get_resource_stats().m_pending_releases != (drained ? 0u : 1u) ||
			s_backend_access::get(render.get())->texture_free_count() != (drained ? 1u : 0u))
			stop("wrong input or deferred unload order at native finish");
#endif
		trace.m_armed = false;
		++trace.m_injections;
		std::printf("%s: native S_OK -> synthetic E_FAIL\n", discard ? "discard" : "end");
		return true;
	}

	HRESULT finish(ID3D11DeviceContext* context, ID3D11CommandList** commands, bool discard) {
		const auto hr = checked(context)->FinishCommandList(FALSE, commands);
		if (!*commands)
			stop("no native DX11 command list");
		if (!inject(hr, discard))
			return hr;
		trace.m_context = context;
		return E_FAIL;
	}

	HRESULT close(ID3D12GraphicsCommandList* list, ID3D12CommandAllocator* allocator, bool discard) {
		if (!allocator)
			stop("missing DX12 recording allocator");
#if defined(FLASHGUI_TEST_RESET_BEFORE) || defined(FLASHGUI_TEST_RESET)
		if (trace.m_armed || trace.m_injections || trace.m_ends || (discard && !resets.m_fresh))
			stop("blocked unexpected DX12 Close during Reset probe");
#endif
		const auto hr = checked(list)->Close();
#if defined(FLASHGUI_TEST_RESET_BEFORE) || defined(FLASHGUI_TEST_RESET)
		resets.m_list = list;
		resets.m_allocator = allocator;
#endif
		if (!inject(hr, discard))
			return hr;
		trace.m_list = list;
		trace.m_allocator = allocator;
		return E_FAIL;
	}

	void before_execute() {
		if (trace.m_armed || !trace.m_permit_execute || trace.m_list)
			stop("blocked unexpected frame Execute");
		trace.m_permit_execute = false;
		++trace.m_executions;
	}

	void before_signal() {
		if (trace.m_armed || trace.m_injections || trace.m_executions != trace.m_signals + 1)
			stop("blocked unexpected DX12 frame Signal");
		++trace.m_signals;
	}

	HRESULT signaled(HRESULT hr) {
		if (hr != S_OK)
			stop("native DX12 Signal failed");
		return hr;
	}

	void before_present() {
#if defined(FLASHGUI_TEST_RESET)
		if (resets.m_owned && !trace.m_armed && !trace.m_injections && !resets.m_presents && trace.m_signals == 1) {
			++resets.m_presents;
			return;
		}
		stop("blocked unexpected renderer Present");
#else
		stop("blocked renderer Present on external target");
#endif
	}

#if defined(FLASHGUI_TEST_BEFORE)
	static void exercise(gpu_api api, path fault) {
		using namespace pixel_scene;
		c_gpu_watchdog watchdog("native recording");
		c_gpu_fixture gpu(api);
		trace = {};
		trace.m_permit_execute = true;
		gpu.attach();
		gpu.clear();
		render->begin_frame();
		render->draw_quad({ 0, 0 }, { 96, 64 }, opaque);
		render->end_frame();
		compare("control", gpu.readback(), pixels(96 * 64, white), 96, 64);
		FGUI_CHECK(trace.m_executions == 1 && trace.m_ends == 1 && !trace.m_discards);

		// no host Present: the next begin selects the very same DX12 frame slot
		gpu.clear();
		render->begin_frame();
		render->draw_quad({ 0, 0 }, { 96, 64 }, opaque);
		trace.m_path = fault;
		trace.m_armed = true;
		if (fault == path::end)
			render->end_frame();
		else if (fault == path::abandon)
			render->abandon_frame();
		if (fault != path::forgotten)
			FGUI_CHECK(trace.m_injections == 1);
		render->begin_frame();
		FGUI_CHECK(trace.m_injections == 1);
		render->abandon_frame();
		compare("discard", gpu.readback(), pixels(96 * 64, host), 96, 64);
		gpu.detach();
		FGUI_CHECK(trace.m_executions == 1 && trace.m_ends == (fault == path::end ? 2u : 1u));
		const unsigned retries = trace.m_discards - (fault == path::end ? 0u : 1u);
		FGUI_CHECK(retries <= 1);
		std::printf("control Execute=1; fault Execute=0 Present=0; retry=%s\n", retries ? "fresh recording" : "stopped");
		trace = {};
		gpu.finish();
	}

#else
	static c_backend& backend() {
		auto* value = s_backend_access::get(render.get());
		FGUI_CHECK(value);
		return *value;
	}

	static void check_result(const s_frame_result& result, uint64_t attempt, frame_recording recording, UINT slot) {
		const bool failed = recording == frame_recording::end_failed || recording == frame_recording::abandon_failed;
		const bool terminal = failed && slot != UINT32_MAX;
		const bool issued = recording == frame_recording::closed;
		FGUI_CHECK(result.m_attempt == attempt && result.m_slot == slot);
		FGUI_CHECK(result.m_recording == recording && result.m_issued == issued);
		FGUI_CHECK(result.m_finish_error == (failed ? E_FAIL : S_OK));
#if defined(FLASHGUI_TEST_RESET)
		FGUI_CHECK(result.m_reset_error == S_OK);
#endif
		FGUI_CHECK(result.m_quarantined == terminal && result.terminal() == terminal);
		FGUI_CHECK(result.m_present == (issued ? frame_present::external : frame_present::not_attempted));
		FGUI_CHECK(!result.m_signal_error && !result.m_present_hr);
	}

	static void check_stats(uint64_t id, frame_recording recording) {
		s_frame_stats stats{};
		FGUI_CHECK(render->get_frame_stats(stats) == trace.m_stats);
		if (!trace.m_stats)
			return;

		const bool abandoned = recording == frame_recording::discarded || recording == frame_recording::abandon_failed;
		const bool submitted = recording == frame_recording::closed;
		FGUI_CHECK(stats.m_frame_id == id && stats.m_submitted == submitted);
		FGUI_CHECK(stats.m_abandoned == abandoned && stats.m_skipped == (!submitted && !abandoned));
		FGUI_CHECK(!stats.m_presented && !stats.m_present_ns);
		FGUI_CHECK(stats.m_instances == (recording == frame_recording::skipped ? 0u : 1u));
		FGUI_CHECK(stats.m_drawn_instances == (submitted || recording == frame_recording::end_failed ? 1u : 0u));
		FGUI_CHECK(!stats.m_gpu_valid || (stats.m_gpu_frame_id == 1 && id > 1));
	}

	static void check_failure(bool dx12) {
		const auto failure = trace.m_path == path::end ? frame_recording::end_failed : frame_recording::abandon_failed;
		FGUI_CHECK(trace.m_injections == 1 && !trace.m_armed && !is_device_lost() && is_window_alive());
		FGUI_CHECK((trace.m_slot != UINT32_MAX) == dx12);
		check_result(backend().last_finish_failure(), 2, failure, trace.m_slot);
		if (dx12) {
			check_result(backend().frame_result(), 2, failure, trace.m_slot);
			FGUI_CHECK(!backend().get_width() && !backend().get_height());
			FGUI_CHECK(trace.m_resets == 2 && trace.m_signals == 1 && trace.m_executions == 1);
		}
		FGUI_CHECK(backend().texture_free_count() == 1 && !render->get_resource_stats().m_pending_releases);
		FGUI_CHECK(!input.state().key_pressed['A'] && !input.state().key_released['A']);
	}

	static void control(c_gpu_fixture& gpu, uint64_t id, int width, int height) {
		using namespace pixel_scene;
		const auto executions = trace.m_executions;
		gpu.clear();
		render->begin_frame();
		check_result(backend().frame_result(), id, frame_recording::recording, trace.m_slot);
		render->draw_quad({ 0, 0 }, { width, height }, opaque);
		trace.m_permit_execute = true;
		render->end_frame();
		if (trace.m_executions != executions + 1 || (trace.m_slot != UINT32_MAX && trace.m_signals != trace.m_executions))
			stop("missing control Execute or Signal");
		compare("control", gpu.readback(), pixels(size_t(width) * height, white), width, height);
		check_result(backend().frame_result(), id, frame_recording::closed, trace.m_slot);
		check_stats(id, frame_recording::closed);
	}

#if defined(FLASHGUI_TEST_RESET_BEFORE)
	static void exercise_reset(reset_stage stage, bool abandon, bool stats) {
		using namespace pixel_scene;
		c_gpu_watchdog watchdog("DX12 frame Reset");
		c_gpu_fixture gpu(gpu_api::dx12);
		resets.m_stage = stage;
		trace.m_stats = stats;
		gpu.attach();
		render->set_frame_stats(stats);
		control(gpu, 1, 96, 64);
		FGUI_CHECK(trace.m_ends == 1 && !trace.m_discards && trace.m_resets == 1 && trace.m_signals == 1);
		FGUI_CHECK(resets.m_allocator && resets.m_list && resets.m_allocator_calls == 1 && resets.m_list_calls == 1);

		// the host uses its own lists and fence on the same queue. no Present or upload between attempts
		gpu.clear();
		compare("before Reset", gpu.readback(), pixels(96 * 64, host), 96, 64);
		require_completed(resets.m_fence.Get(), 1);
		std::printf("control white and host clear read back; frame fence complete; stats=%d\n", int(stats));
		const auto frame = input.get_frame();
		trace.m_armed = true;
		render->begin_frame();
		if (trace.m_armed || trace.m_injections != 1 || is_device_lost())
			stop("missing synthetic Reset or unexpected device loss");
		const auto result = backend().frame_result();
		if (result.m_attempt != 2 || result.m_recording == frame_recording::recording || result.m_issued ||
			result.m_present != frame_present::not_attempted || result.m_signal_error || result.m_present_hr)
			stop("unexpected DX12 Reset outcome");
		if (abandon)
			render->abandon_frame();
		else
			render->end_frame();
		s_frame_stats sample{};
		if (input.get_frame() != frame + 1 || trace.m_ends != 1 || trace.m_discards || trace.m_executions != 1 ||
			trace.m_signals != 1 || is_device_lost() || render->get_frame_stats(sample) != stats ||
			(stats && (sample.m_frame_id != 2 || sample.m_abandoned != abandon || sample.m_skipped == abandon ||
				sample.m_submitted || sample.m_presented || sample.m_gpu_valid || sample.m_draw_calls)))
			stop("unexpected Reset cleanup");
		std::printf("attempt=2 skipped=%d terminal=%d; %s; fault Close=0 Execute=0 Signal=0 Present=0; retry begin\n",
			int(result.m_recording == frame_recording::skipped), int(result.terminal()), abandon ? "abandon" : "end");
		render->begin_frame();
		const auto retry = backend().frame_result();
		if (!result.terminal() || !retry.terminal() || retry.m_attempt != 2 || retry.m_issued ||
			result.m_slot != resets.m_slot || retry.m_slot != result.m_slot || is_device_lost())
			stop("missing sticky DX12 Reset quarantine");
		render->abandon_frame();
		gpu.detach();
		resets = {};
		trace = {};
		gpu.finish();
	}

	FGUI_TEST(reset_allocator_end) { exercise_reset(reset_stage::allocator, false, false); }
	FGUI_TEST(reset_allocator_end_stats) { exercise_reset(reset_stage::allocator, false, true); }
	FGUI_TEST(reset_allocator_abandon) { exercise_reset(reset_stage::allocator, true, false); }
	FGUI_TEST(reset_allocator_abandon_stats) { exercise_reset(reset_stage::allocator, true, true); }
	FGUI_TEST(reset_list_end) { exercise_reset(reset_stage::list, false, false); }
	FGUI_TEST(reset_list_end_stats) { exercise_reset(reset_stage::list, false, true); }
	FGUI_TEST(reset_list_abandon) { exercise_reset(reset_stage::list, true, false); }
	FGUI_TEST(reset_list_abandon_stats) { exercise_reset(reset_stage::list, true, true); }
#elif defined(FLASHGUI_TEST_RESET)
	static c_dx12_backend& dx12() {
		auto* value = dynamic_cast<c_dx12_backend*>(s_backend_access::get(render.get()));
		if (!value)
			stop("lost DX12 backend");
		return *value;
	}

	void before_diagnostic(HRESULT hr, const char* what) {
		const auto& current = dx12();
		const auto& result = current.frame_result();
		const bool allocator = resets.m_stage == reset_stage::allocator;
		const auto expected = allocator ? "reset the frame's command allocator" : "reset the frame's command list";
		if (!trace.m_injections || resets.m_diagnostics || hr != E_FAIL || !what || std::string_view(what) != expected ||
			!result.terminal() || result.m_reset_error != hr || result.m_slot != resets.m_slot ||
			current.recording || current.frame_target || current.targets_ready || current.width || current.height)
			stop("unexpected DX12 failure or late quarantine");
		++resets.m_diagnostics;
	}

	static void check_binding(bool healthy) {
		auto* renderer = render.get();
		auto* target = window.get();
		auto* original = &dx12();
		FGUI_CHECK(renderer && target && is_window_alive());
		FGUI_CHECK(initialize(4u) == healthy);
		FGUI_CHECK(render.get() == renderer && window.get() == target && &dx12() == original);
	}

	static void check_fences() {
		auto& current = dx12();
		if (current.device->GetDeviceRemovedReason() != S_OK || current.frame_resources.size() != 2)
			stop("lost device or unexpected slot replacement");
		require_completed(current.upload_fence.Get(), current.upload_fence_value);
		for (UINT slot = 0; slot < 2; ++slot) {
			const auto& frame = current.frame_resources[slot];
			if (frame.fence_value != (slot == resets.m_control_slot ? 1u : 0u))
				stop("prior frame obligation changed");
			require_completed(frame.fence.Get(), frame.fence_value);
		}
	}

	static void arm_reset() {
		auto& current = dx12();
		resets.m_control_slot = resets.m_slot;
		check_fences();
		const auto index = current.swapchain->GetCurrentBackBufferIndex();
		if (index >= 2 || current.recording || current.frame_target || !current.targets_ready ||
			trace.m_ends != 1 || trace.m_discards || trace.m_executions != 1 || trace.m_signals != 1 ||
			trace.m_resets != 1 || resets.m_waits != 1 || resets.m_allocator_calls != 1 || resets.m_list_calls != 1)
			stop("incomplete DX12 healthy control");
		const auto& frame = current.frame_resources[index];
		if (index != resets.m_control_slot) {
			// only owned Present can select the other, still closed, initialization list
			if (!resets.m_owned || resets.m_presents != 1 || frame.fence_value)
				stop("unexpected DX12 slot rotation");
			resets.m_slot = index;
			resets.m_value = 0;
			resets.m_allocator = frame.command_allocator;
			resets.m_list = frame.command_list;
			resets.m_fence = frame.fence;
		}
		if (!resets.m_allocator || !resets.m_list || resets.m_allocator != frame.command_allocator ||
			resets.m_list != frame.command_list || resets.m_fence != frame.fence)
			stop("unexpected DX12 frame identities");
		check_result(current.last_finish_failure(), 0, frame_recording::skipped, UINT32_MAX);
		trace.m_input_frame = input.get_frame();
		trace.m_armed = true;
	}

	static void check_reset() {
		auto& current = dx12();
		const auto& result = current.frame_result();
		const bool allocator = resets.m_stage == reset_stage::allocator;
		const auto expected = allocator ? frame_recording::allocator_reset_failed : frame_recording::list_reset_failed;
		if (trace.m_armed || trace.m_injections != 1 || resets.m_diagnostics != 1 ||
			current.recording || current.frame_target || current.targets_ready ||
			current.width || current.height || !result.terminal() || !result.m_quarantined || result.m_attempt != 2 ||
			result.m_slot != resets.m_slot || result.m_recording != expected || result.m_reset_error != int32_t(E_FAIL) ||
			result.m_finish_error || result.m_signal_error || result.m_issued || result.m_present_hr ||
			result.m_present != frame_present::not_attempted || is_device_lost() || !is_window_alive())
			stop("missing or changed DX12 Reset quarantine");
		check_fences();
		const auto& frame = current.frame_resources[resets.m_slot];
		FGUI_CHECK(frame.command_allocator == resets.m_allocator && frame.command_list == resets.m_list && frame.fence == resets.m_fence);
		check_result(current.last_finish_failure(), 0, frame_recording::skipped, UINT32_MAX);
		FGUI_CHECK(trace.m_resets == 2 && resets.m_waits == 2 && resets.m_allocator_calls == (allocator ? 1u : 2u));
		FGUI_CHECK(resets.m_list_calls == 1 && trace.m_ends == 1 && !trace.m_discards);
		FGUI_CHECK(trace.m_executions == 1 && trace.m_signals == 1 && resets.m_presents == unsigned(resets.m_owned));
		FGUI_CHECK(resets.m_samples == unsigned(trace.m_stats));
	}

	static void check_skipped(uint64_t id, bool abandoned) {
		check_reset();
		FGUI_CHECK(input.get_frame() == trace.m_input_frame + id - 1);
		FGUI_CHECK(!input.state().key_pressed['A'] && !input.state().key_released['A']);
		FGUI_CHECK(dx12().texture_free_count() == 1 && !render->get_resource_stats().m_pending_releases);
		s_frame_stats stats{};
		FGUI_CHECK(render->get_frame_stats(stats) == trace.m_stats);
		if (!trace.m_stats)
			return;
		FGUI_CHECK(stats.m_frame_id == id && stats.m_abandoned == abandoned && stats.m_skipped == !abandoned);
		FGUI_CHECK(!stats.m_submitted && !stats.m_presented && !stats.m_present_ns && !stats.m_gpu_valid);
		FGUI_CHECK(!stats.m_draw_calls && !stats.m_drawn_instances && !stats.m_instances && !stats.m_commands);
		FGUI_CHECK(!stats.m_pipeline_binds && !stats.m_texture_binds && !stats.m_scissor_sets && !stats.m_upload_bytes);
	}

	static void fault_and_retry(image_handle image, path cleanup) {
		const auto flushes = resets.m_flushes;
		input.set_key('A', true);
		input.set_key('A', false);
		arm_reset();
		render->begin_frame();
		check_reset();
		FGUI_CHECK(input.state().key_pressed['A'] && input.state().key_released['A']);
		render->draw_image(image, { 0, 0 }, { 96, 64 });
		render->unload_image(image);
		FGUI_CHECK(!render->is_valid(image) && render->get_resource_stats().m_pending_releases == 1);
		FGUI_CHECK(!dx12().texture_free_count() && resets.m_flushes == flushes);
		if (cleanup != path::forgotten) {
			if (cleanup == path::end)
				render->end_frame();
			else
				render->abandon_frame();
			check_skipped(2, cleanup == path::abandon);
		}
		render->begin_frame();
		check_skipped(2, cleanup != path::end);
		render->draw_quad({ 0, 0 }, { 96, 64 }, pixel_scene::opaque);
		render->abandon_frame();
		render->end_frame();
		render->abandon_frame();
		check_skipped(3, true);
		FGUI_CHECK(resets.m_flushes == flushes + 1);
		check_binding(false);
		check_reset();
		render->wait_for_gpu();
		FGUI_CHECK(resets.m_flushes == flushes + 2);
		check_reset();
		std::printf("terminal attempt=2 slot=%u stats=%d; one deferred free; fault Close=0 Execute=0 Signal=0 Present=0\n",
			resets.m_slot, int(trace.m_stats));
	}

	static void cold_retry() {
		render->begin_frame();
		check_reset();
		render->draw_quad({ 0, 0 }, { 128, 80 }, pixel_scene::opaque);
		render->end_frame();
		check_skipped(4, false);
	}

	static void exercise_reset(reset_stage stage, path cleanup, bool stats) {
		using namespace pixel_scene;
		c_gpu_watchdog watchdog("DX12 frame Reset");
		c_gpu_fixture gpu(gpu_api::dx12);
		resets.m_stage = stage;
		trace.m_stats = stats;
		gpu.attach();
		check_binding(true);
		render->set_frame_stats(stats);
		const auto image = render->load_image(white.data(), 1, 1);
		FGUI_CHECK(image);
		if (stats) {
			// rotate before the control, not between control and fault
			gpu.clear();
			gpu.present();
		}
		control(gpu, 1, 96, 64);
		FGUI_CHECK(trace.m_slot == (stats ? 1u : 0u));
		gpu.clear();
		compare("before Reset", gpu.readback(), pixels(96 * 64, host), 96, 64);
		fault_and_retry(image, cleanup);
		compare("after Reset", gpu.readback(), pixels(96 * 64, host), 96, 64);

		const auto flushes = resets.m_flushes;
		release_swapchain_buffers();
		FGUI_CHECK(resets.m_flushes == flushes + 1);
		check_reset();
		gpu.resize(128, 80, 3, DXGI_FORMAT_R8G8B8A8_UNORM);
		render->post_present();
		check_reset();
		FGUI_CHECK(!recreate_swapchain_buffers());
		check_reset();
		check_binding(false);
		check_reset();
		FGUI_CHECK(resets.m_flushes == flushes + 1);
		render->create_resources();
		FGUI_CHECK(resets.m_flushes == flushes + 2);
		check_reset();
		gpu.clear();
		cold_retry();
		compare("quarantined", gpu.readback(), pixels(128 * 80, host), 128, 80);
		gpu.detach();
		FGUI_CHECK(resets.m_flushes == flushes + 4);
		std::printf("resize: rejected recreate/reinit, cold skip; completed cleanup flushes=%u\n", resets.m_flushes);

		trace = {};
		resets = {};
		resets.m_fresh = true;
		trace.m_stats = stats;
		gpu.attach();
		check_binding(true);
		render->set_frame_stats(stats);
		render->begin_frame();
		render->draw_quad({ 0, 0 }, { 128, 80 }, opaque);
		render->abandon_frame();
		check_result(backend().frame_result(), 1, frame_recording::discarded, trace.m_slot);
		check_stats(1, frame_recording::discarded);
		control(gpu, 2, 128, 80);
		check_result(backend().last_finish_failure(), 0, frame_recording::skipped, UINT32_MAX);
		FGUI_CHECK(trace.m_discards == 1 && trace.m_ends == 1 && trace.m_signals == 1 && !trace.m_injections);
		FGUI_CHECK(resets.m_allocator_calls == 2 && resets.m_list_calls == 2 && resets.m_waits == 2);
		gpu.detach();
		trace = {};
		resets = {};
		gpu.finish();
		std::puts("fresh backend: discard, retry Execute=1 Signal=1 white readback");
	}

	static void check_owned_control() {
		const auto hr = resets.m_native_present;
		const auto& result = dx12().frame_result();
		s_frame_stats stats{};
		const bool snapshot = render->get_frame_stats(stats);
		std::printf("owned native Present=0x%08lx recorded=0x%08lx issued=%d submitted=%d presented=%d present_ns=%llu\n",
			static_cast<unsigned long>(hr), static_cast<unsigned long>(result.m_present_hr), int(result.m_issued),
			int(stats.m_submitted), int(stats.m_presented), stats.m_present_ns);
		FGUI_CHECK(resets.m_presents == 1 && (hr == S_OK || hr == DXGI_STATUS_OCCLUDED));
		FGUI_CHECK(result.m_attempt == 1 && result.m_slot == trace.m_slot && !result.terminal() && !result.m_quarantined);
		FGUI_CHECK(result.m_recording == frame_recording::closed && result.m_issued);
		FGUI_CHECK(!result.m_reset_error && !result.m_finish_error && !result.m_signal_error);
		FGUI_CHECK(result.m_present_hr == hr);
		FGUI_CHECK(result.m_present == (hr == S_OK ? frame_present::presented : frame_present::other_status));
		FGUI_CHECK(snapshot && stats.m_frame_id == 1 && stats.m_submitted && !stats.m_skipped && !stats.m_abandoned);
		FGUI_CHECK(stats.m_presented == (hr == S_OK) && stats.m_present_ns && stats.m_present_ns <= stats.m_end_ns);
		FGUI_CHECK(stats.m_instances == 1 && stats.m_commands == 1 && stats.m_draw_calls == 1 && stats.m_drawn_instances == 1);
		FGUI_CHECK(stats.m_pipeline_binds == 1 && stats.m_texture_binds == 1 && stats.m_scissor_sets == 2);
		FGUI_CHECK(stats.m_upload_bytes == sizeof(s_shape_instance) && !stats.m_buffer_growths && !stats.m_dropped_instances);
		FGUI_CHECK(!stats.m_gpu_valid && !stats.m_gpu_frame_id && !stats.m_gpu_ns && !stats.m_gpu_missing);
	}

	static void owned_reset(const char* name, reset_stage stage) {
		using namespace pixel_scene;
		if (!owned_worker(name))
			return;
		// unlike the normal owned suite, both configurations require the layer
		ComPtr<ID3D12Debug> debug;
		ComPtr<IDXGIInfoQueue> messages;
		const auto require_layer = [](HRESULT hr) {
			if (hr == DXGI_ERROR_SDK_COMPONENT_MISSING || hr == E_NOINTERFACE || hr == HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND))
				FGUI_SKIP("owned Reset requires D3D12 and DXGI debug layers");
			FGUI_CHECK(hr == S_OK);
		};
		require_layer(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)));
		require_layer(DXGIGetDebugInterface1(0, IID_PPV_ARGS(&messages)));
		debug->EnableDebugLayer();
		c_readback capture(gpu_api::dx12, 2, false);
		std::unique_ptr<HWND__, decltype(&DestroyWindow)> caller(CreateWindowExW(WS_EX_NOACTIVATE, L"STATIC", nullptr,
			WS_POPUP, 0, 0, 128, 80, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr), DestroyWindow);
		FGUI_CHECK(caller && !IsWindowVisible(caller.get()));
		resets.m_stage = stage;
		resets.m_owned = true;
		trace.m_stats = true;
		FGUI_CHECK(initialize(caller.get(), 2, false));
		struct s_session {
			~s_session() {
				if (render) {
					render->abandon_frame();
					render->wait_for_gpu();
				}
				render.reset();
				window.reset();
			}
		};
		{
			s_session session;
			check_binding(true);
			FGUI_CHECK(!dx12().hooked && dx12().own_swapchain && window->handle == caller.get());
			DXGI_ADAPTER_DESC1 adapter{};
			FGUI_CHECK(dx12().adapter->GetDesc1(&adapter) == S_OK && (adapter.Flags & DXGI_ADAPTER_FLAG_SOFTWARE));
			render->set_frame_stats(true);
			const auto image = render->load_image(white.data(), 1, 1);
			FGUI_CHECK(image);
			render->begin_frame();
			check_result(dx12().frame_result(), 1, frame_recording::recording, trace.m_slot);
			render->draw_quad({ 0, 0 }, window->get_size(), opaque);
			trace.m_permit_execute = true;
			render->end_frame();
			// readback proved the draw, the real post-Present queue flush must also complete
			render->wait_for_gpu();
			check_owned_control();
			FGUI_CHECK(resets.m_flushes == 1 && capture.samples() == 1 && capture.has_dx12_layer());
			compare("owned control", capture.frame(), pixels(128 * 80, white), 128, 80);
			UINT before = 0, after = 0;
			FGUI_CHECK(dx12().swapchain->GetLastPresentCount(&before) == S_OK);
			fault_and_retry(image, path::end);
			cold_retry();
			FGUI_CHECK(dx12().swapchain->GetLastPresentCount(&after) == S_OK && after == before);
			FGUI_CHECK(capture.samples() == 1 && resets.m_presents == 1 && resets.m_flushes == 3);
		}
		FGUI_CHECK(resets.m_flushes == 5 && IsWindow(caller.get()) && !IsWindowVisible(caller.get()));
		trace = {};
		resets = {};
		capture.check_messages();
		std::puts("owned WARP: white readback and one verified Present attempt; count unchanged on Reset fault and retries");
	}

	FGUI_TEST(reset_owned_allocator) { owned_reset("reset_owned_allocator", reset_stage::allocator); }
	FGUI_TEST(reset_owned_list) { owned_reset("reset_owned_list", reset_stage::list); }
	FGUI_TEST(reset_allocator_end) { exercise_reset(reset_stage::allocator, path::end, false); }
	FGUI_TEST(reset_allocator_end_stats) { exercise_reset(reset_stage::allocator, path::end, true); }
	FGUI_TEST(reset_allocator_abandon) { exercise_reset(reset_stage::allocator, path::abandon, false); }
	FGUI_TEST(reset_allocator_abandon_stats) { exercise_reset(reset_stage::allocator, path::abandon, true); }
	FGUI_TEST(reset_allocator_forgotten) { exercise_reset(reset_stage::allocator, path::forgotten, false); }
	FGUI_TEST(reset_allocator_forgotten_stats) { exercise_reset(reset_stage::allocator, path::forgotten, true); }
	FGUI_TEST(reset_list_end) { exercise_reset(reset_stage::list, path::end, false); }
	FGUI_TEST(reset_list_end_stats) { exercise_reset(reset_stage::list, path::end, true); }
	FGUI_TEST(reset_list_abandon) { exercise_reset(reset_stage::list, path::abandon, false); }
	FGUI_TEST(reset_list_abandon_stats) { exercise_reset(reset_stage::list, path::abandon, true); }
	FGUI_TEST(reset_list_forgotten) { exercise_reset(reset_stage::list, path::forgotten, false); }
	FGUI_TEST(reset_list_forgotten_stats) { exercise_reset(reset_stage::list, path::forgotten, true); }
#else

	static void exercise(gpu_api api, path fault, bool stats = false) {
		using namespace pixel_scene;
		c_gpu_watchdog watchdog("native recording");
		c_gpu_fixture gpu(api);
		const bool dx12 = api == gpu_api::dx12;
		trace = {};
		trace.m_stats = stats;
		trace.m_path = fault;
		gpu.attach();
		if (dx12)
			FGUI_CHECK(initialize(4u));
		render->set_frame_stats(stats);
		control(gpu, 1, 96, 64);
		FGUI_CHECK(trace.m_ends == 1 && !trace.m_discards);
		check_result(backend().last_finish_failure(), 0, frame_recording::skipped, UINT32_MAX);
		// also exercise nonzero slot attribution, without presenting an open recording
		if (dx12 && stats)
			gpu.present();

		gpu.clear();
		const auto image = render->load_image(white.data(), 1, 1);
		FGUI_CHECK(image && !backend().texture_free_count());
		trace.m_input_frame = input.get_frame();
		input.set_key('A', true);
		input.set_key('A', false);
		render->begin_frame();
		FGUI_CHECK(trace.m_slot == (dx12 ? (stats ? 1u : 0u) : UINT32_MAX));
		check_result(backend().frame_result(), 2, frame_recording::recording, trace.m_slot);
		FGUI_CHECK(input.state().key_pressed['A'] && input.state().key_released['A']);
		render->draw_image(image, { 0, 0 }, { 96, 64 });
		render->unload_image(image);
		FGUI_CHECK(!render->is_valid(image) && render->get_resource_stats().m_pending_releases == 1);
		FGUI_CHECK(!backend().texture_free_count());

		trace.m_armed = true;
		const auto failure = fault == path::end ? frame_recording::end_failed : frame_recording::abandon_failed;
		if (fault != path::forgotten) {
			if (fault == path::end)
				render->end_frame();
			else
				render->abandon_frame();
			check_failure(dx12);
			check_result(backend().frame_result(), 2, failure, trace.m_slot);
			FGUI_CHECK(input.get_frame() == trace.m_input_frame + 1);
		}
		render->begin_frame();
		check_failure(dx12);
		check_stats(2, failure);
		FGUI_CHECK(input.get_frame() == trace.m_input_frame + 1);
		FGUI_CHECK(trace.m_ends == (fault == path::end ? 2u : 1u));
		FGUI_CHECK(trace.m_discards == (fault == path::end ? 0u : 1u));
		if (!dx12) {
			FGUI_CHECK(trace.m_context && trace.m_deferred == 2);
			check_result(backend().frame_result(), 3, frame_recording::recording, UINT32_MAX);
		}
		render->draw_quad({ 0, 0 }, { 96, 64 }, opaque);
		render->abandon_frame();
		render->abandon_frame();
		check_failure(dx12);
		FGUI_CHECK(input.get_frame() == trace.m_input_frame + 2);
		FGUI_CHECK(trace.m_executions == 1 && trace.m_ends + trace.m_discards == (dx12 ? 2u : 3u));
		if (!dx12) {
			check_result(backend().frame_result(), 3, frame_recording::discarded, UINT32_MAX);
			check_stats(3, frame_recording::discarded);
		}
		compare("discard", gpu.readback(), pixels(96 * 64, host), 96, 64);

		release_swapchain_buffers();
		check_failure(dx12);
		gpu.resize(128, 80, 3, DXGI_FORMAT_R8G8B8A8_UNORM);
		check_failure(dx12);
		FGUI_CHECK(recreate_swapchain_buffers() == !dx12);
		check_failure(dx12);
		if (dx12) {
			FGUI_CHECK(!initialize(4u));
			check_failure(true);
			// the public recreate helper can reject without entering backend resize
			render->create_resources();
			check_failure(true);
			gpu.clear();
			render->begin_frame();
			check_failure(true);
			render->draw_quad({ 0, 0 }, { 128, 80 }, opaque);
			render->end_frame();
			check_failure(true);
			check_stats(4, frame_recording::skipped);
			compare("quarantined", gpu.readback(), pixels(128 * 80, host), 128, 80);
			gpu.detach();
			FGUI_CHECK(trace.m_executions == 1 && trace.m_signals == 1 && trace.m_resets == 2);
			FGUI_CHECK(trace.m_ends + trace.m_discards == 2 && input.get_frame() == trace.m_input_frame + 3);
			std::printf("terminal attempt=2 slot=%u; fault Execute=0 Signal=0 Present=0 Reset=0; recreate=0 active=0\n", trace.m_slot);

			trace = {};
			trace.m_stats = stats;
			gpu.attach();
			render->set_frame_stats(stats);
			render->begin_frame();
			render->draw_quad({ 0, 0 }, { 128, 80 }, opaque);
			render->abandon_frame();
			check_result(backend().frame_result(), 1, frame_recording::discarded, trace.m_slot);
			check_stats(1, frame_recording::discarded);
			control(gpu, 2, 128, 80);
			check_result(backend().last_finish_failure(), 0, frame_recording::skipped, UINT32_MAX);
			FGUI_CHECK(trace.m_discards == 1 && trace.m_ends == 1 && trace.m_resets == 2 && trace.m_signals == 1);
			gpu.detach();
			std::printf("fresh backend: discard, retry Execute=1 Signal=1 white readback\n");
		} else {
			control(gpu, 4, 128, 80);
			check_failure(false);
			FGUI_CHECK(input.get_frame() == trace.m_input_frame + 3 && trace.m_deferred == 2);
			gpu.detach();
			FGUI_CHECK(trace.m_ends + trace.m_discards == 4 && trace.m_executions == 2);
			std::printf("nonterminal attempt=2; fault Execute=0 Present=0; fresh context discard, resize, Execute=1 white readback\n");
		}
		trace = {};
		gpu.finish();
	}

	FGUI_TEST(end_dx11_stats) { exercise(gpu_api::dx11, path::end, true); }
	FGUI_TEST(abandon_dx11_stats) { exercise(gpu_api::dx11, path::abandon, true); }
	FGUI_TEST(forgotten_dx11_stats) { exercise(gpu_api::dx11, path::forgotten, true); }
	FGUI_TEST(end_dx12_stats) { exercise(gpu_api::dx12, path::end, true); }
	FGUI_TEST(abandon_dx12_stats) { exercise(gpu_api::dx12, path::abandon, true); }
	FGUI_TEST(forgotten_dx12_stats) { exercise(gpu_api::dx12, path::forgotten, true); }
#endif
#endif

#if !defined(FLASHGUI_TEST_RESET_BEFORE) && !defined(FLASHGUI_TEST_RESET)
	FGUI_TEST(end_dx11) { exercise(gpu_api::dx11, path::end); }
	FGUI_TEST(abandon_dx11) { exercise(gpu_api::dx11, path::abandon); }
	FGUI_TEST(forgotten_dx11) { exercise(gpu_api::dx11, path::forgotten); }
	FGUI_TEST(end_dx12) { exercise(gpu_api::dx12, path::end); }
	FGUI_TEST(abandon_dx12) { exercise(gpu_api::dx12, path::abandon); }
	FGUI_TEST(forgotten_dx12) { exercise(gpu_api::dx12, path::forgotten); }
#endif
}
