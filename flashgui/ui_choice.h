#pragma once
#include "ui_state.h"

// one control with several entries, one of which is chosen: list, radio group, tabs, navigation
namespace fgui {
	struct s_ui_choice {
		int m_count = 0;
		int m_page = 0;       // page up and down go this far. 0: to the ends
		bool m_wraps = false;
		const c_ui_items* m_letters = nullptr; // a typed letter goes to the next entry that starts with it
		bool m_menus = false; // a right click chooses as well
		bool* m_typeahead_match = nullptr; // typeahead: reveal even if the match is the current entry
	};

	inline const s_ui_record* last_record(const s_ui_state& state, uint64_t id) noexcept {
		for (const auto& record : state.m_last)
			if (record.m_id == id)
				return &record;
		return nullptr;
	}

	inline int entry_count(size_t count) noexcept { return static_cast<int>((std::min)(count, size_t(1) << 24)); } // floats keep the pressed one

	// where a key leads from this entry. -1 or beyond the end: from none
	int stepped_entry(const s_ui_choice& choice, int from, uint8_t key) noexcept;
	int lettered_entry(s_ui_state& state, uint64_t id, const s_ui_choice& choice, int from, const s_input_event& input);

	/*
	* @param at - the entry before and after.
	* @param entry_at - entry under a place, that is relative to the control as it was drawn. -1: none.
	* @param text_of - of an entry. a click that waits finds the one that it was aimed at by it, or does nothing.
	* @return true: it was clicked, or space or enter was pressed on it. what follows in this frame waits for the next one.
	* @brief Goes through the events of the control. Call it before add_item, a list has to scroll first, and before look_at.
	*/
	template <typename fn, typename text_fn>
	bool read_choice(s_ui_state& state, uint64_t id, const s_ui_choice& choice, int& at, fn&& entry_at, text_fn&& text_of) {
		auto& prefix = state.m_typeahead;
		const bool pending = choice.m_typeahead_match && prefix.m_id == id && !state.m_events.empty();
		s_ui_entry* const entry = (state.m_has_owned || pending) && !state.m_disabled ? state.find(id) : nullptr;
		// these controls read their input before touch can discard a former table's events
		const auto* const drawn = entry && entry->m_kind == ui_entry::item ? last_record(state, id) : nullptr;
		if (!drawn)
			return false;
		if (choice.m_letters && drawn->m_role != ui_role::list) {
			state.discard_input(id); // a field's text must not pick a row before add_item
			return false;
		}

		// scoped metrics can change between frames without a change of the base style
		const auto metrics = state.choice_metrics(drawn->m_role);
		const bool resized = state.m_rescaled || !metrics || metrics->m_x != entry->m_values[1] || metrics->m_y != entry->m_values[2] ||
			(drawn->m_role == ui_role::tab_list && static_cast<float>(drawn->m_bounds.width()) != state.m_layout.m_right - state.m_layout.m_left);

		// now, because what waits comes when the entries can have other places. not what is older and was not asked for in its own frame.
		// a press in the frame of a new scale was aimed at the picture before it
		const auto name_of = [&](int row) { return c_ui_key(std::string_view(text_of(row))).hash(0); };
		for (auto* const events : { &state.m_events, &state.m_delayed })
			for (auto& event : *events) {
				if (event.m_owner != id || event.m_input.m_order < state.m_input->events().m_first_order)
					continue;
				event.m_row = resized ? -1 : entry_at(s_pointf(event.m_position.m_x - drawn->m_bounds.m_left, event.m_position.m_y - drawn->m_bounds.m_top));
				if (event.m_row >= 0)
					event.m_row_name = name_of(event.m_row);
			}

		float& pressed = entry->m_values[0]; // plus one
		for (const auto& event : state.m_events) {
			// Tab can leave and come back in this frame. neither it nor Escape need have an owner
			if (choice.m_typeahead_match && prefix.m_id == id) {
				const auto& input = event.m_input;
				if (input.m_type == input_event_type::cancel || input.m_type == input_event_type::mouse_down ||
					(input.m_type == input_event_type::key_down && (event.m_owner == id || input.m_key == VK_TAB || input.m_key == VK_ESCAPE)))
					prefix = {};
			}
			if (event.m_owner != id)
				continue;
			const auto under = [&] {
				if (event.m_row < 0 || (event.m_row < choice.m_count && name_of(event.m_row) == event.m_row_name))
					return event.m_row;
				int moved = -1;
				for (int i = 0; i < choice.m_count; ++i)
					if (name_of(i) == event.m_row_name) {
						if (moved >= 0) // nobody knows which
							return -1;
						moved = i;
					}
				return moved;
			};
			const bool menu_key = event.m_input.m_type == input_event_type::key_down && event.m_input.m_key == VK_APPS;
			if (event.m_input.m_button || menu_key) {
				const bool clicked = event.m_input.m_type == input_event_type::mouse_up && event.m_input.m_button == 1 && event.m_inside;
				if (!choice.m_menus || (!clicked && !menu_key))
					continue;
				if (const int entry_under = clicked ? under() : -1; entry_under >= 0)
					at = entry_under;
				postpone(state, id, &event + 1, true); // the menu is for the entry of now
				return false;
			}
			switch (event.m_input.m_type) {
			case input_event_type::mouse_down:
				pressed = static_cast<float>(under() + 1);
				break;
			case input_event_type::mouse_up:
				if (const int entry_under = event.m_inside ? under() : -1; entry_under >= 0 && static_cast<float>(entry_under + 1) == pressed) {
					at = entry_under;
					postpone(state, id, &event + 1, true);
					return true;
				}
				break;
			case input_event_type::key_down:
				if (event.m_input.m_key == VK_SPACE || event.m_input.m_key == VK_RETURN) {
					if (!event.m_input.m_repeat && at >= 0 && at < choice.m_count) {
						postpone(state, id, &event + 1, true);
						return true;
					}
				} else {
					at = stepped_entry(choice, at, event.m_input.m_key);
				}
				break;
			case input_event_type::text:
				at = lettered_entry(state, id, choice, at, event.m_input);
				break;
			default:
				break;
			}
		}
		return false;
	}
}
