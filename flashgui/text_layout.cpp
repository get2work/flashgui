#include "pch.h"
#include "include/flashgui/text_layout.h"
#include "text_units.h"
#include <cmath>
#include <dwrite_2.h>

using namespace fgui;
using Microsoft::WRL::ComPtr;

namespace {
	constexpr float max_extent = 1048576.f;
	constexpr LONG max_side = 4096;

	bool valid_name(std::wstring_view name, size_t limit) {
		return !name.empty() && name.size() <= limit && name.find(L'\0') == std::wstring_view::npos;
	}

	struct s_mask {
		RECT m_bounds;
		std::vector<uint8_t> m_alpha;
	};

	void composite(const s_mask& mask, s_text_bitmap& bitmap) {
		const auto& rect = mask.m_bounds;
		const auto* src = mask.m_alpha.data();
		for (LONG y = rect.top; y < rect.bottom; ++y) {
			const size_t row = size_t(y - bitmap.m_top) * bitmap.m_width;
			size_t alpha = (row + (rect.left - bitmap.m_left)) * 4 + 3;
			for (LONG x = rect.left; x < rect.right; ++x, alpha += 4) {
				auto& dst = bitmap.m_rgba[alpha];
				const int a = *src++;
				dst = static_cast<uint8_t>(a + (dst * (255 - a) + 127) / 255);
			}
		}
	}
}

struct c_text_layout::s_layout {
	explicit s_layout(std::string_view text) : m_units(text) {}

	detail::c_text_units m_units;
	ComPtr<IDWriteFactory2> m_factory;
	ComPtr<IDWriteTextLayout1> m_native;
	float m_width = 0, m_height = 0;
	std::vector<s_text_line> m_lines;
	std::vector<s_text_cluster> m_clusters;
	std::vector<s_text_run> m_runs;
	std::vector<ComPtr<IDWriteFontFace>> m_faces;
	std::vector<std::vector<DWRITE_GLYPH_OFFSET>> m_offsets;

	struct s_edge {
		uint32_t m_utf16;
		bool m_trailing;
	};

	struct s_stop {
		float m_x;
		s_text_hit m_hit;

		bool operator<(const s_stop& other) const noexcept {
			return m_x != other.m_x ? m_x < other.m_x : m_hit.m_byte < other.m_hit.m_byte;
		}
	};
	std::vector<std::vector<s_stop>> m_visual;

	class c_collector;
	std::optional<s_edge> edge(size_t byte, text_affinity affinity = text_affinity::leading) const noexcept;
	std::optional<s_text_caret> caret(s_edge at) const noexcept;
	bool visual_line(size_t index);
	std::optional<s_text_hit> move_visual(s_text_hit from, bool forward) noexcept;
	bool shape(const s_text_layout_options& options);
	bool metrics();
	bool rasterize(s_text_bitmap& out, float scale) const;
};

