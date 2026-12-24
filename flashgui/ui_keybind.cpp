#include "pch.h"
#include "ui_values.h"
#include <bitset>
#include <charconv>

using namespace fgui;

namespace {
	constexpr float refused_time = 1.2f; // seconds
	constexpr std::string_view waiting_text = "Press a key", refused_text = "Not allowed";
	// the first one that has room
	constexpr std::string_view waiting_texts[] = { waiting_text, ".." }, refused_texts[] = { "Not allowed, try another", refused_text, "No" }, empty_texts[] = { "None", "-" };
	constexpr uint16_t no_sign = 0xffff;

	struct s_key_name {
		uint8_t m_key;
		std::string_view m_name;
	};
	constexpr s_key_name key_names[] = {
		{ VK_LBUTTON, "Left mouse" }, { VK_RBUTTON, "Right mouse" }, { VK_MBUTTON, "Middle mouse" }, { VK_XBUTTON1, "Mouse 4" }, { VK_XBUTTON2, "Mouse 5" },
		{ VK_SHIFT, "Shift" }, { VK_CONTROL, "Ctrl" }, { VK_MENU, "Alt" }, { VK_LWIN, "Win" },
		{ VK_BACK, "Backspace" }, { VK_TAB, "Tab" }, { VK_RETURN, "Enter" }, { VK_ESCAPE, "Escape" }, { VK_SPACE, "Space" },
		{ VK_PRIOR, "Page Up" }, { VK_NEXT, "Page Down" }, { VK_END, "End" }, { VK_HOME, "Home" }, { VK_INSERT, "Insert" }, { VK_DELETE, "Delete" },
		{ VK_LEFT, "Left" }, { VK_UP, "Up" }, { VK_RIGHT, "Right" }, { VK_DOWN, "Down" },
		{ VK_CAPITAL, "Caps Lock" }, { VK_NUMLOCK, "Num Lock" }, { VK_SCROLL, "Scroll Lock" }, { VK_PAUSE, "Pause" }, { VK_CANCEL, "Break" }, { VK_SNAPSHOT, "Print" }, { VK_APPS, "Menu" },
		{ VK_MULTIPLY, "Num *" }, { VK_ADD, "Num +" }, { VK_SUBTRACT, "Num -" }, { VK_DECIMAL, "Num ." }, { VK_DIVIDE, "Num /" }, { VK_CLEAR, "Num 5" },
		{ VK_VOLUME_MUTE, "Mute" }, { VK_VOLUME_DOWN, "Volume Down" }, { VK_VOLUME_UP, "Volume Up" },
		{ VK_MEDIA_NEXT_TRACK, "Next Track" }, { VK_MEDIA_PREV_TRACK, "Previous Track" }, { VK_MEDIA_STOP, "Stop" }, { VK_MEDIA_PLAY_PAUSE, "Play" },
		{ VK_BROWSER_BACK, "Browser Back" }, { VK_BROWSER_FORWARD, "Browser Forward" }, { VK_BROWSER_REFRESH, "Browser Refresh" }, { VK_BROWSER_STOP, "Browser Stop" },
		{ VK_BROWSER_SEARCH, "Browser Search" }, { VK_BROWSER_FAVORITES, "Browser Favorites" }, { VK_BROWSER_HOME, "Browser Home" },
		{ VK_LAUNCH_MAIL, "Mail" }, { VK_LAUNCH_MEDIA_SELECT, "Media" }, { VK_LAUNCH_APP1, "App 1" }, { VK_LAUNCH_APP2, "App 2" }, { VK_SLEEP, "Sleep" },
		{ VK_KANA, "Kana" }, { VK_KANJI, "Kanji" }, { VK_CONVERT, "Convert" }, { VK_NONCONVERT, "Nonconvert" },
		{ 0xf0, "Alphanumeric" }, { 0xf1, "Katakana" }, { 0xf2, "Hiragana" }, { 0xf3, "Half Width" }, { 0xf4, "Full Width" }, // VK_DBE_ in ime.h
	};

