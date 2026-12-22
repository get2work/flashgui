#pragma once
#include <Windows.h>
#include <optional>

namespace fgui::detail {
	struct s_ansi_char {
		wchar_t m_text[2]{};
		int m_length = 0;
		char m_lead_byte = 0;
	};

	s_ansi_char decode_ansi_char(WPARAM wparam, char lead_byte, std::optional<UINT> layout_cp, UINT acp);
}
