#include "pch.h"
#include "ui_state.h"
#include <cfloat>
#include <cmath>
#include <numeric>

using namespace fgui;

namespace {
	constexpr float width_slack = 1.f / 64.f; // the same width at another place differs in its last bits
	constexpr float least_label = 24.f;       // of a check row

	float usable(float v) {
		return v > 0.f && std::isfinite(v) ? v : 0.f;
	}

	bool has(uint8_t bits, uint32_t index) { return ((bits >> index) & 1) != 0; }

	// snap cumulative shares, leaving the last one the rest. a limit can force a fractional share
	void share_out(const s_ui_state& state, float total, const float* weights, uint32_t count, float* widths, const s_ui_track* tracks = nullptr) {
		uint32_t last = count;
		double sum = 0., before = 0.;
		for (uint32_t i = 0; i < count; ++i)
			if (weights[i] > 0.f) {
				sum += weights[i];
				last = i;
			}

		// keep enough for the minima that follow, and no more than they can take
		double least[ui_cell_limit + 1]{}, most[ui_cell_limit + 1]{};
		if (tracks)
			for (uint32_t i = count; i-- > 0;) {
				least[i] = least[i + 1];
				most[i] = most[i + 1];
				if (weights[i] > 0.f) {
					least[i] += tracks[i].m_min - widths[i];
					most[i] += tracks[i].m_kind == s_ui_track::kind::content ? weights[i] : tracks[i].m_max;
				}
			}

		float given = 0.f;
		for (uint32_t i = 0; i < count; ++i) {
			if (!(weights[i] > 0.f))
				continue;
			before += weights[i];
			// a share below half a pixel can round up past the end, and nothing would be left for the last one
			const float end = i == last ? total : (std::min)(state.snap(static_cast<float>(total * (before / sum))), total);
			if (tracks) {
				const auto& track = tracks[i];
				const float limit = track.m_kind == s_ui_track::kind::content ? weights[i] : track.m_max;
				const double edge = std::clamp<double>(end, total - most[i + 1], total - least[i + 1]);
				const float share = std::clamp(static_cast<float>(edge - given), track.m_min - widths[i], limit);
				widths[i] += share;
				given += share;
			} else {
				widths[i] += end - given;
				given = end;
			}
		}
	}

	// false if the remaining width is nobody's, e.g. every flex track reached its maximum
	bool share_flex(const s_ui_state& state, double rest, const s_ui_track* tracks, uint32_t count, float* widths) {
		float weights[ui_cell_limit]{};
		for (uint32_t i = 0; i < count; ++i)
			if (tracks[i].m_kind == s_ui_track::kind::flex) {
				weights[i] = tracks[i].m_size;
				if (!weights[i])
					rest -= widths[i] = tracks[i].m_min;
			}

		for (;;) {
			const double sum = std::accumulate(weights, weights + count, 0.);
			if (!sum)
				return false;

			const double unit = rest / sum;
			double adjustment = 0.;
			for (uint32_t i = 0; i < count; ++i)
				if (weights[i]) {
					const double share = unit * weights[i];
					adjustment += std::clamp<double>(share, tracks[i].m_min, tracks[i].m_max) - share;
				}

			// if clamping takes too much, shares can only fall: fix minima, not maxima. vice versa if it leaves room
			bool again = false;
			for (uint32_t i = 0; i < count; ++i) {
				const double share = unit * weights[i];
				if (weights[i] && (adjustment > 0. ? share < tracks[i].m_min : share > tracks[i].m_max)) {
					rest -= widths[i] = adjustment > 0. ? tracks[i].m_min : tracks[i].m_max;
					weights[i] = 0.f;
					again = true;
				}
			}
			if (!again) {
				share_out(state, static_cast<float>(rest), weights, count, widths, tracks);
				return true;
			}
		}
	}