	// in the order in which they are written
	struct s_modifier {
		uint8_t m_bit;
		uint8_t m_key;
	};
	constexpr s_modifier modifiers[] = { { modifier_super, VK_LWIN }, { modifier_ctrl, VK_CONTROL }, { modifier_alt, VK_MENU }, { modifier_shift, VK_SHIFT } };

	// left and right are the same
	uint8_t plain_key(uint8_t key) {
		switch (key) {
		case VK_LSHIFT:
		case VK_RSHIFT: return VK_SHIFT;
		case VK_LCONTROL:
		case VK_RCONTROL: return VK_CONTROL;
		case VK_LMENU:
		case VK_RMENU: return VK_MENU;
		case VK_RWIN: return VK_LWIN;
		default: return key;
		}
	}

	uint8_t modifier_of(uint8_t key) {
		for (const auto& modifier : modifiers)
			if (modifier.m_key == key)
				return modifier.m_bit;
		return 0;
	}

	uint8_t mouse_key(uint8_t button) { return button == 2 ? VK_MBUTTON : button == 3 ? VK_XBUTTON1 : VK_XBUTTON2; }

	void add(s_ui_shortcut_text& text, std::string_view part) {
		text.m_size += static_cast<uint8_t>(part.copy(text.m_text + text.m_size, std::size(text.m_text) - 1 - text.m_size));
	}

	void add_number(s_ui_shortcut_text& text, std::string_view name, int number) {
		add(text, name);
		char digits[4];
		add(text, { digits, static_cast<size_t>(std::to_chars(digits, std::end(digits), number).ptr - digits) });
	}

	// one that the fonts have. the upper bit is a dead key
	uint16_t ask_sign(uint8_t key) {
		const UINT sign = MapVirtualKeyW(key, MAPVK_VK_TO_CHAR) & 0xffff;
		return (sign > ' ' && sign < 0x7f) || (sign > 0xa0 && sign <= 0xff) ? static_cast<uint16_t>(sign) : no_sign;
	}

	uint16_t sign_of(s_ui_capture_state* known, uint8_t key) {
		if (!known)
			return ask_sign(key);
		if (const void* const layout = GetKeyboardLayout(0); known->m_layout != layout) {
			known->m_layout = layout;
			std::fill(std::begin(known->m_signs), std::end(known->m_signs), uint16_t(0));
		}
		auto& sign = known->m_signs[key];
		if (!sign)
			sign = ask_sign(key);
		return sign;
	}

	void add_key(s_ui_shortcut_text& text, uint8_t key, s_ui_capture_state* known) {
		for (const auto& entry : key_names)
			if (entry.m_key == key)
				return add(text, entry.m_name);
		if (key >= VK_F1 && key <= VK_F24)
			return add_number(text, "F", key - VK_F1 + 1);
		if (key >= VK_NUMPAD0 && key <= VK_NUMPAD9)
			return add_number(text, "Num ", key - VK_NUMPAD0);

		const uint16_t sign = (key >= '0' && key <= '9') || (key >= 'A' && key <= 'Z') ? key : sign_of(known, key);
		if (sign == no_sign)
			return add_number(text, "Key ", key);
		const char bytes[] = { static_cast<char>(0xc0 | sign >> 6), static_cast<char>(0x80 | (sign & 0x3f)) }, plain = static_cast<char>(sign);
		add(text, sign < 0x80 ? std::string_view(&plain, 1) : std::string_view(bytes, 2));
	}

	void add_modifiers(s_ui_shortcut_text& text, uint8_t held) {
		for (const auto& modifier : modifiers)
			if (held & modifier.m_bit) {
				add_key(text, modifier.m_key, nullptr);
				add(text, " + ");
			}
	}

	s_ui_shortcut_text text_of(s_ui_shortcut shortcut, s_ui_capture_state* known) {
		s_ui_shortcut_text text;
		if (shortcut.m_key) {
			const uint8_t key = plain_key(shortcut.m_key);
			add_modifiers(text, shortcut.m_modifiers & ~modifier_of(key));
			add_key(text, key, known);
		} else {
			add(text, "None");
		}
		return text;
	}

	s_ui_recording* find_recording(s_ui_state& state, uint64_t id) {
		if (id)
			for (auto& recording : state.m_capture.m_recordings)
				if (recording.m_id == id && recording.m_frame >= state.m_last_frame)
					return &recording;
		return nullptr;
	}

