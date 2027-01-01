#include "pch.h"
#include "ui_state.h"
#include <cfloat>
#include <charconv>
#include <cmath>
#include <cstring>
#include <exception>
#include <new>

using namespace fgui;

namespace {
	constexpr size_t record_reserve = 256;
	constexpr size_t text_slots = 4096; // half of them are used
	constexpr float widest_bar = 32.f;

	// half a pixel at the largest scale up to the largest window side
	float checked_pitch(float pitch, float otherwise) noexcept {
		return std::isfinite(pitch) && pitch >= 1.f / 16.f && pitch <= 65536.f ? pitch : otherwise;
	}

	// what is no number is as if nobody had set it
	void check_metrics(s_ui_metrics& metrics) {
		const s_ui_metrics usual;
		const auto check = [](float& value, float otherwise, float most) { value = std::isfinite(value) ? std::clamp(value, 0.f, most) : otherwise; };
		metrics.m_item = checked_pitch(metrics.m_item, usual.m_item);
		metrics.m_nav_item = checked_pitch(metrics.m_nav_item, usual.m_nav_item);
		metrics.m_popup_items = std::isfinite(metrics.m_popup_items) ? std::clamp(metrics.m_popup_items, 1.f, float(1 << 24)) : usual.m_popup_items;
		check(metrics.m_scrollbar, usual.m_scrollbar, widest_bar);
		check(metrics.m_notice_bottom, usual.m_notice_bottom, FLT_MAX);
	}

	void resolve_style(s_ui_style& style) {
		complete_theme(style.m_theme);
		check_metrics(style.m_metrics);
	}

	s_rectf overlap(const s_rectf& a, const s_rectf& b) {
		const auto r = s_rectf::from_edges((std::max)(a.m_left, b.m_left), (std::max)(a.m_top, b.m_top), (std::min)(a.m_right, b.m_right), (std::min)(a.m_bottom, b.m_bottom));
		return r.empty() ? s_rectf{} : r;
	}

	// how much of a text has room, without half a code point at the end
	size_t whole_part(std::string_view text, size_t room) {
		if (text.size() <= room)
			return text.size();
		while (room && (static_cast<uint8_t>(text[room]) & 0xc0) == 0x80)
			--room;
		return room;
	}

	size_t table_size(uint32_t max_entries) {
		size_t size = 1;
		while (size < size_t(max_entries) * 2)
			size *= 2;
		return size;
	}

	// free or the id's own. ids are hashes already
	s_ui_entry& slot_of(std::vector<s_ui_entry>& table, uint64_t id) noexcept {
		const size_t mask = table.size() - 1;
		size_t i = static_cast<size_t>(id ^ (id >> 32)) & mask;
		while (table[i].m_id && table[i].m_id != id)
			i = (i + 1) & mask;
		return table[i];
	}

#ifdef _DEBUG
	const char* describe(ui_problem problem) {
		switch (problem) {
		case ui_problem::duplicate_id: return "this key was used before in the same scope and frame";
		case ui_problem::row_too_wide: return "the cells of this row need more width than there is";
		case ui_problem::entries_full: return "too many controls, windows, popups or open scopes";
		case ui_problem::frame_misuse: return "called twice in a renderer frame, with another input, outside of a frame or window, or left open";
		case ui_problem::popup_not_drawn: return "opened, but popup() was not called with this key in the same scope";
		case ui_problem::bad_table: return "check the table dimensions, callbacks and unique nonzero row keys";
		case ui_problem::bad_range: return "the minimum has to be below the maximum, and the step must not be negative";
		default: return "";
		}
	}
#endif
}

// scope -----------------------------------------------------------------------------------------------------------

c_ui_scope::c_ui_scope(c_ui_scope&& other) noexcept
	: m_state(std::exchange(other.m_state, nullptr)), m_depth(other.m_depth), m_serial(other.m_serial) {}

void c_ui_scope::close() noexcept {
	if (s_ui_state* const state = std::exchange(m_state, nullptr))
		if (state->m_depth > m_depth && state->m_scopes[m_depth].m_serial == m_serial)
			state->close_to(m_depth);
}

// state -----------------------------------------------------------------------------------------------------------

