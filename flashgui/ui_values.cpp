#include "pch.h"
#include "ui_values.h"
#include <charconv>
#include <cmath>

using namespace fgui;

namespace {
	constexpr int most_decimals = 6;
	constexpr size_t number_limit = 64; // bytes that can be typed

	int decimals_of(const s_ui_number_range& range) {
		if (range.m_decimals >= 0)
			return (std::min)(range.m_decimals, most_decimals);
		if (range.m_step <= 0.f)
			return 2;
		double scaled = range.m_step;
		for (int digits = 0; digits < most_decimals; ++digits, scaled *= 10.)
			if (std::abs(scaled - std::round(scaled)) < 1e-4 * (std::max)(scaled, 1.))
				return digits;
		return most_decimals;
	}
}

bool fgui::valid_range(const s_ui_number_range& range) noexcept {
	if (range.m_exact)
		return range.m_min < range.m_max && range.m_step > 0.;
	return std::isfinite(range.m_min) && std::isfinite(range.m_max) && range.m_min < range.m_max && range.m_step >= 0.f && std::isfinite(range.m_step);
}

// nothing beyond the last point below the maximum
double fgui::on_grid(double value, const s_ui_number_range& range) noexcept {
	const double low = range.m_min, high = range.m_max, step = range.m_step;
	if (!(value > low)) // nan too
		return low;
	if (step <= 0.)
		return (std::min)(value, high);
	const double last = std::floor((high - low) / step + (range.m_exact ? 0. : 1e-4));
	return (std::min)(low + (std::min)(std::round((value - low) / step), last) * step, high);
}

s_ui_range fgui::whole_range(const s_ui_range& range) noexcept {
	auto whole = range;
	constexpr float least = -2147483648.f, most = 2147483520.f; // the floats next to the limits of int
	whole.m_min = std::ceil((std::max)(range.m_min, least));
	whole.m_max = std::floor((std::min)(range.m_max, most));
	whole.m_step = range.m_step > 1.f ? std::round(range.m_step) : 1.f;
	whole.m_decimals = 0;
	return whole;
}

int fgui::to_int(double value) noexcept {
	return static_cast<int>(std::lround(value));
}

c_ui_number_text::c_ui_number_text(double value, const s_ui_number_range& range, bool with_unit) noexcept {
	const auto result = std::to_chars(m_text, m_text + digits, value, std::chars_format::fixed, decimals_of(range));
	char* end = result.ec == std::errc{} ? result.ptr : m_text;
	// no minus before a zero, also one that is only shown as such
	if (*m_text == '-' && std::none_of(m_text, end, [](char c) { return (c >= '1' && c <= '9') || c == 'i' || c == 'n'; }))
		end = std::copy(m_text + 1, end, m_text);
	const std::string_view unit = with_unit && range.m_unit ? range.m_unit : "";
	end += unit.copy(end, std::size(m_text) - static_cast<size_t>(end - m_text));
	m_size = static_cast<size_t>(end - m_text);
}

float fgui::value_box_width(s_ui_state& state, const s_ui_number_range& range, const s_ui_font& font) {
	const auto& metrics = state.m_style.m_metrics;
	float width = metrics.m_value_min;
	if (valid_range(range))
		for (const double limit : { range.m_min, range.m_max })
			width = (std::max)(width, state.measure(c_ui_number_text(limit, range).view(), font).m_x + 2.f * metrics.m_control_padding);
	return width;
}

double s_ui_numbers::limited(uint8_t index, double value) const noexcept {
	if (m_count < 2)
		return value;
	return index ? (std::max)(value, m_values[0]) : (std::min)(value, m_values[1]);
}

// one edit per call ------------------------------------------------------------------------------------------------

void fgui::hold_back(s_ui_state& state, s_ui_event& event, bool ends_now) {
	if (event.m_input.m_type == input_event_type::wheel)
		return; // event_owned has no index for replayed wheel input
	const bool owned = event.m_owner != ui_nobody && event.m_owner != ui_used;
	const bool cancels = event.m_input.m_type == input_event_type::cancel;
	auto& delayed = state.m_delayed;
	if (cancels) {
		// for everybody, now and after what waits. what comes behind it waits as well, so it ends nothing that began later
		if (std::any_of(delayed.begin(), delayed.end(), [&](const s_ui_event& other) { return other.m_input.m_order == event.m_input.m_order; }))
			return;
	} else if (!owned && !event.m_opened && (!event.m_ended || ends_now)) {
		return;
	}

	if (owned && event.m_from.empty())
		for (const auto& record : state.m_last)
			if (record.m_id == event.m_owner) {
				event.m_from = record.m_bounds;
				event.m_aim = event.m_position;
				break;
			}
	auto& without = ends_now ? delayed.emplace_back(event) : (delayed.push_back(event), event);
	without.m_ended = 0;
	without.m_ending = ui_ending::none;
	event.m_opened = 0;
	if (owned)
		event.m_owner = ui_used;
	if (!cancels && !event.m_ended)
		event.m_input.m_type = input_event_type::none; // a recording takes also what is not its own
	state.redraw_after(0.f);
}

