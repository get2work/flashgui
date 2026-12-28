// every code block of docs/ui.md. only compiled, by tests/header_checks.py, which also fails if the text differs from a marked part
#include <flashgui.h>
#include <flashgui_dx11.h>
#include <flashgui/ui.h>

#include <chrono>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

//@settings
struct s_settings {
	bool m_animate = true;
	bool m_window_open = true;
	float m_volume = 75.f;
	int m_quality = 1;
	std::string m_name = "Ada";
	fgui::s_rectf m_window = fgui::s_rectf::from_extent({ 40.f, 40.f }, { 420.f, 300.f });
};

void save(const s_settings& settings); // yours

static void draw_settings(fgui::c_ui_context& ui, s_settings& settings) {
	fgui::s_ui_window_desc desc;
	desc.m_placement = &settings.m_window;
	desc.m_open = &settings.m_window_open;
	if (auto window = ui.window("settings", "Settings", desc)) {
		if (auto group = ui.group("general", "General")) {
			bool edited = false;
			edited |= ui.text_field("name", "Name", settings.m_name).m_committed;
			edited |= ui.checkbox("animate", "Animate", settings.m_animate).m_committed;
			edited |= ui.slider("volume", "Volume", settings.m_volume, { 0.f, 100.f, 1.f, " %" }).m_committed;
			edited |= ui.combo("quality", "Quality", settings.m_quality, { "Draft", "Normal", "Best" }).m_committed;
			if (edited)
				save(settings);
		}
	}
}
//@end

//@standalone
static LPCWSTR cursor_id(fgui::ui_cursor cursor) {
	switch (cursor) {
	case fgui::ui_cursor::hand: return IDC_HAND;
	case fgui::ui_cursor::text: return IDC_IBEAM;
	case fgui::ui_cursor::resize: return IDC_SIZENWSE;
	default: return IDC_ARROW;
	}
}

static void run(s_settings& settings) {
	fgui::c_ui_context ui; // one per window, kept across frames
	auto last = std::chrono::steady_clock::now();

	for (;;) {
		MSG msg{};
		while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
			if (msg.message == WM_QUIT)
				return;
			TranslateMessage(&msg);
			DispatchMessageW(&msg); // the library's window feeds fgui::input itself
		}
		if (!fgui::is_window_alive() || fgui::is_device_lost())
			return;

		const auto now = std::chrono::steady_clock::now();
		fgui::render->begin_frame();
		ui.begin_frame(*fgui::render, std::chrono::duration<float>(now - last).count());
		last = now;
		draw_settings(ui, settings);
		ui.end_frame();

		const auto& output = ui.output(); // valid until the next ui.begin_frame
		if (output.m_lost_id)
			save(settings); // an edit ended without m_committed
		fgui::window->set_cursor(cursor_id(output.m_cursor));

		// end_frame then waits until the picture changes or a message comes
		fgui::render->redraw_after(output.m_redraw_after);
		fgui::render->end_frame();

		// after a long wait for the gpu, standalone dx12 draws again only through this call
		if (!fgui::try_recover() && fgui::get_context_status().m_state == fgui::context_state::terminal)
			return;
	}
}

int main() {
	// before the first window, or windows stretches the picture on a scaled monitor
	SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
	if (!fgui::initialize())
		return 1;
	fgui::render->use_window_dpi();

	int result = 0;
	try {
		s_settings settings;
		run(settings);
	} catch (...) {
		fgui::render->abandon_frame();
		result = 1;
	}

	if (fgui::is_device_lost())
		Sleep(1000); // software adapter: queued work may still run
	fgui::render->wait_for_gpu();
	fgui::render.reset();
	fgui::window.reset();
	return result;
}
//@end

//@hosted
struct s_overlay {
	fgui::c_context m_context;
	fgui::c_ui_context m_ui;
	std::unique_ptr<fgui::c_win32_input> m_input;
	std::chrono::steady_clock::time_point m_last = std::chrono::steady_clock::now();
	s_settings m_settings;
};

