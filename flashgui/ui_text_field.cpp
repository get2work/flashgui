#include "pch.h"
#include "ui_values.h"
#include <array>
#include <cmath>
#include <optional>

using namespace fgui;

namespace {
	constexpr float least_field = 120.f;   // beside a label. also what a field asks for
	constexpr float selecting_step = 0.03f; // seconds per unit while the pointer is held beyond an edge

	constexpr auto masks = [] {
		std::array<char, ui_edit_limit> text{};
		for (auto& c : text)
			c = '*';
		return text;
	}();

	// the same units as append_line, also for a value too long to edit
	std::string_view masked(std::string_view text) {
		size_t count = 0;
		for (size_t at = 0; at < text.size() && count < masks.size(); ++count) {
			const bool cr = text[at] == '\r';
			at = next_unit(text, at);
			if (cr && at < text.size() && text[at] == '\n')
				++at;
		}
		return { masks.data(), count };
	}

	bool same(vec2i a, vec2i b) { return a.x == b.x && a.y == b.y; }

	std::string_view encode(char32_t code, char (&bytes)[4]) {
		size_t size = 1;
		if (code < 0x80) {
			bytes[0] = static_cast<char>(code);
		} else {
			size = code < 0x800 ? 2 : code < 0x10000 ? 3 : 4;
			for (size_t i = size; --i; code >>= 6)
				bytes[i] = static_cast<char>(0x80 | (code & 0x3f));
			bytes[0] = static_cast<char>((size == 2 ? 0xc0 : size == 3 ? 0xe0 : 0xf0) | code);
		}
		return { bytes, size };
	}

	class c_open_clipboard {
	public:
		// with a window of this thread as its owner: after EmptyClipboard for nobody SetClipboardData may fail. another program can
		// have it open, mostly for less than a millisecond
		c_open_clipboard() {
			const HWND owner = GetActiveWindow();
			const auto last = std::chrono::steady_clock::now() + std::chrono::milliseconds(3);
			while (!(m_open = OpenClipboard(owner) != FALSE) && std::chrono::steady_clock::now() < last)
				Sleep(0);
		}
		~c_open_clipboard() {
			if (m_open)
				CloseClipboard();
		}
		c_open_clipboard(const c_open_clipboard&) = delete;
		c_open_clipboard& operator=(const c_open_clipboard&) = delete;
		explicit operator bool() const { return m_open; }

	private:
		bool m_open = false;
	};

	bool read_windows(std::string& text) {
		const c_open_clipboard opened;
		const HANDLE memory = opened ? GetClipboardData(CF_UNICODETEXT) : nullptr;
		const auto* const wide = memory ? static_cast<const wchar_t*>(GlobalLock(memory)) : nullptr;
		if (!wide)
			return false;

		// CRLF can shrink to one byte. never treat the end of the scan as a terminator
		const size_t room = (std::min)(static_cast<size_t>(GlobalSize(memory) / sizeof(wchar_t)), 2 * ui_edit_limit + 1);
		const int length = static_cast<int>(wcsnlen(wide, room));
		if (static_cast<size_t>(length) == room) {
			GlobalUnlock(memory);
			return false;
		}
		const int size = length ? WideCharToMultiByte(CP_UTF8, 0, wide, length, nullptr, 0, nullptr, nullptr) : 0;
		const size_t start = text.size();
		try {
			text.resize(start + size);
		} catch (...) {
			GlobalUnlock(memory);
			throw;
		}
		if (size && WideCharToMultiByte(CP_UTF8, 0, wide, length, text.data() + start, size, nullptr, nullptr) != size) {
			text.resize(start);
			GlobalUnlock(memory);
			return false;
		}
		GlobalUnlock(memory);
		return size > 0;
	}

