// five programs with the window and pacing api. they compile and link as c++17 programs would. only the second one is started, by
// name and on demand
#include "test.h"
#include <flashgui_dx11.h>
#include <flashgui/ui.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iterator>
#include <optional>
#include <string>

using steady_clock = std::chrono::steady_clock;

// false: WM_QUIT
static bool handle_messages() {
	MSG msg{};
	while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
		if (msg.message == WM_QUIT)
			return false;
		TranslateMessage(&msg);
		DispatchMessageW(&msg);
	}
	return true;
}

// a stopped context may come back. it needs no Sleep of ours any more, end_frame waits then too
static bool go_on() {
	return fgui::is_window_alive() && (fgui::try_recover() || fgui::get_context_status().m_state != fgui::context_state::terminal);
}

static int leave() {
	fgui::render.reset();
	fgui::window.reset();
	return 0;
}

// 1. a tool window with a fixed size -------------------------------------------------------------------------------------

static int tool_window(HWND owner) {
	fgui::s_window_desc desc;
	desc.m_title = "Inspector";
	desc.m_icon_resource = 101;
	desc.m_size = { 320.f, 480.f };
	desc.m_center = true;
	desc.m_resizable = false; // takes the maximize button with it
	desc.m_buttons = fgui::window_button_close;
	desc.m_owner = owner; // above it, and without a button in the taskbar
	desc.m_theme.m_dark = true;
	if (!fgui::initialize_dx11(desc))
		return 1;

	while (handle_messages() && go_on()) {
		fgui::render->begin_frame();
		fgui::s_text_desc text;
		text.m_family = L"Segoe UI";
		text.m_pos = { 16.f, 16.f }; // window units: the renderer follows the monitor's scale
		fgui::render->draw_text_desc("Nothing selected", text);
		fgui::render->redraw_after(-1.f); // the picture stays until something happens
		fgui::render->end_frame();
	}
	return leave();
}

// 2. an application whose title bar is made with the ui layer --------------------------------------------------------------

constexpr float note_inset = 20.f;

enum class title_action { none, minimize, maximize, restore, close };

struct s_title_bar {
	fgui::s_window_region m_regions[4]{};
	title_action m_action = title_action::none;
};

static fgui::s_window_region title_button(fgui::c_ui_context& ui, const char* key, title_action action, title_action& clicked) {
	using namespace fgui;
	const auto item = ui.item(key, ui_role::button, { 0.f, ui.metrics().m_title_bar });
	if (ui.button_behavior(item).m_activated)
		clicked = action;

	const auto& box = item.m_bounds;
	const bool middle = action == title_action::maximize || action == title_action::restore;
	const s_window_region region{ box, middle ? window_part::maximize_button : window_part::client };
	if (!item.m_visible)
		return region;
	auto& draw = ui.renderer();
	const auto snap = pixel_snap::nearest;
	auto face = ui.color(ui_color::surface_chrome);
	auto ink = ui.color(ui_color::text_primary);
	if (item.m_hovered || item.m_active) {
		if (action == title_action::close) {
			face = item.m_active ? s_color::from_rgba8(168, 16, 28) : s_color::from_rgba8(202, 28, 43);
			ink = {};
		} else {
			face = ui.color(item.m_active ? ui_color::border_strong : ui_color::surface_control_hot_top);
		}
		draw.draw_quad_desc({ box, face, 0.f, snap });
	}

	// whole pixels for the stroke and the side, even when the scale is fractional
	const float scale = draw.dpi_scale();
	const float stroke = std::round(scale) / scale;
	const float half = std::round(10.f * scale) * 0.5f / scale;
	const auto center = [&](float a, float b) { return std::round(((a + b) * 0.5f - half) * scale) / scale + half; };
	const float x = center(box.m_left, box.m_right), y = center(box.m_top, box.m_bottom);
	const float reach = half - stroke * 0.5f;
	if (action == title_action::minimize) {
		draw.draw_line_desc({ { x - reach, y }, { x + reach, y }, ink, stroke, snap });
	} else if (action == title_action::close) {
		draw.draw_line_desc({ { x - reach, y - reach }, { x + reach, y + reach }, ink, stroke, snap });
		draw.draw_line_desc({ { x - reach, y + reach }, { x + reach, y - reach }, ink, stroke, snap });
	} else {
		s_rounded_quad_desc square;
		square.m_color = face; // the front square hides part of the back one
		square.m_border_width = stroke;
		square.m_border_color = ink;
		square.m_snap = snap;
		const float offset = action == title_action::restore ? std::round(2.f * scale) / scale : 0.f;
		if (offset) {
			square.m_bounds = s_rectf::from_edges(x - half + offset, y - half, x + half, y + half - offset);
			draw.draw_rounded_quad_desc(square);
		}
		square.m_bounds = s_rectf::from_edges(x - half, y - half + offset, x + half - offset, y + half);
		draw.draw_rounded_quad_desc(square);
	}
	if (item.m_show_focus)
		ui.paint({ ui_part::focus, s_rectf::from_edges(box.m_left + 4.f, box.m_top + 4.f, box.m_right - 4.f, box.m_bottom - 4.f) });
	return region;
}

