// the window around the pages: navigation, title, status line
#include "gallery.h"

#include <flashgui/renderer.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iterator>

using namespace fgui;

namespace {
	struct s_page {
		const char* m_name;
		const char* m_help;
		void (*m_draw)(c_ui_context& ui, s_gallery& gallery);
	};
	constexpr s_page pages[] = {
		{ "Example", "A settings panel as a program would have it. The other pages show each control by itself.", draw_example },
		{ "Basics", "Tab moves the focus, Space or Enter uses a control.", draw_basics },
		{ "Values", "Drag, use the arrow keys, or type a number after Enter. Escape gives back the old value.", draw_values },
		{ "Text", "Enter, Tab or a click elsewhere takes the text, Escape drops it.", draw_text },
		{ "Choices", "Arrows move within a list. A letter jumps to the next entry that starts with it.", draw_choices },
		{ "Popups", "Escape or a click outside closes a popup. A dialog wants an answer.", draw_popups },
		{ "Color and keys", "Click a color to change it. Click a shortcut, then press the new one.", draw_colors },
		{ "Layout", "Make the window narrow to see groups and labels move below each other.", draw_layout },
		{ "Notices", "Notifications end by themselves. Tooltips also appear for the keyboard focus.", draw_notices },
		{ "Settings", "Try a style across the gallery. Each preset keeps your color edits until you reset or quit.", draw_settings },
		{ "Graphics", "Drag or use arrows to orbit, right-drag to pan. Wheel or Page Up/Down zooms.", draw_graphics },
	};
	constexpr int layout_page = 7, graphics_page = 10;
	static_assert(pages[layout_page].m_draw == draw_layout);
	static_assert(pages[graphics_page].m_draw == draw_graphics);

	constexpr float navigation_width = 148.f;

	// navigation and status line lie on planes of their own
	void draw_planes(c_ui_context& ui, s_pointf target, float side, float status_top) {
		const float thin = ui.metrics().m_border;
		const auto left = s_rectf::from_edges(0.f, 0.f, side, status_top);
		const auto below = s_rectf::from_edges(0.f, status_top, target.m_x, target.m_y);
		for (const auto& bounds : { left, below }) {
			s_fill_desc plane;
			plane.m_bounds = bounds;
			plane.m_color = ui.color(ui_color::surface_chrome);
			plane.m_snap = pixel_snap::nearest;
			ui.renderer().draw_quad_desc(plane);
		}

		s_ui_paint line;
		line.m_part = ui_part::separator;
		line.m_bounds = s_rectf::from_edges(left.m_right, left.m_top, left.m_right + thin, left.m_bottom);
		ui.paint(line);
		line.m_bounds = s_rectf::from_edges(below.m_left, below.m_top, below.m_right, below.m_top + thin);
		ui.paint(line);
	}

	void draw_title(c_ui_context& ui, const char* text) {
		auto size = ui.override_metric(&s_ui_metrics::m_text, ui.metrics().m_text_title);
		s_ui_label_desc title;
		title.m_semibold = true;
		ui.label(text, title);
	}

	void draw_navigation(c_ui_context& ui, s_gallery& gallery, float height) {
		auto area = ui.scroll_area("navigation", height); // scrolls in a low window
		if (!area)
			return;

		draw_title(ui, "FlashGUI");
		ui.space(4.f);
		s_ui_nav_item items[std::size(pages)];
		for (size_t i = 0; i < std::size(pages); ++i)
			items[i].m_label = pages[i].m_name;
		note(gallery, "Navigation", ui.nav_list("pages", gallery.m_page, items, std::size(items)));
	}

	void draw_page(c_ui_context& ui, s_gallery& gallery, float height) {
		const auto& page = pages[gallery.m_page];
		auto area = ui.scroll_area(gallery.m_page, height); // each page keeps its place
		if (!area)
			return;

		draw_title(ui, page.m_name);
		s_ui_label_desc help;
		help.m_color = ui_color::text_muted;
		help.m_wrap = true;
		ui.label(page.m_help, help);
		ui.space(4.f);
		page.m_draw(ui, gallery);
		ui.space(ui.metrics().m_panel_padding);
	}

