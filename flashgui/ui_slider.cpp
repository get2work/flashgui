#include "pch.h"
#include "ui_values.h"
#include <cmath>

using namespace fgui;

namespace {
	constexpr float well_inset = 2.f;
	constexpr float least_track = 48.f; // beside a label. also what a slider without one asks for
	constexpr float most_value = 0.6f; // of the row, for its boxes

	// s_ui_change::m_key of a drag: a blade, one of two on the same spot, or a sign
	constexpr uint8_t either_blade = 2;
	constexpr uint8_t sign_minus = 3, sign_plus = 4;

	double share(double value, const s_ui_number_range& range) {
		return std::clamp((value - range.m_min) / (range.m_max - range.m_min), 0., 1.);
	}

	double value_at(double part, const s_ui_number_range& range) {
		return on_grid(range.m_min + std::clamp(part, 0., 1.) * (range.m_max - range.m_min), range);
	}

	// of the track, not limited to it
	double share_at(float x, const s_rectf& track) {
		const double width = track.width();
		return width > 0. ? (static_cast<double>(x) - track.m_left) / width : 0.;
	}

	float place_of(double part, const s_rectf& track) {
		return track.m_left + static_cast<float>(part * track.width());
	}

	// the value after one key, from the grid point that is shown
	double stepped(double value, uint8_t key, const s_ui_number_range& range) {
		const double step = range.m_step > 0.f ? range.m_step : (range.m_max - range.m_min) / 100.;
		const double shown = on_grid(value, range);
		switch (key) {
		case VK_LEFT:
		case VK_DOWN: return on_grid(shown - step, range);
		case VK_RIGHT:
		case VK_UP: return on_grid(shown + step, range);
		case VK_NEXT: return on_grid(shown - 10. * step, range);
		case VK_PRIOR: return on_grid(shown + 10. * step, range);
		case VK_HOME: return range.m_min;
		case VK_END: return on_grid(range.m_max, range);
		default: return value;
		}
	}
}

c_ui_number_drag::c_ui_number_drag(s_ui_state& state, const s_ui_item& item, const s_ui_number_range& range, const s_ui_number_places& places, s_ui_numbers& numbers, s_ui_result& result)
	: m_state(state), m_item(item), m_range(range), m_places(places), m_numbers(numbers), m_result(result) {
	// signs, blades and held keys interpret the same fields differently. leave an incompatible change for settle_owners
	const auto incompatible = [&](const s_ui_change& change) {
		return item.m_id && change.m_id == item.m_id && (change.m_role != role() || change.m_whole != numbers.m_whole);
	};
	if (incompatible(state.m_drag) || incompatible(state.m_step)) {
		state.discard_input(item.m_id);
		return;
	}
	m_drag = state.take(state.m_drag, item.m_id);
	m_step = state.take(state.m_step, item.m_id);

	// the track moved under the pointer or changed its size, that is no movement. what the pointer moves in this frame still is, and
	// what was less than a step is kept
	const auto& track = places.m_track;
	if (m_drag.m_id && (state.m_rescaled || track.m_left != m_drag.m_left || track.m_right != m_drag.m_right)) {
		m_drag.m_down = state.m_last_pointer.m_x;
		m_drag.m_grab = m_drag.m_down - place_of(m_drag.m_share, track);
		m_drag.m_left = track.m_left;
		m_drag.m_right = track.m_right;
		m_drag.m_moved = false;
	}

	if (state.m_interrupted || !item.m_enabled) {
		cancel(m_drag);
		cancel(m_step);
	}
}

ui_role c_ui_number_drag::role() const noexcept {
	if (!m_places.m_minus.empty())
		return ui_role::stepper;
	return m_numbers.m_count == 2 ? ui_role::range_slider : ui_role::slider;
}

// a step keeps its blade in m_down
uint8_t c_ui_number_drag::blade_of(const s_ui_change& change) const noexcept {
	return m_numbers.m_count < 2 ? 0 : &change == &m_step ? static_cast<uint8_t>(change.m_down) : change.m_key;
}

uint8_t c_ui_number_drag::used() const noexcept {
	const auto& last = m_state.m_edit;
	return m_numbers.m_count > 1 && last.m_blade_id == m_item.m_id ? last.m_blade : 0;
}

void c_ui_number_drag::use(uint8_t blade) noexcept {
	if (m_numbers.m_count < 2)
		return;
	m_state.m_edit.m_blade_id = m_item.m_id;
	m_state.m_edit.m_blade = blade;
}

