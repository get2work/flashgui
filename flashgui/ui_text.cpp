#include "pch.h"
#include "ui_values.h"
#include "resources.h"
#include <cmath>
#include <cstring>

using namespace fgui;

namespace {
	constexpr std::string_view cut_mark = ".."; // the atlas has no ellipsis
	constexpr size_t most_text_slots = 131072; // half used, 4 MiB at most

	enum class measured : uint64_t { extent = 1, metrics, cut, wrapped };

	uint64_t combine(uint64_t h, uint64_t value) {
		h ^= value + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
		return h * 0x100000001b3ull;
	}

	uint32_t bits(float v) {
		uint32_t result;
		std::memcpy(&result, &v, sizeof(result));
		return result;
	}

	uint64_t text_key(measured what, std::string_view text, const s_ui_font& font, float scale, float width = 0.f) {
		uint64_t h = combine(static_cast<uint64_t>(what), (uint64_t(bits(font.m_size)) << 32) | bits(scale));
		h = combine(h, (uint64_t(bits(width)) << 32) | font.m_weight);
		if (text.size() < sizeof(uint64_t))
			return c_ui_key(text).hash(h);

		// even a scrolled-out wrapped label is hashed every frame. overlap the last word rather than read past it
		const auto mix = [&h](const char* at) {
			uint64_t word;
			std::memcpy(&word, at, sizeof(word));
			h = (h ^ word) * 0x9e3779b97f4a7c15ull;
			h ^= h >> 29;
		};
		h = combine(h, text.size());
		const char* const last = text.data() + text.size() - sizeof(uint64_t);
		for (const char* at = text.data(); at < last; at += sizeof(uint64_t))
			mix(at);
		mix(last);
		return h ? h : 1;
	}

	s_text_desc describe(const s_ui_state& state, const s_ui_font& font) {
		s_text_desc desc;
		desc.m_family = state.m_style.m_family;
		desc.m_size = font.m_size;
		desc.m_weight = font.m_weight;
		return desc;
	}

	s_ui_text_entry& slot_of(std::vector<s_ui_text_entry>& table, uint64_t key) {
		const size_t mask = table.size() - 1;
		size_t i = static_cast<size_t>(key ^ (key >> 32)) & mask;
		while (table[i].m_key && table[i].m_key != key)
			i = (i + 1) & mask;
		return table[i];
	}

	bool make_room(s_ui_state& state) {
		if (state.m_texts_swept)
			return false;

		// start after a hole: even a probe that wraps can only move back into slots already visited
		auto& table = state.m_texts;
		const size_t mask = table.size() - 1;
		size_t hole = 0;
		while (table[hole].m_key)
			++hole;
		for (size_t i = (hole + 1) & mask; i != hole; i = (i + 1) & mask) {
			if (!table[i].m_key)
				continue;
			const auto entry = table[i];
			table[i].m_key = 0;
			if (state.m_frame - entry.m_frame < 2)
				slot_of(table, entry.m_key) = entry;
			else
				--state.m_text_count;
		}

		// give the next misses room too. at the limit nothing else can expire in this frame
		if (state.m_text_count > table.size() / 4 && table.size() < most_text_slots) {
			std::vector<s_ui_text_entry> larger(table.size() * 2);
			for (const auto& entry : table)
				if (entry.m_key)
					slot_of(larger, entry.m_key) = entry;
			table.swap(larger);
		}
		state.m_texts_swept = table.size() == most_text_slots;
		return state.m_text_count < table.size() / 2;
	}

	// measure returns false without a font. that is not kept, so the text comes back with the fonts
	template <typename fn>
	s_ui_text_entry cached(s_ui_state& state, uint64_t key, fn&& measure) {
		state.check_fonts();
		if (auto& known = slot_of(state.m_texts, key); known.m_key) {
			known.m_frame = state.m_frame;
			return known;
		}

		s_ui_text_entry entry;
		if (!measure(entry))
			return {};
		entry.m_key = key;
		entry.m_frame = state.m_frame;
		// measuring a wrapped label can itself insert entries and grow the table
		if (state.m_text_count < state.m_texts.size() / 2 || make_room(state)) {
			slot_of(state.m_texts, key) = entry;
			++state.m_text_count;
		}
		return entry;
	}

