// scale, density and colors of the gallery itself
#include "gallery.h"

#include <flashgui/renderer.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <locale>
#include <sstream>

using namespace fgui;

static constexpr const char* scale_names[] = { "As the monitor", "100 %", "125 %", "150 %", "175 %", "200 %" };
static constexpr float scales[] = { 0.f, 1.f, 1.25f, 1.5f, 1.75f, 2.f };
static constexpr const char* limit_names[] = { "None", "30 per second", "60 per second", "120 per second", "144 per second", "240 per second" };
static constexpr float limits[] = { 0.f, 30.f, 60.f, 120.f, 144.f, 240.f };
static constexpr const char* theme_names[] = { "Azure", "Slate", "Vermilion", "Basalt", "Cinder", "Tundra", "Nebula", "Mint", "Light" };
static constexpr ui_preset themes[] = { default_ui_preset, ui_preset::slate, ui_preset::vermilion, ui_preset::basalt, ui_preset::cinder, ui_preset::tundra, ui_preset::nebula, ui_preset::mint, ui_preset::light };
static_assert(std::size(themes) == std::size(theme_names));
static constexpr const char* family_names[] = { "Segoe UI", "Verdana", "Consolas" };
static constexpr const wchar_t* families[] = { L"Segoe UI", L"Verdana", L"Consolas" };
static_assert(std::size(family_names) == std::size(families));

s_settings_page::s_settings_page() {
	static_assert(std::tuple_size_v<decltype(m_palettes)> == std::size(themes));
	for (size_t i = 0; i < m_palettes.size(); ++i)
		m_palettes[i] = make_palette(themes[i]);
}

float frame_limit(const s_settings_page& page) { return limits[page.m_limit]; }

// keep the editor usable while changing from light to dark or back
static bool low_contrast(const s_ui_theme& theme) {
	const auto luminance = [](s_color color) {
		const auto linear = [](float v) { return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); };
		return 0.2126f * linear(color.m_r) + 0.7152f * linear(color.m_g) + 0.0722f * linear(color.m_b);
	};
	const float ink = luminance(theme[ui_color::text_primary]);
	for (const auto role : { ui_color::surface_window, ui_color::surface_panel, ui_color::surface_inset,
		ui_color::surface_hover, ui_color::surface_control_top, ui_color::primary_top }) {
		const float plane = luminance(theme[role]);
		if ((std::max)(ink, plane) + 0.05f < 3.f * ((std::min)(ink, plane) + 0.05f))
			return true;
	}
	return false;
}

template<bool outline>
static void paint_button(c_ui_context& ui, const s_ui_paint& paint, void*) {
	s_rounded_quad_desc face;
	face.m_bounds = paint.m_bounds;
	face.m_snap = pixel_snap::nearest;
	face.m_radii = ui.metrics().m_radius_control;
	const auto fill = paint.m_selected ? ui_color::primary_top : ui_color::surface_control_hot_top;
	face.m_color = ui.color(paint.m_enabled ? fill : ui_color::surface_control_off);
	if (paint.m_enabled)
		face.m_color.m_a *= (outline ? paint.m_hover : 0.68f + 0.32f * paint.m_hover) * (1.f - 0.6f * paint.m_press);
	if (outline) {
		face.m_border_width = ui.metrics().m_border;
		face.m_border_color = ui.color(!paint.m_enabled ? ui_color::border_subtle : paint.m_selected ? ui_color::accent : ui_color::border_check);
	}
	ui.renderer().draw_rounded_quad_desc(face);
}

s_ui_style make_style(const s_settings_page& page) {
	s_ui_style style;
	style.m_theme = make_theme(page.m_low_contrast ? make_palette(themes[page.m_theme]) : page.m_palettes[page.m_theme]);
	style.m_family = families[page.m_family];
	auto& metrics = style.m_metrics;
	metrics = make_metrics(page.m_compact ? ui_density::compact : ui_density::normal);
	const float offset = static_cast<float>(page.m_text_offset);
	metrics.m_text += offset;
	metrics.m_text_title += offset;
	metrics.m_text_small += offset;
	metrics.m_row_gap += static_cast<float>(page.m_extra_gap);
	const float radius = static_cast<float>(page.m_radius);
	metrics.m_radius_mark = std::clamp(radius - 1.f, 0.f, 4.f); // a rounder check box would look like a radio button
	metrics.m_radius_control = radius;
	metrics.m_radius_container = radius > 0.f ? radius + 2.f : 0.f;
	metrics.m_border = static_cast<float>(page.m_border);
	metrics.m_notice_bottom = status_height;
	style.m_motion.m_enabled = page.m_motion;
	const float duration = static_cast<float>(page.m_duration) / 100.f;
	style.m_motion.m_hover_in *= duration;
	style.m_motion.m_hover_out *= duration;
	style.m_motion.m_press_in *= duration;
	style.m_motion.m_press_out *= duration;
	if (page.m_look)
		style.set_painter(ui_part::button, page.m_look == 2 ? paint_button<true> : paint_button<false>);
	return style;
}

