#include "../flashgui/text_units.h"
#include "../flashgui/ui_edit.h"
#include "ui_fixture.h"
#include <flashgui/text_layout.h>
#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <limits>

namespace {
	using namespace fgui;
	using namespace fgui::detail;

	struct s_position {
		size_t m_byte, m_utf16;
	};

	// expected positions include the end. everything strictly between two of them must fail, not round
	void check_units(std::string_view bytes, std::wstring_view wide, std::initializer_list<s_position> expected) {
		const c_text_units units(bytes);
		FGUI_CHECK(units.utf16() == wide);
		size_t scalar = 0;
		s_position last{};
		for (const auto& pos : expected) {
			for (const auto& found : { units.from_byte(pos.m_byte), units.from_utf16(pos.m_utf16), units.from_scalar(scalar) }) {
				FGUI_CHECK(found && found->m_byte == pos.m_byte && found->m_utf16 == pos.m_utf16 && found->m_scalar == scalar);
			}
			if (scalar) {
				FGUI_CHECK(next_unit(bytes, last.m_byte) == pos.m_byte);
				FGUI_CHECK(previous_unit(bytes, pos.m_byte) == last.m_byte);
			}
			for (size_t i = last.m_byte + 1; i < pos.m_byte; ++i)
				FGUI_CHECK(!units.from_byte(i));
			for (size_t i = last.m_utf16 + 1; i < pos.m_utf16; ++i)
				FGUI_CHECK(!units.from_utf16(i));
			last = pos;
			++scalar;
		}
		FGUI_CHECK(last.m_byte == bytes.size() && last.m_utf16 == wide.size());
		FGUI_CHECK(!units.from_byte(bytes.size() + 1) && !units.from_utf16(wide.size() + 1) && !units.from_scalar(scalar));
	}
}

FGUI_TEST(text_units_boundaries) {
	check_units({}, {}, { { 0, 0 } });
	check_units(std::string_view("A\0\t\r\n", 5), std::wstring_view(L"A\0\t\r\n", 5), { { 0, 0 }, { 1, 1 }, { 2, 2 }, { 3, 3 }, { 4, 4 }, { 5, 5 } });
	check_units("caf\xc3\xa9", L"caf\u00e9", { { 0, 0 }, { 1, 1 }, { 2, 2 }, { 3, 3 }, { 5, 4 } });
	check_units("\xe0\xa0\x80\xed\x9f\xbf\xee\x80\x80\xef\xbf\xbf", L"\u0800\ud7ff\ue000\uffff", { { 0, 0 }, { 3, 1 }, { 6, 2 }, { 9, 3 }, { 12, 4 } });
	check_units("\xf0\x90\x80\x80\xf4\x8f\xbf\xbf", L"\U00010000\U0010ffff", { { 0, 0 }, { 4, 2 }, { 8, 4 } });
}

FGUI_TEST(text_units_mixed) {
	// logical order. the accent and the joiner have scalar boundaries, not necessarily caret stops
	check_units("e\u0301\u4e2d\u0645\u0631A\u05d0", L"e\u0301\u4e2d\u0645\u0631A\u05d0",
		{ { 0, 0 }, { 1, 1 }, { 3, 2 }, { 6, 3 }, { 8, 4 }, { 10, 5 }, { 11, 6 }, { 13, 7 } });
	check_units("A\U0001f469\u200d\U0001f4bbB", L"A\U0001f469\u200d\U0001f4bbB", { { 0, 0 }, { 1, 1 }, { 5, 3 }, { 8, 4 }, { 12, 6 }, { 13, 7 } });
}