s_ui_state::s_ui_state(c_ui_context& ui, const s_ui_config& config)
	: m_ui(ui), m_config(config), m_max_entries(std::clamp(config.m_max_entries, 16u, 1048576u)) {
	m_entries.resize(table_size(m_max_entries));
	m_texts.resize(text_slots);
	m_records.reserve(record_reserve);
	m_last.reserve(record_reserve);
	m_events.reserve(input_event_capacity);
}

void s_ui_state::begin_frame(c_renderer& renderer, float elapsed_seconds) {
	auto& input = renderer.input();
	const bool unfinished = m_in_frame, other_input = m_input_seen && m_input_seen != &input;
	const bool twice = m_input_seen == &input && m_input_frame == input.get_frame();

	// from empty stacks, whatever the last frame left behind. its renderer may be gone
	m_in_frame = false;
	m_renderer = nullptr;
	close_to(0);
	if (unfinished) {
		// nobody saw that frame. its windows were there before, and what was changed in it goes on until interrupt
		for (uint32_t i = 0; i < m_window_count; ++i)
			if (m_windows[i].m_frame == m_frame)
				m_windows[i].m_frame = m_last_frame;
		if (m_next_drag.m_id)
			m_drag = m_next_drag;
		if (m_next_step.m_id)
			m_step = m_next_step;
		m_next_drag = m_next_step = {};
		m_grab = m_next_grab = {};
		for (auto& table : m_last_tables)
			table.m_wheel = 0.;
	}

	m_renderer = &renderer;
	m_input = &input;
	m_in_frame = true;
	m_exceptions = std::uncaught_exceptions();
	++m_frame;
	m_texts_swept = false;
	m_records.clear();
	m_tables.clear();
	m_table_hits.clear();
	m_layout = {};
	m_scope_id = 0;
	m_thrown = nullptr;
	m_tip.m_id = 0;
	m_tip.m_pointed = false;
	m_tip.m_size = 0;
	m_stats = {};
	m_output = {};

	m_rescaled = false;
	if (m_has_new_style) {
		// an accent picker sets a style in every frame, that must neither measure again nor disturb its own drag
		const bool other_family = std::wstring_view(m_base_family) != m_family;
		m_rescaled = other_family || std::memcmp(&m_style.m_metrics, &m_base_style.m_metrics, sizeof(s_ui_metrics)) != 0;
		m_style = m_base_style;
		std::copy(std::begin(m_base_family), std::end(m_base_family), m_family);
		m_style.m_family = m_family;
		m_has_new_style = false;
		if (other_family) {
			std::fill(m_texts.begin(), m_texts.end(), s_ui_text_entry{}); // it is not part of their key
			m_text_count = 0;
		}
	}

	m_elapsed = elapsed_seconds > 0.f && std::isfinite(elapsed_seconds) ? elapsed_seconds : 0.f;
	m_target = renderer.target_size();

	// the user saw the last frame in its own scale
	const float ratio = m_scale / renderer.dpi_scale();
	m_scale = renderer.dpi_scale();
	m_rescaled |= ratio != 1.f;
	// from the pixels, so that a pointer at rest is at the same place to the last bit
	m_last_pointer = renderer.client_to_logical({ static_cast<float>(m_pointer_client.x), static_cast<float>(m_pointer_client.y) });
	if (ratio != 1.f)
		for (auto& record : m_last)
			for (auto* rect : { &record.m_bounds, &record.m_hit })
				*rect = s_rectf::from_edges(rect->m_left * ratio, rect->m_top * ratio, rect->m_right * ratio, rect->m_bottom * ratio);

	m_interrupted = unfinished;
	if (unfinished)
		interrupt();

	if (twice) {
		// event_used still tells what became of them, but nothing happens a second time
		for (auto& event : m_events) {
			event.m_owner = event.m_owner == ui_nobody ? ui_nobody : ui_used;
			event.m_ended = event.m_opened = 0;
			event.m_input.m_type = input_event_type::none;
		}
		m_has_owned = false;
		report(ui_problem::frame_misuse, 0, "begin_frame");
	} else {
		// a program that sends more than a call can report, frame after frame. like more input than there is room for
		if (m_delayed.size() > input_event_capacity) {
			interrupt();
			m_interrupted = true;
		}
		if (other_input)
			report(ui_problem::frame_misuse, 0, "another input");
		if (m_input_seen != &input || input.events().m_first_order != m_next_order) {
			// other frames went by, nobody knows what the buttons and keys did in them or what was on the screen
			interrupt();
			m_interrupted = true;
			m_last.clear();
			m_last_tables.clear();
			m_last_table_hits.clear();
		}
		route();
	}
	order_windows();
	m_input_seen = &input;
	m_input_frame = input.get_frame();
}