	void leave_cell(s_ui_layout& layout) {
		auto& cells = layout.m_cells;
		cells.m_bottom = (std::max)(cells.m_bottom, layout.m_cursor);
		cells.m_after = (std::max)(cells.m_after, layout.m_gap);
		if (!has(cells.m_fixed, cells.m_index))
			cells.m_natural[cells.m_index] = (std::max)(cells.m_natural[cells.m_index], layout.m_asked);
	}

	void enter_cell(s_ui_layout& layout, uint32_t index) {
		auto& cells = layout.m_cells;
		cells.m_index = static_cast<uint8_t>(index);
		layout.m_left = cells.m_left[index];
		layout.m_right = cells.m_right[index];
		layout.m_edge = index + 1 < cells.m_count ? cells.m_left[index + 1] : cells.m_edge;
		layout.m_start = layout.m_cursor = cells.m_top;
		layout.m_gap = 0.f;
	}

	// all tracks of a row, for a check row with its label and box. false: they do not fit
	bool place_cells(s_ui_state& state, uint64_t id, const c_ui_key& key, const s_ui_entry* known, s_ui_track* tracks, uint32_t count, s_ui_layout_cells& cells) {
		const auto& layout = state.m_layout;
		const float gap = state.m_style.m_metrics.m_control_gap;
		const float available = layout.m_right - layout.m_left - gap * static_cast<float>(count - 1);
		float widths[ui_cell_limit]{}, excess[ui_cell_limit]{};
		float least = 0.f, flex_least = 0.f, spare = available, pool = 0.f;
		bool flexible = false;
		uint32_t content = 0;
		for (uint32_t i = 0; i < count; ++i) {
			auto& track = tracks[i];
			track.m_size = usable(track.m_size);
			track.m_min = track.m_kind == s_ui_track::kind::fixed ? track.m_size : usable(track.m_min);
			track.m_max = track.m_max >= 0.f && std::isfinite(track.m_max) ? (std::max)(track.m_min, track.m_max) : FLT_MAX;
			cells.m_natural[i] = track.m_min;
			cells.m_max[i] = track.m_max;
			least += track.m_min;
			if (track.m_kind == s_ui_track::kind::flex) {
				flex_least += track.m_min;
				continue;
			}
			widths[i] = track.m_min;
			if (track.m_kind == s_ui_track::kind::fixed) {
				cells.m_fixed |= 1 << i;
			} else if (content < ui_content_limit) {
				cells.m_content |= 1 << i;
				excess[i] = known ? std::clamp(known->m_values[content], track.m_min, track.m_max) - track.m_min : 0.f;
				pool += excess[i];
				++content;
			}
			spare -= widths[i];
		}

		const bool fits = least <= available + width_slack;
		const bool shrinks = pool > spare - flex_least + width_slack;
		if (shrinks) {
			// content gives way first, flex has nothing beyond its minimum any more
			share_out(state, (std::max)(spare - flex_least, 0.f), excess, count, widths, tracks);
			for (uint32_t i = 0; i < count; ++i)
				if (tracks[i].m_kind == s_ui_track::kind::flex)
					widths[i] = tracks[i].m_min;
		} else {
			for (uint32_t i = 0; i < count; ++i)
				widths[i] += excess[i];
			flexible = share_flex(state, spare - pool, tracks, count, widths);
		}

		float left = layout.m_left;
		for (uint32_t i = 0; i < count; ++i) {
			cells.m_left[i] = left;
			cells.m_right[i] = left + widths[i];
			left = cells.m_right[i] + gap;
		}
		// it is the edge of the container, not one that is close to it
		if (fits && (flexible || (shrinks && pool > 0.f)))
			cells.m_right[count - 1] = (std::max)(layout.m_right, cells.m_left[count - 1]);

		// a minimized window has no width, that is nobody's mistake
		if (!fits && state.m_target.m_x > 0.f)
			state.report(ui_problem::row_too_wide, id, key, least + gap * static_cast<float>(count - 1), (std::max)(layout.m_right - layout.m_left, 0.f));
		return fits;
	}