// the rules of the router, which does not ask them in the frame in which Tab or a press gave the whole keyboard
bool c_ui_number_drag::accepts(const s_input_event& event) const noexcept {
	const uint8_t held = m_state.m_held_key;
	// another one is stepped until it gets the release, and that can wait although the router saw it
	if (m_state.m_step.m_id || m_state.m_next_step.m_id)
		return false;
	return !(event.m_modifiers & (modifier_ctrl | modifier_alt | modifier_super)) && (!held || m_state.m_key_owners[held] == m_item.m_id);
}

void c_ui_number_drag::let_go() {
	if (m_drag.m_id)
		commit(m_drag);
	end_step();
}

// its key can still be down, the next repeat begins another edit. Escape is not for this one any more
void c_ui_number_drag::end_step() {
	if (!m_step.m_id)
		return;
	const uint8_t key = m_step.m_key;
	commit(m_step);
	if (m_state.m_held_key == key) // one that was pressed since then has its turn in the next frame
		m_state.m_held_key = 0;
}

void c_ui_number_drag::abandon() {
	cancel(m_drag);
	cancel(m_step);
	m_state.release(m_item.m_id);
}

// until it is released, that or a new press can come later in this frame
void c_ui_number_drag::silence(uint8_t key, const s_ui_event& event) noexcept {
	auto& events = m_state.m_events;
	for (size_t i = static_cast<size_t>(&event - events.data()) + 1; i < events.size(); ++i) {
		if (events[i].m_input.m_key != key)
			continue;
		if (!events[i].m_input.m_repeat)
			return;
		if (events[i].m_owner == m_item.m_id)
			events[i].m_owner = ui_used;
	}
	if (m_state.m_key_owners[key] == m_item.m_id)
		m_state.m_key_owners[key] = ui_used;
}

void c_ui_number_drag::escape(const s_ui_event& event) {
	cancel(m_drag);
	cancel(m_step);
	// the button stays with the ui, but nobody has it. not one that goes down after this, the router is through with the frame
	const s_ui_event* const end = m_state.m_events.data() + m_state.m_events.size();
	const bool pressed_later = std::any_of(&event + 1, end, [this](const s_ui_event& later) {
		return later.m_owner == m_item.m_id && later.m_input.m_type == input_event_type::mouse_down && !later.m_input.m_button;
	});
	if (m_state.m_press == m_item.m_id && !pressed_later)
		m_state.m_press = 0;
	for (uint8_t key = VK_PRIOR; key <= VK_DOWN; ++key)
		silence(key, event);
}

// that is still down when another one is let go. the owners are those of the end of the frame, with keys that go down after this
uint8_t c_ui_number_drag::older_key(const s_ui_event& event) const noexcept {
	const s_ui_event* const end = m_state.m_events.data() + m_state.m_events.size();
	for (uint8_t key = VK_PRIOR; key <= VK_DOWN; ++key)
		if (m_state.m_key_owners[key] == m_item.m_id && std::none_of(&event + 1, end, [key](const s_ui_event& later) {
				// none: it waits, see hold_back
				return later.m_input.m_type != input_event_type::key_up && later.m_input.m_key == key && !later.m_input.m_repeat;
			}))
			return key;
	return 0;
}

// a wheel turn, a row that went away or a new scale can have moved it since. the same pixel is on another sign or blade then, or beside a box
s_pointf c_ui_number_drag::aimed(const s_ui_event& event) const noexcept {
	if (m_places.m_track.empty() && m_places.m_minus.empty()) // only a box, and all of it is that
		return event.m_position;
	auto from = event.m_from;
	auto at = event.m_aim;
	if (from.empty()) {
		const auto& last = m_state.m_last;
		const auto drawn = std::find_if(last.begin(), last.end(), [this](const s_ui_record& r) { return r.m_id == m_item.m_id; });
		if (drawn == last.end() || drawn->m_bounds.empty())
			return event.m_position;
		from = drawn->m_bounds;
		at = event.m_position;
	}
	const auto& to = m_item.m_bounds;
	// as a shift, so that one that did not move keeps the last bit
	return { at.m_x + (to.m_left - from.m_left) + static_cast<float>((at.m_x - from.m_left) * (to.width() - from.width()) / from.width()),
		at.m_y + (to.m_top - from.m_top) + static_cast<float>((at.m_y - from.m_top) * (to.height() - from.height()) / from.height()) };
}