static s_title_bar draw_title_bar(fgui::c_ui_context& ui, bool maximized) {
	using namespace fgui;
	const float scale = ui.renderer().dpi_scale();
	// hits compare whole pixels with unsnapped edges. leave each left edge just inside its first pixel after a dpi round trip
	const auto button = s_ui_track::fixed((std::round(44.f * scale) + 1.f / 64.f) / scale);
	auto row = ui.row("title", { s_ui_track::flex(), button, button, button });
	auto title = ui.item("caption", ui_role::none, { 0.f, ui.metrics().m_title_bar }).m_bounds;
	const auto strip = s_rectf::from_edges(0.f, 0.f, ui.renderer().target_size().m_x, title.m_bottom);
	ui.renderer().draw_quad_desc({ strip, ui.color(ui_color::surface_chrome), 0.f, pixel_snap::nearest });
	title.m_left += note_inset;
	const auto size = ui.override_metric(&s_ui_metrics::m_text, 16.f);
	ui.draw_text(title, "Notes", { ui_color::text_primary, ui_align::start, false, true });

	// the whole strip drags. the controls lie above it, and there the upper edge does not resize
	s_title_bar bar;
	bar.m_regions[0] = { strip, window_part::caption };
	bar.m_regions[1] = title_button(ui, "minimize", title_action::minimize, bar.m_action);
	bar.m_regions[2] = title_button(ui, "maximize", maximized ? title_action::restore : title_action::maximize, bar.m_action);
	bar.m_regions[3] = title_button(ui, "close", title_action::close, bar.m_action);
	auto divider = strip;
	divider.m_top = strip.m_bottom - 1.f / scale;
	ui.renderer().draw_quad_desc({ divider, ui.color(ui_color::border_subtle), 0.f, pixel_snap::nearest });
	return bar;
}

struct s_note {
	std::string m_text = "Return the library books on Friday";
	std::optional<std::string> m_saved;
	bool m_warning = false;
};