FGUI_TEST(text_units_malformed) {
	check_units("\xc2", L"\ufffd", { { 0, 0 }, { 1, 1 } });
	check_units("\xe0\xa0", L"\ufffd", { { 0, 0 }, { 2, 1 } });
	check_units("\xf4\x8f\xbf", L"\ufffd", { { 0, 0 }, { 3, 1 } });
	check_units("\xe1\x80Z\x80\xff", L"\ufffdZ\ufffd\ufffd", { { 0, 0 }, { 2, 1 }, { 3, 2 }, { 4, 3 }, { 5, 4 } });
	check_units("\xf0\x90\x80\xc3\xa9\xef\xbf\xbd", L"\ufffd\u00e9\ufffd", { { 0, 0 }, { 3, 1 }, { 5, 2 }, { 8, 3 } });
	check_units("\xc0\x8a", L"\ufffd\ufffd", { { 0, 0 }, { 1, 1 }, { 2, 2 } });
	for (const auto invalid : { "\xed\xa0\x80", "\xe0\x9f\xbf" })
		check_units(invalid, L"\ufffd\ufffd\ufffd", { { 0, 0 }, { 1, 1 }, { 2, 2 }, { 3, 3 } });
	for (const auto invalid : { "\xf0\x8f\xbf\xbf", "\xf4\x90\x80\x80", "\xf5\x80\x80\x80" })
		check_units(invalid, L"\ufffd\ufffd\ufffd\ufffd", { { 0, 0 }, { 1, 1 }, { 2, 2 }, { 3, 3 }, { 4, 4 } });
}

FGUI_TEST(text_units_indices) {
	std::string bytes = "\U0001f600";
	const c_text_units units(bytes);
	bytes.assign("test");
	FGUI_CHECK(!units.from_byte(1) && !units.from_utf16(1) && !units.from_scalar(2));
	FGUI_CHECK(units.utf16() == L"\U0001f600");
	for (size_t at : { SIZE_MAX, static_cast<size_t>(UINT32_MAX) + 1 })
		FGUI_CHECK(!units.from_byte(at) && !units.from_utf16(at) && !units.from_scalar(at));
}

FGUI_TEST(text_units_consumption) {
	constexpr std::string_view bytes = "A\xe1\x80Z\xed\xa0\x80\xc3\xa9\xf0\x90\x80\x80\xf4\x8f\xbf";
	constexpr std::string_view visible = "A?Z???\u00e9??";
	size_t at = 0;
	for (size_t end : { 1, 3, 4, 5, 6, 7, 9, 13, 16 }) {
		FGUI_CHECK(next_unit(bytes, at) == end && previous_unit(bytes, end) == at);
		at = end;
	}
	fgui::tests::c_ui_fixture fixture;
	auto& renderer = *fixture.m_renderer;
	const auto font = renderer.get_font(L"Verdana", 16);
	FGUI_CHECK(font && renderer.measure_text(bytes, font).x == renderer.measure_text(visible, font).x);
	renderer.begin_frame();
	renderer.draw_text(bytes, { 0, 0 }, font, { 1, 1, 1, 1 });
	renderer.end_frame();
	FGUI_CHECK(fixture.m_backend->m_list.instances.size() == 9);
	const c_text_units units(bytes);
	const auto end = units.from_byte(at);
	FGUI_CHECK(end && end->m_scalar == 9 && end->m_utf16 == 10);
}

namespace {
	// sample just inside each edge: exactly on it another bidi run can share the point
	void check_edges(const c_text_layout& layout, const s_text_cluster& cluster) {
		const auto a = layout.caret(cluster.m_begin);
		const auto b = layout.caret(cluster.m_end, text_affinity::trailing);
		FGUI_CHECK(a && b && a->m_top == b->m_top && a->m_height > 0);
		FGUI_CHECK(cluster.m_rtl ? a->m_x > b->m_x : a->m_x < b->m_x);
		for (bool trailing : { false, true }) {
			const auto& edge = trailing ? *b : *a;
			const float x = edge.m_x + (trailing ? a->m_x - b->m_x : b->m_x - a->m_x) * 0.1f;
			const auto hit = layout.hit_test(x, edge.m_top + edge.m_height * 0.5f);
			FGUI_CHECK(hit && hit->m_byte == (trailing ? cluster.m_end : cluster.m_begin));
			const auto back = layout.caret(hit->m_byte, hit->m_affinity);
			FGUI_CHECK(back && back->m_x == edge.m_x && back->m_top == edge.m_top);
		}
	}

