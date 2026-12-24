#include "test.h"
#include "unpaced.h"
#include "window_backend.h"

#include <chrono>
#include <cmath>
#include <functional>
#include <string>
#include <thread>

// library windows that exist, on the private desktop of the batch, with a backend that only records. messages are sent, nobody
// looks at a picture. window_chain_tests.cpp has the few with a swapchain
namespace {
	using namespace fgui;
	using namespace fgui::tests;

	bool start(c_context& context, const s_window_desc& desc) { return start_shown(context, &desc); }

	s_window_desc hidden() {
		s_window_desc desc;
		desc.m_title = "live";
		desc.m_size = { 400.f, 300.f };
		desc.m_position = vec2i(120, 90);
		desc.m_visible = false;
		return desc;
	}

	void pump() {
		MSG msg{};
		while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
			DispatchMessageW(&msg);
	}

	void frame(c_context& context) {
		context.get_renderer()->begin_frame();
		context.get_renderer()->end_frame();
	}

	RECT client_of(HWND hwnd) {
		RECT client{};
		FGUI_CHECK(GetClientRect(hwnd, &client));
		MapWindowPoints(hwnd, nullptr, reinterpret_cast<POINT*>(&client), 2);
		return client;
	}

	bool near_to(float a, float b) { return std::abs(a - b) <= 1.f; }

	void check_frames() {
		for (const auto shape : { window_frame::system, window_frame::custom, window_frame::none }) {
			for (const bool transparent : { false, true }) {
				c_context context;
				auto desc = hidden();
				desc.m_frame = shape;
				desc.m_transparent = transparent;
				desc.m_min_size = { 200.f, 150.f };
				FGUI_CHECK(start(context, desc));
				auto& own = *context.get_window();
				unpace(context);

				const auto client = client_of(own.handle);
				FGUI_CHECK(client.left == 120 && client.top == 90);
				auto now = own.desc();
				FGUI_CHECK(now.m_title == "live" && now.m_frame == shape && near_to(now.m_size.m_x, 400.f) && near_to(now.m_size.m_y, 300.f));
				FGUI_CHECK(now.m_position && now.m_position->x == 120 && now.m_position->y == 90 && !now.m_visible && now.m_min_size.m_x == 200.f);
				const auto& state = own.state();
				FGUI_CHECK(state.m_size.x == client.right - client.left && state.m_position.x == 120 && !state.m_visible && !state.m_moved && !state.m_resized);

				FGUI_CHECK(own.set_position({ 200, 160 }) && own.set_client_size({ 500.f, 350.f }));
				frame(context); // skipped, the size is new
				FGUI_CHECK(state.m_moved && state.m_resized && state.m_position.x == 200);
				frame(context);
				FGUI_CHECK(!state.m_moved && !state.m_resized);
				FGUI_CHECK(own.set_client_size({ 100.f, 100.f }) && near_to(own.desc().m_size.m_x, 200.f)); // kept within the limits
				FGUI_CHECK(!own.set_client_size({ 0.f, 100.f }) && !own.set_opacity(2.f) && !own.set_title("\xff") && !own.set_size_limits({ 300.f, 0.f }, { 200.f, 0.f }));

				// every shape into every other one, the client area stays
				const auto before = client_of(own.handle);
				for (const auto next : { window_frame::custom, window_frame::none, window_frame::system }) {
					FGUI_CHECK(own.set_frame(next) && own.desc().m_frame == next);
					const auto after = client_of(own.handle);
					FGUI_CHECK(EqualRect(&before, &after));
				}
				FGUI_CHECK(own.set_resizable(false) && !(GetWindowLongPtrW(own.handle, GWL_STYLE) & WS_THICKFRAME));
				FGUI_CHECK(own.set_opacity(0.5f) == transparent && own.set_click_through(true) == transparent && own.set_opacity(1.f));
				FGUI_CHECK(own.set_topmost(true) && (GetWindowLongPtrW(own.handle, GWL_EXSTYLE) & WS_EX_TOPMOST));
				FGUI_CHECK(own.set_buttons(window_button_minimize) && own.set_title("other") && own.desc().m_title == "other");

				bool elsewhere = true;
				std::thread([&] {
					elsewhere = own.set_title("x") || own.set_topmost(false) || own.close() || own.desc().m_title == "other";
				}).join();
				FGUI_CHECK(!elsewhere);
			}
		}
	}

