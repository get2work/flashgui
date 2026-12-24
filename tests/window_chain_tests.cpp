#include "owned_process.h"
#include "window_backend.h"
#include "../flashgui/dx12_backend.h"
#include "../flashgui/dx12_custody.h"
#include <flashgui_dx11.h>

#include <chrono>
#include <cstdio>
#include <utility>

// library windows with a real swapchain, one or two in each case and no more than these. what needs no swapchain is in
// window_live_tests.cpp. window_chain_* run hidden on a private desktop, window_show_* are for eyes: docs/testing.md has the order
namespace {
	using namespace fgui;
	using namespace fgui::tests;
	using Microsoft::WRL::ComPtr;

	enum class api { dx11, dx12 };

	bool start(api which, c_context& context, const s_window_desc& desc) {
		std::puts("ISOLATED"); // an error of the library fails the case
		disable_text_service();
		// once: enabled again beside a device it removes that one
		static bool asked = false;
		if (which == api::dx12 && !std::exchange(asked, true))
			request_dx12_debug();
		return which == api::dx11 ? initialize_dx11(context, desc, 2) : initialize(context, desc, 2);
	}

	s_window_desc small_window(bool visible, bool transparent = false) {
		s_window_desc desc;
		desc.m_title = "FlashGUI window test";
		desc.m_size = { 320.f, 200.f };
		desc.m_position = vec2i(120, 120);
		desc.m_visible = visible;
		desc.m_activate = false;
		desc.m_transparent = transparent;
		return desc;
	}

	const s_frame_result& result_of(const c_context& context) { return s_backend_access::get(context.get_renderer())->frame_result(); }

	c_dx12_backend& get_dx12(const c_context& context) {
		auto* const backend = dynamic_cast<c_dx12_backend*>(s_backend_access::get(context.get_renderer()));
		FGUI_CHECK(backend);
		return *backend;
	}

	// few and slow, dwm composes every one of them
	void limit(c_context& context, bool slowdown = false) {
		auto pacing = slowdown ? s_frame_pacing() : s_frame_pacing::off();
		pacing.m_max_fps = 30.f;
		FGUI_CHECK(context.get_renderer()->set_frame_pacing(pacing));
		context.get_renderer()->set_frame_stats(true);
	}

