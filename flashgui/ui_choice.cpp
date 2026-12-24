#include "pch.h"
#include "ui_choice.h"
#include <cmath>

using namespace fgui;

namespace {
	constexpr float text_inset = 10.f; // of an entry. the scrollbar lies in it
	constexpr float arrow_width = 26.f; // of a combo, with the rim
	constexpr float label_part = 0.4f; // like a slider
	constexpr float list_padding = 1.f;
	constexpr size_t most_asked = 256; // entries whose widths are looked up, in every frame

	// upper and lower case are the same, as far as the fonts go
	char32_t folded(char32_t c) noexcept {
		return (c >= U'A' && c <= U'Z') || (c >= 0xc0 && c <= 0xde && c != 0xd7) ? c + 32 : c;
	}

	char32_t first_letter(std::string_view text) noexcept {
		if (text.empty())
			return 0;
		const auto lead = static_cast<uint8_t>(text[0]);
		if (lead < 0x80)
			return folded(lead);
		return (lead == 0xc2 || lead == 0xc3) && text.size() > 1 ? folded(static_cast<char32_t>((lead & 0x1f) << 6 | (static_cast<uint8_t>(text[1]) & 0x3f))) : 0;
	}

	float widest(s_ui_state& state, const c_ui_items& items, const s_ui_font& font) {
		float width = 0.f;
		for (size_t i = 0; i < (std::min)(items.size(), most_asked); ++i)
			width = (std::max)(width, state.measure(items[i], font).m_x);
		return width;
	}

	bool chosen(int index, int count) { return index >= 0 && index < count; }

	// the entry that a control changed to
	void commit(s_ui_result& result, int& index, int at) {
		result.m_changed = result.m_committed = at != index;
		index = at;
	}

	// a list in a scroll area. the area lies around the entries, the control over it
	struct s_list {
		uint64_t m_id = 0, m_area = 0;
		const c_ui_items& m_items;
		int m_count = 0;
		float m_pitch = 0.f, m_height = 0.f; // of a row, and of what is seen
		ui_item_look m_look = ui_item_look::list;
	};

	float offset_for(const s_list& list, int at, float offset) {
		const float top = static_cast<float>(at) * list.m_pitch;
		return (std::max)((std::min)(offset, top), top + list.m_pitch - list.m_height);
	}

	bool read_list(s_ui_state& state, const s_list& list, int& at) {
		const auto* const area = last_record(state, list.m_area);
		const s_ui_choice choice{ list.m_count, (std::max)(static_cast<int>(list.m_height / list.m_pitch) - 1, 1), false, &list.m_items, true };
		const int before = at;
		const bool picked = read_choice(state, list.m_id, choice, at, [&](s_pointf place) {
			const float row = std::floor((place.m_y + (area ? area->m_scrolled : 0.f)) / list.m_pitch);
			return row >= 0.f && row < static_cast<float>(list.m_count) ? static_cast<int>(row) : -1;
		}, [&](int row) { return list.m_items[static_cast<size_t>(row)]; });
		if (at != before)
			if (s_ui_entry* const entry = state.find(list.m_area))
				entry->m_values[0] = offset_for(list, at, entry->m_values[0]);
		return picked;
	}

