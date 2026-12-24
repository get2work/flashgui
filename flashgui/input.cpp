#include "pch.h"
#include "include/flashgui/input.h"
#include <bit>
#include <cmath>

using namespace fgui;

namespace fgui {
	c_input input;
}

void c_input::set_mouse_position(vec2i pos) {
	std::lock_guard<std::mutex> lock(m_lock);
	apply_position(pos);
	report_position(pos);
}

void c_input::apply_position(vec2i pos) {
	m_source.m_last_cancel = input_cancel::none;
	m_pending.mouse_pos = pos;
	m_pending.has_mouse_pos = true;
	m_pending.has_mouse = true;
}

void c_input::add_mouse_delta(vec2i delta) {
	std::lock_guard<std::mutex> lock(m_lock);
	m_pending.mouse_delta += delta;
	m_pending.has_mouse = true;
}

void c_input::set_mouse_button(int button, bool down) {
	if (button < 0 || button >= 5)
		return;

	std::lock_guard<std::mutex> lock(m_lock);
	apply_button(button, down);
	report_button(button, down, false);
}

void c_input::apply_button(int button, bool down) {
	m_source.m_last_cancel = input_cancel::none;
	m_pending.has_mouse = true;

	// a polled source repeats the state every frame, only a change is an edge. an up without a down is no click
	if (m_pending.mouse_down[button] == down)
		return;

	const auto now = std::chrono::steady_clock::now();
	m_pending.mouse_down[button] = down;

	if (down) {
		m_pending.mouse_down_time[button] = now;
		m_pending.mouse_pressed[button] = true;
		m_pending.long_press_reported[button] = false;
		return;
	}

	m_pending.mouse_released[button] = true;

	// decided here, a hold that crossed the threshold after the last begin_frame is still a long press
	if (now - m_pending.mouse_down_time[button] < m_pending.long_press_threshold)
		m_pending.mouse_clicked[button] = true;
	else if (!m_pending.long_press_reported[button]) {
		m_pending.mouse_long_pressed[button] = true;
		m_pending.long_press_reported[button] = true;
	}
}

void c_input::add_scroll(float notches) {
	// a nan would stay in the carried fraction for good
	if (!std::isfinite(notches))
		return;

	std::lock_guard<std::mutex> lock(m_lock);
	apply_scroll(notches);
	report_wheel(vec2f(0.f, notches));
}

void c_input::add_scroll_horizontal(float notches) {
	if (!std::isfinite(notches))
		return;

	std::lock_guard<std::mutex> lock(m_lock);
	m_pending.has_mouse = true;
	report_wheel(vec2f(notches, 0.f));
}

void c_input::apply_scroll(float notches) {
	// bounded, so begin_frame's cast to int cannot overflow
	m_pending.scroll = std::clamp(m_pending.scroll + notches, -1e6, 1e6);
	m_pending.has_mouse = true;
}

void c_input::set_key(int vk, bool down) {
	if (vk < 0 || vk >= 256)
		return;

	std::lock_guard<std::mutex> lock(m_lock);
	apply_key(vk, down);
	report_key(vk, down, false);
}

void c_input::apply_key(int vk, bool down) {
	uint64_t keys[4] = { m_pending.key_down[0], m_pending.key_down[1], m_pending.key_down[2], m_pending.key_down[3] };
	const uint64_t bit = 1ull << (vk & 63);
	keys[vk >> 6] = down ? keys[vk >> 6] | bit : keys[vk >> 6] & ~bit;

	apply_keys(keys);
}

void c_input::set_keys(const bool (&down)[256]) {
	uint64_t keys[4] = {};
	for (int vk = 0; vk < 256; ++vk)
		keys[vk >> 6] |= uint64_t(down[vk]) << (vk & 63);

	std::lock_guard<std::mutex> lock(m_lock);
	apply_keys(keys);
	report_keys(keys);
}

void c_input::set_keys_from_bits(const uint8_t* bits) {
	if (!bits)
		return;

	uint64_t keys[4] = {};
	for (int vk = 0; vk < 256; ++vk)
		keys[vk >> 6] |= uint64_t((bits[vk >> 2] >> ((vk & 3) * 2)) & 1) << (vk & 63);

	std::lock_guard<std::mutex> lock(m_lock);
	apply_keys(keys);
	report_keys(keys);
}