	s_ui_text_entry extent(s_ui_state& state, std::string_view text, const s_ui_font& font) {
		return cached(state, text_key(measured::extent, text, font, state.m_scale), [&](s_ui_text_entry& entry) {
			++state.m_stats.m_measured;
			const auto size = state.m_renderer->measure_text_desc(text, describe(state, font));
			entry.m_values[0] = size.m_x;
			entry.m_values[1] = size.m_y;
			return size.m_y > 0.f;
		});
	}

	// how many bytes of the line fit, by halving. never a part of a code point
	s_ui_text_entry cut(s_ui_state& state, std::string_view line, const s_ui_font& font, float room) {
		// the same column is not always equally wide to the last bit
		room = std::round(room * 64.f) / 64.f;
		return cached(state, text_key(measured::cut, line, font, state.m_scale, room), [&](s_ui_text_entry& entry) {
			// at most three bytes follow the first one, more are invalid and drawn one by one
			const auto inside = [&](size_t i) { return i < line.size() && (static_cast<uint8_t>(line[i]) & 0xc0) == 0x80; };
			const auto start_of = [&](size_t i, size_t least) {
				for (int steps = 0; steps < 3 && i > least && inside(i); ++steps)
					--i;
				return i;
			};
			size_t fits = 0, most = line.size();
			while (fits < most) {
				size_t middle = start_of(fits + (most - fits + 1) / 2, fits);
				if (middle == fits)
					do
						++middle;
					while (middle < most && middle < fits + 4 && inside(middle));

				++state.m_stats.m_measured;
				const auto size = state.m_renderer->measure_text_desc(line.substr(0, middle), describe(state, font));
				if (size.m_y <= 0.f)
					return false;
				if (size.m_x <= room) {
					fits = middle;
					entry.m_values[0] = size.m_x;
				} else {
					most = start_of(middle - 1, fits);
				}
			}
			entry.m_bytes = static_cast<uint32_t>(fits);
			return true;
		});
	}

	// ascent and cap height
	s_ui_text_entry line_metrics(s_ui_state& state, const s_ui_font& font) {
		return cached(state, text_key(measured::metrics, {}, font, state.m_scale), [&](s_ui_text_entry& entry) {
			s_text_metrics known;
			++state.m_stats.m_measured;
			if (!state.m_renderer->get_text_metrics(describe(state, font), known))
				return false;
			entry.m_values[0] = known.m_ascent;
			entry.m_values[1] = known.m_cap_height;
			entry.m_values[2] = known.m_line_height;
			return true;
		});
	}

	bool blank(char c) { return c == ' ' || c == '\t'; }
}

// a font can also be unloaded in the middle of a frame
void s_ui_state::check_fonts() noexcept {
	const auto& resources = s_backend_access::resources(*m_renderer);
	if (m_text_owner == resources.owner() && m_font_removals == resources.font_removals())
		return;
	m_text_owner = resources.owner();
	m_font_removals = resources.font_removals();
	if (m_text_count) {
		std::fill(m_texts.begin(), m_texts.end(), s_ui_text_entry{});
		m_text_count = 0;
	}
	m_notices.m_lines.m_key = 0;
	for (auto& notice : m_notices.m_list)
		notice.m_lines.m_key = notice.m_heading_line.m_key = 0;
}

c_ui_wrapped::c_ui_wrapped(s_ui_state& state, std::string_view text, const s_ui_font& font, float room)
	: m_state(state), m_text(text), m_font(font), m_room(std::round(room * 64.f) / 64.f), m_key(text_key(measured::wrapped, text, font, state.m_scale, m_room)) {}

