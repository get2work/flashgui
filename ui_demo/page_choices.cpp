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

namespace {
	// a thousand volumes of a thousand pages. ordering by size exchanges the two digits in base 1000
	struct s_catalog {
		static constexpr int count = 1000000;
		s_ui_table_sort m_sort;
		double m_pitch;
		char m_text[32]{};

		int position(int index) const {
			if (m_sort.m_descending)
				index = count - 1 - index;
			return m_sort.m_column == 1 ? index % 1000 * 1000 + index / 1000 : index;
		}
	};
}

static void draw_catalog(c_ui_context& ui, s_gallery& gallery) {
	auto group = ui.group("catalog", "Export archive");
	if (!group)
		return;

	auto& page = gallery.m_choices;
	s_catalog catalog{ page.m_sort, ui.current_style().m_metrics.m_item };
	s_ui_table_source source{ catalog.count, &catalog };
	source.m_row_offset = [](void* user, int edge) {
		// leave more space between pairs of sheets
		return static_cast<s_catalog*>(user)->m_pitch * (edge - (edge % 2 ? 0.15 : 0.));
	};
	source.m_key = [](void* user, int row) { return static_cast<uint64_t>(static_cast<s_catalog*>(user)->position(row) + 1); };
	source.m_find = [](void* user, uint64_t key) {
		return key && key <= s_catalog::count ? static_cast<s_catalog*>(user)->position(static_cast<int>(key) - 1) : -1;
	};
	source.m_cell = [](void* user, int row, int column) -> std::string_view {
		auto& data = *static_cast<s_catalog*>(user);
		const int sheet = data.position(row);
		if (!column)
			std::snprintf(data.m_text, sizeof(data.m_text), "Sheet %06d.pdf", sheet + 1);
		else
			std::snprintf(data.m_text, sizeof(data.m_text), "%d KB", 20 + sheet % 1000);
		return data.m_text;
	};
	const s_ui_table_column columns[]{ { "File", 0.f, ui_align::start, true }, { "Size", 84.f, ui_align::end, true } };
	const auto result = ui.table("sheets", page.m_sheet, source, { columns, 2, 4, page.m_sort });
	if (result.m_request.m_column >= 0)
		page.m_sort = result.m_request;
	note(gallery, "Export archive", result);

	char summary[64];
	std::snprintf(summary, sizeof(summary), "Selected: Sheet %d of 1,000,000", static_cast<int>(page.m_sheet));
	ui.label(summary, { ui_color::text_secondary, ui_align::start, true });
}

void draw_choices(c_ui_context& ui, s_gallery& gallery) {
	auto columns = ui.columns(2);
	draw_lists(ui, gallery);
	draw_catalog(ui, gallery);
	draw_tabs(ui, gallery);
	draw_tree(ui, gallery);
}
