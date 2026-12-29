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
		auto previous = last.load();
		while (previous != UINT32_MAX) {
			if (last.compare_exchange_weak(previous, previous + 1))
				return previous + 1;
		}
		return 0; // never reuse a list number
	}
}

c_draw_batch::s_text::s_text(std::string_view text, const s_text_desc& desc)
	: m_text(text), m_family(desc.m_family ? desc.m_family : L""), m_desc(desc) {
	m_desc.m_family = nullptr;
}

c_draw_batch::c_draw_batch() noexcept : m_list(next_list()) {}

c_draw_batch::c_draw_batch(const c_draw_batch& other)
	: m_list(next_list()), m_next(static_cast<uint32_t>(other.size())), m_open_clip(other.m_open_clip), m_items(other.m_items),
	m_ranges(other.m_ranges), m_clips(other.m_clips), m_changed(other.m_changed), m_built(other.m_built) {}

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
	std::swap(m_next, other.m_next);
	std::swap(m_open_clip, other.m_open_clip);
	m_items.swap(other.m_items);
	m_ranges.swap(other.m_ranges);
	m_clips.swap(other.m_clips);
	m_changed.swap(other.m_changed);
	std::swap(m_built, other.m_built);
}

c_batch_item c_draw_batch::add(s_item&& item) {
	if (!m_list || m_items.size() == UINT32_MAX)
		throw std::length_error("draw batch item limit");

	const auto index = static_cast<uint32_t>(m_items.size());
	s_range range;
	range.m_clip = m_open_clip;
	item.m_list = m_list;
	item.m_index = m_next;
	try {
		m_items.push_back(std::move(item));
		m_ranges.push_back(range);
		m_changed.push_back(index);
	} catch (...) {
		m_items.erase(m_items.begin() + index, m_items.end());
		m_ranges.resize(index);
		throw;
	}
	if (m_open_clip)
		++m_clips[m_open_clip - 1].m_users;
	const c_batch_item id(m_list, m_next);
	if (!++m_next)
		m_list = next_list();
	return id;
}

