#include "pch.h"
#include "ui_choice.h"
#include "text_units.h"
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

	bool starts_with(std::string_view text, std::u32string_view letters) noexcept {
		size_t i = 0;
		for (const auto letter : letters)
			if (i == text.size() || folded(detail::decode_utf8(text, i)) != letter)
				return false;
		return true;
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
		bool m_matched = false;

		// clamp before the cast: MSVC can convert even a discarded result, and INT_MAX rows round up in float
		int rows_in(float height) const noexcept {
			const double rows = (std::max)(0.f, height / m_pitch);
			return static_cast<int>((std::min)(rows, static_cast<double>(m_count)));
		}

		int row_at(float y) const noexcept {
			const int row = rows_in(y);
			return y >= 0.f && row < m_count ? row : -1;
		}
	};

	float offset_for(const s_list& list, int at, float offset) {
		const float top = static_cast<float>(at) * list.m_pitch;
		return (std::max)((std::min)(offset, top), top + list.m_pitch - list.m_height);
	}

	bool read_list(s_ui_state& state, s_list& list, int& at) {
		const auto* const area = last_record(state, list.m_area);
		s_ui_choice choice{ list.m_count, (std::max)(list.rows_in(list.m_height) - 1, 1), false, &list.m_items, true };
		auto& prefix = state.m_typeahead;
		if (state.m_config.m_typeahead) {
			choice.m_typeahead_match = &list.m_matched;
			if (prefix.m_id == list.m_id && (state.m_interrupted || state.m_disabled || prefix.m_frame != state.m_last_frame ||
				prefix.m_at != at || prefix.m_count != list.m_count))
				prefix = {};
		}
		if (state.m_exclusive.m_id == list.m_id)
			state.discard_input(list.m_id);
		const int before = at;
		const bool picked = read_choice(state, list.m_id, choice, at, [&](s_pointf place) {
			return list.row_at(place.m_y + (area ? area->m_scrolled : 0.f));
		}, [&](int row) { return list.m_items[static_cast<size_t>(row)]; });
		if (prefix.m_id == list.m_id) {
			if (picked || state.m_focus != list.m_id)
				prefix = {};
			else
				prefix.m_frame = state.m_frame;
		}
		if (list.m_matched && state.m_focus == list.m_id)
			state.m_focus_ring = true;
		if (at != before || list.m_matched)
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
		const int under = item.m_hovered ? list.row_at(state.m_pointer.m_y - top) : -1;
		if (!hot && list.m_matched && item.m_show_focus) {
			auto target = state.m_records.back();
			target.m_bounds.m_top = top + static_cast<float>(index) * list.m_pitch;
			target.m_bounds.m_bottom = target.m_bounds.m_top + list.m_pitch;
			state.reveal(state.m_records, target);
		}
		if (hot && !list.m_matched && under >= 0 && (state.m_pointer.m_x != state.m_last_pointer.m_x || state.m_pointer.m_y != state.m_last_pointer.m_y))
			*hot = under;

		const s_ui_font font{ state.m_style.m_metrics.m_text };
		const auto clip = layout.m_clip;
		if (item.m_visible && !clip.empty()) {
			const int first = list.rows_in(clip.m_top - top);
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

int fgui::lettered_entry(s_ui_state& state, uint64_t id, const s_ui_choice& choice, int from, const s_input_event& input) {
	const char32_t letter = folded(input.m_codepoint);
	if (!choice.m_letters || letter <= U' ' || (!choice.m_typeahead_match && letter > 0xff))
		return from;

	const auto& items = *choice.m_letters;
	auto& prefix = state.m_typeahead;
	std::u32string_view letters(&letter, 1);
	if (choice.m_typeahead_match) {
		if (prefix.m_id && (prefix.m_id != id || input.m_time - prefix.m_time >= std::chrono::milliseconds(750) ||
			!chosen(from, choice.m_count) || c_ui_key(items[static_cast<size_t>(from)]).hash(0) != prefix.m_row_name))
			prefix = {};
		if (prefix.m_size == std::size(prefix.m_letters))
			return from;
		// repeat a single initial to cycle. a longer prefix may have doubles
		const size_t length = prefix.m_size == 1 && prefix.m_letters[0] == letter ? 1 : prefix.m_size + 1;
		prefix.m_letters[length - 1] = letter;
		letters = { prefix.m_letters, length };
	}

	// an extension tries the current entry first
	const int start = chosen(from, choice.m_count) ? from + (letters.size() == 1) : 0;
	for (int i = 0; i < choice.m_count; ++i) {
		const int candidate = static_cast<int>((static_cast<int64_t>(start) + i) % choice.m_count);
		const auto text = items[static_cast<size_t>(candidate)];
		if (!starts_with(text, letters))
			continue;
		if (choice.m_typeahead_match) {
			*choice.m_typeahead_match = true;
			prefix.m_id = id;
			prefix.m_row_name = c_ui_key(text).hash(0);
			prefix.m_at = candidate;
			prefix.m_count = choice.m_count;
			prefix.m_time = input.m_time;
			prefix.m_size = letters.size();
		}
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
	const float line = state.row_height(), pitch = state.choice_metrics(ui_role::radio_group)->m_y;
	const auto bounds = state.place(count ? static_cast<float>(count - 1) * pitch + line : line);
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
	if (opens || (item.m_id && state.m_exclusive.m_id == item.m_id)) {
		// a former field can still own the keys, including Down
		if (const auto* drawn = last_record(state, item.m_id); !drawn || drawn->m_role != ui_role::combo) {
			state.discard_input(item.m_id);
			opens = 0;
		}
	}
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
		frame.m_shown = std::floor(metrics.m_popup_items) * list.m_pitch;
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

namespace {
	struct s_table_columns {
		float m_edges[ui_cell_limit + 1]{};

		bool arrange(s_ui_state& state, const s_ui_table_desc& desc, float left, float right) {
			if (!desc.m_columns || desc.m_count < 1 || desc.m_count > static_cast<int>(ui_cell_limit))
				return false;
			int flexible = 0;
			double fixed = 0.;
			for (int i = 0; i < desc.m_count; ++i) {
				const auto width = desc.m_columns[i].m_width;
				if (!(width >= 0.f && width <= 65536.f))
					return false;
				fixed += width;
				flexible += !width;
			}

			// leave flexible columns a share even when the fixed ones alone would fill the table
			const double available = right - left;
			const double each = flexible ? (std::max)((available - fixed) / flexible, 48.) : 0.;
			const double ratio = (std::min)(available / (fixed + flexible * each), 1.);
			double end = left;
			m_edges[0] = left;
			for (int i = 0; i < desc.m_count; ++i) {
				const auto width = desc.m_columns[i].m_width;
				end += (width ? width : each) * ratio;
				m_edges[i + 1] = std::clamp(state.snap(static_cast<float>(end)), m_edges[i], right);
			}
			return true;
		}

		s_rectf cell(const s_rectf& row, int column, float padding) const {
			return s_rectf::from_edges(m_edges[column] + padding, row.m_top, m_edges[column + 1] - padding, row.m_bottom);
		}
	};

	void table_header(s_ui_state& state, const c_ui_key& key, uint64_t id, const s_ui_table_desc& desc, const s_table_columns& columns,
		const s_rectf& row, bool blocked, s_ui_table_result& result) {
		const auto& metrics = state.m_style.m_metrics;
		const s_ui_font font{ metrics.m_text_small, 600 };
		for (int i = 0; i < desc.m_count; ++i) {
			const auto& column = desc.m_columns[i];
			const auto bounds = columns.cell(row, i, 0.f);
			const uint64_t header = c_ui_key(i).hash(piece_id(id, ui_piece::title));
			const bool owned = id && column.m_sortable && !bounds.empty() && state.touch(header, ui_entry::item, key);
			if (owned && blocked)
				state.discard_input(header);
			const auto item = state.add_item(owned ? header : 0, ui_role::button, bounds, bounds);
			const bool sorted = desc.m_sort.m_column == i;
			if (!blocked && state.activations(item)) {
				result.m_request = { i, sorted && !desc.m_sort.m_descending };
				state.redraw_after(0.f);
			}
			if (!item.m_visible)
				continue;

			s_ui_paint face;
			face.m_part = ui_part::item;
			face.m_value = static_cast<float>(ui_item_look::tab);
			face.m_bounds = bounds;
			face.m_inner = columns.cell(state.centred(bounds, static_cast<float>(bounds.height()) - 2.f * metrics.m_focus), i, metrics.m_focus);
			face.m_enabled = item.m_enabled;
			face.m_selected = sorted;
			face.m_hover = item.m_hover;
			face.m_press = item.m_press;
			state.paint(face);
			auto text = columns.cell(bounds, i, metrics.m_control_padding);
			const auto ink = !item.m_enabled ? ui_color::text_disabled : sorted || item.m_hovered ? ui_color::text_primary : ui_color::text_secondary;
			if (sorted && metrics.m_icon >= 10.f && text.width() >= metrics.m_icon) {
				auto mark = text;
				if (column.m_align == ui_align::end)
					mark.m_right = text.m_left += metrics.m_icon;
				else
					mark.m_left = text.m_right -= metrics.m_icon;
				s_ui_paint arrow;
				arrow.m_part = ui_part::sort_mark;
				arrow.m_bounds = mark;
				arrow.m_value = desc.m_sort.m_descending ? 1.f : 0.f;
				arrow.m_enabled = item.m_enabled;
				state.paint(arrow);
			}
			state.draw_text(item.m_id, text, column.m_label, font, ink, column.m_align);
			state.paint_focus(item, face.m_inner);
		}
	}

	// check the inverse as well. a deleted key or a stale lookup is never permission to choose its replacement
	struct s_table_rows {
		const s_ui_table_source& m_source;
		bool m_bad = false;
		double m_total = 0., m_pixel = 0.;

		bool variable() const { return m_source.m_row_offset != nullptr; }

		double offset(int edge) const { return m_source.m_row_offset(m_source.m_user, edge); }

		bool span(double height, int count = 1) const {
			if (!count)
				return height == 0.;
			// subtracting large cumulative offsets can cost a low bit of a one-pixel row
			return height > 0. && height + m_total * DBL_EPSILON >= count * m_pixel && height <= count * 65536.;
		}

		void measure(float scale) {
			if (!variable() || !m_source.m_count)
				return;
			m_pixel = 1. / scale;
			const int count = m_source.m_count;
			m_total = offset(count);
			if (offset(0) != 0. || !span(m_total, count) || !span(m_total - offset(count - 1))) {
				m_bad = true;
				m_total = 0.;
			}
		}

		struct s_range { double m_top, m_bottom; };

		s_range range(int index) {
			const double top = offset(index), bottom = offset(index + 1);
			if (span(top, index) && span(bottom - top) && span(m_total - bottom, m_source.m_count - index - 1))
				return { top, bottom };
			m_bad = true;
			return {};
		}

		// first edge in [1, count] not before the target, or count. check the bracket and the sampled row together
		template <typename fn>
		int lower(fn before) {
			int lo = 0, hi = m_source.m_count;
			double left = 0., right = m_total;
			while (!m_bad && hi - lo > 1) {
				const int mid = lo + (hi - lo) / 2;
				const auto edge = range(mid - 1);
				if (!span(edge.m_top - left, mid - 1 - lo) || !span(right - edge.m_bottom, hi - mid)) {
					m_bad = true;
					break;
				}
				if (before(edge.m_bottom)) {
					lo = mid;
					left = edge.m_bottom;
				} else {
					hi = mid;
					right = edge.m_bottom;
				}
			}
			return hi;
		}

		int page(int index, bool down, double height) {
			const auto row = range(index);
			if (down) {
				const double end = row.m_top + height;
				if (end >= m_total || index == m_source.m_count - 1)
					return m_source.m_count - 1;
				return (std::max)(index + 1, lower([&](double y) { return y <= end; }) - 2);
			}
			const double start = row.m_bottom - height;
			if (start <= 0. || !index)
				return 0;
			return (std::min)(index - 1, lower([&](double y) { return y < start; }));
		}

		int find(uint64_t key) {
			if (!key || !m_source.m_count)
				return -1;
			const int index = m_source.m_find(m_source.m_user, key);
			if (index == -1 || (index >= 0 && index < m_source.m_count && m_source.m_key(m_source.m_user, index) == key))
				return index;
			m_bad = true;
			return -1;
		}

		uint64_t key(int index) {
			const auto value = m_source.m_key(m_source.m_user, index);
			if (value && m_source.m_find(m_source.m_user, value) == index)
				return value;
			m_bad = true;
			return 0;
		}
	};

	bool read_table(s_ui_state& state, uint64_t id, s_table_rows& rows, int visible, double height, int& index, s_ui_table_result& result) {
		const s_ui_choice choice{ rows.m_source.m_count, (std::max)(visible - 1, 1) };
		bool reveal = false;
		for (const auto& event : state.m_events) {
			if (event.m_owner != id)
				continue;
			const auto& input = event.m_input;
			if (input.m_type == input_event_type::mouse_up && event.m_inside && event.m_row_name) {
				const int under = rows.find(event.m_row_name);
				if (under < 0)
					continue;
				index = under;
				result.m_context = input.m_button == 1;
				result.m_activated = !result.m_context;
			} else if (input.m_type == input_event_type::key_down) {
				if (input.m_key == VK_RETURN || input.m_key == VK_SPACE || input.m_key == VK_APPS) {
					if (input.m_repeat || index < 0)
						continue;
					result.m_context = input.m_key == VK_APPS;
					result.m_activated = !result.m_context;
				} else {
					if (input.m_key != VK_ESCAPE) {
						if (rows.variable() && index >= 0 && (input.m_key == VK_NEXT || input.m_key == VK_PRIOR))
							index = rows.page(index, input.m_key == VK_NEXT, height);
						else
							index = stepped_entry(choice, index, input.m_key);
						reveal = index >= 0;
					}
					continue;
				}
			} else {
				continue;
			}
			postpone(state, id, &event + 1, true);
			return true;
		}
		return reveal;
	}

	float table_edge(const s_ui_state& state, const s_ui_table_view& table, float origin, double edge) {
		// match layout snapping without losing a narrow row to the origin or a large scroll offset
		const double scale = state.m_scale;
		const double pixels = std::floor((edge - table.m_offset) * scale + 0.5 + 1. / 256.);
		return static_cast<float>((std::round(origin * scale) + pixels) / scale);
	}

	int variable_rows(s_ui_state& state, const s_ui_item& item, s_ui_table_view& table, s_table_rows& rows) {
		if (rows.m_bad)
			return 0;
		const int count = rows.m_source.m_count;
		const float origin = state.snap(item.m_bounds.m_top);
		const auto y = [&](double edge) { return table_edge(state, table, origin, edge); };
		const auto first_at = [&](float top) { return rows.lower([&](double edge) { return y(edge) <= top; }) - 1; };

		// anchor the body itself, not whichever part an enclosing scroll area exposes
		table.m_first = first_at(origin);
		if (rows.m_bad)
			return 0;
		const auto anchor = rows.range(table.m_first);
		table.m_anchor_top = anchor.m_top;
		table.m_anchor_height = anchor.m_bottom - anchor.m_top;
		table.m_inset = (std::max)(table.m_offset - anchor.m_top, 0.);
		table.m_anchor = rows.key(table.m_first);
		const float top = state.snap(state.m_layout.m_clip.m_top), bottom = state.snap(state.m_layout.m_clip.m_bottom);
		if (rows.m_bad || !item.m_visible || bottom <= top || y(rows.m_total) <= top)
			return 0;

		const int first = top > origin ? first_at(top) : table.m_first;
		if (first > 0) {
			rows.range(first - 1);
			rows.key(first - 1);
		}
		if (rows.m_bad)
			return 0;
		auto& hits = state.m_table_hits;
		table.m_begin = hits.size();
		double edge = first == table.m_first ? anchor.m_top : rows.range(first).m_top;
		float start = y(edge);
		if (first < table.m_first || start > top)
			rows.m_bad = true;
		for (int i = first; !rows.m_bad && i < count; ++i) {
			const double next = rows.offset(i + 1);
			if (!rows.span(next - edge) || !rows.span(rows.m_total - next, count - i - 1)) {
				rows.m_bad = true;
				break;
			}
			const float end = y(next);
			const auto key = i == table.m_first ? table.m_anchor : rows.key(i);
			if (end <= start || end <= top) {
				rows.m_bad = true;
				break;
			}
			if (start >= bottom) // checked one row beyond the clip
				break;
			if (i - first >= 4096) {
				rows.m_bad = true;
				break;
			}
			hits.push_back({ key, start, end });
			start = end;
			edge = next;
		}
		if (rows.m_bad)
			hits.resize(table.m_begin);
		table.m_end = hits.size();
		return first;
	}

	void draw_table(s_ui_state& state, const s_ui_item& item, s_ui_table_view& table, const s_table_columns& columns,
		s_table_rows& rows, const s_ui_table_desc& desc, uint64_t selected) {
		const auto& source = rows.m_source;
		const auto& metrics = state.m_style.m_metrics;
		const auto& view = item.m_bounds;
		const s_ui_font font{ metrics.m_text };
		if (!source.m_count) {
			if (item.m_visible)
				state.draw_text(0, view, desc.m_empty, font, item.m_enabled ? ui_color::text_muted : ui_color::text_disabled, ui_align::center);
			return;
		}

		const auto paint_row = [&](int index, uint64_t key, float top, float bottom) {
			const auto row = s_rectf::from_edges(view.m_left, top, view.m_right, bottom);
			const bool under = item.m_hovered && row.contains(state.m_pointer);
			s_ui_paint face;
			face.m_part = ui_part::item;
			face.m_bounds = row;
			face.m_enabled = item.m_enabled && key;
			face.m_selected = key && key == selected;
			face.m_hover = under && key ? 1.f : 0.f;
			face.m_press = under && key && item.m_active && state.m_table_press[0] == key ? 1.f : 0.f;
			state.paint(face);
			const auto ink = !face.m_enabled ? ui_color::text_disabled : face.m_selected || under ? ui_color::text_primary : ui_color::text_secondary;
			// short rows must not put their text on the next one
			struct s_row_clip {
				c_renderer* m_renderer;
				~s_row_clip() { if (m_renderer) m_renderer->pop_clip_rect(); }
			};
			const bool clip = rows.variable() && row.height() < 1.5f * metrics.m_text;
			if (clip)
				state.m_renderer->push_clip_rect_f(row);
			const s_row_clip clipped{ clip ? state.m_renderer : nullptr };
			for (int j = 0; j < desc.m_count; ++j) {
				const auto text = columns.cell(row, j, metrics.m_control_padding);
				if (state.visible(text))
					state.draw_text(0, text, source.m_cell(source.m_user, index, j), font, ink, desc.m_columns[j].m_align);
			}
		};

		if (rows.variable()) {
			const int first = variable_rows(state, item, table, rows);
			for (size_t i = table.m_begin; i < table.m_end; ++i) {
				const auto& hit = state.m_table_hits[i];
				paint_row(first + static_cast<int>(i - table.m_begin), hit.m_key, hit.m_top, hit.m_bottom);
			}
			if (!item.m_id && table.m_end > table.m_begin)
				state.m_table_hits.resize(table.m_begin);
			return;
		}

		int start = static_cast<int>(table.m_offset / table.m_pitch);
		table.m_inset = state.snap(static_cast<float>(table.m_offset - static_cast<double>(start) * table.m_pitch));
		// a subpixel sliver snapped out of view cannot anchor the next picture
		if (table.m_inset >= table.m_pitch) {
			++start;
			table.m_inset = 0.f;
		}
		table.m_first = start;
		table.m_top = view.m_top - static_cast<float>(table.m_inset);
		const int count = (std::min)(source.m_count - start, desc.m_visible_rows + 1);
		const auto y = [&](int i) { return table.m_top + static_cast<float>(i) * table.m_pitch; };
		const auto& clip = state.m_layout.m_clip;
		int begin = 0, end = count;
		while (begin < end && y(begin + 1) <= clip.m_top)
			++begin;
		while (end > begin && y(end - 1) >= clip.m_bottom)
			--end;
		table.m_anchor = rows.key(start);
		if (!item.m_visible || begin == end)
			return;

		// one key beyond either edge catches ambiguous hits at the boundary. no text outside the clip
		const int first = (std::max)(start + begin - 1, 0), after = start + end;
		const int last = after < source.m_count ? after : after - 1;
		for (int i = first; i <= last; ++i) {
			const auto key = i == start ? table.m_anchor : rows.key(i);
			if (i >= start + begin && i < after)
				table.m_keys[i - start] = key;
		}
		// a broken inverse can return the first of two equal keys. neither is a safe target
		if (rows.m_bad)
			std::fill(std::begin(table.m_keys), std::end(table.m_keys), 0);
		for (int i = begin; i < end; ++i)
			paint_row(start + i, table.m_keys[i], y(i), y(i + 1));
	}
}

s_ui_table_result c_ui_context::table(c_ui_key key, uint64_t& selected, const s_ui_table_source& source, const s_ui_table_desc& desc) {
	auto& state = *m_state;
	if (!state.ready(key))
		return {};
	const uint64_t id = key.hash(state.m_scope_id), area = piece_id(id, ui_piece::body);
	const auto& metrics = state.m_style.m_metrics;
	const float pitch = state.snap(metrics.m_item);
	if (desc.m_visible_rows < 1 || desc.m_visible_rows > ui_table_rows || !(pitch > 0.f && pitch <= 65536.f) ||
		source.m_count < 0 || (source.m_count && (!source.m_key || !source.m_find || !source.m_cell))) {
		state.report(ui_problem::bad_table, id, key);
		return {};
	}

	const float inset = state.snap(metrics.m_border + list_padding);
	const float height = pitch * static_cast<float>(desc.m_visible_rows + 1) + 2.f * inset;
	const auto bounds = state.centred(state.place(height + 2.f * metrics.m_focus), height);
	const float left = state.snap(bounds.m_left + inset), right = (std::max)(left, state.snap(bounds.m_right - inset));
	const float top = state.snap(bounds.m_top + inset);
	const auto edge = [&](float y) { return source.m_row_offset ? state.snap(y) : y; };
	const auto header = s_rectf::from_edges(left, top, right, edge(top + pitch));
	const auto view = s_rectf::from_edges(left, header.m_bottom, right, edge(header.m_bottom + pitch * static_cast<float>(desc.m_visible_rows)));
	const float lane = (std::min)(state.snap(metrics.m_scrollbar + 4.f), (right - left) * 0.5f);
	s_table_columns columns;
	if (!columns.arrange(state, desc, left, right - lane)) {
		state.report(ui_problem::bad_table, id, key);
		return {};
	}
	if (state.asks_width()) {
		float width = 2.f * inset + metrics.m_scrollbar + 4.f;
		for (int i = 0; i < desc.m_count; ++i) {
			const auto& column = desc.m_columns[i];
			width += column.m_width ? column.m_width : (std::max)(48.f, state.measure(column.m_label, { metrics.m_text_small, 600 }).m_x + 2.f * metrics.m_control_padding + metrics.m_icon);
		}
		state.ask_width(width);
	}

	const bool owned = state.touch(id, ui_entry::table, key) != nullptr;
	const bool blocked = state.m_disabled || (state.m_popups.top() && state.m_popups.top() != state.m_layout.m_surface);
	const auto* old = owned ? state.last_table(area) : nullptr;
	if (owned && (blocked || !old))
		state.discard_input(id);
	s_ui_table_result result;
	if (state.visible(bounds)) {
		s_ui_paint face;
		face.m_part = ui_part::list;
		face.m_bounds = bounds;
		face.m_enabled = !state.m_disabled;
		state.paint(face);
		face.m_part = ui_part::separator;
		face.m_bounds = s_rectf::from_edges(left, header.m_bottom - metrics.m_border, right, header.m_bottom);
		state.paint(face);
	}
	table_header(state, key, owned ? id : 0, desc, columns, header, blocked, result);

	s_table_rows rows{ source };
	rows.measure(state.m_scale);
	const double viewport = static_cast<double>(pitch) * desc.m_visible_rows;
	int index = rows.find(selected);
	const bool reveal = owned && old && !blocked && !rows.m_bad && state.m_has_owned && read_table(state, id, rows, desc.m_visible_rows, viewport, index, result);
	uint64_t value = selected;
	if (reveal) {
		if (const auto chosen = rows.key(index))
			value = chosen;
		else
			result.m_activated = result.m_context = false;
	}

	s_ui_table_view table;
	table.m_area = area;
	table.m_enabled = owned && !blocked;
	table.m_pitch = pitch;
	table.m_limit = rows.variable() ? (std::max)(rows.m_total - viewport, 0.) : static_cast<double>((std::max)(source.m_count - desc.m_visible_rows, 0)) * pitch;
	if (old && source.m_count && !rows.m_bad) {
		const int anchor = rows.find(old->m_anchor);
		const int first = anchor >= 0 ? anchor : (std::min)(old->m_first, source.m_count - 1);
		const double previous = old->m_anchor_height ? old->m_anchor_height : old->m_pitch;
		double offset = old->m_offset;
		if (rows.variable()) {
			const auto row = rows.range(first);
			const double span = row.m_bottom - row.m_top;
			if (row.m_top != old->m_anchor_top || span != old->m_anchor_height)
				offset = row.m_top + old->m_inset / previous * span;
		} else if (old->m_anchor_height || first != old->m_first || pitch != old->m_pitch || state.m_rescaled) {
			offset = (first + old->m_inset / previous) * pitch;
		}
		table.m_offset = std::clamp(offset + (blocked ? 0. : old->m_wheel), 0., table.m_limit);
	}
	s_table_rows::s_range target_row{};
	if (index >= 0 && (!old || reveal) && !rows.m_bad) {
		if (rows.variable()) {
			target_row = rows.range(index);
			const double start = (std::min)(target_row.m_bottom - viewport, target_row.m_top);
			table.m_offset = std::clamp(table.m_offset, start, target_row.m_top);
		} else {
			const double row = static_cast<double>(index) * pitch;
			table.m_offset = std::clamp(table.m_offset, row - (desc.m_visible_rows - 1.) * pitch, row);
		}
	}

	auto* scope = state.open(ui_scope::scroll);
	if (!scope) {
		state.report(ui_problem::entries_full, id, key);
		return result;
	}
	s_ui_item item;
	{
		const auto opened = state.hand_out();
		if (owned) {
			if (state.begin_scroll(area, key, view, 0.f, right - lane, &table))
				scope->m_id = area;
		} else {
			state.m_renderer->push_clip_rect_f(view);
			state.m_layout.m_clip.m_top = (std::max)(state.m_layout.m_clip.m_top, view.m_top);
			state.m_layout.m_clip.m_bottom = (std::min)(state.m_layout.m_clip.m_bottom, view.m_bottom);
		}
		scope->m_has_clip = true;
		item = state.add_item(scope->m_id ? id : 0, ui_role::table, view, view);
		draw_table(state, item, table, columns, rows, desc, value);
		if (item.m_id) {
			if (rows.m_bad) {
				value = selected;
				result.m_activated = result.m_context = false;
				state.discard_input(id);
			} else {
				state.m_tables.push_back(table);
			}
			if (reveal && item.m_show_focus && !rows.m_bad) {
				auto target = state.m_records.back();
				if (rows.variable()) {
					target.m_bounds.m_top = table_edge(state, table, view.m_top, target_row.m_top);
					target.m_bounds.m_bottom = table_edge(state, table, view.m_top, target_row.m_bottom);
				} else {
					target.m_bounds.m_top = view.m_top + static_cast<float>(static_cast<double>(index) * pitch - table.m_offset);
					target.m_bounds.m_bottom = target.m_bounds.m_top + pitch;
				}
				state.reveal(state.m_records, target);
			}
		}
	}
	if (rows.m_bad)
		state.report(ui_problem::bad_table, id, key);
	state.m_layout.m_named = item.m_id;
	state.m_layout.m_named_bounds = bounds;
	result.m_hovered = item.m_hovered;
	result.m_focused = item.m_focused;
	if (state.visible(bounds))
		state.paint_focus(item, bounds);
	if (item.m_id && selected != value) {
		result.m_changed = result.m_committed = true;
		selected = value;
	}
	return result;
}
