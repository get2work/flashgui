#include "pch.h"
#include "ui_edit.h"
#include <charconv>
#include <cmath>

using namespace fgui;

namespace {
	constexpr char32_t broken_unit = 0xfffd;

	// cuts broken sequences like decode_utf8 of the renderer, or the caret would stand elsewhere than the glyphs
	char32_t decode(std::string_view text, size_t& at) noexcept {
		const uint8_t lead = static_cast<uint8_t>(text[at++]);
		if (lead < 0x80)
			return lead;
		if (lead < 0xc2 || lead > 0xf4)
			return broken_unit;

		uint8_t low = lead == 0xe0 ? 0xa0 : lead == 0xf0 ? 0x90 : 0x80;
		uint8_t high = lead == 0xed ? 0x9f : lead == 0xf4 ? 0x8f : 0xbf;
		const int extra = lead >= 0xf0 ? 3 : lead >= 0xe0 ? 2 : 1;
		char32_t code = lead & (0x3f >> extra);
		for (int i = 0; i < extra; ++i) {
			const uint8_t next = at < text.size() ? static_cast<uint8_t>(text[at]) : 0;
			if (next < low || next > high)
				return broken_unit;
			++at;
			code = (code << 6) | (next & 0x3f);
			low = 0x80;
			high = 0xbf;
		}
		return code;
	}

	bool is_control(char32_t code) { return code < 0x20 || (code >= 0x7f && code < 0xa0); }
	bool is_blank(char32_t code) { return is_control(code) || code == ' ' || code == 0xa0 || (code >= 0x2000 && code <= 0x200a) || code == 0x202f || code == 0x3000; }

	enum class unit_kind : uint8_t { blank, word, sign };

	unit_kind kind_at(std::string_view text, size_t at) noexcept {
		const char32_t code = decode(text, at);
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
	decode(text, at);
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
		const char32_t code = decode(text, at);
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
		const char32_t code = decode(text, at);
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
	m_text.replace(span.m_begin, span.m_end - span.m_begin, text);
	select(span.m_begin + text.size(), span.m_begin + text.size());
	return true;
}

bool s_ui_edit_text::erase_to(size_t at) {
	auto span = selection();
	if (span.empty())
		span = { (std::min)(m_caret, at), (std::max)(m_caret, at) };
	if (span.empty())
		return false;
	m_text.erase(span.m_begin, span.m_end - span.m_begin);
	select(span.m_begin, span.m_begin);
	return true;
}
