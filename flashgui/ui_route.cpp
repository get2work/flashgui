#include "pch.h"
#include "ui_state.h"

using namespace fgui;

namespace {
	constexpr float wheel_notch = 96.f;
	constexpr uint8_t command_modifiers = modifier_ctrl | modifier_alt | modifier_super;

	uint16_t key_group(uint8_t key) {
		switch (key) {
		case VK_SPACE:
		case VK_RETURN: return keys_activate;
		case VK_LEFT:
		case VK_RIGHT: return keys_horizontal;
		case VK_UP:
		case VK_DOWN: return keys_vertical;
		case VK_PRIOR:
		case VK_NEXT:
		case VK_HOME:
		case VK_END: return keys_page;
		default: return 0;
		}
	}

	const s_ui_record* find_record(const std::vector<s_ui_record>& records, uint64_t id) {
		if (id)
			for (const auto& record : records)
				if (record.m_id == id)
					return &record;
		return nullptr;
	}

	bool has(const s_ui_record& record, uint8_t flags) { return (record.m_flags & flags) == flags; }
	bool can_focus(const s_ui_record& record) { return has(record, record_enabled | record_tab_stop); }

	// the tab stop of a control, or null if it can not have the focus now
	const s_ui_record* find_stop(const std::vector<s_ui_record>& records, uint64_t id) {
		if (id)
			for (const auto& record : records)
				if (record.m_id == id && can_focus(record))
					return &record;
		return nullptr;
	}

	// arrow keys walk inside of a group, and for Tab it is one stop
	bool joins(const s_ui_record* before, const s_ui_record& record) {
		return before && has(*before, record_arrows) && has(record, record_arrows) && before->m_parent == record.m_parent;
	}

	// the others change nothing that Escape could give back
	bool steps_a_value(const s_ui_record& record) {
		return record.m_role == ui_role::slider || record.m_role == ui_role::range_slider || record.m_role == ui_role::stepper || record.m_role == ui_role::viewport;
	}

	bool types(const s_input_event& input) {
		return input.m_type == input_event_type::text || (input.m_type == input_event_type::key_down && (input.m_key == VK_BACK || input.m_key == VK_DELETE || input.m_key == 'V' || input.m_key == 'X'));
	}

	// what makes a control report m_committed: it is let go of, or a key that chooses at once. a button has no value, a click that only opens or
	// starts something changes none, and typing ends by s_ui_event::m_ended
	bool ends_edit(const s_ui_record& record, const s_input_event& input) {
		switch (record.m_role) {
		case ui_role::none:
		case ui_role::button:
		case ui_role::color:
		case ui_role::menu_item:
		case ui_role::scroll_area:
		case ui_role::text_field: return false;
		default: break;
		}
		const bool starts = record.m_role == ui_role::keybind || record.m_role == ui_role::combo;
		const bool holds = steps_a_value(record) || record.m_role == ui_role::keybind;
		switch (input.m_type) {
		case input_event_type::mouse_up: return starts ? input.m_button > 1 : !input.m_button || record.m_role == ui_role::list || record.m_role == ui_role::table; // where a right click chooses
		case input_event_type::key_up: return holds;
		case input_event_type::key_down: return (!holds && !(starts && key_group(input.m_key) == keys_activate)) || input.m_key == VK_ESCAPE;
		case input_event_type::text: return !holds;
		default: return false;
		}
	}

	// the top one, if it reacts: with a popup open nothing else does, and one that closed does not any more
	const s_ui_record* reachable(const s_ui_state& state, const std::vector<s_ui_record>& records, s_pointf position) {
		const auto* const top = state.top_record(records, position);
		const uint64_t popup = state.m_popups.top();
		return top && (popup ? top->m_surface == popup : top->m_order < first_popup_order) ? top : nullptr;
	}

	bool can_hover(const s_ui_state& state, const s_ui_record* top) {
		return top && !state.m_host_buttons && (!state.m_ui_buttons || top->m_id == state.m_press);
	}

	// one pass over the events of a frame, with what was on the screen when they happened
	class c_router {
	public:
		explicit c_router(s_ui_state& state) : m_state(state), m_input(state.m_input->events()) {}
		void run();

	private:
		s_pointf to_logical(vec2i position) const {
			return m_state.m_renderer->client_to_logical({ static_cast<float>(position.x), static_cast<float>(position.y) });
		}
		const s_ui_record* under(s_pointf position) const { return reachable(m_state, m_state.m_last, position); }
		// but not the application's either: outside of an open popup, or on one that an earlier event closed
		bool covered(s_pointf position) const {
			const auto* const top = m_state.top_record(m_state.m_last, position);
			return m_state.m_popups.top() || (top && top->m_order >= first_popup_order);
		}

		uint64_t mouse_move(const s_ui_event& event) const;
		uint64_t mouse_down(s_ui_event& event);
		uint64_t mouse_up(s_ui_event& event);
		uint64_t wheel(const s_ui_event& event) const;
		uint64_t key_down(s_ui_event& event);
		uint64_t first_key_down(s_ui_event& event);
		uint64_t page_key(const s_ui_record* focused, uint8_t key) const;
		bool walk(const s_ui_record* focused, uint8_t key) const;
		uint64_t tab(s_ui_event& event);
		uint64_t text(s_ui_event& event) const;
		void cancel(s_ui_event& event);

