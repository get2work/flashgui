#include "test.h"
#include "unpaced.h"
#include "window_backend.h"
#include "../flashgui/window_frame.h"

#include <algorithm>
#include <chrono>
#include <functional>
#include <string>
#include <thread>

// library windows that exist, on the private desktop of the batch, with a backend that only records. messages are sent, nobody
// looks at a picture. window_chain_tests.cpp has the few with a swapchain. a check that fails does not end its case, see c_findings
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

	const char* name_of(window_frame shape) { return shape == window_frame::system ? "system" : shape == window_frame::custom ? "custom" : "none"; }
	DWORD style_of(HWND hwnd, int index) { return static_cast<DWORD>(GetWindowLongPtrW(hwnd, index)); }

	void check_frames() {
		c_findings found;
		for (const auto shape : { window_frame::system, window_frame::custom, window_frame::none }) {
			for (const bool transparent : { false, true }) {
				c_context context;
				auto desc = hidden();
				desc.m_frame = shape;
				desc.m_transparent = transparent;
				desc.m_min_size = { 200.f, 150.f };
				found.at(std::string(name_of(shape)) + (transparent ? ", transparent" : ""));
				FGUI_CHECK(start(context, desc));
				auto& own = *context.get_window();
				unpace(context);

				const auto client = client_of(own.handle);
				FGUI_SAME(found, client.left, 120);
				FGUI_SAME(found, client.top, 90);
				const auto now = own.desc();
				FGUI_SAME(found, now.m_title, "live");
				FGUI_SAME(found, now.m_frame, shape);
				FGUI_CLOSE(found, now.m_size.m_x, 400.f);
				FGUI_CLOSE(found, now.m_size.m_y, 300.f);
				FGUI_CHECK(now.m_position);
				FGUI_SAME(found, now.m_position->x, 120);
				FGUI_SAME(found, now.m_position->y, 90);
				FGUI_SAME(found, now.m_visible, false);
				FGUI_SAME(found, now.m_min_size.m_x, 200.f);
				const auto& state = own.state();
				FGUI_SAME(found, state.m_size.x, client.right - client.left);
				FGUI_SAME(found, state.m_position.x, 120);
				FGUI_SAME(found, state.m_visible, false);
				FGUI_SAME(found, state.m_moved, false);
				FGUI_SAME(found, state.m_resized, false);

				FGUI_HOLDS(found, own.set_position({ 200, 160 }));
				FGUI_HOLDS(found, own.set_client_size({ 500.f, 350.f }));
				frame(context); // skipped, the size is new
				FGUI_SAME(found, state.m_moved, true);
				FGUI_SAME(found, state.m_resized, true);
				FGUI_SAME(found, state.m_position.x, 200);
				frame(context);
				FGUI_SAME(found, state.m_moved, false);
				FGUI_SAME(found, state.m_resized, false);
				FGUI_HOLDS(found, own.set_client_size({ 100.f, 100.f }));
				FGUI_CLOSE(found, own.desc().m_size.m_x, 200.f); // kept within the limits
				FGUI_SAME(found, own.set_client_size({ 0.f, 100.f }), false);
				FGUI_SAME(found, own.set_opacity(2.f), false);
				FGUI_SAME(found, own.set_title("\xff"), false);
				FGUI_SAME(found, own.set_size_limits({ 300.f, 0.f }, { 200.f, 0.f }), false);

				// every shape into every other one, the client area stays
				const auto before = client_of(own.handle);
				for (const auto next : { window_frame::custom, window_frame::none, window_frame::system }) {
					FGUI_HOLDS(found, own.set_frame(next));
					FGUI_SAME(found, own.desc().m_frame, next);
					FGUI_SAME(found, client_of(own.handle), before);
				}
				FGUI_HOLDS(found, own.set_resizable(false));
				FGUI_SAME(found, style_of(own.handle, GWL_STYLE) & WS_THICKFRAME, 0);
				FGUI_SAME(found, own.set_opacity(0.5f), transparent);
				FGUI_SAME(found, own.set_click_through(true), transparent);
				FGUI_HOLDS(found, own.set_opacity(1.f));
				FGUI_HOLDS(found, own.set_topmost(true));
				FGUI_SAME(found, style_of(own.handle, GWL_EXSTYLE) & WS_EX_TOPMOST, WS_EX_TOPMOST);
				FGUI_HOLDS(found, own.set_buttons(window_button_minimize));
				FGUI_HOLDS(found, own.set_title("other"));
				FGUI_SAME(found, own.desc().m_title, "other");

				bool elsewhere = true;
				std::thread([&] {
					elsewhere = own.set_title("x") || own.set_topmost(false) || own.close() || own.desc().m_title == "other";
				}).join();
				FGUI_SAME(found, elsewhere, false);
			}
		}
		FGUI_DONE(found);
	}

	void check_close() {
		c_findings found;
		c_context context;
		auto desc = hidden();
		desc.m_ask_before_close = true;
		FGUI_CHECK(start(context, desc));
		unpace(context);
		auto& own = *context.get_window();
		const HWND hwnd = own.handle;
		frame(context);
		SendMessageW(hwnd, WM_CLOSE, 0, 0);
		FGUI_CHECK(is_window_alive(context));
		FGUI_SAME(found, own.state().m_close_requested, false);
		frame(context);
		FGUI_SAME(found, own.state().m_close_requested, true);
		frame(context);
		FGUI_SAME(found, own.state().m_close_requested, false);

		context.get_renderer()->begin_frame();
		FGUI_HOLDS(found, own.close());
		FGUI_SAME(found, own.handle != nullptr, false);
		FGUI_SAME(found, is_window_alive(context), false);
		FGUI_SAME(found, own.close(), false);
		context.get_renderer()->end_frame();
		FGUI_SAME(found, context.get_renderer()->time_to_next_frame(), -1.f);
		context.shutdown();
		FGUI_SAME(found, IsWindow(hwnd), FALSE);

		// without the button only the program closes it
		desc.m_ask_before_close = false;
		desc.m_buttons = window_button_minimize;
		FGUI_CHECK(start(context, desc));
		SendMessageW(context.get_window()->handle, WM_SYSCOMMAND, SC_CLOSE, 0);
		FGUI_CHECK(is_window_alive(context));
		FGUI_HOLDS(found, context.get_window()->close());
		FGUI_SAME(found, is_window_alive(context), false);
		FGUI_DONE(found);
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
		c_findings found;
		for (const UINT end : { WM_SIZE, WM_CLOSE, WM_WINDOWPOSCHANGED, WM_STYLECHANGED, WM_SETTEXT, WM_SHOWWINDOW, WM_GETMINMAXINFO, WM_NCCALCSIZE, WM_SETICON }) {
			char name[24];
			sprintf_s(name, "ends in 0x%04x", end);
			found.at(name);
			c_context context;
			s_hook hook;
			auto desc = hidden();
			desc.m_frame = window_frame::custom;
			desc.m_transparent = true;
			desc.m_on_message = on_message;
			desc.m_user = &hook;
			FGUI_CHECK(start(context, desc));
			FGUI_SAME(found, hook.m_first, true);
			unpace(context);
			auto& own = *context.get_window();
			const HWND hwnd = own.handle;
			FGUI_SAME(found, SendMessageW(hwnd, WM_APP, 0, 0), 42);
			frame(context);

			hook.m_context = &context;
			hook.m_end = end;
			const bool changed = end == WM_CLOSE ? own.close() : end == WM_STYLECHANGED ? own.set_opacity(0.5f) : end == WM_SETTEXT ? own.set_title("end") :
				end == WM_SHOWWINDOW ? own.set_visible(true) : end == WM_NCCALCSIZE ? own.set_frame(window_frame::system) :
				end == WM_SETICON ? own.set_icon(nullptr) : own.set_client_size({ 500.f, 350.f });
			FGUI_SAME(found, hook.m_seen, 1);
			FGUI_CHECK(!context.get_window()); // else the hook still holds what this round frees
			FGUI_SAME(found, changed, end == WM_CLOSE);
			pump();
			FGUI_SAME(found, IsWindow(hwnd), FALSE);
			FGUI_SAME(found, hook.m_last, true);
			// nothing is left that would be in the way of the next one
			desc.m_on_message = nullptr;
			FGUI_HOLDS(found, start(context, desc));
		}
		FGUI_DONE(found);
	}

	void check_messages() {
		c_findings found;
		c_context context;
		auto desc = hidden();
		desc.m_frame = window_frame::custom;
		FGUI_CHECK(start(context, desc));
		unpace(context);
		auto& own = *context.get_window();
		const HWND hwnd = own.handle;
		const auto client = client_of(hwnd);
		RECT outer{};
		FGUI_CHECK(GetWindowRect(hwnd, &outer));
		FGUI_SAME(found, outer.top, client.top);
		FGUI_SAME(found, outer.left < client.left, true);
		FGUI_SAME(found, outer.right > client.right, true);
		FGUI_SAME(found, outer.bottom > client.bottom, true);

		// both forms of the message
		WINDOWPOS position{};
		NCCALCSIZE_PARAMS sizes{};
		sizes.rgrc[0] = outer;
		sizes.lppos = &position; // windows refuses the message without it
		FGUI_SAME(found, SendMessageW(hwnd, WM_NCCALCSIZE, TRUE, reinterpret_cast<LPARAM>(&sizes)), 0);
		FGUI_SAME(found, sizes.rgrc[0], client);
		RECT single = outer;
		FGUI_SAME(found, SendMessageW(hwnd, WM_NCCALCSIZE, FALSE, reinterpret_cast<LPARAM>(&single)), 0);
		FGUI_SAME(found, single, client);

		FGUI_HOLDS(found, own.set_regions({ { s_rectf::from_edges(0, 0, 400, 30), window_part::caption }, { s_rectf::from_edges(300, 0, 340, 30), window_part::maximize_button },
			{ s_rectf::from_edges(340, 0, 400, 30), window_part::client } }, 1.f));
		const s_window_region many[33];
		FGUI_SAME(found, own.set_regions(many, 33, 1.f), false);
		FGUI_SAME(found, own.set_regions(many, 1, 0.f), false);
		// a point of the client area where that is now, a message further down moves the window
		const auto hit = [hwnd](int x, int y) {
			const auto now = client_of(hwnd);
			return SendMessageW(hwnd, WM_NCHITTEST, 0, MAKELPARAM(now.left + x, now.top + y));
		};
		FGUI_SAME(found, hit(100, 20), HTCAPTION);
		FGUI_SAME(found, hit(320, 20), HTMAXBUTTON);
		FGUI_SAME(found, hit(320, 0), HTMAXBUTTON);
		FGUI_SAME(found, hit(350, 2), HTCLIENT);
		FGUI_SAME(found, hit(100, 1), HTTOP);
		FGUI_SAME(found, hit(100, 200), HTCLIENT);
		FGUI_SAME(found, hit(-3, 100), HTLEFT);
		FGUI_SAME(found, hit(100, client.bottom - client.top + 3), HTBOTTOM);

		// the mouse over the maximize button is input like any other
		auto& pushed = context.get_input();
		const auto at = MAKELPARAM(client.left + 320, client.top + 20);
		SendMessageW(hwnd, WM_NCMOUSEMOVE, HTMAXBUTTON, at);
		SendMessageW(hwnd, WM_NCLBUTTONDOWN, HTMAXBUTTON, at);
		FGUI_SAME(found, GetCapture() == hwnd, true);
		context.get_renderer()->begin_frame();
		FGUI_SAME(found, pushed.state().mouse_pos.x, 320);
		FGUI_SAME(found, pushed.state().mouse_pos.y, 20);
		FGUI_SAME(found, pushed.state().mouse_down[0], true);
		context.get_renderer()->end_frame();
		SendMessageW(hwnd, WM_LBUTTONUP, 0, MAKELPARAM(320, 20));
		context.get_renderer()->begin_frame();
		FGUI_SAME(found, pushed.state().mouse_down[0], false);
		FGUI_SAME(found, GetCapture() == hwnd, false);
		context.get_renderer()->end_frame();

		// another scale: the same units, and a window that counts in pixels keeps them
		const auto before = own.desc();
		SIZE scaled{};
		if (SendMessageW(hwnd, WM_GETDPISCALEDSIZE, 192, reinterpret_cast<LPARAM>(&scaled))) {
			FGUI_SAME(found, scaled.cx > outer.right - outer.left, true);
			FGUI_SAME(found, scaled.cy > outer.bottom - outer.top, true);
		}
		RECT suggested{ 60, 60, 760, 560 };
		SendMessageW(hwnd, WM_DPICHANGED, MAKELONG(192, 192), reinterpret_cast<LPARAM>(&suggested));
		RECT placed{};
		FGUI_HOLDS(found, GetWindowRect(hwnd, &placed));
		FGUI_SAME(found, placed, suggested);

		// a size that the user cannot change
		FGUI_HOLDS(found, own.set_client_size(before.m_size));
		FGUI_HOLDS(found, own.set_resizable(false));
		MINMAXINFO info{};
		SendMessageW(hwnd, WM_GETMINMAXINFO, 0, reinterpret_cast<LPARAM>(&info));
		FGUI_SAME(found, info.ptMinTrackSize.x, info.ptMaxTrackSize.x);
		FGUI_SAME(found, info.ptMinTrackSize.y, info.ptMaxTrackSize.y);
		FGUI_SAME(found, info.ptMinTrackSize.x > 0, true);
		// so its title bar can be dragged at the upper edge as well, and without one nothing happens there. as in window_hit_live
		FGUI_SAME(found, hit(100, 1), HTCAPTION);
		FGUI_HOLDS(found, own.set_regions({}, 1.f));
		FGUI_SAME(found, hit(100, 1), HTBORDER);
		FGUI_SAME(found, hit(-3, 100), HTBORDER);
		// the program still can
		FGUI_HOLDS(found, own.set_client_size({ 420.f, 310.f }));
		FGUI_CLOSE(found, own.desc().m_size.m_x, 420.f);
		FGUI_CLOSE(found, own.desc().m_size.m_y, 310.f);
		FGUI_DONE(found);
	}

	void check_fullscreen() {
		c_findings found;
		for (const auto shape : { window_frame::system, window_frame::custom, window_frame::none }) {
			found.at(name_of(shape));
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
			const auto normal = client_of(hwnd);
			const auto placed = [&] { return own.desc().m_position.value_or(vec2i(-1, -1)); };

			// hidden first, then the same shown, also from and to a maximized one
			FGUI_HOLDS(found, own.set_fullscreen(true));
			FGUI_SAME(found, client_of(hwnd), monitor.rcMonitor);
			FGUI_SAME(found, own.desc().m_fullscreen, true);
			FGUI_SAME(found, IsWindowVisible(hwnd), FALSE);
			FGUI_CLOSE(found, own.desc().m_size.m_x, 400.f);
			FGUI_SAME(found, placed().x, normal.left);
			FGUI_SAME(found, placed().y, normal.top);
			FGUI_HOLDS(found, own.set_fullscreen(false));
			FGUI_SAME(found, IsWindowVisible(hwnd), FALSE);
			FGUI_SAME(found, client_of(hwnd), normal);
			FGUI_HOLDS(found, own.set_visible(true));
			FGUI_SAME(found, IsWindowVisible(hwnd) != FALSE, true);
			FGUI_SAME(found, client_of(hwnd), normal);

			FGUI_HOLDS(found, own.set_mode(window_mode::maximized));
			FGUI_SAME(found, IsZoomed(hwnd) != FALSE, true);
			if (shape != window_frame::system)
				FGUI_SAME(found, client_of(hwnd), monitor.rcWork); // no pixel under the taskbar or beyond the monitor
			FGUI_HOLDS(found, own.set_fullscreen(true));
			FGUI_SAME(found, client_of(hwnd), monitor.rcMonitor);
			FGUI_SAME(found, own.desc().m_mode, window_mode::maximized);
			frame(context);
			FGUI_SAME(found, own.state().m_fullscreen, true);
			FGUI_SAME(found, own.state().m_mode_changed, true);
			FGUI_HOLDS(found, own.set_fullscreen(false));
			FGUI_SAME(found, IsZoomed(hwnd) != FALSE, true);
			FGUI_HOLDS(found, own.set_mode(window_mode::normal));
			FGUI_SAME(found, IsZoomed(hwnd), FALSE);
			FGUI_SAME(found, client_of(hwnd), normal);
			FGUI_HOLDS(found, own.set_fullscreen(true));
			FGUI_HOLDS(found, own.set_mode(window_mode::normal));
			FGUI_SAME(found, own.desc().m_fullscreen, false);
			FGUI_SAME(found, client_of(hwnd), normal);

			FGUI_HOLDS(found, own.set_mode(window_mode::minimized));
			FGUI_SAME(found, IsIconic(hwnd) != FALSE, true);
			FGUI_SAME(found, own.desc().m_mode, window_mode::minimized);
			FGUI_CLOSE(found, own.desc().m_size.m_x, 400.f);
			FGUI_SAME(found, placed().x, normal.left);
			frame(context);
			FGUI_SAME(found, own.state().m_mode, window_mode::minimized);
			FGUI_SAME(found, own.state().m_size.x, normal.right - normal.left);
		}
		FGUI_DONE(found);
	}

	void check_pace() {
		c_findings found;
		c_context context;
		auto desc = hidden();
		FGUI_CHECK(start(context, desc));
		auto& renderer = *context.get_renderer();
		FGUI_SAME(found, renderer.frame_pacing().m_minimized_fps, 10.f);
		FGUI_SAME(found, renderer.frame_pacing().m_covered_fps, 10.f);

		// hidden counts as minimized
		renderer.set_frame_stats(true);
		const auto begin = std::chrono::steady_clock::now();
		for (int i = 0; i < 4; ++i) {
			pump(); // one that lies in the queue would end every wait
			frame(context);
		}
		const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
		s_frame_stats stats{};
		FGUI_HOLDS(found, renderer.get_frame_stats(stats));
		FGUI_SAME(found, stats.m_pace, frame_pace::minimized);
		FGUI_SAME(found, seconds, (std::max)(seconds, 0.25));

		// each message gives a frame at once
		pump();
		SendMessageW(context.get_window()->handle, WM_CHAR, 'a', 0);
		const float left = renderer.time_to_next_frame();
		FGUI_SAME(found, left, (std::clamp)(left, 0.f, 0.01f));
		unpace(context);
		FGUI_SAME(found, renderer.time_to_next_frame(), 0.f);
		FGUI_DONE(found);
	}

	void check_refusals() {
		c_findings found;
		c_context context;
		auto desc = hidden();
		desc.m_opacity = 3.f;
		FGUI_SAME(found, start(context, desc), false);
		FGUI_CHECK(!context.get_window() && !context.get_renderer()); // the next start would answer for this one
		desc.m_opacity = 0.5f; // without m_transparent
		FGUI_SAME(found, start(context, desc), false);
		FGUI_CHECK(!context.get_window());
		desc = hidden();
		desc.m_frame = window_frame::none;
		desc.m_parent = GetDesktopWindow(); // of another thread
		FGUI_SAME(found, start(context, desc), false);
		FGUI_CHECK(!context.get_window());

		// a hook that refuses the window leaves no class behind
		desc = hidden();
		desc.m_class_style = CS_DBLCLKS;
		desc.m_on_message = [](const s_window_message& message, LRESULT& result, void*) {
			result = -1;
			return message.m_message == WM_CREATE;
		};
		FGUI_SAME(found, start(context, desc), false);
		FGUI_CHECK(!context.get_window());
		WNDCLASSEXW left{};
		left.cbSize = sizeof(left);
		FGUI_SAME(found, GetClassInfoExW(GetModuleHandleW(nullptr), L"FlashGUIWindowClass_8", &left), FALSE);
		desc.m_on_message = nullptr;
		FGUI_HOLDS(found, start(context, desc));
		FGUI_HOLDS(found, start(context, hidden())); // active already, the descriptor is ignored
		FGUI_DONE(found);
	}

	void check_child() {
		c_findings found;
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
		const auto placed = [&own] { return own.desc().m_position.value_or(vec2i(-1, -1)); };
		FGUI_SAME(found, GetParent(own.handle) == outer.get_window()->handle, true);
		FGUI_SAME(found, child.left, parent.left + 10);
		FGUI_SAME(found, child.top, parent.top + 20);
		FGUI_SAME(found, placed().x, 10);
		FGUI_SAME(found, placed().y, 20);
		FGUI_HOLDS(found, own.set_position({ 30, 40 }));
		FGUI_SAME(found, placed().x, 30);
		FGUI_SAME(found, own.set_fullscreen(true), false);
		FGUI_SAME(found, own.set_topmost(true), false);
		FGUI_SAME(found, own.set_opacity(0.5f), false);
		FGUI_SAME(found, own.set_frame(window_frame::system), false);
		FGUI_SAME(found, own.set_mode(window_mode::maximized), false);
		inner.shutdown();
		outer.shutdown();
		FGUI_DONE(found);
	}

	// the fixed window of initialize(buffer_count) takes every setter too
	void check_fixed() {
		c_findings found;
		c_context context;
		FGUI_CHECK(start_shown(context, nullptr) && unpace(context));
		auto& own = *context.get_window();
		const auto desc = own.desc();
		FGUI_SAME(found, desc.m_title, "FlashGUI");
		FGUI_SAME(found, desc.m_size.m_x, 800.f);
		FGUI_SAME(found, desc.m_size.m_y, 600.f);
		FGUI_SAME(found, desc.m_scale_with_dpi, false);
		FGUI_SAME(found, desc.m_visible, true);
		FGUI_SAME(found, style_of(own.handle, GWL_STYLE) & WS_THICKFRAME, WS_THICKFRAME);
		FGUI_HOLDS(found, own.set_title("mine"));
		FGUI_HOLDS(found, own.set_resizable(false));
		FGUI_HOLDS(found, own.set_client_size({ 640.f, 480.f }));
		FGUI_SAME(found, own.desc().m_size.m_x, 640.f);
		RECT suggested{ 60, 60, 760, 560 }, before{}, after{};
		GetWindowRect(own.handle, &before);
		SendMessageW(own.handle, WM_DPICHANGED, MAKELONG(192, 192), reinterpret_cast<LPARAM>(&suggested));
		FGUI_HOLDS(found, GetWindowRect(own.handle, &after));
		FGUI_SAME(found, after, before); // as ever
		FGUI_DONE(found);
	}

	// a window of the host: no setter touches it
	void check_borrowed() {
		c_findings found;
		const std::unique_ptr<HWND__, decltype(&DestroyWindow)> host(CreateWindowExW(0, L"STATIC", L"host", WS_POPUP, 0, 0, 160, 120, nullptr, nullptr, nullptr, nullptr), DestroyWindow);
		c_context context;
		FGUI_CHECK(host && start_shown(context, nullptr, host.get()));
		auto& own = *context.get_window();
		FGUI_SAME(found, own.set_title("x"), false);
		FGUI_SAME(found, own.set_client_size({ 100.f, 100.f }), false);
		FGUI_SAME(found, own.close(), false);
		FGUI_SAME(found, own.set_regions({}, 1.f), false);
		FGUI_SAME(found, own.show_system_menu(), false);
		FGUI_SAME(found, own.desc().m_title, "FlashGUI");
		FGUI_SAME(found, own.state().m_visible, false);
		FGUI_SAME(found, IsWindow(host.get()) != FALSE, true);
		const auto& pacing = context.get_renderer()->frame_pacing();
		FGUI_SAME(found, pacing.m_minimized_fps, 0.f);
		FGUI_SAME(found, pacing.m_covered_fps, 0.f);
		FGUI_SAME(found, context.get_renderer()->time_to_next_frame(), 0.f);
		context.shutdown();
		FGUI_DONE(found);
	}
}