	bool write_windows(std::string_view text) {
		const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
		HGLOBAL memory = length > 0 ? GlobalAlloc(GMEM_MOVEABLE, (static_cast<size_t>(length) + 1) * sizeof(wchar_t)) : nullptr;
		if (!memory)
			return false;
		if (auto* const wide = static_cast<wchar_t*>(GlobalLock(memory))) {
			const int written = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide, length);
			wide[length] = 0;
			GlobalUnlock(memory);
			if (written == length) {
				const c_open_clipboard opened;
				if (opened && EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, memory))
					return true; // it belongs to the clipboard now
			}
		}
		GlobalFree(memory);
		return false;
	}
}

bool fgui::read_clipboard(const s_ui_config& config, std::string& text) {
	return config.m_get_clipboard ? config.m_get_clipboard(text, config.m_clipboard_user) : read_windows(text);
}

bool fgui::write_clipboard(const s_ui_config& config, std::string_view text) {
	return config.m_set_clipboard ? config.m_set_clipboard(text, config.m_clipboard_user) : write_windows(text);
}

// editor ----------------------------------------------------------------------------------------------------------

c_ui_editor::c_ui_editor(s_ui_state& state, const s_ui_item& item, const s_rectf& view, const s_ui_font& font, const s_ui_edit_rules& rules)
	: m_state(state), m_item(item), m_view(view), m_font(font), m_rules(rules) {
	if (!item.m_id)
		return;
	for (auto& edit : state.m_edit.m_edits)
		if (edit.m_id == item.m_id && edit.m_frame >= state.m_last_frame)
			m_edit = &edit;
	if (!m_edit)
		return;
	if (m_edit->m_password != rules.m_password || m_edit->m_number_boxes != rules.m_number_boxes || m_edit->m_line.recording() != rules.m_history) {
		close();
		state.discard_input(item.m_id);
		return;
	}
	m_edit->m_blink += state.m_elapsed;
	if (state.m_rescaled)
		m_edit->m_places_size = -1.f;
}

ui_ending c_ui_editor::ended(const s_ui_event& event) const noexcept {
	return m_edit && event.m_ended == m_item.m_id ? event.m_ending : ui_ending::none;
}

bool c_ui_editor::opened(const s_ui_event& event) const noexcept {
	if (!m_item.m_id || !m_item.m_enabled)
		return false;
	if (event.m_opened == m_item.m_id)
		return true;
	// see opened_before, the first key is there already. a repeat is of one that was down before
	const auto& input = event.m_input;
	return !m_edit && event.m_owner == m_item.m_id && (input.m_type == input_event_type::text || (input.m_type == input_event_type::key_down && !input.m_repeat && input.m_key != VK_APPS));
}

// the focus can come into a popup without an event
bool c_ui_editor::opened_before() const noexcept {
	return !m_edit && m_item.m_id && m_item.m_enabled && m_state.m_exclusive.m_id == m_item.m_id && !waits(m_state, m_item.m_id);
}

bool c_ui_editor::comes_later(const s_ui_event& event, bool told) {
	if (m_edit || !m_item.m_enabled || !told || (event.m_owner != m_item.m_id && event.m_opened != m_item.m_id))
		return false;
	postpone(m_state, m_item.m_id, &event);
	return true;
}

void c_ui_editor::open(std::string_view value, const s_ui_event* event) {
	if (!m_edit) {
		// what no control asked for in the last frame is lost
		auto& edits = m_state.m_edit.m_edits;
		m_edit = std::min_element(std::begin(edits), std::end(edits), [](const s_ui_edit& a, const s_ui_edit& b) { return a.m_frame < b.m_frame; });
		for (auto& edit : edits)
			if (!edit.m_id)
				m_edit = &edit;
	}

	auto& edit = *m_edit;
	edit.m_id = m_item.m_id;
	edit.m_frame = m_state.m_frame;
	m_opened_by = event;
	edit.m_password = m_rules.m_password;
	edit.m_number_boxes = m_rules.m_number_boxes;
	if (m_rules.m_history)
		edit.m_line.start_history(m_rules.m_limit);
	else
		edit.m_line.clear_history();
	edit.m_before = value;
	auto& text = edit.m_line.m_text;
	text.clear();
	text.reserve(m_rules.m_limit); // typing allocates nothing
	edit.m_places.reserve(m_rules.m_limit + 1);
	append_line(text, value, ui_broken::keep);
	const bool by_tab = !event || event->m_opened != m_item.m_id || (event->m_input.m_type == input_event_type::key_down && event->m_input.m_key == VK_TAB);
	edit.m_line.select(by_tab || m_rules.m_number_boxes ? 0 : text.size(), text.size());
	edit.m_places_size = -1.f;
	edit.m_scroll = edit.m_blink = 0.f;
	edit.m_changed = edit.m_asleep = false;
	edit.m_selecting = ui_selecting::none;
}