		void open_text(s_ui_event& event, uint64_t id) const;
		void pass(s_ui_event& event, bool fresh);
		bool ends_typing(const s_ui_event& event) const;
		size_t place_of(uint64_t id) const;
		void reach(size_t place);
		void press_outside(s_pointf position) const;
		void use_window(uint64_t id) const;
		void next_window(bool back) const;

		s_ui_state& m_state;
		const s_input_events& m_input;
		bool m_holds = false;
		size_t m_reached = 0; // the last place at which an edit ended in this frame
	};

	void c_router::run() {
		auto& state = m_state;
		state.m_events.clear();
		state.m_has_owned = false;
		state.m_has_password_input = false;
		state.m_events.insert(state.m_events.end(), state.m_delayed.begin(), state.m_delayed.end());
		state.m_delayed.clear();
		std::stable_sort(state.m_events.begin(), state.m_events.end(), [](const s_ui_event& a, const s_ui_event& b) { return a.m_input.m_order < b.m_input.m_order; });
		for (auto& event : state.m_events) {
			event.m_position = to_logical(event.m_input.m_position); // the scale can be another one now
			pass(event, false);
		}
		if (const uint64_t closed = std::exchange(state.m_edit.m_closed, 0)) {
			// its popup is there for this frame only, so this never waits
			auto& event = state.m_events.emplace_back();
			event.m_ended = closed;
			event.m_ending = ui_ending::commit;
			state.m_has_owned = true;
			reach(place_of(closed));
		}
		state.m_first_event = state.m_events.size();

		state.m_has_pointer = m_input.m_has_position;
		vec2i pointer = m_input.m_position;
		uint8_t held = m_input.m_buttons;

		for (const auto& input : m_input) {
			auto& event = state.m_events.emplace_back();
			event.m_input = input;
			if (input.m_has_position) {
				event.m_position = to_logical(input.m_position);
				pointer = input.m_position;
				state.m_has_pointer = true;
			}
			held = input.m_buttons;
			state.watch_modifiers(event);

			switch (input.m_type) {
			case input_event_type::mouse_move:
				event.m_owner = mouse_move(event);
				break;
			case input_event_type::mouse_down:
				event.m_owner = mouse_down(event);
				break;
			case input_event_type::mouse_up:
				event.m_owner = mouse_up(event);
				break;
			case input_event_type::wheel:
				event.m_owner = wheel(event);
				break;
			case input_event_type::key_down:
				event.m_owner = key_down(event);
				break;
			case input_event_type::key_up:
				state.m_edit.m_repeats = false;
				event.m_owner = std::exchange(state.m_key_owners[input.m_key], ui_nobody);
				if (input.m_key == state.m_held_key)
					state.m_held_key = state.held_key(event.m_owner);
				break;
			case input_event_type::text:
				event.m_owner = text(event);
				break;
			case input_event_type::cancel:
				cancel(event);
				break;
			default:
				break;
			}
			pass(event, true);
		}

		state.m_ui_buttons &= held;
		state.m_host_buttons = held & ~state.m_ui_buttons;
		state.m_next_order = m_input.m_count ? m_input.end()[-1].m_order + 1 : m_input.m_first_order;

		state.m_hover = 0;
		if (!state.m_has_pointer)
			return;
		state.m_pointer_client = pointer;
		state.m_pointer = to_logical(pointer);
		const auto* const top = under(state.m_pointer);
		if (can_hover(state, top))
			state.m_hover = top->m_id;
		state.m_hover_surface = top ? top->m_surface : 0;

		// in a menu there is one highlight, of the pointer or of the keys, whichever moved last
		const bool moved = state.m_pointer.m_x != state.m_last_pointer.m_x || state.m_pointer.m_y != state.m_last_pointer.m_y;
		if (moved && state.m_hover && top->m_role == ui_role::menu_item && can_focus(*top) && !state.m_exclusive.m_id)
			state.set_focus(top->m_id, false);
	}

	uint64_t c_router::mouse_move(const s_ui_event& event) const {
		if (m_state.m_ui_buttons)
			return m_state.m_press ? m_state.m_press : ui_used;
		return !m_state.m_host_buttons && (under(event.m_position) || covered(event.m_position)) ? ui_used : ui_nobody;
	}

