// five programs with the window and pacing api. they compile and link as c++17 programs would. only the second one is started, by
// name and on demand
#include "test.h"
#include <flashgui_dx11.h>
#include <flashgui/ui.h>

#include <chrono>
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

struct s_title_button {
	fgui::s_rectf m_bounds;
	bool m_clicked = false;
};

static s_title_button title_button(fgui::c_ui_context& ui, const char* key, const char* sign) {
	const auto item = ui.item(key, fgui::ui_role::button, { 46.f, 32.f });
	const bool clicked = ui.button_behavior(item).m_activated;

	fgui::s_ui_paint face;
	face.m_part = fgui::ui_part::item;
	face.m_value = static_cast<float>(fgui::ui_item_look::tab);
	face.m_bounds = face.m_inner = item.m_bounds;
	face.m_hover = item.m_hover;
	face.m_press = item.m_press;
	ui.paint(face);

	fgui::s_ui_label_desc centered;
	centered.m_align = fgui::ui_align::center;
	ui.draw_text(item.m_bounds, sign, centered);
	return { item.m_bounds, clicked };
}

static void draw_title_bar(fgui::c_ui_context& ui) {
	auto& window = *fgui::window;
	auto row = ui.row("title", { fgui::s_ui_track::flex(), fgui::s_ui_track::fixed(46.f), fgui::s_ui_track::fixed(46.f), fgui::s_ui_track::fixed(46.f) });
	const auto title = ui.item("caption", fgui::ui_role::none, { 0.f, 32.f });
	ui.draw_text(title.m_bounds, "Notes");
	const auto minimize = title_button(ui, "minimize", "_");
	const auto maximize = title_button(ui, "maximize", window.state().m_mode == fgui::window_mode::maximized ? "=" : "+");
	const auto close = title_button(ui, "close", "\xc3\x97");

	// the whole strip drags. the controls lie above it, and there the upper edge does not resize
	const auto strip = fgui::s_rectf::from_edges(0.f, 0.f, ui.renderer().target_size().m_x, title.m_bounds.m_bottom);
	window.set_regions({
		{ strip, fgui::window_part::caption },
		{ minimize.m_bounds, fgui::window_part::client },
		{ maximize.m_bounds, fgui::window_part::maximize_button },
		{ close.m_bounds, fgui::window_part::client }
	}, ui.renderer().dpi_scale());

	if (minimize.m_clicked)
		window.set_mode(fgui::window_mode::minimized);
	if (maximize.m_clicked)
		window.set_mode(window.state().m_mode == fgui::window_mode::maximized ? fgui::window_mode::normal : fgui::window_mode::maximized);
	if (close.m_clicked)
		SendMessageW(window.handle, WM_CLOSE, 0, 0); // like alt + f4, so it asks too
}

static int borderless_app() {
	fgui::s_window_desc desc;
	desc.m_title = "Notes"; // for the taskbar
	desc.m_frame = fgui::window_frame::custom;
	desc.m_size = { 960.f, 640.f };
	desc.m_min_size = { 330.f, 240.f }; // small enough for every snap layout
	desc.m_dpi = fgui::window_dpi::per_monitor; // this program has no manifest
	desc.m_ask_before_close = true;
	if (!fgui::initialize(desc))
		return 1;

	fgui::c_ui_context ui;
	std::string note = "unsaved";
	bool saved = false;
	auto last = steady_clock::now();
	while (handle_messages() && go_on()) {
		const auto now = steady_clock::now();
		fgui::render->begin_frame();
		ui.begin_frame(*fgui::render, std::chrono::duration<float>(now - last).count());
		last = now;

		if (fgui::window->state().m_close_requested) {
			if (saved)
				fgui::window->close();
			else
				ui.notify(fgui::ui_level::warning, "Save the note first");
		}
		{
			const auto to_the_edge = ui.override_metric(&fgui::s_ui_metrics::m_panel_padding, 0.f);
			fgui::s_ui_window_desc root;
			root.m_fill_target = true;
			root.m_title_bar = root.m_movable = root.m_resizable = false;
			if (auto page = ui.window("root", {}, root)) {
				draw_title_bar(ui);
				saved &= !ui.text_field("note", "Note", note).m_changed;
				saved |= ui.button("save", "Save").m_activated;
			}
		}
		ui.end_frame();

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

FGUI_TEST(window_usage) {
	// keeps the references through dead code elimination
	static int (*const volatile programs[])() = { [] { return tool_window(nullptr); }, borderless_app, overlay, limited, two_windows };
	for (const auto program : programs)
		FGUI_CHECK(program != nullptr);
}

// to try by hand, until it is closed. it asks first, so save the note
FGUI_TEST(window_show_title_bar) { FGUI_CHECK(borderless_app() == 0); }
