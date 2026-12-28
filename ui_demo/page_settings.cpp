// scale, density and colors of the gallery itself
#include "gallery.h"

#include <flashgui/renderer.h>

#include <algorithm>
#include <cstdio>
#include <iterator>

using namespace fgui;

static constexpr const char* scale_names[] = { "As the monitor", "100 %", "125 %", "150 %", "175 %", "200 %" };
static constexpr float scales[] = { 0.f, 1.f, 1.25f, 1.5f, 1.75f, 2.f };
static constexpr const char* limit_names[] = { "None", "30 per second", "60 per second", "120 per second", "144 per second", "240 per second" };
static constexpr float limits[] = { 0.f, 30.f, 60.f, 120.f, 144.f, 240.f };
static constexpr const char* theme_names[] = { "Azure", "Slate", "Vermilion", "Basalt", "Cinder", "Tundra", "Nebula", "Mint", "Light" };
static constexpr ui_preset themes[] = { default_ui_preset, ui_preset::slate, ui_preset::vermilion, ui_preset::basalt, ui_preset::cinder, ui_preset::tundra, ui_preset::nebula, ui_preset::mint, ui_preset::light };
static_assert(std::size(themes) == std::size(theme_names));

float frame_limit(const s_settings_page& page) { return limits[page.m_limit]; }

s_ui_style make_style(const s_settings_page& page) {
	auto palette = make_palette(themes[page.m_theme]);
	palette.m_accent = page.m_accent;
	s_ui_style style;
	style.m_theme = make_theme(palette);
	style.m_metrics = make_metrics(page.m_compact ? ui_density::compact : ui_density::normal);
	const float radius = static_cast<float>(page.m_radius);
	style.m_metrics.m_radius_mark = std::clamp(radius - 1.f, 0.f, 4.f); // a rounder check box would look like a radio button
	style.m_metrics.m_radius_control = radius;
	style.m_metrics.m_radius_container = radius > 0.f ? radius + 2.f : 0.f;
	style.m_metrics.m_notice_bottom = status_height;
	style.m_motion.m_enabled = page.m_motion;
	return style;
}

// both take it over at their next begin_frame, the limit counts from the next end_frame on
static void apply_settings(c_ui_context& ui, const s_settings_page& page) {
	if (page.m_scale)
		ui.renderer().set_dpi_scale(scales[page.m_scale]);
	else
		ui.renderer().use_window_dpi();

	auto pacing = ui.renderer().frame_pacing();
	pacing.m_max_fps = frame_limit(page);
	ui.renderer().set_frame_pacing(pacing);

	ui.set_style(make_style(page));
}

static bool draw_sizes(c_ui_context& ui, s_gallery& gallery) {
	auto group = ui.group("sizes", "Size and motion");
	if (!group)
		return false;

	auto& page = gallery.m_settings;
	bool changed = false;
	changed |= note(gallery, "Scale", ui.combo("scale", "Scale", page.m_scale, scale_names)).m_changed;
	changed |= note(gallery, "Compact", ui.checkbox("compact", "Compact", page.m_compact)).m_changed;
	changed |= note(gallery, "Corners", ui.slider("radius", "Corners", page.m_radius, { 0, 10, 1, " px" })).m_changed;
	changed |= note(gallery, "Animate", ui.checkbox("motion", "Animate state changes", page.m_motion)).m_changed;
	return changed;
}

static bool draw_theme(c_ui_context& ui, s_gallery& gallery) {
	s_ui_group_desc second;
	second.m_column = 1;
	auto group = ui.group("theme", "Colors", second);
	if (!group)
		return false;

	auto& page = gallery.m_settings;
	bool changed = false;
	if (note(gallery, "Theme", ui.list_box("theme", page.m_theme, theme_names, static_cast<int>(std::size(themes)))).m_changed) {
		page.m_accent = make_palette(themes[page.m_theme]).m_accent;
		changed = true;
	}
	changed |= note(gallery, "Accent", ui.color_field("accent", "Accent", page.m_accent, false)).m_changed;
	return changed;
}

static bool draw_reset(c_ui_context& ui, s_gallery& gallery) {
	auto row = ui.row("actions", { s_ui_track::content() });
	if (!note(gallery, "Reset", ui.button("reset", "Reset the settings")).m_activated)
		return false;
	gallery.m_settings = {};
	return true;
}

static bool draw_drawing(c_ui_context& ui, s_gallery& gallery) {
	auto group = ui.group("drawing", "Drawing");
	if (!group)
		return false;

	auto& page = gallery.m_settings;
	const bool changed = note(gallery, "Limit", ui.combo("limit", "Frame limit", page.m_limit, limit_names)).m_changed;
	// off: draws all the time, as fast as the limit allows
	note(gallery, "Sleep", ui.checkbox("sleep", "Draw only when something changes", page.m_sleep));
	const auto& frame = gallery.m_frame;
	char text[80];
	std::snprintf(text, sizeof(text), "Frame %llu:  work %.2f ms, ui %.2f ms", static_cast<unsigned long long>(frame.m_count), frame.m_work_ms, frame.m_ui_ms);
	ui.label(text, { ui_color::text_secondary });
	return changed;
}

void draw_settings(c_ui_context& ui, s_gallery& gallery) {
	bool changed = false;
	{
		auto columns = ui.columns(2);
		changed |= draw_sizes(ui, gallery);
		changed |= draw_theme(ui, gallery);
		changed |= draw_drawing(ui, gallery);
	}
	changed |= draw_reset(ui, gallery);
	if (changed)
		apply_settings(ui, gallery.m_settings);
}