	uint64_t c_router::mouse_down(s_ui_event& event) {
		auto& state = m_state;
		const uint8_t button = event.m_input.m_button, bit = static_cast<uint8_t>(1 << button);
		const auto* const top = under(event.m_position);

		if (state.m_exclusive.m_id) {
			if (button && state.m_exclusive.m_capture) {
				state.m_ui_buttons |= bit;
				state.m_exclusive.m_buttons |= bit;
				return state.m_exclusive.m_id;
			}
			if (!top || top->m_id != state.m_exclusive.m_id || (!button && has(*top, record_drag))) {
				if (state.m_exclusive.m_capture)
					state.end_exclusive(event, ui_ending::cancel);
				else
					state.end_exclusive(event, ui_ending::commit);
			}
		}

		const bool viewport = top && top->m_role == ui_role::viewport && has(*top, record_enabled | record_press);
		const bool held = ((state.m_ui_buttons | state.m_host_buttons) & 3) != 0;
		// the other button must neither replace the drag nor open a menu underneath it
		if (button <= 1 && ((state.m_press && state.m_viewport_button) || (viewport && held))) {
			state.m_ui_buttons |= bit;
			return ui_used;
		}

		if (!top && covered(event.m_position)) {
			state.m_ui_buttons |= bit;
			state.m_active = state.m_touched = true;
			press_outside(event.m_position);
			return ui_used;
		}
		if (!top) {
			state.m_host_buttons |= bit;
			state.m_active = state.m_touched = false;
			if (!button)
				state.set_focus(0, false);
			return ui_nobody;
		}

		state.m_ui_buttons |= bit;
		state.m_active = state.m_touched = true;
		use_window(top->m_surface);
		// a press belongs to its first owner until it ends, also if that is nobody
		const uint64_t owner = has(*top, record_enabled | record_press) ? top->m_id : 0;
		if (button <= 1) {
			const auto* table = owner && !state.m_rescaled && top->m_role == ui_role::table ? state.last_table(top->m_parent) : nullptr;
			state.m_table_press[button] = table ? table->key_at(event.m_position.m_y, state.m_last_table_hits) : 0;
		}
		if (button > 1 || (button && !viewport)) {
			if (button == 1)
				state.m_right_press = owner;
			return ui_used; // the release counts
		}

		state.m_press = owner;
		state.m_viewport_button = viewport ? bit : 0;
		// a piece of a control gives the focus to it. in a popup somebody keeps it, for the arrow keys
		const auto* stop = find_stop(state.m_last, top->m_id);
		if (!stop)
			stop = find_stop(state.m_last, top->m_parent);
		if (stop || top->m_order < first_popup_order)
			state.set_focus(stop ? stop->m_id : 0, false);
		if (stop && (stop->m_keys & keys_text) && !has(*top, record_drag))
			open_text(event, stop->m_id);
		return owner ? owner : ui_used;
	}

	// closes the popups that it is outside of, up to a modal one, and does nothing else
	void c_router::press_outside(s_pointf position) const {
		const auto& popups = m_state.m_popups;
		const auto* const top = m_state.top_record(m_state.m_last, position);
		uint32_t depth = popups.live();
		while (depth && !popups.m_open[depth - 1].m_modal && !(top && top->m_surface == popups.m_open[depth - 1].m_id))
			--depth;
		close_popups(m_state, depth);
	}

	uint64_t c_router::mouse_up(s_ui_event& event) {
		auto& state = m_state;
		const uint8_t button = event.m_input.m_button, bit = static_cast<uint8_t>(1 << button);
		if (!(state.m_ui_buttons & bit)) {
			state.m_host_buttons &= ~bit;
			return ui_nobody;
		}

		state.m_ui_buttons &= ~bit;
		uint64_t owner = 0;
		if (state.m_exclusive.m_buttons & bit) {
			state.m_exclusive.m_buttons &= ~bit;
			owner = state.m_exclusive.m_id;
		} else if (state.m_press && state.m_viewport_button) {
			if (state.m_viewport_button != bit)
				return ui_used;
			owner = std::exchange(state.m_press, 0);
			if (button)
				return owner; // a drag release, never a context click
		} else if (button <= 1)
			owner = std::exchange(button ? state.m_right_press : state.m_press, 0);
		if (!owner)
			return ui_used;

		const auto* const top = under(event.m_position);
		event.m_inside = top && top->m_id == owner;
		if (event.m_inside && top->m_role == ui_role::table && button <= 1) {
			// resolve both ends against the pictures actually shown, before pass can delay the click
			if (const auto* table = state.last_table(top->m_parent)) {
				event.m_row_name = state.m_rescaled ? 0 : table->key_at(event.m_position.m_y, state.m_last_table_hits);
				event.m_inside = event.m_row_name && event.m_row_name == state.m_table_press[button];
			}
		}
		return owner;
	}

	uint64_t c_router::wheel(const s_ui_event& event) const {
		auto& state = m_state;
		const auto* record = under(event.m_position);
		if (state.m_host_buttons || (!record && !covered(event.m_position)))
			return ui_nobody;
		if (record && record->m_role == ui_role::viewport && has(*record, record_enabled) && event.m_input.m_wheel.y != 0.f &&
			(!state.m_ui_buttons || state.m_press == record->m_id))
			return record->m_id;
		if (state.m_ui_buttons)
			return ui_used;

		// each area takes what it can, the one around it gets the rest
		float rest = -event.m_input.m_wheel.y * wheel_notch;
		for (; record && rest != 0.f; record = find_record(state.m_last, record->m_parent)) {
			if (has(*record, record_table)) {
				if (auto* table = state.last_table(record->m_id); table && table->m_enabled) {
					const double offset = table->m_offset + table->m_wheel;
					const double moved = std::clamp(offset + rest, 0., table->m_limit) - offset;
					table->m_wheel += moved;
					rest -= static_cast<float>(moved);
				}
				continue;
			}
			s_ui_entry* const entry = record->m_role == ui_role::scroll_area ? state.find(record->m_id) : nullptr;
			if (!entry)
				continue;
			float& offset = entry->m_values[0];
			const float limit = (std::max)(entry->m_values[1] - entry->m_values[2], 0.f);
			const float moved = rest > 0.f ? std::clamp(limit - offset, 0.f, rest) : -std::clamp(offset, 0.f, -rest);
			offset += moved;
			rest -= moved;
		}
		return ui_used;
	}

