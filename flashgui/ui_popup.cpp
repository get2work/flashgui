#include "pch.h"
#include "ui_state.h"
#include <charconv>
#include <cmath>

using namespace fgui;

namespace {
	constexpr float anchor_gap = 2.f;
	constexpr float menu_padding = 1.f; // around the entries
	constexpr float least_width = 96.f; // for content that takes what there is
	constexpr float first_width = 240.f; // to measure in, before the content was asked

	// where the last click or key that a control got came from
	void find_point(const s_ui_state& state, s_ui_popup& popup) {
		popup.m_point = state.m_pointer;
		popup.m_has_point = state.m_has_pointer;
		for (size_t i = state.m_events.size(); i-- > 0;) {
			const auto& event = state.m_events[i];
			if (event.m_owner == ui_nobody || event.m_owner == ui_used)
				continue;
			if (event.m_input.m_type == input_event_type::mouse_up && event.m_inside) {
				popup.m_point = event.m_position;
				popup.m_has_point = true;
				return;
			}
			if (event.m_input.m_type == input_event_type::key_down) {
				popup.m_has_point = false;
				return;
			}
		}
	}

	// below its anchor, above it if there is more room, and never outside of the target
	s_rectf place_popup(const s_ui_state& state, s_ui_popup& popup, float width, float height, bool known) {
		// whole pixels, or what fills it ends short of the rim
		for (float* const size : { &width, &height })
			*size = static_cast<float>(std::ceil(static_cast<double>(*size) * state.m_scale - 1. / 256.) / state.m_scale);
		const auto target = state.m_target;
		const bool has_target = target.m_x > 0.f && target.m_y > 0.f;
		if (has_target) {
			width = (std::min)(width, target.m_x);
			height = (std::min)(height, target.m_y);
		}
		if (popup.m_modal)
			return s_rectf::from_extent({ state.snap((std::max)((target.m_x - width) * 0.5f, 0.f)), state.snap((std::max)((target.m_y - height) * 0.5f, 0.f)) }, { width, height });

		const auto& anchor = popup.m_anchor;
		const bool covers = anchor.empty();
		const float gap = covers ? 0.f : anchor_gap;
		const float below = target.m_y - anchor.m_bottom - gap, above = anchor.m_top - gap;
		if (!popup.m_placed && known && has_target) {
			popup.m_above = height > below && above > below;
			popup.m_placed = true;
		}
		// it scrolls before it hides what it belongs to
		if (has_target && !covers)
			height = (std::min)(height, (std::max)(popup.m_above ? above : below, 2.f * state.row_height()));

		s_pointf origin(anchor.m_left, popup.m_above ? anchor.m_top - gap - height : anchor.m_bottom + gap);
		if (has_target)
			origin = { std::clamp(origin.m_x, 0.f, target.m_x - width), std::clamp(origin.m_y, 0.f, target.m_y - height) };
		return s_rectf::from_extent({ state.snap(origin.m_x), state.snap(origin.m_y) }, { width, height });
	}
}

s_ui_popup* fgui::find_popup(s_ui_state& state, uint64_t id) noexcept {
	auto& popups = state.m_popups;
	const auto end = popups.m_open + popups.m_count;
	const auto found = std::find_if(popups.m_open, end, [id](const s_ui_popup& popup) { return popup.m_id == id; });
	return id && found != end ? found : nullptr;
}

// the pointer can move again after the popup closes. mark the drag's own last sample, even if it waits
static void end_drag(s_ui_state& state) noexcept {
	s_ui_event* last = nullptr;
	for (auto* const events : { &state.m_events, &state.m_delayed })
		for (auto& event : *events) {
			const auto& input = event.m_input;
			if (event.m_owner != state.m_press || input.m_button || (input.m_type != input_event_type::mouse_down && input.m_type != input_event_type::mouse_move))
				continue;
			if (!last || last->m_input.m_order < input.m_order)
				last = &event;
		}
	if (last)
		last->m_drag_end = true;
	else if (state.m_drag.m_id == state.m_press) // the last movement was in a previous frame
		state.m_drag.m_closed = true;
}

