#include "pch.h"
#include "ui_state.h"
#include <cfloat>
#include <cmath>

using namespace fgui;

namespace {
	constexpr s_pointf default_size(480.f, 360.f);
	constexpr float default_step = 24.f;  // each further window lies that much lower right
	constexpr float reachable = 48.f;     // of a title bar, always inside of the target
	constexpr float largest = 65536.f;    // side of a window, more is no placement
	constexpr float corner_side = 16.f;
	constexpr float shortest_thumb = 24.f;
	constexpr float least_thumb = 8.f;    // a shorter one is only shown, nobody can press it or beside it
	constexpr float bar_distance = 2.f;   // of the scrollbar to what lies beside it, at least
	constexpr float bar_end = 4.f;        // and to the upper and lower edge
	constexpr float spare_steps = 64.f;   // in a unit, see s_ui_entry::m_spare

	s_rectf moved_to(const s_rectf& rect, float left, float top) {
		return s_rectf::from_edges(left, top, left + static_cast<float>(rect.width()), top + static_cast<float>(rect.height()));
	}

	bool can_place(const s_rectf& placement, float bar) {
		return !placement.empty() && placement.width() >= reachable && placement.width() <= largest && placement.height() >= (std::max)(bar, 1.f) && placement.height() <= largest;
	}

	void set_order(s_ui_state& state, s_ui_window& window, bool filled) {
		window.m_filled = filled;
		window.m_order = filled ? filled_window_order : static_cast<uint16_t>(first_window_order + state.m_top_order++);
	}

	// null if all are on the screen
	s_ui_window* window_slot(s_ui_state& state, uint64_t id, bool filled) {
		auto* const begin = state.m_windows;
		auto* end = begin + state.m_window_count;
		auto* slot = std::find_if(begin, end, [id](const s_ui_window& w) { return w.m_id == id; });
		if (slot != end && slot->m_frame == state.m_last_frame) {
			if (slot->m_filled != filled)
				set_order(state, *slot, filled);
			return slot;
		}

		if (slot == end) {
			if (state.m_window_count < ui_window_limit) {
				++state.m_window_count;
				++end;
			} else {
				slot = std::min_element(begin, end, [](const s_ui_window& a, const s_ui_window& b) { return a.m_frame < b.m_frame; });
				if (state.m_frame - slot->m_frame < 2)
					return nullptr;
			}
			*slot = {};
			slot->m_id = id;
		}

		// one that appears comes to the front and is active, but a filled one comes in behind what is there
		const bool behind = filled && std::any_of(begin, end, [&](const s_ui_window& w) {
			return w.m_id != id && (w.m_frame == state.m_last_frame || w.m_frame == state.m_frame);
		});
		if (behind) {
			std::rotate(begin, slot, slot + 1);
			slot = begin;
		} else {
			std::rotate(slot, slot + 1, end);
			slot = end - 1;
		}
		set_order(state, *slot, filled);
		return slot;
	}

	void place_window(s_ui_state& state, s_ui_window& window, const s_ui_window_desc& desc, float bar) {
		if (desc.m_fill_target) {
			window.m_bounds = s_rectf::from_edges(0.f, 0.f, state.m_target.m_x, state.m_target.m_y);
			window.m_placed = false;
			return;
		}
		if (desc.m_placement && can_place(*desc.m_placement, bar)) {
			window.m_bounds = *desc.m_placement;
			window.m_placed = true;
		}
		const auto target = state.m_target;
		const bool has_target = target.m_x > 0.f && target.m_y > 0.f;
		if (!window.m_placed) {
			const float offset = default_step * static_cast<float>(window.m_order - first_window_order);
			const s_pointf size = has_target ? s_pointf{ (std::min)(default_size.m_x, target.m_x), (std::min)(default_size.m_y, target.m_y) } : default_size;
			// where there is no room for a step they lie on top of each other, but with their close buttons in view
			const s_pointf room{ (std::max)(target.m_x - size.m_x, 0.f), (std::max)(target.m_y - size.m_y, 0.f) };
			window.m_bounds = s_rectf::from_extent({ (std::min)(room.m_x * 0.5f + offset, room.m_x), (std::min)(room.m_y * 0.5f + offset, room.m_y) }, size);
			window.m_placed = has_target;
		}

		// where the pointer is now minus where it took hold, both in fractions. rounding goes into the drawing only
		const float width = static_cast<float>(window.m_bounds.width());
		const auto within_reach = [&](s_pointf origin) -> s_pointf {
			if (!has_target)
				return origin;
			return { std::clamp(origin.m_x, reachable - width, (std::max)(target.m_x - reachable, reachable - width)),
				std::clamp(origin.m_y, 0.f, (std::max)(target.m_y - (bar > 0.f ? bar : reachable), 0.f)) };
		};
		s_pointf origin = within_reach({ window.m_bounds.m_left, window.m_bounds.m_top });
		const bool held = desc.m_title_bar && desc.m_movable && state.dragged(piece_id(window.m_id, ui_piece::title), origin, origin);
		origin = within_reach(origin);
		window.m_bounds = moved_to(window.m_bounds, origin.m_x, origin.m_y);
		if (held && desc.m_placement)
			*desc.m_placement = window.m_bounds;
	}