bool start_overlay(s_overlay& overlay, ID3D11Device* device, ID3D11DeviceContext* immediate, HWND window) {
	fgui::s_hosted_dx11_config config;
	config.m_device = device;
	config.m_context = immediate;
	if (!fgui::initialize_hosted(overlay.m_context, config))
		return false;

	// no window is bound in hosted mode, so the scale is yours to set
	overlay.m_context.get_renderer()->set_dpi_scale(static_cast<float>(GetDpiForWindow(window)) / 96.f);
	overlay.m_input = std::make_unique<fgui::c_win32_input>(window, overlay.m_context.get_input());
	return overlay.m_input->capture_input(true);
}

// after your scene, before your Present. false: no ui in this frame
bool draw_overlay(s_overlay& overlay, ID3D11RenderTargetView* target, UINT width, UINT height) {
	fgui::s_hosted_dx11_frame frame;
	frame.m_target = target;
	frame.m_width = width;
	frame.m_height = height;
	if (!fgui::begin_frame_hosted(overlay.m_context, frame))
		return false; // skipped or failed: no frame is open, so do not run the ui

	fgui::c_renderer& renderer = *overlay.m_context.get_renderer();
	try {
		const auto now = std::chrono::steady_clock::now();
		overlay.m_ui.begin_frame(renderer, std::chrono::duration<float>(now - overlay.m_last).count());
		overlay.m_last = now;
		draw_settings(overlay.m_ui, overlay.m_settings);
		overlay.m_ui.end_frame();
	} catch (...) {
		renderer.abandon_frame();
		return false;
	}

	const auto& output = overlay.m_ui.output();
	if (output.m_lost_id)
		save(overlay.m_settings);
	// keeps the ui's input away from the host's window procedure
	overlay.m_input->block_input(output.m_wants_mouse, output.m_wants_keyboard);
	return static_cast<bool>(fgui::end_frame_hosted(overlay.m_context));
}

bool stop_overlay(s_overlay& overlay) {
	if (overlay.m_input && !overlay.m_input->capture_input(false))
		return false; // the window can still call into this code: keep it loaded
	overlay.m_input.reset();
	return static_cast<bool>(fgui::shutdown_hosted(overlay.m_context));
}
//@end

struct s_layer {
	int m_id = 0; // stays when the list is sorted
	std::string m_name;
	bool m_visible = true;
};

void draw_keys(fgui::c_ui_context& ui, std::vector<s_layer>& layers, int& clicks) {
	//@keys
	for (auto& layer : layers) {
		auto id = ui.push_id(layer.m_id); // until the end of this turn
		ui.checkbox("visible", layer.m_name, layer.m_visible);
		if (ui.button("solo", "Show only this one").m_activated)
			for (auto& other : layers)
				other.m_visible = &other == &layer;
	}

	char text[32];
	std::snprintf(text, sizeof(text), "Clicked %d times", clicks);
	clicks += ui.button("count", text).m_activated; // the text changes, the key does not
	//@end
}

void apply_volume(float volume);

void draw_results(fgui::c_ui_context& ui, s_settings& settings, std::vector<std::string>& files, int& chosen) {
	//@results
	const auto volume = ui.slider("volume", "Volume", settings.m_volume, { 0.f, 100.f, 1.f, " %" });
	if (volume.m_changed)
		apply_volume(settings.m_volume); // every step of a drag, and when Escape puts it back
	if (volume.m_committed)
		save(settings); // once per edit

	if (ui.list_box("files", chosen, files).m_context)
		ui.open_popup("file menu");
	if (auto menu = ui.popup("file menu"))
		ui.menu_item("open", "Open");
	//@end
}

void draw_display(fgui::c_ui_context& ui, float fraction) {
	//@display
	fgui::s_ui_label_desc note;
	note.m_color = fgui::ui_color::text_muted;
	note.m_wrap = true;

	ui.section("Export");
	ui.label("Files are written next to the project.", note);
	ui.progress(fraction, "Copying");
	ui.badge("Ready", fgui::ui_color::status_success);
	ui.space(8.f);
	//@end
}