void c_ui_editor::refuse() noexcept {
	m_state.release(m_item.m_id);
}

void c_ui_editor::close() noexcept {
	m_edit->m_line.clear_history();
	m_edit->m_id = 0;
	m_edit = nullptr;
}

bool c_ui_editor::typed(const s_ui_event& event) {
	if (!m_edit)
		return false;
	auto& edit = *m_edit;
	const auto& input = event.m_input;
	if (input.m_type == input_event_type::cancel) {
		edit.m_selecting = ui_selecting::none;
		edit.m_asleep |= input.m_cancel == input_cancel::focus_loss;
		return false;
	}
	if (event.m_owner != m_item.m_id || input.m_button)
		return false;

	edit.m_blink = 0.f;
	edit.m_asleep = false;
	bool changed = false;
	switch (input.m_type) {
	case input_event_type::mouse_down:
		press(event);
		break;
	case input_event_type::mouse_up:
		if (edit.m_selecting != ui_selecting::none && !same(input.m_position, edit.m_aim))
			drag_to(boundary_at(aimed_x(event)));
		edit.m_selecting = ui_selecting::none;
		break;
	case input_event_type::key_down:
		edit.m_selecting = ui_selecting::none; // its release can come later than it happened, see c_router::pass
		changed = key(input);
		break;
	case input_event_type::text: {
		edit.m_selecting = ui_selecting::none;
		char bytes[4];
		const char32_t code = m_rules.m_number_boxes ? static_cast<char32_t>(number_char(input.m_codepoint)) : input.m_codepoint;
		changed = code && edit.m_line.insert(encode(code, bytes), m_rules.m_limit);
		break;
	}
	default:
		break;
	}
	if (changed) {
		edit.m_changed = true;
		edit.m_places_size = -1.f;
	}
	return changed;
}

bool c_ui_editor::key(const s_input_event& event) {
	auto& line = m_edit->m_line;
	const bool ctrl = (event.m_modifiers & modifier_ctrl) != 0, alt = (event.m_modifiers & modifier_alt) != 0;
	const bool shift = (event.m_modifiers & modifier_shift) != 0;
	if ((event.m_modifiers & modifier_super) || (alt && !ctrl))
		return false;
	const bool command = ctrl && !alt; // both are AltGr, which types

	switch (event.m_key) {
	case VK_LEFT:
		line.move_to(command ? previous_word(line.m_text, line.m_caret) : shift || line.selection().empty() ? previous_unit(line.m_text, line.m_caret) : line.selection().m_begin, shift);
		return false;
	case VK_RIGHT:
		line.move_to(command ? next_word(line.m_text, line.m_caret) : shift || line.selection().empty() ? next_unit(line.m_text, line.m_caret) : line.selection().m_end, shift);
		return false;
	case VK_HOME:
		line.move_to(0, shift);
		return false;
	case VK_END:
		line.move_to(line.m_text.size(), shift);
		return false;
	case VK_BACK:
		return line.erase_to(command ? previous_word(line.m_text, line.m_caret) : previous_unit(line.m_text, line.m_caret));
	case VK_DELETE:
		return line.erase_to(command ? next_word(line.m_text, line.m_caret) : next_unit(line.m_text, line.m_caret));
	default:
		break;
	}
	if (!command)
		return false;

	switch (event.m_key) {
	case 'Z':
		return m_rules.m_history && line.restore(shift, m_rules.m_limit, m_edit->m_before.size());
	case 'Y':
		return m_rules.m_history && !shift && line.restore(true, m_rules.m_limit, m_edit->m_before.size());
	case 'A':
		line.select(0, line.m_text.size());
		return false;
	case 'C':
	case 'X':
		// what did not get there must not be gone
		if (m_rules.m_password || line.selection().empty() || !write_clipboard(m_state.m_config, line.selected()))
			return false;
		return event.m_key == 'X' && line.erase_to(line.m_caret);
	case 'V': {
		std::string pasted, clean;
		if (!read_clipboard(m_state.m_config, pasted))
			return false;
		if (m_rules.m_number_boxes)
			clean = number_text(pasted);
		else if (pasted.size() <= 2 * m_rules.m_limit) // a line break of two bytes becomes one
			append_line(clean, pasted, ui_broken::replace);
		return !clean.empty() && line.insert(clean, m_rules.m_limit);
	}
	default:
		return false;
	}
}