// Draw lends the glyph arrays and the actual face after fallback
class c_text_layout::s_layout::c_collector final : public Microsoft::WRL::RuntimeClass<
	Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
	Microsoft::WRL::ChainInterfaces<IDWriteTextRenderer, IDWritePixelSnapping>> {
public:
	HRESULT STDMETHODCALLTYPE IsPixelSnappingDisabled(void*, BOOL* disabled) override {
		*disabled = TRUE;
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE GetCurrentTransform(void*, DWRITE_MATRIX* transform) override {
		*transform = { 1, 0, 0, 1, 0, 0 };
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE GetPixelsPerDip(void*, FLOAT* scale) override {
		*scale = 1;
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE DrawUnderline(void*, FLOAT, FLOAT, const DWRITE_UNDERLINE*, IUnknown*) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE DrawStrikethrough(void*, FLOAT, FLOAT, const DWRITE_STRIKETHROUGH*, IUnknown*) override { return E_NOTIMPL; }
	HRESULT STDMETHODCALLTYPE DrawInlineObject(void*, FLOAT, FLOAT, IDWriteInlineObject*, BOOL, BOOL, IUnknown*) override { return E_NOTIMPL; }

	HRESULT STDMETHODCALLTYPE DrawGlyphRun(void* context, FLOAT x, FLOAT y, DWRITE_MEASURING_MODE mode,
		const DWRITE_GLYPH_RUN* run, const DWRITE_GLYPH_RUN_DESCRIPTION* desc, IUnknown*) override {
		if (!run->glyphCount)
			return S_OK;
		auto& layout = *static_cast<s_layout*>(context);
		if (!desc || !run->fontFace || !run->glyphIndices || !run->glyphAdvances || run->isSideways ||
			mode != DWRITE_MEASURING_MODE_NATURAL || run->glyphCount > 262144 - m_glyph_count ||
			!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(run->fontEmSize) || run->fontEmSize <= 0)
			return E_FAIL;
		const auto begin = layout.m_units.from_utf16(desc->textPosition);
		const auto end = layout.m_units.from_utf16(size_t(desc->textPosition) + desc->stringLength);
		if (!begin || !end)
			return E_FAIL;
		try {
			uint32_t face = 0;
			while (face < layout.m_faces.size() && layout.m_faces[face].Get() != run->fontFace)
				++face;
			if (face == layout.m_faces.size())
				layout.m_faces.emplace_back(run->fontFace);

			s_text_run saved{ begin->m_byte, end->m_byte, x, y, run->fontEmSize, run->bidiLevel, face };
			saved.m_glyphs.assign(run->glyphIndices, run->glyphIndices + run->glyphCount);
			saved.m_advances.assign(run->glyphAdvances, run->glyphAdvances + run->glyphCount);
			auto& offsets = layout.m_offsets.emplace_back();
			if (run->glyphOffsets)
				offsets.assign(run->glyphOffsets, run->glyphOffsets + run->glyphCount);
			layout.m_runs.push_back(std::move(saved));
			m_glyph_count += run->glyphCount;
			return S_OK;
		} catch (const std::bad_alloc&) {
			return E_OUTOFMEMORY;
		}
	}

private:
	uint32_t m_glyph_count = 0;
};

bool c_text_layout::s_layout::shape(const s_text_layout_options& options) {
	DWRITE_TEXT_ALIGNMENT alignment;
	switch (options.m_alignment) {
	case text_alignment::leading: alignment = DWRITE_TEXT_ALIGNMENT_LEADING; break;
	case text_alignment::center: alignment = DWRITE_TEXT_ALIGNMENT_CENTER; break;
	case text_alignment::trailing: alignment = DWRITE_TEXT_ALIGNMENT_TRAILING; break;
	default: return false;
	}

	ComPtr<IDWriteTextFormat> format;
	if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory2), &m_factory)) || !m_factory ||
		FAILED(m_factory->CreateTextFormat(std::wstring(options.m_family).c_str(), nullptr, DWRITE_FONT_WEIGHT_NORMAL,
			DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, options.m_size, std::wstring(options.m_locale).c_str(), &format)) || !format ||
		FAILED(format->SetReadingDirection(options.m_rtl ? DWRITE_READING_DIRECTION_RIGHT_TO_LEFT : DWRITE_READING_DIRECTION_LEFT_TO_RIGHT)) ||
		FAILED(format->SetTextAlignment(alignment)) ||
		FAILED(format->SetWordWrapping(options.m_wrap_width > 0 ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP)))
		return false;

	const auto text = m_units.utf16();
	const auto length = static_cast<UINT32>(text.size());
	m_width = options.m_wrap_width > 0 ? options.m_wrap_width : max_extent;
	ComPtr<IDWriteTextLayout> layout;
	if (FAILED(m_factory->CreateTextLayout(text.data(), length, format.Get(), m_width, max_extent, &layout)) || !layout ||
		FAILED(layout.As(&m_native)) || !m_native || (length && FAILED(m_native->SetPairKerning(TRUE, { 0, length }))))
		return false;

	if (!options.m_wrap_width) {
		DWRITE_TEXT_METRICS natural{};
		if (FAILED(m_native->GetMetrics(&natural)) || !(natural.widthIncludingTrailingWhitespace >= 0 && natural.widthIncludingTrailingWhitespace <= max_extent))
			return false;
		m_width = natural.widthIncludingTrailingWhitespace;
		if (FAILED(m_native->SetMaxWidth(m_width)))
			return false;
	}
	if (!metrics())
		return false;
	auto collector = Microsoft::WRL::Make<c_collector>();
	return collector && SUCCEEDED(m_native->Draw(this, collector.Get(), 0, 0));
}