	void pump() {
		MSG msg{};
		while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
			TranslateMessage(&msg);
			DispatchMessageW(&msg);
		}
	}

	void draw(c_context& context, float alpha = 1.f) {
		auto& renderer = *context.get_renderer();
		renderer.begin_frame();
		const auto size = context.get_window()->get_size();
		renderer.draw_quad({ 0, 0 }, size, { 0.1f, 0.3f, 0.5f, alpha });
		renderer.draw_quad({ size.x / 4, size.y / 4 }, { size.x / 2, size.y / 2 }, { 0.9f, 0.6f, 0.1f, 1.f });
		renderer.end_frame();
	}

	void check_present(const c_context& context) {
		const auto& result = result_of(context);
		const bool presented = result.m_present != frame_present::not_attempted && (result.m_present_hr == S_OK || result.m_present_hr == DXGI_STATUS_OCCLUDED);
		if (!presented)
			std::printf("recording %d issued %d signal 0x%08x status %d result 0x%08x lost %d\n", int(result.m_recording), result.m_issued, unsigned(result.m_signal_error),
				int(result.m_present), unsigned(result.m_present_hr), is_device_lost(context));
		FGUI_CHECK(presented);
	}

	void check_nothing_issued(const c_context& context) {
		const auto& result = result_of(context);
		if (result.m_issued || result.m_present != frame_present::not_attempted)
			std::printf("recording %d issued %d status %d result 0x%08x\n", int(result.m_recording), result.m_issued, int(result.m_present), unsigned(result.m_present_hr));
		FGUI_CHECK(!result.m_issued && result.m_present == frame_present::not_attempted);
	}

	void check_debug(const c_context& context) {
		ComPtr<ID3D12InfoQueue> messages;
		if (FAILED(get_dx12(context).device.As(&messages)))
			return;
		for (UINT64 i = 0; i < messages->GetNumStoredMessages(); ++i) {
			SIZE_T size = 0;
			messages->GetMessage(i, nullptr, &size);
			const std::unique_ptr<uint8_t[]> data(new uint8_t[size]);
			const auto message = reinterpret_cast<D3D12_MESSAGE*>(data.get());
			FGUI_CHECK(messages->GetMessage(i, message, &size) == S_OK);
			if (message->Severity <= D3D12_MESSAGE_SEVERITY_ERROR)
				std::printf("D3D12 #%d: %s\n", message->ID, message->pDescription);
			FGUI_CHECK(message->Severity > D3D12_MESSAGE_SEVERITY_ERROR);
		}
	}

	void check_custody(uint32_t entries, uint32_t retained) {
		const auto stats = get_retention_stats();
		if (stats.m_entries != entries || stats.m_retained_entries != retained)
			std::printf("entries %u retained %u events %u resources %u failure %d\n", stats.m_entries, stats.m_retained_entries, stats.m_retained_events,
				stats.m_retained_resources, int(stats.m_last_failure));
		FGUI_CHECK(stats.m_entries == entries && stats.m_retained_entries == retained);
	}

	// five frames and a new size
	void exercise(c_context& context) {
		limit(context);
		for (int i = 0; i < 5; ++i) {
			draw(context);
			check_present(context);
		}
		FGUI_CHECK(context.get_window()->set_client_size({ 400.f, 260.f }));
		draw(context); // takes the size over
		draw(context);
		check_present(context);
		const auto size = context.get_window()->get_size();
		const auto* const backend = s_backend_access::get(context.get_renderer());
		if (int(backend->get_width()) != size.x || int(backend->get_height()) != size.y)
			std::printf("buffers %ux%u, window %dx%d\n", backend->get_width(), backend->get_height(), size.x, size.y);
		FGUI_CHECK(int(backend->get_width()) == size.x && int(backend->get_height()) == size.y);
	}

	void check_plain(api which) {
		c_context context;
		FGUI_CHECK(start(which, context, small_window(false)));
		const HWND hwnd = context.get_window()->handle;
		exercise(context);

		// an owned window goes with its owner, which d3d12 only hides
		c_context tool;
		auto desc = small_window(true);
		desc.m_owner = hwnd;
		FGUI_CHECK(start_shown(tool, &desc));
		FGUI_CHECK(IsWindowVisible(tool.get_window()->handle));
		FGUI_CHECK(context.get_window()->close());
		FGUI_CHECK(!is_window_alive(context));
		FGUI_CHECK(!is_window_alive(tool) || !IsWindowVisible(tool.get_window()->handle));
		draw(context);
		check_nothing_issued(context);
		if (which == api::dx12)
			check_debug(context);
		context.shutdown();
		FGUI_CHECK(!IsWindow(hwnd));
		FGUI_CHECK(!is_window_alive(tool));
		check_custody(0, 0);
	}

	// without a trace of the composition tree
	void check_clear(api which) {
		c_context context;
		FGUI_CHECK(start(which, context, small_window(false, true)));
		const HWND hwnd = context.get_window()->handle;
		exercise(context);
		if (which == api::dx12)
			check_debug(context);
		context.shutdown();
		FGUI_CHECK(!IsWindow(hwnd));
		check_custody(0, 0);
	}

	// visible ones. returns what the last frame waited for
	frame_pace run_for(c_context& context, int milliseconds, float alpha = 1.f) {
		const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);
		s_frame_stats stats{};
		while (std::chrono::steady_clock::now() < end) {
			pump();
			FGUI_CHECK(is_window_alive(context));
			draw(context, alpha);
			if (result_of(context).m_issued)
				check_present(context);
			FGUI_CHECK(context.get_renderer()->get_frame_stats(stats));
		}
		return stats.m_pace;
	}

	void show_clear(api which, float opacity) {
		std::puts("3 s: a yellow box on faint blue at the upper left, what lies under it shows through. clicks go through as well");
		c_context context;
		auto desc = small_window(true, true);
		desc.m_frame = window_frame::none;
		desc.m_topmost = true;
		desc.m_accepts_focus = false;
		desc.m_click_through = true;
		desc.m_opacity = opacity;
		FGUI_CHECK(start(which, context, desc));
		limit(context);
		run_for(context, 1500, 0.4f);
		const auto at = context.get_window()->state().m_position;
		FGUI_CHECK(WindowFromPoint({ at.x + 100, at.y + 100 }) != context.get_window()->handle);
		run_for(context, 1500, 0.4f);
		if (which == api::dx12)
			check_debug(context);
	}
}