	// inside of the area. hot: the highlight, if that is not the chosen one. it follows the pointer
	s_ui_item draw_list(s_ui_state& state, const s_list& list, const c_ui_key& key, const s_rectf& view, int index, int* hot) {
		auto& layout = state.m_layout;
		const bool touched = state.touch(list.m_id, ui_entry::item, key) != nullptr;
		const auto item = state.add_item(touched ? list.m_id : 0, ui_role::list, view, view);
		if (hot && item.m_id)
			state.m_records.back().m_keys |= keys_activate;

		const float top = layout.m_start;
		const s_ui_entry* const area = state.find(list.m_area);
		const float right = view.m_right - (area && state.overflows(*area, static_cast<float>(view.height())) ? state.missing_lane(text_inset, view.width() - text_inset) : 0.f);
		int under = -1;
		if (item.m_hovered) {
			const float row = std::floor((state.m_pointer.m_y - top) / list.m_pitch);
			under = row >= 0.f && row < static_cast<float>(list.m_count) ? static_cast<int>(row) : -1;
		}
		if (hot && under >= 0 && (state.m_pointer.m_x != state.m_last_pointer.m_x || state.m_pointer.m_y != state.m_last_pointer.m_y))
			*hot = under;

		const s_ui_font font{ state.m_style.m_metrics.m_text };
		const auto clip = layout.m_clip;
		if (item.m_visible && !clip.empty()) {
			const int first = (std::max)(static_cast<int>((clip.m_top - top) / list.m_pitch), 0);
			for (int i = first; i < list.m_count; ++i) {
				const float y = top + static_cast<float>(i) * list.m_pitch;
				if (y >= clip.m_bottom)
					break;

				const auto bounds = s_rectf::from_edges(view.m_left, y, right, y + list.m_pitch);
				const bool lit = hot ? i == *hot && (item.m_show_focus || i == under) : i == under;
				s_ui_paint face;
				face.m_part = ui_part::item;
				face.m_bounds = bounds;
				face.m_value = static_cast<float>(list.m_look);
				face.m_hover = lit ? 1.f : 0.f;
				face.m_press = i == under && item.m_active ? 1.f : 0.f;
				face.m_enabled = item.m_enabled;
				face.m_selected = i == index;
				state.paint(face);

				auto text = bounds;
				text.m_left += text_inset;
				text.m_right -= text_inset;
				// a cut one is told for the entry under the pointer, or for the chosen one with the focus
				const bool marked = hot ? i == *hot : i == index;
				const auto ink = !item.m_enabled ? ui_color::text_disabled : lit || i == index ? ui_color::text_primary : ui_color::text_secondary;
				state.draw_text(marked && !item.m_hovered ? item.m_id : 0, text, list.m_items[static_cast<size_t>(i)], font, ink, ui_align::start);
				if (hot && i == *hot)
					state.paint_focus(item, entry_ring(state, bounds, i == index));
			}
		}
		layout.m_cursor = top + static_cast<float>(list.m_count) * list.m_pitch;
		return item;
	}
}

int fgui::stepped_entry(const s_ui_choice& choice, int from, uint8_t key) noexcept {
	const int last = choice.m_count - 1, page = choice.m_page ? choice.m_page : choice.m_count;
	if (last < 0)
		return from;
	const bool none = !chosen(from, choice.m_count);
	switch (key) {
	case VK_LEFT:
	case VK_UP: return none ? last : from ? from - 1 : choice.m_wraps ? last : 0;
	case VK_RIGHT:
	case VK_DOWN: return none ? 0 : from < last ? from + 1 : choice.m_wraps ? 0 : last;
	case VK_PRIOR: return none ? last : (std::max)(from - page, 0);
	case VK_NEXT: return none ? 0 : page < last - from ? from + page : last;
	case VK_HOME: return 0;
	case VK_END: return last;
	default: return from;
	}
}

int fgui::lettered_entry(const s_ui_choice& choice, int from, char32_t letter) {
	letter = folded(letter);
	if (!choice.m_letters || letter <= U' ')
		return from;
	const int start = chosen(from, choice.m_count) ? from + 1 : 0;
	for (int i = 0; i < choice.m_count; ++i) {
		const int candidate = static_cast<int>((static_cast<int64_t>(start) + i) % choice.m_count);
		if (first_letter((*choice.m_letters)[static_cast<size_t>(candidate)]) == letter)
			return candidate;
	}
	return from;
}

// context ---------------------------------------------------------------------------------------------------------

