// colors and keyboard shortcuts
#include "gallery.h"

#include <cstdio>

using namespace fgui;

static void draw_color_fields(c_ui_context& ui, s_gallery& gallery) {
	auto group = ui.group("colors", "Colors");
	if (!group)
		return;

	auto& page = gallery.m_color;
	note(gallery, "Marker", ui.color_field("marker", "With alpha", page.m_marker));
	note(gallery, "Paper", ui.color_field("paper", "Without alpha", page.m_paper, false));

	s_ui_result shadow;
	if (auto row = ui.check_row("shadow", "Shadow", page.m_shadow, { s_ui_track::content() }, &shadow)) {
		auto off = ui.disabled(!page.m_shadow, "Turn on the shadow first");
		note(gallery, "Shadow color", ui.color_field("color", {}, page.m_shadow_color));
	}
	note(gallery, "Shadow", shadow);

	ui.section("The first two in use");
	auto accent = ui.override_color(ui_color::accent, page.m_marker);
	auto deep = ui.override_color(ui_color::accent_deep, page.m_paper);
	note(gallery, "Sample", ui.slider("sample", "Sample", page.m_mixture, { 0.f, 100.f, 1.f, " %" }));
}

// only a yes or no goes back to the ui. why it was refused is for the page to say
static bool accept_shortcut(s_ui_shortcut shortcut, void* user) {
	const bool plain = !(shortcut.m_modifiers & (modifier_ctrl | modifier_alt));
	if (!plain)
		return true;
	static_cast<s_color_page*>(user)->m_refused = shortcut;
	return false;
}

static void draw_shortcuts(c_ui_context& ui, s_gallery& gallery) {
	s_ui_group_desc second;
	second.m_column = 1;
	auto group = ui.group("shortcuts", "Shortcuts", second);
	if (!group)
		return;

	auto& page = gallery.m_color;
	note(gallery, "Search", ui.keybind("search", "Search", page.m_search));
	ui.tooltip("Backspace or Delete alone removes it");

	s_ui_keybind_desc fixed;
	fixed.m_clearable = false;
	note(gallery, "Menu key", ui.keybind("menu", "Always set", page.m_menu, fixed));
	ui.tooltip("Can be changed, but not removed. Here Delete is a key like any other");

	ui.section("With a rule");
	s_ui_keybind_desc strict;
	strict.m_accept = accept_shortcut;
	strict.m_user = &page;
	const auto print = note(gallery, "Print", ui.keybind("strict", "Print", page.m_strict, strict));
	if (print.m_activated || print.m_committed || print.m_cancelled)
		page.m_refused = {};

	s_ui_label_desc desc;
	desc.m_wrap = true;
	desc.m_small = true;
	desc.m_color = ui_color::text_secondary;
	char text[128] = "Needs Ctrl or Alt. Try a letter alone: it is refused, and the field waits for the next one.";
	if (page.m_refused.m_key) {
		desc.m_color = ui_color::status_error;
		std::snprintf(text, sizeof(text), "%s was refused, because it would be in the way while you type. Add Ctrl or Alt.", shortcut_text(page.m_refused).m_text);
	}
	ui.label(text, desc);
}

void draw_colors(c_ui_context& ui, s_gallery& gallery) {
	auto columns = ui.columns(2);
	draw_color_fields(ui, gallery);
	draw_shortcuts(ui, gallery);
}