FGUI_TEST(window_chain_plain_dx11) { check_plain(api::dx11); }
FGUI_TEST(window_chain_plain_dx12) { check_plain(api::dx12); }
FGUI_TEST(window_chain_clear_dx11) { check_clear(api::dx11); }
FGUI_TEST(window_chain_clear_dx12) { check_clear(api::dx12); }

// the hook destroys the window while a frame is open. nothing may reach its swapchain any more
FGUI_TEST(window_chain_destroyed_dx12) {
	c_context context;
	auto desc = small_window(false, true); // its visual outlives the window
	desc.m_on_message = [](const s_window_message& message, LRESULT&, void*) {
		if (message.m_message == WM_APP)
			DestroyWindow(message.m_hwnd);
		return false;
	};
	FGUI_CHECK(start(api::dx12, context, desc));
	const HWND hwnd = context.get_window()->handle;
	limit(context);
	draw(context);
	check_present(context);

	auto& renderer = *context.get_renderer();
	renderer.begin_frame();
	renderer.draw_quad({ 0, 0 }, { 8, 8 }, { 1.f, 1.f, 1.f, 1.f });
	SendMessageW(hwnd, WM_APP, 0, 0);
	FGUI_CHECK(!IsWindow(hwnd) && !is_window_alive(context));
	renderer.end_frame();
	check_nothing_issued(context);
	for (int i = 0; i < 2; ++i) {
		draw(context);
		check_nothing_issued(context);
	}
	check_debug(context);
	context.shutdown();
	check_custody(0, 0);
}

// the gpu is held up, so the shutdown has no proof: everything stays with the hidden window until a later pass has it
FGUI_TEST(window_chain_retained_dx12) {
	s_context_config config;
	config.m_wait_timeout_ms = 200;
	c_context context(config);
	FGUI_CHECK(start(api::dx12, context, small_window(false, true)));
	const HWND hwnd = context.get_window()->handle;
	limit(context);
	draw(context);
	check_present(context);

	ComPtr<ID3D12Fence> gate;
	{
		auto& backend = get_dx12(context);
		FGUI_CHECK(SUCCEEDED(backend.device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&gate))));
		FGUI_CHECK(SUCCEEDED(backend.cmd_queue->Wait(gate.Get(), 1)));
	}
	draw(context);
	context.shutdown();
	check_custody(1, 1);
	FGUI_CHECK(IsWindow(hwnd));
	FGUI_CHECK(!IsWindowVisible(hwnd));

	FGUI_CHECK(SUCCEEDED(gate->Signal(1)));
	Sleep(300);
	{
		c_custody_guard next; // what the next initialize does first
		FGUI_CHECK(next.reserve());
		FGUI_CHECK(!IsWindow(hwnd));
	}
	check_custody(0, 0);
}

FGUI_TEST(window_chain_removed_dx12) {
	c_context context;
	FGUI_CHECK(start(api::dx12, context, small_window(false, true)));
	limit(context);
	draw(context);
	check_present(context);
	context.get_renderer()->wait_for_gpu();
	{
		ComPtr<ID3D12Device5> device;
		FGUI_CHECK(SUCCEEDED(get_dx12(context).device.As(&device)));
		device->RemoveDevice();
	}
	draw(context); // a slot that was never used is not asked for, so this one can still be issued
	FGUI_CHECK(is_device_lost(context));
	draw(context);
	check_nothing_issued(context);
	context.shutdown();
	check_custody(0, 0);

	FGUI_CHECK(start(api::dx12, context, small_window(false, true)));
	limit(context);
	draw(context);
	check_present(context);
}

