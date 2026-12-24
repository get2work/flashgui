#pragma once
#include "include/flashgui/drawing.h"
#include <algorithm>
#include <cstdint>

namespace fgui {
	class c_ui_key;
	class c_ui_scope;
	struct s_ui_state;

	constexpr uint32_t ui_popup_limit = 8;

	struct s_ui_popup {
		uint64_t m_id = 0;        // of its scope
		uint64_t m_opener = 0;    // had the focus before, and gets it back. 0: nobody
		s_rectf m_anchor{};       // what it opens below. without a size: a place, that it may cover
		s_pointf m_point{};       // where the pointer opened it
		s_rectf m_view{};         // where its content is seen, in this frame
		uint32_t m_opened = 0;    // the frame
		bool m_has_point = false; // not opened by a key
		bool m_drawn = false;     // popup() was called
		bool m_placed = false;    // m_above is decided
		bool m_above = false;
		float m_taken = 0.f;      // in this frame: what its content leaves to the bar, see s_ui_state::missing_lane
		bool m_modal = false;
		bool m_focused = false;   // it got the focus once
		bool m_closing = false;   // gone for the router and for the focus. drawn once more, for what came before
		bool m_ends = false;      // closes with something typed in it, whose field has to be called once more
		char m_key[40]{};         // for popup_not_drawn
	};

	// open popups, each one inside of the one before it. a member of s_ui_state
	struct s_ui_popup_state {
		s_ui_popup m_open[ui_popup_limit]{};
		uint32_t m_count = 0;

		// what closes takes all behind it along, so the others are the first ones
		uint32_t live() const noexcept {
			uint32_t count = 0;
			while (count < m_count && !m_open[count].m_closing)
				++count;
			return count;
		}
		// a shortcut of the program must not act behind a dialog
		bool modal() const noexcept {
			return std::any_of(m_open, m_open + live(), [](const s_ui_popup& popup) { return popup.m_modal; });
		}
		// the only one that reacts, everything else is outside. 0: none
		uint64_t top() const noexcept {
			const uint32_t count = live();
			return count ? m_open[count - 1].m_id : 0;
		}
	};

	// ui_popup.cpp. for popup(), and for controls that have one: those use piece_id(control, ui_piece::popup)

	struct s_ui_popup_frame {
		float m_width = 0.f;   // 0: what the content asks for
		float m_height = 0.f;  // of the content. 0: as in the frame before, the first one is measured and not seen
		float m_scrolled = 0.f; // to start with, only with a height
		float m_shown = 0.f;   // at most this much of the height. 0: all
		float m_padding = 0.f; // scrolls with the content, but not around one with a height
		float m_beside = 0.f;  // only with a height: what the content leaves free at its right side, for the bar. 0: the panel padding
		bool m_modal = false;
		bool m_at_pointer = false;
	};

	void open_popup(s_ui_state& state, uint64_t id, const c_ui_key& key, const s_rectf& anchor);
	c_ui_scope begin_popup(s_ui_state& state, uint64_t id, const c_ui_key& key, const s_ui_popup_frame& frame); // false: not open
	s_ui_popup* find_popup(s_ui_state& state, uint64_t id) noexcept; // also one that closes

	// from this depth on. the focus goes back at once
	void close_popups(s_ui_state& state, uint32_t depth) noexcept;
	void close_loose_popups(s_ui_state& state) noexcept; // but modal ones, one with an open edit, and what is around those
	void settle_popups(s_ui_state& state); // at the end of a frame

	// the ring of an entry. inside, because entries touch, and beside the bar of a marked one
	s_rectf entry_ring(const s_ui_state& state, const s_rectf& entry, bool marked) noexcept;
}
