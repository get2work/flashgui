#pragma once
#include "include/flashgui/ui_style.h"

// the default look, without a context: c_ui_context::paint_default passes its renderer and style
namespace fgui {
	class c_renderer;

	void complete_theme(s_ui_theme& theme) noexcept; // gives a color to the roles that nobody has chosen

	/*
	* @param paint - as described at s_ui_paint, and besides:
	* blade: without m_inner it can lie half a pixel off its track.
	* row_hover: m_bounds is the row, the band reaches past it.
	* scroll_thumb: m_bounds is as wide as the free space, s_ui_metrics::m_scrollbar wide it lies in the middle.
	* focus: m_value 1 for a radio button or toggle, which are round.
	* field: only a rest of at least 12 units beside m_inner gets a triangle or signs. with something else in it leave m_inner empty.
	* item: rows of a list or popup keep 2 units to its edge, or their corners cover its rim.
	* shade: m_value 1 is the whole effect, half dark.
	* picker_marker: m_inner is its bar, else it can lie half a pixel off across it. on a bar it does not show m_color.
	* separator: as thick as the shorter side, at least one pixel.
	* @brief Draws one part, or nothing for bounds that are empty.
	*/
	void draw_ui_part(c_renderer& renderer, const s_ui_style& style, const s_ui_paint& paint);

	// linear, so that turning around starts from the look that is shown. zero is at rest
	struct s_ui_transition {
		float m_hover = 0.f, m_press = 0.f;

		float hover() const noexcept { return ease(m_hover); } // for s_ui_paint
		float press() const noexcept { return ease(m_press); }
		static float ease(float progress) noexcept { return progress * progress * (3.f - 2.f * progress); }
	};

	/*
	* @param elapsed_seconds - since the last frame. more than 0.1 counts as 0.1, anything invalid as none.
	* @return true while it still moves, so the next frame looks different.
	*/
	bool advance_transition(s_ui_transition& transition, const s_ui_motion& motion, bool hovered, bool pressed, float elapsed_seconds) noexcept;
}
