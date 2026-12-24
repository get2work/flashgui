// menus, a popup with controls in it, and a dialog
#include "gallery.h"

#include <cstdio>

using namespace fgui;

static constexpr const char* layer_names[] = { "Foreground", "Drawing", "Notes", "Background" };

// false until it was confirmed
static bool draw_dialog(c_ui_context& ui, s_gallery& gallery) {
	s_ui_popup_desc modal;
	modal.m_modal = true;
	modal.m_width = 340.f;
	auto dialog = ui.popup("confirm", modal);
	if (!dialog)
		return false;

	s_ui_label_desc title;
	title.m_semibold = true;
	ui.label("Hide all layers?", title);
	s_ui_label_desc help;
	help.m_color = ui_color::text_secondary;
	help.m_wrap = true;
	ui.label("Nothing is deleted. You can show each layer again with its check box.", help);

	ui.space(8.f); // the answers are no more of the text
	auto row = ui.row("answers", { s_ui_track::flex(), s_ui_track::content(80.f), s_ui_track::content(80.f) });
	ui.space(0.f); // an empty cell
	if (note(gallery, "Cancel", ui.button("cancel", "Cancel")).m_activated)
		ui.close_popup();
	s_ui_button_desc primary;
	primary.m_primary = true;
	const auto hide = note(gallery, "Hide all", ui.button("hide", "Hide all", primary));
	if (hide.m_activated)
		ui.close_popup();
	return hide.m_activated;
}

// true: the last one was chosen
static bool draw_menu_items(c_ui_context& ui, s_gallery& gallery) {
	auto& page = gallery.m_popups;
	auto menu = ui.popup("menu");
	if (!menu)
		return false;

	s_ui_menu_item_desc grid, rulers, hide;
	grid.m_checked = page.m_grid;
	grid.m_shortcut = "Ctrl + G";
	rulers.m_checked = page.m_rulers;
	hide.m_shortcut = "Ctrl + H";
	if (note(gallery, "Grid", ui.menu_item("grid", "Grid", grid)).m_activated)
		page.m_grid = !page.m_grid;
	if (note(gallery, "Rulers", ui.menu_item("rulers", "Rulers", rulers)).m_activated)
		page.m_rulers = !page.m_rulers;
	{
		auto off = ui.disabled(true, "The clipboard is empty");
		ui.menu_item("paste", "Paste");
	}
	return note(gallery, "Hide all layers", ui.menu_item("hide", "Hide all layers..", hide)).m_activated;
}

static void draw_menu(c_ui_context& ui, s_gallery& gallery) {
	auto group = ui.group("menu", "Menu and dialog");
	if (!group)
		return;

	auto& page = gallery.m_popups;
	bool ask = false;
	if (auto row = ui.row("actions", { s_ui_track::flex(), s_ui_track::flex() })) {
		// opened and drawn in the row as well, right after its button. it takes no cell
		if (note(gallery, "Menu", ui.button("menu", "Open the menu")).m_activated)
			ui.open_popup("menu");
		ask = draw_menu_items(ui, gallery);
		ask |= note(gallery, "Dialog", ui.button("dialog", "Open the dialog")).m_activated;
	}
	if (ask) // outside of the menu, which is about to close
		ui.open_popup("confirm");
	if (draw_dialog(ui, gallery))
		page.m_layers.fill(false);
}

static void draw_context_menu(c_ui_context& ui, s_gallery& gallery) {
	auto group = ui.group("layers", "Menu of the right button");
	if (!group)
		return;

	auto& page = gallery.m_popups;
	s_ui_label_desc help;
	help.m_color = ui_color::text_secondary;
	help.m_wrap = true;
	ui.label("Click a layer with the right button, or press the menu key on it.", help);
	for (int i = 0; i < 4; ++i) {
		const auto layer = note(gallery, layer_names[i], ui.checkbox(i, layer_names[i], page.m_layers[i]));
		if (layer.m_context) {
			page.m_layer = i;
			ui.open_popup("layer");
		}
	}

	s_ui_popup_desc at_pointer;
	at_pointer.m_at_pointer = true;
	auto menu = ui.popup("layer", at_pointer);
	if (!menu)
		return;
	s_ui_menu_item_desc shown;
	shown.m_checked = page.m_layers[page.m_layer];
	if (note(gallery, "Visible", ui.menu_item("visible", "Visible", shown)).m_activated)
		page.m_layers[page.m_layer] = !page.m_layers[page.m_layer];
	if (note(gallery, "Only this one", ui.menu_item("only", "Only this one")).m_activated) {
		page.m_layers.fill(false);
		page.m_layers[page.m_layer] = true;
	}
}

static void draw_filter(c_ui_context& ui, s_gallery& gallery) {
	auto& page = gallery.m_popups;
	s_ui_popup_desc desc;
	desc.m_width = 320.f;
	auto popup = ui.popup("filter", desc);
	if (!popup)
		return;
	note(gallery, "Photos", ui.checkbox("photos", "Photos", page.m_photos));
	note(gallery, "Drawings", ui.checkbox("drawings", "Drawings", page.m_drawings));
	note(gallery, "Stars", ui.slider("least", "Stars", page.m_least, { 0, 5 }));
	note(gallery, "Order", ui.combo("order", "Order", page.m_order, { "Newest first", "Oldest first", "By name" })); // a popup of its own
	if (note(gallery, "Close", ui.button("close", "Close")).m_activated)
		ui.close_popup();
}

static void draw_free_popup(c_ui_context& ui, s_gallery& gallery) {
	s_ui_group_desc second;
	second.m_column = 1;
	auto group = ui.group("free", "Popup with controls", second);
	if (!group)
		return;

	auto& page = gallery.m_popups;
	char text[64];
	std::snprintf(text, sizeof(text), "%s, %d stars or more", page.m_photos && page.m_drawings ? "All pictures" : page.m_photos ? "Photos" : page.m_drawings ? "Drawings" : "No pictures", page.m_least);
	if (auto row = ui.row("shown", { s_ui_track::content(96.f), s_ui_track::flex() })) {
		if (note(gallery, "Filter", ui.button("filter", "Filter..")).m_activated)
			ui.open_popup("filter");
		draw_filter(ui, gallery);
		ui.label(text);
	}
}

void draw_popups(c_ui_context& ui, s_gallery& gallery) {
	auto columns = ui.columns(2);
	draw_menu(ui, gallery);
	draw_context_menu(ui, gallery);
	draw_free_popup(ui, gallery);
}