	// what is drawn: whole pixels, so that all in it moves by the same steps. taller than the target it could never be seen whole,
	// so it ends there and scrolls. its own size is kept
	s_rectf shown_bounds(const s_ui_state& state, const s_rectf& own, float bar) {
		const float left = state.snap(own.m_left), top = state.snap(own.m_top);
		auto bounds = s_rectf::from_edges(left, top, left + state.snap(static_cast<float>(own.width())), top + state.snap(static_cast<float>(own.height())));
		if (state.m_target.m_y > 0.f && bounds.height() > state.m_target.m_y)
			bounds.m_bottom = (std::max)(state.m_target.m_y, bounds.m_top + bar + 2.f * state.row_height());
		return bounds;
	}

	// beside what is placed next. more than the padding of a window would leave the bar without its area
	float room_beside(const s_ui_state& state) {
		const auto& metrics = state.m_style.m_metrics;
		return std::clamp(state.m_layout.m_edge - state.m_layout.m_right, 0.f, state.snap(metrics.m_panel_padding) + state.snap(metrics.m_border));
	}

	// one edge. what is smaller or further out than it may be stays until it is moved, and never jumps
	float resized(float from, float to, float start, float least, float end) {
		if (std::abs(to - from) < 1.f / 1024.f)
			return from;
		const float nearest = (std::min)((std::max)(start + least, reachable), from);
		return std::clamp(to, nearest, (std::max)(end, from));
	}

	void resize_window(s_ui_state& state, s_ui_window& window, const s_ui_window_desc& desc, float bar) {
		auto& own = window.m_bounds;
		const auto target = state.m_target;
		const auto shown = shown_bounds(state, own, bar);
		// the corner that is seen is the one that is moved
		const float bottom = own.height() - shown.height() > 1. ? shown.m_bottom : own.m_bottom;
		s_pointf corner(own.m_right, bottom);
		if (!state.dragged(piece_id(window.m_id, ui_piece::corner), corner, corner) || !(target.m_x > 0.f && target.m_y > 0.f))
			return;

		const float least_width = std::isfinite(desc.m_min_size.m_x) ? (std::max)(desc.m_min_size.m_x, reachable) : reachable;
		const float rows = bar + 2.f * state.row_height();
		const float least_height = std::isfinite(desc.m_min_size.m_y) ? (std::max)(desc.m_min_size.m_y, rows) : rows;
		own.m_right = resized(own.m_right, corner.m_x, own.m_left, least_width, target.m_x);
		if (const float moved = resized(bottom, corner.m_y, own.m_top, least_height, target.m_y); moved != bottom)
			own.m_bottom = moved;
		if (desc.m_placement)
			*desc.m_placement = own;
	}
}

// scrolling -------------------------------------------------------------------------------------------------------

// nobody wants to scroll to a padding, or by a pixel that was lost in rounding. that pixel is not on top of the padding, or the
// ring of the last control would be cut
bool s_ui_state::overflows(const s_ui_entry& area, float height) const noexcept {
	return area.m_values[1] - height > (std::max)(static_cast<float>(area.m_spare) / spare_steps, 1.1f / m_scale) + 1.f / spare_steps;
}

float s_ui_state::missing_lane(float room, double width) const noexcept {
	const double missing = m_style.m_metrics.m_scrollbar + 2. * bar_distance - room;
	return missing > 1. / 64. ? static_cast<float>((std::max)((std::min)(missing, width * 0.5), 0.)) : 0.f;
}