uint8_t c_ui_number_drag::sign_at(s_pointf position) const noexcept {
	return m_places.m_minus.contains(position) ? sign_minus : m_places.m_plus.contains(position) ? sign_plus : either_blade;
}

void c_ui_number_drag::cancel(s_ui_change& change) {
	// a sign that is held changed nothing yet
	if (change.m_id && (&change == &m_step || m_places.m_minus.empty())) {
		const uint8_t blade = blade_of(change);
		if (blade < either_blade) {
			// the other end may have moved since the start of the edit
			m_numbers.m_values[blade] = m_range.m_exact ? m_numbers.limited(blade, change.m_start) : change.m_start;
		}
		m_result.m_cancelled = true;
	}
	change = {};
}

void c_ui_number_drag::commit(s_ui_change& change) {
	if (blade_of(change) < either_blade)
		m_result.m_committed |= m_numbers.differs(blade_of(change), change.m_start);
	change = {};
}

void c_ui_number_drag::follow(float x) {
	auto& drag = m_drag;
	drag.m_moved |= x != drag.m_down;
	if (!drag.m_moved)
		return;
	drag.m_share = share_at(x - drag.m_grab, m_places.m_track);
	const double value = m_numbers.rounded(value_at(drag.m_share, m_range));
	// two blades on one spot: the first one that can move that way is taken, at the end of the track that is only one
	const uint8_t blade = blade_of(drag) == either_blade ? x > drag.m_down : blade_of(drag);
	const double limited = m_numbers.limited(blade, value);
	if (blade_of(drag) == either_blade) {
		if (!m_numbers.differs(blade, limited))
			return;
		drag.m_start = m_numbers.m_values[blade];
		drag.m_key = blade;
		use(blade);
	}
	m_numbers.m_values[blade] = limited;
}

bool c_ui_number_drag::press(const s_ui_event& event) {
	auto& drag = m_drag;
	if (!m_places.m_minus.empty()) {
		// each click is an edit of its own
		end_step();
		if (reported(m_result))
			return false;
		drag = {};
		drag.m_id = m_item.m_id;
		drag.m_key = sign_at(aimed(event));
		return true;
	}

	const auto& track = m_places.m_track;
	const float x = event.m_position.m_x, aim = aimed(event).m_x, half = m_state.m_style.m_metrics.m_blade_width * 0.5f;
	const auto place = [&](uint8_t blade) { return place_of(share(m_numbers.rounded(on_grid(m_numbers.m_values[blade], m_range)), m_range), track); };
	uint8_t blade = 0;
	if (m_numbers.m_count > 1) {
		const float low = std::abs(aim - place(0)), high = std::abs(aim - place(1));
		if (std::abs(place(0) - place(1)) > 0.5f)
			blade = high < low;
		else
			blade = low <= half || m_state.m_rescaled ? either_blade : aim > place(0);
	}
	// a key that is still held belongs to the same edit from here on, but not one for the other blade
	if (m_step.m_id && blade_of(m_step) != blade) {
		end_step();
		if (reported(m_result))
			return false;
	}
	drag = {};
	drag.m_id = m_item.m_id;
	drag.m_key = blade;
	const uint8_t held = blade == either_blade ? 0 : blade;
	double& value = m_numbers.m_values[held];
	drag.m_start = value;
	if (m_step.m_id) {
		drag.m_start = m_step.m_start;
		m_step = {};
	}
	if (blade != either_blade)
		use(blade);

	drag.m_down = x;
	drag.m_left = track.m_left;
	drag.m_right = track.m_right;
	drag.m_share = share(m_numbers.rounded(on_grid(value, m_range)), m_range);
	drag.m_grab = x - place_of(drag.m_share, track);
	// the press was aimed at the track of the last frame, on another one it says nothing about a value
	if (!m_state.m_rescaled && std::abs(aim - place_of(drag.m_share, track)) > half) {
		drag.m_grab = x - aim;
		drag.m_share = share_at(aim, track);
		value = m_numbers.limited(held, m_numbers.rounded(value_at(drag.m_share, m_range)));
	}
	return true;
}

