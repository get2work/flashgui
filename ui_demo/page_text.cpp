// text fields, and a search that filters while it is typed
#include "gallery.h"

#include <algorithm>
#include <cstdio>
#include <iterator>

using namespace fgui;

static constexpr std::string_view cities[] = {
	"Amsterdam", "Athens", "Barcelona", "Berlin", "Bern", "Brussels", "Copenhagen", "Dublin", "Edinburgh", "Hamburg", "Helsinki", "Lisbon",
	"London", "Madrid", "Milan", "Munich", "Oslo", "Paris", "Porto", "Prague", "Rome", "Stockholm", "Vienna", "Zurich",
};

static void draw_fields(c_ui_context& ui, s_gallery& gallery) {
	auto group = ui.group("fields", "Fields");
	if (!group)
		return;

	auto& page = gallery.m_text;
	note(gallery, "Name", ui.text_field("name", "Name", page.m_name));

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
	draw_search(ui, gallery);
}