bool c_text_layout::s_layout::metrics() {
	DWRITE_TEXT_METRICS measured{};
	const auto text = m_units.utf16();
	if (FAILED(m_native->GetMetrics(&measured)) || !measured.lineCount || measured.lineCount > text.size() + 1 ||
		!(measured.height > 0 && measured.height <= max_extent))
		return false;
	m_height = measured.height;
	std::vector<DWRITE_LINE_METRICS> lines(measured.lineCount);
	UINT32 count = 0;
	if (FAILED(m_native->GetLineMetrics(lines.data(), measured.lineCount, &count)) || count != measured.lineCount)
		return false;
	m_lines.reserve(count);
	size_t at = 0;
	uint32_t byte = 0;
	float top = 0;
	for (const auto& line : lines) {
		at += line.length;
		const auto end = m_units.from_utf16(at);
		if (!end || !(line.height > 0 && line.height <= max_extent) || !std::isfinite(line.baseline))
			return false;
		m_lines.push_back({ byte, end->m_byte, top, line.height, line.baseline });
		byte = end->m_byte;
		top += line.height;
	}
	if (at != text.size())
		return false;
	if (text.empty())
		return true;

	std::vector<DWRITE_CLUSTER_METRICS> clusters(text.size());
	if (FAILED(m_native->GetClusterMetrics(clusters.data(), static_cast<UINT32>(text.size()), &count)) || count > text.size())
		return false;
	m_clusters.reserve(count);
	float advance = 0;
	at = 0;
	byte = 0;
	for (UINT32 i = 0; i < count; ++i) {
		const auto& cluster = clusters[i];
		at += cluster.length;
		if (!cluster.length || at > text.size() || !std::isfinite(cluster.width))
			return false;
		advance += cluster.width;
		const auto end = m_units.from_utf16(at);
		// never expose a stop inside a surrogate pair or CRLF
		if (!end || (at < text.size() && text[at - 1] == L'\r' && text[at] == L'\n'))
			continue;
		m_clusters.push_back({ byte, end->m_byte, advance, cluster.isRightToLeft != 0, cluster.isNewline != 0 });
		advance = 0;
		byte = end->m_byte;
	}
	return at == text.size();
}

c_text_layout::c_text_layout(std::string_view text) : m_layout(std::make_unique<s_layout>(text)) {}
c_text_layout::~c_text_layout() = default;

std::unique_ptr<c_text_layout> c_text_layout::create(std::string_view text, const s_text_layout_options& options) noexcept {
	if (text.size() > 65535 || !valid_name(options.m_family, 255) || !valid_name(options.m_locale, LOCALE_NAME_MAX_LENGTH - 1) ||
		!(options.m_size >= 1 && options.m_size <= 512) || !(options.m_wrap_width >= 0 && options.m_wrap_width <= max_extent))
		return nullptr;
	try {
		auto layout = std::unique_ptr<c_text_layout>(new c_text_layout(text));
		if (!layout->m_layout->shape(options))
			return nullptr;
		return layout;
	} catch (const std::bad_alloc&) {
		return nullptr;
	}
}

float c_text_layout::width() const noexcept { return m_layout->m_width; }
float c_text_layout::height() const noexcept { return m_layout->m_height; }
const std::vector<s_text_line>& c_text_layout::lines() const noexcept { return m_layout->m_lines; }
const std::vector<s_text_cluster>& c_text_layout::clusters() const noexcept { return m_layout->m_clusters; }
const std::vector<s_text_run>& c_text_layout::runs() const noexcept { return m_layout->m_runs; }