static s_title_bar draw_notes(fgui::c_ui_context& ui, s_note& note, const fgui::s_window_state& state) {
	using namespace fgui;
	const auto padding = ui.override_metric(&s_ui_metrics::m_panel_padding, 0.f);
	const auto rim = ui.override_metric(&s_ui_metrics::m_border, 0.f);
	const auto gap = ui.override_metric(&s_ui_metrics::m_control_gap, 0.f);
	s_ui_window_desc root;
	root.m_fill_target = true;
	root.m_title_bar = root.m_movable = root.m_resizable = false;
	auto page = ui.window("root", {}, root);
	if (!page)
		return {};

	const auto bar = draw_title_bar(ui, state.m_mode == window_mode::maximized);
	const auto border = ui.override_metric(&s_ui_metrics::m_border, 1.f);
	const auto height = ui.override_metric(&s_ui_metrics::m_control, 32.f);
	const float width = (std::min)(ui.renderer().target_size().m_x - 2.f * note_inset, 600.f);
	ui.space(32.f);
	// the empty first cell of each line keeps the text, field and action aligned
	const auto body = ui.row("body", { s_ui_track::fixed(note_inset), s_ui_track::fixed(width) });
	ui.space(0.f);
	ui.label("Quick note", { ui_color::text_secondary, ui_align::start, false, true });
	ui.space(0.f);
	s_ui_text_field_desc field;
	field.m_hint = "Write a note";
	field.m_live = true; // alt + f4 can come before the edit ends
	const auto below = ui.override_metric(&s_ui_metrics::m_row_gap, 12.f);
	ui.text_field("note", {}, note.m_text, field);

	ui.space(0.f);
	const auto spacing = ui.override_metric(&s_ui_metrics::m_control_gap, 12.f);
	const auto line = ui.override_metric(&s_ui_metrics::m_row, 36.f);
	const auto actions = ui.row("actions", { s_ui_track::fixed(84.f), s_ui_track::flex() });
	if (ui.button("save", "Save", { true }).m_activated)
		note.m_saved = note.m_text;
	const bool saved = note.m_saved == note.m_text;
	note.m_warning = !saved && (note.m_warning || state.m_close_requested);
	if (note.m_warning)
		ui.label("Save the note first", { ui_color::status_warning });
	else
		ui.label(saved ? "Saved" : "Edited", { ui_color::text_muted });
	return bar;
}

static int borderless_app() {
	fgui::s_window_desc desc;
	desc.m_title = "Notes"; // for the taskbar
	desc.m_frame = fgui::window_frame::custom;
	desc.m_size = { 480.f, 240.f };
	desc.m_min_size = { 330.f, 240.f }; // small enough for every snap layout
	desc.m_dpi = fgui::window_dpi::per_monitor; // this program has no manifest
	desc.m_ask_before_close = true;
	if (!fgui::initialize(desc))
		return 1;

	fgui::c_ui_context ui;
	s_note note;
	auto last = steady_clock::now();
	while (handle_messages() && go_on()) {
		const auto now = steady_clock::now();
		fgui::render->begin_frame();
		ui.begin_frame(*fgui::render, std::chrono::duration<float>(now - last).count());
		last = now;

		auto& window = *fgui::window;
		const auto bar = draw_notes(ui, note, window.state());
		ui.end_frame();
		window.set_regions(bar.m_regions, std::size(bar.m_regions), fgui::render->dpi_scale());
		if (window.state().m_close_requested && note.m_saved == note.m_text)
			window.close();
		else if (bar.m_action == title_action::minimize)
			window.set_mode(fgui::window_mode::minimized);
		else if (bar.m_action == title_action::maximize)
			window.set_mode(fgui::window_mode::maximized);
		else if (bar.m_action == title_action::restore)
			window.set_mode(fgui::window_mode::normal);
		else if (bar.m_action == title_action::close)
			SendMessageW(window.handle, WM_CLOSE, 0, 0); // like alt + f4, so it asks too

		// waits until the ui looks different or something happens
		fgui::render->redraw_after(ui.output().m_redraw_after);
		fgui::render->end_frame();
	}
	return leave();
}

// 3. a transparent overlay over a whole monitor ----------------------------------------------------------------------------

static int overlay() {
	fgui::s_window_desc desc;
	desc.m_title = "Overlay";
	desc.m_frame = fgui::window_frame::none;
	desc.m_fullscreen = true;
	desc.m_transparent = true;
	desc.m_click_through = true;
	desc.m_topmost = true;
	desc.m_accepts_focus = desc.m_activate = false;
	desc.m_taskbar = fgui::window_taskbar::hide;
	desc.m_scale_with_dpi = false; // pixels
	if (!fgui::initialize(desc, 3))
		return 1;
	fgui::set_max_fps(30.f);

	bool editing = false, was_down = false;
	while (handle_messages() && go_on()) {
		// a click-through window gets no input, so ask for the key that ends it
		const bool down = GetAsyncKeyState(VK_INSERT) < 0;
		if (down && !was_down) {
			editing = !editing;
			fgui::window->set_click_through(!editing);
		}
		was_down = down;

		fgui::render->begin_frame();
		fgui::render->draw_quad({ 20, 20 }, { 260, 40 }, { 0.f, 0.f, 0.f, editing ? 0.9f : 0.5f });
		fgui::render->draw_text(editing ? "Insert: back to the game" : "Insert: edit", { 32, 30 }, L"Segoe UI", 16, { 1.f, 1.f, 1.f, 1.f });
		fgui::render->end_frame();
	}
	return leave();
}