	uint64_t c_router::key_down(s_ui_event& event) {
		auto& state = m_state;
		auto& owner = state.m_key_owners[event.m_input.m_key];
		auto& shortcut = state.m_capture.m_shortcut_key;
		state.m_edit.m_repeats = event.m_input.m_repeat;
		if (!event.m_input.m_repeat) {
			if (shortcut == event.m_input.m_key)
				shortcut = 0;
			state.m_silent_keys.reset(event.m_input.m_key);
			owner = first_key_down(event);
			if (owner == ui_nobody && state.m_popups.modal())
				owner = ui_used;
			return owner;
		}
		if (shortcut == event.m_input.m_key || (owner == ui_used && state.m_silent_keys[event.m_input.m_key]))
			return ui_used;

		// what ended a mode or lost its control stays silent until it is released. a held Tab walks on
		if (owner == ui_used && event.m_input.m_key == VK_TAB && !state.m_exclusive.m_capture)
			return tab(event);
		if (owner == ui_used && !state.m_exclusive.m_id && !state.m_press && walk(find_stop(state.m_last, state.m_focus), event.m_input.m_key))
			return ui_used;
		if (!state.m_exclusive.m_id && !state.m_press && state.scroll_by_key(owner, event.m_input.m_key))
			return owner;
		if (owner == ui_nobody || owner == state.m_exclusive.m_id || (owner == state.m_focus && !state.m_exclusive.m_id))
			return owner;
		return ui_used;
	}

	uint64_t c_router::first_key_down(s_ui_event& event) {
		auto& state = m_state;
		const uint8_t key = event.m_input.m_key;
		const bool plain = !(event.m_input.m_modifiers & command_modifiers);

		if (const uint64_t editing = state.m_exclusive.m_id) {
			if (key == VK_ESCAPE) {
				state.end_exclusive(event, ui_ending::cancel);
				return ui_used;
			}
			if (state.m_exclusive.m_capture)
				return editing;
			if (key == VK_RETURN && plain) {
				state.end_exclusive(event, ui_ending::commit);
				return ui_used;
			}
			return key == VK_TAB ? tab(event) : editing;
		}

		if (key == VK_ESCAPE) {
			if (state.m_press) { // the button stays ours, but nobody's
				if (state.m_held_key && state.m_key_owners[state.m_held_key] == state.m_press) {
					state.m_held_key = 0;
					state.silence_keys(state.m_press);
				}
				return std::exchange(state.m_press, 0);
			}
			if (const uint8_t held = std::exchange(state.m_held_key, uint8_t(0))) {
				// so are the repeats and releases of all the keys that step it
				const uint64_t owner = state.m_key_owners[held];
				state.silence_keys(owner);
				return owner;
			}
			if (const uint32_t depth = state.m_popups.live()) {
				close_popups(state, depth - 1);
				return ui_used;
			}
		}

		const uint64_t kept = state.m_focus || state.m_popups.top() ? ui_used : ui_nobody;
		if (state.m_press)
			return kept;
		if (key == VK_TAB)
			return tab(event);

		const auto* const focused = find_stop(state.m_last, state.m_focus);
		if (!plain)
			return ui_nobody;
		if (walk(focused, key))
			return ui_used;
		if (key_group(key) == keys_page && !(focused && (focused->m_keys & keys_page)))
			return page_key(focused, key);
		if (!focused)
			return ui_nobody;
		if (key == VK_RETURN && (focused->m_keys & keys_text)) {
			open_text(event, focused->m_id);
			return ui_used;
		}
		if (key == VK_APPS)
			return focused->m_id;
		if (!(focused->m_keys & key_group(key)))
			return ui_nobody;
		// one control is stepped at a time, the older key goes on
		if (state.m_held_key && state.m_key_owners[state.m_held_key] != focused->m_id)
			return ui_used;

		state.m_focus_ring = true;
		if (key_group(key) != keys_activate && steps_a_value(*focused))
			state.m_held_key = key;
		return focused->m_id;
	}

	// up and down in a group, home and end to its ends. a menu goes round
	bool c_router::walk(const s_ui_record* focused, uint8_t key) const {
		if (!focused || !has(*focused, record_arrows) || (key != VK_UP && key != VK_DOWN && key != VK_HOME && key != VK_END))
			return false;

		const s_ui_record *first = nullptr, *last = nullptr, *before = nullptr, *after = nullptr;
		bool passed = false;
		for (const auto& record : m_state.m_last) {
			if (record.m_surface != focused->m_surface || !can_focus(record))
				continue;
			if (!joins(last, record)) {
				if (passed)
					break;
				first = &record;
				before = nullptr;
			}
			if (&record == focused)
				passed = true;
			else if (!passed)
				before = &record;
			else if (!after)
				after = &record;
			last = &record;
		}

		const bool round = focused->m_role == ui_role::menu_item;
		const auto* const target = key == VK_HOME ? first : key == VK_END ? last : key == VK_UP ? (before ? before : round ? last : focused) : (after ? after : round ? first : focused);
		m_state.set_focus(target->m_id, true);
		m_state.reveal(m_state.m_last, *target);
		return true;
	}