	void check_close() {
		c_context context;
		auto desc = hidden();
		desc.m_ask_before_close = true;
		FGUI_CHECK(start(context, desc));
		unpace(context);
		auto& own = *context.get_window();
		const HWND hwnd = own.handle;
		frame(context);
		SendMessageW(hwnd, WM_CLOSE, 0, 0);
		FGUI_CHECK(is_window_alive(context) && !own.state().m_close_requested);
		frame(context);
		FGUI_CHECK(own.state().m_close_requested);
		frame(context);
		FGUI_CHECK(!own.state().m_close_requested);

		context.get_renderer()->begin_frame();
		FGUI_CHECK(own.close() && !own.handle && !is_window_alive(context) && !own.close());
		context.get_renderer()->end_frame();
		FGUI_CHECK(context.get_renderer()->time_to_next_frame() == -1.f);
		context.shutdown();
		FGUI_CHECK(!IsWindow(hwnd));

		// without the button only the program closes it
		desc.m_ask_before_close = false;
		desc.m_buttons = window_button_minimize;
		FGUI_CHECK(start(context, desc));
		SendMessageW(context.get_window()->handle, WM_SYSCOMMAND, SC_CLOSE, 0);
		FGUI_CHECK(is_window_alive(context) && context.get_window()->close() && !is_window_alive(context));
	}

	struct s_hook {
		c_context* m_context = nullptr;
		UINT m_end = 0; // shuts the context down in this message
		int m_seen = 0;
		bool m_first = false, m_last = false;
	};

	bool on_message(const s_window_message& message, LRESULT& result, void* user) {
		auto& hook = *static_cast<s_hook*>(user);
		hook.m_first |= message.m_message == WM_CREATE;
		hook.m_last |= message.m_message == WM_DESTROY;
		if (message.m_message == WM_APP) {
			result = 42;
			return true;
		}
		if (hook.m_context && message.m_message == hook.m_end) {
			++hook.m_seen;
			std::exchange(hook.m_context, nullptr)->shutdown();
		}
		return false;
	}

	void check_hook() {
		for (const UINT end : { WM_SIZE, WM_CLOSE, WM_WINDOWPOSCHANGED, WM_STYLECHANGED, WM_SETTEXT, WM_SHOWWINDOW, WM_GETMINMAXINFO, WM_NCCALCSIZE, WM_SETICON }) {
			c_context context;
			s_hook hook;
			auto desc = hidden();
			desc.m_frame = window_frame::custom;
			desc.m_transparent = true;
			desc.m_on_message = on_message;
			desc.m_user = &hook;
			FGUI_CHECK(start(context, desc) && hook.m_first);
			unpace(context);
			auto& own = *context.get_window();
			const HWND hwnd = own.handle;
			FGUI_CHECK(SendMessageW(hwnd, WM_APP, 0, 0) == 42);
			frame(context);

			hook.m_context = &context;
			hook.m_end = end;
			const bool changed = end == WM_CLOSE ? own.close() : end == WM_STYLECHANGED ? own.set_opacity(0.5f) : end == WM_SETTEXT ? own.set_title("end") :
				end == WM_SHOWWINDOW ? own.set_visible(true) : end == WM_NCCALCSIZE ? own.set_frame(window_frame::system) :
				end == WM_SETICON ? own.set_icon(nullptr) : own.set_client_size({ 500.f, 350.f });
			FGUI_CHECK(hook.m_seen == 1 && !context.get_window() && changed == (end == WM_CLOSE));
			pump();
			FGUI_CHECK(!IsWindow(hwnd) && hook.m_last);
			// nothing is left that would be in the way of the next one
			desc.m_on_message = nullptr;
			FGUI_CHECK(start(context, desc));
		}
	}