void s_ui_state::end_frame() {
	if (!m_in_frame) {
		report(ui_problem::frame_misuse, 0, "end_frame");
		return;
	}
	if (m_depth) {
		report(ui_problem::frame_misuse, 0, "open scope");
		close_to(0);
	}

	settle_owners();
	draw_notices();

	for (auto& track : m_tracks) {
		if (track.m_id && track.m_frame != m_frame)
			track = {};
		m_stats.m_transitions += track.m_id != 0;
	}
	m_stats.m_entries = m_entry_count;
	m_stats.m_texts = m_text_count;

	m_last.swap(m_records);
	m_last_tables.swap(m_tables);
	m_last_table_hits.swap(m_table_hits);
	m_last_frame = m_frame;
	m_in_frame = false;
	auto& renderer = *std::exchange(m_renderer, nullptr);
	m_input = nullptr;

	throw_late();
	renderer.merge_layers();
}

void s_ui_state::report(ui_problem problem, uint64_t id, const c_ui_key& key, float needed, float available) {
	if (m_stats.m_problem_count < ui_problem_limit) {
		auto& entry = m_problems[m_stats.m_problem_count];
		entry = {};
		entry.m_problem = problem;
		entry.m_id = id;
		entry.m_needed = needed;
		entry.m_available = available;
		constexpr size_t room = std::size(entry.m_key) - 1;
		if (key.is_number())
			std::to_chars(entry.m_key, entry.m_key + room, key.number());
		else
			key.name().copy(entry.m_key, room);
	}
	++m_stats.m_problem_count;

#ifdef _DEBUG
	const uint64_t name = c_ui_key(problem).hash(id ? id : key.hash(0));
	const auto end = m_reported + m_reported_count;
	if (m_reported_count == std::size(m_reported) || std::find(m_reported, end, name) != end)
		return;
	m_reported[m_reported_count++] = name;

	char text[40]{};
	if (key.is_number())
		std::to_chars(text, text + std::size(text) - 1, key.number());
	else
		key.name().copy(text, std::size(text) - 1);
	OutputDebugStringA("[flashgui] ui, ");
	OutputDebugStringA(text);
	OutputDebugStringA(": ");
	OutputDebugStringA(describe(problem));
	OutputDebugStringA("\n");
#endif
}

void s_ui_state::throw_late() {
	if (m_thrown)
		std::rethrow_exception(std::exchange(m_thrown, nullptr));
}

bool s_ui_state::ready(const c_ui_key& key) {
	throw_late();
	if (m_in_frame && m_layout.m_order)
		return true;

	report(ui_problem::frame_misuse, 0, key);
	return false;
}

// entries ---------------------------------------------------------------------------------------------------------

static bool make_room(s_ui_state& state) {
	const uint32_t frame = state.m_frame, limit = state.m_max_entries;
	const auto age = [frame](const s_ui_entry& entry) { return frame - entry.m_frame; };
	const auto stays = [&](const s_ui_entry& entry) {
		return entry.m_kind == ui_entry::item ? age(entry) < 1 : entry.m_kind == ui_entry::row ? age(entry) < 2 : true;
	};

	std::vector<s_ui_entry> kept;
	kept.reserve(state.m_entry_count);
	for (const auto& entry : state.m_entries)
		if (entry.m_id && stays(entry))
			kept.push_back(entry);

	// a quarter free, or the next control would do all this again
	const size_t wanted = limit - limit / 4;
	if (kept.size() > wanted) {
		const auto idle = std::partition(kept.begin(), kept.end(), [&](const s_ui_entry& entry) { return age(entry) < 2; });
		std::sort(idle, kept.end(), [&](const s_ui_entry& a, const s_ui_entry& b) { return age(a) < age(b); });
		kept.resize((std::max)(wanted, static_cast<size_t>(idle - kept.begin())));
	}
	if (kept.size() >= limit)
		return false;

	std::fill(state.m_entries.begin(), state.m_entries.end(), s_ui_entry{});
	for (const auto& entry : kept)
		slot_of(state.m_entries, entry.m_id) = entry;
	state.m_entry_count = static_cast<uint32_t>(kept.size());
	return true;
}