void fgui::close_popups(s_ui_state& state, uint32_t depth) noexcept {
	auto& popups = state.m_popups;
	if (depth >= popups.live())
		return;

	const auto closes = [&](uint64_t control) {
		for (const auto& record : state.m_last)
			if (record.m_id == control)
				for (uint32_t i = depth; i < popups.m_count; ++i)
					if (popups.m_open[i].m_id == record.m_surface)
						return true;
		return false;
	};
	if (state.m_press && closes(state.m_press)) {
		end_drag(state);
		state.m_press = 0;
	}
	if (state.m_right_press && closes(state.m_right_press))
		state.m_right_press = 0;
	if (state.m_held_key && closes(state.m_key_owners[state.m_held_key])) {
		// nor does anybody get the release of the keys
		state.silence_keys(state.m_key_owners[std::exchange(state.m_held_key, uint8_t(0))]);
	}

	// a press outside has ended what was typed already. closed by the program it ends the same way, in the next call of its field
	const bool ends = state.m_exclusive.m_id && !state.m_exclusive.m_capture && closes(state.m_exclusive.m_id);
	if (ends)
		state.m_edit.m_closed = std::exchange(state.m_exclusive, {}).m_id;

	for (uint32_t i = depth; i < popups.m_count; ++i) {
		popups.m_open[i].m_closing = true;
		popups.m_open[i].m_ends = ends;
	}
	state.set_focus(popups.m_open[depth].m_opener, state.m_focus_ring);
	state.redraw_after(0.f);
}

void fgui::close_loose_popups(s_ui_state& state) noexcept {
	const auto& popups = state.m_popups;
	uint64_t edited = 0; // where typed text would be lost
	if (state.m_exclusive.m_id && !state.m_exclusive.m_capture)
		for (const auto& record : state.m_last)
			if (record.m_id == state.m_exclusive.m_id)
				edited = record.m_surface;

	uint32_t depth = popups.live();
	while (depth && !popups.m_open[depth - 1].m_modal && popups.m_open[depth - 1].m_id != edited)
		--depth;
	close_popups(state, depth);
}

void fgui::settle_popups(s_ui_state& state) {
	auto& popups = state.m_popups;
	for (uint32_t i = 0; i < popups.live(); ++i) {
		const auto& popup = popups.m_open[i];
		// one that was opened in this frame can have its popup() before the call
		if (state.called(popup.m_id) || popup.m_opened == state.m_frame)
			continue;
		if (!popup.m_drawn)
			state.report(ui_problem::popup_not_drawn, popup.m_id, popup.m_key);
		close_popups(state, i);
	}
	// it stays for what was typed or clicked in it before it closed, until that has had its turn. not for a shortcut box, that closes
	// popups by an Escape of its own, and would do it a second time
	const auto awaited = [&state](uint64_t popup) {
		return std::any_of(state.m_records.begin(), state.m_records.end(), [&](const s_ui_record& record) {
			return record.m_surface == popup && record.m_role != ui_role::keybind && waits(state, record.m_id);
		});
	};
	const uint32_t live = popups.live();
	uint32_t kept = live;
	while (kept < popups.m_count && (std::exchange(popups.m_open[kept].m_ends, false) || awaited(popups.m_open[kept].m_id)))
		++kept;
	popups.m_count = kept;
	if (!live)
		return;

	// into the new one, but not away from what is being typed
	auto& popup = popups.m_open[live - 1];
	if (popup.m_focused || state.m_exclusive.m_id || !state.called(popup.m_id))
		return;
	popup.m_focused = true;
	const auto stop = std::find_if(state.m_records.begin(), state.m_records.end(), [&](const s_ui_record& record) {
		constexpr uint8_t needed = record_enabled | record_tab_stop;
		return record.m_surface == popup.m_id && (record.m_flags & needed) == needed;
	});
	const bool found = stop != state.m_records.end();
	state.set_focus(found ? stop->m_id : 0, state.m_focus_ring);
	if (found && (stop->m_keys & keys_text)) // as if Tab had come there
		state.m_exclusive = { stop->m_id };
}