void fgui::postpone(s_ui_state& state, uint64_t id, const s_ui_event* first, bool menus) {
	auto& events = state.m_events;
	bool more = false;
	for (size_t i = static_cast<size_t>(first - events.data()); i < events.size(); ++i) {
		auto& event = events[i];
		const auto& input = event.m_input;
		const bool told = event.m_owner == id && !menus && (input.m_button || (input.m_type == input_event_type::key_down && input.m_key == VK_APPS));
		const bool own = event.m_owner == id || event.m_opened == id;
		if (told || (!more && !own && event.m_ended != id))
			continue;
		const bool first_one = !more;
		more = true;
		if (!own && state.called(event.m_opened ? event.m_opened : event.m_owner))
			continue; // that one has taken it already
		hold_back(state, event, first_one && own); // Tab can be the end of one edit and the start of another
	}
}

bool fgui::waits(const s_ui_state& state, uint64_t id) noexcept {
	return id && (state.m_edit.m_closed == id || std::any_of(state.m_delayed.begin(), state.m_delayed.end(), [id](const s_ui_event& event) {
		return event.m_owner == id || event.m_opened == id || event.m_ended == id;
	}));
}

// typing ----------------------------------------------------------------------------------------------------------

void fgui::allow_typing(s_ui_state& state, const s_ui_item& item) {
	if (item.m_id)
		state.m_records.back().m_keys |= keys_text;
}

c_ui_number_typing::c_ui_number_typing(s_ui_state& state, const s_ui_item& item, const s_ui_number_range& range, const s_rectf& low, const s_rectf& high, uint8_t count)
	: m_state(state), m_item(item), m_range(range), m_boxes{ low, high }, m_count(count),
	m_editor(state, item, low, { state.m_style.m_metrics.m_text }, { number_limit, count }) {
	if (box() < m_count)
		m_editor.look_at(view(box()));
}

void c_ui_number_typing::add_boxes() {
	if (!m_item.m_id)
		return;
	allow_typing(m_state, m_item);
	auto place = m_state.m_records.back();
	m_state.m_records.back().m_flags |= record_drag;
	place.m_flags &= ~record_tab_stop;
	for (uint8_t i = 0; i < m_count; ++i) {
		place.m_bounds = place.m_hit = m_boxes[i];
		m_state.add_record(place);
	}
}

s_rectf c_ui_number_typing::view(uint8_t box) const noexcept {
	auto inside = m_boxes[box];
	const float padding = m_state.m_style.m_metrics.m_control_padding * 0.5f;
	inside.m_left += padding;
	inside.m_right = (std::max)(inside.m_right - padding, inside.m_left);
	return inside;
}

uint8_t c_ui_number_typing::box_at(s_pointf position) const noexcept {
	for (uint8_t i = 0; i < m_count; ++i)
		if (m_boxes[i].contains(position))
			return i;
	return no_box;
}

uint8_t c_ui_number_typing::pointed(const c_ui_number_drag& drag) const noexcept {
	return !m_item.m_active ? box_at(m_state.m_pointer) : drag.active() ? no_box : box();
}

void c_ui_number_typing::open(uint8_t box, double value, const s_ui_event& event) {
	m_editor.open(c_ui_number_text(on_grid(value, m_range), m_range, false).view(), &event);
	m_editor.edit()->m_box = box;
	m_editor.look_at(view(box));

	// Tab has shown the track, in a narrow row the box lies above that. not after a press, what is below the pointer stays there
	if (event.m_input.m_type == input_event_type::mouse_down)
		return;
	const auto& records = m_state.m_records;
	const auto own = std::find_if(records.begin(), records.end(), [this](const s_ui_record& r) { return r.m_id == m_item.m_id; });
	if (own != records.end()) {
		auto place = *own;
		place.m_bounds = m_boxes[box];
		m_state.reveal(records, place);
	}
}