	// the router gives the whole keyboard only from the frame after the start on, and until the end of the frame in which a shortcut was
	// taken. what lies between is put right here, for the controls that are called later and for event_used after this call
	class c_recorder {
	public:
		c_recorder(s_ui_state& state, const s_ui_item& item, s_ui_shortcut& value, const s_ui_keybind_desc& desc, s_ui_result& result)
			: m_state(state), m_item(item), m_value(value), m_desc(desc), m_result(result), m_recording(find_recording(state, item.m_id)) {}

		void run();
		const s_ui_recording* recording() const { return m_recording; }

	private:
		bool starts(const s_ui_event& event) const;
		void start(const s_input_event& event);
		void stop();
		void cancel();
		void take(const s_ui_event& event);
		void down(uint8_t key);
		void up(uint8_t key);
		void refuse();

		void follow_up(s_ui_event& event);
		void claim(s_ui_event& event);
		void pass_on(s_ui_event& event);
		void tab(bool back);
		bool acted(uint64_t owner); // a control that was called before this one
		bool pressed_after(const s_ui_event& event) const;
		bool stays_down(const s_ui_event& event) const;
		void end(s_ui_event& event);
		bool waited(const s_ui_event& event) const { return static_cast<size_t>(&event - m_state.m_events.data()) < m_state.m_first_event; }

		s_ui_state& m_state;
		const s_ui_item& m_item;
		s_ui_shortcut& m_value;
		const s_ui_keybind_desc& m_desc;
		s_ui_result& m_result;
		s_ui_recording* m_recording;

		bool m_routed = false; // the router has given this event to the recording
		bool m_tabbed = false; // by a Tab that belongs to it
		std::bitset<256> m_claimed, m_passed; // keys that went down in this call, for it or for the host
		uint8_t m_claimed_buttons = 0, m_passed_buttons = 0;
	};

	bool c_recorder::starts(const s_ui_event& event) const {
		const auto& raw = event.m_input;
		if (event.m_owner != m_item.m_id)
			return false;
		return (raw.m_type == input_event_type::mouse_up && !raw.m_button && event.m_inside) ||
			(raw.m_type == input_event_type::key_down && !raw.m_repeat && (raw.m_key == VK_SPACE || raw.m_key == VK_RETURN) && (!m_routed || m_state.m_focus == m_item.m_id));
	}

	void c_recorder::start(const s_input_event& event) {
		m_result.m_activated = true;
		auto& recordings = m_state.m_capture.m_recordings;
		// another one can still wait for its call, or have begun in this frame
		m_recording = std::find_if(std::begin(recordings), std::end(recordings) - 1, [&](const s_ui_recording& other) { return !other.m_id || other.m_frame < m_state.m_last_frame; });
		*m_recording = {};
		m_recording->m_id = m_item.m_id;
		m_recording->m_held = event.m_modifiers;
		if (!m_state.m_exclusive.m_id)
			m_state.m_exclusive = { m_item.m_id, true };
	}

	void c_recorder::stop() {
		*m_recording = {};
		m_recording = nullptr;
		if (m_state.m_exclusive.m_id == m_item.m_id)
			m_state.m_exclusive = {};
	}

	void c_recorder::cancel() {
		m_result.m_cancelled = true;
		stop();
	}

	void c_recorder::down(uint8_t key) {
		auto& recording = *m_recording;
		recording.m_refused = 0.f;
		const uint8_t bit = modifier_of(key);
		if (!bit && recording.m_key)
			return;
		if (!bit)
			recording.m_key = key;
		recording.m_modifiers |= bit | recording.m_held;
	}