s_ui_entry* s_ui_state::find(uint64_t id) noexcept {
	auto& entry = slot_of(m_entries, id);
	return id && entry.m_id ? &entry : nullptr;
}

bool s_ui_state::called(uint64_t id) noexcept {
	const auto* const entry = find(id);
	return entry && entry->m_frame == m_frame;
}

s_ui_entry* s_ui_state::touch(uint64_t id, ui_entry kind, const c_ui_key& key) {
	s_ui_entry* entry = &slot_of(m_entries, id);
	if (entry->m_id && entry->m_frame == m_frame) {
		report(ui_problem::duplicate_id, id, key);
		return nullptr;
	}

	if (!entry->m_id) {
		if (m_entry_count >= m_max_entries) {
			if (m_full_frame == m_frame || !make_room(*this)) {
				m_full_frame = m_frame;
				report(ui_problem::entries_full, id, key);
				return nullptr;
			}
			entry = &slot_of(m_entries, id);
		}
		++m_entry_count;
	}

	if (entry->m_id != id || entry->m_kind != kind) {
		// a queued row click or a held press belongs to the table, never to its replacement
		if (entry->m_kind == ui_entry::table)
			discard_input(id);
		*entry = {};
		entry->m_id = id;
		entry->m_kind = kind;
	}
	entry->m_frame = m_frame;
	return entry;
}

// scopes ----------------------------------------------------------------------------------------------------------

s_ui_open_scope* s_ui_state::open(ui_scope kind) {
	if (m_depth == ui_scope_limit)
		return nullptr;

	if (kind == ui_scope::style)
		m_saved_styles.push_back(m_style); // can throw, before opening the scope
	auto& scope = m_scopes[m_depth++];
	scope = {};
	scope.m_kind = kind;
	scope.m_serial = ++m_serial;
	scope.m_outer_id = m_scope_id;
	scope.m_outer = m_layout;
	return &scope;
}

c_ui_scope s_ui_state::refuse(ui_problem problem, const c_ui_key& key) {
	report(problem, 0, key);
	return {};
}

void s_ui_state::close_to(uint32_t depth) noexcept {
	while (m_depth > depth)
		close_top();
}

void s_ui_state::close_top() noexcept {
	const s_ui_open_scope scope = m_scopes[--m_depth];
	m_scope_id = scope.m_outer_id;

	switch (scope.m_kind) {
	case ui_scope::disabled:
		--m_disabled;
		m_reason = scope.m_reason;
		m_reason_size = scope.m_reason_size;
		break;
	case ui_scope::color:
		m_style.m_theme[scope.m_role] = scope.m_color;
		break;
	case ui_scope::metric:
		m_style.m_metrics.*scope.m_metric = scope.m_metric_value;
		break;
	case ui_scope::style:
		m_style = m_saved_styles.back();
		m_saved_styles.pop_back();
		break;
	default:
		break;
	}
	if (scope.m_kind < ui_scope::group)
		return;

	// half of the content says nothing about its height
	const bool complete = m_in_frame && std::uncaught_exceptions() <= m_exceptions;
	const s_ui_layout inner = m_layout;
	m_layout = scope.m_outer;
	if (!scope.m_has_layer) {
		m_layout.m_named = inner.m_named;
		m_layout.m_named_bounds = inner.m_named_bounds;
	}

	if (scope.m_kind == ui_scope::group)
		end_group(scope, inner, complete);
	else if (scope.m_kind != ui_scope::scroll)
		end_cells(scope, inner, complete);
	else if (complete)
		end_scroll(scope.m_id, inner);

	if (!m_renderer)
		return;
	if (scope.m_has_clip)
		m_renderer->pop_clip_rect();
	if (scope.m_has_layer) {
		try {
			m_renderer->end_layer();
		} catch (...) {
			m_thrown = std::current_exception();
		}
	}
}

// items -----------------------------------------------------------------------------------------------------------

void s_ui_state::add_record(const s_ui_record& record) {
	auto& added = m_records.emplace_back(record);
	added.m_parent = m_layout.m_parent;
	added.m_surface = m_layout.m_surface;
	added.m_order = m_layout.m_order;
	added.m_hit = overlap(record.m_hit, m_layout.m_clip);
}