// one that was still held when this popup closed. opened again it has the same ids, maybe at another place. a whole click still counts
static void forget_press(s_ui_state& state, uint64_t popup) {
	s_ui_event* last = nullptr;
	for (auto* const events : { &state.m_events, &state.m_delayed })
		for (auto& event : *events) {
			const auto& input = event.m_input;
			if (input.m_button || (input.m_type != input_event_type::mouse_down && input.m_type != input_event_type::mouse_up))
				continue;
			if (std::any_of(state.m_last.begin(), state.m_last.end(), [&](const s_ui_record& record) { return record.m_id == event.m_owner && record.m_surface == popup; }))
				last = &event;
		}
	if (last && last->m_input.m_type == input_event_type::mouse_down)
		last->m_owner = ui_used;
}

void fgui::open_popup(s_ui_state& state, uint64_t id, const c_ui_key& key, const s_rectf& anchor) {
	auto& popups = state.m_popups;
	// inside of the popup around the call, but not of one that is about to go
	uint32_t depth = state.m_layout.m_order >= first_popup_order ? state.m_layout.m_order - first_popup_order + 1u : 0u;
	if (depth && (depth > popups.m_count || popups.m_open[depth - 1].m_id != state.m_layout.m_surface))
		--depth;
	depth = (std::min)(depth, popups.live());
	if (depth == ui_popup_limit) {
		state.report(ui_problem::entries_full, id, key);
		return;
	}
	if (depth < popups.live() && popups.m_open[depth].m_id == id) {
		close_popups(state, depth + 1);
		return;
	}

	forget_press(state, id); // the old one can be gone from the list already

	// first, so that it inherits who had the focus before that one
	close_popups(state, depth);
	auto& popup = popups.m_open[depth];
	popup = {};
	popup.m_id = id;
	popup.m_opener = state.m_focus;
	popup.m_anchor = anchor;
	popup.m_opened = state.m_frame;
	find_point(state, popup);
	constexpr size_t room = std::size(popup.m_key) - 1;
	if (key.is_number())
		std::to_chars(popup.m_key, popup.m_key + room, key.number());
	else
		key.name().copy(popup.m_key, room);
	popups.m_count = depth + 1;
	state.redraw_after(0.f);
}