bool s_ui_state::begin_scroll(uint64_t id, const c_ui_key& key, const s_rectf& view, float padding, float right, s_ui_table_view* table) {
	const float height = static_cast<float>(view.height());
	s_ui_entry* entry = touch(id, table ? ui_entry::table : ui_entry::scroll, key);
	const bool owned = entry != nullptr;
	const bool enabled = !table || table->m_enabled;
	float offset = 0.f, limit = 0.f, content = 0.f;
	if (table && entry) {
		// only the bar uses the projected floats. a table measures itself, never place it at -offset
		offset = static_cast<float>(table->m_offset);
		limit = static_cast<float>(table->m_limit);
		content = limit + height;
	} else if (entry) {
		content = entry->m_values[1];
		limit = overflows(*entry, height) ? content - height : 0.f;
		offset = entry->m_values[0];
		entry->m_values[2] = height;
	}
	if (const float missing = entry ? missing_lane(view.m_right - right, static_cast<double>(right) - view.m_left - padding) : 0.f; missing > 0.f) {
		// a picture gets lower when it gets narrower. it gives way as long as it would need the bar without that, or both come and go
		const float rest = right - view.m_left - padding - missing;
		const bool stays = (entry->m_flags & entry_narrow) && rest > 0.f && overflows(*entry, height * rest / (rest + missing));
		entry->m_flags = static_cast<uint8_t>(limit > 0.f || stays ? entry->m_flags | entry_narrow : entry->m_flags & ~entry_narrow);
		if (entry->m_flags & entry_narrow)
			right -= missing;
	}

	s_ui_record area;
	area.m_id = id;
	area.m_bounds = area.m_hit = view;
	area.m_role = ui_role::scroll_area;
	area.m_flags = record_enabled;
	if (table)
		area.m_flags |= record_table;
	const size_t area_index = m_records.size();
	if (owned)
		add_record(area);

	// all of the free space beside the content takes the mouse, the bar is only the middle of it
	const auto lane = s_rectf::from_edges(right, view.m_top + bar_end, view.m_right, view.m_bottom - (std::max)(m_layout.m_cells.m_corner, bar_end));
	const float lane_height = static_cast<float>(lane.height());
	const uint64_t lane_id = piece_id(id, ui_piece::lane), thumb_id = piece_id(id, ui_piece::thumb);
	m_layout.m_thumb = {};
	if (!enabled) {
		discard_input(lane_id);
		discard_input(thumb_id);
	}
	if (limit > 0.f && lane_height > 0.f && touch(lane_id, ui_entry::item, key) && touch(thumb_id, ui_entry::item, key)) {
		// it can always move, and be pressed beside
		const float least = (std::min)(shortest_thumb, lane_height * 0.5f), length = std::clamp(lane_height * height / content, least, lane_height - least);
		const float travel = lane_height - length;
		const auto top = [&] { return lane.m_top + travel * (std::min)(offset / limit, 1.f); };
		s_pointf origin(lane.m_left, top());
		if (enabled && travel > 0.f && dragged(thumb_id, origin, origin)) {
			const float share = std::clamp((origin.m_y - lane.m_top) / travel, 0.f, 1.f);
			offset = share * limit;
			if (table)
				table->m_offset = share * table->m_limit;
		}

		// a press above or below the thumb goes on like page up and page down
		const float page = (std::max)(height - m_style.m_metrics.m_row, m_style.m_metrics.m_row);
		if (enabled && m_has_owned)
			for (const auto& event : m_events)
				if (event.m_owner == lane_id && event.m_input.m_type == input_event_type::mouse_down && !event.m_input.m_button) {
					const float beside = event.m_position.m_y - top();
					const float step = beside < 0.f ? -page : beside >= length ? page : 0.f;
					if (table)
						table->m_offset = std::clamp(table->m_offset + step, 0., table->m_limit);
					offset = std::clamp(offset + step, 0.f, limit);
				}

		m_layout.m_thumb = s_rectf::from_edges(lane.m_left, top(), lane.m_right, top() + length);
		m_layout.m_parent = id;
		s_ui_record record;
		record.m_flags = record_press | record_enabled | record_chrome;
		if (enabled && least >= least_thumb)
			for (const auto& [piece, bounds] : { std::pair(lane_id, lane), std::pair(thumb_id, m_layout.m_thumb) }) {
				record.m_id = piece;
				record.m_bounds = record.m_hit = bounds;
				add_record(record);
			}
		entry = find(id);
	}

	if (entry && !table) {
		// what is shown never goes past the end. what is kept waits in end_scroll for a height that stays, a list that is empty
		// for one frame must not lose its place
		entry->m_values[0] = offset;
		if (entry->m_flags & entry_measured)
			offset = (std::min)(offset, limit);
		m_records[area_index].m_scrolled = offset;
	}

	// the renderer rounds a clip that ends between two pixels to another side than the painter, and not always to the same
	m_renderer->push_clip_rect_f(s_rectf::from_edges(snap(view.m_left), snap(view.m_top), snap(view.m_right), snap(view.m_bottom)));
	m_layout.m_clip = s_rectf::from_edges((std::max)(view.m_left, m_layout.m_clip.m_left), (std::max)(view.m_top, m_layout.m_clip.m_top),
		(std::min)(view.m_right, m_layout.m_clip.m_right), (std::min)(view.m_bottom, m_layout.m_clip.m_bottom));
	m_layout.m_parent = owned ? id : m_layout.m_parent;
	m_layout.m_left = view.m_left + padding;
	m_layout.m_right = (std::max)(right, m_layout.m_left);
	m_layout.m_edge = m_layout.m_thumb.empty() ? view.m_right : m_layout.m_right;
	m_layout.m_space_top = m_layout.m_space_end = -FLT_MAX;
	m_layout.m_start = m_layout.m_cursor = view.m_top + padding - (table ? 0.f : snap(offset));
	m_layout.m_gap = 0.f;
	m_layout.m_limit = m_layout.m_start + height - 2.f * padding;
	m_layout.m_padding = padding;
	m_layout.m_asked = -1.f;
	m_layout.m_cells = {};
	return owned;
}