bool s_ui_state::visible(const s_rectf& bounds) const noexcept {
	return !overlap(bounds, m_layout.m_clip).empty();
}

// what a choice uses to turn a position in its bounds into an index
std::optional<s_pointf> s_ui_state::choice_metrics(ui_role role) const noexcept {
	const auto& metrics = m_style.m_metrics;
	switch (role) {
	case ui_role::list: return s_pointf{ 0.f, metrics.m_item };
	case ui_role::nav_list: return s_pointf{ 0.f, metrics.m_nav_item };
	case ui_role::radio_group: {
		const s_ui_metrics usual;
		return s_pointf{ 0.f, checked_pitch(row_height() + metrics.m_row_gap, usual.m_row + usual.m_row_gap) };
	}
	case ui_role::tab_list: return s_pointf{ metrics.m_control_padding, metrics.m_text };
	default: return std::nullopt;
	}
}

s_ui_item s_ui_state::add_item(const c_ui_key& key, ui_role role, const s_rectf& bounds, const s_rectf& hit, bool password) {
	const uint64_t id = key.hash(m_scope_id);
	const auto item = add_item(touch(id, ui_entry::item, key) ? id : 0, role, bounds, hit, password);
	m_layout.m_named = item.m_id;
	m_layout.m_named_bounds = bounds;
	return item;
}

s_ui_item s_ui_state::add_item(uint64_t id, ui_role role, const s_rectf& bounds, const s_rectf& hit, bool password) {
	++m_stats.m_items;
	s_ui_item item;
	item.m_id = id;
	item.m_bounds = bounds;
	item.m_visible = visible(bounds);
	item.m_enabled = !m_disabled;
	if (!id)
		return item;

	s_ui_record record;
	record.m_id = id;
	record.m_bounds = bounds;
	record.m_hit = hit;
	record.m_role = role;
	if (const auto metrics = choice_metrics(role)) {
		if (auto* entry = find(id); entry && entry->m_kind == ui_entry::item) {
			entry->m_values[1] = metrics->m_x;
			entry->m_values[2] = metrics->m_y;
		}
	}
	record.m_keys = keys_of(role);
	record.m_flags = record_press;
	if (password)
		record.m_flags |= record_password;
	if (m_has_owned && (password || m_has_password_input)) {
		// a previous edit can be gone while its next keystrokes are still queued
		for (const auto& event : m_events)
			if ((event.m_owner == id || event.m_opened == id) && event.m_password != password) {
				discard_input(id);
				break;
			}
	}
	if (record.m_keys)
		record.m_flags |= record_tab_stop;
	if (item.m_enabled)
		record.m_flags |= record_enabled;
	add_record(record);

	if (role == ui_role::viewport) {
		const auto popup = m_popups.top();
		if (!item.m_visible || !item.m_enabled || (popup && popup != m_layout.m_surface))
			discard_input(id);
	} else if (m_press == id && m_viewport_button) {
		discard_input(id); // not a click on the control that replaced the viewport
	}
	if (!item.m_enabled) {
		release(id); // enabling it again before the button goes up must not make that a click
		if (m_reason_size)
			name_tooltip(id, bounds, {});
		return item;
	}
	item.m_hovered = m_hover == id;
	item.m_active = m_press == id;
	item.m_focused = m_focus == id;
	item.m_show_focus = item.m_focused && m_focus_ring;
	const auto look = transition(item);
	item.m_hover = look.hover();
	item.m_press = look.press();
	return item;
}

uint32_t s_ui_state::activations(const s_ui_item& item) const noexcept {
	if (!m_has_owned || !item.m_id || !item.m_enabled)
		return 0;

	uint32_t count = 0;
	for (const auto& event : m_events) {
		const auto& input = event.m_input;
		if (event.m_owner != item.m_id)
			continue;
		if (input.m_type == input_event_type::mouse_up)
			count += event.m_inside && !input.m_button;
		else if (input.m_type == input_event_type::key_down)
			count += !input.m_repeat && (input.m_key == VK_SPACE || input.m_key == VK_RETURN);
	}
	return count;
}