	bool has_ink(const c_text_layout& layout, const s_text_bitmap& bitmap, float scale, uint32_t begin, uint32_t end) {
		const auto a = layout.caret(begin);
		const auto b = layout.caret(end, text_affinity::trailing);
		FGUI_CHECK(a && b && a->m_top == b->m_top);
		const float left = (std::min)(a->m_x, b->m_x);
		const float right = (std::max)(a->m_x, b->m_x);
		// ignore edge pixels where a neighboring run can overhang
		const float inset = (right - left) * 0.15f;
		FGUI_CHECK(bitmap.m_rgba.size() == size_t(bitmap.m_width) * bitmap.m_height * 4);
		for (uint32_t row = 0; row < bitmap.m_height; ++row) {
			const float y = (bitmap.m_top + 0.5f + static_cast<float>(row)) / scale;
			if (y < a->m_top + a->m_height * 0.15f || y >= a->m_top + a->m_height * 0.85f)
				continue;
			for (uint32_t col = 0; col < bitmap.m_width; ++col) {
				const float x = (bitmap.m_left + 0.5f + static_cast<float>(col)) / scale;
				if (x > left + inset && x < right - inset && bitmap.m_rgba[(size_t(row) * bitmap.m_width + col) * 4 + 3])
					return true;
			}
		}
		return false;
	}
}

FGUI_TEST(text_layout_bidi) {
	const auto layout = c_text_layout::create("A\u05d0\u05d1B");
	FGUI_CHECK(layout && layout->clusters().size() == 4 && layout->runs().size() >= 3);
	FGUI_CHECK(layout->clusters()[1].m_rtl && layout->clusters()[2].m_rtl);
	for (const auto& cluster : layout->clusters())
		check_edges(*layout, cluster);
	const auto left = layout->caret(1, text_affinity::trailing);
	const auto right = layout->caret(1);
	FGUI_CHECK(left && right && left->m_x < right->m_x);
	bool rtl = false;
	for (const auto& run : layout->runs()) {
		FGUI_CHECK(!run.m_glyphs.empty() && run.m_glyphs.size() == run.m_advances.size());
		if (run.m_bidi_level & 1) {
			rtl = true;
			FGUI_CHECK(run.m_begin == 1 && run.m_end == 5 && run.m_glyphs.size() == 2);
			FGUI_CHECK(std::abs(run.m_x - right->m_x) < 0.01f);
		}
	}
	FGUI_CHECK(rtl);
}

FGUI_TEST(text_layout_clusters) {
	std::string text = "e\u0301\U0001f600\xe1\x80Z";
	const auto layout = c_text_layout::create(text);
	text.clear();
	FGUI_CHECK(layout && layout->clusters().size() == 4);
	const auto& clusters = layout->clusters();
	FGUI_CHECK(clusters[0].m_end == 3 && clusters[1].m_end == 7 && clusters[2].m_end == 9 && clusters[3].m_end == 10);
	for (size_t i : { 1, 2, 4, 5, 6, 8, 11 })
		FGUI_CHECK(!layout->caret(i) && !layout->caret(i, text_affinity::trailing));
	FGUI_CHECK(!layout->caret(SIZE_MAX));
	for (const auto& cluster : clusters)
		check_edges(*layout, cluster);
	const auto replacement = c_text_layout::create("e\u0301\U0001f600\ufffdZ");
	FGUI_CHECK(replacement && replacement->width() == layout->width());
	const auto missing = c_text_layout::create("A\U0010fffdB");
	FGUI_CHECK(missing && missing->caret(1) && !missing->caret(3) && missing->caret(5));
	const auto terminal = c_text_layout::create("e\u0301");
	FGUI_CHECK(terminal && terminal->clusters().size() == 1);
	for (auto affinity : { text_affinity::leading, text_affinity::trailing }) {
		FGUI_CHECK(!terminal->caret(1, affinity));
		FGUI_CHECK(terminal->caret(3, affinity));
	}
}