// a whole snapshot is four words, the edges come from comparing them with the last one
void c_input::apply_keys(const uint64_t (&down)[4]) {
	m_source.m_last_cancel = input_cancel::none;
	for (int i = 0; i < 4; ++i) {
		const uint64_t changed = down[i] ^ m_pending.key_down[i];
		m_pending.key_pressed[i] |= changed & down[i];
		m_pending.key_released[i] |= changed & ~down[i];
		m_pending.key_down[i] = down[i];
	}

	m_pending.has_keyboard = true;
}

static char32_t join_surrogates(wchar_t high, wchar_t low) {
	return 0x10000 + ((static_cast<char32_t>(high) - 0xd800) << 10) + (static_cast<char32_t>(low) - 0xdc00);
}

void c_input::add_text(wchar_t ch) {
	std::lock_guard<std::mutex> lock(m_lock);
	m_pending.has_keyboard = true;

	// WM_CHAR sends a character outside the bmp as two messages, a begin_frame between them must not split it. a lone half is dropped
	if (IS_HIGH_SURROGATE(ch)) {
		m_pending.high_surrogate = ch;
		return;
	}

	if (IS_LOW_SURROGATE(ch)) {
		if (m_pending.high_surrogate) {
			m_pending.text += m_pending.high_surrogate;
			m_pending.text += ch;
			report_text(join_surrogates(m_pending.high_surrogate, ch));
		}
		m_pending.high_surrogate = 0;
		return;
	}

	m_pending.high_surrogate = 0;
	m_pending.text += ch;
	report_text(ch);
}

void c_input::apply_text(char32_t codepoint) {
	m_pending.has_keyboard = true;
	m_pending.high_surrogate = 0;

	if (codepoint >= 0x10000) {
		m_pending.text += static_cast<wchar_t>(0xd800 + ((codepoint - 0x10000) >> 10));
		codepoint = 0xdc00 + ((codepoint - 0x10000) & 0x3ff);
	}
	m_pending.text += static_cast<wchar_t>(codepoint);
}

void c_input::add_text(std::wstring_view text) {
	std::lock_guard<std::mutex> lock(m_lock);
	m_pending.text += text;
	m_pending.has_keyboard = true;

	for (size_t i = 0; i < text.size(); ++i) {
		if (i + 1 < text.size() && IS_SURROGATE_PAIR(text[i], text[i + 1])) {
			report_text(join_surrogates(text[i], text[i + 1]));
			++i;
		}
		else {
			report_text(text[i]);
		}
	}
}

static bool printable(char32_t codepoint) {
	const bool control = codepoint < 32 || (codepoint >= 0x7f && codepoint < 0xa0);
	return !control && codepoint <= 0x10ffff && (codepoint < 0xd800 || codepoint > 0xdfff);
}

static bool valid_event(const s_input_event& event) {
	switch (event.m_type) {
	case input_event_type::mouse_move:
	case input_event_type::key_down:
	case input_event_type::key_up:
	case input_event_type::cancel:
		return true;
	case input_event_type::mouse_down:
	case input_event_type::mouse_up:
		return event.m_button < 5;
	case input_event_type::wheel:
		return std::isfinite(event.m_wheel.x) && std::isfinite(event.m_wheel.y);
	case input_event_type::text:
		return printable(event.m_codepoint);
	default:
		return false;
	}
}

void c_input::push(const s_input_event& event) {
	if (!valid_event(event))
		return;

	std::lock_guard<std::mutex> lock(m_lock);

	if (event.m_type == input_event_type::cancel) {
		report_cancel(event.m_cancel);
		return;
	}

	m_source.m_modifiers = event.m_modifiers;

	// the event carries it, a move in front of it would only repeat it
	if (event.m_has_position && event.m_type != input_event_type::mouse_move) {
		m_source.m_position = event.m_position;
		m_source.m_has_position = true;
	}

	switch (event.m_type) {
	case input_event_type::mouse_move:
		apply_position(event.m_position);
		report_position(event.m_position);
		break;
	case input_event_type::mouse_down:
	case input_event_type::mouse_up: {
		const bool down = event.m_type == input_event_type::mouse_down;
		apply_button(event.m_button, down);
		report_button(event.m_button, down, true);
		break;
	}
	case input_event_type::wheel:
		// the snapshot does not know the horizontal one
		if (event.m_wheel.y != 0.f || event.m_wheel.x == 0.f)
			apply_scroll(event.m_wheel.y);
		report_wheel(event.m_wheel);
		break;
	case input_event_type::key_down:
	case input_event_type::key_up: {
		const bool down = event.m_type == input_event_type::key_down;
		apply_key(event.m_key, down);
		report_key(event.m_key, down, true, event.m_repeat);
		break;
	}
	case input_event_type::text:
		apply_text(event.m_codepoint);
		report_text(event.m_codepoint);
		break;
	default:
		break;
	}
}

