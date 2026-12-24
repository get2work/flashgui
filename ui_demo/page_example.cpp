// profiles for a display: a list with dialogs, the values of the chosen one, and saving
#include "gallery.h"

#include <flashgui/renderer.h>

#include <algorithm>
#include <cstdio>

using namespace fgui;

static void add_profile(s_example_page& page, const std::string& name) {
	s_profile profile;
	profile.m_id = page.m_next_id++;
	profile.m_name = name;
	page.m_profiles.push_back(profile);
	page.m_chosen = static_cast<int>(page.m_profiles.size()) - 1;
}

static void add_first_profiles(s_example_page& page) {
	for (const char* const name : { "Day", "Evening", "Presentation" })
		add_profile(page, name);
	auto& evening = page.m_profiles[1];
	evening.m_brightness = 45.f;
	evening.m_tinted = true;
	evening.m_shortcut = { VK_F9, modifier_ctrl };
	page.m_chosen = 1;
	page.m_saved = page.m_profiles;
}

// dialogs ---------------------------------------------------------------------------------------------------------

static bool good_name(const s_example_page& page) {
	const auto& profiles = page.m_profiles;
	const auto same = std::find_if(profiles.begin(), profiles.end(), [&](const s_profile& profile) { return profile.m_name == page.m_name; });
	const bool itself = page.m_naming == profile_action::rename && same == profiles.begin() + page.m_chosen;
	return !page.m_name.empty() && (same == profiles.end() || itself);
}

static void take_name(s_example_page& page) {
	if (page.m_naming == profile_action::add) {
		add_profile(page, page.m_name);
	} else if (page.m_naming == profile_action::duplicate) {
		auto copy = page.m_profiles[page.m_chosen];
		add_profile(page, page.m_name);
		copy.m_id = page.m_profiles.back().m_id;
		copy.m_name = page.m_name;
		copy.m_shortcut = {}; // one shortcut cannot switch to two of them
		page.m_profiles.back() = copy;
	} else {
		page.m_profiles[page.m_chosen].m_name = page.m_name;
	}
	page.m_edited = true;
}

static void draw_name_dialog(c_ui_context& ui, s_gallery& gallery) {
	auto& page = gallery.m_example;
	s_ui_popup_desc modal;
	modal.m_modal = true;
	modal.m_width = 340.f;
	auto dialog = ui.popup("name", modal);
	if (!dialog)
		return;

	const char *heading = "New profile", *answer = "Add";
	if (page.m_naming == profile_action::rename) {
		heading = "Rename the profile";
		answer = "Rename";
	} else if (page.m_naming == profile_action::duplicate) {
		heading = "Duplicate the profile";
		answer = "Duplicate";
	}
	s_ui_label_desc title;
	title.m_semibold = true;
	ui.label(heading, title);
	s_ui_text_field_desc name;
	name.m_hint = "Name";
	name.m_max_bytes = 24;
	name.m_live = true; // so the button knows at once whether there is a name
	if (!page.m_name.empty() && !good_name(page))
		name.m_error = "There is a profile with this name.";
	const auto typed = note(gallery, "Name", ui.text_field("name", {}, page.m_name, name));
	const bool good = good_name(page); // after the field, which can have changed it
	bool take = typed.m_activated && good; // Enter
	if (typed.m_cancelled) // Escape is for the field first, here it is for all of the dialog
		ui.close_popup();

	ui.space(8.f); // the answers are no more of the text
	auto row = ui.row("answers", { s_ui_track::flex(), s_ui_track::content(80.f), s_ui_track::content(80.f) });
	ui.space(0.f); // an empty cell
	if (note(gallery, "Cancel", ui.button("cancel", "Cancel")).m_activated)
		ui.close_popup();

	auto off = ui.disabled(!good, "A profile needs a name of its own");
	s_ui_button_desc primary;
	primary.m_primary = true;
	take |= note(gallery, "Take the name", ui.button("take", answer, primary)).m_activated;
	if (take) {
		take_name(page);
		ui.close_popup();
	}
}

