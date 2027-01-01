#include "pch.h"
#include "ui_state.h"

using namespace fgui;

s_ui_result c_ui_context::button_behavior(const s_ui_item& item) {
	auto result = m_state->look_at(item);
	result.m_activated = m_state->ready("button_behavior") && m_state->activations(item) != 0;
	return result;
}

s_ui_result c_ui_context::button(c_ui_key key, std::string_view label, const s_ui_button_desc& desc) {
	auto& state = *m_state;
	if (!state.ready(key))
		return {};

	const auto& metrics = state.m_style.m_metrics;
	const s_ui_font font{ metrics.m_text };
	const auto bounds = state.centred(state.place(state.row_height()), metrics.m_control);
	if (state.asks_width())
		state.ask_width(state.measure(label, font).m_x + 2.f * metrics.m_control_padding);
	const auto item = state.add_item(key, ui_role::button, bounds, bounds);
	const auto result = button_behavior(item);
	if (!item.m_visible)
		return result;

	s_ui_paint face;
	face.m_part = ui_part::button;
	face.m_bounds = bounds;
	face.m_hover = item.m_hover;
	face.m_press = item.m_press;
	face.m_enabled = item.m_enabled;
	face.m_selected = desc.m_primary;
	state.paint(face);

	auto text = bounds;
	text.m_left += metrics.m_control_padding;
	text.m_right -= metrics.m_control_padding;
	if (item.m_active && item.m_hovered) {
		text.m_top += 1.f;
		text.m_bottom += 1.f;
	}
	state.draw_text(item.m_id, text, label, font, item.m_enabled ? ui_color::text_primary : ui_color::text_disabled, ui_align::center);
	state.paint_focus(item, bounds);
	return result;
}

s_ui_result s_ui_state::check_at(const s_ui_item& item, const s_rectf& box, ui_check& value) {
	auto result = look_at(item);
	const auto count = activations(item);
	result.m_activated = count != 0;
	if (count) {
		const auto first = value == ui_check::on ? ui_check::off : ui_check::on;
		const auto second = first == ui_check::on ? ui_check::off : ui_check::on;
		const auto after = count % 2 ? first : second;
		result.m_changed = result.m_committed = after != value;
		value = after;
	}

	if (!item.m_visible)
		return result;

	s_ui_paint part;
	part.m_enabled = item.m_enabled;
	if (item.m_hovered && item.m_bounds.width() > box.width()) {
		part.m_part = ui_part::row_hover;
		part.m_bounds = item.m_bounds;
		part.m_hover = 1.f;
		paint(part);
	}

	part.m_part = ui_part::check;
	part.m_bounds = box;
	part.m_value = value == ui_check::off ? 0.f : value == ui_check::on ? 1.f : 0.5f;
	part.m_hover = item.m_hover;
	part.m_press = item.m_press;
	paint(part);
	paint_focus(item, box);
	return result;
}

static s_ui_result checkbox_row(s_ui_state& state, c_ui_key key, std::string_view label, ui_check& value, bool leading) {
	if (!state.ready(key))
		return {};

	const auto& metrics = state.m_style.m_metrics;
	const s_ui_font font{ metrics.m_text };
	const auto row = state.place(state.row_height());
	if (state.asks_width())
		state.ask_width(state.measure(label, font).m_x + metrics.m_control_gap + metrics.m_check);
	auto box = state.centred(row, metrics.m_check);
	if (leading)
		box.m_right = (std::min)(box.m_left + metrics.m_check, box.m_right);
	else
		box.m_left = (std::max)(box.m_right - metrics.m_check, box.m_left);

	// the whole row reacts, the ring marks the box
	const auto item = state.add_item(key, ui_role::checkbox, row, row);
	const auto result = state.check_at(item, box, value);
	if (!item.m_visible)
		return result;

	auto text = row;
	if (leading)
		text.m_left = box.m_right + metrics.m_control_gap;
	else
		text.m_right = box.m_left - metrics.m_control_gap;
	state.draw_text(item.m_id, text, label, font, item.m_enabled ? ui_color::text_primary : ui_color::text_disabled, ui_align::start);
	return result;
}

static s_ui_result checkbox_row(s_ui_state& state, c_ui_key key, std::string_view label, bool& value, bool leading) {
	auto check = value ? ui_check::on : ui_check::off;
	const auto result = checkbox_row(state, key, label, check, leading);
	if (result.m_changed)
		value = check == ui_check::on;
	return result;
}

s_ui_result c_ui_context::checkbox(c_ui_key key, std::string_view label, ui_check& value) {
	return checkbox_row(*m_state, key, label, value, false);
}

s_ui_result c_ui_context::checkbox(c_ui_key key, std::string_view label, bool& value) {
	return checkbox_row(*m_state, key, label, value, false);
}

s_ui_result c_ui_context::leading_checkbox(c_ui_key key, std::string_view label, bool& value) {
	return checkbox_row(*m_state, key, label, value, true);
}