	// cells that keep their size end where the row ends, and not in the next column
	void clip_row(s_ui_state& state, s_ui_open_scope& scope) {
		auto& layout = state.m_layout;
		layout.m_clip.m_left = (std::max)(layout.m_clip.m_left, layout.m_left - ui_cell_reach);
		layout.m_clip.m_right = (std::min)(layout.m_clip.m_right, layout.m_right + ui_cell_reach);
		if (layout.m_clip.empty())
			layout.m_clip = {};
		state.m_renderer->push_clip_rect_f(s_rectf::from_edges(state.snap(layout.m_clip.m_left), state.snap(layout.m_clip.m_top), state.snap(layout.m_clip.m_right), state.snap(layout.m_clip.m_bottom)));
		scope.m_has_clip = true;
	}
}

// cells -----------------------------------------------------------------------------------------------------------

bool fgui::is_first(const s_ui_layout& layout) noexcept {
	return layout.m_cursor == layout.m_start || layout.m_cursor == layout.m_cells.m_spaced;
}

float fgui::room_above(const s_ui_layout& layout) noexcept {
	if (!is_first(layout))
		return layout.m_gap;
	return layout.m_cells.m_kind == ui_cells::none ? FLT_MAX : layout.m_cells.m_above; // the padding of the container
}

void fgui::next_cell(s_ui_state& state, bool group) {
	auto& layout = state.m_layout;
	auto& cells = layout.m_cells;
	if (cells.m_kind != ui_cells::row)
		return;

	uint32_t index = 0;
	if (cells.m_index < cells.m_count) {
		leave_cell(layout);
		index = cells.m_index + 1u;
		if (index == cells.m_count) {
			index = 0;
			cells.m_top = cells.m_bottom + cells.m_after;
			cells.m_above = cells.m_after;
			cells.m_lead = (std::max)(state.m_style.m_metrics.m_group_gap - cells.m_after, 0.f);
			cells.m_after = 0.f;
		}
	}
	if (!index) {
		if (group) {
			cells.m_top += cells.m_lead;
			cells.m_above += cells.m_lead;
		}
		cells.m_lead = 0.f;
	}
	enter_cell(layout, index);
	layout.m_asked = cells.m_asks || has(cells.m_content, index) ? 0.f : -1.f;
}

void fgui::next_group_cell(s_ui_state& state, int column) {
	next_cell(state, true);
	auto& layout = state.m_layout;
	auto& cells = layout.m_cells;
	if (cells.m_kind != ui_cells::columns)
		return;

	cells.m_cursors[cells.m_index] = layout.m_cursor;
	cells.m_gaps[cells.m_index] = layout.m_gap;
	const uint32_t index = static_cast<uint32_t>(std::clamp(column, 0, cells.m_count - 1));
	enter_cell(layout, index);
	layout.m_cursor = cells.m_cursors[index];
	layout.m_gap = cells.m_gaps[index];
}

s_rectf s_ui_state::place(float height) {
	next_cell(*this);
	return place_below(height);
}

s_rectf s_ui_state::place_below(float height) {
	const float top = m_layout.m_cursor + m_layout.m_gap;
	m_layout.m_cursor = top + height;
	m_layout.m_gap = m_style.m_metrics.m_row_gap;
	return s_rectf::from_edges(m_layout.m_left, top, m_layout.m_right, m_layout.m_cursor);
}

s_rectf s_ui_state::place_under(s_rectf& label, float line, float height) {
	label.m_bottom = label.m_top + line;
	m_layout.m_cursor = label.m_bottom;
	m_layout.m_gap = 0.f;
	const auto control = place_below(height);
	m_layout.m_gap = (std::max)(m_layout.m_gap, m_style.m_metrics.m_control_gap);
	return control;
}

float s_ui_state::label_line() const noexcept {
	return (std::min)(m_style.m_metrics.m_text * 1.5f + 1.f, row_height());
}

float s_ui_state::row_height() const noexcept {
	const auto& metrics = m_style.m_metrics;
	return (std::max)(metrics.m_row, metrics.m_control + 2.f * metrics.m_focus);
}