FGUI_TEST(window_show_plain_dx12) {
	std::puts("5 s: a small window at the upper left. it is covered, uncovered, minimized and restored by itself");
	c_context context;
	auto desc = small_window(true);
	desc.m_topmost = true;
	FGUI_CHECK(start(api::dx12, context, desc));
	auto& own = *context.get_window();
	limit(context, true);
	FGUI_CHECK(run_for(context, 1000) == frame_pace::limited);

	{
		RECT outer{};
		FGUI_CHECK(GetWindowRect(own.handle, &outer));
		const std::unique_ptr<HWND__, decltype(&DestroyWindow)> cover(CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE, L"STATIC", L"cover", WS_POPUP,
			outer.left - 8, outer.top - 8, outer.right - outer.left + 16, outer.bottom - outer.top + 16, nullptr, nullptr, nullptr, nullptr), DestroyWindow);
		FGUI_CHECK(cover);
		ShowWindow(cover.get(), SW_SHOWNA);
		FGUI_CHECK(run_for(context, 1000) == frame_pace::covered && own.state().m_covered);
	}
	run_for(context, 250); // seen again within 0.1 s, and one frame that does not wait for it any more
	FGUI_CHECK(!own.state().m_covered && run_for(context, 750) == frame_pace::limited);

	FGUI_CHECK(own.set_mode(window_mode::minimized));
	FGUI_CHECK(run_for(context, 1000) == frame_pace::minimized && own.state().m_mode == window_mode::minimized);
	FGUI_CHECK(own.set_mode(window_mode::normal));
	FGUI_CHECK(run_for(context, 1000) == frame_pace::limited);
	check_debug(context);
}

FGUI_TEST(window_show_clear_dx11) { show_clear(api::dx11, 1.f); }
FGUI_TEST(window_show_clear_dx12) { show_clear(api::dx12, 1.f); }
FGUI_TEST(window_show_faint_dx11) { show_clear(api::dx11, 0.5f); }
FGUI_TEST(window_show_faint_dx12) { show_clear(api::dx12, 0.5f); }

FGUI_TEST(window_show_edges_dx12) {
	std::puts("7 s: a window without a title bar, then maximized, then fullscreen. look at all four edges and at the taskbar");
	c_context context;
	auto desc = small_window(true);
	desc.m_frame = window_frame::custom;
	FGUI_CHECK(start(api::dx12, context, desc));
	auto& own = *context.get_window();
	limit(context);
	run_for(context, 1000);
	MONITORINFO monitor{};
	monitor.cbSize = sizeof(monitor);
	FGUI_CHECK(GetMonitorInfoW(MonitorFromWindow(own.handle, MONITOR_DEFAULTTONEAREST), &monitor));
	const auto fills = [&](const RECT& area) {
		const auto& state = own.state();
		return state.m_position.x == area.left && state.m_position.y == area.top && state.m_size.x == area.right - area.left && state.m_size.y == area.bottom - area.top;
	};
	FGUI_CHECK(own.set_mode(window_mode::maximized));
	run_for(context, 3000);
	FGUI_CHECK(fills(monitor.rcWork) && own.set_fullscreen(true));
	run_for(context, 3000);
	FGUI_CHECK(fills(monitor.rcMonitor) && own.set_fullscreen(false));
	check_debug(context);
}

// opaque, borderless and as large as the monitor: here the picture can go past dwm to the display
FGUI_TEST(window_show_full_dx12) {
	std::puts("3 s: the whole monitor in blue with a yellow box");
	c_context context;
	auto desc = small_window(true);
	desc.m_frame = window_frame::none;
	desc.m_fullscreen = true;
	FGUI_CHECK(start(api::dx12, context, desc));
	limit(context);
	run_for(context, 3000);
	check_debug(context);
}
