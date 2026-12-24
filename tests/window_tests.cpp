#include "test.h"
#include "window_backend.h"
#include "../flashgui/dx11_backend.h"
#include "../flashgui/dx12_backend.h"
#include "../flashgui/dx12_custody.h"
#include "../flashgui/hosted_backend.h"
#include "../flashgui/window_frame.h"
#include <flashgui_dx11.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <initializer_list>
#include <iostream>
#include <limits>
#include <shellapi.h>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>

// the rules of a window of the library, as functions. no window exists here, window_live_tests.cpp has those
namespace {
	using namespace fgui;
	using namespace fgui::tests;

	constexpr float not_a_number = std::numeric_limits<float>::quiet_NaN();
	constexpr DWORD framed = WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX;

	bool same(const RECT& a, const RECT& b) { return EqualRect(&a, &b) != FALSE; }

	template <typename fn>
	s_window_styles styles(fn&& change, bool fullscreen = false) {
		s_window_desc desc;
		change(desc);
		return window_styles(desc, fullscreen);
	}

	template <typename fn>
	bool refused(fn&& change) {
		s_window_desc desc;
		change(desc);
		return window_desc_error(desc) != nullptr;
	}

	// never followed, only compared with null
	const HWND some_window = reinterpret_cast<HWND>(uintptr_t(0x10));
}

FGUI_TEST(window_styles) {
	const auto plain = styles([](auto&) {});
	FGUI_CHECK(plain.m_style == WS_OVERLAPPEDWINDOW && !plain.m_ex_style);

	// a title bar of windows
	FGUI_CHECK(styles([](auto& d) { d.m_resizable = false; }).m_style == (WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX));
	FGUI_CHECK(styles([](auto& d) { d.m_buttons = 0; }).m_style == (WS_CAPTION | WS_THICKFRAME));
	FGUI_CHECK(styles([](auto& d) { d.m_buttons = window_button_close; }).m_style == (WS_CAPTION | WS_THICKFRAME | WS_SYSMENU));
	FGUI_CHECK(styles([](auto& d) { d.m_buttons = window_button_minimize; }).m_style == (WS_CAPTION | WS_THICKFRAME | WS_SYSMENU | WS_MINIMIZEBOX));
	FGUI_CHECK(styles([](auto& d) { d.m_buttons = window_button_maximize; }).m_style == (WS_CAPTION | WS_THICKFRAME | WS_SYSMENU | WS_MAXIMIZEBOX));

	// one of the program keeps border and menu, whatever it may do
	FGUI_CHECK(styles([](auto& d) { d.m_frame = window_frame::custom; }).m_style == framed);
	FGUI_CHECK(styles([](auto& d) { d.m_frame = window_frame::custom; d.m_resizable = false; d.m_buttons = 0; }).m_style == (WS_CAPTION | WS_SYSMENU | WS_THICKFRAME));

	FGUI_CHECK(styles([](auto& d) { d.m_frame = window_frame::none; }).m_style == (WS_POPUP | WS_SYSMENU | WS_MINIMIZEBOX));
	FGUI_CHECK(styles([](auto& d) { d.m_frame = window_frame::none; d.m_parent = some_window; }).m_style == (WS_CHILD | WS_CLIPSIBLINGS));

	// fullscreen has no frame at all
	for (const auto frame : { window_frame::system, window_frame::custom, window_frame::none }) {
		const auto full = styles([frame](auto& d) { d.m_frame = frame; d.m_extra_style = WS_CLIPCHILDREN; }, true);
		FGUI_CHECK(!(full.m_style & (WS_CAPTION | WS_THICKFRAME | WS_MAXIMIZEBOX | WS_MAXIMIZE)));
		FGUI_CHECK((full.m_style & (WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN)) == (WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN));
	}

	FGUI_CHECK(styles([](auto& d) { d.m_topmost = true; }).m_ex_style == WS_EX_TOPMOST);
	FGUI_CHECK(styles([](auto& d) { d.m_taskbar = window_taskbar::hide; }).m_ex_style == WS_EX_TOOLWINDOW);
	FGUI_CHECK(styles([](auto& d) { d.m_taskbar = window_taskbar::show; }).m_ex_style == WS_EX_APPWINDOW);
	FGUI_CHECK(styles([](auto& d) { d.m_accepts_focus = false; }).m_ex_style == WS_EX_NOACTIVATE);
	FGUI_CHECK(styles([](auto& d) { d.m_transparent = true; }).m_ex_style == WS_EX_NOREDIRECTIONBITMAP);
	FGUI_CHECK(styles([](auto& d) { d.m_opacity = 0.99f; }).m_ex_style == WS_EX_LAYERED);
	FGUI_CHECK(styles([](auto& d) { d.m_click_through = true; }).m_ex_style == (WS_EX_LAYERED | WS_EX_TRANSPARENT));
	FGUI_CHECK(styles([](auto& d) { d.m_topmost = true; }, true).m_ex_style == WS_EX_TOPMOST);

	const auto extra = styles([](auto& d) { d.m_extra_style = WS_VSCROLL; d.m_extra_ex_style = WS_EX_ACCEPTFILES; });
	FGUI_CHECK(extra.m_style == (WS_OVERLAPPEDWINDOW | WS_VSCROLL) && extra.m_ex_style == WS_EX_ACCEPTFILES);
}