s_ui_result c_ui_context::toggle(c_ui_key key, std::string_view label, bool& value) {
	auto& state = *m_state;
	if (!state.ready(key))
		return {};

	const auto& metrics = state.m_style.m_metrics;
	const s_ui_font font{ metrics.m_text };
	const float width = metrics.m_check * 1.75f;
	const auto row = state.place(state.row_height());
	if (state.asks_width())
		state.ask_width(state.measure(label, font).m_x + metrics.m_control_gap + width);
	auto knob = state.centred(row, metrics.m_check);
	knob.m_left = (std::max)(knob.m_right - width, knob.m_left);

	const auto item = state.add_item(key, ui_role::toggle, row, row);
	auto result = state.look_at(item);
	const auto count = state.activations(item);
	result.m_activated = count != 0;
	if (count % 2) {
		value = !value;
		result.m_changed = result.m_committed = true;
	}
	if (!item.m_visible)
		return result;

	s_ui_paint part;
	part.m_enabled = item.m_enabled;
	if (item.m_hovered) {
		part.m_part = ui_part::row_hover;
		part.m_bounds = row;
		part.m_hover = 1.f;
		state.paint(part);
	}
	part.m_part = ui_part::toggle;
	part.m_bounds = knob;
	part.m_value = value ? 1.f : 0.f;
	part.m_hover = item.m_hover;
	part.m_press = item.m_press;
	state.paint(part);

	auto text = row;
	text.m_right = knob.m_left - metrics.m_control_gap;
	state.draw_text(item.m_id, text, label, font, item.m_enabled ? ui_color::text_primary : ui_color::text_disabled, ui_align::start);
	if (item.m_show_focus) {
		s_ui_paint ring;
		ring.m_part = ui_part::focus;
		ring.m_bounds = knob;
		ring.m_value = 1.f;
		state.paint(ring);
	}
	return result;
}

s_ui_result c_ui_context::radio(c_ui_key key, int& index, const c_ui_items& items) {
	auto& state = *m_state;
	if (!state.ready(key))
		return {};

	const auto& metrics = state.m_style.m_metrics;
	const s_ui_font font{ metrics.m_text };
	const int count = entry_count(items.size());
	const float line = state.row_height(), pitch = line + metrics.m_row_gap;
	const auto bounds = state.place((std::max)(static_cast<float>(count) * pitch - metrics.m_row_gap, line));
	if (state.asks_width())
		state.ask_width(widest(state, items, font) + metrics.m_control_gap + metrics.m_check);

	int at = index;
	const auto entry_at = [&](float y) {
		const float row = std::floor(y / pitch);
		return row >= 0.f && row < static_cast<float>(count) ? static_cast<int>(row) : -1;
	};
	const uint64_t id = key.hash(state.m_scope_id);
	const bool first = !state.called(id); // a second one with this key does not react
	const bool picked = first && read_choice(state, id, { count, 0, true }, at, [&](s_pointf place) { return entry_at(place.m_y); }, [&](int row) { return items[static_cast<size_t>(row)]; });
	const auto item = state.add_item(key, ui_role::radio_group, bounds, bounds);
	auto result = state.look_at(item);
	result.m_activated = picked;
	commit(result, index, at);
	if (!item.m_visible)
		return result;

	const int under = item.m_hovered ? entry_at(state.m_pointer.m_y - bounds.m_top) : -1;
	const int marked = chosen(index, count) ? index : 0; // where the keys start, for the ring
	for (int i = 0; i < count; ++i) {
		const float top = bounds.m_top + static_cast<float>(i) * pitch;
		const auto row = s_rectf::from_edges(bounds.m_left, top, bounds.m_right, top + line);
		if (!state.visible(row))
			continue;
		auto circle = state.centred(row, metrics.m_check);
		circle.m_left = (std::max)(circle.m_right - metrics.m_check, circle.m_left);

		s_ui_paint part;
		part.m_enabled = item.m_enabled;
		if (i == under) {
			part.m_part = ui_part::row_hover;
			part.m_bounds = row;
			part.m_hover = 1.f;
			state.paint(part);
		}
		part.m_part = ui_part::radio;
		part.m_bounds = circle;
		part.m_value = i == index ? 1.f : 0.f;
		part.m_hover = i == under ? item.m_hover : 0.f;
		part.m_press = i == under ? item.m_press : 0.f;
		state.paint(part);

		auto text = row;
		text.m_right = circle.m_left - metrics.m_control_gap;
		state.draw_text(i == marked && !item.m_hovered ? item.m_id : 0, text, items[static_cast<size_t>(i)], font, item.m_enabled ? ui_color::text_primary : ui_color::text_disabled, ui_align::start);
		if (i == marked && item.m_show_focus) {
			s_ui_paint ring;
			ring.m_part = ui_part::focus;
			ring.m_bounds = circle;
			ring.m_value = 1.f;
			state.paint(ring);
		}
	}
	return result;
}