s_rectf s_ui_state::centred(const s_rectf& row, float height) const noexcept {
	const float top = row.m_top + (static_cast<float>(row.height()) - height) * 0.5f;
	return s_rectf::from_edges(row.m_left, top, row.m_right, top + height);
}

float s_ui_state::snap(float units) const noexcept {
	// what lies between two pixels goes to the same side in every frame, like in the painter
	return static_cast<float>(std::floor(static_cast<double>(units) * m_scale + 0.5 + 1. / 256.) / m_scale);
}

void s_ui_state::ask_width(float width) noexcept {
	if (asks_width())
		m_layout.m_asked = (std::max)(m_layout.m_asked, width);
}

void s_ui_state::end_cells(const s_ui_open_scope& scope, const s_ui_layout& inner, bool complete) noexcept {
	auto last = inner;
	auto& cells = last.m_cells;
	if (scope.m_kind == ui_scope::columns) {
		ask_width(inner.m_asked);
		cells.m_cursors[cells.m_index] = last.m_cursor;
		cells.m_gaps[cells.m_index] = last.m_gap;
		const float bottom = *std::max_element(cells.m_cursors, cells.m_cursors + cells.m_count);
		if (bottom == cells.m_top)
			return; // nothing was placed
		m_layout.m_cursor = bottom;
		m_layout.m_gap = *std::max_element(cells.m_gaps, cells.m_gaps + cells.m_count);
		return;
	}

	if (cells.m_check) {
		// the row is one control, what its children are called ends with it
		m_layout.m_named = scope.m_outer.m_named;
		m_layout.m_named_bounds = scope.m_outer.m_named_bounds;
	}
	const bool empty = cells.m_index >= cells.m_count;
	if (!empty)
		leave_cell(last);
	if (!empty || cells.m_check) {
		m_layout.m_cursor = cells.m_bottom;
		m_layout.m_gap = cells.m_after;
	}
	if (!complete)
		return;

	if (cells.m_asks) {
		float asked = cells.m_beside + m_style.m_metrics.m_control_gap * static_cast<float>(cells.m_count - 1);
		for (uint32_t i = 0; i < cells.m_count; ++i)
			asked += (std::min)(cells.m_natural[i], cells.m_max[i]);
		ask_width(asked);
	}
	s_ui_entry* const entry = find(scope.m_id);
	for (uint32_t i = 0, content = 0; entry && i < cells.m_count; ++i)
		if (has(cells.m_content, i)) {
			float& known = entry->m_values[content++];
			if (known != cells.m_natural[i]) {
				known = cells.m_natural[i];
				redraw_after(0.f);
			}
		}
}

// containers ------------------------------------------------------------------------------------------------------

c_ui_scope c_ui_context::row(c_ui_key key, std::initializer_list<s_ui_track> tracks) {
	auto& state = *m_state;
	if (!state.ready(key))
		return {};
	if (state.m_depth == ui_scope_limit)
		return state.refuse(ui_problem::entries_full, key);

	const uint64_t id = scope_hash(key, state.m_scope_id);
	const bool owned = state.touch(id, ui_entry::row, key) != nullptr;
	next_cell(state); // it can be the child of a row

	s_ui_track all[ui_cell_limit];
	const uint32_t count = tracks.size() ? static_cast<uint32_t>((std::min)(tracks.size(), size_t(ui_cell_limit))) : 1;
	std::copy_n(tracks.begin(), (std::min)(tracks.size(), size_t(count)), all);

	s_ui_layout_cells cells;
	cells.m_kind = ui_cells::row;
	cells.m_count = cells.m_index = static_cast<uint8_t>(count);
	cells.m_asks = state.asks_width();
	const bool fits = place_cells(state, id, key, state.find(id), all, count, cells);

	const auto& layout = state.m_layout;
	cells.m_top = cells.m_bottom = layout.m_cursor + layout.m_gap;
	cells.m_above = room_above(layout);
	cells.m_edge = layout.m_edge;
	if (!is_first(layout))
		cells.m_lead = (std::max)(state.m_style.m_metrics.m_group_gap - layout.m_gap, 0.f);

	s_ui_open_scope* const scope = state.open(ui_scope::row);
	auto opened = state.hand_out();
	scope->m_id = owned ? id : 0;
	state.m_scope_id = id;
	if (!fits)
		clip_row(state, *scope);
	state.m_layout.m_cells = cells;
	return opened;
}