	// for a control that has no use for it, or for the active window: the area around it that has something to scroll
	uint64_t c_router::page_key(const s_ui_record* focused, uint8_t key) const {
		auto& state = m_state;
		const uint64_t popup = state.m_popups.top();
		const auto* const active = state.m_touched ? state.active_window() : nullptr;
		const uint64_t surface = focused ? focused->m_surface : popup ? popup : active ? active->m_id : 0;
		uint64_t area = focused && focused->m_parent != surface ? focused->m_parent : 0;
		// the body of a window lies beside its close button, not around it
		if (!area && surface)
			for (const auto& record : state.m_last)
				if (record.m_parent == surface && record.m_role == ui_role::scroll_area)
					area = record.m_id;
		for (const auto* record = find_record(state.m_last, area); record; record = find_record(state.m_last, record->m_parent))
			if (state.scroll_by_key(record->m_id, key))
				return record->m_id;
		return ui_nobody;
	}

	// an edit ends here and the focus moves on in the same step, so what is typed next goes to the next field
	uint64_t c_router::tab(s_ui_event& event) {
		auto& state = m_state;
		const uint8_t modifiers = event.m_input.m_modifiers, command = modifiers & command_modifiers;
		const bool back = (modifiers & modifier_shift) != 0;
		const bool popup = state.m_popups.top() != 0;
		if ((command && command != modifier_ctrl) || (!state.m_focus && !state.m_active && !popup))
			return state.m_exclusive.m_id ? ui_used : ui_nobody;
		if (command && popup) // the other windows are out of reach
			return ui_used;

		if (state.m_exclusive.m_id)
			state.end_exclusive(event, ui_ending::commit);
		if (command)
			next_window(back);
		else
			state.move_focus(back);
		event.m_opened = state.m_exclusive.m_id;
		return ui_used;
	}

	uint64_t c_router::text(s_ui_event& event) const {
		auto& state = m_state;
		if (!state.m_exclusive.m_id) {
			const auto* const focused = find_stop(state.m_last, state.m_focus);
			if (focused && (focused->m_keys & keys_text) && !state.m_edit.m_repeats) // the key was down before its last edit ended
				open_text(event, focused->m_id);
			else if (focused && (focused->m_keys & keys_letters))
				return focused->m_id;
		}
		// also the text of a key that a button took
		return state.m_exclusive.m_id ? state.m_exclusive.m_id : state.m_focus || state.m_popups.top() ? ui_used : ui_nobody;
	}

	// not used up, the host needs it as well
	void c_router::cancel(s_ui_event& event) {
		auto& state = m_state;
		state.m_press = state.m_right_press = 0;
		state.m_ui_buttons = 0;
		state.m_has_owned = true;
		const bool all = !ends_buttons_only(event.m_input.m_cancel);
		if (all)
			state.forget_keys();
		if (state.m_exclusive.m_capture && (all || state.m_exclusive.m_buttons))
			state.end_exclusive(event, ui_ending::cancel);
		if (all)
			close_loose_popups(state);
	}

	void c_router::open_text(s_ui_event& event, uint64_t id) const {
		if (m_state.m_exclusive.m_id == id)
			return;
		m_state.m_exclusive = { id };
		event.m_opened = id;
	}

	// in the order of the calls. behind the last one: it was not called
	size_t c_router::place_of(uint64_t id) const {
		const auto& last = m_state.m_last;
		return static_cast<size_t>(std::find_if(last.begin(), last.end(), [id](const s_ui_record& r) { return r.m_id == id; }) - last.begin());
	}

	void c_router::reach(size_t place) {
		if (place < m_state.m_last.size())
			m_reached = (std::max)(m_reached, place);
	}

	// the event ends an edit in which something was typed, in a frame before or in this one. a control of the application has no s_ui_edit to
	// tell, so it counts as typed in, but not a recording, which ends by a press without a new value
	bool c_router::ends_typing(const s_ui_event& event) const {
		const uint64_t id = event.m_ended;
		const auto& edits = m_state.m_edit.m_edits;
		const s_ui_event* const begin = m_state.m_events.data();
		if (std::any_of(begin, &event, [id](const s_ui_event& before) { return before.m_owner == id && types(before.m_input); }))
			return true;
		const auto* const edit = std::find_if(std::begin(edits), std::end(edits), [this, id](const s_ui_edit& e) {
			return e.m_id == id && e.m_frame >= m_state.m_last_frame;
		});
		if (edit != std::end(edits))
			return edit->m_changed;
		return event.m_ending == ui_ending::commit && std::none_of(begin, &event, [id](const s_ui_event& before) { return before.m_opened == id; });
	}