s_ui_result c_ui_context::list_box(c_ui_key key, int& index, const c_ui_items& items, int visible_rows) {
	auto& state = *m_state;
	if (!state.ready(key))
		return {};

	const auto& metrics = state.m_style.m_metrics;
	const uint64_t id = key.hash(state.m_scope_id);
	const float inset = state.snap(metrics.m_border + list_padding); // the same at both sides
	s_list list{ id, piece_id(id, ui_piece::body), items, entry_count(items.size()), metrics.m_item };
	list.m_height = static_cast<float>((std::max)(visible_rows, 1)) * list.m_pitch;
	const float height = list.m_height + 2.f * inset;
	const auto bounds = state.centred(state.place(height + 2.f * metrics.m_focus), height); // with room for its ring, like a row
	if (state.asks_width())
		state.ask_width(widest(state, items, { metrics.m_text }) + 2.f * (text_inset + inset) + state.missing_lane(text_inset));
	const auto view = s_rectf::from_edges(bounds.m_left + inset, bounds.m_top + inset, (std::max)(bounds.m_right - inset, bounds.m_left + inset), bounds.m_bottom - inset);

	const bool first = !state.called(id); // a second one with this key does not react
	int at = index;
	const bool picked = first && read_list(state, list, at);
	if (first && !state.find(list.m_area)) {
		// a new one starts where the chosen entry is, and knows its height
		if (s_ui_entry* const area = state.touch(list.m_area, ui_entry::scroll, key)) {
			area->m_frame = state.m_frame - 1;
			area->m_values[1] = static_cast<float>(list.m_count) * list.m_pitch;
			area->m_flags |= entry_measured;
			if (chosen(index, list.m_count))
				area->m_values[0] = offset_for(list, index, 0.f);
		}
	}
	s_ui_result result;
	commit(result, index, at);

	s_ui_paint face;
	face.m_part = ui_part::list;
	face.m_bounds = bounds;
	face.m_enabled = !state.m_disabled;
	if (state.visible(bounds))
		state.paint(face);

	s_ui_open_scope* const scope = state.open(ui_scope::scroll);
	if (!scope) {
		state.report(ui_problem::entries_full, id, key);
		return result;
	}
	s_ui_item item;
	{
		const auto opened = state.hand_out();
		if (first) {
			scope->m_id = state.begin_scroll(list.m_area, key, view, 0.f, view.m_right - text_inset) ? list.m_area : 0;
			scope->m_has_clip = true;
		} else {
			state.m_renderer->push_clip_rect_f(view);
			scope->m_has_clip = true;
			state.m_layout.m_start = view.m_top;
		}
		item = draw_list(state, list, key, view, index, nullptr);
	}
	state.m_layout.m_named = item.m_id;
	state.m_layout.m_named_bounds = bounds;
	const auto look = state.look_at(item);
	result.m_activated = picked;
	result.m_context = look.m_context;
	result.m_hovered = look.m_hovered;
	result.m_focused = look.m_focused;
	if (state.visible(bounds))
		state.paint_focus(item, bounds);
	return result;
}