FGUI_TEST(text_layout_lines) {
	const auto layout = c_text_layout::create("A\r\nB\n");
	FGUI_CHECK(layout && layout->lines().size() == 3 && !layout->caret(2));
	const auto& lines = layout->lines();
	FGUI_CHECK(lines[0].m_end == 3 && lines[1].m_begin == 3 && lines[1].m_end == 5);
	FGUI_CHECK(lines[2].m_begin == 5 && lines[2].m_end == 5 && lines[2].m_top > lines[1].m_top);
	for (const auto& line : lines) {
		FGUI_CHECK(line.m_baseline > 0 && line.m_baseline <= line.m_height);
		const auto caret = layout->caret(line.m_begin);
		const auto previous = layout->caret(line.m_begin, text_affinity::trailing);
		FGUI_CHECK(caret && previous && caret->m_top == line.m_top && previous->m_top == line.m_top);
		const auto hit = layout->hit_test(0.f, line.m_top + line.m_height * 0.5f);
		FGUI_CHECK(hit && hit->m_byte == line.m_begin);
	}
	const auto empty = c_text_layout::create({});
	FGUI_CHECK(empty && empty->width() == 0 && empty->height() > 0);
	const auto terminal = c_text_layout::create("\r\n");
	FGUI_CHECK(terminal && terminal->lines().size() == 2);
	for (auto affinity : { text_affinity::leading, text_affinity::trailing }) {
		FGUI_CHECK(!terminal->caret(1, affinity));
		const auto end = terminal->caret(2, affinity);
		FGUI_CHECK(end && end->m_top == terminal->lines().back().m_top);
		FGUI_CHECK(empty->caret(0, affinity));
	}
	const auto hit = empty->hit_test(50, -1);
	FGUI_CHECK(hit && hit->m_byte == 0);
	s_text_bitmap blank;
	FGUI_CHECK(empty->rasterize(blank) && blank.m_width == 1 && blank.m_height > 0);
	for (size_t i = 3; i < blank.m_rgba.size(); i += 4)
		FGUI_CHECK(!blank.m_rgba[i]);
}

FGUI_TEST(text_layout_wrap) {
	s_text_layout_options options;
	options.m_wrap_width = 80;
	options.m_alignment = text_alignment::center;
	const auto layout = c_text_layout::create("word word word word", options);
	FGUI_CHECK(layout && layout->lines().size() > 1 && layout->width() == 80);
	const auto at = layout->lines()[1].m_begin;
	const auto first = layout->caret(at, text_affinity::trailing);
	const auto second = layout->caret(at);
	FGUI_CHECK(first && second && first->m_top < second->m_top && second->m_x > 0);
	const auto& clusters = layout->clusters();
	const auto start = std::find_if(clusters.begin(), clusters.end(), [at](const s_text_cluster& c) { return c.m_begin == at; });
	FGUI_CHECK(start != clusters.end());
	check_edges(*layout, *start);

	// a visible wrap boundary avoids the ambiguity of trailing spaces
	const auto wrapped = c_text_layout::create("word-word-word-word", options);
	FGUI_CHECK(wrapped && wrapped->lines().size() > 1);
	const auto& lines = wrapped->lines();
	const auto edge = lines[0].m_end;
	FGUI_CHECK(edge > 0 && edge == lines[1].m_begin);
	const auto before = wrapped->caret(edge, text_affinity::trailing);
	const auto after = wrapped->caret(edge);
	FGUI_CHECK(before && after && before->m_top == lines[0].m_top && after->m_top == lines[1].m_top);
	const auto& visible = wrapped->clusters();
	const auto last = std::find_if(visible.begin(), visible.end(), [edge](const s_text_cluster& c) { return c.m_end == edge; });
	FGUI_CHECK(last != visible.end());
	check_edges(*wrapped, *last);
	for (float scale : { 1.f, 1.5f, 2.f }) {
		s_text_bitmap bitmap;
		FGUI_CHECK(wrapped->rasterize(bitmap, scale));
		for (const auto& line : lines) {
			const auto left = wrapped->caret(line.m_begin);
			const auto right = wrapped->caret(line.m_end, text_affinity::trailing);
			FGUI_CHECK(left && right && std::abs(left->m_x + right->m_x - wrapped->width()) < 0.1f);
			FGUI_CHECK(has_ink(*wrapped, bitmap, scale, line.m_begin, line.m_end));
		}
	}
	options.m_locale = L"ar-SA";
	options.m_rtl = true;
	options.m_alignment = text_alignment::leading;
	const auto arabic = c_text_layout::create("\u0633\u0644\u0627\u0645", options);
	FGUI_CHECK(arabic && arabic->caret(0) && std::abs(arabic->caret(0)->m_x - 80.f) < 0.01f);
	FGUI_CHECK(!arabic->clusters().empty());
	check_edges(*arabic, arabic->clusters().front());
}