std::optional<c_text_layout::s_layout::s_edge> c_text_layout::s_layout::edge(size_t byte, text_affinity affinity) const noexcept {
	const auto pos = m_units.from_byte(byte);
	if (!pos || (affinity != text_affinity::leading && affinity != text_affinity::trailing))
		return std::nullopt;
	const auto next = std::lower_bound(m_clusters.begin(), m_clusters.end(), byte,
		[](const s_text_cluster& cluster, size_t offset) { return cluster.m_begin < offset; });
	if (byte != (next == m_clusters.end() ? m_lines.back().m_end : next->m_begin))
		return std::nullopt;
	const bool trailing = next != m_clusters.begin() && !(next - 1)->m_newline &&
		(affinity == text_affinity::trailing || next == m_clusters.end());
	return s_edge{ pos->m_utf16, trailing };
}

std::optional<s_text_caret> c_text_layout::s_layout::caret(s_edge at) const noexcept {
	const auto& last = m_lines.back();
	if (last.m_begin == last.m_end && at.m_utf16 == m_units.utf16().size()) {
		const auto align = m_native->GetTextAlignment();
		const bool rtl = m_native->GetReadingDirection() == DWRITE_READING_DIRECTION_RIGHT_TO_LEFT;
		const float x = align == DWRITE_TEXT_ALIGNMENT_CENTER ? m_width * 0.5f :
			(rtl == (align == DWRITE_TEXT_ALIGNMENT_LEADING) ? m_width : 0.f);
		return s_text_caret{ x, last.m_top, last.m_height };
	}

	DWRITE_HIT_TEST_METRICS hit{};
	float x, y;
	if (FAILED(m_native->HitTestTextPosition(at.m_utf16 - (at.m_trailing ? 1 : 0), at.m_trailing, &x, &y, &hit)) ||
		!std::isfinite(x) || !std::isfinite(y) || !(hit.height > 0 && hit.height <= max_extent))
		return std::nullopt;
	return s_text_caret{ x, y, hit.height };
}

std::optional<s_text_caret> c_text_layout::caret(size_t byte, text_affinity affinity) const noexcept {
	const auto at = m_layout->edge(byte, affinity);
	return at ? m_layout->caret(*at) : std::nullopt;
}

std::optional<s_text_hit> c_text_layout::hit_test(float x, float y) const noexcept {
	if (!std::isfinite(x) || !std::isfinite(y))
		return std::nullopt;
	const auto& last = lines().back();
	if (clusters().empty() || (last.m_begin == last.m_end && y >= last.m_top))
		return s_text_hit{ last.m_begin, text_affinity::leading };

	DWRITE_HIT_TEST_METRICS hit{};
	BOOL trailing, inside;
	if (FAILED(m_layout->m_native->HitTestPoint(x, y, &trailing, &inside, &hit)))
		return std::nullopt;
	const auto& units = m_layout->m_units;
	auto start = units.from_utf16(hit.textPosition);
	if (!start && hit.textPosition && hit.textPosition < units.utf16().size())
		start = units.from_utf16(hit.textPosition - 1);
	if (!start)
		return std::nullopt;
	const auto cluster = std::upper_bound(clusters().begin(), clusters().end(), start->m_byte,
		[](size_t offset, const s_text_cluster& item) { return offset < item.m_end; });
	if (cluster == clusters().end())
		return s_text_hit{ clusters().back().m_end, text_affinity::trailing };
	if (cluster->m_newline)
		return s_text_hit{ cluster->m_begin, text_affinity::leading };

	// a hit region can be smaller than a shaped cluster
	const auto end = units.from_utf16(size_t(hit.textPosition) + hit.length);
	if (!end || start->m_byte != cluster->m_begin || end->m_byte != cluster->m_end) {
		const auto a = caret(cluster->m_begin);
		const auto b = caret(cluster->m_end, text_affinity::trailing);
		if (!a || !b)
			return std::nullopt;
		trailing = std::abs(x - a->m_x) > std::abs(x - b->m_x);
	}
	if (trailing)
		return s_text_hit{ cluster->m_end, text_affinity::trailing };
	return s_text_hit{ cluster->m_begin, text_affinity::leading };
}