void s_ui_state::end_scroll(uint64_t id, const s_ui_layout& inner) noexcept {
	if (id && !inner.m_thumb.empty()) { // without an area of its own it is that of the one around it
		// only now: the entries of a list and the band of a lit row reach below it
		const uint64_t thumb_id = piece_id(id, ui_piece::thumb);
		s_ui_paint bar;
		bar.m_part = ui_part::scroll_thumb;
		bar.m_bounds = inner.m_thumb;
		bar.m_hover = m_hover == thumb_id || m_hover == piece_id(id, ui_piece::lane) ? 1.f : 0.f;
		bar.m_press = m_press == thumb_id ? 1.f : 0.f;
		try {
			paint(bar);
		} catch (...) {
			m_thrown = std::current_exception();
		}
	}
	if (inner.m_cells.m_area) {
		// what was named last can be scrolled out, a tooltip for it would show over something else
		m_layout.m_named = 0;
		m_layout.m_named_bounds = {};
		if (inner.m_asked >= 0.f)
			ask_width(inner.m_asked + missing_lane(room_beside(*this)));
	}

	s_ui_entry* const entry = find(id);
	if (!entry || entry->m_kind == ui_entry::table)
		return;

	const auto& metrics = m_style.m_metrics;
	const float content = inner.m_cursor - inner.m_start + 2.f * inner.m_padding;
	// all but the room for a ring, and a space() at the end. one that is higher than any gap is there to be scrolled to
	const float space = inner.m_cursor == inner.m_space_end ? inner.m_cursor - inner.m_space_top : 0.f;
	const float free = (std::max)(inner.m_padding - metrics.m_focus, 0.f) + (space <= (std::max)(metrics.m_group_gap, metrics.m_panel_padding) + 0.01f ? space : 0.f);
	const auto spare = static_cast<uint16_t>(std::lround((std::min)(free, 1000.f) * spare_steps));
	// positions carry the scroll offset, so equal heights differ in their last bits
	const bool same = (entry->m_flags & entry_measured) && std::abs(entry->m_values[1] - content) < 1.f / 64.f && std::abs(entry->m_spare - spare) <= 1 && entry->m_values[3] == inner.m_asked;
	if (!same) {
		entry->m_values[1] = content;
		entry->m_values[3] = inner.m_asked;
		entry->m_spare = spare;
		entry->m_flags |= entry_measured;
		redraw_after(0.f);
	}
	// wheel and keys go by the difference of the two heights
	const float limit = overflows(*entry, entry->m_values[2]) ? entry->m_values[1] - entry->m_values[2] : 0.f;
	if (limit == 0.f)
		entry->m_values[2] = (std::max)(entry->m_values[1], entry->m_values[2]);
	if (same)
		entry->m_values[0] = (std::min)(entry->m_values[0], limit);
}