void c_ui_number_typing::end(ui_ending ending, s_ui_numbers& numbers, s_ui_result& result) {
	const auto& edit = *m_editor.edit();
	double& value = numbers.m_values[edit.m_box];
	double typed = 0.;
	if (ending == ui_ending::cancel || (edit.m_changed && !parse_number(edit.m_line.m_text, typed))) {
		result.m_cancelled = true;
	} else if (edit.m_changed) {
		typed = numbers.limited(edit.m_box, numbers.rounded(on_grid(typed, m_range)));
		result.m_committed |= typed != value;
		value = typed;
	}
	m_editor.close();
}

void c_ui_number_typing::begin(s_ui_result& result) {
	if (!m_editor.broken())
		return;
	result.m_cancelled = true;
	m_editor.close();
}

void c_ui_number_typing::take(const s_ui_event& event, s_ui_numbers& numbers, c_ui_number_drag& drag, s_ui_result& result) {
	const uint64_t id = m_item.m_id;
	if (!id || !m_item.m_enabled)
		return;
	const auto& input = event.m_input;
	const bool mine = event.m_owner == id;
	const bool pressed = mine && input.m_type == input_event_type::mouse_down && !input.m_button;
	const bool enter = (event.m_ended == id || event.m_opened == id) && input.m_type == input_event_type::key_down && input.m_key == VK_RETURN;
	const uint8_t place = pressed ? box_at(drag.aimed(event)) : no_box;

	const bool typing = m_editor.edit() != nullptr;
	if (typing) {
		// for a press on another place of the control the router ends nothing
		if (event.m_ended == id)
			end(event.m_ending, numbers, result);
		else if (enter || (pressed && place != box()))
			end(ui_ending::commit, numbers, result);
	} else if (event.m_ended == id && event.m_ending == ui_ending::cancel) {
		drag.escape(event);
	}

	if (!m_editor.edit() && !(enter && typing)) {
		uint8_t opens = place;
		if (!drag.active()) {
			const char first = mine && input.m_type == input_event_type::text ? number_char(input.m_codepoint) : 0;
			if (enter || (first && first != '+'))
				opens = drag.used();
		}
		if (opens != no_box) {
			drag.let_go(); // a key can be down
			if (reported(result)) {
				postpone(m_state, id, &event);
				return;
			}
			drag.use(opens);
			open(opens, numbers.m_values[opens], event);
		}
	}

	m_editor.typed(event);
	// what was down before goes on until it is released
	if (!m_editor.edit() || (input.m_type != input_event_type::key_down && input.m_type != input_event_type::mouse_down))
		drag.take(event);
}

void c_ui_number_typing::finish(s_ui_numbers& numbers, s_ui_result& result) {
	auto& owner = m_state.m_exclusive;
	const uint64_t id = m_item.m_id;
	const bool goes_on = waits(m_state, id); // in the next frame, the keyboard stays as the router left it
	if (m_editor.edit() && !goes_on) {
		if (m_state.m_focus == id)
			owner = { id }; // Enter right after Tab ended what Tab had opened
		else
			end(ui_ending::commit, numbers, result);
	} else if (id && owner.m_id == id && !goes_on) {
		owner = {};
	}
	m_editor.finish();
	const bool in_box = m_item.m_active ? m_editor.edit() && m_editor.edit()->m_selecting != ui_selecting::none : m_item.m_hovered && box_at(m_state.m_pointer) != no_box;
	if (in_box)
		m_state.m_output.m_cursor = ui_cursor::text;
}

void c_ui_number_typing::abandon(c_ui_number_drag& drag, s_ui_result& result) {
	if (m_editor.edit()) {
		result.m_cancelled = true;
		m_editor.close();
	}
	drag.abandon();
}

void c_ui_number_typing::describe(s_ui_paint& face) const noexcept {
	// a sign alone is only a beginning
	double typed = 0.;
	const std::string_view text = m_editor.edit()->m_line.m_text;
	face.m_editing = true;
	face.m_error = text.find_first_of("0123456789") != text.npos && !parse_number(text, typed);
}

void c_ui_number_typing::draw(uint8_t index, double value, ui_color ink) {
	// without the id: the tooltip of a value that is cut is only for its own place, the control has its label
	if (box() == index)
		m_editor.draw();
	else
		m_state.draw_text(0, view(index), c_ui_number_text(value, m_range).view(), { m_state.m_style.m_metrics.m_text }, ink, ui_align::center);
}