FGUI_TEST(window_desc_invalid) {
	FGUI_CHECK(!refused([](auto&) {}));

	for (const float bad : { not_a_number, std::numeric_limits<float>::infinity(), 0.f, -1.f, 0.49f, 16385.f }) {
		FGUI_CHECK(refused([bad](auto& d) { d.m_size.m_x = bad; }));
		FGUI_CHECK(refused([bad](auto& d) { d.m_size.m_y = bad; }));
		if (bad == 0.f)
			continue; // no limit
		FGUI_CHECK(refused([bad](auto& d) { d.m_min_size.m_x = bad; }) && refused([bad](auto& d) { d.m_min_size.m_y = bad; }));
		FGUI_CHECK(refused([bad](auto& d) { d.m_max_size.m_x = bad; }) && refused([bad](auto& d) { d.m_max_size.m_y = bad; }));
	}
	FGUI_CHECK(!refused([](auto& d) { d.m_size = { 1.f, 16384.f }; }));
	FGUI_CHECK(refused([](auto& d) { d.m_min_size = { 300.f, 0.f }; d.m_max_size = { 299.f, 0.f }; }));
	FGUI_CHECK(refused([](auto& d) { d.m_min_size = { 0.f, 300.f }; d.m_max_size = { 0.f, 299.f }; }));
	FGUI_CHECK(!refused([](auto& d) { d.m_min_size = { 300.f, 0.f }; d.m_max_size = { 300.f, 200.f }; }));

	// what fits at 100 % need not at 200 %
	FGUI_CHECK(valid_client_size({ 8192.f, 100.f }, 2.f) && !valid_client_size({ 8193.f, 100.f }, 2.f));
	FGUI_CHECK(valid_size_limits({ 10.f, 0.f }, { 8192.f, 0.f }, 2.f) && !valid_size_limits({}, { 0.f, 8193.f }, 2.f));

	FGUI_CHECK(refused([](auto& d) { d.m_opacity = -0.01f; }) && refused([](auto& d) { d.m_opacity = 1.01f; }) && refused([](auto& d) { d.m_opacity = not_a_number; }));
	FGUI_CHECK(!refused([](auto& d) { d.m_transparent = true; d.m_opacity = 0.f; d.m_click_through = true; }));
	FGUI_CHECK(refused([](auto& d) { d.m_opacity = 0.5f; }) && refused([](auto& d) { d.m_click_through = true; })); // an ordinary swapchain

	FGUI_CHECK(refused([](auto& d) { d.m_title = "\xff"; }) && refused([](auto& d) { d.m_title = "cut \xe2\x82"; }));
	FGUI_CHECK(!refused([](auto& d) { d.m_title = "\xe2\x82\xac"; }) && !refused([](auto& d) { d.m_title = {}; }));
	FGUI_CHECK(widen_utf8("a\xe2\x82\xac") == L"a\u20ac" && widen_utf8("") == L"" && !widen_utf8("\xc0\x80"));

	FGUI_CHECK(refused([](auto& d) { d.m_frame = static_cast<window_frame>(3); }) && refused([](auto& d) { d.m_mode = static_cast<window_mode>(3); }));
	FGUI_CHECK(refused([](auto& d) { d.m_taskbar = static_cast<window_taskbar>(3); }) && refused([](auto& d) { d.m_dpi = static_cast<window_dpi>(2); }));
	FGUI_CHECK(refused([](auto& d) { d.m_theme.m_corners = static_cast<window_corners>(4); }) && refused([](auto& d) { d.m_buttons = 8; }));
	FGUI_CHECK(refused([](auto& d) { d.m_theme.m_caption = s_color(2.f, 0.f, 0.f); }) && refused([](auto& d) { d.m_theme.m_text = s_color(0.f, not_a_number, 0.f); }));
	FGUI_CHECK(refused([](auto& d) { d.m_theme.m_border = s_color(0.f, 0.f, 0.f, -1.f); }) && !refused([](auto& d) { d.m_theme.m_border = s_color(0.f, 0.f, 0.f, 0.f); }));

	// a layer and a device context of its own
	for (const UINT own : { CS_OWNDC, CS_CLASSDC }) {
		FGUI_CHECK(refused([own](auto& d) { d.m_transparent = true; d.m_class_style |= own; d.m_opacity = 0.5f; }));
		FGUI_CHECK(refused([own](auto& d) { d.m_transparent = true; d.m_class_style |= own; d.m_click_through = true; }));
		FGUI_CHECK(!refused([own](auto& d) { d.m_class_style |= own; }));
	}

	// a child, one contradiction at a time
	const auto child = [](auto& d) { d.m_parent = some_window; d.m_frame = window_frame::none; };
	FGUI_CHECK(!refused(child));
	FGUI_CHECK(refused([&](auto& d) { child(d); d.m_frame = window_frame::system; }) && refused([&](auto& d) { child(d); d.m_frame = window_frame::custom; }));
	FGUI_CHECK(refused([&](auto& d) { child(d); d.m_owner = some_window; }));
	FGUI_CHECK(refused([&](auto& d) { child(d); d.m_topmost = true; }) && refused([&](auto& d) { child(d); d.m_fullscreen = true; }));
	FGUI_CHECK(refused([&](auto& d) { child(d); d.m_mode = window_mode::minimized; }) && refused([&](auto& d) { child(d); d.m_mode = window_mode::maximized; }));
	FGUI_CHECK(!refused([&](auto& d) { child(d); d.m_transparent = true; }) && refused([&](auto& d) { child(d); d.m_transparent = d.m_click_through = true; }) &&
		refused([&](auto& d) { child(d); d.m_transparent = true; d.m_opacity = 0.5f; }));
}

namespace {
	s_window_region region(float left, float top, float right, float bottom, window_part part) {
		return { s_rectf::from_edges(left, top, right, bottom), part };
	}

	// a point of the client area
	LRESULT hit(const s_hit_view& view, LONG x, LONG y) { return hit_test(view, { view.m_client.left + x, view.m_client.top + y }); }
}

