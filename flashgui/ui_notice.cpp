#include "pch.h"
#include "ui_values.h"
#include <cmath>
#include <cstring>

using namespace fgui;

namespace {
	constexpr float hand_over = 0.12f; // seconds from one tooltip to the next without a delay
	constexpr float longest_step = 0.1f; // of a fade, like in advance_transition
	constexpr float tip_padding_x = 10.f, tip_padding_y = 7.f;
	constexpr float tip_gap = 4.f; // to its control, leaves room for the focus ring. also to the edges of the target
	constexpr float notice_least = 96.f; // narrower than its own first word
	constexpr float least_time = 1.f, most_time = 10.f;
	constexpr float badge_height = 18.f, section_height = 20.f;
	constexpr float narrow_bar = 2.f; // the line of a bar below its label, in heights of the bar
	constexpr float least_bar = 48.f, label_part = 0.4f; // like a slider
	constexpr std::string_view cut_mark = "..";
	constexpr std::string_view blanks = " \t\r\n";

	uint32_t bits(float v) {
		uint32_t result;
		std::memcpy(&result, &v, sizeof(result));
		return result;
	}
	uint64_t bits(float a, float b) { return (uint64_t(bits(a)) << 32) | bits(b); }

	bool continues(std::string_view text, size_t i) { return i < text.size() && (static_cast<uint8_t>(text[i]) & 0xc0) == 0x80; }

	// at most three bytes follow the first of a code point, more are invalid and drawn one by one
	size_t start_of(std::string_view text, size_t i) {
		for (int steps = 0; steps < 3 && i > 0 && continues(text, i); ++steps)
			--i;
		return i;
	}

	size_t copy_whole(std::string_view text, char* to, size_t room) {
		return text.copy(to, text.size() > room ? start_of(text, room) : text.size());
	}

	s_text_desc describe(const s_ui_state& state, float size, uint16_t weight = 400) {
		s_text_desc desc;
		desc.m_family = state.m_style.m_family;
		desc.m_size = size;
		desc.m_weight = weight;
		return desc;
	}

	// broken like a label, but kept as one text to draw. what is too high ends with "..". false: nothing to draw, or no font
	bool break_lines(s_ui_state& state, s_ui_lines& lines, std::string_view text, float size, s_pointf room, uint16_t weight = 400) {
		text = text.substr(0, text.find_last_not_of(blanks) + 1);
		text.remove_prefix((std::min)(text.find_first_not_of("\r\n"), text.size()));
		if (text.empty())
			return false;

		state.check_fonts();
		const std::wstring_view family = state.m_style.m_family;
		uint64_t key = c_ui_key(text).hash(bits(size, state.m_scale));
		key = c_ui_key(std::string_view(reinterpret_cast<const char*>(family.data()), family.size() * sizeof(wchar_t))).hash(key);
		key = c_ui_key(weight).hash(c_ui_key(bits(room.m_x, room.m_y)).hash(key));
		if (lines.m_key == key)
			return true;

		lines.m_key = 0;
		lines.m_count = 0;
		lines.m_size = 0;
		lines.m_width = 0.f;
		const s_ui_font font{ size, weight };
		s_text_metrics metrics;
		++state.m_stats.m_measured;
		if (!state.m_renderer->get_text_metrics(describe(state, size, weight), metrics))
			return false;
		lines.m_height = metrics.m_line_height;
		lines.m_ascent = metrics.m_ascent;
		lines.m_cap_height = metrics.m_cap_height;
		const auto most = static_cast<uint32_t>(std::clamp(room.m_y / metrics.m_line_height, 1.f, static_cast<float>(ui_line_limit)));
		const auto add = [&](std::string_view part) { lines.m_size += part.copy(lines.m_text + lines.m_size, sizeof(lines.m_text) - lines.m_size); };

		c_ui_wrapped wrapped(state, text, font, room.m_x);
		while (lines.m_count < most && wrapped.next()) {
			if (lines.m_count++)
				add("\n");
			if (lines.m_count == most && !wrapped.done()) {
				const auto rest = text.substr(static_cast<size_t>(wrapped.m_line.data() - text.data()));
				const float mark = state.measure(cut_mark, font).m_x;
				const auto last = fitting(state, rest.substr(0, rest.find_first_of("\r\n")), font, room.m_x - mark);
				add(last);
				add(cut_mark);
				lines.m_width = (std::max)(lines.m_width, state.measure(last, font).m_x + mark);
			} else {
				add(wrapped.m_line);
				lines.m_width = (std::max)(lines.m_width, wrapped.m_width);
			}
		}
		if (!wrapped.done() && lines.m_count < most)
			return false; // the font is gone
		lines.m_key = key;
		return true;
	}