// 4. at most 60 frames per second, less when nobody looks -------------------------------------------------------------------

static int limited() {
	if (!fgui::initialize()) // the fixed window of every program so far
		return 1;
	fgui::window->set_title("60 fps");

	// this line alone is enough: a minimized or covered window slows down by itself
	fgui::set_max_fps(60.f);

	// optional: other rates
	auto pacing = fgui::render->frame_pacing();
	pacing.m_unfocused_fps = 20.f;
	pacing.m_minimized_fps = 2.f;
	fgui::render->set_frame_pacing(pacing);

	fgui::render->set_frame_stats(true);
	while (handle_messages() && go_on()) {
		fgui::render->begin_frame();
		fgui::s_frame_stats stats{};
		if (fgui::render->get_frame_stats(stats)) {
			const uint64_t work = stats.m_cpu_ns - stats.m_present_ns - stats.m_gpu_wait_ns;
			fgui::render->draw_text("work " + std::to_string(work / 1000) + " us, waited " + std::to_string(stats.m_pace_wait_ns / 1000) + " us",
				{ 10, 10 }, L"Segoe UI", 16, { 1.f, 1.f, 1.f, 1.f });
		}
		fgui::render->end_frame(); // waits here, so the next frame begins with the newest input
	}
	return leave();
}

// 5. two windows on one thread, each with a rate of its own ------------------------------------------------------------------

static void draw_if_due(fgui::c_context& context, const char* text) {
	auto* const render = context.get_renderer();
	if (!render || !fgui::is_window_alive(context) || render->time_to_next_frame() != 0.f)
		return;

	render->begin_frame();
	render->draw_text(text, { 16, 16 }, L"Segoe UI", 16, { 1.f, 1.f, 1.f, 1.f });
	render->end_frame();
	(void)fgui::try_recover(context);
}

static int two_windows() {
	fgui::c_context main_window, tools;

	fgui::s_window_desc desc;
	desc.m_title = "Main";
	if (!fgui::initialize(main_window, desc))
		return 1;

	fgui::s_window_desc tools_desc;
	tools_desc.m_title = "Tools";
	tools_desc.m_size = { 260.f, 400.f };
	tools_desc.m_owner = main_window.get_window()->handle;
	tools_desc.m_activate = false;
	if (!fgui::initialize(tools, tools_desc))
		return 1;

	fgui::s_frame_pacing pacing;
	pacing.m_wait = fgui::frame_wait::manual;
	pacing.m_max_fps = 120.f;
	main_window.get_renderer()->set_frame_pacing(pacing);
	pacing.m_max_fps = 15.f;
	tools.get_renderer()->set_frame_pacing(pacing);

	// explicit contexts post no WM_QUIT when their window closes
	while (fgui::is_window_alive(main_window) && !fgui::is_device_lost(main_window)) {
		fgui::wait_for_frame({ &main_window, &tools });
		if (!handle_messages())
			break;
		draw_if_due(main_window, "main");
		draw_if_due(tools, "tools");
	}
	tools.shutdown(); // before its owner
	main_window.shutdown();
	return 0;
}

#include "ui_fixture.h"
#include "../flashgui/window_frame.h"