bool c_text_layout::selection_rects(size_t begin, size_t end, std::vector<s_rectf>& out) const noexcept {
	out.clear();
	const auto first = m_layout->edge(begin);
	const auto last = m_layout->edge(end);
	if (!first || !last || begin > end)
		return false;
	if (begin == end)
		return true;

	try {
		std::array<DWRITE_HIT_TEST_METRICS, 8> local{};
		auto* hits = local.data();
		UINT32 capacity = static_cast<UINT32>(local.size()), count = 0;
		const auto query = [&] {
			return m_layout->m_native->HitTestTextRange(first->m_utf16, last->m_utf16 - first->m_utf16,
				0, 0, hits, capacity, &count);
		};
		auto hr = query();
		std::vector<DWRITE_HIT_TEST_METRICS> storage;
		if (hr == HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER) && count > capacity && count <= 65535) {
			capacity = count;
			storage.resize(capacity);
			hits = storage.data();
			hr = query();
		}
		if (FAILED(hr) || count > capacity)
			return false;
		out.reserve(count);
		for (UINT32 i = 0; i < count; ++i) {
			const auto& hit = hits[i];
			if (!std::isfinite(hit.left) || !std::isfinite(hit.top) || !(hit.width >= 0 && hit.width <= max_extent) ||
				!(hit.height > 0 && hit.height <= max_extent)) {
				out.clear();
				return false;
			}
			const auto rect = s_rectf::from_edges(hit.left, hit.top, hit.left + hit.width, hit.top + hit.height);
			if (rect.m_right > rect.m_left && rect.m_bottom > rect.m_top)
				out.push_back(rect);
		}
		return true;
	} catch (const std::bad_alloc&) {
		out.clear();
		return false;
	}
}

bool c_text_layout::s_layout::visual_line(size_t index) {
	if (m_visual.empty())
		m_visual.resize(m_lines.size());
	if (!m_visual[index].empty())
		return true;

	const auto& line = m_lines[index];
	auto cluster = std::lower_bound(m_clusters.begin(), m_clusters.end(), line.m_begin,
		[](const s_text_cluster& item, uint32_t offset) { return item.m_begin < offset; });
	std::vector<s_stop> stops;
	stops.reserve(line.m_end - line.m_begin + 1);
	const auto add = [&](uint32_t byte, text_affinity affinity) {
		const auto pos = m_units.from_byte(byte);
		if (!pos)
			return false;
		const auto place = caret({ pos->m_utf16, affinity == text_affinity::trailing });
		if (!place)
			return false;
		// prefer leading where two edges at the same byte coincide
		if (!stops.empty() && stops.back().m_hit.m_byte == byte && stops.back().m_x == place->m_x)
			stops.pop_back();
		stops.push_back({ place->m_x, { byte, affinity } });
		return true;
	};
	if (line.m_begin == line.m_end && !add(line.m_begin, text_affinity::leading))
		return false;
	for (; cluster != m_clusters.end() && cluster->m_begin < line.m_end; ++cluster) {
		if (!add(cluster->m_begin, text_affinity::leading) ||
			(!cluster->m_newline && !add(cluster->m_end, text_affinity::trailing)))
			return false;
	}
	if (stops.empty())
		return false;
	std::sort(stops.begin(), stops.end());
	m_visual[index] = std::move(stops);
	return true;
}

std::optional<s_text_hit> c_text_layout::s_layout::move_visual(s_text_hit from, bool forward) noexcept {
	const auto at = edge(from.m_byte, from.m_affinity);
	if (!at)
		return std::nullopt;
	const auto place = caret(*at);
	if (!place)
		return std::nullopt;
	const auto byte = from.m_byte - (at->m_trailing ? 1 : 0);
	const auto line = std::upper_bound(m_lines.begin(), m_lines.end(), byte,
		[](uint32_t offset, const s_text_line& item) { return offset < item.m_begin; });
	const size_t index = line - m_lines.begin() - 1;
	try {
		if (!visual_line(index))
			return std::nullopt;
		const auto& stops = m_visual[index];
		const auto it = std::lower_bound(stops.begin(), stops.end(), s_stop{ place->m_x, from });
		if (it == stops.end() || it->m_hit.m_byte != from.m_byte || it->m_x != place->m_x)
			return std::nullopt;
		if (forward) {
			if (it + 1 != stops.end())
				return (it + 1)->m_hit;
			if (index + 1 < m_lines.size() && visual_line(index + 1))
				return m_visual[index + 1].front().m_hit;
		} else {
			if (it != stops.begin())
				return (it - 1)->m_hit;
			if (index && visual_line(index - 1))
				return m_visual[index - 1].back().m_hit;
		}
	} catch (const std::bad_alloc&) {
		return std::nullopt;
	}
	return std::nullopt;
}