FGUI_TEST(window_hit_test) {
	constexpr LRESULT native = HTBOTTOMLEFT; // stands for whatever windows says
	for (const int border : { 8, 12, 17 }) { // 96, 144 and 192 dpi
		for (const POINT origin : { POINT{ 100, 50 }, POINT{ -1920, -300 } }) {
			s_hit_view view;
			view.m_client = { origin.x, origin.y, origin.x + 800, origin.y + 600 };
			view.m_border = border;
			view.m_native = native;

			// the first pixel of each edge and the first one that is none any more
			FGUI_CHECK(hit(view, 0, 0) == HTTOPLEFT && hit(view, border - 1, border - 1) == HTTOPLEFT && hit(view, border, 0) == HTTOP);
			FGUI_CHECK(hit(view, 799, 0) == HTTOPRIGHT && hit(view, 800 - border, border - 1) == HTTOPRIGHT && hit(view, 799 - border, 0) == HTTOP);
			FGUI_CHECK(hit(view, 400, border - 1) == HTTOP && hit(view, 400, border) == HTCLIENT);
			FGUI_CHECK(hit(view, 0, border) == HTCLIENT && hit(view, 799, 599) == HTCLIENT);

			// the other borders lie outside and stay those of windows
			for (const POINT outside : { POINT{ -1, 300 }, POINT{ 800, 300 }, POINT{ 300, 600 }, POINT{ -1, 0 } })
				FGUI_CHECK(hit(view, outside.x, outside.y) == native);

			view.m_resizable = false;
			FGUI_CHECK(hit(view, 0, 0) == HTBORDER && hit(view, 400, border - 1) == HTBORDER && hit(view, 400, border) == HTCLIENT && hit(view, -1, 300) == HTBORDER);
			view.m_resizable = true;

			view.m_maximized = true;
			FGUI_CHECK(hit(view, 0, 0) == HTCLIENT && hit(view, 400, 0) == HTCLIENT);
			view.m_maximized = false;
			view.m_fullscreen = true;
			FGUI_CHECK(hit(view, 0, 0) == HTCLIENT && hit(view, -1, 300) == HTCLIENT);
		}
	}

	// a title bar of 32 units with two controls in it
	const s_window_region bar[] = { region(0.f, 0.f, 800.f, 32.f, window_part::caption), region(700.f, 0.f, 750.f, 32.f, window_part::maximize_button),
		region(750.f, 0.f, 800.f, 32.f, window_part::client) };
	s_hit_view view;
	view.m_client = { 0, 0, 800, 600 };
	view.m_border = 8;
	view.m_regions = bar;
	view.m_region_count = 3;
	FGUI_CHECK(hit(view, 720, 0) == HTMAXBUTTON && hit(view, 760, 0) == HTCLIENT && hit(view, 799, 0) == HTCLIENT); // above the edge
	FGUI_CHECK(hit(view, 400, 7) == HTTOP && hit(view, 400, 8) == HTCAPTION && hit(view, 0, 0) == HTTOPLEFT);       // which is above the caption
	FGUI_CHECK(hit(view, 400, 31) == HTCAPTION && hit(view, 400, 32) == HTCLIENT && hit(view, 720, 31) == HTMAXBUTTON && hit(view, 749, 9) == HTMAXBUTTON);
	view.m_resizable = false;
	FGUI_CHECK(hit(view, 400, 7) == HTCAPTION && hit(view, 400, 8) == HTCAPTION);
	view.m_resizable = true;
	view.m_maximized = true;
	FGUI_CHECK(hit(view, 400, 0) == HTCAPTION && hit(view, 720, 0) == HTMAXBUTTON);
	view.m_fullscreen = true;
	FGUI_CHECK(hit(view, 400, 10) == HTCLIENT && hit(view, 720, 10) == HTCLIENT);
	view.m_maximized = view.m_fullscreen = false;
	view.m_minimized = true;
	FGUI_CHECK(hit(view, 400, 10) == HTCLIENT);
	view.m_minimized = false;

	// windows shows its snap layouts only where it could maximize
	view.m_can_maximize = false;
	FGUI_CHECK(hit(view, 720, 10) == HTCLIENT);
	view.m_can_maximize = true;

	// without a frame: dragged by its regions, no edges, no button of windows
	view.m_frame = window_frame::none;
	FGUI_CHECK(hit(view, 0, 0) == HTCAPTION && hit(view, 720, 10) == HTCLIENT && hit(view, 400, 300) == HTCLIENT && hit(view, -1, 300) == HTCLIENT);
	view.m_frame = window_frame::custom;

	// a later one lies above, an empty or reversed one is not there
	const s_window_region layers[] = { region(0.f, 0.f, 100.f, 100.f, window_part::client), region(20.f, 20.f, 60.f, 60.f, window_part::caption),
		region(30.f, 30.f, 40.f, 40.f, window_part::client), region(50.f, 50.f, 50.f, 90.f, window_part::client), region(90.f, 90.f, 10.f, 10.f, window_part::maximize_button) };
	view.m_regions = layers;
	view.m_region_count = 5;
	FGUI_CHECK(hit(view, 10, 10) == HTCLIENT && hit(view, 20, 20) == HTCAPTION && hit(view, 35, 35) == HTCLIENT && hit(view, 50, 55) == HTCAPTION && hit(view, 60, 60) == HTCLIENT);

	// pixels per unit: 10 to 20 units are the pixels 15 to 29
	const s_window_region scaled = region(10.f, 10.f, 20.f, 20.f, window_part::caption);
	view.m_regions = &scaled;
	view.m_region_count = 1;
	view.m_scale = 1.5f;
	FGUI_CHECK(hit(view, 14, 15) == HTCLIENT && hit(view, 15, 15) == HTCAPTION && hit(view, 29, 29) == HTCAPTION && hit(view, 30, 29) == HTCLIENT && hit(view, 15, 30) == HTCLIENT);
}

FGUI_TEST(window_hit_strip) {
	// maximized above a taskbar that hides itself: the two pixels left for it belong to no control
	const s_window_region all = region(-10.f, -10.f, 4000.f, 4000.f, window_part::caption);
	s_hit_view view;
	view.m_client = { 0, 0, 1920, 1078 };
	view.m_border = 8;
	view.m_native = HTBOTTOM;
	view.m_maximized = true;
	view.m_regions = &all;
	for (const bool resizable : { true, false }) {
		view.m_resizable = resizable;
		view.m_region_count = 0;
		FGUI_CHECK(hit(view, 500, 1078) == HTBOTTOM && hit(view, 500, 1079) == HTBOTTOM && hit(view, 500, 1077) == HTCLIENT);
		view.m_region_count = 1;
		FGUI_CHECK(hit(view, 500, 1079) == HTBOTTOM && hit(view, 500, 1077) == HTCAPTION);
	}
	view.m_frame = window_frame::none;
	view.m_region_count = 0;
	FGUI_CHECK(hit(view, 500, 1079) == HTCLIENT);
}

FGUI_TEST(window_hit_fixed) {
	// nothing to resize at the upper edge, so the title bar can be dragged there as well
	const s_window_region bar = region(0.f, 0.f, 700.f, 32.f, window_part::caption);
	s_hit_view view;
	view.m_client = { 0, 0, 800, 600 };
	view.m_border = 8;
	view.m_regions = &bar;
	view.m_region_count = 1;
	view.m_resizable = false;
	FGUI_CHECK(hit(view, 400, 0) == HTCAPTION && hit(view, 0, 0) == HTCAPTION && hit(view, 750, 0) == HTBORDER && hit(view, 750, 8) == HTCLIENT);
	view.m_resizable = true;
	FGUI_CHECK(hit(view, 400, 0) == HTTOP && hit(view, 0, 0) == HTTOPLEFT);
}

FGUI_TEST(window_hit_live) {
	// what window_live_messages may expect of a frame of the program that does not resize, after a move to another place at 96 dpi
	s_window_desc desc;
	desc.m_frame = window_frame::custom;
	const RECT insets = frame_insets(desc, false, native_insets(window_styles(desc, false), 96));
	const RECT moved = shrink({ 60, 60, 760, 560 }, insets), client{ moved.left, moved.top, moved.left + 400, moved.top + 300 };
	FGUI_CHECK(same(client, { 68, 60, 468, 360 }));

	const s_window_region bar[] = { region(0.f, 0.f, 400.f, 30.f, window_part::caption), region(300.f, 0.f, 340.f, 30.f, window_part::maximize_button),
		region(340.f, 0.f, 400.f, 30.f, window_part::client) };
	s_hit_view view;
	view.m_client = client;
	view.m_resizable = view.m_can_maximize = false;
	view.m_border = 8;
	view.m_regions = bar;
	view.m_region_count = 3;
	FGUI_CHECK(hit_test(view, { 120 + 100, 90 + 1 }) == HTCLIENT); // where the edge was before the move: 31 pixels below the new one
	FGUI_CHECK(hit(view, 100, 1) == HTCAPTION);
	view.m_region_count = 0;
	FGUI_CHECK(hit(view, 100, 1) == HTBORDER && hit(view, -3, 100) == HTBORDER && hit(view, 100, 200) == HTCLIENT);
}

FGUI_TEST(window_findings) {
	// a case on a desktop goes on after a failed check, and fails at its end with all of them in the log
	c_findings found("first");
	FGUI_SAME(found, 1 + 1, 2);
	FGUI_CLOSE(found, 1.f, 1.5f);
	FGUI_HOLDS(found, true);
	FGUI_DONE(found);
	FGUI_CHECK(!found.count());

	std::fflush(stdout);
	FGUI_SAME(found, 1 + 1, 3);
	found.at("second");
	FGUI_CLOSE(found, 1.f, not_a_number);
	FGUI_SAME(found, (RECT{ 1, 2, 3, 4 }), (RECT{ 1, 2, 3, 5 }));
	FGUI_HOLDS(found, (SetLastError(5), false));
	FGUI_CHECK(found.count() == 4);
	bool failed = false;
	try {
		FGUI_DONE(found);
	} catch (...) {
		failed = true;
	}
	FGUI_CHECK(failed);
}

