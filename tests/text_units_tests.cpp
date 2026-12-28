#include "../flashgui/text_units.h"
#include "../flashgui/ui_edit.h"
#include "ui_fixture.h"
#include <initializer_list>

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