	// the first one that is let go of takes them all
	void c_recorder::up(uint8_t key) {
		const auto& recording = *m_recording;
		const uint8_t bit = modifier_of(key);
		if (bit ? !(recording.m_modifiers & bit) : recording.m_key != key)
			return;

		s_ui_shortcut shortcut{ recording.m_key, recording.m_modifiers };
		if (!recording.m_key) {
			if (recording.m_modifiers != bit) // several, but no key
				return refuse();
			shortcut = { key, 0 };
		}
		if (m_desc.m_clearable && !shortcut.m_modifiers && (shortcut.m_key == VK_BACK || shortcut.m_key == VK_DELETE))
			shortcut = {};
		else if (m_desc.m_accept && !m_desc.m_accept(shortcut, m_desc.m_user))
			return refuse();

		if (shortcut != m_value)
			m_result.m_changed = m_result.m_committed = true;
		m_value = shortcut;
		stop();
	}

	void c_recorder::refuse() {
		m_recording->m_key = m_recording->m_modifiers = 0;
		m_recording->m_refused = refused_time;
	}

	void c_recorder::take(const s_ui_event& event) {
		const auto& raw = event.m_input;
		m_recording->m_held = raw.m_modifiers;
		if (event.m_ended == m_item.m_id || (raw.m_type == input_event_type::cancel && !ends_buttons_only(raw.m_cancel)))
			return cancel();
		if (event.m_owner != m_item.m_id)
			return;

		switch (raw.m_type) {
		case input_event_type::mouse_down:
			if (raw.m_button >= 2)
				down(mouse_key(raw.m_button));
			break;
		case input_event_type::mouse_up:
			if (raw.m_button >= 2)
				up(mouse_key(raw.m_button));
			else if (!raw.m_button && event.m_inside)
				cancel(); // a second click
			break;
		case input_event_type::key_down:
			if (!raw.m_repeat)
				down(plain_key(raw.m_key));
			break;
		case input_event_type::key_up:
			up(plain_key(raw.m_key));
			break;
		default:
			break;
		}
	}

	bool c_recorder::acted(uint64_t owner) {
		const auto* const entry = owner == ui_nobody || owner == ui_used || owner == m_item.m_id ? nullptr : m_state.find(owner);
		return entry && entry->m_frame == m_state.m_frame && entry->m_kind != ui_entry::scroll;
	}

	bool c_recorder::pressed_after(const s_ui_event& event) const {
		const s_ui_event* const end = m_state.m_events.data() + m_state.m_events.size();
		return std::any_of(&event + 1, end, [](const s_ui_event& later) { return later.m_input.m_type == input_event_type::mouse_down && !later.m_input.m_button; });
	}

	// the router was through the whole frame already. it has to be told only of a press that is held at the end of it, or the same key
	// pressed once more would lose the owner that it got
	bool c_recorder::stays_down(const s_ui_event& event) const {
		const auto& raw = event.m_input;
		const bool button = raw.m_type == input_event_type::mouse_down;
		const s_ui_event* const end = m_state.m_events.data() + m_state.m_events.size();
		return std::none_of(&event + 1, end, [&](const s_ui_event& later) {
			const auto& other = later.m_input;
			if (other.m_type == input_event_type::cancel)
				return button || !ends_buttons_only(other.m_cancel);
			return button ? other.m_type == input_event_type::mouse_up && other.m_button == raw.m_button
				: other.m_type == input_event_type::key_up && other.m_key == raw.m_key;
		});
	}

	void c_recorder::end(s_ui_event& event) {
		event.m_ended = m_item.m_id;
		event.m_ending = ui_ending::cancel;
	}

	// a release and the repeats go where the press went, also after the end of the recording
	void c_recorder::follow_up(s_ui_event& event) {
		const auto& raw = event.m_input;
		const uint8_t key = raw.m_key, bit = static_cast<uint8_t>(1 << raw.m_button);
		if (raw.m_type == input_event_type::key_up || (raw.m_type == input_event_type::key_down && raw.m_repeat)) {
			if (!m_claimed[key] && !m_passed[key])
				return;
			event.m_owner = m_claimed[key] ? m_item.m_id : ui_nobody;
			if (raw.m_type == input_event_type::key_up) {
				m_claimed.reset(key);
				m_passed.reset(key);
			}
		} else if (raw.m_type == input_event_type::mouse_up && ((m_claimed_buttons | m_passed_buttons) & bit)) {
			event.m_owner = m_claimed_buttons & bit ? m_item.m_id : ui_nobody;
			m_claimed_buttons &= ~bit;
			m_passed_buttons &= ~bit;
			if (m_state.m_exclusive.m_id == m_item.m_id)
				m_state.m_exclusive.m_buttons &= ~bit;
		} else if (raw.m_type == input_event_type::cancel) {
			if (m_recording && m_claimed_buttons) // the router ends it itself, once it knows of it
				end(event);
			m_claimed_buttons = m_passed_buttons = 0;
			if (ends_buttons_only(raw.m_cancel))
				return;
			m_claimed.reset();
			m_passed.reset();
		}
	}