c_ui_scope c_ui_context::check_row(c_ui_key key, std::string_view label, bool& value, std::initializer_list<s_ui_track> tracks, s_ui_result* result) {
	auto& state = *m_state;
	if (result)
		*result = {};
	if (!state.ready(key))
		return {};
	if (state.m_depth == ui_scope_limit)
		return state.refuse(ui_problem::entries_full, key);

	const auto& metrics = state.m_style.m_metrics;
	const s_ui_font font{ metrics.m_text };
	const uint64_t id = scope_hash(key, state.m_scope_id);
	// the control reports it if the key was there before
	const bool owned = !state.called(id) && state.touch(id, ui_entry::row, key);
	const auto row = state.place(state.row_height());

	s_ui_track all[ui_cell_limit];
	const size_t given = (std::min)(tracks.size(), size_t(ui_cell_limit - 2));
	const uint32_t children = static_cast<uint32_t>((std::max)(given, size_t(1)));
	all[0] = s_ui_track::flex(1.f, least_label);
	all[1] = s_ui_track::content();
	std::copy_n(tracks.begin(), given, all + 1);
	all[children + 1] = s_ui_track::fixed(metrics.m_check);
	s_ui_layout_cells cells;
	const bool fits = place_cells(state, id, key, state.find(id), all, children + 2, cells);

	auto text = row;
	text.m_right = cells.m_right[0];
	auto end = row;
	end.m_left = cells.m_left[children + 1];
	end.m_right = cells.m_right[children + 1];

	// label and box are one control with the cells of the others between them, so it has two records. Tab stops at the first
	const auto item = state.add_item(key, ui_role::checkbox, row, text);
	state.m_layout.m_named_bounds = text;
	if (item.m_id) {
		s_ui_record box = state.m_records.back();
		box.m_hit = end;
		box.m_flags &= ~record_tab_stop;
		state.add_record(box);
	}
	auto check = value ? ui_check::on : ui_check::off;
	const auto outcome = state.check_at(item, state.centred(end, metrics.m_check), check);
	if (outcome.m_changed)
		value = check == ui_check::on;
	if (result)
		*result = outcome;
	if (item.m_visible)
		state.draw_text(item.m_id, text, label, font, item.m_enabled ? ui_color::text_primary : ui_color::text_disabled, ui_align::start);

	// what is left are the tracks of the children
	const auto drop_first = [&](float* values) { std::copy(values + 1, values + 1 + children, values); };
	drop_first(cells.m_left);
	drop_first(cells.m_right);
	drop_first(cells.m_natural);
	drop_first(cells.m_max);
	cells.m_content >>= 1;
	cells.m_fixed >>= 1;
	cells.m_kind = ui_cells::row;
	cells.m_check = true;
	cells.m_count = cells.m_index = static_cast<uint8_t>(children);
	cells.m_top = row.m_top;
	cells.m_bottom = row.m_bottom;
	cells.m_after = state.m_layout.m_gap;
	cells.m_edge = end.m_left;
	cells.m_asks = state.asks_width();
	if (cells.m_asks)
		cells.m_beside = (std::max)(state.measure(label, font).m_x, least_label) + metrics.m_control_gap * 2.f + metrics.m_check;

	s_ui_open_scope* const scope = state.open(ui_scope::row);
	auto opened = state.hand_out();
	scope->m_id = owned ? id : 0;
	state.m_scope_id = id;
	if (!fits)
		clip_row(state, *scope);
	state.m_layout.m_cells = cells;
	return opened;
}