uint32_t c_draw_batch::find(c_batch_item item) const noexcept {
	const auto matches = [&](const s_item& entry) { return entry.m_list == item.m_list && entry.m_index == item.m_index; };
	if (item.m_index < m_items.size() && matches(m_items[item.m_index]))
		return item.m_index;

	// removal shifts items but leaves ids in order, also through copies with their own later list numbers
	const auto found = std::lower_bound(m_items.begin(), m_items.end(), item, [](const s_item& entry, c_batch_item id) {
		return entry.m_list < id.m_list || (entry.m_list == id.m_list && entry.m_index < id.m_index);
	});
	return found != m_items.end() && matches(*found) ? static_cast<uint32_t>(found - m_items.begin()) : UINT32_MAX;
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
	const auto index = find(item);
	if (index == UINT32_MAX || m_items[index].m_type != value.m_type || m_items[index].m_desc.index() != value.m_desc.index())
		return false;

	mark_changed(index);
	value.m_list = item.m_list;
	value.m_index = item.m_index;
	m_items[index] = std::move(value);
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
c_batch_item c_draw_batch::add_nine_slice(const s_nine_slice_desc& desc) { return add({ desc, c_renderer::image_quad }); }
c_batch_item c_draw_batch::add_text(std::string_view text, const s_text_desc& desc) { return add({ s_text(text, desc), c_renderer::text_quad }); }

bool c_draw_batch::set_quad(c_batch_item item, const s_fill_desc& desc) { return set(item, { desc, c_renderer::quad }); }
bool c_draw_batch::set_circle(c_batch_item item, const s_fill_desc& desc) { return set(item, { desc, c_renderer::circle }); }
bool c_draw_batch::set_quad_outline(c_batch_item item, const s_outline_desc& desc) { return set(item, { desc, c_renderer::quad_outline }); }
bool c_draw_batch::set_circle_outline(c_batch_item item, const s_outline_desc& desc) { return set(item, { desc, c_renderer::circle_outline }); }
bool c_draw_batch::set_rounded_quad(c_batch_item item, const s_rounded_quad_desc& desc) { return set(item, { desc, c_renderer::rounded_quad }); }
bool c_draw_batch::set_line(c_batch_item item, const s_line_desc& desc) { return set(item, { desc, c_renderer::line }); }
bool c_draw_batch::set_triangle(c_batch_item item, const s_triangle_desc& desc) { return set(item, { desc, c_renderer::triangle }); }
bool c_draw_batch::set_image(c_batch_item item, const s_image_desc& desc) { return set(item, { desc, c_renderer::image_quad }); }
bool c_draw_batch::set_nine_slice(c_batch_item item, const s_nine_slice_desc& desc) { return set(item, { desc, c_renderer::image_quad }); }
bool c_draw_batch::set_text(c_batch_item item, std::string_view text, const s_text_desc& desc) { return set(item, { s_text(text, desc), c_renderer::text_quad }); }

bool c_draw_batch::set_text(c_batch_item item, std::string_view text) {
	const auto index = find(item);
	if (index == UINT32_MAX || m_items[index].m_type != c_renderer::text_quad)
		return false;

	auto& current = std::get<s_text>(m_items[index].m_desc).m_text;
	if (current != text) {
		mark_changed(index);
		current.assign(text);
	}
	return true;
}

bool c_draw_batch::set_visible(c_batch_item item, bool visible) noexcept {
	const auto index = find(item);
	if (index == UINT32_MAX)
		return false;

	m_ranges[index].m_visible = visible;
	return true;
}

bool c_draw_batch::remove(c_batch_item item) noexcept {
	const auto index = find(item);
	if (index == UINT32_MAX)
		return false;

	const auto clip = m_ranges[index].m_clip;
	m_built.m_live -= m_ranges[index].m_count; // build_batch packs away spare instances
	m_items.erase(m_items.begin() + index);
	m_ranges.erase(m_ranges.begin() + index);
	m_changed.erase(std::remove(m_changed.begin(), m_changed.end(), index), m_changed.end());
	for (auto& changed : m_changed)
		if (changed > index)
			--changed;

	if (clip && !--m_clips[clip - 1].m_users)
		trim_clip(clip);
	return true;
}

void c_draw_batch::push_clip(s_rectf bounds) {
	if (m_clips.size() == UINT32_MAX)
		throw std::length_error("draw batch clip limit");
	m_clips.push_back({ bounds, m_open_clip });
	if (m_open_clip)
		++m_clips[m_open_clip - 1].m_users;
	m_open_clip = static_cast<uint32_t>(m_clips.size());
}

void c_draw_batch::pop_clip() noexcept {
	if (m_open_clip) {
		const auto clip = m_open_clip;
		m_open_clip = m_clips[clip - 1].m_parent;
		trim_clip(clip);
	}
}

void c_draw_batch::trim_clip(uint32_t clip) noexcept {
	// an unused chain is contiguous: a sibling would still be using the parent
	const auto end = clip;
	while (clip && clip != m_open_clip && !m_clips[clip - 1].m_users) {
		const auto parent = m_clips[clip - 1].m_parent;
		if (parent)
			--m_clips[parent - 1].m_users;
		--clip;
		if (parent != clip)
			break;
	}
	if (clip == end)
		return;

	m_clips.erase(m_clips.begin() + clip, m_clips.begin() + end);
	if (m_built.m_clips.size() > clip)
		m_built.m_clips.resize(clip);
	if (clip == m_clips.size())
		return;

	const auto count = end - clip;
	if (m_open_clip > end)
		m_open_clip -= count;
	for (auto& entry : m_clips)
		if (entry.m_parent > end)
			entry.m_parent -= count;
	for (auto& range : m_ranges)
		if (range.m_clip > end)
			range.m_clip -= count;
}

void c_draw_batch::clear() noexcept {
	m_list = next_list();
	m_next = 0;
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