	// controls take their events when they are called. after the end of an edit, what comes for one that is called before would act first and
	// on the old value: with another row chosen in a list, nobody calls the control any more in which that one was typed. so it waits for
	// the next frame, and after it everything, whatever it is for: nothing overtakes, and nothing is dropped
	void c_router::pass(s_ui_event& event, bool fresh) {
		if (event.m_input.m_type == input_event_type::wheel)
			return; // like scrolling, only in the current frame, by input index
		const bool owned = event.m_owner != ui_nobody && event.m_owner != ui_used, held = m_holds;
		const uint64_t recipient = event.m_opened ? event.m_opened : owned ? event.m_owner : 0;
		const bool target = recipient && event.m_input.m_type != input_event_type::mouse_move;
		if (!held && event.m_ended && ends_typing(event))
			reach(place_of(event.m_ended));
		if (recipient && (fresh || (!held && target))) {
			const size_t place = place_of(recipient);
			if (fresh)
				event.m_password = place < m_state.m_last.size() && has(m_state.m_last[place], record_password);
			if (!held && target) {
				m_holds = place < m_reached;
				if (!m_holds && place < m_state.m_last.size() && ends_edit(m_state.m_last[place], event.m_input))
					reach(place);
			}
		}
		m_state.m_has_password_input |= event.m_password;
		// a press can end one edit now and begin another one later
		if (m_holds && (target || held))
			hold_back(m_state, event, !held);
		m_state.m_has_owned |= (event.m_owner != ui_nobody && event.m_owner != ui_used) || event.m_ended || event.m_opened;
	}

	void c_router::use_window(uint64_t id) const {
		auto* const end = m_state.m_windows + m_state.m_window_count;
		auto* const window = std::find_if(m_state.m_windows, end, [&](const s_ui_window& w) {
			return w.m_id == id && w.m_frame == m_state.m_last_frame;
		});
		if (window != end)
			std::rotate(window, window + 1, end);
	}

	// Ctrl + Tab takes the one that was not used for longest, so that it reaches all. with Shift the active one goes back there
	void c_router::next_window(bool back) const {
		auto* const begin = m_state.m_windows;
		auto* const end = begin + m_state.m_window_count;
		const auto shown = [&](const s_ui_window& w) { return w.m_frame == m_state.m_last_frame; };
		if (back) {
			auto* front = end;
			while (front != begin && !shown(front[-1]))
				--front;
			if (front != begin)
				std::rotate(begin, front - 1, front);
		} else {
			auto* const last = std::find_if(begin, end, shown);
			if (last != end)
				std::rotate(last, last + 1, end);
		}
		m_state.set_focus(0, true);
		m_state.move_focus(false);
	}
}

uint16_t fgui::keys_of(ui_role role) noexcept {
	switch (role) {
	case ui_role::button:
	case ui_role::checkbox:
	case ui_role::toggle:
	case ui_role::color:
	case ui_role::keybind:
	case ui_role::group:
		return keys_activate;
	case ui_role::viewport:
	case ui_role::slider:
	case ui_role::range_slider:
	case ui_role::stepper:
	case ui_role::radio_group:
		return keys_horizontal | keys_vertical | keys_page;
	case ui_role::combo:
		return keys_activate | keys_vertical;
	case ui_role::table:
		return keys_vertical | keys_page | keys_activate;
	case ui_role::list:
		return keys_vertical | keys_page | keys_letters;
	case ui_role::text_field:
		return keys_text;
	case ui_role::tab_list:
		return keys_horizontal | keys_page;
	case ui_role::nav_list:
		return keys_vertical | keys_page;
	case ui_role::tree_item:
		return keys_activate | keys_horizontal | keys_vertical;
	case ui_role::menu_item:
		return keys_activate | keys_vertical;
	default:
		return 0;
	}
}

void s_ui_state::route() {
	c_router(*this).run();
}

void s_ui_state::interrupt() noexcept {
	m_press = m_right_press = 0;
	m_ui_buttons = 0;
	m_host_buttons = 0;
	m_exclusive = {};
	m_delayed.clear();
	forget_keys();
	close_loose_popups(*this);
	m_popups.m_count = m_popups.live();
}

void s_ui_state::forget_keys() noexcept {
	std::fill(std::begin(m_key_owners), std::end(m_key_owners), ui_nobody);
	m_held_key = 0;
	m_capture.m_down_modifiers = m_capture.m_alone_modifier = 0;
	m_capture.m_down_keys.reset();
}

void s_ui_state::end_exclusive(s_ui_event& event, ui_ending ending) noexcept {
	event.m_ended = std::exchange(m_exclusive, {}).m_id;
	event.m_ending = ending;
}

bool s_ui_state::scroll_by_key(uint64_t area, uint8_t key) noexcept {
	s_ui_entry* const entry = key_group(key) == keys_page && area != ui_used ? find(area) : nullptr;
	if (!entry || entry->m_kind != ui_entry::scroll || entry->m_frame != m_last_frame)
		return false;
	const float limit = entry->m_values[1] - entry->m_values[2];
	if (limit <= 0.f)
		return false;

	// a row stays in view, so that the eye finds its place
	const float page = (std::max)(entry->m_values[2] - m_style.m_metrics.m_row, m_style.m_metrics.m_row);
	float& offset = entry->m_values[0];
	offset = key == VK_HOME ? 0.f : key == VK_END ? limit : std::clamp(key == VK_NEXT ? offset + page : offset - page, 0.f, limit);
	return true;
}

void s_ui_state::order_windows() noexcept {
	m_top_order = 0;
	for (uint32_t i = 0; i < m_window_count; ++i)
		m_windows[i].m_order = m_windows[i].m_filled ? filled_window_order : static_cast<uint16_t>(first_window_order + m_top_order++);
}

s_ui_window* s_ui_state::active_window() noexcept {
	for (uint32_t i = m_window_count; i-- > 0;)
		if (m_windows[i].m_frame == m_last_frame)
			return &m_windows[i];
	return nullptr;
}