void draw_plots(fgui::c_ui_context& ui) {
	//@plots
	const float readings[]{ -2.f, 5.f, 1.f, -4.f };
	ui.plot("trend", readings, std::size(readings));
	fgui::s_ui_plot_desc bars;
	bars.m_kind = fgui::ui_plot_kind::bars;
	bars.m_range = fgui::s_ui_plot_range{ -8.f, 8.f };
	const auto sample = ui.plot("changes", readings, std::size(readings), bars);
	if (sample.m_hovered) {
		char text[48];
		std::snprintf(text, sizeof(text), "Reading %zu: %g", sample.m_index + 1, sample.m_value);
		ui.tooltip(text);
	}
	//@end
}

struct s_options {
	bool m_grid = true, m_live = false;
	fgui::ui_check m_all = fgui::ui_check::mixed;
	int m_quality = 1;
};

void draw_buttons(fgui::c_ui_context& ui, s_options& options) {
	//@buttons
	fgui::s_ui_button_desc primary;
	primary.m_primary = true;
	if (ui.button("apply", "Apply", primary).m_activated)
		options.m_live = false;

	ui.checkbox("grid", "Show the grid", options.m_grid);
	ui.checkbox("all", "All channels", options.m_all); // off, on or mixed
	ui.toggle("live", "Live preview", options.m_live);
	ui.radio("quality", options.m_quality, { "Draft", "Normal", "Best" });
	//@end
}

struct s_choices {
	int m_tab = 0, m_page = 0, m_unit = 0, m_font = -1;
	std::vector<std::string> m_fonts{ "Segoe UI", "Verdana" };
	bool m_open = true;
	fgui::ui_check m_check = fgui::ui_check::on;
};

void draw_choices(fgui::c_ui_context& ui, s_choices& choices, fgui::image_handle gear) {
	//@choices
	ui.tabs("tabs", choices.m_tab, { "General", "Display" });

	fgui::s_ui_nav_item pages[2];
	pages[0].m_label = "Profiles";
	pages[0].m_icon = gear; // a white image, the ui tints it
	pages[1].m_label = "About";
	ui.nav_list("pages", choices.m_page, pages, 2);

	ui.combo("unit", "Unit", choices.m_unit, { "Millimeters", "Inches", "Points" });
	ui.list_box("font", choices.m_font, choices.m_fonts, 5); // -1: nothing chosen

	fgui::s_ui_tree_desc folder;
	folder.m_open = &choices.m_open;
	ui.tree_row("shapes", "Shapes", folder);
	if (choices.m_open) {
		fgui::s_ui_tree_desc file;
		file.m_depth = 1;
		file.m_check = &choices.m_check;
		ui.tree_row("paths", "Paths", file);
	}
	//@end
}

//@table
struct s_pages {
	uint64_t m_selected = 1;
	fgui::s_ui_table_sort m_sort{ 0, false };
	char m_text[32]{};
};

void draw_pages(fgui::c_ui_context& ui, s_pages& pages) {
	using namespace fgui;
	const s_ui_table_column columns[]{ { "Page", 0.f, ui_align::start, true }, { "Side", 88.f } };
	s_ui_table_source source{ 1000000, &pages };
	source.m_key = [](void* data, int row) {
		return static_cast<uint64_t>(static_cast<s_pages*>(data)->m_sort.m_descending ? 1000000 - row : row + 1);
	};
	source.m_find = [](void* data, uint64_t key) {
		if (!key || key > 1000000)
			return -1;
		const int page = static_cast<int>(key);
		return static_cast<s_pages*>(data)->m_sort.m_descending ? 1000000 - page : page - 1;
	};
	source.m_cell = [](void* data, int row, int column) -> std::string_view {
		auto& book = *static_cast<s_pages*>(data);
		const int page = book.m_sort.m_descending ? 1000000 - row : row + 1;
		if (column)
			return page % 2 ? "Front" : "Back";
		std::snprintf(book.m_text, sizeof(book.m_text), "Page %d", page);
		return book.m_text;
	};
	const auto result = ui.table("pages", pages.m_selected, source, { columns, 2, 5, pages.m_sort });
	if (result.m_request.m_column == 0)
		pages.m_sort = result.m_request; // the new order starts in the next frame
}
//@end

