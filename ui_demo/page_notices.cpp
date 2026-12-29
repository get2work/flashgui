// notifications and tooltips
#include "gallery.h"
#include <cstdio>

using namespace fgui;

static void draw_levels(c_ui_context& ui, s_gallery& gallery) {
	auto group = ui.group("levels", "One of each level");
	if (!group)
		return;

	auto row = ui.row("levels", { s_ui_track::flex(), s_ui_track::flex() });
	if (note(gallery, "Info", ui.button("info", "Info")).m_activated)
		ui.notify(ui_level::info, "A new version is ready.");
	if (note(gallery, "Success", ui.button("success", "Success")).m_activated)
		ui.notify(ui_level::success, "All files are copied.");
	if (note(gallery, "Warning", ui.button("warning", "Warning")).m_activated)
		ui.notify(ui_level::warning, "The disk is almost full.");
	if (note(gallery, "Error", ui.button("error", "Error")).m_activated)
		ui.notify(ui_level::error, "The file could not be opened. It is in use by another program, close that and try again.", 6.f);
}

static void draw_own_notice(c_ui_context& ui, s_gallery& gallery) {
	auto group = ui.group("own", "Your own");
	if (!group)
		return;

	auto& page = gallery.m_notices;
	note(gallery, "Level", ui.combo("level", "Level", page.m_level, { "Info", "Success", "Warning", "Error" }));
	s_ui_text_field_desc heading;
	heading.m_hint = "The level";
	heading.m_max_bytes = 40;
	note(gallery, "Heading", ui.text_field("heading", "Heading", page.m_heading, heading));
	note(gallery, "Text", ui.text_field("text", "Text", page.m_text));
	note(gallery, "Seconds", ui.slider("seconds", "Seconds", page.m_seconds, { 1.f, 10.f, 0.5f, " s" }));
	if (auto row = ui.row("actions", { s_ui_track::flex(), s_ui_track::flex() })) {
		s_ui_button_desc primary;
		primary.m_primary = true;
		if (note(gallery, "Show it", ui.button("show", "Show it", primary)).m_activated)
			ui.notify(static_cast<ui_level>(page.m_level), page.m_text, page.m_seconds, page.m_heading);
		if (note(gallery, "Dismiss", ui.button("dismiss", "Dismiss")).m_activated)
			ui.dismiss_notice();
		ui.tooltip("Dismiss the newest notification.");
	}
}

static void draw_tooltips(c_ui_context& ui, s_gallery& gallery) {
	s_ui_group_desc second;
	second.m_column = 1;
	auto group = ui.group("tooltips", "Tooltips", second);
	if (!group)
		return;

	// each belongs to what was called before it
	auto& page = gallery.m_notices;
	ui.label("A label");
	ui.tooltip("Labels can have one too.");
	if (auto row = ui.row("buttons", { s_ui_track::flex(), s_ui_track::flex() })) {
		note(gallery, "Short", ui.button("short", "Short"));
		ui.tooltip("Saves the picture.");
		note(gallery, "Long", ui.button("long", "Long"));
		ui.tooltip("A longer one is broken into several lines. It should help, but never be the only place for something that has to be known.");
	}

	ui.section("With a reason");
	note(gallery, "Online", ui.checkbox("online", "Online", page.m_online));
	auto off = ui.disabled(!page.m_online, "You are not online");
	note(gallery, "Upload", ui.button("upload", "Upload"));
	ui.tooltip("Sends the picture to the server.");
}

static void draw_plots(c_ui_context& ui) {
	s_ui_group_desc second;
	second.m_column = 1;
	auto group = ui.group("plots", "Transfer times", second);
	if (!group)
		return;

	constexpr float times[]{ 18, 22, 21, 28, 23, 19, 16, 17, 24, 38, 26, 21 };
	float changes[std::size(times)];
	for (size_t i = 0; i < std::size(times); ++i)
		changes[i] = times[i] - 24.f;
	ui.section("Duration (ms)");
	const auto line = ui.plot("duration", times, std::size(times));
	ui.section("Difference from 24 ms");
	const auto bars = ui.plot("difference", changes, std::size(changes), { ui_plot_kind::bars, 64.f, s_ui_plot_range{ -15.f, 15.f } });
	const auto& hit = line.m_hovered ? line : bars;
	if (hit.m_hovered) {
		char text[64];
		std::snprintf(text, sizeof(text), "Transfer %zu: %.0f ms (%+.0f ms)", hit.m_index + 1, times[hit.m_index], changes[hit.m_index]);
		ui.label(text);
	} else {
		ui.label("Point at a transfer to see its time.", { ui_color::text_muted });
	}
}

void draw_notices(c_ui_context& ui, s_gallery& gallery) {
	auto columns = ui.columns(2);
	draw_levels(ui, gallery);
	draw_own_notice(ui, gallery);
	draw_tooltips(ui, gallery);
	draw_plots(ui);
}