// range slider ----------------------------------------------------------------------------------------------------

s_ui_result c_ui_context::range_slider(c_ui_key key, std::string_view label, float& low, float& high, const s_ui_range& range) {
	s_ui_numbers numbers{ { low, high }, 2 };
	const auto result = number_row(*m_state, key, label, numbers, range);
	if (result.m_changed) {
		low = static_cast<float>(numbers.m_values[0]);
		high = static_cast<float>(numbers.m_values[1]);
	}
	return result;
}

s_ui_result c_ui_context::range_slider(c_ui_key key, std::string_view label, int& low, int& high, const s_ui_int_range& range) {
	s_ui_numbers numbers{ { static_cast<double>(low), static_cast<double>(high) }, 2, true };
	const auto result = number_row(*m_state, key, label, numbers, range);
	if (result.m_changed) {
		low = to_int(numbers.m_values[0]);
		high = to_int(numbers.m_values[1]);
	}
	return result;
}

// stepper ---------------------------------------------------------------------------------------------------------

static s_ui_result stepper_row(s_ui_state& state, const c_ui_key& key, std::string_view label, s_ui_numbers& numbers, const s_ui_number_range& range) {
	if (!state.ready(key))
		return {};

	const auto& metrics = state.m_style.m_metrics;
	const s_ui_font font{ metrics.m_text };
	const bool usable = valid_range(range);
	const auto places = place_labelled(state, label, value_box_width(state, range, font) + 2.f * metrics.m_control);
	const auto& box = places.m_control;
	const float sign = (std::min)(metrics.m_control, static_cast<float>(box.width()) / 3.f);
	auto middle = box;
	middle.m_left += sign;
	middle.m_right -= sign;

	// a press on a sign gives the control the focus, so the signs are places of it and no items of their own
	const auto item = state.add_item(key, ui_role::stepper, box, box);
	state.m_layout.m_named_bounds = places.m_whole;
	auto result = state.look_at(item);
	c_ui_number_typing typing(state, item, range, middle, {}, 1);
	s_ui_number_places signs;
	signs.m_minus = s_rectf::from_edges(box.m_left, box.m_top, middle.m_left, box.m_bottom);
	signs.m_plus = s_rectf::from_edges(middle.m_right, box.m_top, box.m_right, box.m_bottom);
	const double before = numbers.m_values[0];
	c_ui_number_drag drag(state, item, range, signs, numbers, result);
	if (usable) {
		typing.add_boxes();
		typing.begin(result);
		if (state.m_has_owned)
			for (const auto& event : state.m_events)
				typing.take(event, numbers, drag, result);
		drag.finish();
		typing.finish(numbers, result);
	} else {
		typing.abandon(drag, result);
		state.report(ui_problem::bad_range, item.m_id, key);
	}
	result.m_changed = numbers.differs(0, before);
	if (!state.visible(places.m_whole))
		return result;

	const auto ink = item.m_enabled ? ui_color::text_primary : ui_color::text_disabled;
	const double shown = usable ? numbers.rounded(on_grid(numbers.m_values[0], range)) : numbers.m_values[0];
	s_ui_paint face;
	face.m_part = ui_part::field;
	face.m_bounds = box;
	face.m_inner = middle;
	face.m_value = shown <= range.m_min ? 1.f : 0.f;
	face.m_value_end = shown >= on_grid(range.m_max, range) ? 1.f : 0.f;
	face.m_hover = item.m_hover;
	face.m_press = item.m_press;
	face.m_enabled = item.m_enabled;
	if (typing.box() == 0)
		typing.describe(face);
	state.paint(face);
	state.draw_text(item.m_id, places.m_label, label, font, ink, ui_align::start);
	typing.draw(0, shown, ink);
	state.paint_focus(item, box);
	return result;
}

s_ui_result c_ui_context::stepper(c_ui_key key, std::string_view label, float& value, const s_ui_range& range) {
	s_ui_numbers number{ { value } };
	const auto result = stepper_row(*m_state, key, label, number, range);
	if (result.m_changed)
		value = static_cast<float>(number.m_values[0]);
	return result;
}

s_ui_result c_ui_context::stepper(c_ui_key key, std::string_view label, int& value, const s_ui_range& range) {
	s_ui_numbers number{ { static_cast<double>(value) }, 1, true };
	const auto result = stepper_row(*m_state, key, label, number, whole_range(range));
	if (result.m_changed)
		value = to_int(number.m_values[0]);
	return result;
}
