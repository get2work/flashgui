#include "pch.h"
#include "ui_choice.h"
#include <cmath>

using namespace fgui;

namespace {
	constexpr float plate_inset = 6.f; // of a tab, at both sides
	constexpr float nav_text = 12.f;   // from the left edge to the icon or text
	constexpr float plate_gap = 1.f;   // above and below a navigation entry

	// as wide as in semibold, so that choosing one moves nothing
	float tab_width(s_ui_state& state, std::string_view text) {
		const auto& metrics = state.m_style.m_metrics;
		return std::ceil(state.measure(text, { metrics.m_text, 600 }).m_x + 2.f * (plate_inset + metrics.m_control_padding));
	}
}

s_ui_result c_ui_context::tabs(c_ui_key key, int& index, const c_ui_items& items) {
	auto& state = *m_state;
	if (!state.ready(key))
		return {};

	const auto& metrics = state.m_style.m_metrics;
	const int count = entry_count(items.size());
	const auto bounds = state.place(metrics.m_tab_bar);
	float wanted = 0.f;
	for (int i = 0; i < count; ++i)
		wanted += tab_width(state, items[static_cast<size_t>(i)]);
	state.ask_width(wanted);
	// too many: all of them get narrower, and cut their texts
	const float share = wanted > static_cast<float>(bounds.width()) ? static_cast<float>(bounds.width()) / wanted : 1.f;
	const auto entry_at = [&](float x) {
		for (int i = 0; i < count && x >= 0.f; ++i)
			if ((x -= tab_width(state, items[static_cast<size_t>(i)]) * share) < 0.f)
				return i;
		return -1;
	};

	const uint64_t id = key.hash(state.m_scope_id);
	const bool first = !state.called(id); // a second one with this key does not react
	int at = index;
	const bool picked = first && read_choice(state, id, { count }, at, [&](s_pointf place) { return entry_at(place.m_x); }, [&](int tab) { return items[static_cast<size_t>(tab)]; });
	auto hit = bounds;
	hit.m_right = (std::min)(bounds.m_right, bounds.m_left + wanted);
	const auto item = state.add_item(key, ui_role::tab_list, bounds, hit);
	auto result = state.look_at(item);
	result.m_activated = picked;
	result.m_changed = result.m_committed = at != index;
	index = at;
	if (!item.m_visible)
		return result;

	const int under = item.m_hovered ? entry_at(state.m_pointer.m_x - bounds.m_left) : -1;
	const int marked = index >= 0 && index < count ? index : 0; // where the keys start, for the ring
	const float plate = (std::min)(metrics.m_item, metrics.m_tab_bar);
	float left = bounds.m_left;
	for (int i = 0; i < count; ++i) {
		const auto text = items[static_cast<size_t>(i)];
		const float right = left + tab_width(state, text) * share;
		s_ui_paint face;
		face.m_part = ui_part::item;
		face.m_bounds = s_rectf::from_edges(left, bounds.m_top, right, bounds.m_bottom);
		face.m_inner = state.centred(face.m_bounds, plate);
		face.m_inner.m_left += plate_inset * share;
		face.m_inner.m_right -= plate_inset * share;
		face.m_value = static_cast<float>(ui_item_look::tab);
		face.m_hover = i == under ? item.m_hover : 0.f;
		face.m_press = i == under ? item.m_press : 0.f;
		face.m_enabled = item.m_enabled;
		face.m_selected = i == index;
		state.paint(face);

		const auto ink = !item.m_enabled ? ui_color::text_disabled : i == index || i == under ? ui_color::text_primary : ui_color::text_secondary;
		state.draw_text(i == marked && !item.m_hovered ? item.m_id : 0, face.m_inner, text, { metrics.m_text, static_cast<uint16_t>(i == index ? 600 : 400) }, ink, ui_align::center);
		if (i == marked)
			state.paint_focus(item, face.m_inner);
		left = right;
	}
	return result;
}