uint32_t c_ui_wrapped::count() {
	return cached(m_state, m_key, [this](s_ui_text_entry& entry) {
		while (next())
			++entry.m_bytes;
		const bool complete = m_done;
		m_next = 0;
		m_done = false;
		return complete; // a missing font after an empty line is still a miss
	}).m_bytes;
}

bool c_ui_wrapped::next() {
	if (m_done)
		return false;
	const auto key = combine(m_key, m_next + 1);
	const auto line = cached(m_state, key ? key : 1, [this](s_ui_text_entry& entry) { return measure(entry); });
	if (!line.m_key)
		return false;
	m_line = m_text.substr(m_next, line.m_bytes);
	while (!m_line.empty() && (blank(m_line.back()) || m_line.back() == '\n' || m_line.back() == '\r'))
		m_line.remove_suffix(1);
	m_width = line.m_values[0];
	m_next += line.m_bytes;
	m_done = line.m_values[1] != 0.f;
	return true;
}

// at the last blank that has room, or within a word that is wider than the line
bool c_ui_wrapped::measure(s_ui_text_entry& entry) const {
	const auto rest = m_text.substr(m_next);
	float pen = 0.f, width = 0.f, width_at_break = 0.f;
	size_t at = 0, after_break = 0;
	while (at < rest.size() && rest[at] != '\n') {
		const size_t end = next_unit(rest, at);
		const float advance = rest[at] == '\r' ? 0.f : unit_width(m_state, blank(rest[at]) ? " " : rest.substr(at, end - at), m_font);
		if (advance < 0.f)
			return false;
		if (blank(rest[at])) {
			// blanks may hang over the edge, nobody sees them
			after_break = end;
			width_at_break = width;
		} else if (pen + advance > m_room && at) {
			entry.m_bytes = static_cast<uint32_t>(after_break ? after_break : at);
			entry.m_values[0] = after_break ? width_at_break : width;
			return true;
		} else if (rest[at] != '\r') {
			width = pen + advance;
		}
		pen += advance;
		at = end;
	}
	entry.m_bytes = static_cast<uint32_t>((std::min)(at + 1, rest.size()));
	entry.m_values[0] = width;
	entry.m_values[1] = at == rest.size() ? 1.f : 0.f;
	return true;
}

std::string_view fgui::fitting(s_ui_state& state, std::string_view line, const s_ui_font& font, float room) {
	return line.substr(0, cut(state, line, font, room).m_bytes);
}

float fgui::unit_width(s_ui_state& state, std::string_view unit, const s_ui_font& font) {
	const auto size = state.measure(unit, font);
	return size.m_y > 0.f ? size.m_x : -1.f;
}

void fgui::draw_line(s_ui_state& state, float x, const s_rectf& bounds, std::string_view line, const s_ui_font& font, ui_color role) {
	const auto metrics = line_metrics(state, font);
	auto desc = describe(state, font);
	desc.m_color = state.m_style.m_theme[role];
	desc.m_pos.m_x = x;
	// capitals in the middle, the line box has more room above than below
	desc.m_pos.m_y = (bounds.m_top + bounds.m_bottom + metrics.m_values[1]) * 0.5f - metrics.m_values[0];
	desc.m_pos = { state.snap(desc.m_pos.m_x), state.snap(desc.m_pos.m_y) };
	if (metrics.m_key)
		state.m_renderer->draw_text_desc(line, desc);
}

s_ui_font s_ui_state::font(const s_ui_label_desc& desc) const noexcept {
	return { desc.m_small ? m_style.m_metrics.m_text_small : m_style.m_metrics.m_text, static_cast<uint16_t>(desc.m_semibold ? 600 : 400) };
}

s_pointf s_ui_state::measure(std::string_view text, const s_ui_font& font) {
	const auto entry = extent(*this, text, font);
	return { entry.m_values[0], entry.m_values[1] };
}

