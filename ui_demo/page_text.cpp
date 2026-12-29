// text fields, a shaped sample and a search that filters as you type
#include "gallery.h"

#include <flashgui/renderer.h>
#include <flashgui/text_layout.h>

#include <algorithm>
#include <cstdio>
#include <iterator>
#include <new>

using namespace fgui;

static constexpr std::string_view cities[] = {
	"Amsterdam", "Athens", "Barcelona", "Berlin", "Bern", "Brussels", "Copenhagen", "Dublin", "Edinburgh", "Hamburg", "Helsinki", "Lisbon",
	"London", "Madrid", "Milan", "Munich", "Oslo", "Paris", "Porto", "Prague", "Rome", "Stockholm", "Vienna", "Zurich",
};

static void draw_hint(c_ui_context& ui, std::string_view text) {
	s_ui_label_desc hint;
	hint.m_small = true;
	hint.m_wrap = true;
	hint.m_color = ui_color::text_muted;
	ui.label(text, hint);
}

static void draw_fields(c_ui_context& ui, s_gallery& gallery) {
	auto group = ui.group("fields", "Fields");
	if (!group)
		return;

	auto& page = gallery.m_text;
	note(gallery, "Name", ui.text_field("name", "Name", page.m_name));
	draw_hint(ui, "Edit the name, then try Ctrl+Z to undo and Ctrl+Y to redo.");

	s_ui_text_field_desc mail;
	mail.m_hint = "name@example.org";
	if (!page.m_mail.empty() && page.m_mail.find('@') == std::string::npos)
		mail.m_error = "An address has an @.";
	note(gallery, "Mail", ui.text_field("mail", "Mail", page.m_mail, mail));

	s_ui_text_field_desc code;
	code.m_hint = "At most 8 letters";
	code.m_max_bytes = 8;
	note(gallery, "Short code", ui.text_field("code", "Short code", page.m_code, code));

	s_ui_text_field_desc password;
	password.m_password = true;
	password.m_hint = "Sample only";
	note(gallery, "Password", ui.text_field("password", "Password", page.m_password, password));

	auto off = ui.disabled(true, "The serial number cannot be changed");
	ui.text_field("serial", "Serial number", page.m_serial);
}

static void prepare_sample(c_renderer& renderer, s_text_sample& sample) {
	const float scale = renderer.dpi_scale();
	const bool live = renderer.is_valid(sample.m_image);
	if (sample.m_renderer == &renderer && sample.m_scale == scale && (live || !sample.m_image))
		return; // remember a failed upload too

	if (live)
		renderer.unload_image(sample.m_image);
	sample = {};
	sample.m_renderer = &renderer;
	sample.m_scale = scale;

	s_text_layout_options options;
	options.m_size = 18.f;
	const auto layout = c_text_layout::create("Cafe\u0301   ·   Καφε\u0301ς   ·   قهوة", options);
	s_text_bitmap bitmap;
	if (!layout || !layout->rasterize(bitmap, scale))
		return;

	try {
		sample.m_image = renderer.load_image(bitmap.m_rgba.data(), bitmap.m_width, bitmap.m_height);
	} catch (const std::bad_alloc&) {
		return;
	}
	sample.m_offset = { static_cast<float>(bitmap.m_left) / scale, static_cast<float>(bitmap.m_top) / scale };
	sample.m_size = { static_cast<float>(bitmap.m_width) / scale, static_cast<float>(bitmap.m_height) / scale };
}

static void draw_sample(c_ui_context& ui, s_text_sample& sample) {
	auto group = ui.group("shaping", "Shaped text");
	if (!group)
		return;

	prepare_sample(ui.renderer(), sample);
	if (!sample.m_image) {
		ui.label("Text sample unavailable", { ui_color::status_error });
		return;
	}

	const float height = (std::max)(ui.metrics().m_row, sample.m_size.m_y);
	const auto item = ui.item("coffee", ui_role::none, { 0.f, height });
	if (item.m_visible) {
		const float fit = (std::min)(1.f, static_cast<float>(item.m_bounds.width()) / sample.m_size.m_x);
		const s_pointf size(sample.m_size.m_x * fit, sample.m_size.m_y * fit);
		const float x = item.m_bounds.m_left + sample.m_offset.m_x * fit;
		const float y = item.m_bounds.m_top + (height - size.m_y) * 0.5f + sample.m_offset.m_y * fit;
		s_image_desc image;
		image.m_image = sample.m_image;
		image.m_bounds = s_rectf::from_extent({ x, y }, size);
		image.m_tint = ui.color(ui_color::text_primary);
		image.m_snap = pixel_snap::nearest;
		ui.renderer().draw_image_desc(image);
	}

	draw_hint(ui, "Coffee in French, Greek and Arabic, with combining accents and right-to-left text.");
}

static bool contains(std::string_view text, std::string_view part) {
	const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; };
	return std::search(text.begin(), text.end(), part.begin(), part.end(), [&](char a, char b) { return lower(a) == lower(b); }) != text.end();
}

static void draw_search(c_ui_context& ui, s_gallery& gallery) {
	s_ui_group_desc second;
	second.m_column = 1;
	auto group = ui.group("search", "Live search", second);
	if (!group)
		return;

	auto& page = gallery.m_text;
	s_ui_text_field_desc search;
	search.m_hint = "Search for a city";
	search.m_live = true; // writes with every key
	const auto typed = note(gallery, "Search", ui.text_field("search", {}, page.m_search, search));
	if (typed.m_changed || !page.m_searched) {
		page.m_searched = true;
		page.m_found.clear();
		std::copy_if(std::begin(cities), std::end(cities), std::back_inserter(page.m_found), [&](std::string_view city) { return contains(city, page.m_search); });
	}

	// the choice belongs to the city, its place in the list changes. -1 while it is filtered out
	const auto place = std::find(page.m_found.begin(), page.m_found.end(), page.m_city);
	int index = place == page.m_found.end() ? -1 : static_cast<int>(place - page.m_found.begin());
	if (note(gallery, "City", ui.list_box("cities", index, page.m_found, 8)).m_changed)
		page.m_city = page.m_found[index];

	char text[48];
	if (page.m_found.empty())
		std::snprintf(text, sizeof(text), "No city has this in its name");
	else
		std::snprintf(text, sizeof(text), "%zu of %zu cities", page.m_found.size(), std::size(cities));
	s_ui_label_desc desc;
	desc.m_color = ui_color::text_muted;
	desc.m_small = true;
	ui.label(text, desc);
}

void draw_text(c_ui_context& ui, s_gallery& gallery) {
	auto columns = ui.columns(2);
	draw_fields(ui, gallery);
	draw_sample(ui, gallery.m_text.m_sample);
	draw_search(ui, gallery);
}