s_ui_result c_ui_context::nav_list(c_ui_key key, int& index, const s_ui_nav_item* items, size_t size) {
	auto& state = *m_state;
	if (!state.ready(key))
		return {};

	const auto& metrics = state.m_style.m_metrics;
	const int count = items ? entry_count(size) : 0;
	const float pitch = metrics.m_nav_item;
	const auto bounds = state.place((std::max)(static_cast<float>(count), 1.f) * pitch);
	// one icon moves all texts
	const bool icons = std::any_of(items, items + count, [](const s_ui_nav_item& entry) { return bool(entry.m_icon); });
	const float text_left = nav_text + (icons ? metrics.m_icon + metrics.m_control_gap : 0.f);
	if (state.asks_width()) {
		float widest = 0.f;
		for (int i = 0; i < count; ++i)
			widest = (std::max)(widest, state.measure(items[i].m_label, { metrics.m_text, 600 }).m_x);
		state.ask_width(text_left + widest + metrics.m_control_padding);
	}

	const auto entry_at = [&](float y) {
		const float row = std::floor(y / pitch);
		return row >= 0.f && row < static_cast<float>(count) ? static_cast<int>(row) : -1;
	};
	const uint64_t id = key.hash(state.m_scope_id);
	const bool first = !state.called(id); // a second one with this key does not react
	int at = index;
	const bool picked = first && read_choice(state, id, { count }, at, [&](s_pointf place) { return entry_at(place.m_y); }, [&](int row) { return items[row].m_label; });
	const auto item = state.add_item(key, ui_role::nav_list, bounds, bounds);
	auto result = state.look_at(item);
	result.m_activated = picked;
	result.m_changed = result.m_committed = at != index;
	index = at;
	if (!item.m_visible)
		return result;

	const int under = item.m_hovered ? entry_at(state.m_pointer.m_y - bounds.m_top) : -1;
	const int marked = index >= 0 && index < count ? index : 0; // where the keys start, for the ring
	for (int i = 0; i < count; ++i) {
		const float top = bounds.m_top + static_cast<float>(i) * pitch;
		s_ui_paint face;
		face.m_bounds = s_rectf::from_edges(bounds.m_left, top, bounds.m_right, top + pitch);
		if (!state.visible(face.m_bounds))
			continue;
		face.m_part = ui_part::item;
		face.m_value = static_cast<float>(ui_item_look::navigation);
		face.m_hover = i == under ? item.m_hover : 0.f;
		face.m_press = i == under ? item.m_press : 0.f;
		face.m_enabled = item.m_enabled;
		face.m_selected = i == index;
		state.paint(face);

		const bool lit = i == index || i == under;
		if (items[i].m_icon && state.m_renderer->is_valid(items[i].m_icon)) {
			auto cell = state.centred(face.m_bounds, metrics.m_icon);
			cell.m_left += nav_text;
			cell.m_right = cell.m_left + metrics.m_icon;
			const auto tint = !item.m_enabled ? ui_color::text_disabled : i == index ? ui_color::accent : lit ? ui_color::text_primary : ui_color::text_secondary;
			state.m_renderer->draw_image_desc({ items[i].m_icon, cell, state.m_style.m_theme[tint], pixel_snap::nearest });
		}
		auto text = face.m_bounds;
		text.m_left += text_left;
		text.m_right -= metrics.m_control_padding;
		const auto ink = !item.m_enabled ? ui_color::text_disabled : lit ? ui_color::text_primary : ui_color::text_secondary;
		state.draw_text(i == marked && !item.m_hovered ? item.m_id : 0, text, items[i].m_label, { metrics.m_text, static_cast<uint16_t>(i == index ? 600 : 400) }, ink, ui_align::start);
		if (i == marked)
			state.paint_focus(item, s_rectf::from_edges(bounds.m_left, top + plate_gap, bounds.m_right, top + pitch - plate_gap));
	}
	return result;
}