// only on request. the status bar inset and renderer settings belong to the gallery, not the style
static std::string style_source(const s_settings_page& page) {
	const auto style = make_style(page);
	const auto& palette = page.m_palettes[page.m_theme];
	std::ostringstream out;
	out.imbue(std::locale::classic());
	out << std::boolalpha << "#include <flashgui/ui.h>\n#include <flashgui/renderer.h>\n\n"
		"// call ui.set_style(my_style()) before ui.begin_frame\n"
		"inline fgui::s_ui_style my_style() {\n\tusing namespace fgui;\n\ts_ui_palette palette;\n";
	const auto color = [&](const char* name, s_color value) {
		const auto channel = [](float v) { return static_cast<int>(v * 255.f + 0.5f); };
		out << "\tpalette." << name << " = s_color::from_rgba8(" << channel(value.m_r) << ", " << channel(value.m_g) << ", " << channel(value.m_b) << ");\n";
	};
	color("m_canvas", palette.m_canvas);
	color("m_sidebar", palette.m_sidebar);
	color("m_surface", palette.m_surface);
	color("m_raised", palette.m_raised);
	color("m_ink", palette.m_ink);
	color("m_accent", palette.m_accent);
	color("m_accent_ink", palette.m_accent_ink);
	color("m_accent_second", palette.m_accent_second);
	out << "\tpalette.m_lifted = " << palette.m_lifted << ";\n\tpalette.m_light = " << palette.m_light << ";\n\n"
		"\ts_ui_style style;\n\tstyle.m_theme = make_theme(palette);\n"
		"\tstyle.m_family = L\"" << family_names[page.m_family] << "\";\n"
		"\tstyle.m_metrics = make_metrics(ui_density::" << (page.m_compact ? "compact" : "normal") << ");\n";
	const auto& metrics = style.m_metrics;
	out << "\tstyle.m_metrics.m_text = " << metrics.m_text << ";\n"
		"\tstyle.m_metrics.m_text_small = " << metrics.m_text_small << ";\n"
		"\tstyle.m_metrics.m_text_title = " << metrics.m_text_title << ";\n"
		"\tstyle.m_metrics.m_row_gap = " << metrics.m_row_gap << ";\n"
		"\tstyle.m_metrics.m_radius_control = " << metrics.m_radius_control << ";\n"
		"\tstyle.m_metrics.m_radius_mark = " << metrics.m_radius_mark << ";\n"
		"\tstyle.m_metrics.m_radius_container = " << metrics.m_radius_container << ";\n"
		"\tstyle.m_metrics.m_border = " << metrics.m_border << ";\n"
		"\tstyle.m_motion.m_enabled = " << style.m_motion.m_enabled << ";\n"
		"\tconst float duration = " << page.m_duration << " / 100.f;\n"
		"\tstyle.m_motion.m_hover_in *= duration;\n"
		"\tstyle.m_motion.m_hover_out *= duration;\n"
		"\tstyle.m_motion.m_press_in *= duration;\n"
		"\tstyle.m_motion.m_press_out *= duration;\n";
	if (page.m_look) {
		out << "\tstyle.set_painter(ui_part::button, [](c_ui_context& ui, const s_ui_paint& paint, void*) {\n"
			"\t\tconstexpr bool outline = " << (page.m_look == 2) << ";\n";
		out << R"(		s_rounded_quad_desc face;
		face.m_bounds = paint.m_bounds;
		face.m_snap = pixel_snap::nearest;
		face.m_radii = ui.metrics().m_radius_control;
		const auto fill = paint.m_selected ? ui_color::primary_top : ui_color::surface_control_hot_top;
		face.m_color = ui.color(paint.m_enabled ? fill : ui_color::surface_control_off);
		if (paint.m_enabled)
			face.m_color.m_a *= (outline ? paint.m_hover : 0.68f + 0.32f * paint.m_hover) * (1.f - 0.6f * paint.m_press);
		if (outline) {
			face.m_border_width = ui.metrics().m_border;
			face.m_border_color = ui.color(!paint.m_enabled ? ui_color::border_subtle : paint.m_selected ? ui_color::accent : ui_color::border_check);
		}
		ui.renderer().draw_rounded_quad_desc(face);
	});
)";
	}
	out << "\treturn style;\n}\n";
	return out.str();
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