FGUI_TEST(window_client_rect) {
	// 96 dpi: 8 pixels left, right and below, 31 above with the title bar
	constexpr int border = 8;
	const auto native_client = [](const RECT& outer) { return RECT{ outer.left + 8, outer.top + 31, outer.right - 8, outer.bottom - 8 }; };
	const auto client = [&](const RECT& outer, bool maximized, uint8_t bars = 0) {
		return custom_client_rect(outer, native_client(outer), maximized, border, bars);
	};
	FGUI_CHECK(same(client({ 100, 100, 900, 700 }, false), { 108, 100, 892, 692 }));
	FGUI_CHECK(same(client({ 100, 100, 900, 700 }, false, 0xf), { 108, 100, 892, 692 })); // bars matter for a maximized one only

	// maximized it reaches beyond the work area by its borders. no pixel of that area is lost, none outside is drawn
	for (const RECT work : { RECT{ 0, 0, 1920, 1040 }, RECT{ -2560, -200, 0, 1200 } }) {
		const RECT outer = grow(work, { -8, -8, 8, 8 });
		FGUI_CHECK(same(client(outer, true), work));
		FGUI_CHECK(same(client(outer, true, 1 << ABE_LEFT), { work.left + 2, work.top, work.right, work.bottom }));
		FGUI_CHECK(same(client(outer, true, 1 << ABE_TOP), { work.left, work.top + 2, work.right, work.bottom }));
		FGUI_CHECK(same(client(outer, true, 1 << ABE_RIGHT), { work.left, work.top, work.right - 2, work.bottom }));
		FGUI_CHECK(same(client(outer, true, 1 << ABE_BOTTOM), { work.left, work.top, work.right, work.bottom - 2 }));
	}

	// how far the frame reaches beyond the client area
	const RECT native{ -8, -31, 8, 8 };
	s_window_desc desc;
	FGUI_CHECK(same(frame_insets(desc, false, native), native) && same(frame_insets(desc, true, native), {}));
	desc.m_frame = window_frame::custom;
	FGUI_CHECK(same(frame_insets(desc, false, native), { -8, 0, 8, 8 }) && same(frame_insets(desc, true, native), {}));
	desc.m_frame = window_frame::none;
	FGUI_CHECK(same(frame_insets(desc, false, native), {}));
	const RECT inner{ 10, 20, 110, 220 };
	FGUI_CHECK(same(grow(inner, native), { 2, -11, 118, 228 }) && same(shrink(grow(inner, native), native), inner));
}

FGUI_TEST(window_place) {
	const RECT work{ 0, 0, 1920, 1040 }, left_of_it{ -1280, 100, 0, 1124 };

	// made to fit, the place stays
	FGUI_CHECK(same(fit_into({ 50, 60, 3050, 2060 }, work), { 50, 60, 1970, 1100 }) && same(fit_into({ 50, 60, 850, 660 }, work), { 50, 60, 850, 660 }));

	// moved onto a monitor, the size stays
	FGUI_CHECK(same(move_onto({ 5000, 5000, 5800, 5600 }, work), { 1120, 440, 1920, 1040 }));
	FGUI_CHECK(same(move_onto({ -5000, -5000, -4200, -4400 }, left_of_it), { -1280, 100, -480, 700 }));
	FGUI_CHECK(same(move_onto({ 10, 20, 810, 620 }, work), { 10, 20, 810, 620 }));
	FGUI_CHECK(same(move_onto({ 10, 20, 3010, 2020 }, work), { 0, 0, 3000, 2000 })); // the title bar stays in reach

	// odd sizes, a monitor left of the primary one, and one that is too large
	FGUI_CHECK(same(center_on({ 0, 0, 801, 601 }, work), { 559, 219, 1360, 820 }));
	FGUI_CHECK(same(center_on({ 7, 7, 407, 307 }, left_of_it), { -840, 462, -440, 762 }));
	FGUI_CHECK(same(center_on({ 0, 0, 3000, 2000 }, left_of_it), { -1280, 100, 1720, 2100 }));

	// a taskbar at the left and one at the top of the second monitor
	const s_monitor_area area{ { -1280, 0, 0, 1024 }, { -1200, 40, 0, 1024 } };
	const RECT placed{ -1100, 100, -300, 700 };
	FGUI_CHECK(same(from_workspace(placed, area), { -1020, 140, -220, 740 }) && same(to_workspace(from_workspace(placed, area), area), placed));

	// units to pixels, limits
	FGUI_CHECK(client_pixels({ 100.5f, 33.3f }, 1.f).cx == 101 && client_pixels({ 100.f, 33.3f }, 1.5f).cy == 50);
	s_window_desc desc;
	desc.m_min_size = { 200.f, 0.f };
	desc.m_max_size = { 0.f, 400.f };
	const auto limited = [&desc](LONG x, LONG y, float scale) { return limit_client({ x, y }, desc, scale); };
	FGUI_CHECK(limited(100, 1000, 1.f).cx == 200 && limited(100, 1000, 1.f).cy == 400 && limited(100, 1000, 1.5f).cx == 300 && limited(100, 1000, 1.5f).cy == 600);
	FGUI_CHECK(limited(5000, 10, 1.f).cx == 5000 && limited(5000, 10, 1.f).cy == 10);
	desc.m_resizable = false;
	FGUI_CHECK(limited(100, 1000, 1.f).cx == 100 && limited(100, 1000, 1.f).cy == 1000);

	// another monitor: the picture grows, or keeps its pixels
	const SIZE grown = rescale_client({ 800, 601 }, 96, 144, true), kept = rescale_client({ 800, 601 }, 96, 144, false);
	FGUI_CHECK(grown.cx == 1200 && grown.cy == 902 && kept.cx == 800 && kept.cy == 601);

	// the same for a whole window, while it is fullscreen
	for (const auto shape : { window_frame::system, window_frame::custom, window_frame::none }) {
		for (const bool scales : { true, false }) {
			s_window_desc shaped;
			shaped.m_frame = shape;
			shaped.m_scale_with_dpi = scales;
			const auto insets = [&shaped](UINT dpi) { return frame_insets(shaped, false, native_insets(window_styles(shaped, false), dpi)); };
			const RECT before = grow({ 100, 200, 900, 800 }, insets(96)), after = rescale_outer(before, shaped, 96, 144);
			FGUI_CHECK(same(shrink(after, insets(144)), scales ? RECT{ 100, 200, 1300, 1100 } : RECT{ 100, 200, 900, 800 }));
			FGUI_CHECK(same(rescale_outer(after, shaped, 144, 96), before) && same(rescale_outer(before, shaped, 96, 96), before));
		}
	}
}