void c_input::check_buttons(uint8_t held) {
	std::lock_guard<std::mutex> lock(m_lock);
	m_source.m_last_cancel = input_cancel::none;

	if (m_source.m_buttons & ~held)
		report_cancel(input_cancel::lost_release);
	m_source.m_silent_buttons &= held;
}

void c_input::set_long_press_threshold(std::chrono::milliseconds threshold) {
	std::lock_guard<std::mutex> lock(m_lock);
	m_pending.long_press_threshold = threshold;
}

// the matching ups go to whichever window gets focus, so nothing would ever release these
void c_input::clear() {
	clear_for(input_cancel::cleared);
}

void c_input::clear_for(input_cancel reason) {
	std::lock_guard<std::mutex> lock(m_lock);
	release_all();
	report_cancel(reason);
}

void c_input::cancel(input_cancel reason) {
	std::lock_guard<std::mutex> lock(m_lock);
	report_cancel(reason);
}

void c_input::release_all() {
	for (int i = 0; i < 5; i++) {
		if (m_pending.mouse_down[i])
			m_pending.mouse_released[i] = true;
		m_pending.mouse_down[i] = false;
	}

	for (int i = 0; i < 4; i++) {
		m_pending.key_released[i] |= m_pending.key_down[i];
		m_pending.key_down[i] = 0;
	}
}

uint8_t c_input::modifiers() const {
	const auto down = [&](int vk) { return (m_pending.key_down[vk >> 6] >> (vk & 63) & 1) != 0; };
	uint8_t result = m_source.m_modifiers;

	if (down(VK_SHIFT) || down(VK_LSHIFT) || down(VK_RSHIFT))
		result |= modifier_shift;
	if (down(VK_CONTROL) || down(VK_LCONTROL) || down(VK_RCONTROL))
		result |= modifier_ctrl;
	if (down(VK_MENU) || down(VK_LMENU) || down(VK_RMENU))
		result |= modifier_alt;
	if (down(VK_LWIN) || down(VK_RWIN))
		result |= modifier_super;
	return result;
}

// a move or wheel continues the one before it, nothing passes an edge
bool c_input::merge(const s_input_event& event) {
	if (!m_source.m_next.m_count)
		return false;

	auto& last = m_source.m_unread[m_source.m_next.m_count - 1];
	const vec2i pos = m_source.m_position;
	if (last.m_type != event.m_type || last.m_modifiers != modifiers())
		return false;
	if (event.m_type == input_event_type::wheel && (last.m_position.x != pos.x || last.m_position.y != pos.y))
		return false;

	last.m_time = std::chrono::steady_clock::now();
	last.m_position = pos;
	last.m_wheel = vec2f(last.m_wheel.x + event.m_wheel.x, last.m_wheel.y + event.m_wheel.y);
	return true;
}

void c_input::report(s_input_event event) {
	event.m_order = m_source.m_order++;
	event.m_time = std::chrono::steady_clock::now();
	event.m_position = m_source.m_position;
	event.m_has_position = m_source.m_has_position;
	event.m_modifiers = modifiers();
	event.m_buttons = m_source.m_buttons;
	m_source.m_last_cancel = event.m_cancel;
	m_source.m_unread[m_source.m_next.m_count++] = event;
}

// for one edge and a cancel in front of it. before the edge changes what is held, an overflow changes that too
void c_input::make_room() {
	if (m_source.m_next.m_count + 2 > input_event_capacity)
		report_overflow();
}

void c_input::report_overflow() {
	// nobody saw their numbers
	m_source.m_order = m_source.m_next.m_first_order;
	m_source.m_next.m_count = 0;
	m_source.m_next.m_position = m_source.m_position;
	m_source.m_next.m_has_position = m_source.m_has_position;

	// an earlier overflow cancel is among what was dropped
	m_source.m_last_cancel = input_cancel::none;
	report_cancel(input_cancel::overflow);
}