	// where the first of that many lines begins, with their capitals in the middle
	float first_line(const s_ui_lines& lines, uint32_t count, const s_rectf& box) {
		return (box.m_top + box.m_bottom + lines.m_cap_height - static_cast<float>(count - 1) * lines.m_height) * 0.5f - lines.m_ascent;
	}

	void draw_faded(s_ui_state& state, std::string_view text, s_text_desc desc, s_pointf at, ui_color role, float opacity) {
		desc.m_pos = { state.snap(at.m_x), state.snap(at.m_y) };
		desc.m_color = state.m_style.m_theme[role];
		desc.m_color.m_a *= opacity;
		state.m_renderer->draw_text_desc(text, desc);
	}

	// seconds, 0 if it does not fade
	float fade_time(const s_ui_motion& motion) { return motion.m_enabled && motion.m_tooltip_fade > 0.f ? motion.m_tooltip_fade / 1000.f : 0.f; }

	// from its own first frame, the time before that can have been a long sleep
	void advance_fade(const s_ui_state& state, float& fade) {
		const float whole = fade_time(state.m_style.m_motion);
		fade = whole <= 0.f ? 1.f : fade < 0.f ? 0.f : (std::min)(fade + (std::min)(state.m_elapsed, longest_step) / whole, 1.f);
	}

	// tooltip -----------------------------------------------------------------------------------------------------

	// a press anywhere, a key that the control got, or another program
	bool put_away(const s_ui_state& state, bool is_new) {
		const auto& tip = state.m_tip;
		return std::any_of(state.m_events.begin(), state.m_events.end(), [&](const s_ui_event& event) {
			switch (event.m_input.m_type) {
			case input_event_type::mouse_down:
			case input_event_type::mouse_up: // while a right button is down, nothing is hovered
				return !is_new || tip.m_bounds.contains(event.m_position); // it can have been on the control before
			case input_event_type::key_down:
				return event.m_owner == tip.m_id || event.m_input.m_key == VK_ESCAPE;
			case input_event_type::text:
				return event.m_owner == tip.m_id;
			case input_event_type::cancel:
				return !ends_buttons_only(event.m_input.m_cancel);
			default:
				return false;
			}
		});
	}

	// below its control, above it if there is no room, and inside of the target in any case
	s_rectf beside(const s_ui_state& state, const s_rectf& control, s_pointf size) {
		const float right = state.m_target.m_x - tip_gap - size.m_x, bottom = state.m_target.m_y - tip_gap - size.m_y;
		const float below = control.m_bottom + tip_gap, above = control.m_top - tip_gap - size.m_y;
		const float top = below > bottom && above >= tip_gap ? above : below;
		return s_rectf::from_extent({ state.snap(std::clamp(control.m_left, tip_gap, (std::max)(right, tip_gap))),
			state.snap(std::clamp(top, tip_gap, (std::max)(bottom, tip_gap))) }, size);
	}

	void show_tooltip(s_ui_state& state) {
		auto& own = state.m_notices;
		const auto& tip = state.m_tip;
		const uint64_t id = tip.m_size ? tip.m_id : 0;
		const bool is_new = own.m_id != id;
		own.m_away = own.m_shown && is_new ? 0.f : own.m_away + state.m_elapsed;
		if (is_new) {
			own.m_id = id;
			own.m_hidden = false;
			own.m_waited = 0.f;
			own.m_shown = id && own.m_away <= hand_over;
			if (id && !own.m_shown)
				own.m_fade = -1.f;
		} else {
			own.m_waited += state.m_elapsed;
		}
		if (!id) {
			if (state.m_ui_buttons)
				own.m_away = 1.f; // the next one waits
			return;
		}

		if (put_away(state, is_new)) {
			own.m_hidden = true;
			own.m_shown = false;
			own.m_away = 1.f;
		}
		if (own.m_hidden)
			return;
		if (!own.m_shown) {
			const float left = state.m_style.m_motion.m_tooltip_delay / 1000.f - own.m_waited;
			if (left > 0.f) {
				state.redraw_after(left);
				return;
			}
			own.m_shown = true;
		}

		advance_fade(state, own.m_fade);
		if (own.m_fade < 1.f)
			state.redraw_after(0.f);
		if (own.m_fade <= 0.f || state.m_target.m_x <= 0.f || state.m_target.m_y <= 0.f)
			return;

		const auto& metrics = state.m_style.m_metrics;
		const s_pointf room{ (std::max)((std::min)(metrics.m_tooltip_width, state.m_target.m_x - 2.f * tip_gap) - 2.f * tip_padding_x, 1.f),
			(std::max)(state.m_target.m_y - 2.f * (tip_gap + tip_padding_y), 1.f) };
		auto& lines = own.m_lines;
		if (!break_lines(state, lines, { tip.m_text, tip.m_size }, metrics.m_text_small, room))
			return;

		s_ui_paint box;
		box.m_part = ui_part::tooltip;
		box.m_bounds = beside(state, tip.m_bounds, { lines.m_width + 2.f * tip_padding_x, static_cast<float>(lines.m_count) * lines.m_height + 2.f * tip_padding_y });
		box.m_value = s_ui_transition::ease(own.m_fade);
		state.m_renderer->begin_layer(tooltip_order);
		state.paint(box);
		draw_faded(state, { lines.m_text, lines.m_size }, describe(state, metrics.m_text_small),
			{ box.m_bounds.m_left + tip_padding_x, first_line(lines, lines.m_count, box.m_bounds) }, ui_color::text_primary, box.m_value);
		state.m_renderer->end_layer();
	}