FGUI_TEST(window_limits) {
	const RECT insets{ -8, -31, 8, 8 };
	const auto info = [] {
		MINMAXINFO out{};
		out.ptMaxPosition = { -8, -8 };
		out.ptMaxSize = { 1936, 1056 };
		out.ptMinTrackSize = { 136, 39 };
		out.ptMaxTrackSize = { 1940, 1100 };
		return out;
	};
	const auto point = [](POINT value, LONG x, LONG y) { return value.x == x && value.y == y; };

	s_window_desc desc;
	auto out = info();
	limit_tracking(out, desc, insets, 1.f, nullptr, nullptr);
	FGUI_CHECK(point(out.ptMinTrackSize, 136, 39) && point(out.ptMaxTrackSize, 1940, 1100) && point(out.ptMaxSize, 1936, 1056) && point(out.ptMaxPosition, -8, -8));

	desc.m_min_size = { 200.f, 0.f };
	desc.m_max_size = { 0.f, 400.f };
	limit_tracking(out, desc, insets, 1.5f, nullptr, nullptr);
	FGUI_CHECK(point(out.ptMinTrackSize, 316, 39) && point(out.ptMaxTrackSize, 1940, 639) && point(out.ptMaxSize, 1936, 639)); // maximized as well

	desc.m_resizable = false; // then they do nothing
	out = info();
	limit_tracking(out, desc, insets, 1.f, nullptr, nullptr);
	FGUI_CHECK(point(out.ptMinTrackSize, 136, 39) && point(out.ptMaxTrackSize, 1940, 1100));

	// a custom frame looks resizable to windows
	const SIZE fixed{ 640, 480 };
	limit_tracking(out, desc, { -8, 0, 8, 8 }, 1.f, &fixed, nullptr);
	FGUI_CHECK(point(out.ptMinTrackSize, 656, 488) && point(out.ptMaxTrackSize, 656, 488) && point(out.ptMaxSize, 1936, 1056));

	// a popup would cover the taskbar
	desc = {};
	desc.m_frame = window_frame::none;
	const s_monitor_area area{ { 1920, -100, 4480, 1340 }, { 1980, -100, 4480, 1300 } };
	out = info();
	limit_tracking(out, desc, {}, 1.f, nullptr, &area);
	FGUI_CHECK(point(out.ptMaxPosition, 60, 0) && point(out.ptMaxSize, 2500, 1400));
	desc.m_max_size = { 1000.f, 0.f };
	limit_tracking(out, desc, {}, 1.f, nullptr, &area);
	FGUI_CHECK(point(out.ptMaxPosition, 60, 0) && point(out.ptMaxSize, 1000, 1400));
}

FGUI_TEST(window_thread_dpi) {
	// a thread of its own, the awareness of the runner's stays out of it
	bool restored = false, kept = false, untouched = false;
	std::thread([&] {
		const auto now = [] { return GetAwarenessFromDpiAwarenessContext(GetThreadDpiAwarenessContext()); };
		SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_UNAWARE);
		{
			const c_monitor_dpi failed(true);
			restored = now() == DPI_AWARENESS_PER_MONITOR_AWARE;
		}
		restored = restored && now() == DPI_AWARENESS_UNAWARE;
		{ const c_monitor_dpi unwanted(false); untouched = now() == DPI_AWARENESS_UNAWARE; }
		{
			c_monitor_dpi started(true);
			started.keep();
		}
		kept = now() == DPI_AWARENESS_PER_MONITOR_AWARE;
	}).join();
	FGUI_CHECK(restored && untouched && kept);
}

FGUI_TEST(window_wakes) {
	for (const UINT msg : { WM_MOUSEMOVE, WM_LBUTTONDOWN, WM_LBUTTONUP, WM_RBUTTONUP, WM_XBUTTONDOWN, WM_MOUSEWHEEL, WM_MOUSEHWHEEL, WM_NCMOUSEMOVE, WM_NCLBUTTONDOWN,
			WM_NCXBUTTONDBLCLK, WM_MOUSELEAVE, WM_NCMOUSELEAVE, WM_KEYDOWN, WM_KEYUP, WM_SYSKEYDOWN, WM_SYSKEYUP, WM_CHAR, WM_SIZE, WM_MOVE, WM_SHOWWINDOW, WM_SETFOCUS,
			WM_KILLFOCUS, WM_ACTIVATE, WM_CLOSE, WM_DPICHANGED, WM_DISPLAYCHANGE, WM_SETTINGCHANGE, WM_THEMECHANGED, WM_POWERBROADCAST, WM_CAPTURECHANGED })
		FGUI_CHECK(wakes_frames(msg));
	for (const UINT msg : { WM_TIMER, WM_NCHITTEST, WM_SETCURSOR, WM_PAINT, WM_ERASEBKGND, WM_GETMINMAXINFO, WM_NCCALCSIZE, WM_GETICON, WM_NULL, WM_USER, WM_APP })
		FGUI_CHECK(!wakes_frames(msg));
	FGUI_CHECK(to_colorref({ 1.f, 0.5f, 0.f }) == RGB(255, 128, 0));
}

namespace {
	// nobody has it, so every call for it fails at once
	const HWND no_window = reinterpret_cast<HWND>(uintptr_t(0x7ffffffe));
}

FGUI_TEST(window_destroyed) {
	// by its owner or the hook. from then on it counts as closed, so nothing is presented to it
	c_input source;
	c_window own(false, GetCurrentProcessId(), nullptr, no_window, source);
	s_window_record record;
	record.m_window = &own;
	record.m_hwnd = no_window;
	record.dispatch(no_window, WM_NCDESTROY, 0, 0);
	FGUI_CHECK(record.m_closed && record.m_destroyed && !record.m_hwnd && !own.handle);
	record.m_window = nullptr;
}

FGUI_TEST(window_size_kept) {
	// another thread handles WM_SIZE while the renderer takes the size before it over. only the flag counts here: a borrowed window
	// gets its size from the targets
	c_input source;
	c_window own(false, GetCurrentProcessId(), nullptr, no_window, source);
	auto owned = std::make_unique<c_shown_backend>();
	auto& backend = *owned;
	c_renderer renderer(std::move(owned), own, source);
	renderer.initialize();
	const auto size = [&own](int width, int height) { own.window_proc(no_window, WM_SIZE, SIZE_RESTORED, MAKELPARAM(width, height)); };
	size(300, 200);
	backend.m_on_begin = [&] { size(400, 250); };
	renderer.begin_frame();
	renderer.end_frame();
	FGUI_CHECK(backend.m_saw_resize && own.needs_resize());
	backend.m_on_begin = nullptr;
	renderer.begin_frame();
	renderer.end_frame();
	FGUI_CHECK(backend.m_saw_resize && !own.needs_resize());
	renderer.begin_frame();
	renderer.end_frame();
	FGUI_CHECK(!backend.m_saw_resize);
}