void c_input::report_cancel(input_cancel reason) {
	if (reason == input_cancel::none)
		return;

	const bool buttons_only = reason == input_cancel::capture_loss || reason == input_cancel::lost_release;
	if (buttons_only && !m_source.m_buttons)
		return;

	m_source.m_silent_buttons |= m_source.m_buttons;
	m_source.m_buttons = 0;

	if (!buttons_only) {
		for (int i = 0; i < 4; ++i) {
			m_source.m_silent_keys[i] |= m_source.m_keys[i];
			m_source.m_keys[i] = 0;
		}

		// after an overflow the source is still the same and its keys are known
		if (reason != input_cancel::overflow) {
			m_source.m_has_baseline = false;
			m_source.m_modifiers = 0;
		}
	}

	// a source without focus can clear every frame, and says nothing else meanwhile
	if (m_source.m_last_cancel == reason)
		return;

	make_room();

	s_input_event event;
	event.m_type = input_event_type::cancel;
	event.m_cancel = reason;
	report(event);
}

void c_input::report_position(vec2i pos) {
	if (m_source.m_has_position && m_source.m_position.x == pos.x && m_source.m_position.y == pos.y)
		return;

	m_source.m_position = pos;
	m_source.m_has_position = true;

	s_input_event event;
	event.m_type = input_event_type::mouse_move;
	if (merge(event))
		return;

	make_room();
	report(event);
}

void c_input::report_button(int button, bool down, bool new_press) {
	const uint8_t bit = static_cast<uint8_t>(1 << button);
	const auto no_event = [&] {
		if (down)
			return !new_press && ((m_source.m_buttons | m_source.m_silent_buttons) & bit) != 0;

		m_source.m_silent_buttons &= ~bit;
		return (m_source.m_buttons & bit) == 0;
	};

	if (no_event())
		return;

	// asked again, an overflow ends what was held
	make_room();
	if (no_event())
		return;

	if (down) {
		if (m_source.m_buttons & bit)
			report_cancel(input_cancel::lost_release);
		m_source.m_silent_buttons &= ~bit;
		m_source.m_buttons |= bit;
	}
	else {
		m_source.m_buttons &= ~bit;
	}

	s_input_event event;
	event.m_type = down ? input_event_type::mouse_down : input_event_type::mouse_up;
	event.m_button = static_cast<uint8_t>(button);
	report(event);
}

// bits of VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1 and VK_XBUTTON2, they are reported as buttons
static constexpr uint64_t mouse_keys = 0x76;

void c_input::report_key(int vk, bool down, bool new_press, bool repeat) {
	const uint64_t bit = 1ull << (vk & 63);

	// the input method took the key, the up has the real one
	if (vk == VK_PROCESSKEY || (vk < 64 && (mouse_keys & bit)))
		return;

	auto& keys = m_source.m_keys[vk >> 6];
	auto& silent = m_source.m_silent_keys[vk >> 6];
	const auto no_event = [&] {
		if (!down) {
			silent &= ~bit;
			return !(keys & bit);
		}
		if (!new_press)
			return ((keys | silent) & bit) != 0;

		// its press was before the focus or before a cancel
		if (repeat && !(keys & bit)) {
			silent |= bit;
			return true;
		}
		return false;
	};

	if (no_event())
		return;

	make_room();
	if (no_event())
		return;

	const bool held = (keys & bit) != 0;
	silent &= ~bit;
	keys = down ? keys | bit : keys & ~bit;

	s_input_event event;
	event.m_type = down ? input_event_type::key_down : input_event_type::key_up;
	event.m_key = static_cast<uint8_t>(vk);
	event.m_repeat = down && held;
	report(event);
}

void c_input::report_keys(const uint64_t (&down)[4]) {
	m_source.m_modifiers = 0;
	const bool baseline = !m_source.m_has_baseline;
	m_source.m_has_baseline = true;

	for (int i = 0; i < 4; ++i) {
		const uint64_t now = i ? down[i] : down[i] & ~mouse_keys;
		if (baseline)
			m_source.m_silent_keys[i] |= now & ~m_source.m_keys[i];

		for (uint64_t changed = now ^ (m_source.m_keys[i] | m_source.m_silent_keys[i]); changed; changed &= changed - 1) {
			const int bit = std::countr_zero(changed);
			report_key(i * 64 + bit, (now >> bit) & 1, false);
		}
	}
}

void c_input::report_wheel(vec2f notches) {
	if (notches.x == 0.f && notches.y == 0.f)
		return;

	s_input_event event;
	event.m_type = input_event_type::wheel;
	event.m_wheel = vec2f(std::clamp(notches.x, -1e6f, 1e6f), std::clamp(notches.y, -1e6f, 1e6f));
	if (merge(event))
		return;

	make_room();
	report(event);
}