	void check_messages() {
		c_context context;
		auto desc = hidden();
		desc.m_frame = window_frame::custom;
		FGUI_CHECK(start(context, desc));
		unpace(context);
		auto& own = *context.get_window();
		const HWND hwnd = own.handle;
		const auto client = client_of(hwnd);
		RECT outer{};
		FGUI_CHECK(GetWindowRect(hwnd, &outer) && outer.top == client.top && outer.left < client.left && outer.right > client.right && outer.bottom > client.bottom);

		// both forms of the message
		WINDOWPOS position{};
		NCCALCSIZE_PARAMS sizes{};
		sizes.rgrc[0] = outer;
		sizes.lppos = &position; // windows refuses the message without it
		FGUI_CHECK(!SendMessageW(hwnd, WM_NCCALCSIZE, TRUE, reinterpret_cast<LPARAM>(&sizes)) && EqualRect(&sizes.rgrc[0], &client));
		RECT single = outer;
		FGUI_CHECK(!SendMessageW(hwnd, WM_NCCALCSIZE, FALSE, reinterpret_cast<LPARAM>(&single)) && EqualRect(&single, &client));

		FGUI_CHECK(own.set_regions({ { s_rectf::from_edges(0, 0, 400, 30), window_part::caption }, { s_rectf::from_edges(300, 0, 340, 30), window_part::maximize_button },
			{ s_rectf::from_edges(340, 0, 400, 30), window_part::client } }, 1.f));
		const s_window_region many[33];
		FGUI_CHECK(!own.set_regions(many, 33, 1.f) && !own.set_regions(many, 1, 0.f));
		const auto hit = [&](int x, int y) { return SendMessageW(hwnd, WM_NCHITTEST, 0, MAKELPARAM(client.left + x, client.top + y)); };
		FGUI_CHECK(hit(100, 20) == HTCAPTION && hit(320, 20) == HTMAXBUTTON && hit(320, 0) == HTMAXBUTTON && hit(350, 2) == HTCLIENT && hit(100, 1) == HTTOP && hit(100, 200) == HTCLIENT);
		FGUI_CHECK(hit(-3, 100) == HTLEFT && hit(100, client.bottom - client.top + 3) == HTBOTTOM);

		// the mouse over the maximize button is input like any other
		auto& pushed = context.get_input();
		const auto at = MAKELPARAM(client.left + 320, client.top + 20);
		SendMessageW(hwnd, WM_NCMOUSEMOVE, HTMAXBUTTON, at);
		SendMessageW(hwnd, WM_NCLBUTTONDOWN, HTMAXBUTTON, at);
		FGUI_CHECK(GetCapture() == hwnd);
		context.get_renderer()->begin_frame();
		FGUI_CHECK(pushed.state().mouse_pos.x == 320 && pushed.state().mouse_pos.y == 20 && pushed.state().mouse_down[0]);
		context.get_renderer()->end_frame();
		SendMessageW(hwnd, WM_LBUTTONUP, 0, MAKELPARAM(320, 20));
		context.get_renderer()->begin_frame();
		FGUI_CHECK(!pushed.state().mouse_down[0] && GetCapture() != hwnd);
		context.get_renderer()->end_frame();

		// another scale: the same units, and a window that counts in pixels keeps them
		const auto before = own.desc();
		SIZE scaled{};
		if (SendMessageW(hwnd, WM_GETDPISCALEDSIZE, 192, reinterpret_cast<LPARAM>(&scaled)))
			FGUI_CHECK(scaled.cx > outer.right - outer.left && scaled.cy > outer.bottom - outer.top);
		RECT suggested{ 60, 60, 760, 560 };
		SendMessageW(hwnd, WM_DPICHANGED, MAKELONG(192, 192), reinterpret_cast<LPARAM>(&suggested));
		RECT placed{};
		FGUI_CHECK(GetWindowRect(hwnd, &placed) && EqualRect(&placed, &suggested));

		// a size that the user cannot change
		FGUI_CHECK(own.set_client_size(before.m_size) && own.set_resizable(false));
		MINMAXINFO info{};
		SendMessageW(hwnd, WM_GETMINMAXINFO, 0, reinterpret_cast<LPARAM>(&info));
		FGUI_CHECK(info.ptMinTrackSize.x == info.ptMaxTrackSize.x && info.ptMinTrackSize.y == info.ptMaxTrackSize.y && info.ptMinTrackSize.x);
		FGUI_CHECK(hit(100, 1) == HTBORDER && own.set_client_size({ 420.f, 310.f }) && near_to(own.desc().m_size.m_x, 420.f));
	}