s_ui_result s_ui_state::look_at(const s_ui_item& item) const noexcept {
	s_ui_result result;
	result.m_hovered = item.m_hovered;
	result.m_focused = item.m_focused;
	if (!m_has_owned || !item.m_id || !item.m_enabled)
		return result;

	for (const auto& event : m_events) {
		const auto& input = event.m_input;
		if (event.m_owner == item.m_id)
			result.m_context |= (input.m_type == input_event_type::mouse_up && input.m_button == 1 && event.m_inside) ||
				(input.m_type == input_event_type::key_down && input.m_key == VK_APPS && !input.m_repeat);
	}
	return result;
}

void s_ui_state::name_tooltip(uint64_t id, const s_rectf& bounds, std::string_view text) {
	const bool focused = id && m_focus == id && m_focus_ring;
	const bool pointed = m_hover && ((id && m_hover == id) || (m_hover_surface == m_layout.m_surface && overlap(bounds, m_layout.m_clip).contains(m_pointer)));
	if (!pointed && (!focused || m_tip.m_pointed))
		return;

	m_tip.m_id = id ? id : c_ui_key(text).hash(m_scope_id);
	m_tip.m_pointed = pointed;
	m_tip.m_bounds = bounds;
	m_tip.m_size = 0;
	const auto add = [this](std::string_view part) {
		m_tip.m_size += part.copy(m_tip.m_text + m_tip.m_size, whole_part(part, ui_tip_limit - m_tip.m_size));
	};
	if (m_disabled)
		add({ m_reasons + m_reason, m_reason_size });
	if (m_tip.m_size && !text.empty())
		add("\n");
	add(text);
}

s_ui_transition s_ui_state::transition(const s_ui_item& item) {
	const bool hovered = item.m_hovered, pressed = item.m_active && item.m_hovered;
	const s_ui_transition settled{ hovered ? 1.f : 0.f, pressed ? 1.f : 0.f };
	if (!item.m_id)
		return {};

	s_ui_track_slot* free = nullptr;
	s_ui_track_slot* track = nullptr;
	for (auto& slot : m_tracks) {
		if (slot.m_id == item.m_id)
			track = &slot;
		else if (!slot.m_id && !free)
			free = &slot;
	}
	if (!track) {
		if (!hovered && !pressed)
			return {};
		if (!free)
			return settled;
		track = free;
		*track = {};
		track->m_id = item.m_id;
	}

	if (track->m_frame == m_frame)
		return track->m_transition;

	// what begins or turns around in this frame starts here, the time since the last one can have been a long sleep
	const bool begins = track->m_hovered != hovered || track->m_pressed != pressed;
	track->m_frame = m_frame;
	track->m_hovered = hovered;
	track->m_pressed = pressed;
	if (advance_transition(track->m_transition, m_style.m_motion, hovered, pressed, begins ? 0.f : m_elapsed))
		redraw_after(0.f);
	const s_ui_transition result = track->m_transition;
	if (!hovered && !pressed && result.m_hover == 0.f && result.m_press == 0.f)
		*track = {};
	return result;
}

void s_ui_state::redraw_after(float seconds) noexcept {
	auto& after = m_output.m_redraw_after;
	after = after < 0.f ? seconds : (std::min)(after, seconds);
}

void s_ui_state::paint(const s_ui_paint& paint) {
	if (paint.m_part < ui_part::count) {
		const auto& part = m_style.m_part_painters[static_cast<size_t>(paint.m_part)];
		if (part.m_painter)
			return part.m_painter(m_ui, paint, part.m_user);
	}
	if (m_style.m_painter)
		m_style.m_painter(m_ui, paint, m_style.m_painter_user);
	else
		draw_ui_part(*m_renderer, m_style, paint);
}

void s_ui_state::paint_focus(const s_ui_item& item, const s_rectf& bounds) {
	if (!item.m_show_focus)
		return;
	s_ui_paint ring;
	ring.m_part = ui_part::focus;
	ring.m_bounds = bounds;
	paint(ring);
}

// context ---------------------------------------------------------------------------------------------------------

c_ui_context::c_ui_context(const s_ui_config& config) : m_state(std::make_unique<s_ui_state>(*this, config)) {}
c_ui_context::~c_ui_context() = default;

void c_ui_context::begin_frame(c_renderer& renderer, float elapsed_seconds) { m_state->begin_frame(renderer, elapsed_seconds); }