FGUI_TEST(window_live_frames) { check_frames(); }
FGUI_TEST(window_live_close) { check_close(); }
FGUI_TEST(window_live_hook) { check_hook(); }
FGUI_TEST(window_live_messages) { check_messages(); }
FGUI_TEST(window_live_fullscreen) { check_fullscreen(); }
FGUI_TEST(window_live_coverage) {
	c_context context;
	auto desc = hidden();
	desc.m_topmost = true;
	FGUI_CHECK(start(context, desc) && unpace(context));
	auto& own = *context.get_window();
	FGUI_CHECK(own.covered_now() && !own.state().m_covered);
	FGUI_CHECK(own.set_visible(true, false));
	// a private desktop can cloak even its topmost window
	FGUI_CHECK(own.covered_now() == window_cloaked(own.handle));
	FGUI_CHECK(!own.state().m_visible);
	FGUI_CHECK(own.set_mode(window_mode::minimized) && own.covered_now());
	FGUI_CHECK(own.close() && own.covered_now());
}

FGUI_TEST(window_live_pace) { check_pace(); }
FGUI_TEST(window_live_refusals) { check_refusals(); }
FGUI_TEST(window_live_child) { check_child(); }
FGUI_TEST(window_live_fixed) { check_fixed(); }
FGUI_TEST(window_live_borrowed) { check_borrowed(); }
