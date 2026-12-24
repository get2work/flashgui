// how rows, columns, groups and areas share the room
#include "gallery.h"

#include <flashgui/renderer.h>

#include <algorithm>
#include <cstdio>

using namespace fgui;

static void draw_rows(c_ui_context& ui, s_gallery& gallery) {
	auto group = ui.group("rows", "Rows");
	if (!group)
		return;

	auto& page = gallery.m_layout;
	// further children continue in the next line, in the same cells
	if (auto row = ui.row("tracks", { s_ui_track::fixed(72.f), s_ui_track::flex(), s_ui_track::content() })) {
		note(gallery, "Fixed", ui.button("fixed", "Fixed"));
		note(gallery, "Flexible", ui.button("flexible", "Takes the rest"));
		note(gallery, "Content", ui.button("content", "As its text"));
		note(gallery, "Fixed 2", ui.button("fixed_2", "Fixed"));
		note(gallery, "Flexible 2", ui.button("flexible_2", "Takes the rest"));
		note(gallery, "Content 2", ui.button("content_2", "Short"));
	}

	s_ui_result guides;
	if (auto row = ui.check_row("guides", "Guides every", page.m_guides, { s_ui_track::fixed(120.f) }, &guides)) {
		auto off = ui.disabled(!page.m_guides, "Turn on the guides first");
		note(gallery, "Guide distance", ui.stepper("distance", {}, page.m_guide_distance, { 4, 64, 4, " px" }));
	}
	note(gallery, "Guides", guides);

	ui.section("Extra space");
	note(gallery, "Space", ui.slider("space", "Space", page.m_space, { 0.f, 48.f, 4.f, " px" }));
	note(gallery, "Above", ui.button("above", "Above"));
	ui.space(page.m_space);
	note(gallery, "Below", ui.button("below", "Below"));
}

static void draw_nested(c_ui_context& ui, s_gallery& gallery) {
	auto group = ui.group("nested", "Groups in a group");
	if (!group)
		return;

	auto& page = gallery.m_layout;
	if (auto inner = ui.group("open", "Open at first"))
		note(gallery, "First tag", ui.checkbox("first", "First tag", page.m_tags[0]));
	s_ui_group_desc closed;
	closed.m_open = false;
	if (auto inner = ui.group("closed", "Closed at first", closed))
		note(gallery, "Second tag", ui.checkbox("second", "Second tag", page.m_tags[1]));
	s_ui_group_desc fixed;
	fixed.m_collapsible = false;
	if (auto inner = ui.group("fixed", "Cannot be closed", fixed))
		note(gallery, "Third tag", ui.checkbox("third", "Third tag", page.m_tags[2]));
}

static void draw_areas(c_ui_context& ui, s_gallery& gallery) {
	s_ui_group_desc second;
	second.m_column = 1;
	auto group = ui.group("areas", "Scroll areas", second);
	if (!group)
		return;

	auto& page = gallery.m_layout;
	char text[32];
	if (auto area = ui.scroll_area("tags", 124.f))
		for (size_t i = 0; i < page.m_tags.size(); ++i) {
			std::snprintf(text, sizeof(text), "Tag %zu", i + 1);
			note(gallery, "Tag", ui.checkbox(i, text, page.m_tags[i]));
		}

	ui.section("60 layers");
	if (note(gallery, "Reverse", ui.button("reverse", "Reverse the order")).m_activated)
		std::reverse(page.m_layers.begin(), page.m_layers.end());
	if (auto area = ui.scroll_area("layers", 188.f))
		for (const int layer : page.m_layers) {
			// the key belongs to the layer, not to its place, so focus and state move along with it
			bool visible = page.m_visible[layer];
			std::snprintf(text, sizeof(text), "Layer %d", layer + 1);
			if (note(gallery, "Layer", ui.checkbox(layer, text, visible)).m_changed)
				page.m_visible[layer] = visible;
		}
}

static void draw_window_group(c_ui_context& ui, s_gallery& gallery) {
	s_ui_group_desc second;
	second.m_column = 1;
	auto group = ui.group("window", "Window", second);
	if (!group)
		return;

	s_ui_label_desc desc;
	desc.m_color = ui_color::text_secondary;
	desc.m_wrap = true;
	ui.label("It starts narrow, with the controls below their labels. Pull its lower right corner to give it more room.", desc);
	auto& page = gallery.m_layout;
	note(gallery, "Show the window", ui.checkbox("show", "Show the window", page.m_window_open));
	if (page.m_window_open && page.m_window.empty()) {
		// all of it in sight at first, from then on the user moves it
		const auto target = ui.renderer().target_size();
		const s_pointf size(280.f, (std::min)(460.f, target.m_y - 40.f));
		page.m_window = s_rectf::from_extent({ (std::min)(240.f, target.m_x - size.m_x - 20.f), (std::min)(90.f, target.m_y - size.m_y - 20.f) }, size);
	}
}

void draw_narrow_window(c_ui_context& ui, s_gallery& gallery) {
	auto& page = gallery.m_layout;
	s_ui_window_desc desc;
	desc.m_placement = &page.m_window;
	desc.m_open = &page.m_window_open;
	auto window = ui.window("narrow", "Page setup", desc);
	if (!window)
		return;

	auto columns = ui.columns(2);
	if (auto group = ui.group("document", "Document")) {
		note(gallery, "Title", ui.text_field("title", "Title", page.m_title));
		note(gallery, "Unit", ui.combo("unit", "Unit", page.m_unit, { "Millimeters", "Inches", "Points" }));
		note(gallery, "Width", ui.slider("width", "Width", page.m_width, { 10.f, 100.f, 1.f, " %" }));
	}
	s_ui_group_desc second;
	second.m_column = 1;
	if (auto group = ui.group("print", "Print", second)) {
		note(gallery, "Copies", ui.stepper("copies", "Copies", page.m_copies, { 1, 99 }));
		note(gallery, "Margin", ui.slider("margin", "Margin", page.m_margin, { 0.f, 50.f, 1.f, " mm" }));
	}
}

void draw_layout(c_ui_context& ui, s_gallery& gallery) {
	auto& page = gallery.m_layout;
	if (page.m_layers.empty())
		for (int i = 0; i < 60; ++i) {
			page.m_layers.push_back(i);
			page.m_visible.push_back(i % 3 != 2);
		}

	auto columns = ui.columns(2);
	draw_rows(ui, gallery);
	draw_nested(ui, gallery);
	draw_areas(ui, gallery);
	draw_window_group(ui, gallery);
}