namespace {
	void check_selection(const c_text_layout& layout, size_t begin, size_t end) {
		std::vector<s_rectf> rects;
		FGUI_CHECK(layout.selection_rects(begin, end, rects));
		for (const auto& rect : rects)
			FGUI_CHECK(!rect.empty());
		for (const auto& cluster : layout.clusters()) {
			if (cluster.m_newline || !cluster.m_width)
				continue;
			const auto a = layout.caret(cluster.m_begin);
			const auto b = layout.caret(cluster.m_end, text_affinity::trailing);
			FGUI_CHECK(a && b && a->m_top == b->m_top);
			const bool selected = cluster.m_begin >= begin && cluster.m_end <= end;
			for (float t : { 0.05f, 0.5f, 0.95f }) {
				const s_pointf point{ a->m_x + t * (b->m_x - a->m_x), a->m_top + a->m_height * 0.5f };
				const auto count = std::count_if(rects.begin(), rects.end(), [&](const s_rectf& r) { return r.contains(point); });
				FGUI_CHECK(count == (selected ? 1 : 0));
			}
		}
	}

	void check_visual(const c_text_layout& layout, std::initializer_list<s_text_hit> order) {
		const auto first = order.begin();
		FGUI_CHECK(!layout.previous_visual(*first));
		FGUI_CHECK(!layout.next_visual(*(order.end() - 1)));
		for (auto it = first + 1; it != order.end(); ++it) {
			const auto& before = *(it - 1);
			const auto next = layout.next_visual(before);
			const auto previous = layout.previous_visual(*it);
			FGUI_CHECK(next && next->m_byte == it->m_byte && next->m_affinity == it->m_affinity);
			FGUI_CHECK(previous && previous->m_byte == before.m_byte && previous->m_affinity == before.m_affinity);
			const auto a = layout.caret(previous->m_byte, previous->m_affinity);
			const auto b = layout.caret(next->m_byte, next->m_affinity);
			FGUI_CHECK(a && b && (a->m_top < b->m_top || (a->m_top == b->m_top && a->m_x <= b->m_x)));
		}
	}
}