const s_ui_record* s_ui_state::top_record(const std::vector<s_ui_record>& records, s_pointf position) const noexcept {
	const s_ui_record* top = nullptr;
	const auto rank = [](const s_ui_record& record) { return record.m_order * 2 + ((record.m_flags & record_chrome) != 0); };
	for (const auto& record : records)
		if ((!top || rank(record) >= rank(*top)) && record.m_hit.contains(position))
			top = &record;
	return top;
}

void s_ui_state::set_focus(uint64_t id, bool by_keyboard) noexcept {
	m_focus = id;
	m_focus_ring = by_keyboard;
}

void s_ui_state::move_focus(bool back) {
	const s_ui_window* const active = active_window();
	const uint64_t popup = m_popups.top();
	if (!popup && !active)
		return;

	// the focus may be in a window that is not the active one any more, then the order starts again
	const uint64_t surface = popup ? popup : active->m_id;
	const s_ui_record *first = nullptr, *before = nullptr, *after = nullptr, *content = nullptr;
	const s_ui_record *stop = nullptr, *passed = nullptr, *previous = nullptr; // the first entry stands for its group
	for (const auto& record : m_last) {
		if (record.m_surface != surface || !can_focus(record))
			continue;
		if (!joins(std::exchange(previous, &record), record)) {
			if (!first)
				first = &record;
			if (!content && !has(record, record_chrome))
				content = &record;
			if (!passed)
				before = stop;
			else if (!after)
				after = &record;
			stop = &record;
		}
		if (record.m_id == m_focus)
			passed = stop;
	}

	// not at the close button, or Enter after Ctrl + Tab would close the window
	const auto* const target = !passed ? (back ? stop : content ? content : first) : back ? (before ? before : stop) : (after ? after : first);
	if (!target)
		return;
	if (target == passed && has(*target, record_arrows)) { // nothing else to go to, so it stays at its entry
		m_focus_ring = true;
		return;
	}
	set_focus(target->m_id, true);
	if (target->m_keys & keys_text)
		m_exclusive = { target->m_id };
	reveal(m_last, *target);
}

void s_ui_state::reveal(const std::vector<s_ui_record>& records, const s_ui_record& target) {
	const float margin = m_style.m_metrics.m_panel_padding;
	float top = target.m_bounds.m_top - margin, bottom = target.m_bounds.m_bottom + margin;
	for (const auto* area = find_record(records, target.m_parent); area; area = find_record(records, area->m_parent)) {
		s_ui_entry* const entry = area->m_role == ui_role::scroll_area ? find(area->m_id) : nullptr;
		if (!entry || area->m_id == piece_id(target.m_id, ui_piece::body)) // a list is not inside of its own content
			continue;

		// the places are those that were drawn, an earlier event of this frame can have scrolled since
		const float scrolled = entry->m_values[0] - area->m_scrolled;
		top -= scrolled;
		bottom -= scrolled;
		float move = 0.f;
		if (bottom > area->m_bounds.m_bottom)
			move = bottom - area->m_bounds.m_bottom;
		if (top - move < area->m_bounds.m_top)
			move = top - area->m_bounds.m_top;
		move = (std::max)(move, -entry->m_values[0]);
		if (move == 0.f)
			continue;
		entry->m_values[0] += move;
		top -= move;
		bottom -= move;
		redraw_after(0.f);
	}
}

void s_ui_state::discard_input(uint64_t id) noexcept {
	if (m_key_owners[m_held_key] == id)
		m_held_key = 0;
	silence_keys(id);
	for (auto* events : { &m_events, &m_delayed })
		for (auto& event : *events) {
			if (event.m_owner == id) {
				event.m_owner = ui_used;
				if (event.m_input.m_type == input_event_type::text)
					event.m_input.m_type = input_event_type::none;
			}
			if (event.m_opened == id)
				event.m_opened = 0;
			if (event.m_ended == id) {
				event.m_ended = 0;
				event.m_ending = ui_ending::none;
			}
		}
	release(id);
}

void s_ui_state::release(uint64_t id) noexcept {
	for (uint64_t* const held : { &m_press, &m_right_press })
		if (*held == id)
			*held = 0;
	if (m_exclusive.m_id == id)
		m_exclusive = {};
	for (auto& event : m_delayed)
		if (event.m_owner == id)
			event.m_owner = ui_used;
}

s_ui_change s_ui_state::take(s_ui_change& change, uint64_t id) noexcept {
	return id && change.m_id == id ? std::exchange(change, {}) : s_ui_change{};
}

uint8_t s_ui_state::held_key(uint64_t id) const noexcept {
	if (id != ui_nobody && id != ui_used)
		for (uint8_t key = VK_PRIOR; key <= VK_DOWN; ++key)
			if (m_key_owners[key] == id)
				return key;
	return 0;
}

void s_ui_state::silence_keys(uint64_t id) noexcept {
	for (size_t key = 0; key < std::size(m_key_owners); ++key)
		if (m_key_owners[key] == id) {
			m_key_owners[key] = ui_used;
			m_silent_keys.set(key);
		}
}