c_ui_scope c_ui_context::columns(int count) {
	auto& state = *m_state;
	if (!state.ready("columns"))
		return {};
	if (state.m_depth == ui_scope_limit)
		return state.refuse(ui_problem::entries_full, "columns");
	next_cell(state);

	// only the container decides how many there are, no content takes one away
	const auto& metrics = state.m_style.m_metrics;
	const auto& layout = state.m_layout;
	const float gap = metrics.m_group_gap, width = layout.m_right - layout.m_left;
	const float pitch = (std::max)(metrics.m_column_min, 1.f) + gap;
	const int room = static_cast<int>(std::clamp((width + gap + width_slack) / pitch, 1.f, static_cast<float>(ui_column_limit)));

	s_ui_layout_cells cells;
	cells.m_kind = ui_cells::columns;
	cells.m_count = static_cast<uint8_t>(std::clamp(count, 1, room));
	const float weights[ui_column_limit]{ 1.f, 1.f, 1.f, 1.f };
	float widths[ui_column_limit]{};
	share_out(state, (std::max)(width - gap * static_cast<float>(cells.m_count - 1), 0.f), weights, cells.m_count, widths);
	const bool first = is_first(layout);
	cells.m_above = first ? room_above(layout) : (std::max)(layout.m_gap, gap); // they are for groups
	cells.m_top = layout.m_cursor + (first ? layout.m_gap : cells.m_above);
	cells.m_edge = layout.m_edge;
	float left = layout.m_left;
	for (uint32_t i = 0; i < cells.m_count; ++i) {
		cells.m_left[i] = left;
		cells.m_right[i] = i + 1 == cells.m_count ? (std::max)(layout.m_right, left) : left + widths[i];
		cells.m_cursors[i] = cells.m_top;
		left = cells.m_right[i] + gap;
	}

	state.open(ui_scope::columns);
	auto opened = state.hand_out();
	state.m_layout.m_cells = cells;
	enter_cell(state.m_layout, 0);
	return opened;
}

void c_ui_context::space(float height) {
	auto& state = *m_state;
	if (!state.ready("space"))
		return;

	next_cell(state); // without a height as well, or the cells after it would change places
	auto& layout = state.m_layout;
	const bool first = is_first(layout);
	if (layout.m_cursor != layout.m_space_end)
		layout.m_space_top = layout.m_cursor;
	layout.m_cursor += usable(height); // the gap that waits for the next item stays the only one
	layout.m_space_end = layout.m_cursor;
	if (first)
		layout.m_cells.m_spaced = layout.m_cursor;
}

s_ui_item c_ui_context::item_at(c_ui_key key, ui_role role, const s_rectf& bounds) {
	auto& state = *m_state;
	s_ui_item nothing;
	nothing.m_visible = nothing.m_enabled = false;
	if (!state.ready(key))
		return nothing;

	auto& layout = state.m_layout;
	const auto& cells = layout.m_cells;
	const bool first = cells.m_kind == ui_cells::row && cells.m_index == cells.m_count;
	const float left = first ? cells.m_left[0] : layout.m_left;
	const float top = first ? cells.m_top : layout.m_start;
	const auto placed = s_rectf::from_edges(left + bounds.m_left, top + bounds.m_top, left + bounds.m_right, top + bounds.m_bottom);
	if (placed.empty() || placed.width() > FLT_MAX || placed.height() > FLT_MAX) {
		layout.m_named = 0;
		layout.m_named_bounds = {};
		return nothing;
	}
	return state.add_item(key, role, placed, placed);
}

s_ui_item c_ui_context::item(c_ui_key key, ui_role role, s_pointf size) {
	auto& state = *m_state;
	if (!state.ready(key)) {
		s_ui_item nothing;
		nothing.m_visible = nothing.m_enabled = false;
		return nothing;
	}

	auto bounds = state.place(size.m_y > 0.f && std::isfinite(size.m_y) ? size.m_y : state.row_height());
	if (size.m_x > 0.f && std::isfinite(size.m_x)) {
		state.ask_width(size.m_x);
		bounds.m_right = (std::min)(bounds.m_right, bounds.m_left + size.m_x);
	}
	return state.add_item(key, role, bounds, bounds);
}