	// notifications -----------------------------------------------------------------------------------------------

	struct s_level {
		std::string_view m_name;
		ui_color m_color;
	};
	s_level look_of(ui_level level) {
		switch (level) {
		case ui_level::success: return { "Success", ui_color::status_success };
		case ui_level::warning: return { "Warning", ui_color::status_warning };
		case ui_level::error: return { "Error", ui_color::status_error };
		default: return { "Info", ui_color::status_info };
		}
	}

	// below all of them. never so much that a short one has no place
	float kept_free(const s_ui_state& state) {
		const auto& metrics = state.m_style.m_metrics;
		return (std::min)(metrics.m_notice_bottom, (std::max)(state.m_target.m_y - 4.f * metrics.m_panel_padding - 3.f * metrics.m_text, 0.f));
	}

	// returns where the next one ends, above this one. nothing is drawn where it would leave the target
	float draw_notice(s_ui_state& state, s_ui_notice& notice, float bottom, float opacity) {
		const auto& metrics = state.m_style.m_metrics;
		const float margin = metrics.m_panel_padding, padding = metrics.m_panel_padding;
		const float width = (std::min)(metrics.m_notice_width, state.m_target.m_x - 2.f * margin);
		const float level_line = metrics.m_text * 1.5f; // about, the font is not known yet
		const s_pointf room{ (std::max)(width - 2.f * padding, 1.f), (std::max)(state.m_target.m_y - kept_free(state) - 2.f * (margin + padding) - level_line, 1.f) };
		if (width < notice_least)
			return bottom;

		const auto look = look_of(notice.m_level);
		auto& heading = notice.m_heading_line;
		const auto words = notice.m_heading_size ? std::string_view(notice.m_heading, notice.m_heading_size) : look.m_name;
		const bool titled = break_lines(state, heading, words, metrics.m_text, { room.m_x, 1.f }, 600); // one line, whatever is in it
		if (!(notice.m_size ? break_lines(state, notice.m_lines, { notice.m_text, notice.m_size }, metrics.m_text, room) : titled))
			return bottom;

		const auto& lines = notice.m_size ? notice.m_lines : heading;
		const uint32_t count = notice.m_size ? lines.m_count + 1 : 1;
		const float top = bottom - 2.f * padding - static_cast<float>(count) * lines.m_height;
		if (top < 0.f || opacity <= 0.f)
			return top - metrics.m_control_gap;

		const float right = state.m_target.m_x - margin;
		s_ui_paint box;
		box.m_part = ui_part::notification;
		box.m_bounds = s_rectf::from_edges(state.snap(right - width), state.snap(top), state.snap(right), state.snap(bottom));
		box.m_value = opacity;
		box.m_color = state.m_style.m_theme[look.m_color];
		state.paint(box);
		const s_pointf at(box.m_bounds.m_left + padding, first_line(lines, count, box.m_bounds));
		if (titled)
			draw_faded(state, { heading.m_text, heading.m_size }, describe(state, metrics.m_text, 600), at, look.m_color, opacity);
		if (notice.m_size)
			draw_faded(state, { lines.m_text, lines.m_size }, describe(state, metrics.m_text), { at.m_x, at.m_y + lines.m_height }, ui_color::text_primary, opacity);
		return top - metrics.m_control_gap;
	}

	bool remove_notices(s_ui_state& state, bool all) noexcept {
		auto& own = state.m_notices;
		if (own.m_drawing || !own.m_count)
			return false;
		own.m_count = all ? 0 : own.m_count - 1;
		if (!state.m_in_frame)
			state.redraw_after(0.f);
		return true;
	}