struct s_values {
	float m_gain = 0.f, m_near = 5.f, m_far = 40.f;
	int m_columns = 12, m_copies = 1, m_first_page = 1, m_last_page = 12;
};

void draw_sliders(fgui::c_ui_context& ui, s_values& values) {
	//@sliders
	// range: minimum, maximum, step, unit, decimals
	ui.slider("gain", "Gain", values.m_gain, { -12.f, 12.f, 0.5f, " dB" });
	ui.slider("columns", "Columns", values.m_columns, { 1, 24 });
	ui.range_slider("depth", "Depth", values.m_near, values.m_far, { 0.f, 100.f, 1.f, " m" });
	ui.range_slider("pages", "Pages", values.m_first_page, values.m_last_page, { 1, 50 }); // two ints
	ui.stepper("copies", "Copies", values.m_copies, { 1, 99 }); // minus, value, plus
	//@end
}

void create(const std::string& name);

struct s_fields {
	std::string m_name, m_mail, m_search, m_password, m_new;
};

void draw_fields(fgui::c_ui_context& ui, s_fields& fields) {
	//@fields
	ui.text_field("name", "Name", fields.m_name);

	fgui::s_ui_text_field_desc mail;
	mail.m_hint = "name@example.org";
	if (!fields.m_mail.empty() && fields.m_mail.find('@') == std::string::npos)
		mail.m_error = "An address has an @.";
	ui.text_field("mail", "Mail", fields.m_mail, mail);

	fgui::s_ui_text_field_desc search;
	search.m_hint = "Search";
	search.m_live = true; // writes with every key
	ui.text_field("search", {}, fields.m_search, search); // no label: the whole width

	fgui::s_ui_text_field_desc password;
	password.m_password = true;
	ui.text_field("password", "Password", fields.m_password, password);

	fgui::s_ui_text_field_desc short_name;
	short_name.m_max_bytes = 24;
	if (ui.text_field("new", "New profile", fields.m_new, short_name).m_activated) // Enter
		create(fields.m_new);
	//@end
}

struct s_colors {
	fgui::s_color m_tint = fgui::s_color::from_rgba8(224, 138, 60);
	fgui::s_ui_shortcut m_save{ 'S', fgui::modifier_ctrl };
};

void draw_colors(fgui::c_ui_context& ui, s_colors& colors) {
	//@colors
	ui.color_field("tint", "Tint", colors.m_tint);           // with alpha
	ui.color_field("plain", "No alpha", colors.m_tint, false);
	ui.keybind("save", "Save with", colors.m_save);
	ui.label(fgui::shortcut_text(colors.m_save)); // "Ctrl + S"
	//@end
}

void draw_shortcut_use(fgui::c_ui_context& ui, const s_colors& colors, const s_settings& settings) {
	//@pressed
	if (ui.shortcut_pressed(colors.m_save)) // once per press, with exactly these modifiers
		save(settings);
	//@end
}

void draw_or_hide(fgui::c_ui_context& ui, fgui::c_renderer& renderer, float seconds, fgui::s_ui_shortcut menu_key, bool& shown, s_settings& settings) {
	//@menu_key
	ui.begin_frame(renderer, seconds); // also while the ui is hidden: only such a frame sees a press
	if (shown)
		draw_settings(ui, settings);
	if (ui.shortcut_pressed(menu_key))
		shown = !shown;
	ui.end_frame();
	//@end
}

struct s_page {
	bool m_guides = true;
	int m_distance = 16;
	float m_width = 40.f, m_margin = 12.f;
	std::vector<s_layer> m_layers;
};