void c_ui_context::end_frame() { m_state->end_frame(); }
const s_ui_output& c_ui_context::output() const noexcept { return m_state->m_output; }
const s_ui_stats& c_ui_context::stats() const noexcept { return m_state->m_stats; }
c_renderer& c_ui_context::renderer() const noexcept { return *m_state->m_renderer; }

static const s_ui_event* routed_event(const s_ui_state& state, size_t index) noexcept {
	if (state.m_first_event > state.m_events.size() || index >= state.m_events.size() - state.m_first_event)
		return nullptr;
	return &state.m_events[state.m_first_event + index];
}

bool c_ui_context::event_used(size_t index) const noexcept {
	const auto* event = routed_event(*m_state, index);
	return event && event->m_owner != ui_nobody;
}

static bool accepts_events(const s_ui_state& state, const s_ui_item& item, bool viewport = false) noexcept {
	if (!state.m_in_frame || !state.m_input || state.m_input_frame != state.m_input->get_frame())
		return false;
	if (!item.m_enabled || !item.m_id || item.m_id == ui_used)
		return false;

	// routing used the last frame; the item may be gone or disabled now
	for (auto it = state.m_records.rbegin(); it != state.m_records.rend(); ++it)
		if (it->m_id == item.m_id)
			return (it->m_flags & record_enabled) != 0 && (!viewport || it->m_role == ui_role::viewport);
	return false;
}

bool c_ui_context::event_owned(const s_ui_item& item, size_t index) const noexcept {
	const auto& state = *m_state;
	const auto* event = routed_event(state, index);
	if (!event || event->m_owner != item.m_id || !accepts_events(state, item))
		return false;
	const auto& input = state.m_input->events();
	return index < input.m_count && event->m_input.m_type == input.m_data[index].m_type;
}

static bool next_item_event(const s_ui_state& state, const s_ui_item& item, size_t& cursor, s_input_event& out, bool viewport) noexcept {
	if (cursor >= state.m_events.size() || !accepts_events(state, item, viewport))
		return false;
	while (cursor < state.m_events.size()) {
		const auto& event = state.m_events[cursor++];
		const auto& input = event.m_input;
		const auto type = input.m_type;
		if (type != input_event_type::cancel && (event.m_owner != item.m_id || event.m_password))
			continue;
		switch (type) {
		case input_event_type::mouse_down:
		case input_event_type::mouse_move:
		case input_event_type::mouse_up:
		case input_event_type::cancel:
			out = input;
			return true;
		case input_event_type::wheel:
			if (!viewport)
				continue;
			out = input;
			return true;
		case input_event_type::key_down:
		case input_event_type::key_up:
			if (viewport && input.m_key >= VK_PRIOR && input.m_key <= VK_DOWN) {
				out = input;
				return true;
			}
			if (type != input_event_type::key_down || input.m_key != VK_ESCAPE || input.m_repeat)
				continue;
			out = input;
			out.m_type = input_event_type::cancel;
			out.m_key = 0;
			return true;
		default:
			break;
		}
	}
	return false;
}

bool c_ui_context::next_pointer_event(const s_ui_item& item, size_t& cursor, s_input_event& out) const noexcept {
	return next_item_event(*m_state, item, cursor, out, false);
}

bool c_ui_context::next_viewport_event(const s_ui_item& item, size_t& cursor, s_input_event& out) const noexcept {
	return next_item_event(*m_state, item, cursor, out, true);
}

s_ui_problem c_ui_context::problem(size_t index) const noexcept {
	return index < ui_problem_limit && index < m_state->m_stats.m_problem_count ? m_state->m_problems[index] : s_ui_problem{};
}

void c_ui_context::set_style(const s_ui_style& style) {
	auto& state = *m_state;
	const std::wstring_view family = style.m_family ? style.m_family : L"";
	wchar_t copy[ui_family_limit]{}; // it can be the one that is written to
	family.copy(copy, ui_family_limit - 1);
	std::copy(std::begin(copy), std::end(copy), state.m_base_family);
	state.m_base_style = style;
	state.m_base_style.m_family = state.m_base_family;
	resolve_style(state.m_base_style);
	state.m_has_new_style = true;
}

const s_ui_style& c_ui_context::style() const noexcept { return m_state->m_base_style; }
const s_ui_style& c_ui_context::current_style() const noexcept { return m_state->m_style; }
const s_ui_metrics& c_ui_context::metrics() const noexcept { return m_state->m_style.m_metrics; }
const s_color& c_ui_context::color(ui_color role) const noexcept { return m_state->m_style.m_theme[role]; }