FGUI_TEST(text_layout_selection) {
	const auto bidi = c_text_layout::create("A\u05d0\u05d1B");
	std::vector<s_rectf> rects;
	FGUI_CHECK(bidi && bidi->selection_rects(0, 3, rects) && rects.size() == 2);
	check_selection(*bidi, 0, 3);
	check_selection(*bidi, 3, 6);
	FGUI_CHECK(bidi->selection_rects(1, 1, rects) && rects.empty());
	FGUI_CHECK(!bidi->selection_rects(5, 3, rects) && rects.empty());
	FGUI_CHECK(!bidi->selection_rects(0, SIZE_MAX, rects) && rects.empty());

	const std::string text = "e\u0301\U0001f600\xe1\x80 \r\nB  ";
	const auto layout = c_text_layout::create(text);
	FGUI_CHECK(layout);
	for (size_t at : { 1, 2, 4, 5, 6, 8, 11, 16 }) {
		FGUI_CHECK(layout->selection_rects(7, 9, rects) && !rects.empty());
		FGUI_CHECK(!layout->selection_rects(0, at, rects) && rects.empty());
		FGUI_CHECK(!layout->selection_rects(at, at, rects));
		FGUI_CHECK(!layout->selection_rects(at, text.size(), rects));
	}
	check_selection(*layout, 0, 3);
	check_selection(*layout, 3, 7);
	check_selection(*layout, 7, 13);
	check_selection(*layout, 13, text.size());
	FGUI_CHECK(layout->selection_rects(10, 12, rects) && rects.empty());
	FGUI_CHECK(text == "e\u0301\U0001f600\xe1\x80 \r\nB  ");
	const auto empty = c_text_layout::create({});
	FGUI_CHECK(empty && empty->selection_rects(0, 0, rects) && rects.empty());
	FGUI_CHECK(!empty->selection_rects(0, 1, rects));

	s_text_layout_options options;
	options.m_alignment = text_alignment::center;
	options.m_wrap_width = 80;
	std::string words;
	for (int i = 0; i < 40; ++i)
		words += "word-";
	const auto wrapped = c_text_layout::create(words, options);
	FGUI_CHECK(wrapped && wrapped->lines().size() > 8);
	check_selection(*wrapped, 2, words.size() - 1);
	FGUI_CHECK(wrapped->selection_rects(0, words.size(), rects) && rects.size() == wrapped->lines().size());
	for (const auto& rect : rects) {
		FGUI_CHECK(std::abs(rect.m_left + rect.m_right - wrapped->width()) < 0.1f);
		FGUI_CHECK(std::abs(rect.height() - wrapped->lines().front().m_height) < 0.01);
	}
}

