#pragma once
#include "include/flashgui/vec2.h"

#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// one line of text that is being edited. the functions know nothing of frames and fonts
namespace fgui {
	struct s_ui_event;
	struct s_ui_state;

	constexpr size_t ui_edit_limit = 4096; // bytes

	// a unit is what the renderer draws as one glyph: a code point, or the bytes of a broken one. at is the start of one, or the end
	size_t next_unit(std::string_view text, size_t at) noexcept;
	size_t previous_unit(std::string_view text, size_t at) noexcept;

	// to the start of a word, or the ends
	size_t next_word(std::string_view text, size_t at) noexcept;
	size_t previous_word(std::string_view text, size_t at) noexcept;

	struct s_ui_span {
		size_t m_begin = 0, m_end = 0;
		bool empty() const noexcept { return m_begin == m_end; }
	};
	s_ui_span word_at(std::string_view text, size_t at) noexcept; // or the blanks or signs that stand together there

	// line breaks and control characters become one space each. broken units stay as they are in a value of the application, what
	// comes from elsewhere gets U+FFFD for them
	enum class ui_broken : uint8_t { keep, replace };
	void append_line(std::string& line, std::string_view text, ui_broken broken);

	char number_char(char32_t codepoint) noexcept; // what a value box takes, a comma as point. 0: nothing
	std::string number_text(std::string_view text); // the same for a pasted text, without a unit. empty: not one number
	bool parse_number(std::string_view text, double& value) noexcept;

	struct s_ui_edit_text {
		std::string m_text;
		size_t m_caret = 0, m_anchor = 0; // always at a unit. what lies between them is selected

		s_ui_span selection() const noexcept;
		std::string_view selected() const noexcept;
		void select(size_t anchor, size_t caret) noexcept;
		void move_to(size_t at, bool extend) noexcept { select(extend ? m_anchor : at, at); }
		bool insert(std::string_view text, size_t limit); // instead of the selection. false: it does not fit, nothing changed
		bool erase_to(size_t at); // the selection, or without one up to there. false: there is nothing

		void start_history(size_t limit);
		void clear_history() noexcept;
		bool restore(bool redo, size_t limit, size_t original_size);
		bool recording() const noexcept { return m_record; }
		bool at_start() const noexcept { return m_record && !m_evicted && !m_applied; }

	private:
		struct s_step {
			size_t m_anchor, m_caret, m_begin;
			size_t m_offset, m_removed, m_inserted; // old and new bytes together in m_bytes
		};
		static constexpr size_t max_steps = 32, max_bytes = 4 * ui_edit_limit;
		std::vector<s_step> m_steps;
		std::string m_bytes;
		size_t m_applied = 0;
		bool m_record = false, m_evicted = false;

		void replace(s_ui_span span, std::string_view text);
	};

	enum class ui_selecting : uint8_t { none, units, words };

	struct s_ui_edit {
		uint64_t m_id = 0;    // 0: free
		uint32_t m_frame = 0; // last call of its control
		uint8_t m_box = 0;    // of a control with two
		uint8_t m_number_boxes = 0;
		s_ui_edit_text m_line;
		std::string m_before; // the value it began with
		std::vector<float> m_places; // where each byte begins and the line ends, from its start
		float m_places_size = -1.f;  // the text size they are for. negative: measure again, 0 is a size that has no font
		float m_scroll = 0.f;
		float m_blink = 0.f;  // seconds since the last event
		bool m_asleep = false; // the window lost the focus
		bool m_changed = false; // includes edits since undone: the router must also order a redo
		bool m_password = false; // never hand this edit to a plain field
		ui_selecting m_selecting = ui_selecting::none;
		s_ui_span m_word;     // that a double click began with
		vec2i m_aim;          // pointer at the last step of the selection, in pixels. at rest it selects nothing new
		bool m_beyond = false; // the pointer went past an edge, where the selection goes on by itself
		float m_beat = 0.f;   // seconds since its last step

		// the original can contain line breaks that the editor shows as spaces
		const std::string& value() const noexcept { return m_line.at_start() ? m_before : m_line.m_text; }
	};

	// a member of s_ui_state
	struct s_ui_edit_state {
		// one that was open before the frame, one that stays open after it, and one that comes and goes within the call of its field
		s_ui_edit m_edits[3];

		uint64_t m_click_id = 0; // for a double click
		std::chrono::steady_clock::time_point m_click_time{};
		vec2i m_click_position;

		uint64_t m_blade_id = 0; // range slider that was used last, and which of its blades
		uint8_t m_blade = 0;

		// for the router
		std::vector<uint64_t> m_lost; // m_lost_id has room for one in a frame, the others follow
		uint64_t m_closed = 0;   // the program closed its popup while it was typed in. it ends there as by a press outside
		bool m_repeats = false;  // the last key that went down was a repeat, and so is the text that comes with it
	};

	// ui_values.cpp. an event comes again in the next frame, and has no meaning in this one. ends_now: but for the edit that it ended
	void hold_back(s_ui_state& state, s_ui_event& event, bool ends_now);

	// one call reports one edit, so that m_committed always comes with the value that it is about. what this control gets after the end of one
	// waits for the next frame, and so does everything behind that, for whomever it is: the router has kept those who were called already out
	// of it. first: the first event to look at. menus: right clicks and the menu key of this control as well, only before look_at, which tells them
	void postpone(s_ui_state& state, uint64_t id, const s_ui_event* first, bool menus = false);
	bool waits(const s_ui_state& state, uint64_t id) noexcept; // something will come for it in the next frame
}
