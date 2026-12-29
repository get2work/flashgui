#include "pch.h"
#include "ui_edit.h"
#include "text_units.h"
#include <charconv>
#include <cmath>

using namespace fgui;

namespace {
	constexpr char32_t broken_unit = 0xfffd;

	bool is_control(char32_t code) { return code < 0x20 || (code >= 0x7f && code < 0xa0); }
	bool is_blank(char32_t code) { return is_control(code) || code == ' ' || code == 0xa0 || (code >= 0x2000 && code <= 0x200a) || code == 0x202f || code == 0x3000; }

	enum class unit_kind : uint8_t { blank, word, sign };

	unit_kind kind_at(std::string_view text, size_t at) noexcept {
		const char32_t code = detail::decode_utf8(text, at);
		if (is_blank(code))
			return unit_kind::blank;
		if (code < 0x80)
			return (code >= '0' && code <= '9') || (code >= 'A' && code <= 'Z') || (code >= 'a' && code <= 'z') || code == '_' ? unit_kind::word : unit_kind::sign;
		if (code < 0xc0)
			return code == 0xaa || code == 0xb5 || code == 0xba ? unit_kind::word : unit_kind::sign;
		return code == 0xd7 || code == 0xf7 || (code > 0x200a && code < 0x2070) || code == broken_unit ? unit_kind::sign : unit_kind::word;
	}

	// where the units of this kind end, and where they begin
	size_t skip(std::string_view text, size_t at, unit_kind kind) noexcept {
		while (at < text.size() && kind_at(text, at) == kind)
			at = next_unit(text, at);
		return at;
	}
	size_t skip_back(std::string_view text, size_t at, unit_kind kind) noexcept {
		while (at) {
			const size_t before = previous_unit(text, at);
			if (kind_at(text, before) != kind)
				break;
			at = before;
		}
		return at;
	}
}

size_t fgui::next_unit(std::string_view text, size_t at) noexcept {
	if (at >= text.size())
		return text.size();
	detail::decode_utf8(text, at);
	return at;
}

size_t fgui::previous_unit(std::string_view text, size_t at) noexcept {
	if (!at)
		return 0;
	// only a byte that is no continuation begins a longer unit, and it always begins one
	size_t lead = at - 1;
	while (lead && at - lead < 4 && (static_cast<uint8_t>(text[lead]) & 0xc0) == 0x80)
		--lead;
	return next_unit(text, lead) >= at ? lead : at - 1;
}

size_t fgui::next_word(std::string_view text, size_t at) noexcept {
	if (at >= text.size())
		return text.size();
	if (const auto kind = kind_at(text, at); kind != unit_kind::blank)
		at = skip(text, at, kind);
	return skip(text, at, unit_kind::blank);
}

size_t fgui::previous_word(std::string_view text, size_t at) noexcept {
	at = skip_back(text, at, unit_kind::blank);
	return at ? skip_back(text, at, kind_at(text, previous_unit(text, at))) : 0;
}

s_ui_span fgui::word_at(std::string_view text, size_t at) noexcept {
	if (text.empty())
		return {};
	if (at >= text.size())
		at = previous_unit(text, text.size());
	const auto kind = kind_at(text, at);
	return { skip_back(text, at, kind), skip(text, at, kind) };
}

void fgui::append_line(std::string& line, std::string_view text, ui_broken broken) {
	line.reserve(line.size() + text.size());
	for (size_t at = 0; at < text.size();) {
		const size_t start = at;
		const char32_t code = detail::decode_utf8(text, at);
		if (code == '\r' && at < text.size() && text[at] == '\n')
			++at;
		if (is_control(code))
			line += ' ';
		else if (code == broken_unit && broken == ui_broken::replace)
			line += "\xef\xbf\xbd";
		else
			line += text.substr(start, at - start);
	}
}

char fgui::number_char(char32_t code) noexcept {
	if ((code >= '0' && code <= '9') || code == '.' || code == '-' || code == '+')
		return static_cast<char>(code);
	return code == ',' ? '.' : code == 0x2212 ? '-' : '\0';
}

std::string fgui::number_text(std::string_view text) {
	std::string number;
	bool ended = false;
	for (size_t at = 0; at < text.size();) {
		const char32_t code = detail::decode_utf8(text, at);
		if (const char known = number_char(code)) {
			if (ended)
				return {}; // neither 1e5 nor "1 5" is 15
			number += known;
		} else if (code != 0xa0 && code != 0x2009 && code != 0x202f) { // between thousands
			ended = !number.empty();
		}
	}
	return number;
}