s_ui_result c_ui_context::tree_row(c_ui_key key, std::string_view label, const s_ui_tree_desc& desc) {
	auto& state = *m_state;
	if (!state.ready(key))
		return {};

	const auto& metrics = state.m_style.m_metrics;
	const s_ui_font font{ metrics.m_text };
	const float text_left = static_cast<float>((std::max)(desc.m_depth, 0) + 1) * metrics.m_tree_indent;
	const float note_width = desc.m_note.empty() ? 0.f : state.measure(desc.m_note, font).m_x + metrics.m_control_gap;
	const float box_width = desc.m_check ? metrics.m_check + metrics.m_control_gap : 0.f;
	// rows of a tree touch. a box is a record behind its row
	for (size_t i = state.m_records.size(); i-- > 0 && state.m_layout.m_named;)
		if (state.m_records[i].m_id == state.m_layout.m_named) {
			if (state.m_records[i].m_role == ui_role::tree_item)
				state.m_layout.m_gap = 0.f;
			break;
		}
	const auto row = state.place(state.row_height());
	if (state.asks_width())
		state.ask_width(text_left + state.measure(label, font).m_x + metrics.m_control_gap + note_width + box_width);

	const auto item = state.add_item(key, ui_role::tree_item, row, row);
	if (item.m_id)
		state.m_records.back().m_flags |= record_arrows;
	auto result = state.look_at(item);
	const bool leaf = !desc.m_open;
	uint32_t opens = 0, checks = 0;
	if (state.m_has_owned && item.m_id && item.m_enabled)
		for (const auto& event : state.m_events) {
			const auto& input = event.m_input;
			if (event.m_owner != item.m_id || input.m_button)
				continue;
			// the box of a leaf belongs to the whole row, else the row opens and space is for the box
			if (input.m_type == input_event_type::mouse_up && event.m_inside)
				++(leaf ? checks : opens);
			if (input.m_type != input_event_type::key_down || input.m_repeat)
				continue;
			if (input.m_key == VK_SPACE)
				++(leaf || desc.m_check ? checks : opens);
			else if (input.m_key == VK_RETURN)
				++(leaf ? checks : opens);
			else if ((input.m_key == VK_LEFT || input.m_key == VK_RIGHT) && !leaf)
				opens += (*desc.m_open != (opens % 2 != 0)) != (input.m_key == VK_RIGHT);
		}
	result.m_activated = opens || (leaf && !desc.m_check && checks);
	if (opens % 2) {
		*desc.m_open = !*desc.m_open;
		state.redraw_after(0.f);
	}

	if (item.m_visible) {
		s_ui_paint face;
		face.m_part = ui_part::item;
		face.m_bounds = row;
		face.m_value = static_cast<float>(ui_item_look::tree);
		face.m_value_end = !leaf && *desc.m_open ? 1.f : 0.f;
		face.m_hover = item.m_hovered ? 1.f : 0.f;
		face.m_enabled = item.m_enabled;
		if (!leaf) {
			face.m_inner = state.centred(row, metrics.m_icon);
			face.m_inner.m_left = row.m_left + text_left - metrics.m_tree_indent;
			face.m_inner.m_right = face.m_inner.m_left + metrics.m_icon;
		}
		state.paint(face);
	}

	float right = row.m_right;
	if (desc.m_check) {
		const auto before = *desc.m_check;
		for (uint32_t i = 0; i < checks; ++i)
			*desc.m_check = *desc.m_check == ui_check::on ? ui_check::off : ui_check::on;
		auto box = state.centred(row, metrics.m_check);
		box.m_left = (std::max)(box.m_right - metrics.m_check, box.m_left);
		right = box.m_left - metrics.m_control_gap;

		// a target of its own that never has the focus, the row has
		const uint64_t box_id = piece_id(item.m_id, ui_piece::value);
		const auto check = state.add_item(item.m_id && state.touch(box_id, ui_entry::item, key) ? box_id : 0, ui_role::checkbox, box, box);
		if (check.m_id) {
			auto& record = state.m_records.back();
			record.m_parent = item.m_id;
			record.m_keys = 0;
			record.m_flags &= ~record_tab_stop;
		}
		state.check_at(check, box, *desc.m_check);
		result.m_changed = result.m_committed = *desc.m_check != before;
		result.m_hovered |= check.m_hovered;
	}
	if (!item.m_visible)
		return result;

	auto text = s_rectf::from_edges(row.m_left + text_left, row.m_top, right, row.m_bottom);
	if (note_width > 0.f) {
		state.draw_text(item.m_id, text, desc.m_note, font, item.m_enabled ? ui_color::text_muted : ui_color::text_disabled, ui_align::end);
		text.m_right = (std::max)(text.m_right - note_width, text.m_left);
	}
	state.draw_text(item.m_id, text, label, font, item.m_enabled ? ui_color::text_primary : ui_color::text_disabled, ui_align::start);
	state.paint_focus(item, row);
	return result;
}
