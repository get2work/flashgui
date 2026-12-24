#include "pch.h"
#include "include/flashgui/draw_batch.h"
#include "include/flashgui/renderer.h"
#include <atomic>
#include <type_traits>

using namespace fgui;

namespace {
	// 0 is the empty id. one count for each module that links the library: the boot-wide number of acquire_owner would double the
	// size of an id and can throw, which clear must not
	uint32_t next_list() noexcept {
		static std::atomic<uint32_t> last{ 0 };
		const uint32_t list = ++last;
		return list ? list : ++last;
	}
}

c_draw_batch::s_text::s_text(std::string_view text, const s_text_desc& desc)
	: m_text(text), m_family(desc.m_family ? desc.m_family : L""), m_desc(desc) {
	m_desc.m_family = nullptr;
}

c_draw_batch::c_draw_batch() noexcept : m_list(next_list()) {}

c_draw_batch::c_draw_batch(const c_draw_batch& other)
	: m_list(next_list()), m_open_clip(other.m_open_clip), m_items(other.m_items), m_ranges(other.m_ranges), m_clips(other.m_clips),
	m_changed(other.m_changed), m_built(other.m_built) {}

c_draw_batch::c_draw_batch(c_draw_batch&& other) noexcept : c_draw_batch() {
	swap(other);
}

// member by member a refused allocation would leave items without their ranges
c_draw_batch& c_draw_batch::operator=(const c_draw_batch& other) {
	c_draw_batch copy(other);
	swap(copy);
	return *this;
}

c_draw_batch& c_draw_batch::operator=(c_draw_batch&& other) noexcept {
	c_draw_batch moved(std::move(other));
	swap(moved);
	return *this;
}

void c_draw_batch::swap(c_draw_batch& other) noexcept {
	std::swap(m_list, other.m_list);
	std::swap(m_open_clip, other.m_open_clip);
	m_items.swap(other.m_items);
	m_ranges.swap(other.m_ranges);
	m_clips.swap(other.m_clips);
	m_changed.swap(other.m_changed);
	std::swap(m_built, other.m_built);
}

c_batch_item c_draw_batch::add(s_item&& item) {
	const auto index = static_cast<uint32_t>(m_items.size());
	s_range range;
	range.m_clip = m_open_clip;
	item.m_list = m_list;
	try {
		m_items.push_back(std::move(item));
		m_ranges.push_back(range);
		m_changed.push_back(index);
	} catch (...) {
		m_items.erase(m_items.begin() + index, m_items.end());
		m_ranges.resize(index);
		throw;
	}
	return { m_list, index };
}

c_draw_batch::s_item* c_draw_batch::find(c_batch_item item) noexcept {
	const bool known = item.m_index < m_items.size() && item.m_list == m_items[item.m_index].m_list;
	return known ? &m_items[item.m_index] : nullptr;
}

void c_draw_batch::mark_changed(uint32_t index) {
	auto& state = m_ranges[index].m_state;
	if (state == item_state::changed)
		return;

	m_changed.push_back(index);
	state = item_state::changed;
}

bool c_draw_batch::set(c_batch_item item, s_item&& value) {
	static_assert(std::is_nothrow_move_assignable_v<s_item>);
	s_item* const target = find(item);
	if (!target || target->m_type != value.m_type)
		return false;

	mark_changed(item.m_index);
	value.m_list = target->m_list;
	*target = std::move(value);
	return true;
}

c_batch_item c_draw_batch::add_quad(const s_fill_desc& desc) { return add({ desc, c_renderer::quad }); }
c_batch_item c_draw_batch::add_circle(const s_fill_desc& desc) { return add({ desc, c_renderer::circle }); }
c_batch_item c_draw_batch::add_quad_outline(const s_outline_desc& desc) { return add({ desc, c_renderer::quad_outline }); }
c_batch_item c_draw_batch::add_circle_outline(const s_outline_desc& desc) { return add({ desc, c_renderer::circle_outline }); }
c_batch_item c_draw_batch::add_rounded_quad(const s_rounded_quad_desc& desc) { return add({ desc, c_renderer::rounded_quad }); }
c_batch_item c_draw_batch::add_line(const s_line_desc& desc) { return add({ desc, c_renderer::line }); }
c_batch_item c_draw_batch::add_triangle(const s_triangle_desc& desc) { return add({ desc, c_renderer::triangle }); }
c_batch_item c_draw_batch::add_image(const s_image_desc& desc) { return add({ desc, c_renderer::image_quad }); }
c_batch_item c_draw_batch::add_text(std::string_view text, const s_text_desc& desc) { return add({ s_text(text, desc), c_renderer::text_quad }); }

bool c_draw_batch::set_quad(c_batch_item item, const s_fill_desc& desc) { return set(item, { desc, c_renderer::quad }); }
bool c_draw_batch::set_circle(c_batch_item item, const s_fill_desc& desc) { return set(item, { desc, c_renderer::circle }); }
bool c_draw_batch::set_quad_outline(c_batch_item item, const s_outline_desc& desc) { return set(item, { desc, c_renderer::quad_outline }); }
bool c_draw_batch::set_circle_outline(c_batch_item item, const s_outline_desc& desc) { return set(item, { desc, c_renderer::circle_outline }); }
bool c_draw_batch::set_rounded_quad(c_batch_item item, const s_rounded_quad_desc& desc) { return set(item, { desc, c_renderer::rounded_quad }); }
bool c_draw_batch::set_line(c_batch_item item, const s_line_desc& desc) { return set(item, { desc, c_renderer::line }); }
bool c_draw_batch::set_triangle(c_batch_item item, const s_triangle_desc& desc) { return set(item, { desc, c_renderer::triangle }); }
bool c_draw_batch::set_image(c_batch_item item, const s_image_desc& desc) { return set(item, { desc, c_renderer::image_quad }); }
bool c_draw_batch::set_text(c_batch_item item, std::string_view text, const s_text_desc& desc) { return set(item, { s_text(text, desc), c_renderer::text_quad }); }

bool c_draw_batch::set_text(c_batch_item item, std::string_view text) {
	s_item* const target = find(item);
	if (!target || target->m_type != c_renderer::text_quad)
		return false;

	auto& current = std::get<s_text>(target->m_desc).m_text;
	if (current != text) {
		mark_changed(item.m_index);
		current.assign(text);
	}
	return true;
}

bool c_draw_batch::set_visible(c_batch_item item, bool visible) noexcept {
	if (!find(item))
		return false;

	m_ranges[item.m_index].m_visible = visible;
	return true;
}

void c_draw_batch::push_clip(s_rectf bounds) {
	m_clips.push_back({ bounds, m_open_clip });
	m_open_clip = static_cast<uint32_t>(m_clips.size());
}

void c_draw_batch::pop_clip() noexcept {
	if (m_open_clip)
		m_open_clip = m_clips[m_open_clip - 1].m_parent;
}

void c_draw_batch::clear() noexcept {
	m_list = next_list();
	m_open_clip = 0;
	m_items.clear();
	m_ranges.clear();
	m_clips.clear();
	m_changed.clear();
	m_built.m_instances.clear();
	m_built.m_clips.clear();
	m_built.m_live = 0;
	m_built.m_missing = 0;
}

void c_draw_batch::reserve(size_t items) {
	m_items.reserve(items);
	m_ranges.reserve(items);
	m_changed.reserve(items);
}