void c_ui_number_drag::key(uint8_t key) {
	// the pointer has it. what a key changed now would be the start of an edit of its own, and Escape would go back only to that
	if (m_drag.m_id)
		return;
	if (!m_step.m_id) {
		const uint8_t blade = used();
		m_step.m_id = m_item.m_id;
		m_step.m_down = blade;
		m_step.m_start = m_numbers.m_values[blade];
		use(blade);
	}
	m_step.m_key = key;
	const uint8_t blade = blade_of(m_step);
	m_numbers.m_values[blade] = m_numbers.limited(blade, m_numbers.rounded(stepped(m_numbers.m_values[blade], key, m_range)));
}

void c_ui_number_drag::take(const s_ui_event& routed) {
	if (!m_item.m_id || !m_item.m_enabled)
		return;
	const auto& event = routed.m_input;
	if (event.m_type == input_event_type::cancel) {
		if (m_drag.m_closed && m_places.m_minus.empty())
			commit(m_drag);
		else
			cancel(m_drag);
		if (!ends_buttons_only(event.m_cancel))
			cancel(m_step);
	}
	if (routed.m_owner != m_item.m_id || event.m_button)
		return;
	if (reported(m_result) && !changing()) {
		postpone(m_state, m_item.m_id, &routed);
		return;
	}

	switch (event.m_type) {
	case input_event_type::mouse_down:
		if (!press(routed)) {
			postpone(m_state, m_item.m_id, &routed);
			break;
		}
		[[fallthrough]];
	case input_event_type::mouse_move:
		if (routed.m_drag_end && m_drag.m_id && m_places.m_minus.empty()) {
			follow(routed.m_position.m_x);
			m_drag.m_closed = true; // still takes the repeats that came before the popup closed
		}
		break;
	case input_event_type::mouse_up:
		if (!m_drag.m_id)
			break;
		if (m_places.m_minus.empty()) {
			follow(routed.m_position.m_x);
			commit(m_drag);
			break;
		}
		if (m_drag.m_key != either_blade && routed.m_inside && sign_at(aimed(routed)) == m_drag.m_key) {
			m_drag.m_start = m_numbers.m_values[0];
			m_numbers.m_values[0] = m_numbers.rounded(stepped(m_drag.m_start, m_drag.m_key == sign_plus ? VK_RIGHT : VK_LEFT, m_range));
			commit(m_drag);
		}
		m_drag = {};
		break;
	case input_event_type::key_down:
		if (event.m_key == VK_ESCAPE) {
			cancel(m_drag);
			cancel(m_step);
		} else if (event.m_key == VK_SPACE) {
			if (!event.m_repeat)
				use(used() ? 0 : 1);
		} else if (event.m_key >= VK_PRIOR && event.m_key <= VK_DOWN) {
			if (event.m_repeat || accepts(event))
				key(event.m_key);
			else
				silence(event.m_key, routed);
		}
		break;
	case input_event_type::key_up:
		if (m_step.m_id && m_step.m_key == event.m_key) {
			m_step.m_key = older_key(routed);
			if (!m_step.m_key)
				commit(m_step);
		}
		break;
	default:
		break;
	}
}

void c_ui_number_drag::finish() {
	if (m_drag.m_id && m_state.m_press == m_item.m_id) {
		if (m_places.m_minus.empty())
			follow(m_state.m_pointer.m_x);
	} else if (m_drag.m_id && !waits(m_state, m_item.m_id)) {
		// its popup has closed and nobody will tell of the release. the press can be another one's by now, and so is m_next_drag
		if (m_places.m_minus.empty())
			commit(m_drag);
		m_drag = {};
	}
	if (m_drag.m_id) {
		m_drag.m_role = role();
		m_drag.m_whole = m_numbers.m_whole;
		m_state.m_next_drag = m_drag;
	}
	if (m_step.m_id && m_state.m_key_owners[m_step.m_key] == m_item.m_id)
		m_state.m_held_key = m_step.m_key; // so that Escape finds it, also one that began with a repeat
	else if (m_step.m_id && !waits(m_state, m_item.m_id))
		end_step(); // its popup has closed as well
	if (m_step.m_id) {
		m_step.m_role = role();
		m_step.m_whole = m_numbers.m_whole;
		m_state.m_next_step = m_step;
	}
}

