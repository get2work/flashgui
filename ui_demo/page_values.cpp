// numbers, a control of the program's own, and another look for a single control
#include "gallery.h"

#include <flashgui/renderer.h>

#include <algorithm>

using namespace fgui;

static void draw_sliders(c_ui_context& ui, s_gallery& gallery) {
	auto group = ui.group("sliders", "Sliders");
	if (!group)
		return;

	// changed follows the pointer, committed comes once at the end: the moment to save
	auto& page = gallery.m_values;
	note(gallery, "Opacity", ui.slider("opacity", "Opacity", page.m_opacity, { 0.f, 100.f, 1.f, " %" }));
	note(gallery, "Gain", ui.slider("gain", "Gain", page.m_gain, { -6.f, 6.f, 0.5f, " dB" }));
	note(gallery, "Without steps", ui.slider("free", "Without steps", page.m_free));
	note(gallery, "Columns", ui.slider("columns", "Columns", page.m_columns, { 1, 24 }));
}

static void draw_ranges(c_ui_context& ui, s_gallery& gallery) {
	auto group = ui.group("ranges", "Range");
	if (!group)
		return;

	auto& page = gallery.m_values;
	note(gallery, "Distance", ui.range_slider("distance", "Distance", page.m_near, page.m_far, { 0.f, 100.f, 5.f, " m" }));
	ui.tooltip("The nearer blade follows. Space takes the other one");
	note(gallery, "Pages", ui.range_slider("pages", "Pages", page.m_first_page, page.m_last_page, { 1, 50 }));
}

static void draw_steppers(c_ui_context& ui, s_gallery& gallery) {
	s_ui_group_desc second;
	second.m_column = 1;
	auto group = ui.group("steppers", "Steppers", second);
	if (!group)
		return;

	auto& page = gallery.m_values;
	note(gallery, "Row height", ui.stepper("row_height", "Row height", page.m_row_height, { 20, 40, 1, " px" }));
	note(gallery, "Delay", ui.stepper("delay", "Delay", page.m_delay, { 0.f, 5.f, 0.25f, " s" }));
}

// a slider in the shape of a row of lamps: place, focus and events come from the ui, the look is free
static s_ui_result level_meter(c_ui_context& ui, c_ui_key key, float& value) {
	constexpr int lamps = 20;
	constexpr float gap = 3.f;

	// reserve a cell in the flow, then position the meter from its top left
	auto row = ui.row("meter", { s_ui_track::flex() });
	if (!row)
		return {};
	const auto lane = ui.item("lane", ui_role::none).m_bounds;
	const auto local = s_rectf::from_edges(0.f, 0.f, static_cast<float>(lane.width()), static_cast<float>(lane.height()));
	const auto item = ui.item_at(key, ui_role::slider, local);
	auto bounds = item.m_bounds; // as high as a row, the lamps are lower
	const float spare = (static_cast<float>(bounds.height()) - ui.metrics().m_blade_height) * 0.5f;
	bounds.m_top += spare;
	bounds.m_bottom -= spare;
	const auto result = ui.slider_behavior(item, bounds, value, { 0.f, 1.f, 1.f / lamps });
	if (!item.m_visible)
		return result;

	const float pitch = (static_cast<float>(bounds.width()) + gap) / lamps;
	for (int i = 0; i < lamps; ++i) {
		const bool lit = static_cast<float>(i) + 0.5f < value * lamps;
		const auto hot = i < lamps * 3 / 4 ? ui_color::status_success : i < lamps * 9 / 10 ? ui_color::status_warning : ui_color::status_error;
		s_fill_desc lamp;
		lamp.m_bounds = bounds;
		lamp.m_bounds.m_left = bounds.m_left + pitch * static_cast<float>(i);
		lamp.m_bounds.m_right = lamp.m_bounds.m_left + pitch - gap;
		lamp.m_color = ui.color(lit ? hot : ui_color::surface_hover);
		lamp.m_snap = pixel_snap::nearest;
		ui.renderer().draw_quad_desc(lamp);
	}
	if (item.m_show_focus) {
		s_ui_paint ring;
		ring.m_part = ui_part::focus;
		ring.m_bounds = bounds;
		ui.paint(ring);
	}
	return result;
}

static void draw_own(c_ui_context& ui, s_gallery& gallery) {
	s_ui_group_desc second;
	second.m_column = 1;
	auto group = ui.group("own", "Drawn by the program", second);
	if (!group)
		return;

	auto& page = gallery.m_values;
	ui.label("A slider in another shape", { ui_color::text_secondary });
	note(gallery, "Level", level_meter(ui, "level", page.m_level));

	ui.section("Other colors and sizes for one control");
	auto accent = ui.override_color(ui_color::accent, ui.color(ui_color::status_error));
	auto deep = ui.override_color(ui_color::accent_deep, ui.color(ui_color::status_warning));
	auto track = ui.override_metric(&s_ui_metrics::m_track, 14.f);
	note(gallery, "Temperature", ui.slider("heat", "Temperature", page.m_heat, { 0.f, 120.f, 1.f, " \xC2\xB0""C" }));
}

void draw_values(c_ui_context& ui, s_gallery& gallery) {
	auto columns = ui.columns(2);
	draw_sliders(ui, gallery);
	draw_ranges(ui, gallery);
	draw_steppers(ui, gallery);
	draw_own(ui, gallery);
}