	void show_notifications(s_ui_state& state) {
		auto& own = state.m_notices;
		const float fade = fade_time(state.m_style.m_motion);
		uint32_t kept = 0;
		for (uint32_t i = 0; i < own.m_count; ++i) {
			auto& notice = own.m_list[i];
			if (!std::exchange(notice.m_starts, false))
				notice.m_left -= state.m_elapsed;
			if (notice.m_left <= 0.f)
				continue;
			advance_fade(state, notice.m_fade);
			state.redraw_after(notice.m_fade < 1.f ? 0.f : (std::max)(notice.m_left - fade, 0.f));
			if (kept != i)
				own.m_list[kept] = notice;
			++kept;
		}
		own.m_count = kept;
		if (!kept || state.m_target.m_x <= 0.f || state.m_target.m_y <= 0.f)
			return;

		// the newest at the bottom, so that the end of the oldest moves nothing
		state.m_renderer->begin_layer(notice_order);
		float bottom = state.m_target.m_y - kept_free(state) - state.m_style.m_metrics.m_panel_padding;
		for (uint32_t i = kept; i-- > 0;) {
			auto& notice = own.m_list[i];
			const float share = fade > 0.f ? (std::min)(notice.m_fade, notice.m_left / fade) : 1.f;
			bottom = draw_notice(state, notice, bottom, s_ui_transition::ease((std::min)(share, 1.f)));
		}
		state.m_renderer->end_layer();
	}
}

void s_ui_state::draw_notices() {
	struct s_guard {
		bool& m_drawing;
		~s_guard() { m_drawing = false; }
	} guard{ m_notices.m_drawing };
	m_notices.m_drawing = true;
	const float after = m_output.m_redraw_after;
	show_tooltip(*this);
	show_notifications(*this);
	// the clocks go on, but nobody has to wake for what a target without a size does not show
	if (m_target.m_x <= 0.f || m_target.m_y <= 0.f)
		m_output.m_redraw_after = after;
}

void c_ui_context::tooltip(std::string_view text) {
	auto& state = *m_state;
	const auto& layout = state.m_layout;
	// an empty one leaves a reason or a cut text alone. the focus can be on what is scrolled out
	if (!state.ready("tooltip") || text.empty() || !state.visible(layout.m_named_bounds))
		return;

	// after the end of a disabled scope the reason is only in the tooltip that its control has named
	auto& tip = state.m_tip;
	const uint64_t id = layout.m_named;
	const bool has_reason = id && tip.m_id == id && tip.m_size && !state.m_disabled &&
		std::any_of(state.m_records.begin(), state.m_records.end(), [id](const s_ui_record& r) { return r.m_id == id && !(r.m_flags & record_enabled); });
	if (!has_reason) {
		state.name_tooltip(id, layout.m_named_bounds, text);
		return;
	}
	if (tip.m_size + 1 < ui_tip_limit) {
		tip.m_text[tip.m_size++] = '\n';
		tip.m_size += copy_whole(text, tip.m_text + tip.m_size, ui_tip_limit - tip.m_size);
	}
}

void c_ui_context::notify(ui_level level, std::string_view text, float seconds, std::string_view heading) {
	auto& own = m_state->m_notices;
	if (own.m_drawing)
		return;
	char copy[ui_notice_bytes], heading_copy[ui_heading_bytes];
	heading = heading.substr(0, heading.find_last_not_of(blanks) + 1);
	heading.remove_prefix((std::min)(heading.find_first_not_of(blanks), heading.size()));
	const size_t heading_size = copy_whole(heading, heading_copy, sizeof(heading_copy));
	size_t size = copy_whole(text, copy, sizeof(copy));
	if (std::string_view(copy, size).find_first_not_of(blanks) == std::string_view::npos)
		size = 0;
	if (!size && !heading_size)
		return;
	seconds = seconds >= least_time ? (std::min)(seconds, most_time) : least_time; // also what is not a number

	auto* newest = own.m_count ? own.m_list + own.m_count - 1 : nullptr;
	const bool fresh = !newest || newest->m_level != level || std::string_view(newest->m_text, newest->m_size) != std::string_view(copy, size) ||
		std::string_view(newest->m_heading, newest->m_heading_size) != std::string_view(heading_copy, heading_size);
	if (fresh) {
		if (own.m_count == ui_notice_limit)
			std::copy(own.m_list + 1, own.m_list + own.m_count--, own.m_list);
		newest = own.m_list + own.m_count++;
		newest->m_level = level;
		newest->m_fade = -1.f;
		newest->m_size = size;
		std::memcpy(newest->m_text, copy, size);
		newest->m_heading_size = heading_size;
		std::memcpy(newest->m_heading, heading_copy, heading_size);
	}
	if (!m_state->m_in_frame && (fresh || newest->m_left != seconds))
		m_state->redraw_after(0.f);
	newest->m_left = seconds;
	newest->m_starts = true;
}