FGUI_TEST(window_usage) {
	using namespace fgui;
	// keeps the references through dead code elimination
	static int (*const volatile programs[])() = { [] { return tool_window(nullptr); }, borderless_app, overlay, limited, two_windows };
	for (const auto program : programs)
		FGUI_CHECK(program != nullptr);

	// exercise the same page and hit regions without creating a window
	tests::c_ui_fixture fixture;
	s_window_state state;
	s_note note;
	s_title_bar bar;
	const auto draw = [&] { bar = draw_notes(fixture.m_ui, note, state); };
	for (float scale : { 1.f, 1.25f, 1.5f, 1.75f, 2.f }) {
		fixture.set_scale(scale);
		for (float width : { 330.f, 1201.f }) {
			const long right = std::lround(width * scale), bottom = std::lround(240.f * scale);
			fixture.m_backend->m_width = right;
			fixture.m_backend->m_height = bottom;
			fixture.settle(draw);
			const auto field = fixture.part(ui_part::field).m_bounds, save = fixture.part(ui_part::button).m_bounds;
			FGUI_CHECK(field.m_left == note_inset && field.width() >= 280 && field.width() <= 600);
			FGUI_CHECK(field.m_top > bar.m_regions[0].m_bounds.m_bottom && field.m_bottom < save.m_top);
			FGUI_CHECK(save.m_left == field.m_left && save.width() == 84 && save.m_bottom < 240.f);
			fixture.drawn_before(save);
			const auto middle = fixture.middle(bar.m_regions[2].m_bounds);
			const auto& instances = fixture.m_backend->m_list.instances;
			FGUI_CHECK(std::any_of(instances.begin(), instances.end(), [&](const auto& shape) {
				return shape.size.x == shape.size.y && shape.size.x == std::round(10.f * scale) && shape.stroke_width == std::round(scale)
					&& std::abs(shape.pos.x + shape.size.x * 0.5f - middle.m_x * scale) < 1.f && std::abs(shape.pos.y + shape.size.y * 0.5f - middle.m_y * scale) < 1.f;
			}));

			s_hit_view view;
			view.m_client = { 0, 0, right, bottom };
			view.m_regions = bar.m_regions;
			view.m_region_count = std::size(bar.m_regions);
			view.m_scale = scale;
			view.m_border = 8;
			const long cell = std::lround(44.f * scale);
			FGUI_CHECK(hit_test(view, { 0, 0 }) == HTTOPLEFT && hit_test(view, { right - 3 * cell - 1, 16 }) == HTCAPTION);
			FGUI_CHECK(hit_test(view, { right - 3 * cell, 0 }) == HTCLIENT && hit_test(view, { right - 1, 0 }) == HTCLIENT);
			FGUI_CHECK(hit_test(view, { right - 2 * cell, 0 }) == HTMAXBUTTON && hit_test(view, { right - cell - 1, 16 }) == HTMAXBUTTON);
			FGUI_CHECK(hit_test(view, { right - cell, 16 }) == HTCLIENT);
			fixture.click({ (right - 2 * cell) / scale, 0.f });
			fixture.frame(draw);
			FGUI_CHECK(bar.m_action == title_action::maximize);
		}
	}

	const auto click = [&](size_t index, title_action action) {
		fixture.click(fixture.middle(bar.m_regions[index].m_bounds));
		fixture.frame(draw);
		FGUI_CHECK(bar.m_action == action);
	};
	click(1, title_action::minimize);
	click(2, title_action::maximize);
	state.m_mode = window_mode::maximized;
	click(2, title_action::restore);
	click(3, title_action::close);
	state.m_close_requested = true;
	fixture.frame(draw);
	FGUI_CHECK(note.m_warning);
	state.m_close_requested = false;
	fixture.click(fixture.middle(ui_part::button));
	fixture.frame(draw);
	FGUI_CHECK(!note.m_warning && note.m_saved == note.m_text);
	fixture.click(fixture.middle(ui_part::field));
	fixture.frame(draw);
	fixture.m_input.add_text(L"!");
	state.m_close_requested = true;
	fixture.frame(draw);
	FGUI_CHECK(note.m_warning && note.m_saved != note.m_text);
}

// to try by hand, until it is closed. it asks first, so save the note
FGUI_TEST(window_show_title_bar) { FGUI_CHECK(borderless_app() == 0); }
