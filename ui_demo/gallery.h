#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <flashgui/input.h>
#include <flashgui/path.h>
#include <flashgui/preview.h>
#include <flashgui/ui.h>

// all that the gallery shows, page by page. the ui keeps no values, they stay with the program

struct s_profile {
	int m_id = 0; // stays when the list changes
	std::string m_name;
	int m_display = 0;
	float m_brightness = 70.f, m_contrast = 50.f;
	int m_fade = 2;
	bool m_tinted = false;
	fgui::s_color m_tint = fgui::s_color::from_rgba8(224, 138, 60);
	fgui::s_ui_shortcut m_shortcut;

	operator std::string_view() const { return m_name; } // so a list of profiles is a list of names
};

enum class profile_action { none, add, rename, duplicate, remove };

struct s_example_page {
	std::vector<s_profile> m_profiles, m_saved;
	int m_chosen = 0;
	int m_next_id = 1;
	bool m_edited = false;
	profile_action m_naming = profile_action::none; // what the name in the dialog is for
	std::string m_name;
	fgui::s_ui_shortcut m_save_key{ 'S', fgui::modifier_ctrl };
};

struct s_basics_page {
	float m_progress = 0.4f;
	int m_clicks = 0;
	bool m_grid = true, m_snap = false;
	bool m_red = true, m_green = true, m_blue = false;
	bool m_live = true, m_sound = false;
	int m_quality = 1;
	bool m_locked = true;
	int m_locked_mode = 0;
	float m_locked_rate = 30.f;
};

struct s_values_page {
	float m_opacity = 75.f, m_gain = -1.5f, m_free = 0.5f;
	int m_columns = 12;
	float m_near = 5.f, m_far = 40.f;
	int m_first_page = 1, m_last_page = 12;
	int m_row_height = 28;
	float m_delay = 0.75f;
	float m_level = 0.6f;
	float m_heat = 40.f;
};

struct s_text_sample {
	const fgui::c_renderer* m_renderer = nullptr; // cache key only
	float m_scale = 0.f;
	fgui::image_handle m_image;
	fgui::s_pointf m_offset, m_size;
};

struct s_text_page {
	std::string m_name = "Ada";
	std::string m_mail;
	std::string m_code, m_password;
	std::string m_serial = "FG-2026-0417";
	std::string m_search;
	bool m_searched = false;
	std::vector<std::string_view> m_found;
	std::string_view m_city;
	s_text_sample m_sample;
};

struct s_folder {
	const char* m_name;
	bool m_open;
	std::array<const char*, 3> m_files;
	std::array<fgui::ui_check, 3> m_checks;
};

struct s_choices_page {
	int m_mode = 0, m_month = 4;
	int m_font = 2;
	int m_tab = 0;
	bool m_wrap = true, m_smooth = true;
	int m_indent = 4;
	std::array<s_folder, 3> m_folders{ {
		{ "Shapes", true, { "Rectangles", "Ellipses", "Paths" }, { fgui::ui_check::on, fgui::ui_check::on, fgui::ui_check::off } },
		{ "Text", false, { "Labels", "Headings", "Notes" }, { fgui::ui_check::on, fgui::ui_check::on, fgui::ui_check::on } },
		{ "Images", false, { "Photos", "Icons", "Patterns" }, { fgui::ui_check::off, fgui::ui_check::off, fgui::ui_check::off } },
	} };
	bool m_recent_open = true;
	uint64_t m_sheet = 2;
	fgui::s_ui_table_sort m_sort{ 0, false };
};

struct s_popups_page {
	bool m_grid = true, m_rulers = false;
	std::array<bool, 4> m_layers{ true, true, false, true };
	int m_layer = 0; // the one that was clicked
	bool m_photos = true, m_drawings = true;
	int m_order = 0;
	int m_least = 3;
};

struct s_color_page {
	fgui::s_color m_marker = fgui::s_color::from_rgba8(62, 142, 208, 190);
	fgui::s_color m_paper = fgui::s_color::from_rgba8(224, 138, 60);
	bool m_shadow = true;
	fgui::s_color m_shadow_color = fgui::s_color::from_rgba8(20, 24, 32, 128);
	float m_mixture = 70.f;
	fgui::s_ui_shortcut m_search{ 'K', fgui::modifier_ctrl };
	fgui::s_ui_shortcut m_menu{ 'M', fgui::modifier_ctrl | fgui::modifier_shift };
	fgui::s_ui_shortcut m_strict{ 'P', fgui::modifier_ctrl };
	fgui::s_ui_shortcut m_refused;
};

struct s_layout_page {
	bool m_guides = true;
	int m_guide_distance = 16;
	float m_space = 16.f;
	std::array<bool, 12> m_tags{};
	std::vector<int> m_layers; // ids
	std::vector<bool> m_visible; // by id
	bool m_window_open = false;
	fgui::s_rectf m_window; // empty until it is opened
	std::string m_title = "Untitled";
	int m_unit = 0;
	float m_width = 40.f;
	int m_copies = 1;
	float m_margin = 12.f;
};