// the text moves with the field, but does not stretch if the field gets wider
float c_ui_editor::aimed_x(const s_ui_event& event) const noexcept {
	if (m_rules.m_number_boxes || event.m_from.empty())
		return event.m_position.m_x;
	return event.m_aim.m_x + (m_item.m_bounds.m_left - event.m_from.m_left);
}

void c_ui_editor::press(const s_ui_event& event) {
	auto& edit = *m_edit;
	auto& clicks = m_state.m_edit;
	const auto& input = event.m_input;
	const auto apart = [](int a, int b, int metric) { return std::abs(a - b) * 2 > GetSystemMetrics(metric); };
	const bool twice = clicks.m_click_id == m_item.m_id && input.m_time - clicks.m_click_time <= std::chrono::milliseconds(GetDoubleClickTime()) &&
		!apart(input.m_position.x, clicks.m_click_position.x, SM_CXDOUBLECLK) && !apart(input.m_position.y, clicks.m_click_position.y, SM_CYDOUBLECLK);
	clicks.m_click_id = twice ? 0 : m_item.m_id;
	clicks.m_click_time = input.m_time;
	clicks.m_click_position = input.m_position;
	edit.m_aim = input.m_position;
	edit.m_beyond = false;

	// a number is selected as a whole when it opens, and by a double click
	const bool opens = m_opened_by == &event;
	if (m_rules.m_number_boxes && (opens || twice)) {
		edit.m_line.select(0, edit.m_line.m_text.size());
		return;
	}
	if (twice) {
		edit.m_word = word_at(edit.m_line.m_text, unit_under(aimed_x(event)));
		edit.m_line.select(edit.m_word.m_begin, edit.m_word.m_end);
		edit.m_selecting = ui_selecting::words;
		return;
	}
	edit.m_line.move_to(boundary_at(aimed_x(event)), !opens && (input.m_modifiers & modifier_shift));
	edit.m_selecting = ui_selecting::units;
}

void c_ui_editor::drag_to(size_t at) noexcept {
	auto& line = m_edit->m_line;
	if (m_edit->m_selecting != ui_selecting::words) {
		line.move_to(at, true);
		return;
	}
	// whole words, and never less than the first one
	const auto& word = m_edit->m_word;
	if (at < word.m_begin)
		line.select(word.m_end, word_at(line.m_text, at).m_begin);
	else if (at > word.m_end)
		line.select(word.m_begin, word_at(line.m_text, previous_unit(line.m_text, at)).m_end);
	else
		line.select(word.m_begin, word.m_end);
}