s_ui_result c_ui_context::combo(c_ui_key key, std::string_view label, int& index, const c_ui_items& items) {
	auto& state = *m_state;
	if (!state.ready(key))
		return {};

	const auto& metrics = state.m_style.m_metrics;
	const s_ui_font font{ metrics.m_text };
	const int count = entry_count(items.size());
	const float line = (std::max)(state.row_height(), metrics.m_combo + 2.f * metrics.m_focus);
	const auto row = state.place(line);
	const float width = static_cast<float>(row.width());
	if (state.asks_width())
		state.ask_width((label.empty() ? 0.f : state.measure(label, font).m_x + metrics.m_control_gap) + widest(state, items, font) + metrics.m_control_padding + arrow_width);

	auto text = row, field = state.centred(row, metrics.m_combo);
	if (label.empty()) {
		text = {};
	} else if (width >= metrics.m_inline_min) {
		field.m_left += width * label_part;
		text.m_right = field.m_left - metrics.m_control_gap;
	} else {
		field = state.place_under(text, state.label_line(), metrics.m_combo);
	}

	const auto item = state.add_item(key, ui_role::combo, field, field);
	state.m_layout.m_named_bounds = s_rectf::from_edges(row.m_left, row.m_top, row.m_right, field.m_bottom);
	auto result = state.look_at(item);
	auto opens = state.activations(item);
	if (state.m_has_owned && item.m_id && item.m_enabled)
		for (const auto& event : state.m_events)
			opens += event.m_owner == item.m_id && event.m_input.m_type == input_event_type::key_down && event.m_input.m_key == VK_DOWN && !event.m_input.m_repeat;
	result.m_activated = opens != 0;

	const uint64_t popup_id = piece_id(item.m_id, ui_piece::popup);
	s_ui_popup* popup = item.m_id ? find_popup(state, popup_id) : nullptr;
	if (opens && (!popup || popup->m_closing)) {
		if (s_ui_entry* const entry = state.find(item.m_id))
			entry->m_values[0] = static_cast<float>(chosen(index, count) ? index : -1);
		fgui::open_popup(state, popup_id, key, field);
		popup = find_popup(state, popup_id);
	}

	if (popup) {
		const auto depth = static_cast<uint32_t>(popup - state.m_popups.m_open);
		if (!item.m_enabled)
			close_popups(state, depth);
		int hot = static_cast<int>(state.find(item.m_id)->m_values[0]);
		s_list list{ piece_id(popup_id, ui_piece::value), piece_id(popup_id, ui_piece::body), items, count, metrics.m_item };
		list.m_look = ui_item_look::menu;
		s_ui_popup_frame frame;
		frame.m_width = state.snap(field.m_right) - state.snap(field.m_left); // both edges below those of the field
		frame.m_height = static_cast<float>((std::max)(count, 1)) * list.m_pitch;
		frame.m_shown = (std::max)(std::floor(metrics.m_popup_items), 1.f) * list.m_pitch;
		frame.m_padding = list_padding;
		frame.m_beside = text_inset;
		list.m_height = popup->m_drawn ? static_cast<float>(popup->m_view.height()) : (std::min)(frame.m_height, frame.m_shown);
		if (hot >= 0)
			frame.m_scrolled = offset_for(list, hot, 0.f);

		popup->m_anchor = field; // the window can be moved by its owner
		const bool picked = read_list(state, list, hot);
		if (auto opened = begin_popup(state, popup_id, key, frame))
			draw_list(state, list, key, popup->m_view, index, &hot);
		if (s_ui_entry* const entry = state.find(item.m_id))
			entry->m_values[0] = static_cast<float>(hot);
		if (picked) {
			close_popups(state, depth);
			commit(result, index, hot);
			// a key after it is one for the closed combo. a press was aimed at the list that is gone
			for (auto& event : state.m_delayed)
				if (event.m_owner == list.m_id)
					event.m_owner = event.m_input.m_type == input_event_type::key_down ? item.m_id : ui_used;
		} else {
			result.m_cancelled = popup->m_closing;
		}
	}
	if (!state.visible(state.m_layout.m_named_bounds))
		return result;

	const auto ink = item.m_enabled ? ui_color::text_primary : ui_color::text_disabled;
	s_ui_paint face;
	face.m_part = ui_part::field;
	face.m_bounds = field;
	face.m_inner = s_rectf::from_edges(field.m_left + metrics.m_control_padding, field.m_top, (std::max)(field.m_right - arrow_width, field.m_left + metrics.m_control_padding), field.m_bottom);
	face.m_hover = item.m_hover;
	face.m_press = item.m_press;
	face.m_enabled = item.m_enabled;
	face.m_selected = popup && !popup->m_closing;
	state.paint(face);
	if (chosen(index, count))
		state.draw_text(item.m_id, face.m_inner, items[static_cast<size_t>(index)], font, ink, ui_align::start);
	state.draw_text(item.m_id, text, label, font, ink, ui_align::start);
	state.paint_focus(item, field);
	return result;
}