	// after the start in this frame: what the router would have given to the recording
	void c_recorder::claim(s_ui_event& event) {
		if (event.m_ended == m_item.m_id) // found out in the frame in which it waited
			return;
		const auto& raw = event.m_input;
		const uint8_t bit = static_cast<uint8_t>(1 << raw.m_button);
		switch (raw.m_type) {
		case input_event_type::key_down:
			if (raw.m_repeat || acted(event.m_owner))
				return;
			if (event.m_opened) // a field that Tab opened has the keyboard already
				return end(event);
			event.m_owner = m_item.m_id;
			m_claimed.set(raw.m_key);
			if (stays_down(event))
				m_state.m_key_owners[raw.m_key] = m_item.m_id;
			if (raw.m_key == VK_ESCAPE)
				return end(event);
			m_tabbed |= raw.m_key == VK_TAB && !pressed_after(event);
			if (raw.m_key == VK_APPS)
				m_result.m_context = false;
			break;
		case input_event_type::text:
			if (!acted(event.m_owner))
				event.m_owner = m_item.m_id;
			break;
		case input_event_type::mouse_down:
			if (!raw.m_button) {
				if (event.m_owner != m_item.m_id)
					end(event);
				return;
			}
			if (raw.m_button == 1)
				m_result.m_context = false;
			event.m_owner = m_item.m_id;
			m_claimed_buttons |= bit;
			if (stays_down(event)) {
				m_state.m_ui_buttons |= bit;
				m_state.m_host_buttons &= ~bit;
				if (raw.m_button == 1)
					m_state.m_right_press = 0;
			}
			if (m_state.m_exclusive.m_id == m_item.m_id)
				m_state.m_exclusive.m_buttons |= bit;
			break;
		default:
			break;
		}
	}

	void c_recorder::tab(bool back) {
		// move_focus looks among the windows of the last frame, but the one around this control was called already
		auto* const end = m_state.m_windows + m_state.m_window_count;
		auto* const window = std::find_if(m_state.m_windows, end, [&](const s_ui_window& w) { return w.m_id == m_state.m_layout.m_surface; });
		if (window != end)
			window->m_frame = m_state.m_last_frame;
		m_state.move_focus(back);
		if (window != end)
			window->m_frame = m_state.m_frame;
	}

	// after the end in this frame: where it would have gone without the recording
	void c_recorder::pass_on(s_ui_event& event) {
		const auto& raw = event.m_input;
		const uint8_t key = raw.m_key, bit = static_cast<uint8_t>(1 << raw.m_button);
		const uint64_t field = m_state.m_exclusive.m_id; // that a Tab came to
		const auto give_to = [&](uint64_t owner) {
			if (owner == ui_nobody && waited(event)) // the host was told that it is used
				owner = ui_used;
			event.m_owner = owner;
			m_passed[key] = owner == ui_nobody;
			if (stays_down(event))
				m_state.m_key_owners[key] = owner;
		};
		if (event.m_ended == m_item.m_id) {
			if (raw.m_type != input_event_type::key_down || field)
				return;
			if (const uint32_t depth = m_state.m_popups.live())
				close_popups(m_state, depth - 1);
			else
				give_to(ui_nobody);
			return;
		}
		if (event.m_owner != m_item.m_id)
			return;

		switch (raw.m_type) {
		case input_event_type::key_down: {
			if (raw.m_repeat)
				return;
			const bool command = (raw.m_modifiers & (modifier_ctrl | modifier_alt | modifier_super)) != 0, here = m_state.m_focus == m_item.m_id;
			if (key == VK_TAB) {
				if (!command && here && !pressed_after(event)) {
					tab((raw.m_modifiers & modifier_shift) != 0);
					event.m_opened = m_state.m_exclusive.m_id;
				}
				give_to(ui_used);
			} else if (field) {
				give_to(acted(field) ? ui_used : field);
			} else if (key == VK_APPS && here) {
				m_result.m_context = true;
			} else {
				// what the next control or an area around this one would have taken is dropped, that is less than doing it wrong
				const bool navigates = key == VK_RETURN || key == VK_APPS || (key >= VK_SPACE && key <= (here ? VK_HOME : VK_DOWN));
				if (command || !navigates)
					give_to(ui_nobody);
			}
			break;
		}
		case input_event_type::text:
			event.m_owner = field && !acted(field) ? field : ui_used;
			break;
		case input_event_type::mouse_down:
			if (raw.m_button && !waited(event) && !m_state.m_popups.top() && !m_state.top_record(m_state.m_last, event.m_position)) {
				event.m_owner = ui_nobody;
				m_passed_buttons |= bit;
				if (stays_down(event)) {
					m_state.m_host_buttons |= bit;
					m_state.m_ui_buttons &= ~bit;
				}
			}
			break;
		default:
			break;
		}
	}

