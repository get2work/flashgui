#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace fgui::detail {
	// at the start of a unit, before the end. one U+FFFD per maximal invalid subpart
	inline char32_t decode_utf8(std::string_view text, size_t& i) noexcept {
		const uint8_t lead = static_cast<uint8_t>(text[i++]);
		if (lead < 0x80)
			return lead;

		if (lead < 0xC2 || lead > 0xF4)
			return 0xFFFD;

		// limit the second byte before consuming it so only the maximal valid prefix is replaced
		uint8_t low = lead == 0xE0 ? 0xA0 : lead == 0xF0 ? 0x90 : 0x80;
		uint8_t high = lead == 0xED ? 0x9F : lead == 0xF4 ? 0x8F : 0xBF;
		const int extra = lead >= 0xF0 ? 3 : lead >= 0xE0 ? 2 : 1;
		char32_t cp = lead & (0x3F >> extra);
		for (int k = 0; k < extra; ++k) {
			if (i >= text.size())
				return 0xFFFD;
			const uint8_t next = static_cast<uint8_t>(text[i]);
			if (next < low || next > high)
				return 0xFFFD;
			++i;
			cp = (cp << 6) | (next & 0x3F);
			low = 0x80;
			high = 0xBF;
		}
		return cp;
	}

	struct s_text_boundary {
		uint32_t m_byte, m_utf16, m_scalar;
	};

	// logical scalar boundaries, including both ends. not graphemes or caret stops
	class c_text_units {
	public:
		explicit c_text_units(std::string_view text) {
			// each input byte adds at most one UTF-16 unit and one boundary
			if (text.size() > UINT32_MAX || text.size() >= m_offsets.max_size())
				throw std::length_error("Text too long for 32-bit offsets");
			m_text.reserve(text.size());
			m_offsets.reserve(text.size() + 1);
			m_offsets.push_back({ 0, 0 });
			for (size_t i = 0; i < text.size();) {
				const auto cp = decode_utf8(text, i);
				if (cp < 0x10000) {
					m_text += static_cast<wchar_t>(cp);
				} else {
					const auto pair = cp - 0x10000;
					m_text += static_cast<wchar_t>(0xd800 + (pair >> 10));
					m_text += static_cast<wchar_t>(0xdc00 + (pair & 0x3ff));
				}
				m_offsets.push_back({ static_cast<uint32_t>(i), static_cast<uint32_t>(m_text.size()) });
			}
		}

		std::wstring_view utf16() const noexcept { return m_text; }

		std::optional<s_text_boundary> from_byte(size_t at) const noexcept { return find(at, &s_offsets::m_byte); }
		std::optional<s_text_boundary> from_utf16(size_t at) const noexcept { return find(at, &s_offsets::m_utf16); }

		std::optional<s_text_boundary> from_scalar(size_t at) const noexcept {
			if (at >= m_offsets.size())
				return std::nullopt;
			const auto& pos = m_offsets[at];
			return s_text_boundary{ pos.m_byte, pos.m_utf16, static_cast<uint32_t>(at) };
		}

	private:
		struct s_offsets {
			uint32_t m_byte, m_utf16;
		};

		std::optional<s_text_boundary> find(size_t at, uint32_t s_offsets::*field) const noexcept {
			const auto it = std::lower_bound(m_offsets.begin(), m_offsets.end(), at,
				[field](const s_offsets& pos, size_t index) { return pos.*field < index; });
			if (it == m_offsets.end() || (*it).*field != at)
				return std::nullopt;
			return from_scalar(it - m_offsets.begin());
		}

		std::wstring m_text;
		std::vector<s_offsets> m_offsets;
	};
}