static bool draw_type(c_ui_context& ui, s_gallery& gallery) {
	auto group = ui.group("type", "Type and controls");
	if (!group)
		return false;

	auto& page = gallery.m_settings;
	bool changed = false;
	changed |= note(gallery, "Font", ui.combo("family", "Font", page.m_family, family_names)).m_changed;
	const int base = page.m_compact ? 12 : 14;
	int size = base + page.m_text_offset;
	if (note(gallery, "Text size", ui.stepper("text", "Text size", size, { base, base + 3, 1, " px" })).m_changed) {
		page.m_text_offset = size - base;
		changed = true;
	}
	changed |= note(gallery, "Row spacing", ui.stepper("gap", "Extra row space", page.m_extra_gap, { 0, 8, 1, " px" })).m_changed;
	changed |= note(gallery, "Buttons", ui.combo("look", "Buttons", page.m_look, { "Default", "Flat", "Outline" })).m_changed;
	return changed;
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
	changed |= note(gallery, "Border", ui.stepper("border", "Border", page.m_border, { 1, 2, 1, " px" })).m_changed;
	changed |= note(gallery, "Animate", ui.checkbox("motion", "Animate state changes", page.m_motion)).m_changed;
	auto off = ui.disabled(!page.m_motion, "Turn on animation to adjust its duration");
	changed |= note(gallery, "Duration", ui.slider("speed", "Duration", page.m_duration, { 50, 200, 25, " %" })).m_changed;
	return changed;
}

static bool draw_theme(c_ui_context& ui, s_gallery& gallery) {
	s_ui_group_desc second;
	second.m_column = 1;
	auto group = ui.group("theme", "Palette", second);
	if (!group)
		return false;

	auto& page = gallery.m_settings;
	bool changed = note(gallery, "Theme", ui.list_box("theme", page.m_theme, theme_names, static_cast<int>(std::size(themes)))).m_changed;
	auto& palette = page.m_palettes[page.m_theme];
	const auto color = [&](const char* key, const char* label, s_color& value) {
		changed |= note(gallery, label, ui.color_field(key, label, value, false)).m_changed;
	};
	color("accent", "Accent", palette.m_accent);
	color("highlight", "Shortcut highlight", palette.m_accent_second);
	color("ink", "Text", palette.m_ink);
	color("canvas", "Canvas", palette.m_canvas);
	color("sidebar", "Sidebar and fields", palette.m_sidebar);
	color("surface", "Panels", palette.m_surface);
	color("raised", "Raised controls", palette.m_raised);
	changed |= note(gallery, "Lifted", ui.checkbox("lifted", "Use surface colors without darkening", palette.m_lifted)).m_changed;
	changed |= note(gallery, "Dark marks", ui.checkbox("light", "Dark marks for light surfaces", palette.m_light)).m_changed;
	if (changed)
		page.m_low_contrast = low_contrast(make_theme(palette));
	// below the fields so the picker stays under the pointer
	if (page.m_low_contrast) {
		s_ui_label_desc warning;
		warning.m_wrap = true;
		ui.label("Showing the original preset. Increase text contrast against the surfaces to preview and copy your edits.", warning);
	}
	return changed;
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
	auto& page = gallery.m_settings;
	bool changed = false, copy = false, reset = false;
	if (auto row = ui.row("actions", { s_ui_track::content(), s_ui_track::content() })) {
		reset = note(gallery, "Reset", ui.button("reset", "Reset the settings")).m_activated;
		copy = note(gallery, "Copy style", ui.button("copy", "Copy C++ style", { true })).m_activated;
	}
	{
		auto columns = ui.columns(2);
		changed |= draw_type(ui, gallery);
		changed |= draw_sizes(ui, gallery);
		changed |= draw_drawing(ui, gallery);
		changed |= draw_theme(ui, gallery);
	}
	// an edit lower on the page can finish with the same click
	if (reset)
		page = {};
	if (changed || reset)
		apply_settings(ui, page);
	if (copy) {
		if (page.m_low_contrast)
			ui.notify(ui_level::warning, "Increase text contrast before copying.");
		else if (gallery.m_copy_style && gallery.m_copy_style(style_source(page)))
			ui.notify(ui_level::success, "Style copied. Use ui.set_style(my_style()) before the next frame.");
		else
			ui.notify(ui_level::error, "Could not copy the style. Try again.");
	}
}