c_ui_scope fgui::begin_popup(s_ui_state& state, uint64_t id, const c_ui_key& key, const s_ui_popup_frame& frame) {
	s_ui_popup* const popup = find_popup(state, id);
	if (!popup || !state.touch(id, ui_entry::item, key))
		return {};
	if (state.m_depth + 2 > ui_scope_limit)
		return state.refuse(ui_problem::entries_full, key);

	const auto& metrics = state.m_style.m_metrics;
	const uint64_t body_id = piece_id(id, ui_piece::body);
	const bool first = !popup->m_drawn;
	if (first) {
		popup->m_drawn = true;
		popup->m_modal = frame.m_modal;
		if ((frame.m_at_pointer && popup->m_has_point) || popup->m_anchor.empty())
			popup->m_anchor = s_rectf::from_edges(popup->m_point.m_x, popup->m_point.m_y, popup->m_point.m_x, popup->m_point.m_y);
	}

	s_ui_entry* body = state.find(body_id);
	if (first && frame.m_height > 0.f && (body || (body = state.touch(body_id, ui_entry::scroll, key)))) {
		// as if it had been measured already
		body->m_frame = state.m_frame - 1;
		body->m_values[1] = frame.m_height;
		body->m_flags |= entry_measured;
	}
	if (first && body)
		body->m_values[0] = frame.m_scrolled;
	const bool known = body && (!first || frame.m_height > 0.f);
	const bool measures = !(frame.m_height > 0.f);
	// whole pixels: an edge between two of them goes up at both sides, so one rim gets wider and what fits is cut
	const float padding = measures ? state.snap(frame.m_padding) : 0.f, rim = state.snap(metrics.m_border + (measures ? 0.f : frame.m_padding));
	const float asked = body ? body->m_values[3] + 2.f * (padding + rim) : 0.f;
	const bool free_width = !(frame.m_width > 0.f && std::isfinite(frame.m_width));
	const float width = !free_width ? frame.m_width : known ? (std::max)(asked, least_width) : first_width;
	const float content = !measures ? frame.m_height : body ? body->m_values[1] : 0.f;
	const float height = (frame.m_shown > 0.f ? (std::min)(content, frame.m_shown) : content) + 2.f * rim;
	auto bounds = place_popup(state, *popup, width, height, known);

	// the bar lies in the padding. one that is too wide for that gets room of its own, only where there is one
	const float beside = measures ? padding : frame.m_beside > 0.f ? frame.m_beside : (std::max)(metrics.m_panel_padding - rim, 0.f);
	popup->m_taken = known && state.overflows(*body, static_cast<float>(bounds.height()) - 2.f * rim) ? state.missing_lane(beside) : 0.f;
	if (free_width && popup->m_taken > 0.f)
		bounds = place_popup(state, *popup, width + popup->m_taken, height, known);

	const auto order = static_cast<uint16_t>(first_popup_order + (popup - state.m_popups.m_open));
	s_ui_open_scope* scope = state.open(ui_scope::scroll);
	auto opened = state.hand_out();
	state.m_renderer->begin_layer(order);
	scope->m_has_layer = true;

	const auto whole = s_rectf::from_edges(0.f, 0.f, state.m_target.m_x, state.m_target.m_y);
	auto& layout = state.m_layout;
	layout = {};
	layout.m_surface = id;
	layout.m_order = order;
	if (known)
		layout.m_clip = whole;

	s_ui_record record;
	record.m_id = id;
	record.m_bounds = record.m_hit = bounds;
	record.m_role = ui_role::popup;
	record.m_flags = record_enabled;
	state.add_record(record);
	layout.m_parent = id;
	state.m_scope_id = id;

	if (known) {
		s_ui_paint face;
		if (popup->m_modal) {
			face.m_part = ui_part::shade;
			face.m_bounds = whole;
			face.m_value = 1.f;
			state.paint(face);
			face.m_value = 0.f;
		}
		face.m_part = ui_part::popup;
		face.m_bounds = bounds;
		state.paint(face);
	} else {
		// nobody knows its size yet, so the content is only measured
		state.m_renderer->push_clip_rect_f({});
		scope->m_has_clip = true;
		scope = state.open(ui_scope::scroll); // closed by the one around it
		state.redraw_after(0.f);
	}

	auto& view = popup->m_view;
	view = s_rectf::from_edges(state.snap(bounds.m_left + rim), state.snap(bounds.m_top + rim), state.snap(bounds.m_right - rim), state.snap(bounds.m_bottom - rim));
	view.m_right = (std::max)(view.m_right, view.m_left);
	view.m_bottom = (std::max)(view.m_bottom, view.m_top);
	scope->m_id = state.begin_scroll(body_id, key, view, padding, view.m_right - beside) ? body_id : 0;
	scope->m_has_clip = true;
	if (free_width)
		layout.m_asked = 0.f;
	return opened;
}

s_rectf fgui::entry_ring(const s_ui_state& state, const s_rectf& entry, bool marked) noexcept {
	const auto& metrics = state.m_style.m_metrics;
	const float inset = metrics.m_focus, bar = marked ? metrics.m_accent_bar_width + metrics.m_border : 0.f;
	return s_rectf::from_edges(entry.m_left + inset + bar, entry.m_top + inset, entry.m_right - inset, entry.m_bottom - inset);
}

// context ---------------------------------------------------------------------------------------------------------

void c_ui_context::open_popup(c_ui_key key) {
	auto& state = *m_state;
	if (state.ready(key))
		fgui::open_popup(state, scope_hash(key, state.m_scope_id), key, state.m_layout.m_named_bounds);
}

