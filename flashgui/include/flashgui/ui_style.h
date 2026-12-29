#pragma once
#include <cstddef>
#include <cstdint>

#include "drawing.h"

// appearance of the optional ui: colour roles, sizes, motion and replaceable painters. no behaviour in here
namespace fgui {
	class c_ui_context;

	enum class ui_color : uint8_t {
		surface_window,
		surface_chrome, // title bar, tab bar, navigation
		surface_panel,  // group body
		surface_header_top,
		surface_header_bottom,
		surface_inset,  // fields, lists, empty check boxes
		surface_popup,
		surface_hover,
		surface_control_top,
		surface_control_bottom,
		surface_control_hot_top,
		surface_control_hot_bottom,
		surface_control_down,
		surface_control_off,
		border_subtle,  // between planes
		border_strong,  // windows and popups, and whatever is under the pointer
		border_control, // fields and lists, as quiet as the planes
		text_primary,
		text_secondary,
		text_muted,
		text_disabled,
		text_on_accent,
		accent,
		accent_deep,    // lower end of a filled track
		accent_capture, // while a shortcut is recorded
		focus_ring,
		selection,
		check_fill,
		nav_selected,
		popup_hover,
		primary_top,
		primary_bottom,
		blade,          // the slider's thumb
		shadow,
		status_success,
		status_warning,
		status_error,
		status_info,
		// later ones stand at the end, so that no number changes. for those that a theme leaves out set_style takes older ones
		surface_header_hot_top,
		surface_header_hot_bottom,
		surface_header_glint, // the middle of its uppermost line
		surface_edit,   // a field while something is typed in it, the empty part of a slider
		border_button,
		border_check,   // empty check boxes and radio buttons, stronger than the others, or nobody finds them
		border_check_hot,
		text_header,    // titles of groups
		count
	};

	struct s_ui_theme {
		s_color m_colors[static_cast<size_t>(ui_color::count)]{};

		// an opacity below zero says that nobody has chosen the role, white can be meant
		s_ui_theme() noexcept {
			for (size_t i = static_cast<size_t>(ui_color::surface_header_hot_top); i < static_cast<size_t>(ui_color::count); ++i)
				m_colors[i].m_a = -1.f;
		}

		s_color& operator[](ui_color role) noexcept { return m_colors[static_cast<size_t>(role)]; }
		const s_color& operator[](ui_color role) const noexcept { return m_colors[static_cast<size_t>(role)]; }
	};

	// the eight colours a preset consists of, make_theme derives every role from them
	struct s_ui_palette {
		s_color m_canvas{}, m_sidebar{}, m_surface{}, m_raised{};
		s_color m_ink{}, m_accent{}, m_accent_ink{}, m_accent_second{};
		bool m_lifted = false; // the first four as given, with lighter headers. otherwise they get darker, and the headers navy
		bool m_light = false;  // dark marks and status colors for light surfaces
	};

	enum class ui_preset : uint8_t { slate, vermilion, basalt, cinder, tundra, nebula, mint, azure, light };
	constexpr ui_preset default_ui_preset = ui_preset::azure;

	s_ui_palette make_palette(ui_preset preset) noexcept;
	s_ui_theme make_theme(const s_ui_palette& palette) noexcept; // titles of groups have 4.5:1 in every state if the ink has it on the canvas

	/*
	* @brief Logical units, 1/96 inch. Only floats, so override_metric can name any of them.
	*/
	struct s_ui_metrics {
		float m_text = 14.f;
		float m_text_small = 12.f;
		float m_text_title = 18.f;
		float m_row = 28.f;             // least height of a row
		float m_row_gap = 4.f;
		float m_control = 24.f;         // button, field, key box
		float m_combo = 24.f;
		float m_item = 28.f;            // list, menu
		float m_control_gap = 8.f;      // between the cells of a row
		float m_control_padding = 8.f;
		float m_panel_padding = 12.f;
		float m_group_gap = 16.f;
		float m_group_header = 30.f;
		float m_title_bar = 40.f;
		float m_tab_bar = 48.f;
		float m_nav_item = 32.f;
		float m_check = 16.f;
		float m_icon = 16.f;
		float m_swatch_width = 26.f;
		float m_swatch_height = 18.f;
		float m_track = 10.f;           // slider, rim included
		float m_blade_width = 6.f;
		float m_blade_height = 16.f;
		float m_progress = 6.f;
		float m_accent_bar_width = 4.f;
		float m_accent_bar_height = 14.f;
		float m_scrollbar = 4.f;        // thickness, up to 32. it lies in the middle of the free space beside the content, and is wider under the pointer
		float m_tree_indent = 18.f;
		float m_radius_mark = 3.f;
		float m_radius_control = 4.f;
		float m_radius_container = 6.f;
		float m_border = 1.f;
		float m_focus = 2.f;
		float m_value_min = 64.f;       // value and key boxes. wide enough for "-100.00", so that tracks line up
		float m_inline_min = 260.f;     // a narrower value row puts its control below the label
		float m_column_min = 260.f;     // fewer columns before one gets narrower
		float m_popup_items = 8.f;      // rows of a list before it scrolls
		float m_tooltip_width = 320.f;
		float m_notice_width = 360.f;
		float m_notice_bottom = 0.f;    // free below the notifications, for a status line of the application
	};