bool c_ui_context::dismiss_notice() noexcept { return remove_notices(*m_state, false); }
void c_ui_context::clear_notices() noexcept { remove_notices(*m_state, true); }

// drawing only -----------------------------------------------------------------------------------------------------

void c_ui_context::progress(float fraction, std::string_view label) {
	auto& state = *m_state;
	if (!state.ready("progress"))
		return;

	++state.m_stats.m_items;
	const auto& metrics = state.m_style.m_metrics;
	const auto row = state.place(metrics.m_row);
	const float width = static_cast<float>(row.width());
	auto text = row, bar = state.centred(row, metrics.m_progress);
	if (!label.empty() && width >= metrics.m_inline_min) {
		bar.m_left += width * label_part;
		text.m_right = bar.m_left - metrics.m_control_gap;
	} else if (!label.empty()) {
		bar = state.centred(state.place_under(text, state.label_line(), metrics.m_progress * narrow_bar), metrics.m_progress);
	}
	state.m_layout.m_named = 0;
	state.m_layout.m_named_bounds = s_rectf::from_edges(row.m_left, row.m_top, row.m_right, (std::max)(row.m_bottom, bar.m_bottom));
	if (state.asks_width())
		state.ask_width(label.empty() ? least_bar : state.measure(label, { metrics.m_text }).m_x + metrics.m_control_gap + least_bar);

	if (state.visible(bar)) {
		s_ui_paint part;
		part.m_part = ui_part::track;
		part.m_bounds = bar;
		part.m_value_end = fraction > 0.f ? (std::min)(fraction, 1.f) : 0.f;
		part.m_enabled = !state.m_disabled;
		state.paint(part);
	}
	if (!label.empty())
		draw_text(text, label);
}

void c_ui_context::badge(std::string_view text, ui_color color) {
	auto& state = *m_state;
	if (!state.ready("badge"))
		return;

	++state.m_stats.m_items;
	const auto& metrics = state.m_style.m_metrics;
	const s_ui_font font{ metrics.m_text_small };
	auto bounds = state.centred(state.place(metrics.m_row), badge_height);
	state.m_layout.m_named = 0;
	state.m_layout.m_named_bounds = bounds;
	const bool visible = state.visible(bounds);
	if (text.empty() || (!visible && !state.asks_width()))
		return;

	const float width = state.measure(text, font).m_x + 2.f * metrics.m_control_padding;
	state.ask_width(width);
	bounds.m_right = (std::min)(bounds.m_right, bounds.m_left + width);
	state.m_layout.m_named_bounds = bounds;
	if (!visible)
		return;

	const auto role = state.m_disabled ? ui_color::text_disabled : color < ui_color::count ? color : ui_color::status_info;
	s_ui_paint part;
	part.m_part = ui_part::badge;
	part.m_bounds = bounds;
	part.m_enabled = !state.m_disabled;
	part.m_color = state.m_style.m_theme[role];
	state.paint(part);
	bounds.m_left += metrics.m_control_padding;
	bounds.m_right -= metrics.m_control_padding;
	state.draw_text(0, bounds, text, font, role, ui_align::center);
}

void c_ui_context::section(std::string_view text) {
	auto& state = *m_state;
	if (!state.ready("section"))
		return;

	++state.m_stats.m_items;
	const auto& metrics = state.m_style.m_metrics;
	const s_ui_font font{ metrics.m_text_small };
	next_cell(state);
	auto& layout = state.m_layout;
	if (!is_first(layout)) // it belongs to what comes below it
		layout.m_gap = (std::max)(layout.m_gap, metrics.m_row_gap + metrics.m_control_gap);
	const auto row = state.place_below(section_height);
	layout.m_named = 0;
	layout.m_named_bounds = row;
	const bool visible = state.visible(row);
	if (!visible && !state.asks_width())
		return;

	const float width = text.empty() ? 0.f : state.measure(text, font).m_x + metrics.m_control_gap;
	state.ask_width(width);
	if (!visible)
		return;

	state.draw_text(0, row, text, font, state.m_disabled ? ui_color::text_disabled : ui_color::text_muted, ui_align::start);
	s_ui_paint line;
	line.m_part = ui_part::separator;
	line.m_bounds = state.centred(row, metrics.m_border);
	line.m_bounds.m_left += width;
	if (!line.m_bounds.empty())
		state.paint(line);
}