std::optional<s_text_hit> c_text_layout::previous_visual(s_text_hit from) const noexcept {
	return m_layout->move_visual(from, false);
}

std::optional<s_text_hit> c_text_layout::next_visual(s_text_hit from) const noexcept {
	return m_layout->move_visual(from, true);
}

bool c_text_layout::s_layout::rasterize(s_text_bitmap& out, float scale) const {
	if (!(scale >= 1.f / 16 && scale <= 16) || m_width * scale > max_side || m_height * scale > max_side)
		return false;

	const DWRITE_MATRIX transform{ scale, 0, 0, scale, 0, 0 };
	RECT box{ 0, 0, (std::max)(1L, static_cast<LONG>(std::ceil(m_width * scale))), static_cast<LONG>(std::ceil(m_height * scale)) };
	std::vector<s_mask> masks;
	size_t remaining = 32 * 1024 * 1024; // overlapping masks can cost more than the output
	for (size_t i = 0; i < m_runs.size(); ++i) {
		const auto& run = m_runs[i];
		if (run.m_size * scale > 1024)
			return false;
		const DWRITE_GLYPH_RUN glyphs{ m_faces[run.m_face].Get(), run.m_size, static_cast<UINT32>(run.m_glyphs.size()),
			run.m_glyphs.data(), run.m_advances.data(), m_offsets[i].empty() ? nullptr : m_offsets[i].data(), FALSE, run.m_bidi_level };
		ComPtr<IDWriteGlyphRunAnalysis> analysis;
		RECT rect{};
		if (FAILED(m_factory->CreateGlyphRunAnalysis(&glyphs, &transform, DWRITE_RENDERING_MODE_NATURAL_SYMMETRIC,
			DWRITE_MEASURING_MODE_NATURAL, DWRITE_GRID_FIT_MODE_ENABLED, DWRITE_TEXT_ANTIALIAS_MODE_GRAYSCALE,
			run.m_x, run.m_baseline, &analysis)) || !analysis || FAILED(analysis->GetAlphaTextureBounds(DWRITE_TEXTURE_ALIASED_1x1, &rect)))
			return false;
		if (rect.left >= rect.right || rect.top >= rect.bottom)
			continue;
		box.left = (std::min)(box.left, rect.left);
		box.top = (std::min)(box.top, rect.top);
		box.right = (std::max)(box.right, rect.right);
		box.bottom = (std::max)(box.bottom, rect.bottom);
		if (int64_t(box.right) - box.left > max_side || int64_t(box.bottom) - box.top > max_side)
			return false;
		const auto area = static_cast<UINT32>((rect.right - rect.left) * (rect.bottom - rect.top));
		if (area > remaining)
			return false;
		remaining -= area;
		auto& mask = masks.emplace_back();
		mask.m_bounds = rect;
		mask.m_alpha.resize(area);
		if (FAILED(analysis->CreateAlphaTexture(DWRITE_TEXTURE_ALIASED_1x1, &rect, mask.m_alpha.data(), area)))
			return false;
	}

	s_text_bitmap bitmap;
	bitmap.m_left = box.left;
	bitmap.m_top = box.top;
	bitmap.m_width = box.right - box.left;
	bitmap.m_height = box.bottom - box.top;
	bitmap.m_rgba.resize(size_t(bitmap.m_width) * bitmap.m_height * 4, 255);
	for (size_t i = 3; i < bitmap.m_rgba.size(); i += 4)
		bitmap.m_rgba[i] = 0;
	for (const auto& mask : masks)
		composite(mask, bitmap);
	out = std::move(bitmap);
	return true;
}

bool c_text_layout::rasterize(s_text_bitmap& out, float scale) const noexcept {
	out = {};
	try {
		return m_layout->rasterize(out, scale);
	} catch (const std::bad_alloc&) {
		return false;
	}
}