void c_ui_editor::follow() {
	auto& edit = *m_edit;
	const float x = m_state.m_pointer.m_x;
	if (!same(edit.m_aim, m_state.m_pointer_client)) {
		edit.m_aim = m_state.m_pointer_client;
		drag_to(boundary_at(std::clamp(x, m_view.m_left, m_view.m_right)));
		const bool beyond = x < m_view.m_left || x > m_view.m_right;
		if (beyond != edit.m_beyond)
			edit.m_beat = 0.f;
		edit.m_beyond = beyond;
	}
	if (!edit.m_beyond)
		return;

	// beyond an edge it goes on by time, not by frames
	const auto& line = edit.m_line;
	const auto beyond = [&] { return x < m_view.m_left ? previous_unit(line.m_text, line.m_caret) : next_unit(line.m_text, line.m_caret); };
	for (edit.m_beat += m_state.m_elapsed; edit.m_beat >= selecting_step && beyond() != line.m_caret; edit.m_beat -= selecting_step)
		drag_to(beyond());
	if (beyond() == line.m_caret)
		edit.m_beat = 0.f;
	else
		m_state.redraw_after(selecting_step - edit.m_beat);
}

void c_ui_editor::finish() {
	if (!m_edit)
		return;
	if (m_state.m_exclusive.m_id != m_item.m_id && !waits(m_state, m_item.m_id)) {
		close(); // somebody took the keyboard without an event
		return;
	}
	m_edit->m_frame = m_state.m_frame;
	if (m_edit->m_selecting != ui_selecting::none && m_state.m_press == m_item.m_id)
		follow();
}

// once per change. false: no font
bool c_ui_editor::place_units() {
	auto& edit = *m_edit;
	if (edit.m_places_size >= 0.f && edit.m_places_size == m_font.m_size)
		return true;
	const std::string_view text = edit.m_line.m_text;
	edit.m_places.assign(text.size() + 1, 0.f);
	const float mask_width = m_rules.m_password ? unit_width(m_state, { masks.data(), 1 }, m_font) : 0.f;
	float pen = 0.f;
	for (size_t at = 0; at < text.size();) {
		const size_t end = next_unit(text, at);
		const float width = m_rules.m_password ? mask_width : unit_width(m_state, text.substr(at, end - at), m_font);
		if (width < 0.f)
			return false;
		std::fill(edit.m_places.begin() + at, edit.m_places.begin() + end, pen);
		pen += width;
		at = end;
	}
	edit.m_places.back() = pen;
	edit.m_places_size = m_font.m_size;
	return true;
}

float c_ui_editor::line_left() const noexcept {
	const float spare = static_cast<float>(m_view.width()) - m_edit->m_places.back();
	return m_view.m_left + (spare >= 0.f ? (m_rules.m_number_boxes ? spare * 0.5f : 0.f) : -m_edit->m_scroll);
}

size_t c_ui_editor::boundary_at(float x) {
	if (!place_units())
		return m_edit->m_line.m_caret;
	const auto& places = m_edit->m_places;
	x -= line_left();
	const auto after = std::upper_bound(places.begin(), places.end(), x);
	if (after == places.begin())
		return 0;
	if (after == places.end())
		return places.size() - 1;
	const size_t end = static_cast<size_t>(after - places.begin()), begin = previous_unit(m_edit->m_line.m_text, end);
	return x - places[begin] < places[end] - x ? begin : end;
}

size_t c_ui_editor::unit_under(float x) {
	if (!place_units())
		return m_edit->m_line.m_caret;
	const auto& places = m_edit->m_places;
	const auto after = std::upper_bound(places.begin(), places.end(), x - line_left());
	return previous_unit(m_edit->m_line.m_text, (std::min)(static_cast<size_t>(after - places.begin()), places.size() - 1));
}