struct s_notices_page {
	std::string m_text = "The export is done.";
	std::string m_heading;
	int m_level = 1;
	float m_seconds = 3.5f;
	bool m_online = false;
};

struct s_settings_page {
	int m_scale = 0; // 0: that of the monitor
	bool m_compact = false;
	int m_theme = 0;
	std::array<fgui::s_ui_palette, 9> m_palettes;
	bool m_low_contrast = false;
	int m_family = 0, m_look = 0;
	int m_text_offset = 0, m_extra_gap = 0;
	int m_radius = 4, m_border = 1;
	bool m_motion = true;
	int m_duration = 100;
	bool m_sleep = true; // draw only when something changes
	int m_limit = 3;     // of the frame rate, see frame_limit

	s_settings_page();
};

struct s_view_settings {
	int m_yaw = -12, m_pitch = 12, m_zoom = 125;
	int m_pan_x = 0, m_pan_y = 0;
};

struct s_print_settings {
	int m_gradient = 0;
	fgui::s_color m_dusk = fgui::s_color::from_rgba8(240, 115, 111);
	bool m_shadow = true;
	int m_radius = 16;
};

struct s_graphics_image {
	const fgui::c_renderer* m_renderer = nullptr; // cache key only
	float m_scale = 0.f;
	fgui::image_handle m_image;
};

struct s_graphics_page {
	s_view_settings m_view, m_rendered_view, m_start;
	fgui::s_pointf m_anchor;
	bool m_dragging = false, m_panning = false, m_view_called = false;
	fgui::s_preview_mesh m_knot;
	fgui::c_model_preview m_preview;
	s_graphics_image m_model;
	fgui::s_pointf m_extent;
	int m_face = -1;

	s_print_settings m_print, m_rendered_print;
	int m_tilt = -9;
	s_graphics_image m_poster;
	fgui::s_rectf m_paper;
	fgui::s_path_mesh m_peaks, m_snow, m_shore, m_pines;

	void cancel_drag() {
		if (m_dragging) {
			m_view = m_start;
			m_dragging = false;
		}
	}
};

/*
* @return Frames per second, 0 for no limit.
*/
float frame_limit(const s_settings_page& page);

// what the program knows about the frames before
struct s_frame_info {
	const char* m_backend = "";
	uint64_t m_count = 0;  // frames drawn so far
	float m_work_ms = 0.f; // of the processor, without waiting for the card or the display
	float m_ui_ms = 0.f;   // the part of it for the ui
};

// the last result, for the line at the bottom
struct s_status {
	std::string m_control;
	std::array<int, 5> m_counts{}; // since another control was used
	std::string m_text = "Nothing yet. This line shows what the last control reported.";
};

struct s_gallery {
	int m_page = 0;
	s_example_page m_example;
	s_basics_page m_basics;
	s_values_page m_values;
	s_text_page m_text;
	s_choices_page m_choices;
	s_popups_page m_popups;
	s_color_page m_color;
	s_layout_page m_layout;
	s_notices_page m_notices;
	s_settings_page m_settings;
	s_graphics_page m_graphics;
	bool (*m_copy_style)(std::string_view source) = nullptr;
	s_status m_status;
	s_frame_info m_frame;
	uint32_t m_problems = 0; // that the ui found in the last frame
};

// of the line at the bottom. notifications stay above it
constexpr float status_height = 32.f;

// the look that the settings page asks for
fgui::s_ui_style make_style(const s_settings_page& page);

/*
* @param ui - between its begin_frame and end_frame.
*/
void draw_gallery(fgui::c_ui_context& ui, s_gallery& gallery);

/*
* @brief Shows in the status line what a control reported.
* @return the same result.
*/
fgui::s_ui_result note(s_gallery& gallery, const char* control, const fgui::s_ui_result& result);

// one file each
void draw_example(fgui::c_ui_context& ui, s_gallery& gallery);
void draw_basics(fgui::c_ui_context& ui, s_gallery& gallery);
void draw_values(fgui::c_ui_context& ui, s_gallery& gallery);
void draw_text(fgui::c_ui_context& ui, s_gallery& gallery);
void draw_choices(fgui::c_ui_context& ui, s_gallery& gallery);
void draw_popups(fgui::c_ui_context& ui, s_gallery& gallery);
void draw_colors(fgui::c_ui_context& ui, s_gallery& gallery);
void draw_layout(fgui::c_ui_context& ui, s_gallery& gallery);
void draw_narrow_window(fgui::c_ui_context& ui, s_gallery& gallery); // of the layout page, beside the window of the gallery
void draw_notices(fgui::c_ui_context& ui, s_gallery& gallery);
void draw_settings(fgui::c_ui_context& ui, s_gallery& gallery);
void draw_graphics(fgui::c_ui_context& ui, s_gallery& gallery);