FGUI_TEST(window_shutdown_inside) {
	// a hook that runs inside Present or ResizeBuffers ends the context. borrows the desktop's window, nothing is created or drawn
	const HWND hwnd = GetDesktopWindow();
	for (const bool in_begin : { false, true }) {
		c_context context;
		FGUI_CHECK(start_shown(context, nullptr, hwnd) && is_window_alive(context));
		auto& renderer = *context.get_renderer();
		auto& backend = shown_backend(context);
		bool again = true;
		(in_begin ? backend.m_on_begin : backend.m_on_end) = [&] {
			context.shutdown();
			again = start_shown(context, nullptr, hwnd);
		};
		renderer.begin_frame();
		renderer.end_frame();
		FGUI_CHECK(context.get_renderer() == &renderer && &shown_backend(context) == &backend && !again && !is_window_alive(context));

		if (in_begin) {
			FGUI_CHECK(start_shown(context, nullptr, hwnd) && is_window_alive(context) && !shown_backend(context).m_on_begin);
			context.get_renderer()->begin_frame();
			context.get_renderer()->end_frame();
		}
		context.shutdown();
		FGUI_CHECK(!context.get_renderer() && !context.get_window());
	}
}

namespace {
	// what a call writes for the program to read
	template <typename fn>
	std::string told_by(fn&& call) {
		std::ostringstream told;
		auto* const before = std::cerr.rdbuf(told.rdbuf());
		call();
		std::cerr.rdbuf(before);
		return told.str();
	}

	size_t count_of(std::string_view text, std::string_view part) {
		size_t count = 0;
		for (auto at = text.find(part); at != text.npos; at = text.find(part, at + part.size()))
			++count;
		return count;
	}

	// true: it refused and said so. false: it did what it is for
	bool refused_elsewhere(c_context& context) {
		auto* const renderer = context.get_renderer();
		const auto told = told_by([&] { std::thread([&] { context.shutdown(); }).join(); });
		const bool kept = renderer && context.get_renderer() == renderer && context.get_window();
		FGUI_CHECK(kept ? count_of(told, "another thread") == 1 : !context.get_renderer() && !context.get_window() && told.empty());
		return kept;
	}
}

FGUI_TEST(window_shutdown_drawing) {
	// from another thread while this one draws, between begin_frame and the end of the frame
	const HWND hwnd = GetDesktopWindow();
	enum class way { drawn, skipped, resized, abandoned };
	for (const auto how : { way::drawn, way::skipped, way::resized, way::abandoned }) {
		c_context context;
		FGUI_CHECK(start_shown(context, nullptr, hwnd));
		auto& renderer = *context.get_renderer();
		if (how == way::skipped)
			shown_backend(context).skip(true);
		if (how == way::resized)
			context.get_window()->window_proc(hwnd, WM_SIZE, SIZE_RESTORED, MAKELPARAM(300, 200));
		renderer.begin_frame();
		FGUI_CHECK(refused_elsewhere(context) && refused_elsewhere(context));
		renderer.draw_quad({ 0, 0 }, { 8, 8 }, { 1.f, 1.f, 1.f, 1.f });
		how == way::abandoned ? renderer.abandon_frame() : renderer.end_frame();
		FGUI_CHECK(!refused_elsewhere(context));
	}

	// a begin that threw has opened nothing
	{
		c_context context;
		FGUI_CHECK(start_shown(context, nullptr, hwnd));
		shown_backend(context).m_on_begin = [] { throw std::runtime_error("no frame"); };
		bool threw = false;
		try {
			context.get_renderer()->begin_frame();
		} catch (const std::runtime_error&) {
			threw = true;
		}
		FGUI_CHECK(threw && !refused_elsewhere(context));
	}

	// nobody draws any more if the thread has ended, even if it left its frame open
	{
		c_context context;
		FGUI_CHECK(start_shown(context, nullptr, hwnd));
		std::thread([&] { context.get_renderer()->begin_frame(); }).join();
		FGUI_CHECK(!refused_elsewhere(context));
	}

	// the thread of the frame itself ends it at once, as ever
	c_context context;
	FGUI_CHECK(start_shown(context, nullptr, hwnd));
	context.get_renderer()->begin_frame();
	context.shutdown();
	FGUI_CHECK(!context.get_renderer() && !context.get_window());
}

FGUI_TEST(window_shutdown_waiting) {
	// from another thread while the one that draws is in wait_for_frame
	c_context context;
	FGUI_CHECK(start_shown(context, nullptr, GetDesktopWindow()));
	auto& renderer = *context.get_renderer();
	auto pacing = s_frame_pacing::off();
	pacing.m_max_fps = 0.2f;
	pacing.m_wait = frame_wait::manual;
	FGUI_CHECK(renderer.set_frame_pacing(pacing));
	std::atomic<bool> drawn = false, waited = false, done = false;
	std::thread loop([&] {
		renderer.begin_frame();
		renderer.end_frame();
		drawn = true;
		wait_for_frame({ &context });
		waited = true;
		while (!done)
			Sleep(1);
	});
	while (!drawn)
		Sleep(1);
	Sleep(100);
	const auto told = told_by([&] { context.shutdown(); });
	const bool kept = context.get_renderer() == &renderer;
	if (kept)
		renderer.wake();
	while (!waited)
		Sleep(1);
	const auto after = told_by([&] { context.shutdown(); }); // that thread goes on, but has nothing to do with the context any more
	const bool freed = !context.get_renderer();
	done = true;
	loop.join();
	FGUI_CHECK(kept && count_of(told, "another thread") == 1 && freed && after.empty());
}

namespace {
	class c_idle_hosted final : public c_hosted_backend {
	public:
		void begin_frame() override {
			if (m_on_begin)
				m_on_begin();
		}
		void submit(const s_draw_list&) override {}
		void end_frame() override {}
		void abandon_frame() override {}
		texture_handle create_texture(uint32_t, uint32_t, const uint8_t*) override { return 0; }
		void destroy_texture(texture_handle) override {}
		uint32_t texture_free_count() const override { return 0; }
		void shutdown() override {}
		s_hosted_result check_shutdown() noexcept override {
			++m_checks;
			return { m_answer };
		}

		std::function<void()> m_on_begin;
		int m_checks = 0; // a real one frees something in there
		hosted_status m_answer = hosted_status::ok;

	private:
		int32_t removed_reason() const noexcept override { return 0; }
	};

	c_idle_hosted& start_idle(c_context& context) {
		FGUI_CHECK(s_backend_access::start_window(context, nullptr, GetDesktopWindow(), [](c_window&) -> std::unique_ptr<c_backend> { return std::make_unique<c_idle_hosted>(); }));
		auto* const backend = dynamic_cast<c_idle_hosted*>(s_backend_access::get(context.get_renderer()));
		FGUI_CHECK(backend);
		return *backend;
	}
}

FGUI_TEST(window_shutdown_hosted) {
	// ok means that everything was released, so not while another thread is in a call
	c_context context;
	auto& backend = start_idle(context);
	auto& renderer = *context.get_renderer();
	auto answer = hosted_status::ok;
	std::string told;
	backend.m_on_begin = [&] { told += told_by([&] { std::thread([&] { answer = shutdown_hosted(context).m_status; }).join(); }); };
	renderer.begin_frame();
	renderer.end_frame();
	FGUI_CHECK(answer == hosted_status::busy && context.get_renderer() == &renderer && count_of(told, "another thread") == 1);
	FGUI_CHECK(shutdown_hosted(context).m_status == hosted_status::ok && !context.get_renderer());
}