	enum class ui_density : uint8_t { normal, compact }; // compact has the text sizes and pitches of the model kit

	s_ui_metrics make_metrics(ui_density density) noexcept;

	// milliseconds
	struct s_ui_motion {
		bool m_enabled = true; // off: every transition is at its end at once. delays stay
		float m_hover_in = 80.f, m_hover_out = 140.f;
		float m_press_in = 30.f, m_press_out = 100.f;
		float m_tooltip_delay = 350.f, m_tooltip_fade = 90.f;
	};

	// what a painter can be asked for. text is always drawn by the control itself
	enum class ui_part : uint8_t {
		window,
		popup,
		group,        // m_value 1 open, 0 closed. m_inner is the header
		button,
		field,        // text field, value box, key box, combo
		check,
		radio,
		toggle,
		track,        // slider, progress. the filled part is m_value..m_value_end
		blade,
		list,
		row_hover,    // behind a row that reacts as a whole
		item,         // of a list, menu, navigation or tab bar
		scroll_thumb,
		focus,
		tooltip,
		shade,         // over the whole target, behind a modal popup
		notification,
		badge,
		swatch,        // a color, in a field or a popup
		picker_square, // saturation to the right, brightness upwards
		picker_bar,    // hue, or alpha
		picker_marker, // where the color lies on them
		separator,     // a line between entries, or beside the text of a section
		sort_mark,     // in a table header, m_value 0 ascending, 1 descending
		count
	};

	// s_ui_paint::m_value of a ui_part::item, which has several looks and no part of its own for them
	enum class ui_item_look : uint8_t {
		list,
		menu,       // also a combo's list. m_selected is the current value or a checked entry, m_hover the highlight
		navigation, // m_bounds is the whole pitch, the plate leaves one unit above and below
		tab,        // m_bounds reaches down to the underline, m_inner is the plate under the pointer
		tree        // m_inner is the triangle's cell, empty for a leaf. m_value_end 1 open, 0 closed
	};

	/*
	* @brief One part. Beyond the comments of ui_part:
	* window: m_inner is the title bar, m_value 1 has the resize corner, lit by m_hover and m_press. m_value_end 1 fills
	* the target: no rim, square corners.
	* group: m_value_end 1 cannot close and has no triangle.
	* field: m_inner is for the text, the rest gets the triangle or minus and plus, greyed by m_value 1 and m_value_end 1.
	* m_editing alone is typing, with m_selected a shortcut is recorded.
	* blade: m_inner is its track. tooltip: m_value is the opacity. focus: the ring lies around m_bounds.
	* shade: m_value is the opacity. separator: m_bounds is the line.
	* notification: m_color is that of its level, m_value the opacity. badge: m_color is its color.
	* swatch: m_color with its alpha, over checkers. m_selected: its picker is open.
	* picker_square: m_color is the pure hue of the right upper corner.
	* picker_bar: along its longer side, from the left or the top. m_value 0: all hues from 0 to 360 degrees. m_value 1: m_color
	* from opaque to clear, over checkers.
	* picker_marker: m_color is the color below it, opaque. m_value 0: a ring on the square, m_bounds is around it. m_value 1: across
	* a bar.
	*/
	struct s_ui_paint {
		ui_part m_part = ui_part::window;
		s_rectf m_bounds{};
		s_rectf m_inner{};
		float m_value = 0.f, m_value_end = 0.f; // 0..1. a check: 0, 1 or 0.5 for mixed
		float m_hover = 0.f, m_press = 0.f;     // 0..1, moved by s_ui_motion
		bool m_enabled = true;
		bool m_selected = false;                // the current item, an open combo, a primary button
		bool m_editing = false;                 // typing, or recording a shortcut
		bool m_error = false;
		s_color m_color{};                      // only for the parts that name it, all others take theirs from the theme
	};

	/*
	* @param user - borrowed from the binding for this part, or m_painter_user for the style-wide painter.
	* @brief Draws one part through ui.renderer(). Must not change values, focus or input. Call ui.paint_default(paint) for
	* the parts it leaves alone.
	*/
	using ui_painter = void (*)(c_ui_context& ui, const s_ui_paint& paint, void* user);

	struct s_ui_painter_binding {
		ui_painter m_painter = nullptr;
		void* m_user = nullptr;
	};

	struct s_ui_style {
		s_ui_theme m_theme = make_theme(make_palette(default_ui_preset));
		s_ui_metrics m_metrics{};
		s_ui_motion m_motion{};
		const wchar_t* m_family = L"Segoe UI"; // copied by set_style, at most 63 characters
		ui_painter m_painter = nullptr;        // for parts without a binding. null draws the default look
		void* m_painter_user = nullptr;
		s_ui_painter_binding m_part_painters[static_cast<size_t>(ui_part::count)]{};

		/*
		* @param painter - null clears the binding, so this part uses m_painter again.
		* @param user - borrowed while the style or any copy is in use.
		* @brief Replaces the drawing of one part. Ignores unknown parts.
		*/
		void set_painter(ui_part part, ui_painter painter, void* user = nullptr) noexcept {
			if (part < ui_part::count)
				m_part_painters[static_cast<size_t>(part)] = { painter, painter ? user : nullptr };
		}
	};
}
