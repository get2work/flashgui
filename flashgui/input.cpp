#include "pch.h"
#include "include/flashgui/input.h"
#include <cmath>

using namespace fgui;

namespace fgui {
	c_input input;
}

void c_input::set_mouse_position(vec2i pos) {
	std::lock_guard<std::mutex> lock(m_lock);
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

	// bounded, so begin_frame's cast to int cannot overflow
	m_pending.scroll = std::clamp(m_pending.scroll + notches, -1e6, 1e6);
	m_pending.has_mouse = true;
}

void c_input::set_key(int vk, bool down) {
	if (vk < 0 || vk >= 256)
		return;

	std::lock_guard<std::mutex> lock(m_lock);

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
}

void c_input::set_keys_from_bits(const uint8_t* bits) {
	if (!bits)
		return;

	uint64_t keys[4] = {};
	for (int vk = 0; vk < 256; ++vk)
		keys[vk >> 6] |= uint64_t((bits[vk >> 2] >> ((vk & 3) * 2)) & 1) << (vk & 63);

	std::lock_guard<std::mutex> lock(m_lock);
	apply_keys(keys);
}

// a whole snapshot is four words, the edges come from comparing them with the last one
void c_input::apply_keys(const uint64_t (&down)[4]) {
	for (int i = 0; i < 4; ++i) {
		const uint64_t changed = down[i] ^ m_pending.key_down[i];
		m_pending.key_pressed[i] |= changed & down[i];
		m_pending.key_released[i] |= changed & ~down[i];
		m_pending.key_down[i] = down[i];
	}

	m_pending.has_keyboard = true;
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
		}
		m_pending.high_surrogate = 0;
		return;
	}

	m_pending.high_surrogate = 0;
	m_pending.text += ch;
}

void c_input::add_text(std::wstring_view text) {
	std::lock_guard<std::mutex> lock(m_lock);
	m_pending.text += text;
	m_pending.has_keyboard = true;
}

void c_input::set_long_press_threshold(std::chrono::milliseconds threshold) {
	std::lock_guard<std::mutex> lock(m_lock);
	m_pending.long_press_threshold = threshold;
}

// the matching ups go to whichever window gets focus, so nothing would ever release these
void c_input::clear() {
	std::lock_guard<std::mutex> lock(m_lock);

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

	++m_frame;
}