void c_ui_editor::draw() {
	auto& edit = *m_edit;
	if (!place_units())
		return;

	const auto& line = edit.m_line;
	const auto& places = edit.m_places;
	const float width = static_cast<float>(m_view.width()), caret = places[line.m_caret];
	edit.m_scroll = std::clamp(edit.m_scroll, (std::max)(caret - width, 0.f), caret);
	edit.m_scroll = (std::min)(edit.m_scroll, (std::max)(places.back() - width, 0.f));
	const float left = m_state.snap(line_left());

	auto& renderer = *m_state.m_renderer;
	const float thin = (std::max)(std::floor(m_state.m_scale), 1.f) / m_state.m_scale;
	renderer.push_clip_rect_f(s_rectf::from_edges(m_view.m_left - thin, m_view.m_top, m_view.m_right + thin, m_view.m_bottom));
	const auto band = m_state.centred(m_view, (std::min)(m_font.m_size + 4.f, static_cast<float>(m_view.height())));
	const auto bar = [&](float from, float to, ui_color role) {
		renderer.draw_quad_desc({ s_rectf::from_edges(left + from, band.m_top, left + to, band.m_bottom), m_state.m_style.m_theme[role], 0.f, pixel_snap::nearest });
	};
	if (const auto span = line.selection(); !span.empty())
		bar(places[span.m_begin], places[span.m_end], ui_color::selection);

	// from its start, so that a glyph lies on the same pixel whatever is scrolled
	const auto end = std::upper_bound(places.begin(), places.end(), m_view.m_right - left);
	const auto visible = std::string_view(line.m_text).substr(0, static_cast<size_t>(end - places.begin()));
	draw_line(m_state, left, m_view, m_rules.m_password ? masked(visible) : visible, m_font, ui_color::text_primary);

	const UINT beat = GetCaretBlinkTime();
	const float half = beat && beat != INFINITE ? static_cast<float>(beat) / 1000.f : 0.f;
	if (half > 0.f && !edit.m_asleep) {
		edit.m_blink = std::fmod(edit.m_blink, 2.f * half);
		m_state.redraw_after(half - std::fmod(edit.m_blink, half));
	}
	if (edit.m_blink < half || half <= 0.f || edit.m_asleep)
		bar(caret, caret + thin, ui_color::text_primary);
	renderer.pop_clip_rect();
}

// field -----------------------------------------------------------------------------------------------------------

s_ui_labelled fgui::place_labelled(s_ui_state& state, std::string_view label, float least) {
	const auto& metrics = state.m_style.m_metrics;
	s_ui_labelled result;
	const auto row = state.place(state.row_height());
	if (state.asks_width())
		state.ask_width(least + (label.empty() ? 0.f : state.measure(label, { metrics.m_text }).m_x + metrics.m_control_gap));
	const float width = static_cast<float>(row.width());
	result.m_whole = row;
	result.m_control = state.centred(row, metrics.m_control);
	if (label.empty())
		return result;

	result.m_label = row;
	if (width + ui_width_slack >= metrics.m_inline_min && width * (1.f - ui_label_part) + ui_width_slack >= least) {
		result.m_control.m_left += width * ui_label_part;
		result.m_label.m_right = result.m_control.m_left - metrics.m_control_gap;
	} else {
		result.m_control = state.place_under(result.m_label, state.label_line(), metrics.m_control);
		result.m_whole.m_bottom = result.m_control.m_bottom;
	}
	return result;
}