c_ui_scope c_ui_context::override_style(const s_ui_style& style) {
	auto& state = *m_state;
	if (!state.m_in_frame)
		return state.refuse(ui_problem::frame_misuse, "override_style");
	if (!state.open(ui_scope::style))
		return state.refuse(ui_problem::entries_full, "override_style");
	state.m_style = style;
	state.m_style.m_family = state.m_saved_styles.back().m_family; // not part of the text cache key
	resolve_style(state.m_style);
	return state.hand_out();
}

c_ui_scope c_ui_context::override_painter(ui_painter painter, void* user) {
	auto& state = *m_state;
	if (!state.m_in_frame)
		return state.refuse(ui_problem::frame_misuse, "override_painter");
	if (!state.open(ui_scope::style))
		return state.refuse(ui_problem::entries_full, "override_painter");
	auto& style = state.m_style;
	style.m_painter = painter;
	style.m_painter_user = painter ? user : nullptr;
	std::fill(std::begin(style.m_part_painters), std::end(style.m_part_painters), s_ui_painter_binding{});
	return state.hand_out();
}

c_ui_scope c_ui_context::override_color(ui_color role, const s_color& color) {
	auto& state = *m_state;
	if (!state.m_in_frame || role >= ui_color::count)
		return state.refuse(ui_problem::frame_misuse, "override_color");
	s_ui_open_scope* const scope = state.open(ui_scope::color);
	if (!scope)
		return state.refuse(ui_problem::entries_full, "override_color");
	scope->m_role = role;
	scope->m_color = std::exchange(state.m_style.m_theme[role], color);
	return state.hand_out();
}

c_ui_scope c_ui_context::override_metric(float s_ui_metrics::* metric, float value) {
	auto& state = *m_state;
	if (!state.m_in_frame || !metric || !std::isfinite(value))
		return state.refuse(ui_problem::frame_misuse, "override_metric");
	s_ui_open_scope* const scope = state.open(ui_scope::metric);
	if (!scope)
		return state.refuse(ui_problem::entries_full, "override_metric");
	scope->m_metric = metric;
	scope->m_metric_value = std::exchange(state.m_style.m_metrics.*metric, value);
	check_metrics(state.m_style.m_metrics);
	return state.hand_out();
}

c_ui_scope c_ui_context::disabled(bool when, std::string_view reason) {
	auto& state = *m_state;
	if (!state.m_in_frame)
		return state.refuse(ui_problem::frame_misuse, "disabled");
	s_ui_open_scope* const scope = state.open(when ? ui_scope::disabled : ui_scope::id);
	if (!scope)
		return state.refuse(ui_problem::entries_full, "disabled");
	if (when) {
		++state.m_disabled;
		scope->m_reason = state.m_reason;
		scope->m_reason_size = state.m_reason_size;
		if (!reason.empty()) {
			// behind the one of the scope around it, which comes back, and stays if there is no room
			const size_t start = state.m_reason + state.m_reason_size;
			const size_t size = reason.copy(state.m_reasons + start, whole_part(reason, ui_reason_limit - start));
			if (size) {
				state.m_reason = start;
				state.m_reason_size = size;
			}
		}
	}
	return state.hand_out();
}

c_ui_scope c_ui_context::push_id(c_ui_key key) {
	auto& state = *m_state;
	if (!state.m_in_frame)
		return state.refuse(ui_problem::frame_misuse, key);
	if (!state.open(ui_scope::id))
		return state.refuse(ui_problem::entries_full, key);
	state.m_scope_id = scope_hash(key, state.m_scope_id);
	return state.hand_out();
}

void c_ui_context::paint(const s_ui_paint& paint) {
	if (m_state->m_in_frame)
		m_state->paint(paint);
	else
		m_state->report(ui_problem::frame_misuse, 0, "paint");
}

void c_ui_context::paint_default(const s_ui_paint& paint) {
	// also outside of a window: a painter calls it for the tooltip
	if (m_state->m_in_frame)
		draw_ui_part(*m_state->m_renderer, m_state->m_style, paint);
	else
		m_state->report(ui_problem::frame_misuse, 0, "paint_default");
}