void c_input::report_text(char32_t codepoint) {
	if (!printable(codepoint))
		return;

	make_room();

	s_input_event event;
	event.m_type = input_event_type::text;
	event.m_codepoint = codepoint;
	report(event);
}

// caller holds m_lock
void c_input::publish_events() {
	auto& next = m_source.m_next;
	if (m_events.m_count + next.m_count > input_event_capacity) {
		next.m_first_order = m_events.m_first_order;
		next.m_buttons = m_events.m_buttons;
		report_overflow();
		m_events.m_count = 0;
	}

	if (!m_events.m_count) {
		m_events = next;
		m_events.m_data = m_published;
		m_events.m_count = 0;
	}

	std::copy_n(m_source.m_unread, next.m_count, m_published + m_events.m_count);
	m_events.m_count += next.m_count;

	next.m_count = 0;
	next.m_first_order = m_source.m_order;
	next.m_position = m_source.m_position;
	next.m_has_position = m_source.m_has_position;
	next.m_buttons = m_source.m_buttons;
}

// merges, so publishing twice in a frame loses nothing
void c_input::begin_frame() {
	std::lock_guard<std::mutex> lock(m_lock);
	const auto now = std::chrono::steady_clock::now();

	if (m_pending.has_mouse_pos) {
		if (m_has_mouse_pos)
			m_state.mouse_delta += m_pending.mouse_pos - m_state.mouse_pos;
		m_state.mouse_pos = m_pending.mouse_pos;
		m_has_mouse_pos = true;
	}

	m_state.mouse_delta += m_pending.mouse_delta;
	m_pending.mouse_delta = vec2i();

	// within a hair of a whole notch counts as one, rounded float pushes can sum to just short of it
	const int notches = static_cast<int>(std::trunc(m_pending.scroll + (m_pending.scroll < 0.0 ? -1e-4 : 1e-4)));
	m_pending.scroll -= notches;
	m_state.scroll_delta += notches;

	m_state.text_input += m_pending.text;
	m_pending.text.clear();

	for (int i = 0; i < 5; i++) {
		m_state.mouse_down[i] = m_pending.mouse_down[i];
		m_state.mouse_down_time[i] = m_pending.mouse_down_time[i];
		m_state.mouse_pressed[i] |= m_pending.mouse_pressed[i];
		m_state.mouse_released[i] |= m_pending.mouse_released[i];
		m_state.mouse_clicked[i] |= m_pending.mouse_clicked[i];
		m_state.mouse_long_pressed[i] |= m_pending.mouse_long_pressed[i];
		m_pending.mouse_pressed[i] = false;
		m_pending.mouse_released[i] = false;
		m_pending.mouse_clicked[i] = false;
		m_pending.mouse_long_pressed[i] = false;

		if (m_pending.mouse_down[i] && !m_pending.long_press_reported[i] && now - m_pending.mouse_down_time[i] >= m_pending.long_press_threshold) {
			m_state.mouse_long_pressed[i] = true;
			m_pending.long_press_reported[i] = true;
		}
	}

	for (int vk = 0; vk < 256; vk++) {
		const int word = vk >> 6;
		const uint64_t bit = 1ull << (vk & 63);
		m_state.key_down[vk] = (m_pending.key_down[word] & bit) != 0;
		m_state.key_pressed[vk] |= (m_pending.key_pressed[word] & bit) != 0;
		m_state.key_released[vk] |= (m_pending.key_released[word] & bit) != 0;
	}

	for (int i = 0; i < 4; i++) {
		m_pending.key_pressed[i] = 0;
		m_pending.key_released[i] = 0;
	}

	m_state.has_mouse = m_pending.has_mouse;
	m_state.has_keyboard = m_pending.has_keyboard;
	m_state.long_press_threshold = m_pending.long_press_threshold;

	publish_events();
}

void c_input::end_frame() {
	for (int i = 0; i < 5; i++) {
		m_state.mouse_pressed[i] = false;
		m_state.mouse_released[i] = false;
		m_state.mouse_clicked[i] = false;
		m_state.mouse_long_pressed[i] = false;
	}

	for (int i = 0; i < 256; i++) {
		m_state.key_pressed[i] = false;
		m_state.key_released[i] = false;
	}

	m_state.text_input.clear();
	m_state.scroll_delta = 0;
	m_state.mouse_delta = vec2i();

	m_events.m_first_order += m_events.m_count;
	m_events.m_count = 0;

	++m_frame;
}