s_ui_result fgui::number_row(s_ui_state& state, const c_ui_key& key, std::string_view label, s_ui_numbers& numbers, const s_ui_number_range& range) {
	if (!state.ready(key))
		return {};

	const auto& metrics = state.m_style.m_metrics;
	const s_ui_font font{ metrics.m_text };
	const bool usable = valid_range(range);
	const uint8_t count = numbers.m_count;

	// as wide as the widest value, so nothing moves while dragging
	float value_width = value_box_width(state, range, font);
	const float between = metrics.m_control_gap * 0.5f, boxes = static_cast<float>(count);
	const auto all_boxes = [&] { return value_width * boxes + between * (boxes - 1.f); };

	const auto row = state.place(state.row_height());
	if (state.asks_width())
		state.ask_width((label.empty() ? least_track : state.measure(label, font).m_x) + metrics.m_control_gap + all_boxes());
	const float width = static_cast<float>(row.width());
	// a wide one leaves the track its room, and the label its line
	const float room = (std::max)((width - between * (boxes - 1.f)) / boxes, 0.f);
	value_width = (std::min)({ value_width, (std::max)(width * most_value / boxes, metrics.m_value_min), room });
	const bool beside = width + ui_width_slack >= metrics.m_inline_min &&
		width * (1.f - ui_label_part) - metrics.m_control_gap - all_boxes() + ui_width_slack >= least_track;
	auto text = row;
	auto box = state.centred(row, metrics.m_control);
	box.m_left = box.m_right - all_boxes();
	auto cell = state.centred(row, metrics.m_control);
	auto hit = cell;
	if (label.empty()) {
		hit.m_right = cell.m_right = (std::max)(box.m_left - metrics.m_control_gap, cell.m_left);
	} else if (beside) {
		cell.m_left += width * ui_label_part;
		cell.m_right = (std::max)(box.m_left - metrics.m_control_gap, cell.m_left);
		text.m_right = cell.m_left - metrics.m_control_gap;
		hit = cell;
	} else {
		text.m_right = box.m_left - metrics.m_control_gap;
		auto label_row = row; // as high as the value box needs it
		hit = state.place_under(label_row, static_cast<float>(row.height()), metrics.m_control);
		cell = state.centred(hit, metrics.m_blade_height);
	}
	const auto low_box = s_rectf::from_edges(box.m_left, box.m_top, box.m_left + value_width, box.m_bottom);
	const auto high_box = s_rectf::from_edges(box.m_right - value_width, box.m_top, box.m_right, box.m_bottom);

	// the filled part lies inside of the rim and a gap, and ends in the middle of the blade
	s_ui_number_places places;
	auto& travel = places.m_track;
	travel = cell;
	travel.m_left += well_inset;
	travel.m_right = (std::max)(travel.m_right - well_inset, travel.m_left);

	const auto item = state.add_item(key, count > 1 ? ui_role::range_slider : ui_role::slider, cell, hit);
	if (count > 1 && item.m_id)
		state.m_records.back().m_keys |= keys_activate; // Space takes the other blade
	state.m_layout.m_named_bounds = s_rectf::from_edges(row.m_left, row.m_top, row.m_right, hit.m_bottom); // with label and value
	c_ui_number_typing typing(state, item, range, low_box, high_box, count);
	if (usable)
		typing.add_boxes();

	auto result = state.look_at(item);
	uint8_t used = 0, pointed = c_ui_number_typing::no_box;
	const double before[2]{ numbers.m_values[0], numbers.m_values[1] };
	c_ui_number_drag drag(state, item, range, places, numbers, result);
	if (usable) {
		typing.begin(result);
		if (state.m_has_owned)
			for (const auto& event : state.m_events)
				typing.take(event, numbers, drag, result);
		drag.finish();
		typing.finish(numbers, result);
		used = drag.used();
		pointed = typing.pointed(drag);
	} else {
		typing.abandon(drag, result);
		state.report(ui_problem::bad_range, item.m_id, key);
	}
	result.m_changed = numbers.differs(0, before[0]) || numbers.differs(1, before[1]);
	if (!state.visible(s_rectf::from_edges(row.m_left, row.m_top, row.m_right, cell.m_bottom)))
		return result;

	const auto ink = item.m_enabled ? ui_color::text_primary : ui_color::text_disabled;
	double shown[2]{ numbers.m_values[0], numbers.m_values[1] };
	float middle[2]{ travel.m_left, travel.m_left };
	for (int i = 0; i < count && usable; ++i) {
		shown[i] = numbers.rounded(on_grid(shown[i], range));
		middle[i] = place_of(share(shown[i], range), travel);
	}
	// each place fades by itself
	const auto look = [&](ui_piece piece, bool here) {
		auto place = item;
		place.m_id = item.m_id ? piece_id(item.m_id, piece) : 0;
		place.m_hovered = item.m_hovered && here;
		place.m_active = item.m_active && here;
		return state.transition(place);
	};
	const bool on_track = pointed == c_ui_number_typing::no_box;
	const float hover = look(ui_piece::blade, on_track).hover();
	const float press = item.m_active && on_track ? 1.f : 0.f;
	s_ui_paint part;
	part.m_part = ui_part::track;
	part.m_bounds = state.centred(cell, metrics.m_track);
	part.m_value = usable && count > 1 ? static_cast<float>(share(shown[0], range)) : 0.f;
	part.m_value_end = usable ? static_cast<float>(share(shown[count - 1], range)) : 0.f;
	part.m_hover = hover;
	part.m_press = press;
	part.m_enabled = item.m_enabled;
	state.paint(part);

	// the blade that a press or key would move is lit, and lies on top
	uint8_t lit = used;
	if (count > 1 && item.m_hovered && on_track && !item.m_active && middle[0] != middle[1])
		lit = std::abs(state.m_pointer.m_x - middle[1]) < std::abs(state.m_pointer.m_x - middle[0]);
	part.m_part = ui_part::blade;
	part.m_inner = part.m_bounds;
	part.m_value = part.m_value_end = 0.f;
	s_rectf ring = state.centred(cell, metrics.m_blade_height);
	for (int i = count; i-- > 0;) {
		const uint8_t blade = i ? lit ^ 1 : lit;
		part.m_bounds = state.centred(cell, metrics.m_blade_height);
		part.m_bounds.m_left = middle[blade] - metrics.m_blade_width * 0.5f;
		part.m_bounds.m_right = part.m_bounds.m_left + metrics.m_blade_width;
		part.m_hover = i ? 0.f : hover;
		part.m_press = i ? 0.f : press;
		state.paint(part);
		if (count > 1 && blade == used)
			ring = part.m_bounds;
	}

	// before the values: over a box that is cut its number is told, everywhere else and for the ring the label
	state.draw_text(item.m_id, text, label, font, ink, ui_align::start);
	for (uint8_t i = 0; i < count; ++i) {
		const auto fade = look(i ? ui_piece::value_high : ui_piece::value, pointed == i);
		s_ui_paint field;
		field.m_part = ui_part::field;
		field.m_bounds = i ? high_box : low_box;
		field.m_hover = fade.hover();
		field.m_press = fade.press();
		field.m_enabled = item.m_enabled;
		if (typing.box() == i) {
			typing.describe(field);
			ring = field.m_bounds;
		}
		state.paint(field);
		typing.draw(i, shown[i], ink);
	}

	state.paint_focus(item, ring);
	return result;
}