	void check_fullscreen() {
		for (const auto shape : { window_frame::system, window_frame::custom, window_frame::none }) {
			c_context context;
			auto desc = hidden();
			desc.m_frame = shape;
			FGUI_CHECK(start(context, desc));
			unpace(context);
			auto& own = *context.get_window();
			const HWND hwnd = own.handle;
			MONITORINFO monitor{};
			monitor.cbSize = sizeof(monitor);
			FGUI_CHECK(GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitor));
			const auto fills = [&](const RECT& area) {
				const auto client = client_of(hwnd);
				return EqualRect(&client, &area) != FALSE;
			};
			const auto normal = client_of(hwnd);

			// hidden first, then the same shown, also from and to a maximized one
			FGUI_CHECK(own.set_fullscreen(true) && fills(monitor.rcMonitor) && own.desc().m_fullscreen && !IsWindowVisible(hwnd));
			FGUI_CHECK(near_to(own.desc().m_size.m_x, 400.f) && own.desc().m_position->x == normal.left && own.desc().m_position->y == normal.top);
			FGUI_CHECK(own.set_fullscreen(false) && !IsWindowVisible(hwnd) && fills(normal));
			FGUI_CHECK(own.set_visible(true) && IsWindowVisible(hwnd) && fills(normal));

			FGUI_CHECK(own.set_mode(window_mode::maximized) && IsZoomed(hwnd));
			if (shape != window_frame::system)
				FGUI_CHECK(fills(monitor.rcWork)); // no pixel under the taskbar or beyond the monitor
			FGUI_CHECK(own.set_fullscreen(true) && fills(monitor.rcMonitor) && own.desc().m_mode == window_mode::maximized);
			frame(context);
			FGUI_CHECK(own.state().m_fullscreen && own.state().m_mode_changed);
			FGUI_CHECK(own.set_fullscreen(false) && IsZoomed(hwnd));
			FGUI_CHECK(own.set_mode(window_mode::normal) && !IsZoomed(hwnd) && fills(normal));
			FGUI_CHECK(own.set_fullscreen(true) && own.set_mode(window_mode::normal) && !own.desc().m_fullscreen && fills(normal));

			FGUI_CHECK(own.set_mode(window_mode::minimized) && IsIconic(hwnd) && own.desc().m_mode == window_mode::minimized);
			FGUI_CHECK(near_to(own.desc().m_size.m_x, 400.f) && own.desc().m_position->x == normal.left);
			frame(context);
			FGUI_CHECK(own.state().m_mode == window_mode::minimized && own.state().m_size.x == normal.right - normal.left);
		}
	}

	void check_pace() {
		c_context context;
		auto desc = hidden();
		FGUI_CHECK(start(context, desc));
		auto& renderer = *context.get_renderer();
		FGUI_CHECK(renderer.frame_pacing().m_minimized_fps == 10.f && renderer.frame_pacing().m_covered_fps == 10.f);

		// hidden counts as minimized
		renderer.set_frame_stats(true);
		const auto begin = std::chrono::steady_clock::now();
		for (int i = 0; i < 4; ++i) {
			pump(); // one that lies in the queue would end every wait
			frame(context);
		}
		const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
		s_frame_stats stats{};
		FGUI_CHECK(renderer.get_frame_stats(stats) && stats.m_pace == frame_pace::minimized && seconds > 0.25);

		// each message gives a frame at once
		pump();
		SendMessageW(context.get_window()->handle, WM_CHAR, 'a', 0);
		FGUI_CHECK(renderer.time_to_next_frame() <= 0.01f);
		unpace(context);
		FGUI_CHECK(renderer.time_to_next_frame() == 0.f);
	}

	void check_refusals() {
		c_context context;
		auto desc = hidden();
		desc.m_opacity = 3.f;
		FGUI_CHECK(!start(context, desc) && !context.get_window() && !context.get_renderer());
		desc.m_opacity = 0.5f; // without m_transparent
		FGUI_CHECK(!start(context, desc) && !context.get_window());
		desc = hidden();
		desc.m_frame = window_frame::none;
		desc.m_parent = GetDesktopWindow(); // of another thread
		FGUI_CHECK(!start(context, desc) && !context.get_window());

		// a hook that refuses the window leaves no class behind
		desc = hidden();
		desc.m_class_style = CS_DBLCLKS;
		desc.m_on_message = [](const s_window_message& message, LRESULT& result, void*) {
			result = -1;
			return message.m_message == WM_CREATE;
		};
		FGUI_CHECK(!start(context, desc) && !context.get_window());
		WNDCLASSEXW left{};
		left.cbSize = sizeof(left);
		FGUI_CHECK(!GetClassInfoExW(GetModuleHandleW(nullptr), L"FlashGUIWindowClass_8", &left));
		desc.m_on_message = nullptr;
		FGUI_CHECK(start(context, desc));
		FGUI_CHECK(start(context, hidden())); // active already, the descriptor is ignored
	}

	void check_child() {
		c_context outer, inner;
		FGUI_CHECK(start(outer, hidden()));
		auto desc = hidden();
		desc.m_frame = window_frame::none;
		desc.m_parent = outer.get_window()->handle;
		desc.m_position = vec2i(10, 20);
		desc.m_size = { 100.f, 80.f };
		FGUI_CHECK(start(inner, desc));
		auto& own = *inner.get_window();
		const auto parent = client_of(outer.get_window()->handle), child = client_of(own.handle);
		FGUI_CHECK(GetParent(own.handle) == outer.get_window()->handle && child.left == parent.left + 10 && child.top == parent.top + 20);
		FGUI_CHECK(own.desc().m_position->x == 10 && own.desc().m_position->y == 20 && own.set_position({ 30, 40 }) && own.desc().m_position->x == 30);
		FGUI_CHECK(!own.set_fullscreen(true) && !own.set_topmost(true) && !own.set_opacity(0.5f) && !own.set_frame(window_frame::system) && !own.set_mode(window_mode::maximized));
		inner.shutdown();
		outer.shutdown();
	}

	// the fixed window of initialize(buffer_count) takes every setter too
	void check_fixed() {
		c_context context;
		FGUI_CHECK(start_shown(context, nullptr) && unpace(context));
		auto& own = *context.get_window();
		const auto desc = own.desc();
		FGUI_CHECK(desc.m_title == "FlashGUI" && desc.m_size.m_x == 800.f && desc.m_size.m_y == 600.f && !desc.m_scale_with_dpi && desc.m_visible);
		FGUI_CHECK(GetWindowLongPtrW(own.handle, GWL_STYLE) & WS_THICKFRAME);
		FGUI_CHECK(own.set_title("mine") && own.set_resizable(false) && own.set_client_size({ 640.f, 480.f }) && own.desc().m_size.m_x == 640.f);
		RECT suggested{ 60, 60, 760, 560 }, before{}, after{};
		GetWindowRect(own.handle, &before);
		SendMessageW(own.handle, WM_DPICHANGED, MAKELONG(192, 192), reinterpret_cast<LPARAM>(&suggested));
		FGUI_CHECK(GetWindowRect(own.handle, &after) && EqualRect(&before, &after)); // as ever
	}

	// a window of the host: no setter touches it
	void check_borrowed() {
		const std::unique_ptr<HWND__, decltype(&DestroyWindow)> host(CreateWindowExW(0, L"STATIC", L"host", WS_POPUP, 0, 0, 160, 120, nullptr, nullptr, nullptr, nullptr), DestroyWindow);
		c_context context;
		FGUI_CHECK(host && start_shown(context, nullptr, host.get()));
		auto& own = *context.get_window();
		FGUI_CHECK(!own.set_title("x") && !own.set_client_size({ 100.f, 100.f }) && !own.close() && !own.set_regions({}, 1.f) && !own.show_system_menu());
		FGUI_CHECK(own.desc().m_title == "FlashGUI" && !own.state().m_visible && IsWindow(host.get()));
		const auto& pacing = context.get_renderer()->frame_pacing();
		FGUI_CHECK(!pacing.m_minimized_fps && !pacing.m_covered_fps && context.get_renderer()->time_to_next_frame() == 0.f);
		context.shutdown();
	}
}

FGUI_TEST(window_live_frames) { check_frames(); }
FGUI_TEST(window_live_close) { check_close(); }
FGUI_TEST(window_live_hook) { check_hook(); }
FGUI_TEST(window_live_messages) { check_messages(); }
FGUI_TEST(window_live_fullscreen) { check_fullscreen(); }
FGUI_TEST(window_live_pace) { check_pace(); }
FGUI_TEST(window_live_refusals) { check_refusals(); }
FGUI_TEST(window_live_child) { check_child(); }
FGUI_TEST(window_live_fixed) { check_fixed(); }
FGUI_TEST(window_live_borrowed) { check_borrowed(); }