static void draw_delete_dialog(c_ui_context& ui, s_gallery& gallery) {
	auto& page = gallery.m_example;
	s_ui_popup_desc modal;
	modal.m_modal = true;
	modal.m_width = 340.f;
	auto dialog = ui.popup("delete", modal);
	if (!dialog)
		return;

	char text[80];
	std::snprintf(text, sizeof(text), "Delete \"%s\"?", page.m_profiles[page.m_chosen].m_name.c_str());
	s_ui_label_desc title;
	title.m_semibold = true;
	ui.label(text, title);
	s_ui_label_desc help;
	help.m_color = ui_color::text_secondary;
	help.m_wrap = true;
	ui.label("Until you save, Revert brings it back.", help);

	ui.space(8.f); // the answers are no more of the text
	auto row = ui.row("answers", { s_ui_track::flex(), s_ui_track::content(80.f), s_ui_track::content(80.f) });
	ui.space(0.f); // an empty cell
	if (note(gallery, "Cancel", ui.button("cancel", "Cancel")).m_activated)
		ui.close_popup();
	s_ui_button_desc primary;
	primary.m_primary = true;
	if (note(gallery, "Delete", ui.button("confirm", "Delete", primary)).m_activated) {
		page.m_profiles.erase(page.m_profiles.begin() + page.m_chosen);
		page.m_chosen = (std::min)(page.m_chosen, static_cast<int>(page.m_profiles.size()) - 1);
		page.m_edited = true;
		ui.close_popup();
	}
}

// groups ----------------------------------------------------------------------------------------------------------

static profile_action draw_profile_menu(c_ui_context& ui, s_gallery& gallery) {
	s_ui_popup_desc at_pointer;
	at_pointer.m_at_pointer = true;
	auto menu = ui.popup("menu", at_pointer);
	if (!menu)
		return profile_action::none;

	auto action = profile_action::none;
	if (note(gallery, "Rename", ui.menu_item("rename", "Rename..")).m_activated)
		action = profile_action::rename;
	if (note(gallery, "Duplicate", ui.menu_item("duplicate", "Duplicate..")).m_activated)
		action = profile_action::duplicate;
	auto last = ui.disabled(gallery.m_example.m_profiles.size() == 1, "One profile has to stay");
	if (note(gallery, "Delete", ui.menu_item("delete", "Delete..")).m_activated)
		action = profile_action::remove;
	return action;
}

static void draw_profiles(c_ui_context& ui, s_gallery& gallery) {
	auto group = ui.group("profiles", "Profiles");
	if (!group)
		return;

	auto& page = gallery.m_example;
	// the right button has chosen the row already, so the menu is about m_chosen
	if (note(gallery, "Profiles", ui.list_box("list", page.m_chosen, page.m_profiles, 5)).m_context)
		ui.open_popup("menu");
	auto action = draw_profile_menu(ui, gallery);
	if (auto row = ui.row("actions", { s_ui_track::flex(), s_ui_track::flex(), s_ui_track::flex() })) {
		if (note(gallery, "Add", ui.button("add", "Add..")).m_activated)
			action = profile_action::add;
		if (note(gallery, "Rename", ui.button("rename", "Rename..")).m_activated)
			action = profile_action::rename;
		auto last = ui.disabled(page.m_profiles.size() == 1, "One profile has to stay");
		if (note(gallery, "Delete", ui.button("delete", "Delete..")).m_activated)
			action = profile_action::remove;
	}

	// a popup is opened and drawn in the same scope, here that of the group
	if (action == profile_action::remove) {
		ui.open_popup("delete");
	} else if (action != profile_action::none) {
		page.m_naming = action;
		page.m_name = action == profile_action::rename ? page.m_profiles[page.m_chosen].m_name : std::string();
		ui.open_popup("name");
	}
	draw_name_dialog(ui, gallery);
	draw_delete_dialog(ui, gallery);
}