FGUI_TEST(text_layout_visual) {
	constexpr auto l = text_affinity::leading;
	constexpr auto t = text_affinity::trailing;
	const auto bidi = c_text_layout::create("A\u05d0\u05d1B");
	FGUI_CHECK(bidi);
	check_visual(*bidi, { { 0, l }, { 1, t }, { 5, t }, { 3, l }, { 1, l }, { 5, l }, { 6, t } });
	const auto edge = bidi->caret(3, t);
	FGUI_CHECK(edge);
	const auto clicked = bidi->hit_test(edge->m_x + 0.5f, edge->m_top + edge->m_height * 0.5f);
	FGUI_CHECK(clicked && clicked->m_byte == 3 && clicked->m_affinity == t);
	const auto from = *clicked;
	const auto next = bidi->next_visual(from);
	FGUI_CHECK(next && next->m_byte == 1 && next->m_affinity == l && from.m_byte == 3 && from.m_affinity == t);
	const auto previous = bidi->previous_visual(from);
	FGUI_CHECK(previous && previous->m_byte == 5 && previous->m_affinity == t);
	for (const auto bad : { s_text_hit{ 1, static_cast<text_affinity>(9) }, s_text_hit{ UINT32_MAX, t } })
		FGUI_CHECK(!bidi->next_visual(bad) && !bidi->previous_visual(bad));

	const auto mixed = c_text_layout::create("e\u0301\U0001f600\xe1\x80 \r\nB\n");
	FGUI_CHECK(mixed);
	check_visual(*mixed, { { 0, l }, { 3, l }, { 7, l }, { 9, l }, { 10, l }, { 12, l }, { 13, l }, { 14, l } });
	for (uint32_t at : { 1, 2, 4, 5, 6, 8, 11, 15 }) {
		for (auto affinity : { l, t })
			FGUI_CHECK(!mixed->next_visual({ at, affinity }) && !mixed->previous_visual({ at, affinity }));
	}
	const auto empty = c_text_layout::create({});
	FGUI_CHECK(empty && !empty->next_visual({ 0, t }) && !empty->previous_visual({ 0, l }));
	const auto terminal = c_text_layout::create("e\u0301");
	FGUI_CHECK(terminal && !terminal->next_visual({ 1, t }) && !terminal->previous_visual({ 1, l }));
	check_visual(*terminal, { { 0, l }, { 3, t } });
	const auto breaks = c_text_layout::create("\r\n\r\n");
	FGUI_CHECK(breaks && !breaks->next_visual({ 3, t }) && !breaks->previous_visual({ 3, l }));
	check_visual(*breaks, { { 0, l }, { 2, l }, { 4, l } });

	s_text_layout_options options;
	options.m_wrap_width = 80;
	const auto wrapped = c_text_layout::create("word-word-word-word", options);
	FGUI_CHECK(wrapped && wrapped->lines().size() > 1);
	for (size_t i = 1; i < wrapped->lines().size(); ++i) {
		const auto byte = wrapped->lines()[i].m_begin;
		const auto after = wrapped->next_visual({ byte, t });
		const auto before = wrapped->previous_visual({ byte, l });
		FGUI_CHECK(after && after->m_byte == byte && after->m_affinity == l);
		FGUI_CHECK(before && before->m_byte == byte && before->m_affinity == t);
	}

	// lam-alef can shape as one or two clusters depending on the resolved face
	s_text_layout_options arabic;
	arabic.m_rtl = true;
	arabic.m_locale = L"ar-SA";
	for (const auto family : { L"Segoe UI", L"Arial", L"Verdana" }) {
		arabic.m_family = family;
		const auto pair = c_text_layout::create("\u0644\u0627", arabic);
		FGUI_CHECK(pair && pair->lines().size() == 1 && !pair->runs().empty());
		for (const auto& run : pair->runs()) {
			FGUI_CHECK((run.m_bidi_level & 1) && !run.m_glyphs.empty());
			FGUI_CHECK(std::find(run.m_glyphs.begin(), run.m_glyphs.end(), 0) == run.m_glyphs.end());
		}
		const auto& clusters = pair->clusters();
		FGUI_CHECK(clusters.size() == 1 || clusters.size() == 2);
		FGUI_CHECK(clusters.front().m_begin == 0 && clusters.back().m_end == 4);
		for (const auto& cluster : clusters) {
			FGUI_CHECK(cluster.m_rtl && cluster.m_width > 0);
			check_edges(*pair, cluster);
		}
		check_selection(*pair, 0, 4);
		if (clusters.size() == 2) {
			FGUI_CHECK(clusters.front().m_end == 2 && clusters.back().m_begin == 2);
			check_visual(*pair, { { 4, t }, { 2, l }, { 0, l } });
			check_selection(*pair, 0, 2);
			check_selection(*pair, 2, 4);
		} else {
			check_visual(*pair, { { 4, t }, { 0, l } });
		}
		std::vector<s_rectf> rects;
		for (uint32_t at : { 1, 2, 3 }) {
			if (at == 2 && clusters.size() == 2)
				continue;
			for (auto affinity : { l, t }) {
				FGUI_CHECK(!pair->caret(at, affinity));
				FGUI_CHECK(!pair->next_visual({ at, affinity }) && !pair->previous_visual({ at, affinity }));
			}
			FGUI_CHECK(!pair->selection_rects(0, at, rects) && rects.empty());
			FGUI_CHECK(!pair->selection_rects(at, 4, rects) && rects.empty());
		}
	}
}

