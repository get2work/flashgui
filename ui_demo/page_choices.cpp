// one of several, and trees
#include "gallery.h"

#include <algorithm>
#include <cstdio>

using namespace fgui;

static constexpr const char* months[] = { "January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December" };
static constexpr const char* fonts[] = { "Arial", "Calibri", "Cambria", "Consolas", "Georgia", "Segoe UI", "Tahoma", "Times New Roman", "Verdana" };
static constexpr const char* recent_files[] = { "poster.png", "letter.txt", "map.svg" };

static void draw_lists(c_ui_context& ui, s_gallery& gallery) {
	auto group = ui.group("lists", "Combo and list");
	if (!group)
		return;

	auto& page = gallery.m_choices;
	note(gallery, "Mode", ui.combo("mode", "Mode", page.m_mode, { "Balanced", "Fast", "Precise" }));
	note(gallery, "Month", ui.combo("month", "Month", page.m_month, months));
	ui.section("Font");
	note(gallery, "Font", ui.list_box("font", page.m_font, fonts, 5));
}

static void draw_tabs(c_ui_context& ui, s_gallery& gallery) {
	s_ui_group_desc second;
	second.m_column = 1;
	auto group = ui.group("tabs", "Tabs", second);
	if (!group)
		return;

	auto& page = gallery.m_choices;
	note(gallery, "Tabs", ui.tabs("tabs", page.m_tab, { "Lines", "Edges", "About" }));
	switch (page.m_tab) {
	case 0:
		note(gallery, "Wrap long lines", ui.checkbox("wrap", "Wrap long lines", page.m_wrap));
		note(gallery, "Indent", ui.stepper("indent", "Indent", page.m_indent, { 0, 8 }));
		break;
	case 1:
		note(gallery, "Smooth edges", ui.checkbox("smooth", "Smooth edges", page.m_smooth));
		break;
	default:
		ui.label("The program draws only the page that is chosen.", { ui_color::text_secondary });
		break;
	}
}

static void draw_folder(c_ui_context& ui, s_gallery& gallery, s_folder& folder) {
	auto id = ui.push_id(folder.m_name);
	const auto checked = std::count(folder.m_checks.begin(), folder.m_checks.end(), ui_check::on);

	char text[16];
	std::snprintf(text, sizeof(text), "%d/%zu", static_cast<int>(checked), folder.m_checks.size());
	auto all = !checked ? ui_check::off : checked == static_cast<int>(folder.m_checks.size()) ? ui_check::on : ui_check::mixed;
	s_ui_tree_desc parent;
	parent.m_open = &folder.m_open;
	parent.m_check = &all;
	parent.m_note = text;
	if (note(gallery, folder.m_name, ui.tree_row("folder", folder.m_name, parent)).m_changed)
		folder.m_checks.fill(all);
	if (!folder.m_open)
		return;

	for (size_t i = 0; i < folder.m_files.size(); ++i) {
		s_ui_tree_desc leaf;
		leaf.m_depth = 1;
		leaf.m_check = &folder.m_checks[i];
		note(gallery, folder.m_files[i], ui.tree_row(i, folder.m_files[i], leaf));
	}
}

// without check boxes a click on a file is all there is
static void draw_recent(c_ui_context& ui, s_gallery& gallery) {
	auto id = ui.push_id("recent");
	bool& open = gallery.m_choices.m_recent_open;
	s_ui_tree_desc parent;
	parent.m_open = &open;
	note(gallery, "Recent files", ui.tree_row("folder", "Recent files", parent));
	if (!open)
		return;

	for (const char* const file : recent_files) {
		s_ui_tree_desc leaf;
		leaf.m_depth = 1;
		note(gallery, file, ui.tree_row(file, file, leaf)); // activated: open it
	}
}

static void draw_tree(c_ui_context& ui, s_gallery& gallery) {
	s_ui_group_desc second;
	second.m_column = 1;
	auto group = ui.group("tree", "Tree", second);
	if (!group)
		return;

	for (auto& folder : gallery.m_choices.m_folders)
		draw_folder(ui, gallery, folder);
	draw_recent(ui, gallery);
}

void draw_choices(c_ui_context& ui, s_gallery& gallery) {
	auto columns = ui.columns(2);
	draw_lists(ui, gallery);
	draw_tabs(ui, gallery);
	draw_tree(ui, gallery);
}