	void c_recorder::run() {
		if (m_recording) {
			m_result.m_context = false; // the right button and the menu key were for the recording
			m_recording->m_refused = (std::max)(m_recording->m_refused - m_state.m_elapsed, 0.f);
			if (m_state.m_interrupted || !m_item.m_enabled)
				cancel();
		}
		m_routed = m_recording != nullptr;
		const bool began_before = m_routed;
		// one call tells of one recording, the next one and all that belongs to it comes again
		const s_ui_event* next = nullptr;
		bool next_goes_on = false;
		// a modifier can be let go of that the host has
		if ((m_state.m_has_owned || m_recording) && m_item.m_id && m_item.m_enabled)
			for (auto& event : m_state.m_events) {
				follow_up(event);
				if (m_recording) {
					if (!m_routed)
						claim(event);
					take(event);
				} else if (next_goes_on) {
					if (!m_routed)
						claim(event);
				} else if (starts(event)) {
					next_goes_on = reported(m_result);
					if (!next_goes_on)
						start(event.m_input);
					else if (!next)
						next = &event;
				} else if (m_routed || waited(event)) {
					pass_on(event);
				}
				if (event.m_ended == m_item.m_id)
					m_routed = next_goes_on = false;
				if (event.m_input.m_type == input_event_type::cancel && !ends_buttons_only(event.m_input.m_cancel))
					next_goes_on = false;
			}
		if (next)
			postpone(m_state, m_item.m_id, next, true);
		if (m_tabbed)
			m_state.set_focus(m_item.m_id, true);
		// a popup around it can have closed in the meantime
		if (m_recording && !began_before && (m_state.m_focus != m_item.m_id || m_state.m_exclusive.m_id != m_item.m_id))
			cancel();
		if (!m_recording)
			return;
		m_recording->m_frame = m_state.m_frame;
		if (m_recording->m_refused > 0.f)
			m_state.redraw_after(m_recording->m_refused);
	}
}

// only its release tells that a modifier was pressed for itself, and that is how keybind records it. what goes on in the ui by then comes first
void s_ui_state::watch_modifiers(s_ui_event& event) noexcept {
	const auto& raw = event.m_input;
	auto& down = m_capture.m_down_modifiers;
	auto& alone = m_capture.m_alone_modifier;
	const uint8_t bit = modifier_of(plain_key(raw.m_key));
	switch (raw.m_type) {
	case input_event_type::key_down:
		if (!bit) {
			// also by a repeat, its press can lie in a frame that the ui did not see
			m_capture.m_down_keys.set(raw.m_key);
			alone = 0;
			break;
		}
		if (raw.m_repeat || (down & bit)) // polled keys have the left one beside the one that stands for both
			break;
		down |= bit;
		alone = (raw.m_modifiers & ~bit) || raw.m_buttons || m_capture.m_down_keys.any() ? 0 : bit;
		break;
	case input_event_type::key_up:
		if (!bit)
			m_capture.m_down_keys.reset(raw.m_key);
		if (!bit || (raw.m_modifiers & bit)) // the other one is still held
			break;
		event.m_alone = (alone & bit) && !m_exclusive.m_id && !m_popups.modal();
		down &= ~bit;
		alone &= ~bit;
		break;
	case input_event_type::mouse_down:
	case input_event_type::wheel:
	case input_event_type::cancel:
		alone = 0;
		break;
	default:
		break;
	}
}