FGUI_TEST(text_layout_bitmap) {
	s_text_layout_options options;
	options.m_family = L"Verdana";
	options.m_size = 22;
	options.m_alignment = text_alignment::trailing;
	options.m_wrap_width = 280;
	const auto layout = c_text_layout::create("A\t\u4e2d\u0645\u0631\nB", options);
	FGUI_CHECK(layout && layout->lines().size() == 2 && layout->runs().size() >= 3);
	const auto& runs = layout->runs();
	FGUI_CHECK(std::any_of(runs.begin(), runs.end(), [](const s_text_run& run) { return run.m_face != 0; }));
	const float height = layout->height();
	for (float scale : { 1.f, 1.5f, 2.f }) {
		s_text_bitmap bitmap;
		FGUI_CHECK(layout->rasterize(bitmap, scale));
		FGUI_CHECK(bitmap.m_left <= 0 && bitmap.m_top <= 0);
		FGUI_CHECK(bitmap.m_width >= 280 * scale && bitmap.m_height >= height * scale);
		FGUI_CHECK(bitmap.m_rgba.size() == size_t(bitmap.m_width) * bitmap.m_height * 4);
		FGUI_CHECK(has_ink(*layout, bitmap, scale, 2, 5)); // CJK
		FGUI_CHECK(has_ink(*layout, bitmap, scale, 5, 9)); // Arabic
		bool first = false, second = false, fractional = false;
		for (size_t i = 0; i < bitmap.m_rgba.size(); i += 4) {
			const auto* pixel = bitmap.m_rgba.data() + i;
			FGUI_CHECK(pixel[0] == 255 && pixel[1] == 255 && pixel[2] == 255);
			if (!pixel[3])
				continue;
			const float x = (bitmap.m_left + static_cast<float>(i / 4 % bitmap.m_width)) / scale;
			const float y = (bitmap.m_top + static_cast<float>(i / 4 / bitmap.m_width)) / scale;
			fractional |= pixel[3] < 255;
			if (y < layout->lines()[1].m_top)
				first = true;
			else if (x > 255)
				second = true;
		}
		FGUI_CHECK(first && second && fractional && layout->height() == height);
	}
}

FGUI_TEST(text_layout_limits) {
	const float nan = std::numeric_limits<float>::quiet_NaN();
	const float inf = std::numeric_limits<float>::infinity();
	FGUI_CHECK(!c_text_layout::create(std::string(65536, 'a')));
	const auto layout = c_text_layout::create("Hello");
	FGUI_CHECK(layout && !layout->hit_test(nan, 0) && !layout->hit_test(0, inf));
	s_text_bitmap bitmap;
	for (float bad : { -1.f, 0.f, nan, inf, 1.e20f }) {
		s_text_layout_options options;
		options.m_size = bad;
		FGUI_CHECK(!c_text_layout::create("A", options));
		FGUI_CHECK(layout->rasterize(bitmap) && !bitmap.m_rgba.empty());
		FGUI_CHECK(!layout->rasterize(bitmap, bad));
		FGUI_CHECK(bitmap.m_rgba.empty() && !bitmap.m_width && !bitmap.m_height && !bitmap.m_left && !bitmap.m_top);
	}
	s_text_layout_options options;
	options.m_wrap_width = nan;
	FGUI_CHECK(!c_text_layout::create("A", options));
	options.m_wrap_width = 0;
	options.m_locale = std::wstring_view(L"en\0US", 5);
	FGUI_CHECK(!c_text_layout::create("A", options));
	options = {};
	options.m_size = 128;
	const auto large = c_text_layout::create("A", options);
	FGUI_CHECK(large && !large->rasterize(bitmap, 9) && bitmap.m_rgba.empty());
	options.m_wrap_width = 4096;
	const auto wide = c_text_layout::create("A", options);
	FGUI_CHECK(wide && layout->rasterize(bitmap) && !wide->rasterize(bitmap, 2.f) && bitmap.m_rgba.empty());
}