s_ui_result c_ui_context::slider_behavior(const s_ui_item& item, const s_rectf& track, float& value, const s_ui_range& range) {
	auto& state = *m_state;
	auto result = state.look_at(item);
	if (!state.ready("slider_behavior") || !item.m_id)
		return result;

	s_ui_number_places places;
	places.m_track = track;
	s_ui_numbers number{ { value } };
	c_ui_number_drag drag(state, item, range, places, number, result);
	if (valid_range(range)) {
		if (state.m_has_owned)
			for (const auto& event : state.m_events)
				drag.take(event);
		drag.finish();
	} else {
		drag.abandon();
		state.report(ui_problem::bad_range, item.m_id, "slider");
	}
	result.m_changed = number.differs(0, value);
	if (result.m_changed)
		value = static_cast<float>(number.m_values[0]);
	return result;
}

s_ui_result c_ui_context::slider(c_ui_key key, std::string_view label, float& value, const s_ui_range& range) {
	s_ui_numbers number{ { value } };
	const auto result = number_row(*m_state, key, label, number, range);
	if (result.m_changed)
		value = static_cast<float>(number.m_values[0]);
	return result;
}

s_ui_result c_ui_context::slider(c_ui_key key, std::string_view label, int& value, const s_ui_range& range) {
	s_ui_numbers number{ { static_cast<double>(value) }, 1, true };
	const auto result = number_row(*m_state, key, label, number, whole_range(range));
	if (result.m_changed)
		value = to_int(number.m_values[0]);
	return result;
}