// the release has to belong to whom its press belonged
static void follow_shortcut_buttons(s_ui_state& state) {
	auto& capture = state.m_capture;
	if (capture.m_shortcut_frame == state.m_frame)
		return;
	if (capture.m_shortcut_frame + 1 != state.m_frame)
		capture.m_shortcut_buttons = 0; // nobody asked meanwhile, and it can be another press
	capture.m_shortcut_frame = state.m_frame;
	for (size_t i = state.m_first_event; i < state.m_events.size() && capture.m_shortcut_buttons; ++i) {
		auto& event = state.m_events[i];
		const auto& raw = event.m_input;
		const uint8_t bit = static_cast<uint8_t>(1 << raw.m_button);
		if (raw.m_type == input_event_type::cancel) {
			capture.m_shortcut_buttons = 0;
		} else if (raw.m_type == input_event_type::mouse_up && (capture.m_shortcut_buttons & bit)) {
			event.m_owner = ui_used;
			capture.m_shortcut_buttons &= ~bit;
		}
	}
}

// with its text, its repeats and its release
static void use_press(s_ui_state& state, size_t index) {
	auto& events = state.m_events;
	const auto press = events[index].m_input;
	const bool button = press.m_type == input_event_type::mouse_down;
	bool types = !button;
	events[index].m_owner = ui_used;
	for (size_t i = index + 1; i < events.size(); ++i) {
		auto& event = events[i];
		const auto& raw = event.m_input;
		if (raw.m_type == input_event_type::cancel)
			return;
		const bool own = button ? raw.m_type == input_event_type::mouse_up && raw.m_button == press.m_button
			: (raw.m_type == input_event_type::key_down || raw.m_type == input_event_type::key_up) && raw.m_key == press.m_key;
		types &= own || raw.m_type != input_event_type::key_down;
		if (own || (types && raw.m_type == input_event_type::text))
			event.m_owner = ui_used;
		if (own && raw.m_type != input_event_type::key_down)
			return;
	}
	if (button) {
		state.m_capture.m_shortcut_buttons |= static_cast<uint8_t>(1 << press.m_button);
	} else {
		state.m_key_owners[press.m_key] = ui_used;
		state.m_capture.m_shortcut_key = press.m_key;
	}
}

// for what has the focus: a field opens by any sign, a number box by those of a number, a list jumps to a letter. the router knows it
// only by the text, which can come a frame after its key
static bool is_typed(const s_ui_state& state, const s_input_event& press) {
	const uint8_t key = press.m_key, command = press.m_modifiers & (modifier_ctrl | modifier_alt | modifier_super);
	const bool number = (key >= '0' && key <= '9') || (key >= VK_NUMPAD0 && key <= VK_NUMPAD9) || key == VK_SUBTRACT || key == VK_DECIMAL ||
		key == VK_OEM_MINUS || key == VK_OEM_PERIOD || key == VK_OEM_COMMA;
	const bool sign = number || key == VK_SPACE || (key >= 'A' && key <= 'Z') || (key >= VK_MULTIPLY && key <= VK_DIVIDE) || (key >= VK_OEM_1 && key <= VK_OEM_102);
	if (!sign || command)
		return false;
	return std::any_of(state.m_last.begin(), state.m_last.end(), [&](const s_ui_record& record) {
		const bool takes = (record.m_keys & keys_letters) || ((record.m_keys & keys_text) && (number || record.m_role == ui_role::text_field));
		return takes && record.m_id == state.m_focus;
	});
}