// window ----------------------------------------------------------------------------------------------------------

c_ui_scope c_ui_context::window(c_ui_key key, std::string_view title, const s_ui_window_desc& desc) {
	auto& state = *m_state;
	if (!state.m_in_frame)
		return state.refuse(ui_problem::frame_misuse, key);
	if (desc.m_open && !*desc.m_open)
		return {};

	const uint64_t id = scope_hash(key, state.m_scope_id);
	if (!state.touch(id, ui_entry::item, key))
		return {};

	const auto& metrics = state.m_style.m_metrics;
	const uint64_t title_id = piece_id(id, ui_piece::title), close_id = piece_id(id, ui_piece::close);
	s_ui_item closing;
	closing.m_id = close_id;
	closing.m_enabled = !state.m_disabled;
	if (desc.m_open && desc.m_title_bar && state.activations(closing)) {
		*desc.m_open = false;
		state.redraw_after(0.f);
		return {};
	}

	s_ui_window* const slot = window_slot(state, id, desc.m_fill_target);
	if (!slot)
		return state.refuse(ui_problem::entries_full, key);
	if (state.m_depth == ui_scope_limit)
		return state.refuse(ui_problem::entries_full, key);
	slot->m_frame = state.m_frame;
	const float bar = desc.m_title_bar ? metrics.m_title_bar : 0.f;
	place_window(state, *slot, desc, bar);
	const uint64_t corner_id = piece_id(id, ui_piece::corner);
	const bool sizable = desc.m_resizable && !desc.m_fill_target && state.touch(corner_id, ui_entry::item, key);
	if (sizable)
		resize_window(state, *slot, desc, bar);
	const auto bounds = shown_bounds(state, slot->m_bounds, bar);
	const uint16_t order = slot->m_order;

	s_ui_open_scope* const scope = state.open(ui_scope::scroll);
	auto opened = state.hand_out();
	scope->m_id = piece_id(id, ui_piece::body);
	state.m_renderer->begin_layer(order);
	scope->m_has_layer = true;

	auto& layout = state.m_layout;
	layout = {};
	layout.m_surface = id;
	layout.m_order = order;
	layout.m_clip = s_rectf::from_edges(0.f, 0.f, state.m_target.m_x, state.m_target.m_y);

	s_ui_record frame;
	frame.m_id = id;
	frame.m_bounds = frame.m_hit = bounds;
	frame.m_role = ui_role::window;
	frame.m_flags = record_enabled;
	state.add_record(frame);
	layout.m_parent = id;

	// above whatever lies there, like the scrollbar
	if (sizable) {
		s_ui_record corner;
		corner.m_id = corner_id;
		corner.m_bounds = corner.m_hit = s_rectf::from_edges(bounds.m_right - corner_side, bounds.m_bottom - corner_side, bounds.m_right, bounds.m_bottom);
		corner.m_flags = record_enabled | record_press | record_chrome;
		state.add_record(corner);
		layout.m_cells.m_corner = corner_side - metrics.m_border;
		if (state.m_hover == corner_id || state.m_press == corner_id)
			state.m_output.m_cursor = ui_cursor::resize;
	}

	const auto title_bar = s_rectf::from_edges(bounds.m_left, bounds.m_top, bounds.m_right, (std::min)(bounds.m_top + bar, bounds.m_bottom));
	s_ui_paint face;
	face.m_part = ui_part::window;
	face.m_bounds = bounds;
	if (desc.m_title_bar)
		face.m_inner = title_bar;
	face.m_value = sizable ? 1.f : 0.f;
	face.m_value_end = desc.m_fill_target ? 1.f : 0.f;
	face.m_hover = sizable && state.m_hover == corner_id ? 1.f : 0.f;
	face.m_press = sizable && state.m_press == corner_id ? 1.f : 0.f;
	state.paint(face);

	if (desc.m_title_bar) {
		if (desc.m_movable && !desc.m_fill_target && state.touch(title_id, ui_entry::item, key)) {
			s_ui_record handle;
			handle.m_id = title_id;
			handle.m_bounds = handle.m_hit = title_bar;
			handle.m_flags = record_enabled | record_press;
			state.add_record(handle);
		}

		auto text = title_bar;
		text.m_left += metrics.m_panel_padding;
		text.m_right -= metrics.m_panel_padding;
		if (desc.m_open) {
			const float side = metrics.m_control, inset = (bar - side) * 0.5f;
			const auto cell = s_rectf::from_edges(bounds.m_right - inset - side, bounds.m_top + inset, bounds.m_right - inset, bounds.m_top + inset + side);
			text.m_right = cell.m_left - metrics.m_control_gap;
			const auto item = state.add_item(state.touch(close_id, ui_entry::item, key) ? close_id : 0, ui_role::button, cell, cell);
			if (item.m_id)
				state.m_records.back().m_flags |= record_chrome;
			s_ui_paint button;
			button.m_part = ui_part::item;
			button.m_bounds = button.m_inner = cell;
			button.m_value = static_cast<float>(ui_item_look::tab);
			button.m_hover = item.m_hover;
			button.m_press = item.m_press;
			state.paint(button);
			state.draw_text(close_id, cell, "\xc3\x97", { metrics.m_text_title }, item.m_enabled ? ui_color::text_secondary : ui_color::text_disabled, ui_align::center);
			state.paint_focus(item, cell);
		}
		state.draw_text(title_id, text, title, { metrics.m_text_title, 600 }, ui_color::text_primary, ui_align::start);
	}

	state.m_scope_id = id;
	// inside of the rim, on whole pixels like the window: everything in it moves by the same steps, and it is as far from the left
	// as from the right
	const float rim = state.snap(metrics.m_border), padding = state.snap(metrics.m_panel_padding);
	auto body = s_rectf::from_edges(state.snap(bounds.m_left + rim), state.snap(title_bar.m_bottom + (desc.m_title_bar ? 0.f : rim)),
		state.snap(bounds.m_right - rim), state.snap(bounds.m_bottom - rim));
	body.m_bottom = (std::max)(body.m_bottom, body.m_top);
	const float right = body.m_right - padding;
	if (desc.m_fill_target)
		body.m_right = bounds.m_right; // it has no rim, and a pointer at the edge of the screen has to be on the bar
	if (!state.begin_scroll(scope->m_id, key, body, padding, right))
		scope->m_id = 0;
	scope->m_has_clip = true;
	return opened;
}