	void draw_status(c_ui_context& ui, const s_gallery& gallery, const s_rectf& line) {
		char text[80];
		s_ui_label_desc desc;
		desc.m_small = true;
		desc.m_color = ui_color::text_secondary;
		if (gallery.m_problems) {
			std::snprintf(text, sizeof(text), "%u problems, see c_ui_context::problem", gallery.m_problems);
			desc.m_color = ui_color::status_error;
			ui.draw_text(line, text, desc);
			return;
		}

		auto left = line, right = line;
		left.m_right = right.m_left = line.m_right - 130.f;
		ui.draw_text(left, gallery.m_status.m_text, desc);
		std::snprintf(text, sizeof(text), "%s, %.0f %%", gallery.m_frame.m_backend, ui.renderer().dpi_scale() * 100.f);
		desc.m_color = ui_color::text_muted;
		desc.m_align = ui_align::end;
		ui.draw_text(right, text, desc);
	}

	void draw_window(c_ui_context& ui, s_gallery& gallery) {
		s_ui_window_desc desc;
		desc.m_title_bar = false;
		desc.m_fill_target = true;
		auto window = ui.window("gallery", "FlashGUI", desc);
		if (!window)
			return;

		// what the window leaves free at each side. whole pixels, so that it is the same beside the line between the two cells
		const float scale = ui.renderer().dpi_scale(), border = ui.metrics().m_border, gap = ui.metrics().m_control_gap;
		const float inset = std::round(border * scale) / scale + ui.metrics().m_panel_padding, line = (std::max)(std::floor(border * scale), 1.f) / scale;
		const auto target = ui.renderer().target_size();
		const float status_top = target.m_y - status_height;
		draw_planes(ui, target, inset + navigation_width + inset, status_top);
		{
			using track = s_ui_track;
			auto wide = ui.override_metric(&s_ui_metrics::m_control_gap, inset);
			auto row = ui.row("body", { track::fixed(navigation_width), track::fixed(line), track::flex() });
			auto usual = ui.override_metric(&s_ui_metrics::m_control_gap, gap); // inside of the cells
			draw_navigation(ui, gallery, status_top - inset);
			ui.space(0.f); // the line has its own
			draw_page(ui, gallery, status_top - inset);
		}
		draw_status(ui, gallery, s_rectf::from_edges(inset, status_top, target.m_x - inset, target.m_y));
	}
}

void draw_gallery(c_ui_context& ui, s_gallery& gallery) {
	if (ui.metrics().m_notice_bottom != status_height) // still the style of the library, in the first frame
		ui.set_style(make_style(gallery.m_settings));
	gallery.m_graphics.m_face = -1;
	gallery.m_graphics.m_view_called = false;
	draw_window(ui, gallery);
	if (!gallery.m_graphics.m_view_called)
		gallery.m_graphics.cancel_drag();
	if (gallery.m_page == layout_page)
		draw_narrow_window(ui, gallery);
	gallery.m_problems = ui.stats().m_problem_count; // complete only here, so it is shown in the next frame
}

s_ui_result note(s_gallery& gallery, const char* control, const s_ui_result& result) {
	const bool happened[] = { result.m_activated, result.m_changed, result.m_committed, result.m_cancelled, result.m_context };
	const char* const names[] = { "activated", "changed", "committed", "cancelled", "right click" };
	if (std::none_of(std::begin(happened), std::end(happened), [](bool each) { return each; }))
		return result;

	auto& status = gallery.m_status;
	if (status.m_control != control) {
		status.m_control = control;
		status.m_counts = {};
	}
	status.m_text = status.m_control;
	const char* separator = ":  ";
	for (size_t i = 0; i < status.m_counts.size(); ++i) {
		status.m_counts[i] += happened[i];
		if (!status.m_counts[i])
			continue;
		status.m_text.append(separator).append(names[i]).append(" ").append(std::to_string(status.m_counts[i]));
		separator = ", ";
	}
	return result;
}