static void draw_profile(c_ui_context& ui, s_gallery& gallery) {
	auto& page = gallery.m_example;
	auto& profile = page.m_profiles[page.m_chosen];
	s_ui_group_desc second;
	second.m_column = 1;
	auto group = ui.group("profile", profile.m_name, second);
	if (!group)
		return;

	// every profile has controls of its own, so nothing that is held goes over to another one
	auto id = ui.push_id(profile.m_id);
	bool edited = false;
	edited |= note(gallery, "Display", ui.combo("display", "Display", profile.m_display, { "All displays", "Main display", "Second display" })).m_changed;
	edited |= note(gallery, "Brightness", ui.slider("brightness", "Brightness", profile.m_brightness, { 0.f, 100.f, 1.f, " %" })).m_changed;
	edited |= note(gallery, "Contrast", ui.slider("contrast", "Contrast", profile.m_contrast, { 0.f, 100.f, 1.f, " %" })).m_changed;
	edited |= note(gallery, "Fade", ui.stepper("fade", "Fade", profile.m_fade, { 0, 10, 1, " s" })).m_changed;

	s_ui_result tinted;
	if (auto row = ui.check_row("tint", "Tint", profile.m_tinted, { s_ui_track::content() }, &tinted)) {
		auto off = ui.disabled(!profile.m_tinted, "Turn on the tint first");
		edited |= note(gallery, "Tint color", ui.color_field("color", {}, profile.m_tint, false)).m_changed;
	}
	edited |= note(gallery, "Tint", tinted).m_changed;

	edited |= note(gallery, "Switch to it", ui.keybind("shortcut", "Switch to it", profile.m_shortcut)).m_changed;
	ui.tooltip("Recorded and shown here. Asking whether it is down is up to the program");
	page.m_edited |= edited;
}

// asking for a shortcut is up to the program. it leaves out what the ui took for itself, as while something is typed
// or behind a dialog
static bool pressed(c_ui_context& ui, s_ui_shortcut shortcut) {
	const auto& events = ui.renderer().input().events();
	for (size_t i = 0; i < events.m_count; ++i) {
		const auto& event = events.m_data[i];
		if (event.m_type == input_event_type::key_down && !event.m_repeat && event.m_key && event.m_key == shortcut.m_key && event.m_modifiers == shortcut.m_modifiers && !ui.event_used(i))
			return true;
	}
	return false;
}

static void draw_saving(c_ui_context& ui, s_gallery& gallery) {
	auto& page = gallery.m_example;
	auto group = ui.group("saving", "Changes");
	if (!group)
		return;

	if (auto row = ui.row("state", { s_ui_track::flex(), s_ui_track::content() })) {
		ui.label("State");
		if (page.m_edited)
			ui.badge("Not saved", ui_color::status_warning);
		else
			ui.badge("Saved", ui_color::status_success);
	}
	bool save = pressed(ui, page.m_save_key);
	note(gallery, "Save with", ui.keybind("save_key", "Save with", page.m_save_key));

	auto row = ui.row("actions", { s_ui_track::flex(), s_ui_track::flex() });
	{
		auto off = ui.disabled(!page.m_edited, "Nothing has changed");
		if (note(gallery, "Revert", ui.button("revert", "Revert")).m_activated) {
			page.m_profiles = page.m_saved;
			page.m_chosen = (std::min)(page.m_chosen, static_cast<int>(page.m_profiles.size()) - 1);
			page.m_edited = false;
		}
	}
	// never disabled: a press on it can be what ends the typing of a value, and before that nothing has changed
	s_ui_button_desc primary;
	primary.m_primary = true;
	save |= note(gallery, "Save", ui.button("save", "Save", primary)).m_activated;
	if (save) {
		page.m_saved = page.m_profiles;
		page.m_edited = false;
		char text[40];
		std::snprintf(text, sizeof(text), "%zu profiles are saved.", page.m_saved.size());
		ui.notify(ui_level::success, text);
	}
}

void draw_example(c_ui_context& ui, s_gallery& gallery) {
	if (gallery.m_example.m_profiles.empty())
		add_first_profiles(gallery.m_example);

	auto columns = ui.columns(2);
	draw_profiles(ui, gallery);
	draw_profile(ui, gallery);
	draw_saving(ui, gallery);
}