bool c_ui_context::shortcut_pressed(s_ui_shortcut shortcut) {
	auto& state = *m_state;
	const uint8_t key = plain_key(shortcut.m_key), bit = modifier_of(key);
	if (!key)
		return false;

	follow_shortcut_buttons(state);
	for (size_t i = state.m_first_event; i < state.m_events.size(); ++i) {
		auto& event = state.m_events[i];
		const auto& raw = event.m_input;
		if (event.m_owner != ui_nobody)
			continue;
		if (bit) {
			// not used: the program was told of the press before, and would wait for the release
			if (raw.m_type == input_event_type::key_up && plain_key(raw.m_key) == key && !(shortcut.m_modifiers & ~bit) && std::exchange(event.m_alone, false))
				return true;
			continue;
		}
		if (raw.m_modifiers != shortcut.m_modifiers)
			continue;
		if ((raw.m_type == input_event_type::key_down && !raw.m_repeat && plain_key(raw.m_key) == key && !is_typed(state, raw)) ||
			(raw.m_type == input_event_type::mouse_down && raw.m_button >= 2 && mouse_key(raw.m_button) == key)) {
			use_press(state, i);
			return true;
		}
	}
	return false;
}

s_ui_shortcut_text fgui::shortcut_text(s_ui_shortcut shortcut) noexcept {
	return text_of(shortcut, nullptr);
}

s_ui_result c_ui_context::keybind(c_ui_key key, std::string_view label, s_ui_shortcut& value, const s_ui_keybind_desc& desc) {
	auto& state = *m_state;
	if (!state.ready(key))
		return {};

	const auto& metrics = state.m_style.m_metrics;
	const s_ui_font font{ metrics.m_text };
	// with room for what it says while recording, so nothing moves then
	const float words = (std::max)({ state.measure(text_of(value, &state.m_capture), font).m_x, state.measure(waiting_text, font).m_x, state.measure(refused_text, font).m_x });
	const auto places = place_labelled(state, label, (std::max)(words + 2.f * metrics.m_control_padding, metrics.m_value_min));
	const auto& box = places.m_control;
	const auto item = state.add_item(key, ui_role::keybind, box, box);
	state.m_layout.m_named_bounds = places.m_whole;
	auto result = state.look_at(item);
	c_recorder recorder(state, item, value, desc, result);
	recorder.run();
	if (!state.visible(places.m_whole))
		return result;

	const auto* const recording = recorder.recording();
	const bool refused = recording && recording->m_refused > 0.f;
	auto inside = box;
	inside.m_left += metrics.m_control_padding;
	inside.m_right -= metrics.m_control_padding;
	const auto add_first = [&](s_ui_shortcut_text& to, const auto& texts) {
		const float room = static_cast<float>(inside.width()) + 1.f / state.m_scale; // like draw_text
		const auto* fitting = std::begin(texts);
		while (fitting + 1 != std::end(texts) && state.measure(*fitting, font).m_x > room)
			++fitting;
		add(to, *fitting);
	};
	s_ui_shortcut_text text;
	auto ink = !item.m_enabled ? ui_color::text_disabled : value.m_key ? ui_color::text_primary : ui_color::text_muted;
	if (refused) {
		add_first(text, refused_texts);
		ink = ui_color::status_error;
	} else if (recording) {
		ink = ui_color::accent_capture;
		const uint8_t held = recording->m_modifiers | recording->m_held;
		add_modifiers(text, held);
		if (recording->m_key)
			add_key(text, recording->m_key, &state.m_capture);
		else if (held)
			add(text, "..");
		else
			add_first(text, waiting_texts);
	} else if (value.m_key) {
		text = text_of(value, &state.m_capture);
	} else {
		add_first(text, empty_texts);
	}

	s_ui_paint face;
	face.m_part = ui_part::field;
	face.m_bounds = box;
	face.m_hover = item.m_hover;
	face.m_press = item.m_press;
	face.m_enabled = item.m_enabled;
	face.m_editing = face.m_selected = recording != nullptr;
	face.m_error = refused;
	state.paint(face);

	state.draw_text(item.m_id, inside, text, font, ink, ui_align::center);
	state.draw_text(item.m_id, places.m_label, label, font, item.m_enabled ? ui_color::text_primary : ui_color::text_disabled, ui_align::start);
	state.paint_focus(item, box);
	return result;
}