c_ui_scope c_ui_context::popup(c_ui_key key, const s_ui_popup_desc& desc) {
	auto& state = *m_state;
	if (!state.ready(key))
		return {};

	s_ui_popup_frame frame;
	frame.m_width = desc.m_width;
	frame.m_padding = state.m_style.m_metrics.m_panel_padding;
	frame.m_modal = desc.m_modal;
	frame.m_at_pointer = desc.m_at_pointer;
	return begin_popup(state, scope_hash(key, state.m_scope_id), key, frame);
}

void c_ui_context::close_popup() {
	auto& state = *m_state;
	if (!state.ready("close_popup"))
		return;
	if (state.m_layout.m_order < first_popup_order)
		state.report(ui_problem::frame_misuse, 0, "close_popup");
	else if (const auto* const popup = find_popup(state, state.m_layout.m_surface))
		close_popups(state, static_cast<uint32_t>(popup - state.m_popups.m_open));
}

s_ui_result c_ui_context::menu_item(c_ui_key key, std::string_view label, const s_ui_menu_item_desc& desc) {
	auto& state = *m_state;
	if (!state.ready(key))
		return {};

	const auto& metrics = state.m_style.m_metrics;
	const s_ui_font font{ metrics.m_text };
	auto& layout = state.m_layout;
	const auto* const popup = find_popup(state, layout.m_surface);
	const uint64_t body_id = piece_id(layout.m_surface, ui_piece::body);
	const bool fills = popup && layout.m_parent == body_id;
	const float edge = state.snap(metrics.m_border + menu_padding) - state.snap(metrics.m_border); // like a list, from the rim on
	if (fills && layout.m_cursor == layout.m_start) {
		// entries reach almost to the rim, other content does not
		layout.m_start = layout.m_cursor = layout.m_start - layout.m_padding + edge;
		layout.m_padding = edge;
	}
	if (!state.m_records.empty() && state.m_records.back().m_id == layout.m_named && state.m_records.back().m_role == ui_role::menu_item)
		layout.m_gap = 0.f;

	auto bounds = state.place(metrics.m_item);
	auto text = bounds;
	if (state.asks_width())
		state.ask_width(state.measure(label, font).m_x + (desc.m_shortcut.empty() ? 0.f : 3.f * metrics.m_control_gap + state.measure(desc.m_shortcut, font).m_x));
	if (fills) {
		bounds.m_left = popup->m_view.m_left + edge;
		bounds.m_right = popup->m_view.m_right - popup->m_taken - edge;
	}

	const auto item = state.add_item(key, ui_role::menu_item, bounds, bounds);
	if (item.m_id)
		state.m_records.back().m_flags |= record_arrows;
	auto result = state.look_at(item);
	result.m_activated = state.activations(item) != 0;
	if (result.m_activated && popup)
		close_popups(state, static_cast<uint32_t>(popup - state.m_popups.m_open));
	if (!item.m_visible)
		return result;

	// one highlight: the pointer takes the focus along when it moves, see c_router::run
	const bool hot = item.m_focused && (item.m_hovered || item.m_show_focus);
	s_ui_paint face;
	face.m_part = ui_part::item;
	face.m_bounds = bounds;
	face.m_value = static_cast<float>(ui_item_look::menu);
	face.m_hover = hot ? 1.f : 0.f;
	face.m_press = item.m_active && item.m_hovered ? 1.f : 0.f;
	face.m_enabled = item.m_enabled;
	face.m_selected = desc.m_checked;
	state.paint(face);

	const auto ink = !item.m_enabled ? ui_color::text_disabled : hot ? ui_color::text_primary : ui_color::text_secondary;
	if (!desc.m_shortcut.empty()) {
		state.draw_text(item.m_id, text, desc.m_shortcut, font, item.m_enabled ? ui_color::text_muted : ui_color::text_disabled, ui_align::end);
		text.m_right = (std::max)(text.m_right - state.measure(desc.m_shortcut, font).m_x - metrics.m_control_gap, text.m_left);
	}
	state.draw_text(item.m_id, text, label, font, ink, ui_align::start);
	state.paint_focus(item, entry_ring(state, bounds, desc.m_checked));
	return result;
}