void draw_layout(fgui::c_ui_context& ui, s_page& page) {
	//@layout
	auto columns = ui.columns(2); // one, if the window is too narrow for two

	if (auto group = ui.group("document", "Document")) {
		// three cells: fixed, the rest, as wide as its content. further controls start the next line
		if (auto row = ui.row("tools", { fgui::s_ui_track::fixed(72.f), fgui::s_ui_track::flex(), fgui::s_ui_track::content() })) {
			ui.button("new", "New");
			ui.button("open", "Open an existing one");
			ui.button("help", "?");
		}

		// label at the left, check box at the right, your cells in between
		if (auto row = ui.check_row("guides", "Guides every", page.m_guides, { fgui::s_ui_track::fixed(120.f) })) {
			auto off = ui.disabled(!page.m_guides, "Turn on the guides first");
			ui.stepper("distance", {}, page.m_distance, { 4, 64, 4, " px" });
		}
	}

	fgui::s_ui_group_desc second;
	second.m_column = 1;
	if (auto group = ui.group("layers", "Layers", second)) {
		if (auto area = ui.scroll_area("list", 188.f))
			for (auto& layer : page.m_layers)
				ui.checkbox(layer.m_id, layer.m_name, layer.m_visible);
	}
	//@end
}

//@popups
void draw_files(fgui::c_ui_context& ui, std::vector<std::string>& files, int& chosen) {
	auto group = ui.group("files", "Files");
	if (!group)
		return;

	// the right button has chosen the row already
	if (ui.list_box("list", chosen, files).m_context)
		ui.open_popup("menu");

	bool ask = false;
	fgui::s_ui_popup_desc at_pointer;
	at_pointer.m_at_pointer = true;
	if (auto menu = ui.popup("menu", at_pointer))
		ask = ui.menu_item("delete", "Delete..").m_activated;
	if (ask) // outside of the menu, which is about to close
		ui.open_popup("confirm");

	fgui::s_ui_popup_desc modal;
	modal.m_modal = true;
	modal.m_width = 340.f;
	if (auto dialog = ui.popup("confirm", modal)) {
		ui.label("Delete the file?");
		if (auto row = ui.row("answers", { fgui::s_ui_track::flex(), fgui::s_ui_track::content(80.f), fgui::s_ui_track::content(80.f) })) {
			ui.space(0.f); // an empty cell
			if (ui.button("cancel", "Cancel").m_activated)
				ui.close_popup();
			fgui::s_ui_button_desc primary;
			primary.m_primary = true;
			if (ui.button("delete", "Delete", primary).m_activated) {
				if (chosen >= 0 && chosen < static_cast<int>(files.size()))
					files.erase(files.begin() + chosen);
				ui.close_popup();
			}
		}
	}
}
//@end

void draw_notices(fgui::c_ui_context& ui, s_settings& settings, bool online) {
	//@notices
	if (ui.button("save", "Save").m_activated) {
		save(settings);
		ui.notify(fgui::ui_level::success, "The settings are saved.");
	}
	ui.tooltip("Writes the file"); // belongs to the control before it

	auto off = ui.disabled(!online, "You are not online"); // the reason is the tooltip
	ui.button("upload", "Upload");
	//@end
}

//@painter
static void paint_round_buttons(fgui::c_ui_context& ui, const fgui::s_ui_paint& paint, void*) {
	if (paint.m_part != fgui::ui_part::button) {
		ui.paint_default(paint);
		return;
	}

	fgui::s_rounded_quad_desc face;
	face.m_bounds = paint.m_bounds;
	face.m_radii = static_cast<float>(paint.m_bounds.height()) * 0.5f;
	face.m_color = ui.color(paint.m_press > 0.f ? fgui::ui_color::surface_control_down :
		paint.m_selected ? fgui::ui_color::accent :
		paint.m_hover > 0.f ? fgui::ui_color::surface_control_hot_top : fgui::ui_color::surface_control_top);
	ui.renderer().draw_rounded_quad_desc(face);
}

void apply_theme(fgui::c_ui_context& ui) {
	auto palette = fgui::make_palette(fgui::ui_preset::mint);
	palette.m_accent = fgui::s_color::from_rgba8(200, 90, 60);

	fgui::s_ui_style style;
	style.m_theme = fgui::make_theme(palette);
	style.m_metrics = fgui::make_metrics(fgui::ui_density::compact);
	style.m_motion.m_enabled = false;
	style.m_family = L"Verdana";
	style.m_painter = paint_round_buttons;
	ui.set_style(style); // applies at the next ui.begin_frame
}
//@end

