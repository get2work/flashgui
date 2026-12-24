// texts, buttons and everything that is on or off
#include "gallery.h"

#include <cmath>
#include <cstdio>

using namespace fgui;

static void draw_labels(c_ui_context& ui) {
	auto group = ui.group("labels", "Labels");
	if (!group)
		return;

	s_ui_label_desc strong;
	strong.m_semibold = true;
	s_ui_label_desc quiet;
	quiet.m_color = ui_color::text_muted;
	quiet.m_small = true;
	s_ui_label_desc wrapped;
	wrapped.m_color = ui_color::text_secondary;
	wrapped.m_wrap = true;

	ui.label("Plain text");
	ui.label("Semibold text", strong);
	ui.label("Small and quiet text", quiet);
	ui.label("A long text can be broken into as many lines as it needs, and what comes below it moves down.", wrapped);
	ui.label("Without that it is one line, cut where the room ends. Point at it to read the rest of what it says.");

	ui.section("In a row");
	if (auto row = ui.row("aligned", { s_ui_track::flex(), s_ui_track::flex(), s_ui_track::flex() }))
		for (const auto align : { ui_align::start, ui_align::center, ui_align::end }) {
			s_ui_label_desc desc;
			desc.m_align = align;
			ui.label(align == ui_align::start ? "Start" : align == ui_align::center ? "Center" : "End", desc);
		}
}

static void draw_state(c_ui_context& ui, s_gallery& gallery) {
	auto group = ui.group("state", "Badges and progress");
	if (!group)
		return;

	if (auto row = ui.row("badges", { s_ui_track::content(), s_ui_track::content(), s_ui_track::content(), s_ui_track::content() })) {
		ui.badge("New");
		ui.badge("Ready", ui_color::status_success);
		ui.badge("Old", ui_color::status_warning);
		ui.badge("Failed", ui_color::status_error);
	}

	float& progress = gallery.m_basics.m_progress;
	ui.progress(progress, "Copying");
	ui.progress(progress);
	if (auto row = ui.row("actions", { s_ui_track::content(96.f), s_ui_track::content(96.f) })) {
		if (note(gallery, "Continue", ui.button("continue", "Continue")).m_activated)
			progress = progress > 0.95f ? 1.f : progress + 0.1f;
		if (note(gallery, "Start again", ui.button("again", "Start again")).m_activated)
			progress = 0.f;
	}
}

static void draw_buttons(c_ui_context& ui, s_gallery& gallery) {
	s_ui_group_desc second;
	second.m_column = 1;
	auto group = ui.group("buttons", "Buttons", second);
	if (!group)
		return;

	s_ui_button_desc primary;
	primary.m_primary = true;
	if (auto row = ui.row("kinds", { s_ui_track::flex(), s_ui_track::flex(), s_ui_track::flex() })) {
		note(gallery, "Primary", ui.button("primary", "Primary", primary));
		note(gallery, "Normal", ui.button("normal", "Normal"));
		auto off = ui.disabled(true, "There is nothing to do");
		note(gallery, "Disabled", ui.button("disabled", "Disabled"));
	}

	// the text changes, the key does not
	int& clicks = gallery.m_basics.m_clicks;
	char text[40];
	std::snprintf(text, sizeof(text), "Clicked %d times", clicks);
	clicks += note(gallery, "Counter", ui.button("count", text)).m_activated;
}

static void draw_checks(c_ui_context& ui, s_gallery& gallery) {
	s_ui_group_desc second;
	second.m_column = 1;
	auto group = ui.group("checks", "On or off", second);
	if (!group)
		return;

	auto& page = gallery.m_basics;
	note(gallery, "Show the grid", ui.checkbox("grid", "Show the grid", page.m_grid));
	note(gallery, "Snap to the grid", ui.checkbox("snap", "Snap to the grid", page.m_snap));

	ui.section("One box for three others");
	const int count = page.m_red + page.m_green + page.m_blue;
	auto all = count == 3 ? ui_check::on : count ? ui_check::mixed : ui_check::off;
	if (note(gallery, "All channels", ui.checkbox("all", "All channels", all)).m_changed)
		page.m_red = page.m_green = page.m_blue = all == ui_check::on;
	note(gallery, "Red", ui.checkbox("red", "Red", page.m_red));
	note(gallery, "Green", ui.checkbox("green", "Green", page.m_green));
	note(gallery, "Blue", ui.checkbox("blue", "Blue", page.m_blue));

	ui.section("Toggles");
	note(gallery, "Live preview", ui.toggle("live", "Live preview", page.m_live));
	note(gallery, "Sound", ui.toggle("sound", "Sound", page.m_sound));

	ui.section("One of several");
	note(gallery, "Quality", ui.radio("quality", page.m_quality, { "Draft", "Normal", "Best" }));
}

static void draw_disabled(c_ui_context& ui, s_gallery& gallery) {
	auto group = ui.group("disabled", "Disabled");
	if (!group)
		return;

	auto& page = gallery.m_basics;
	note(gallery, "Lock", ui.checkbox("lock", "Lock the controls below", page.m_locked));
	auto off = ui.disabled(page.m_locked, "Locked by the check box above");
	note(gallery, "Check box", ui.checkbox("check", "Check box", page.m_grid));
	note(gallery, "Toggle", ui.toggle("toggle", "Toggle", page.m_live));
	note(gallery, "Radio", ui.radio("radio", page.m_locked_mode, { "One", "The other" }));
	note(gallery, "Slider", ui.slider("slider", "Slider", page.m_locked_rate, { 0.f, 60.f, 1.f, " Hz" }));
	note(gallery, "Button", ui.button("button", "Button"));
}

void draw_basics(c_ui_context& ui, s_gallery& gallery) {
	auto columns = ui.columns(2);
	draw_labels(ui);
	draw_state(ui, gallery);
	draw_disabled(ui, gallery);
	draw_buttons(ui, gallery);
	draw_checks(ui, gallery);
}