void s_ui_state::draw_text(uint64_t id, const s_rectf& bounds, std::string_view text, const s_ui_font& font, ui_color role, ui_align align) {
	const auto line = text.substr(0, text.find_first_of("\r\n"));
	if (text.find_first_not_of("\r\n") == text.npos || bounds.empty())
		return;

	if (!line_metrics(*this, font).m_key)
		return;

	// a target pixel more, a box as wide as its own text can lose that much to rounding
	const float room = static_cast<float>(bounds.width()) + 1.f / m_scale;
	auto shown = line;
	float width = line.empty() ? 0.f : measure(line, font).m_x;
	float mark = 0.f;
	if (width > room || line.size() < text.size()) {
		name_tooltip(id, bounds, text);
		mark = measure(cut_mark, font).m_x;
		if (mark > room)
			mark = 0.f;
		const auto fitting = cut(*this, line, font, room - mark);
		shown = line.substr(0, fitting.m_bytes);
		width = fitting.m_values[0];
	}

	const float spare = (std::max)(static_cast<float>(bounds.width()) - width - mark, 0.f);
	const float x = snap(bounds.m_left + (align == ui_align::start ? 0.f : align == ui_align::center ? spare * 0.5f : spare));
	draw_line(*this, x, bounds, shown, font, role);
	if (mark > 0.f)
		draw_line(*this, x + width, bounds, cut_mark, font, role);
}

// all of the text in as many lines as it needs. the first one lies where that of a short label would
static void wrapped_label(s_ui_state& state, std::string_view text, const s_ui_label_desc& desc) {
	const auto font = state.font(desc);
	auto bounds = state.place(state.m_style.m_metrics.m_row);
	if (state.asks_width())
		state.ask_width(state.measure(text, font).m_x);

	// a culled one as well, the height of the content depends on it
	c_ui_wrapped lines(state, text, font, static_cast<float>(bounds.width()));
	const uint32_t count = lines.count();
	const float pitch = line_metrics(state, font).m_values[2];
	auto line = bounds;
	if (count > 1) {
		state.m_layout.m_gap = 0.f; // it is one block
		bounds.m_bottom = state.place_below(pitch * static_cast<float>(count - 1)).m_bottom;
	}
	state.m_layout.m_named = 0;
	state.m_layout.m_named_bounds = bounds;
	if (!state.visible(bounds))
		return;

	const auto role = state.m_disabled ? ui_color::text_disabled : desc.m_color < ui_color::count ? desc.m_color : ui_color::text_primary;
	while (lines.next()) {
		const float spare = (std::max)(static_cast<float>(line.width()) - lines.m_width, 0.f);
		if (state.visible(line))
			draw_line(state, line.m_left + (desc.m_align == ui_align::start ? 0.f : desc.m_align == ui_align::center ? spare * 0.5f : spare), line, lines.m_line, font, role);
		line.m_top += pitch;
		line.m_bottom += pitch;
	}
}

void c_ui_context::label(std::string_view text, const s_ui_label_desc& desc) {
	auto& state = *m_state;
	if (!state.ready(text))
		return;
	++state.m_stats.m_items;
	if (desc.m_wrap) {
		wrapped_label(state, text, desc);
		return;
	}
	const auto bounds = state.place(state.m_style.m_metrics.m_row);
	state.m_layout.m_named = 0;
	state.m_layout.m_named_bounds = bounds;
	if (state.asks_width())
		state.ask_width(measure(text, desc).m_x);
	draw_text(bounds, text, desc);
}

void c_ui_context::draw_text(const s_rectf& bounds, std::string_view text, const s_ui_label_desc& desc) {
	auto& state = *m_state;
	if (!state.ready("draw_text") || !state.visible(bounds))
		return;
	const auto role = state.m_disabled ? ui_color::text_disabled : desc.m_color < ui_color::count ? desc.m_color : ui_color::text_primary;
	state.draw_text(0, bounds, text, state.font(desc), role, desc.m_align);
}

s_pointf c_ui_context::measure(std::string_view text, const s_ui_label_desc& desc) {
	auto& state = *m_state;
	if (!state.m_in_frame) {
		state.report(ui_problem::frame_misuse, 0, "measure");
		return {};
	}
	return state.measure(text, state.font(desc));
}