// the next one of the last order that is still there, from the front again after the last
static uint64_t next_focus(const s_ui_state& state, uint64_t id) {
	const auto& last = state.m_last;
	const auto old = std::find_if(last.begin(), last.end(), [&](const s_ui_record& r) { return r.m_id == id; });
	for (size_t i = 1; old != last.end() && i < last.size(); ++i) {
		const auto& candidate = last[(static_cast<size_t>(old - last.begin()) + i) % last.size()];
		if (candidate.m_surface == old->m_surface && can_focus(candidate) && find_stop(state.m_records, candidate.m_id))
			return candidate.m_id;
	}
	return 0;
}

void s_ui_state::settle_owners() {
	// a delayed drag must not restart on a viewport that disappeared and came back
	for (auto& event : m_delayed) {
		if (!event.m_owner || event.m_owner == ui_used || called(event.m_owner))
			continue;
		const auto* owner = find_record(m_last, event.m_owner);
		if (owner && owner->m_role == ui_role::viewport)
			event.m_owner = ui_used;
	}
	for (uint64_t* const held : { &m_press, &m_right_press })
		if (*held && !called(*held))
			*held = 0;

	const auto tell = [&lost = m_edit.m_lost](uint64_t id) {
		if (id && std::find(lost.begin(), lost.end(), id) == lost.end())
			lost.push_back(id);
	};
	const auto lose = [&](s_ui_change& change) {
		tell(change.m_id);
		change = {};
	};
	lose(m_drag);
	lose(m_step);
	m_drag = std::exchange(m_next_drag, {});
	m_step = std::exchange(m_next_step, {});
	m_grab = std::exchange(m_next_grab, {});
	if (m_drag.m_id != m_press && !waits(*this, m_drag.m_id)) // the release can wait
		lose(m_drag);

	// Tab or a press opens it, also for a slider. nothing is lost before something was typed
	const auto untouched = [this](uint64_t id, const s_ui_event* end) {
		const s_ui_event* const opened = std::find_if(static_cast<const s_ui_event*>(m_events.data()), end, [id](const s_ui_event& event) { return event.m_opened == id; });
		return opened != end && std::none_of(opened, end, [id](const s_ui_event& event) {
			return event.m_owner == id && (event.m_input.m_type == input_event_type::text || event.m_input.m_type == input_event_type::key_down);
		});
	};
	if (m_exclusive.m_id && !called(m_exclusive.m_id) && !waits(*this, m_exclusive.m_id)) {
		if (!untouched(m_exclusive.m_id, m_events.data() + m_events.size()))
			tell(m_exclusive.m_id);
		m_exclusive = {};
	}
	for (const auto& event : m_events)
		if (event.m_ended && !called(event.m_ended) && !untouched(event.m_ended, &event))
			tell(event.m_ended);
	if (auto& lost = m_edit.m_lost; !lost.empty()) {
		m_output.m_lost_id = lost.front();
		lost.erase(lost.begin());
	}

	settle_popups(*this);
	if (m_press && m_viewport_button && m_popups.top()) {
		const auto* owner = find_record(m_records, m_press);
		if (!owner || owner->m_surface != m_popups.top())
			discard_input(m_press);
	}
	for (uint32_t i = 0; i < m_popups.m_count; ++i)
		if (auto& opener = m_popups.m_open[i].m_opener; opener && !find_stop(m_records, opener))
			opener = next_focus(*this, opener);
	if (m_focus && !find_stop(m_records, m_focus)) {
		m_focus = next_focus(*this, m_focus);
		redraw_after(0.f);
	}

	// something else came under a pointer that may rest from now on, as when the target has a size again. without one nobody sees it
	const auto* const top = m_has_pointer ? reachable(*this, m_records, m_pointer) : nullptr;
	const bool seen = m_target.m_x > 0.f && m_target.m_y > 0.f;
	if (seen && (can_hover(*this, top) ? top->m_id : 0) != m_hover)
		redraw_after(0.f);

	// the press that closes a popup must not be one for the host as well
	const bool popup = m_popups.top() != 0;
	const bool over = popup || (m_has_pointer && top_record(m_records, m_pointer));
	m_output.m_wants_mouse = m_ui_buttons || (over && !m_host_buttons);
	m_output.m_wants_keyboard = m_focus || m_exclusive.m_id || popup;
	m_output.m_wants_text = m_exclusive.m_id && !m_exclusive.m_capture;
}

bool s_ui_state::dragged(uint64_t id, s_pointf origin, s_pointf& out) noexcept {
	auto grab = m_grab.m_id == id ? m_grab : s_ui_grab{};
	if (m_rescaled)
		grab.m_offset = { m_last_pointer.m_x - origin.m_x, m_last_pointer.m_y - origin.m_y };
	bool held = false;
	const auto follow = [&](s_pointf pointer) {
		origin = { pointer.m_x - grab.m_offset.m_x, pointer.m_y - grab.m_offset.m_y };
		held = true;
	};

	for (const auto& event : m_events) {
		if (!m_has_owned || event.m_owner != id || event.m_input.m_button)
			continue;
		if (event.m_input.m_type == input_event_type::mouse_down) {
			grab = { id, { event.m_position.m_x - origin.m_x, event.m_position.m_y - origin.m_y } };
		} else if (event.m_input.m_type == input_event_type::mouse_up && grab.m_id) {
			follow(event.m_position);
			grab = {};
		}
	}
	if (m_press == id && grab.m_id) {
		follow(m_pointer);
		m_next_grab = grab;
	}
	if (held)
		out = origin;
	return held;
}