c_ui_scope c_ui_context::scroll_area(c_ui_key key, float height) {
	auto& state = *m_state;
	if (!state.ready(key))
		return {};

	const uint64_t id = scope_hash(key, state.m_scope_id);
	auto& layout = state.m_layout;
	next_cell(state);
	if (!(height > 0.f && std::isfinite(height)))
		height = (std::max)(layout.m_limit - layout.m_cursor - layout.m_gap, 2.f * state.row_height());

	// what is in it begins where it would without the area. for the ring of a control at its edge the view reaches into the free
	// space around it, and only where there is none above the content moves
	const float padding = 2.f * state.m_style.m_metrics.m_focus, above = (std::min)(padding, room_above(layout));
	const bool asks = state.asks_width();
	const float room = room_beside(state);
	const auto place = state.place_below(height);
	const auto view = s_rectf::from_edges(place.m_left - ui_cell_reach, place.m_top - above, place.m_right + room, place.m_bottom);

	// the scope remembers the place after the area
	s_ui_open_scope* const scope = state.open(ui_scope::scroll);
	if (!scope)
		return state.refuse(ui_problem::entries_full, key);
	auto opened = state.hand_out();
	state.m_scope_id = id;
	scope->m_id = state.begin_scroll(id, key, view, padding, place.m_right) ? id : 0;
	scope->m_has_clip = true;
	layout.m_left = place.m_left;
	layout.m_right = (std::max)(layout.m_right, layout.m_left);
	layout.m_asked = asks ? 0.f : -1.f;
	layout.m_cells.m_area = true;
	layout.m_named = 0; // the control before it is not in here
	layout.m_named_bounds = {};
	return opened;
}

// group -----------------------------------------------------------------------------------------------------------