FGUI_TEST(window_shutdown_hosted_first) {
	// a refusal frees nothing, so the backend is not even asked
	c_context context;
	auto& backend = start_idle(context);
	auto& renderer = *context.get_renderer();
	backend.m_answer = hosted_status::unreported;
	auto answer = hosted_status::ok;
	backend.m_on_begin = [&] { (void)told_by([&] { std::thread([&] { answer = shutdown_hosted(context).m_status; }).join(); }); };
	renderer.begin_frame();
	renderer.end_frame();
	FGUI_CHECK(answer == hosted_status::busy && !backend.m_checks);

	FGUI_CHECK(shutdown_hosted(context).m_status == hosted_status::unreported && backend.m_checks == 1 && context.get_renderer() == &renderer);
	backend.m_answer = hosted_status::ok;
	FGUI_CHECK(shutdown_hosted(context).m_status == hosted_status::ok && !context.get_renderer());
}

FGUI_TEST(window_shutdown_left_open) {
	// a thread of a pool leaves its frame open and goes on with other work. abandon_frame ends it from here
	for (const bool hosted : { false, true }) {
		c_context context;
		if (hosted)
			(void)start_idle(context);
		else
			FGUI_CHECK(start_shown(context, nullptr, GetDesktopWindow()));
		auto& renderer = *context.get_renderer();
		std::atomic<bool> drawn = false, done = false;
		std::thread pool([&] {
			renderer.begin_frame();
			renderer.draw_quad({ 0, 0 }, { 8, 8 }, { 1.f, 1.f, 1.f, 1.f });
			drawn = true;
			while (!done)
				Sleep(1);
		});
		while (!drawn)
			Sleep(1);

		auto answer = hosted_status::ok;
		const auto stop = [&] {
			if (hosted)
				answer = shutdown_hosted(context).m_status;
			else
				context.shutdown();
		};
		const auto told = told_by(stop);
		const bool kept = context.get_renderer() == &renderer && answer == (hosted ? hosted_status::frame_open : hosted_status::ok);
		if (kept)
			renderer.abandon_frame();
		const auto after = told_by(stop);
		const bool freed = !context.get_renderer() && answer == hosted_status::ok;
		done = true;
		pool.join();
		FGUI_CHECK(kept && count_of(told, "another thread") == (hosted ? 0 : 1) && freed && after.empty());
	}
}

FGUI_TEST(window_shutdown_elsewhere) {
	// from another thread while a frame runs. it must learn that nothing was freed
	c_context context;
	FGUI_CHECK(start_shown(context, nullptr, GetDesktopWindow()));
	auto& renderer = *context.get_renderer();
	auto& backend = shown_backend(context);
	std::ostringstream told;
	for (auto* const place : { &backend.m_on_begin, &backend.m_on_end }) {
		*place = [&] {
			auto* const before = std::cerr.rdbuf(told.rdbuf());
			std::thread([&] { context.shutdown(); }).join();
			std::cerr.rdbuf(before);
		};
		renderer.begin_frame();
		renderer.end_frame();
		*place = nullptr;
		FGUI_CHECK(context.get_renderer() == &renderer && is_window_alive(context) && told.str().find("another thread") != std::string::npos);
		told.str({});
	}

	// between two frames it is as ever
	std::thread([&] { context.shutdown(); }).join();
	FGUI_CHECK(!context.get_renderer() && told.str().empty());
}

namespace {
	// a swapchain that has lost its buffers. every method fails, laid out as com does it
	class c_broken_chain {
	public:
		c_broken_chain() {
			m_methods.fill(reinterpret_cast<void*>(&fail));
			m_methods[13] = reinterpret_cast<void*>(&resize_buffers);
			resizes = 0;
			answer = E_OUTOFMEMORY;
			current = this;
		}
		IDXGISwapChain3* get() { return reinterpret_cast<IDXGISwapChain3*>(this); }

		static inline int resizes = 0;
		static inline HRESULT answer = E_OUTOFMEMORY; // of ResizeBuffers
		static inline c_broken_chain* current = nullptr;

	private:
		static HRESULT WINAPI fail() { return E_OUTOFMEMORY; }
		static HRESULT WINAPI resize_buffers() {
			++resizes;
			return answer;
		}

		void** m_table = m_methods.data(); // has to be the first member
		std::array<void*, 40> m_methods;
	};

	std::unique_ptr<c_dx12_backend> broken_dx12(c_window& target) {
		auto backend = std::make_unique<c_dx12_backend>(target, D3D_FEATURE_LEVEL_12_0, 2, s_context_config{});
		backend->set_mode(render_mode::standalone);
		backend->swapchain = c_broken_chain::current->get();
		return backend;
	}

	// d3d11 makes its swapchain together with a device. an explicit instantiation may name private members
	void give_chain(c_dx11_backend& backend, IDXGISwapChain1* chain, HWND hwnd);
	template <auto owned, auto used, auto window>
	struct s_dx11_parts {
		friend void give_chain(c_dx11_backend& backend, IDXGISwapChain1* chain, HWND hwnd) {
			(backend.*owned).Attach(chain);
			backend.*used = chain;
			backend.*window = hwnd;
		}
	};
	template struct s_dx11_parts<&c_dx11_backend::m_owned_swapchain, &c_dx11_backend::m_swapchain, &c_dx11_backend::m_hwnd>;
}

FGUI_TEST(window_resize_told) {
	// std::cerr hears of a failed resize once, not at every try, and of its end
	const HWND hwnd = GetDesktopWindow();
	constexpr std::string_view failure = "resize the swapchain buffers", again = "has the size of its window again";
	c_broken_chain chain;
	{
		c_dx11_backend backend;
		give_chain(backend, chain.get(), hwnd);
		const auto tries = [&](int count, UINT width) {
			return told_by([&] {
				for (int i = 0; i < count; ++i)
					backend.resize(width, 200);
			});
		};
		auto told = tries(3, 300);
		FGUI_CHECK(chain.resizes == 3 && count_of(told, failure) == 1 && !count_of(told, again));
		FGUI_CHECK(!count_of(tries(1, 310), failure)); // another size, still the same trouble
		chain.answer = S_OK;
		told = tries(2, 310);
		FGUI_CHECK(chain.resizes == 5 && count_of(told, again) == 1 && !count_of(told, failure));
		chain.answer = E_OUTOFMEMORY;
		FGUI_CHECK(count_of(tries(2, 300), failure) == 1);
	}

	c_input source;
	c_window own(false, GetCurrentProcessId(), nullptr, hwnd, source);
	const auto backend = broken_dx12(own);
	const auto before = chain.resizes;
	const auto told = told_by([&] {
		for (int i = 0; i < 3; ++i)
			backend->resize(300, 200);
	});
	FGUI_CHECK(chain.resizes == before + 3 && count_of(told, failure) == 1 && count_of(told, "recreate the render targets") == 1 && !count_of(told, again));
}

