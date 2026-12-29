#pragma once
#include "include/flashgui/ui.h"

namespace fgui {
	constexpr uint32_t ui_notice_limit = 4;
	constexpr size_t ui_notice_bytes = 512; // of one text, like a tooltip
	constexpr size_t ui_heading_bytes = 128;
	constexpr uint32_t ui_line_limit = 24;

	// a text with its line breaks, kept until the text, its font or its room is another one
	struct s_ui_lines {
		uint64_t m_key = 0; // 0: nothing in here
		uint32_t m_count = 0;
		float m_width = 0.f; // of the widest
		float m_height = 0.f, m_ascent = 0.f, m_cap_height = 0.f; // of one
		size_t m_size = 0;
		char m_text[ui_notice_bytes + ui_line_limit + 2]{}; // a break inside of a word is one more byte, and ".." at the end
	};

	struct s_ui_notice {
		ui_level m_level = ui_level::info;
		bool m_starts = false; // its clock begins with the next frame that draws it, the time before that was not its own
		float m_left = 0.f;    // seconds
		float m_fade = -1.f;   // 0 to 1, negative before the first frame
		size_t m_size = 0;
		char m_text[ui_notice_bytes]{};
		size_t m_heading_size = 0; // 0: the name of its level
		char m_heading[ui_heading_bytes]{};
		s_ui_lines m_lines{}, m_heading_line{};
	};

	// tooltip and notifications. a member of s_ui_state
	struct s_ui_notice_state {
		uint64_t m_id = 0;     // what s_ui_state::m_tip was on in the last frame
		bool m_shown = false;  // the delay is over
		bool m_hidden = false; // by a press, until the pointer or the focus is on something else
		float m_waited = 0.f;  // seconds, like the next
		float m_away = 1.f;    // since one was shown
		float m_fade = -1.f;
		s_ui_lines m_lines{};

		s_ui_notice m_list[ui_notice_limit]{}; // the oldest first
		uint32_t m_count = 0;
		bool m_drawing = false; // a painter must not change the queue under draw_notices
	};
}