void draw_overrides(fgui::c_ui_context& ui) {
	//@overrides
	auto color = ui.override_color(fgui::ui_color::accent, fgui::s_color::from_rgba8(200, 60, 60));
	auto height = ui.override_metric(&fgui::s_ui_metrics::m_control, 32.f);
	ui.button("danger", "Reset everything"); // both end with this block
	//@end
}

void set_scale(bool follow_monitor) {
	//@scale
	if (follow_monitor)
		fgui::render->use_window_dpi();
	else
		fgui::render->set_dpi_scale(1.25f); // 0.25 to 8, from the next frame
	//@end
}

void draw_own_control(fgui::c_ui_context& ui, bool& record) {
	//@own
	const fgui::s_ui_item item = ui.item("record", fgui::ui_role::button, { 120.f, 32.f });
	if (ui.button_behavior(item).m_activated) // click, Space or Enter
		record = !record;
	if (!item.m_visible)
		return;

	fgui::s_rounded_quad_desc face;
	face.m_bounds = item.m_bounds;
	face.m_radii = 16.f;
	face.m_color = ui.color(record ? fgui::ui_color::status_error : fgui::ui_color::surface_inset);
	ui.renderer().draw_rounded_quad_desc(face);

	fgui::s_ui_label_desc text;
	text.m_align = fgui::ui_align::center;
	ui.draw_text(item.m_bounds, record ? "Recording" : "Record", text);

	if (item.m_show_focus) {
		fgui::s_ui_paint ring;
		ring.m_part = fgui::ui_part::focus;
		ring.m_bounds = item.m_bounds;
		ui.paint(ring);
	}
	//@end
}

void report_problems(fgui::c_ui_context& ui) {
	//@problems
	// after ui.end_frame
	for (size_t i = 0; i < ui.stats().m_problem_count && i < 8; ++i) {
		const fgui::s_ui_problem problem = ui.problem(i);
		std::printf("ui problem %d at '%s'\n", static_cast<int>(problem.m_problem), problem.m_key);
	}
	//@end
}

//@batch
struct s_message_log {
	fgui::c_draw_batch m_batch; // keeps the laid out text
	int m_lines = 0;
};

void add_message(s_message_log& messages, const std::string& text, const fgui::s_color& color) {
	messages.m_batch.add_text(text, { L"Segoe UI", 13.f, { 0.f, 20.f * static_cast<float>(messages.m_lines++) }, color });
}

void draw_messages(fgui::c_ui_context& ui, s_message_log& messages) {
	if (auto area = ui.scroll_area("messages", 200.f)) {
		// room in the layout for all lines, the area does the scrolling and clipping
		const auto item = ui.item("lines", fgui::ui_role::none, { 0.f, 20.f * static_cast<float>(messages.m_lines) });
		ui.renderer().draw_batch(messages.m_batch, { item.m_bounds.m_left, item.m_bounds.m_top });
	}
}
//@end

//@icons
// icons of 16 x 16 pixels side by side in one image, one transparent pixel between them
bool icon_button(fgui::c_ui_context& ui, fgui::image_handle sheet, int index) {
	const fgui::s_ui_item item = ui.item(index, fgui::ui_role::button, { 24.f, 24.f });
	const bool clicked = ui.button_behavior(item).m_activated;

	fgui::s_image_desc icon;
	icon.m_image = sheet;
	icon.m_bounds = fgui::s_rectf::from_extent({ item.m_bounds.m_left + 4.f, item.m_bounds.m_top + 4.f }, { 16.f, 16.f });
	icon.m_source = fgui::s_rectf::from_extent({ 17.f * static_cast<float>(index), 0.f }, { 16.f, 16.f });
	icon.m_tint = ui.color(item.m_hovered ? fgui::ui_color::text_primary : fgui::ui_color::text_secondary);
	icon.m_snap = fgui::pixel_snap::nearest;
	ui.renderer().draw_image_desc(icon);

	if (item.m_show_focus) {
		fgui::s_ui_paint ring;
		ring.m_part = fgui::ui_part::focus;
		ring.m_bounds = item.m_bounds;
		ui.paint(ring);
	}
	return clicked;
}
//@end