s_ui_result c_ui_context::text_field(c_ui_key key, std::string_view label, std::string& value, const s_ui_text_field_desc& desc) {
	auto& state = *m_state;
	if (!state.ready(key))
		return {};

	const auto& metrics = state.m_style.m_metrics;
	const s_ui_font font{ metrics.m_text };
	const auto places = place_labelled(state, label, least_field);
	const auto& box = places.m_control;
	auto view = box;
	view.m_left += metrics.m_control_padding;
	view.m_right = (std::max)(view.m_right - metrics.m_control_padding, view.m_left);
	const auto item = state.add_item(key, ui_role::text_field, box, box, desc.m_password);
	state.m_layout.m_named_bounds = places.m_whole;

	s_ui_edit_rules rules;
	rules.m_password = desc.m_password;
	rules.m_history = !desc.m_password;
	rules.m_limit = (std::min)(static_cast<size_t>(desc.m_max_bytes), ui_edit_limit);
	c_ui_editor editor(state, item, view, font, rules);
	if (const auto* edit = editor.edit()) {
		const auto& expected = desc.m_live && edit->m_changed ? edit->value() : edit->m_before;
		if (value.size() > rules.m_limit) {
			editor.close();
			state.discard_input(item.m_id);
		} else if (value != expected || edit->m_line.m_text.size() > rules.m_limit) {
			editor.open(value, nullptr); // a new value also replaces the one Escape would restore
		}
	}
	if (item.m_id && !editor.edit() && value.size() > rules.m_limit) {
		// only shown
		state.m_records.back().m_keys = 0;
		state.m_records.back().m_flags &= ~record_tab_stop;
	}

	auto result = state.look_at(item);
	std::optional<std::string> before; // since the first write
	const auto write = [&](const std::string& text) {
		const bool other = value != text;
		if (other && !before)
			before = value;
		if (other)
			value = text;
		return other;
	};
	const auto open = [&](const s_ui_event* event) {
		if (value.size() <= rules.m_limit)
			editor.open(value, event);
		else
			editor.refuse();
	};
	const auto end = [&](ui_ending ending) {
		const auto& edit = *editor.edit();
		if (ending == ui_ending::cancel) {
			result.m_cancelled = true;
			if (desc.m_live && edit.m_changed)
				write(edit.m_before);
		} else if (edit.m_changed) {
			const bool written = write(edit.value());
			result.m_committed |= desc.m_live ? value != edit.m_before : written;
		}
		editor.close();
	};

	if (editor.broken())
		end(ui_ending::cancel);
	if (state.m_has_owned)
		for (const auto& event : state.m_events) {
			if (const auto ending = editor.ended(event); ending != ui_ending::none) {
				result.m_activated = ending == ui_ending::commit && event.m_input.m_type == input_event_type::key_down && event.m_input.m_key == VK_RETURN;
				end(ending);
			}
			if (editor.comes_later(event, reported(result) || result.m_activated))
				continue;
			if (editor.opened(event))
				open(&event);
			if (editor.typed(event) && desc.m_live)
				write(editor.edit()->value());
		}
	if (editor.opened_before())
		open(nullptr);
	editor.finish();
	result.m_changed = before && value != *before;
	if (item.m_hovered || item.m_active)
		state.m_output.m_cursor = ui_cursor::text;

	s_rectf below;
	if (!desc.m_error.empty()) {
		const float after = std::exchange(state.m_layout.m_gap, metrics.m_row_gap); // it belongs to the field
		below = state.place_below(metrics.m_text_small * 1.5f);
		state.m_layout.m_gap = after;
		below.m_left = box.m_left;
	}
	const auto ink = item.m_enabled ? ui_color::text_primary : ui_color::text_disabled;
	if (state.visible(places.m_whole)) {
		s_ui_paint face;
		face.m_part = ui_part::field;
		face.m_bounds = box;
		face.m_hover = item.m_hover;
		face.m_press = item.m_press;
		face.m_enabled = item.m_enabled;
		face.m_editing = editor.edit() != nullptr;
		face.m_error = !desc.m_error.empty();
		state.paint(face);

		if (editor.edit() ? editor.edit()->m_line.m_text.empty() : value.empty())
			state.draw_text(item.m_id, view, desc.m_hint, font, !item.m_enabled ? ui_color::text_disabled : editor.edit() ? ui_color::text_secondary : ui_color::text_muted, ui_align::start);
		if (editor.edit())
			editor.draw();
		else
			state.draw_text(item.m_id, view, desc.m_password ? masked(value) : std::string_view(value), font, ink, ui_align::start);
		state.draw_text(item.m_id, places.m_label, label, font, ink, ui_align::start);
		state.paint_focus(item, box);
	}
	if (!below.empty() && state.visible(below))
		state.draw_text(item.m_id, below, desc.m_error, { metrics.m_text_small }, item.m_enabled ? ui_color::status_error : ui_color::text_disabled, ui_align::start);
	return result;
}
