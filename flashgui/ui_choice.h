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
	int lettered_entry(const s_ui_choice& choice, int from, char32_t letter);

	/*
	* @param at - the entry before and after.
	* @param entry_at - entry under a place, that is relative to the control as it was drawn. -1: none.
	* @return true: it was clicked, or space or enter was pressed on it. what follows in this frame waits for the next one.
	* @brief Goes through the events of the control. Call it before add_item, a list has to scroll first, and before look_at.
	*/
	template <typename fn>
	bool read_choice(s_ui_state& state, uint64_t id, const s_ui_choice& choice, int& at, fn&& entry_at) {
		s_ui_entry* const entry = state.m_has_owned && !state.m_disabled ? state.find(id) : nullptr;
		const auto* const drawn = entry ? last_record(state, id) : nullptr;
		if (!drawn)
			return false;

		float& pressed = entry->m_values[0]; // plus one
		for (const auto& event : state.m_events) {
			if (event.m_owner != id)
				continue;
			// a press in the frame of a new scale was aimed at the picture before it
			const auto under = [&] {
				return state.m_rescaled ? -1 : entry_at(s_pointf(event.m_position.m_x - drawn->m_bounds.m_left, event.m_position.m_y - drawn->m_bounds.m_top));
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
				at = lettered_entry(choice, at, event.m_input.m_codepoint);
				break;
			default:
				break;
			}
		}
		return false;
	}
}