bool fgui::parse_number(std::string_view text, double& value) noexcept {
	if (!text.empty() && text.front() == '+') {
		text.remove_prefix(1);
		if (!text.empty() && text.front() == '-')
			return false;
	}
	double number = 0.;
	const char* const end = text.data() + text.size();
	const auto result = std::from_chars(text.data(), end, number, std::chars_format::fixed);
	if (result.ec != std::errc{} || result.ptr != end || !std::isfinite(number))
		return false;
	value = number;
	return true;
}

s_ui_span s_ui_edit_text::selection() const noexcept {
	return { (std::min)(m_caret, m_anchor), (std::max)(m_caret, m_anchor) };
}

std::string_view s_ui_edit_text::selected() const noexcept {
	const auto span = selection();
	return std::string_view(m_text).substr(span.m_begin, span.m_end - span.m_begin);
}

void s_ui_edit_text::select(size_t anchor, size_t caret) noexcept {
	// bytes that were apart can form a code point after the ones between them are gone
	const auto whole = [this](size_t at) {
		at = (std::min)(at, m_text.size());
		const size_t before = previous_unit(m_text, at);
		return next_unit(m_text, before) > at ? before : at;
	};
	m_anchor = whole(anchor);
	m_caret = whole(caret);
}

bool s_ui_edit_text::insert(std::string_view text, size_t limit) {
	const auto span = selection();
	const size_t kept = m_text.size() - (span.m_end - span.m_begin);
	if (text.size() > limit || kept > limit - text.size())
		return false;
	replace(span, text);
	return true;
}

bool s_ui_edit_text::erase_to(size_t at) {
	auto span = selection();
	if (span.empty())
		span = { (std::min)(m_caret, at), (std::max)(m_caret, at) };
	if (span.empty())
		return false;
	replace(span, "");
	return true;
}

void s_ui_edit_text::start_history(size_t limit) {
	clear_history();
	m_steps.reserve(max_steps);
	m_bytes.reserve((std::min)(max_bytes, 2 * limit * max_steps));
	m_record = true;
}

void s_ui_edit_text::clear_history() noexcept {
	m_steps.clear();
	m_bytes.clear();
	m_applied = 0;
	m_record = m_evicted = false;
}

void s_ui_edit_text::replace(s_ui_span span, std::string_view text) {
	const size_t removed = span.m_end - span.m_begin;
	if (m_record) {
		// a field's limit can grow after opening. reserve before touching the redo branch
		const size_t size = m_text.size() - removed + text.size();
		if (size > m_text.capacity())
			m_text.reserve(size);
		const size_t needed = (std::min)(max_bytes, m_bytes.size() + removed + text.size());
		if (needed > m_bytes.capacity())
			m_bytes.reserve(needed);
		if (m_applied < m_steps.size()) {
			m_bytes.resize(m_steps[m_applied].m_offset);
			m_steps.resize(m_applied);
		}
		// two complete lines always fit. discard only whole steps, and only after accepting the edit
		size_t skip = 0, bytes = 0;
		while (m_steps.size() - skip >= max_steps || m_bytes.size() - bytes + removed + text.size() > max_bytes) {
			const auto& step = m_steps[skip++];
			bytes += step.m_removed + step.m_inserted;
		}
		if (skip) {
			m_evicted = true;
			m_steps.erase(m_steps.begin(), m_steps.begin() + skip);
			m_bytes.erase(0, bytes);
			for (auto& step : m_steps)
				step.m_offset -= bytes;
		}
		m_steps.push_back({ m_anchor, m_caret, span.m_begin, m_bytes.size(), removed, text.size() });
		m_bytes.append(m_text, span.m_begin, removed);
		m_bytes += text;
		m_applied = m_steps.size();
	}
	m_text.replace(span.m_begin, removed, text);
	move_to(span.m_begin + text.size(), false);
}

bool s_ui_edit_text::restore(bool redo, size_t limit, size_t original_size) {
	if (redo ? m_applied == m_steps.size() : !m_applied)
		return false;
	if (!redo && !m_evicted && m_applied == 1 && original_size > limit)
		return false;
	const auto& step = m_steps[redo ? m_applied : m_applied - 1];
	const size_t removed = redo ? step.m_removed : step.m_inserted;
	const size_t inserted = redo ? step.m_inserted : step.m_removed;
	if (m_text.size() - removed + inserted > limit)
		return false;

	// after a deletion the splice can be inside a newly formed unit. restore bytes before snapping the caret
	m_text.replace(step.m_begin, removed, m_bytes, step.m_offset + (redo ? step.m_removed : 0), inserted);
	if (redo) {
		move_to(step.m_begin + inserted, false);
		++m_applied;
	} else {
		select(step.m_anchor, step.m_caret);
		--m_applied;
	}
	return true;
}