FGUI_TEST(window_resize_rebuilt) {
	// targets that a call of the program could not rebuild are tried again like after a new size
	for (const bool facade : { true, false }) {
		c_broken_chain chain;
		c_context context;
		FGUI_CHECK(s_backend_access::start_window(context, nullptr, GetDesktopWindow(), [](c_window& target) -> std::unique_ptr<c_backend> { return broken_dx12(target); }));
		auto& renderer = *context.get_renderer();
		if (facade)
			FGUI_CHECK(!recreate_swapchain_buffers(context));
		else
			renderer.create_resources();
		FGUI_CHECK(chain.resizes == 1);
		const auto start = std::chrono::steady_clock::now();
		while (std::chrono::steady_clock::now() - start < std::chrono::milliseconds(300)) {
			renderer.begin_frame();
			renderer.end_frame();
			Sleep(5);
		}
		FGUI_CHECK(chain.resizes >= 3 && chain.resizes <= 5);
	}
}

FGUI_TEST(window_resize_remembered) {
	// buffers of the old size must not make the window forget its own, or the next try asks for the old one
	const HWND hwnd = GetDesktopWindow();
	c_context context;
	FGUI_CHECK(start_shown(context, nullptr, hwnd));
	auto& target = *context.get_window();
	target.window_proc(hwnd, WM_SIZE, SIZE_RESTORED, MAKELPARAM(300, 200));
	shown_backend(context).fail_resize();
	FGUI_CHECK(recreate_swapchain_buffers(context) && target.width == 300 && target.height == 200);
}

FGUI_TEST(window_resize_sleeps) {
	// between two tries nothing can be drawn, so the loop waits for the next one. a message and a wake still end that at once
	const HWND hwnd = GetDesktopWindow();
	c_broken_chain chain;
	c_input source;
	c_window own(false, GetCurrentProcessId(), nullptr, hwnd, source);
	c_renderer renderer(broken_dx12(own), own, source);
	auto pacing = s_frame_pacing::off();
	pacing.m_max_fps = 10000.f;
	FGUI_CHECK(renderer.set_frame_pacing(pacing));
	const auto frame = [&] {
		const auto start = std::chrono::steady_clock::now();
		renderer.begin_frame();
		renderer.end_frame();
		return std::chrono::steady_clock::now() - start;
	};
	own.window_proc(hwnd, WM_SIZE, SIZE_RESTORED, MAKELPARAM(300, 200));
	int frames = 0;
	const auto start = std::chrono::steady_clock::now();
	for (; chain.resizes < 4 && std::chrono::steady_clock::now() - start < std::chrono::seconds(5); ++frames)
		frame();
	const auto until = std::chrono::steady_clock::now() - start;
	FGUI_CHECK(chain.resizes == 4 && until > std::chrono::milliseconds(300) && until < std::chrono::seconds(2) && frames <= 20);

	// the frame of the fourth one slept already, so this one makes the fifth. the sixth is 800 ms away
	MSG msg{};
	PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE);
	FGUI_CHECK(PostThreadMessageW(GetCurrentThreadId(), WM_APP, 0, 0) && frame() < std::chrono::milliseconds(100));
	FGUI_CHECK(PeekMessageW(&msg, nullptr, WM_APP, WM_APP, PM_REMOVE));
	std::thread other([&] {
		Sleep(30);
		renderer.wake();
	});
	const auto woken = frame();
	other.join();
	FGUI_CHECK(woken > std::chrono::milliseconds(20) && woken < std::chrono::milliseconds(200) && chain.resizes == 5);
}

FGUI_TEST(window_resize_rule) {
	// d3d11 and d3d12: the pause doubles from 50 ms to a second, for the same size
	c_resize_retry retry;
	FGUI_CHECK(retry.due(300, 200, 0) && !retry.failing());
	uint64_t now = 1000;
	for (const uint32_t pause : { 50, 100, 200, 400, 800, 1000, 1000 }) {
		retry.failed(300, 200, now);
		FGUI_CHECK(retry.failing() && !retry.due(300, 200, now) && !retry.due(300, 200, now + pause - 1) && retry.due(300, 200, now + pause));
		FGUI_CHECK(retry.due(301, 200, now) && retry.due(300, 201, now));
		now += pause;
	}
	retry.failed(300, 201, now);
	FGUI_CHECK(!retry.due(300, 201, now + 49) && retry.due(300, 201, now + 50));
	retry.done();
	FGUI_CHECK(retry.due(300, 201, now) && !retry.failing());
	retry.failed(300, 201, now);
	FGUI_CHECK(retry.due(300, 201, now + 50));
}

FGUI_TEST(window_resize_retried) {
	// dx12 without a device: no memory for new buffers, and no second WM_SIZE. borrows the desktop's window, nothing is created or drawn
	const HWND hwnd = GetDesktopWindow();
	c_broken_chain chain;
	c_input source;
	c_window own(false, GetCurrentProcessId(), nullptr, hwnd, source);
	auto owned = std::make_unique<c_dx12_backend>(own, D3D_FEATURE_LEVEL_12_0, 2, s_context_config{});
	owned->set_mode(render_mode::standalone);
	owned->swapchain = chain.get();
	c_renderer renderer(std::move(owned), own, source);
	const auto frame = [&] {
		renderer.begin_frame();
		renderer.end_frame();
	};
	const auto size = [&](int width) { own.window_proc(hwnd, WM_SIZE, SIZE_RESTORED, MAKELPARAM(width, 200)); };

	frame();
	FGUI_CHECK(!chain.resizes); // nothing has failed yet
	size(300);
	frame();
	FGUI_CHECK(chain.resizes == 1);
	const auto start = std::chrono::steady_clock::now();
	while (std::chrono::steady_clock::now() - start < std::chrono::milliseconds(600)) {
		frame();
		Sleep(5);
	}
	FGUI_CHECK(chain.resizes >= 3 && chain.resizes <= 4); // after 50, 150 and 350 ms, the next one at 750

	const int before = chain.resizes;
	size(310);
	frame();
	FGUI_CHECK(chain.resizes == before + 1);
}

FGUI_TEST(window_foreign_owner) {
	// that of another thread would join the input queues. refused before a window, a class or a device exists
	for (const bool child : { false, true }) {
		c_context context;
		s_window_desc desc;
		(child ? desc.m_parent : desc.m_owner) = GetDesktopWindow();
		if (child)
			desc.m_frame = window_frame::none;
		FGUI_CHECK(!initialize_dx11(context, desc) && !initialize(context, desc) && !context.get_renderer() && !context.get_window());
		FGUI_CHECK(!get_retention_stats().m_entries);
	}
}

FGUI_TEST(window_needs) {
	FGUI_CHECK(needs_of("window_styles") == needs::nothing && needs_of("window_live_hook") == needs::messages && needs_of("window_chain_plain_dx12") == needs::window);
	for (const char* shown : { "window_show_plain_dx12", "window_show_faint_dx11", "window_show_new_case" })
		FGUI_CHECK(needs_of(shown) == needs::shown);
	FGUI_CHECK(card_of("window_show_full_dx12") == card_use::needs && card_of("window_show_plain_dx12") == card_use::may && card_of("window_show_edges_dx12") == card_use::never);
}
