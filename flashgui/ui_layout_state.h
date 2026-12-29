#pragma once
#include <cfloat>
#include <cstdint>

namespace fgui {
	struct s_ui_state;
	struct s_ui_layout;

	constexpr uint32_t ui_cell_limit = 8;    // tracks of a row
	constexpr uint32_t ui_column_limit = 4;
	constexpr uint32_t ui_content_limit = 4; // tracks of a row that remember what their child asked for
	constexpr float ui_cell_reach = 8.f;     // beside a control, for its ring and the band of a lit row. whole pixels at 125, 150 and 175 %

	enum class ui_cells : uint8_t { none, row, columns };

	// cells of a row or check row, and the cursors of columns. a member of s_ui_layout, so scopes save and restore it
	struct s_ui_layout_cells {
		ui_cells m_kind = ui_cells::none;
		uint8_t m_count = 0;
		uint8_t m_index = 0;    // row: the cell in use, m_count before the first child. columns: the one in use
		uint8_t m_content = 0;  // bit per track that takes what its child asks for
		uint8_t m_fixed = 0;    // bit per track whose child decides nothing
		bool m_asks = false;    // somebody wants to know how wide the whole row would like to be
		bool m_check = false;   // a check row, m_beside is what label and box need
		bool m_area = false;    // directly inside of a scroll_area
		float m_corner = 0.f;   // of a window that can be resized: how much shorter the scrollbar of its body is
		float m_left[ui_cell_limit]{}, m_right[ui_cell_limit]{};
		float m_natural[ui_cell_limit]{}; // what the children asked for in this frame, at least the minimum
		float m_max[ui_cell_limit]{}; // limit on what the row asks of an enclosing cell
		float m_beside = 0.f;
		float m_edge = 0.f;     // s_ui_layout::m_edge of the last cell
		float m_top = 0.f, m_bottom = 0.f; // of the current line
		float m_above = 0.f;    // free space above it
		float m_lead = 0.f;     // what a group in the first cell adds to that, as it does outside of a row
		float m_after = 0.f;    // before what follows the line
		float m_cursors[ui_column_limit]{}, m_gaps[ui_column_limit]{};
		float m_spaced = -FLT_MAX; // the cursor after space() at the start of the container, what comes there is still the first
	};

	// for ui_window.cpp. place calls next_cell as well, containers need the cell before they know their size
	void next_cell(s_ui_state& state, bool group = false);
	void next_group_cell(s_ui_state& state, int column); // or on in its column
	bool is_first(const s_ui_layout& layout) noexcept; // no gap before it, not even that of a group
	float room_above(const s_ui_layout& layout) noexcept; // free space between the cursor and what lies above it
}