c_ui_scope c_ui_context::group(c_ui_key key, std::string_view title, const s_ui_group_desc& desc) {
	auto& state = *m_state;
	if (!state.ready(key))
		return {};

	const auto& metrics = state.m_style.m_metrics;
	const uint64_t id = scope_hash(key, state.m_scope_id);
	s_ui_entry* entry = state.touch(id, ui_entry::group, key);
	const bool owned = entry != nullptr;
	if (!entry)
		entry = state.find(id); // the first one with this key, its height is better than none

	next_group_cell(state, desc.m_column);
	auto& layout = state.m_layout;
	if (!is_first(layout))
		layout.m_gap = (std::max)(layout.m_gap, metrics.m_group_gap);

	// the header decides about the body, so its events come first
	const float top = layout.m_cursor + layout.m_gap;
	auto header = s_rectf::from_edges(layout.m_left, top, layout.m_right, top + metrics.m_group_header);
	const auto item = state.add_item(owned ? id : 0, desc.m_collapsible ? ui_role::group : ui_role::none, header, header);
	layout.m_named = item.m_id;
	layout.m_named_bounds = header;

	bool open = true;
	if (desc.m_collapsible) {
		open = entry && (entry->m_flags & entry_by_user) ? (entry->m_flags & entry_open) != 0 : desc.m_open;
		if (state.activations(item) % 2) {
			open = !open;
			entry->m_flags = static_cast<uint8_t>((entry->m_flags & entry_measured) | entry_by_user | (open ? entry_open : 0));
			state.redraw_after(0.f);
		}
	}

	const float title_inset = metrics.m_panel_padding + metrics.m_accent_bar_width;
	const float title_end = metrics.m_panel_padding + (desc.m_collapsible ? metrics.m_icon : 0.f);
	if (state.asks_width())
		state.ask_width(title_inset + state.measure(title, { metrics.m_text, 600 }).m_x + title_end);

	const float known = entry && (entry->m_flags & entry_measured) ? entry->m_values[0] : 0.f;
	auto bounds = header;
	bounds.m_bottom += open ? known : 0.f;
	if (state.visible(bounds)) {
		s_ui_paint box;
		box.m_part = ui_part::group;
		box.m_bounds = bounds;
		box.m_inner = header;
		box.m_value = open ? 1.f : 0.f;
		box.m_value_end = desc.m_collapsible ? 0.f : 1.f;
		box.m_hover = desc.m_collapsible ? item.m_hover : 0.f;
		box.m_press = desc.m_collapsible ? item.m_press : 0.f;
		box.m_enabled = item.m_enabled;
		state.paint(box);

		auto text = header;
		text.m_left += title_inset;
		text.m_right -= title_end;
		state.draw_text(id, text, title, { metrics.m_text, 600 }, item.m_enabled ? ui_color::text_header : ui_color::text_disabled, ui_align::start);
		if (item.m_visible)
			state.paint_focus(item, header);
	}

	layout.m_cursor = header.m_bottom;
	layout.m_gap = metrics.m_group_gap;
	if (!open)
		return {};

	s_ui_open_scope* const scope = state.open(ui_scope::group);
	if (!scope)
		return state.refuse(ui_problem::entries_full, key);
	auto opened = state.hand_out();
	scope->m_id = owned ? id : 0;
	state.m_scope_id = id;
	const float padding = state.snap(metrics.m_panel_padding);
	layout.m_left += padding;
	layout.m_edge = layout.m_right;
	layout.m_right = (std::max)(layout.m_right - padding, layout.m_left);
	layout.m_start = layout.m_cursor = header.m_bottom + padding;
	layout.m_limit -= padding;
	layout.m_gap = 0.f;
	layout.m_cells = {};
	if (state.asks_width())
		layout.m_asked = 0.f;
	if (known == 0.f) {
		// its background has no height yet, so the content is only measured
		layout.m_clip = {};
		state.m_renderer->push_clip_rect_f({});
		scope->m_has_clip = true;
	}
	return opened;
}

void s_ui_state::end_group(const s_ui_open_scope& scope, const s_ui_layout& inner, bool complete) noexcept {
	const float padding = snap(m_style.m_metrics.m_panel_padding);
	const float height = inner.m_cursor - inner.m_start + 2.f * padding;
	m_layout.m_cursor = inner.m_start - padding + height;
	m_layout.m_gap = m_style.m_metrics.m_group_gap;
	if (!complete)
		return;

	ask_width(inner.m_asked + 2.f * padding);
	// the scroll offset is in both ends, so equal heights differ in their last bits
	if (s_ui_entry* const entry = find(scope.m_id); entry && std::abs(entry->m_values[0] - height) >= 1.f / 64.f) {
		entry->m_values[0] = height;
		entry->m_flags |= entry_measured;
		redraw_after(0.f);
	}
}
