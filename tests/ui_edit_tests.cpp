#include "ui_fixture.h"
#include "hosted_dx12_cases.h"
#include "../flashgui/ui_values.h"

#include <algorithm>
#include <climits>
#include <crtdbg.h>
#include <cstdio>
#include <cstring>
#include <string>

// texts and numbers that are typed. the clipboard is always the one of these tests, never that of the user
namespace {
	using namespace fgui;
	using namespace fgui::tests;

	constexpr uint32_t text_quad = 5; // s_shape_instance::shape_type
	constexpr s_pointf nowhere(780.f, 590.f);

	bool near_to(double a, double b, double tolerance = 0.02) { return std::abs(a - b) <= tolerance; }

	uint32_t next_random(uint32_t& seed) {
		seed ^= seed << 13;
		seed ^= seed >> 17;
		return seed ^= seed << 5;
	}

	size_t heap_uses = 0; // counted in a debug build only
#ifdef _DEBUG
	int count_heap(int type, void*, size_t, int, long, const unsigned char*, int) {
		heap_uses += type != _HOOK_FREE;
		return TRUE;
	}
	struct s_heap_count {
		_CRT_ALLOC_HOOK m_before = _CrtSetAllocHook(count_heap);
		~s_heap_count() { _CrtSetAllocHook(m_before); }
	};
#else
	struct s_heap_count {
		~s_heap_count() {}
	};
#endif

	struct s_clipboard {
		std::string m_text;
		bool m_works = true;
		int m_reads = 0, m_writes = 0;

		s_ui_config config() {
			s_ui_config config;
			config.m_get_clipboard = [](std::string& text, void* user) {
				auto& self = *static_cast<s_clipboard*>(user);
				++self.m_reads;
				text += self.m_text;
				return self.m_works;
			};
			config.m_set_clipboard = [](std::string_view text, void* user) {
				auto& self = *static_cast<s_clipboard*>(user);
				++self.m_writes;
				if (self.m_works)
					self.m_text = text;
				return self.m_works;
			};
			config.m_clipboard_user = user();
			return config;
		}
		void* user() { return this; }
	};

	// one window and what happens in it
	struct s_stage {
		s_clipboard m_clipboard;
		c_ui_fixture m_fixture;
		c_ui_context& m_ui = m_fixture.m_ui;
		s_ui_state& m_state = s_ui_access::state(m_ui);
		s_rectf m_bounds = s_rectf::from_edges(100.f, 60.f, 500.f, 560.f);

		explicit s_stage(float scale = 1.f) : m_fixture(scale, m_clipboard.config()) {}

		template <typename fn>
		void show(fn&& content) {
			s_ui_window_desc desc;
			desc.m_placement = &m_bounds;
			if (auto opened = m_ui.window("w", "Window", desc))
				content();
		}

		void type(std::string_view ascii) {
			for (const char c : ascii)
				m_fixture.m_input.add_text(static_cast<wchar_t>(c));
		}
		const s_ui_edit* edit() const {
			for (const auto& edit : m_state.m_edit.m_edits)
				if (edit.m_id && edit.m_id == m_state.m_exclusive.m_id)
					return &edit;
			return nullptr;
		}
		std::string_view selected() const { return edit() ? edit()->m_line.selected() : std::string_view(); }
		s_pointf box(size_t index = 0) const { return m_fixture.middle(ui_part::field, index); }

		// in the first field, whose text is known from learn
		s_pointf before(size_t byte) const {
			const auto& bounds = m_fixture.part(ui_part::field).m_bounds;
			return { bounds.m_left + m_ui.metrics().m_control_padding + m_widths[byte], m_fixture.middle(bounds).m_y };
		}
		void learn(std::string_view text) {
			m_widths.assign(text.size() + 1, 0.f);
			m_fixture.frame([&] {
				show([&] {
					for (size_t i = 1; i <= text.size(); ++i)
						m_widths[i] = m_ui.measure(text.substr(0, i)).m_x;
				});
			});
		}
		std::vector<float> m_widths;
	};

	// glyphs with their middle in these bounds
	size_t glyphs(const c_ui_fixture& fixture, const s_rectf& bounds) {
		size_t count = 0;
		for (const auto& shape : fixture.m_backend->m_list.instances)
			count += shape.shape_type == text_quad && bounds.contains({ shape.pos.x + shape.size.x * 0.5f, shape.pos.y + shape.size.y * 0.5f });
		return count;
	}

	// quads of this color, for the caret and the selection
	std::vector<s_shape_instance> quads(const c_ui_fixture& fixture, const s_color& color) {
		std::vector<s_shape_instance> found;
		for (const auto& shape : fixture.m_backend->m_list.instances)
			if (shape.shape_type == 0 && shape.clr.x == color.m_r && shape.clr.y == color.m_g && shape.clr.z == color.m_b)
				found.push_back(shape);
		return found;
	}
}

// pure functions --------------------------------------------------------------------------------------------------

// forwards and backwards over the same places, and those are the ones between the renderer's glyphs
FGUI_TEST(ui_edit_units) {
	s_stage stage;
	const auto walk = [](std::string_view text) {
		std::vector<size_t> forward{ 0 }, back{ text.size() };
		while (forward.back() < text.size())
			forward.push_back(next_unit(text, forward.back()));
		while (back.back())
			back.push_back(previous_unit(text, back.back()));
		std::reverse(back.begin(), back.end());
		FGUI_CHECK(forward == back);
		return forward;
	};
	using places = std::vector<size_t>;
	FGUI_CHECK(walk("") == places{ 0 } && walk("ab") == (places{ 0, 1, 2 }));
	FGUI_CHECK(walk("a\xc3\xa4\xe2\x82\xac\xf0\x9f\x98\x80z") == (places{ 0, 1, 3, 6, 10, 11 }));
	FGUI_CHECK(walk("\xe2\x82") == (places{ 0, 2 }) && walk("\xe2\x82x") == (places{ 0, 2, 3 }));                 // cut off
	FGUI_CHECK(walk("\x80\x80\x80\x80\x80\x80") == (places{ 0, 1, 2, 3, 4, 5, 6 }));                          // no lead
	FGUI_CHECK(walk("\xc3\xa4\x80") == (places{ 0, 2, 3 }) && walk("\xc0\xaf") == (places{ 0, 1, 2 }));       // too many, overlong
	FGUI_CHECK(walk("\xed\xa0\x80") == (places{ 0, 1, 2, 3 }) && walk("\xf4\x90\x80\x80") == (places{ 0, 1, 2, 3, 4 })); // surrogate, too large

	constexpr char bytes[] = "a W\x80\xbf\xa0\x90\x8f\xc3\xe0\xe2\xed\xf0\xf4\xff";
	uint32_t seed = 20261223;
	stage.m_fixture.frame([&] {
		stage.show([&] {
			for (int i = 0; i < 4000; ++i) {
				std::string text;
				for (uint32_t size = next_random(seed) % 12; size--;)
					text += bytes[next_random(seed) % (std::size(bytes) - 1)];
				float sum = 0.f;
				const auto units = walk(text);
				for (size_t u = 1; u < units.size(); ++u)
					sum += unit_width(stage.m_state, std::string_view(text).substr(units[u - 1], units[u] - units[u - 1]), { 14.f });
				FGUI_CHECK(near_to(sum, stage.m_ui.measure(text).m_x, 0.01));
			}
		});
	});
}

FGUI_TEST(ui_edit_words) {
	const std::string_view text = "one  two-three \xc3\xa4rger_1.";
	std::vector<size_t> stops;
	for (size_t at = 0; at < text.size(); at = next_word(text, at))
		stops.push_back(at);
	FGUI_CHECK(stops == (std::vector<size_t>{ 0, 5, 8, 9, 15, 23 }));
	std::vector<size_t> back;
	for (size_t at = text.size(); at; at = previous_word(text, at))
		back.push_back(previous_word(text, at));
	std::reverse(back.begin(), back.end());
	FGUI_CHECK(back == stops);
	FGUI_CHECK(!next_word("", 0) && !previous_word("", 0) && previous_word("   ", 3) == 0 && next_word("a   ", 0) == 4);

	const auto word = [&](size_t at) { return text.substr(word_at(text, at).m_begin, word_at(text, at).m_end - word_at(text, at).m_begin); };
	FGUI_CHECK(word(1) == "one" && word(3) == "  " && word(8) == "-" && word(17) == "\xc3\xa4rger_1" && word(text.size()) == ".");
	FGUI_CHECK(word_at("", 0).empty());
}

FGUI_TEST(ui_edit_line) {
	s_ui_edit_text line;
	FGUI_CHECK(line.insert("a\xc3\xa4z", 4) && line.m_caret == 4 && line.selection().empty());
	FGUI_CHECK(!line.insert("b", 4) && line.m_text == "a\xc3\xa4z");
	line.select(1, 3);
	FGUI_CHECK(line.selected() == "\xc3\xa4" && !line.insert("123", 4) && line.selected() == "\xc3\xa4"); // refused as a whole, still selected
	FGUI_CHECK(line.insert("12", 4) && line.m_text == "a12z" && line.m_caret == 3);
	line.move_to(1, true);
	FGUI_CHECK(line.selected() == "12" && line.m_anchor == 3 && line.erase_to(0) && line.m_text == "az" && line.m_caret == 1);
	FGUI_CHECK(line.erase_to(0) && line.m_text == "z" && !line.erase_to(0) && line.erase_to(1) && line.m_text.empty());
	FGUI_CHECK(!line.insert("1", 0) && line.insert("", 0));

	// two broken parts that meet become one character, the caret must not stand inside of it
	line.m_text = "\xc3-\xa4";
	line.select(1, 2);
	FGUI_CHECK(line.erase_to(0) && line.m_text == "\xc3\xa4" && line.m_caret == 0 && line.m_anchor == 0);

	const auto clean = [](std::string_view text, ui_broken broken) {
		std::string result;
		append_line(result, text, broken);
		return result;
	};
	FGUI_CHECK(clean("a\r\nb\nc\rd\te\x01\x7f", ui_broken::replace) == "a b c d e  ");
	FGUI_CHECK(clean("\xc2\x85\xc3\xa4\xe2\x82\xff", ui_broken::replace) == " \xc3\xa4\xef\xbf\xbd\xef\xbf\xbd");
	FGUI_CHECK(clean("\xe2\x82\xff\n", ui_broken::keep) == "\xe2\x82\xff ");

	FGUI_CHECK(number_text("12,5 %") == "12.5" && number_text("speed: -3 m") == "-3" && number_text("\xe2\x88\x92" "4") == "-4" && number_text("1\xc2\xa0" "000") == "1000");
	FGUI_CHECK(number_text("1e5").empty() && number_text("10 20").empty() && number_text("abc").empty() && number_text("").empty());
	double value = 7.;
	for (const char* bad : { "", "-", ".", "1.2.3", "1-2", "--1", "+-", "1e5", "nan", "inf", " 1" })
		if (parse_number(bad, value) || value != 7.) {
			std::printf("taken as a number: '%s'\n", bad);
			FGUI_CHECK(false);
		}
	FGUI_CHECK(parse_number("-12.5", value) && value == -12.5 && parse_number("+3", value) && value == 3. && parse_number(".5", value) && value == .5 && parse_number("5.", value) && value == 5.);
	FGUI_CHECK(parse_number("16777217", value) && value == 16777217.);
}

// field -----------------------------------------------------------------------------------------------------------

FGUI_TEST(ui_field_keys) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	std::string name = "old";
	s_ui_trace trace;
	s_ui_result last;
	const auto draw = [&] { stage.show([&] { trace.add(last = stage.m_ui.text_field("name", "Name", name)); }); };
	fixture.settle(draw);

	// L12: the order of the events counts, and nothing is written before the end
	fixture.click(stage.box());
	fixture.key('A', modifier_ctrl);
	fixture.key(VK_BACK);
	stage.type("a");
	fixture.key(VK_HOME);
	stage.type("b");
	fixture.frame(draw);
	FGUI_CHECK(name == "old" && trace.is(0, 0, 0) && stage.edit() && stage.edit()->m_line.m_text == "ba" && last.m_focused);
	FGUI_CHECK(stage.m_ui.output().m_wants_text && stage.m_ui.output().m_cursor == ui_cursor::text && fixture.part(ui_part::field).m_editing);
	fixture.key(VK_RETURN);
	fixture.frame(draw);
	FGUI_CHECK(name == "ba" && trace.is(1, 1, 0, 1) && !stage.edit() && !stage.m_ui.output().m_wants_text && !fixture.part(ui_part::field).m_editing);

	// text goes on at the end, a held Backspace takes one unit each time and stops at the start
	stage.type("c");
	fixture.m_input.add_text(L"\u00e4\u20ac");
	fixture.frame(draw);
	FGUI_CHECK(stage.edit() && stage.edit()->m_line.m_text == "bac\xc3\xa4\xe2\x82\xac");
	fixture.key_down(VK_BACK);
	fixture.key_down(VK_BACK, 0, true);
	fixture.frame(draw);
	FGUI_CHECK(stage.edit()->m_line.m_text == "bac");
	for (int i = 0; i < 6; ++i)
		fixture.key_down(VK_BACK, 0, true);
	fixture.key_up(VK_BACK);
	fixture.frame(draw);
	FGUI_CHECK(stage.edit()->m_line.m_text.empty() && name == "ba");

	// Escape
	trace = {};
	fixture.key(VK_ESCAPE);
	fixture.frame(draw);
	FGUI_CHECK(name == "ba" && trace.is(0, 0, 1) && !stage.edit());

	// nothing typed, nothing written: neither with the same text nor in a value that a line could not show
	trace = {};
	name = "two\nlines \xff";
	fixture.frame(draw);
	fixture.key(VK_RETURN);
	fixture.key(VK_RETURN);
	fixture.frame(draw);
	FGUI_CHECK(name == "two\nlines \xff" && trace.is(0, 0, 0, 1));
	fixture.key(VK_RETURN);
	stage.type("x");
	fixture.key(VK_BACK);
	fixture.key(VK_RETURN);
	fixture.frame(draw);
	FGUI_CHECK(name == "two lines \xff" && trace.is(1, 1, 0, 2));

	// selection: to an end of it without Shift, more of it with Shift. Ctrl for words
	name = "one two";
	fixture.key(VK_TAB);
	fixture.frame(draw);
	FGUI_CHECK(stage.selected() == "one two");
	fixture.key(VK_LEFT);
	stage.type("0");
	fixture.key(VK_END);
	fixture.key(VK_LEFT, modifier_ctrl | modifier_shift);
	fixture.frame(draw);
	FGUI_CHECK(stage.edit()->m_line.m_text == "0one two" && stage.selected() == "two");
	fixture.key(VK_RIGHT, modifier_shift);
	fixture.frame(draw);
	FGUI_CHECK(stage.selected() == "wo");
	fixture.key(VK_RIGHT);
	fixture.key(VK_BACK, modifier_ctrl);
	fixture.key(VK_HOME);
	fixture.key(VK_DELETE);
	fixture.key(VK_DELETE, modifier_ctrl);
	fixture.frame(draw);
	FGUI_CHECK(stage.edit()->m_line.m_text.empty());
	// AltGr is Ctrl and Alt, it types and is no shortcut
	stage.type("q");
	fixture.key('A', modifier_ctrl | modifier_alt);
	fixture.m_input.add_text(L"\u00e5");
	fixture.key(VK_LEFT, modifier_alt);
	fixture.key(VK_RETURN);
	fixture.frame(draw);
	FGUI_CHECK(name == "q\xc3\xa5" && stage.m_ui.stats().m_problem_count == 0);
}

FGUI_TEST(ui_field_mouse) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	std::string name = "some words here";
	const auto draw = [&] { stage.show([&] { stage.m_ui.text_field("name", {}, name); }); };
	stage.learn(name);
	fixture.settle(draw);
	const auto at = [&](size_t byte, float more = 0.f) {
		auto place = stage.before(byte);
		place.m_x += more;
		return place;
	};

	// the caret goes to the nearer side of a glyph
	const float half = (stage.m_widths[1] - stage.m_widths[0]) * 0.5f;
	fixture.down(at(0, half - 1.f));
	fixture.frame(draw);
	FGUI_CHECK(stage.edit() && stage.edit()->m_line.m_caret == 0);
	fixture.move(at(4));
	fixture.frame(draw);
	FGUI_CHECK(stage.selected() == "some");
	// where it was let go counts, not where the pointer is at the end of the frame
	fixture.up(at(7));
	fixture.move(at(12));
	fixture.frame(draw);
	fixture.frame(draw);
	FGUI_CHECK(stage.selected() == "some wo");
	fixture.down(at(1, 1.f));
	fixture.up(at(1, 1.f));
	fixture.frame(draw);
	FGUI_CHECK(stage.edit()->m_line.m_caret == 1 && stage.selected().empty());

	// a double click takes the word under it, also at the right half of its last glyph, and drags by words
	const auto last = at(10, -2.f);
	fixture.click(last);
	fixture.down(last);
	fixture.frame(draw);
	FGUI_CHECK(stage.selected() == "words");
	fixture.move(at(9));
	fixture.frame(draw);
	FGUI_CHECK(stage.selected() == "words");
	fixture.move(at(2));
	fixture.frame(draw);
	FGUI_CHECK(stage.selected() == "some words" && stage.edit()->m_line.m_caret == 0);
	fixture.move(at(12));
	fixture.frame(draw);
	FGUI_CHECK(stage.selected() == "words here" && stage.edit()->m_line.m_caret == name.size());
	fixture.up(at(12));
	// Shift extends, the third press begins anew
	fixture.click(at(5));
	fixture.frame(draw);
	fixture.m_input.set_key(VK_SHIFT, true);
	fixture.click(at(13));
	fixture.m_input.set_key(VK_SHIFT, false);
	fixture.frame(draw);
	FGUI_CHECK(stage.selected() == "words he");
	// two clicks at different places are no double click
	fixture.click(at(2));
	fixture.click(at(7));
	fixture.frame(draw);
	FGUI_CHECK(stage.selected().empty() && stage.edit()->m_line.m_caret == 7);

	// a text wider than the field: beyond its edge the selection goes on by time and the caret stays in view
	name.assign(120, 'n');
	fixture.key(VK_ESCAPE);
	fixture.frame(draw);
	const auto bounds = fixture.part(ui_part::field).m_bounds;
	const s_pointf start(bounds.m_left + 20.f, fixture.middle(bounds).m_y), beyond(bounds.m_right + 30.f, start.m_y);
	size_t reached[2]{};
	for (int fast = 0; fast < 2; ++fast) {
		fixture.m_elapsed = fast ? 1.f / 200.f : 1.f / 50.f;
		fixture.click({ start.m_x + 40.f, start.m_y });
		fixture.key(VK_HOME);
		fixture.frame(draw);
		fixture.down(start);
		fixture.move(beyond);
		fixture.frame(draw);
		const size_t first = stage.edit()->m_line.m_caret;
		for (int i = 0; i < (fast ? 200 : 50); ++i)
			fixture.frame(draw);
		reached[fast] = stage.edit()->m_line.m_caret - first;
		const auto caret = quads(fixture, stage.m_ui.color(ui_color::text_primary));
		FGUI_CHECK(stage.m_ui.output().m_redraw_after >= 0.f && caret.size() <= 1);
		for (const auto& quad : caret)
			FGUI_CHECK(quad.pos.x > bounds.m_left && quad.pos.x < bounds.m_right);
		fixture.up(beyond);
		fixture.key(VK_ESCAPE);
		fixture.frame(draw);
	}
	std::printf("a second beyond the edge: %zu and %zu units\n", reached[0], reached[1]);
	FGUI_CHECK(reached[0] > 25 && reached[0] < 40 && near_to(static_cast<double>(reached[0]), static_cast<double>(reached[1]), 2.));
	fixture.m_elapsed = 1.f / 60.f;
}

namespace {
	void check_password_wait(bool password, bool switch_kind) {
		s_stage stage;
		auto& fixture = stage.m_fixture;
		s_ui_text_field_desc desc;
		desc.m_password = password;
		std::string value;
		const auto draw = [&] { stage.show([&] { stage.m_ui.text_field("p", {}, value, desc); }); };
		fixture.settle(draw);
		fixture.key(VK_TAB);
		fixture.frame(draw);
		FGUI_CHECK(stage.edit());
		fixture.key(VK_RETURN);
		stage.type("abc");
		fixture.key('A', modifier_ctrl);
		fixture.key('C', modifier_ctrl);
		fixture.frame(draw);
		FGUI_CHECK(!stage.edit() && !stage.m_state.m_delayed.empty());
		desc.m_password = password != switch_kind;
		fixture.frame(draw);
		if (switch_kind) {
			FGUI_CHECK(!stage.m_clipboard.m_writes && !stage.edit() && !stage.m_ui.output().m_wants_text);
			FGUI_CHECK(!glyphs(fixture, fixture.part(ui_part::field).m_bounds));
		} else {
			FGUI_CHECK(stage.selected() == "abc" && stage.m_clipboard.m_writes == !password);
		}
		fixture.key(VK_RETURN);
		fixture.frame(draw);
		FGUI_CHECK(value == (switch_kind ? "" : "abc"));
	}
}

FGUI_TEST(ui_password_wait) {
	check_password_wait(true, false);
	check_password_wait(true, true);
}

FGUI_TEST(ui_plain_wait) {
	check_password_wait(false, false);
	check_password_wait(false, true);
}

FGUI_TEST(ui_password) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	s_ui_text_field_desc desc;
	std::string value = "****";
	const auto draw = [&] { stage.show([&] { stage.m_ui.text_field("p", {}, value, desc); }); };
	stage.learn(value);
	fixture.settle(draw);
	const auto glyph_places = [&] {
		std::vector<float> places;
		const auto bounds = fixture.part(ui_part::field).m_bounds;
		for (const auto& shape : fixture.m_backend->m_list.instances)
			if (shape.shape_type == text_quad && bounds.contains({ shape.pos.x + shape.size.x * 0.5f, shape.pos.y + shape.size.y * 0.5f }))
				places.insert(places.end(), { shape.pos.x, shape.uv.x, shape.uv.y, shape.uv.z, shape.uv.w });
		return places;
	};
	const auto stars = glyph_places();
	desc.m_password = true;
	const std::string original = "W\xc3\xa4\xf0\x9f\x98\x80i";
	value = original;
	fixture.frame(draw);
	FGUI_CHECK(stars.size() == 20 && glyph_places() == stars && stage.m_ui.stats().m_measured == 0);
	fixture.key(VK_TAB);
	fixture.frame(draw);
	FGUI_CHECK(stage.selected() == original && glyph_places() == stars);
	FGUI_CHECK(near_to(stage.edit()->m_places[3], stage.m_widths[2]) && near_to(stage.edit()->m_places[7], stage.m_widths[3]));
	fixture.click(stage.before(2));
	fixture.key(VK_RIGHT, modifier_shift);
	fixture.frame(draw);
	FGUI_CHECK(stage.selected() == "\xf0\x9f\x98\x80");
	fixture.key('C', modifier_ctrl);
	fixture.key('X', modifier_ctrl);
	fixture.frame(draw);
	FGUI_CHECK(stage.m_clipboard.m_writes == 0 && stage.selected() == "\xf0\x9f\x98\x80");
	stage.m_clipboard.m_text = "x";
	fixture.key('V', modifier_ctrl);
	fixture.key(VK_RETURN);
	fixture.frame(draw);
	FGUI_CHECK(value == "W\xc3\xa4xi" && glyph_places() == stars);

	desc.m_live = true;
	fixture.click(stage.box());
	fixture.key('A', modifier_ctrl);
	stage.type("a");
	fixture.frame(draw);
	FGUI_CHECK(value == "a");
	fixture.key(VK_ESCAPE);
	fixture.frame(draw);
	FGUI_CHECK(value == "W\xc3\xa4xi" && glyph_places() == stars);

	// changing to a plain field must not give it a pending edit
	desc.m_live = false;
	fixture.click(stage.box());
	fixture.key('A', modifier_ctrl);
	stage.type("test");
	fixture.frame(draw);
	FGUI_CHECK(stage.edit() && glyph_places() == stars);
	desc.m_password = false;
	value.clear();
	fixture.frame(draw);
	FGUI_CHECK(!stage.edit() && glyph_places().empty());
	desc.m_password = true;

	// too long to edit, cut off and under the pointer
	value.assign(5000, 'W');
	fixture.move(stage.box());
	fixture.frame(draw);
	const auto& tip = stage.m_state.m_tip;
	FGUI_CHECK(!stage.edit() && tip.m_size && std::string_view(tip.m_text, tip.m_size).find_first_not_of('*') == std::string_view::npos);
}

FGUI_TEST(ui_field_clipboard) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	auto& clipboard = stage.m_clipboard;
	std::string name = "one two";
	s_ui_text_field_desc desc;
	desc.m_max_bytes = 10;
	s_ui_trace trace;
	const auto draw = [&] { stage.show([&] { trace.add(stage.m_ui.text_field("name", {}, name, desc)); }); };
	const auto press = [&](uint8_t key, uint8_t modifiers = modifier_ctrl) {
		fixture.key(key, modifiers);
		fixture.frame(draw);
		return stage.edit() ? std::string_view(stage.edit()->m_line.m_text) : std::string_view("no edit");
	};
	fixture.settle(draw);
	fixture.key(VK_TAB);
	fixture.frame(draw);
	FGUI_CHECK(press('C') == "one two" && clipboard.m_text == "one two" && clipboard.m_writes == 1);
	press(VK_END, 0);
	FGUI_CHECK(press('C') == "one two" && press('X') == "one two" && clipboard.m_writes == 1); // nothing is selected
	fixture.key(VK_LEFT, modifier_ctrl | modifier_shift);
	FGUI_CHECK(press('X') == "one " && clipboard.m_text == "two");

	// lines become blanks, bytes that are no utf-8 do not get in
	clipboard.m_text = "a\r\nb\xff";
	FGUI_CHECK(press('V') == "one a b\xef\xbf\xbd");
	// ten bytes have room, the eleventh takes the whole paste with it. the selection stays
	fixture.key(VK_HOME, modifier_shift);
	clipboard.m_text = "12345678901";
	FGUI_CHECK(press('V') == "one a b\xef\xbf\xbd" && stage.selected().size() == 10);
	clipboard.m_text = "\xc3\xa4\xc3\xa4\xc3\xa4\xc3\xa4\xc3\xa4\xc3\xa4"; // six characters, twelve bytes
	FGUI_CHECK(press('V') == "one a b\xef\xbf\xbd");
	clipboard.m_text = "1234567890";
	FGUI_CHECK(press('V') == "1234567890" && press('V') == "1234567890");
	stage.type("x");
	fixture.frame(draw);
	FGUI_CHECK(stage.edit()->m_line.m_text == "1234567890");

	// what could not be copied is not cut, and an empty clipboard deletes nothing
	press('A');
	clipboard.m_works = false;
	FGUI_CHECK(press('X') == "1234567890" && press('V') == "1234567890" && stage.selected().size() == 10);
	clipboard.m_works = true;
	clipboard.m_text.clear();
	FGUI_CHECK(press('V') == "1234567890");
	clipboard.m_text = "no";
	const int reads = clipboard.m_reads;
	FGUI_CHECK(press('V', modifier_ctrl | modifier_alt) == "1234567890" && press('V', modifier_ctrl | modifier_super) == "1234567890" && clipboard.m_reads == reads);
	FGUI_CHECK(press(VK_RETURN, 0) == "no edit" && name == "1234567890" && trace.is(1, 1, 0, 1));
}

FGUI_TEST(ui_field_history) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	const std::string original = "a\xc3\xa4\xf0\x9f\x98\x80z";
	std::string value = original;
	s_ui_trace trace;
	const auto draw = [&] { stage.show([&] { trace.add(stage.m_ui.text_field("name", {}, value)); }); };
	const auto check = [&](std::string_view text, size_t anchor, size_t caret) {
		fixture.frame(draw);
		FGUI_CHECK(stage.edit() && stage.edit()->m_line.m_text == text);
		FGUI_CHECK(stage.edit()->m_line.m_anchor == anchor && stage.edit()->m_line.m_caret == caret);
		FGUI_CHECK(stage.edit()->m_places.size() == text.size() + 1 && trace.is(0, 0, 0));
	};
	fixture.settle(draw);
	fixture.key(VK_TAB);
	fixture.key(VK_END);
	fixture.key(VK_LEFT);
	fixture.key(VK_LEFT, modifier_shift);
	fixture.key(VK_LEFT, modifier_shift);
	fixture.m_input.add_text(L"\u20ac");
	fixture.key('Z', modifier_ctrl | modifier_alt);
	fixture.key('Z', modifier_ctrl | modifier_super);
	fixture.key('Z');
	check("a\xe2\x82\xacz", 4, 4);
	fixture.key(VK_HOME);
	fixture.key('Z', modifier_ctrl);
	check(original, 7, 1);
	FGUI_CHECK(stage.selected() == "\xc3\xa4\xf0\x9f\x98\x80");
	fixture.key(VK_END);
	fixture.key('Y', modifier_ctrl);
	check("a\xe2\x82\xacz", 4, 4);
	fixture.key(VK_BACK);
	fixture.key(VK_DELETE);
	fixture.key_down('Z', modifier_ctrl);
	fixture.key_down('Z', modifier_ctrl, true);
	fixture.key_up('Z', modifier_ctrl);
	check("a\xe2\x82\xacz", 4, 4);
	fixture.key('Z', modifier_ctrl | modifier_shift);
	check("az", 1, 1);
	stage.type("x");
	fixture.key('Y', modifier_ctrl);
	check("axz", 2, 2);
	FGUI_CHECK(value == original);
	fixture.key(VK_RETURN);
	fixture.frame(draw);
	FGUI_CHECK(value == "axz" && !stage.edit() && trace.is(1, 1, 0, 1));

	// erasing the separator joins two malformed units. undo must split them again at the original byte
	trace = {};
	value = "\xc3-\xa4";
	fixture.key(VK_RETURN);
	fixture.key(VK_HOME);
	fixture.key(VK_RIGHT);
	fixture.key(VK_DELETE);
	check("\xc3\xa4", 0, 0);
	fixture.key('Z', modifier_ctrl);
	check(value, 1, 1);
	fixture.key('Y', modifier_ctrl);
	check("\xc3\xa4", 0, 0);
}

FGUI_TEST(ui_field_history_clipboard) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	auto& clipboard = stage.m_clipboard;
	std::string value = "abc";
	s_ui_text_field_desc desc;
	desc.m_max_bytes = 4;
	const auto draw = [&] { stage.show([&] { stage.m_ui.text_field("name", {}, value, desc); }); };
	const auto press = [&](uint8_t key, std::string_view expected, std::string_view selected = {}) {
		fixture.key(key, modifier_ctrl);
		fixture.frame(draw);
		FGUI_CHECK(value == "abc" && stage.edit() && stage.edit()->m_line.m_text == expected && stage.selected() == selected);
	};
	fixture.settle(draw);
	fixture.key(VK_TAB);
	fixture.key(VK_END);
	fixture.key(VK_LEFT, modifier_shift);
	press('X', "ab");
	FGUI_CHECK(clipboard.m_text == "c" && clipboard.m_writes == 1);
	press('Z', "abc", "c");
	FGUI_CHECK(stage.edit()->m_line.m_caret == 2);
	clipboard.m_works = false;
	press('X', "abc", "c");
	press('V', "abc", "c");
	clipboard.m_works = true;
	clipboard.m_text.clear();
	press('V', "abc", "c");
	clipboard.m_text = "\xff"; // three bytes after replacement, only two fit
	press('V', "abc", "c");
	clipboard.m_text.assign(9, 'x');
	press('V', "abc", "c");
	fixture.m_input.add_text(L"\u20ac");
	press('C', "abc", "c");
	press('Y', "ab");
	FGUI_CHECK(clipboard.m_writes == 3 && clipboard.m_reads == 4);
	clipboard.m_text = "\r\n!";
	press('V', "ab !");
	press('Z', "ab");
	clipboard.m_text = "xx";
	press('Y', "ab !");
	press('Z', "ab");
	press('Z', "abc", "c");
	FGUI_CHECK(clipboard.m_text == "xx" && clipboard.m_writes == 3 && clipboard.m_reads == 5);
}

FGUI_TEST(ui_field_history_limits) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	std::string value;
	s_ui_text_field_desc desc;
	desc.m_max_bytes = 4096;
	const auto draw = [&] { stage.show([&] { stage.m_ui.text_field("name", {}, value, desc); }); };
	fixture.settle(draw);
	fixture.key(VK_TAB);
	stage.type(std::string(34, 'a'));
	fixture.frame(draw);
	for (int i = 0; i < 33; ++i)
		fixture.key('Z', modifier_ctrl);
	fixture.frame(draw);
	FGUI_CHECK(stage.edit() && stage.edit()->m_line.m_text == "aa" && stage.edit()->m_line.m_caret == 2);
	fixture.key('Y', modifier_ctrl);
	fixture.frame(draw);
	FGUI_CHECK(stage.edit()->m_line.m_text == "aaa");
	desc.m_max_bytes = 3;
	fixture.key('Y', modifier_ctrl);
	fixture.frame(draw);
	FGUI_CHECK(stage.edit()->m_line.m_text == "aaa" && stage.edit()->m_line.m_caret == 3);
	desc.m_max_bytes = 4096;
	fixture.key('Y', modifier_ctrl);
	fixture.key(VK_RETURN);
	fixture.frame(draw);
	FGUI_CHECK(value == "aaaa");

	// 16 KiB holds two full replacements, and rejecting one more must not evict either
	value.assign(4096, 'a');
	fixture.key(VK_RETURN);
	for (const char c : { 'b', 'c', 'd', 'e' }) {
		stage.m_clipboard.m_text.assign(c == 'e' ? 4097 : 4096, c);
		fixture.key('A', modifier_ctrl);
		fixture.key('V', modifier_ctrl);
		fixture.frame(draw);
	}
	FGUI_CHECK(stage.selected() == std::string(4096, 'd'));
	for (const char c : { 'c', 'b', 'b' }) {
		fixture.key('Z', modifier_ctrl);
		fixture.frame(draw);
		FGUI_CHECK(stage.selected() == std::string(4096, c));
	}
	fixture.key(VK_RETURN);
	fixture.frame(draw);
	FGUI_CHECK(value == std::string(4096, 'b'));
}

FGUI_TEST(ui_field_history_live) {
	for (const bool live : { false, true }) {
		s_stage stage;
		auto& fixture = stage.m_fixture;
		const std::string original = "a\r\nb";
		std::string value = original;
		s_ui_text_field_desc desc;
		desc.m_live = live;
		s_ui_trace trace;
		bool disabled = false;
		const auto draw = [&] {
			stage.show([&] {
				auto off = stage.m_ui.disabled(disabled);
				trace.add(stage.m_ui.text_field("name", {}, value, desc));
			});
		};
		fixture.settle(draw);
		fixture.key(VK_TAB);
		stage.type("x");
		fixture.frame(draw);
		FGUI_CHECK(value == (live ? "x" : original) && trace.is(live, 0, 0));
		fixture.key('Z', modifier_ctrl);
		fixture.frame(draw);
		FGUI_CHECK(value == original && stage.selected() == "a b" && trace.is(live ? 2 : 0, 0, 0));
		fixture.key(VK_RETURN);
		fixture.frame(draw);
		FGUI_CHECK(value == original && trace.is(live ? 2 : 0, 0, 0, 1));

		trace = {};
		fixture.key(VK_RETURN);
		fixture.key('A', modifier_ctrl);
		stage.type("y");
		fixture.key('Z', modifier_ctrl);
		fixture.frame(draw);
		FGUI_CHECK(value == original && trace.is(0, 0, 0));
		fixture.key('Y', modifier_ctrl);
		fixture.frame(draw);
		FGUI_CHECK(value == (live ? "y" : original) && trace.is(live, 0, 0));
		fixture.key(VK_RETURN);
		fixture.frame(draw);
		FGUI_CHECK(value == "y" && trace.is(1, 1, 0, 1));
		value = original;
		for (int end = 0; end < 3; ++end) {
			trace = {};
			fixture.settle(draw);
			fixture.click(stage.box());
			fixture.key('A', modifier_ctrl);
			stage.type("xy");
			fixture.key('Z', modifier_ctrl);
			fixture.frame(draw);
			FGUI_CHECK(stage.edit() && stage.edit()->m_line.m_text == "x" && value == (live ? "x" : original));
			if (end == 0)
				fixture.key(VK_ESCAPE);
			else if (end == 1)
				disabled = true;
			else {
				stage.type("z");
				fixture.frame_without_ui();
			}
			fixture.frame(draw);
			FGUI_CHECK(!stage.edit() && value == original && trace.is(live ? 2 : 0, 0, 1));
			disabled = false;
		}
	}
}

FGUI_TEST(ui_field_history_reset) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	std::string value = "a", other = "other";
	s_ui_text_field_desc desc;
	float number = 3.f;
	bool shown = true;
	const auto draw = [&] {
		stage.show([&] {
			if (shown)
				stage.m_ui.text_field("name", {}, value, desc);
			stage.m_ui.text_field("other", {}, other);
			stage.m_ui.slider("number", {}, number, { 0.f, 10.f });
		});
	};
	fixture.settle(draw);
	fixture.key(VK_TAB);
	stage.type("b");
	fixture.frame(draw);
	value = "c";
	fixture.key('Z', modifier_ctrl);
	fixture.key('Y', modifier_ctrl);
	fixture.frame(draw);
	FGUI_CHECK(stage.edit() && stage.edit()->m_line.m_text == "c");
	fixture.key('A', modifier_ctrl);
	stage.type("d");
	fixture.key(VK_TAB);
	fixture.key('Z', modifier_ctrl);
	fixture.frame(draw);
	FGUI_CHECK(value == "d" && stage.selected() == other);
	fixture.key(VK_ESCAPE);
	fixture.frame(draw);
	desc.m_live = true;
	fixture.click(stage.box());
	fixture.key('A', modifier_ctrl);
	stage.type("xy");
	fixture.frame(draw);
	FGUI_CHECK(value == "xy");
	value = "zz";
	fixture.key('Z', modifier_ctrl);
	fixture.key(VK_ESCAPE);
	fixture.frame(draw);
	FGUI_CHECK(value == "zz" && !stage.edit());
	fixture.click(stage.box());
	fixture.key('A', modifier_ctrl);
	stage.type("q");
	fixture.frame(draw);
	shown = false;
	fixture.frame(draw);
	FGUI_CHECK(value == "q" && stage.m_ui.output().m_lost_id);
	shown = true;
	fixture.settle(draw);
	fixture.click(stage.box());
	fixture.key('Z', modifier_ctrl);
	fixture.frame(draw);
	FGUI_CHECK(stage.edit() && stage.edit()->m_line.m_text == "q");
	fixture.key(VK_ESCAPE);
	fixture.frame(draw);
	desc.m_password = true;
	fixture.settle(draw);
	fixture.click(stage.box());
	fixture.key('A', modifier_ctrl);
	stage.type("pw");
	fixture.key('Z', modifier_ctrl);
	fixture.frame(draw);
	FGUI_CHECK(value == "pw" && stage.edit() && stage.edit()->m_password);
	value.clear();
	desc.m_password = false;
	fixture.key('Y', modifier_ctrl);
	fixture.frame(draw);
	FGUI_CHECK(!stage.edit() && value.empty());
	fixture.click(stage.box(2));
	stage.type("7");
	fixture.key('Z', modifier_ctrl);
	fixture.key(VK_RETURN);
	fixture.frame(draw);
	FGUI_CHECK(number == 7.f && !stage.m_clipboard.m_writes && !stage.m_clipboard.m_reads);

	fixture.click(stage.box());
	stage.type("a");
	fixture.frame(draw);
	FGUI_CHECK(value == "a");
	value.assign(257, 'x');
	fixture.key('Z', modifier_ctrl);
	fixture.key('V', modifier_ctrl);
	fixture.key(VK_RETURN);
	fixture.frame(draw);
	FGUI_CHECK(value == std::string(257, 'x') && !stage.edit() && !stage.m_clipboard.m_reads);
}

FGUI_TEST(ui_field_history_order) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	std::string value = "initial", saved;
	s_ui_trace trace;
	const auto draw = [&] {
		stage.show([&] {
			if (stage.m_ui.button("save", "Save").m_activated)
				saved = value;
			trace.add(stage.m_ui.text_field("name", {}, value));
		});
	};
	fixture.settle(draw);
	fixture.click(stage.box());
	fixture.key('A', modifier_ctrl);
	stage.type("x");
	fixture.key('Z', modifier_ctrl);
	fixture.frame(draw);
	FGUI_CHECK(stage.selected() == value);
	fixture.m_input.clear_for(input_cancel::focus_loss);
	fixture.frame(draw);
	fixture.key('Y', modifier_ctrl);
	fixture.click(fixture.middle(ui_part::button));
	fixture.frame(draw);
	FGUI_CHECK(value == "x" && saved.empty() && trace.is(1, 1, 0));
	fixture.frame(draw);
	FGUI_CHECK(saved == "x" && trace.is(1, 1, 0));
}

FGUI_TEST(ui_field_history_reused_id) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	std::string value = "initial", saved;
	s_ui_trace trace;
	const char* field = nullptr;
	const auto draw = [&] {
		stage.show([&] {
			if (stage.m_ui.button("save", "Save").m_activated)
				saved = value;
			if (field)
				trace.add(stage.m_ui.text_field(field, {}, value));
		});
	};
	// leave an unchanged edit in each slot, then reopen C in the oldest one
	for (const char* id : { "a", "b", "c" }) {
		field = id;
		fixture.settle(draw);
		fixture.click(stage.box());
		fixture.frame(draw);
		FGUI_CHECK(stage.edit() && !stage.edit()->m_changed);
		field = nullptr;
		fixture.frame(draw);
		FGUI_CHECK(stage.m_ui.output().m_lost_id);
	}
	field = "c";
	fixture.settle(draw);
	fixture.click(stage.box());
	fixture.key('A', modifier_ctrl);
	stage.type("x");
	fixture.key('Z', modifier_ctrl);
	fixture.frame(draw);
	FGUI_CHECK(value == "initial" && trace.is(0, 0, 0));
	fixture.key('Y', modifier_ctrl);
	fixture.click(fixture.middle(ui_part::button));
	fixture.frame(draw);
	FGUI_CHECK(value == "x" && saved.empty() && trace.is(1, 1, 0));
	fixture.frame(draw);
	FGUI_CHECK(saved == "x" && trace.is(1, 1, 0));
}

FGUI_TEST(ui_field_history_live_limit) {
	for (const std::string original : { "original", "\r\nx" }) {
		s_stage stage;
		auto& fixture = stage.m_fixture;
		std::string value = original;
		s_ui_text_field_desc desc;
		desc.m_live = true;
		s_ui_trace trace;
		const auto draw = [&] { stage.show([&] { trace.add(stage.m_ui.text_field("name", {}, value, desc)); }); };
		fixture.settle(draw);
		fixture.key(VK_TAB);
		stage.type("x");
		fixture.frame(draw);
		FGUI_CHECK(value == "x" && trace.is(1, 0, 0));
		desc.m_max_bytes = 2;
		if (original == "\r\nx") {
			// the displayed line fits, but the value undo would publish does not
			fixture.key('Z', modifier_ctrl);
			fixture.frame(draw);
			FGUI_CHECK(value == "x" && stage.edit() && stage.edit()->m_line.m_caret == 1 && trace.is(1, 0, 0));
		}
		fixture.key(VK_ESCAPE);
		fixture.frame(draw);
		FGUI_CHECK(value == original && !stage.edit() && trace.is(2, 0, 1));
	}
}

FGUI_TEST(ui_field_limits) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	std::string name = "12345678", other = "b";
	s_ui_text_field_desc desc;
	desc.m_max_bytes = 8;
	s_ui_trace trace;
	const auto draw = [&] {
		stage.show([&] {
			trace.add(stage.m_ui.text_field("name", {}, name, desc));
			stage.m_ui.text_field("other", {}, other);
		});
	};
	fixture.settle(draw);
	fixture.key(VK_TAB);
	fixture.frame(draw);
	FGUI_CHECK(stage.edit() && stage.edit()->m_line.m_text == name);
	fixture.key(VK_ESCAPE);
	fixture.frame(draw);

	// longer than its limit: seen, but neither pressed nor reached by Tab
	name = "123456789";
	fixture.settle(draw);
	fixture.click(nowhere);
	fixture.click(stage.box());
	stage.type("x");
	fixture.key(VK_BACK);
	fixture.key(VK_RETURN);
	fixture.frame(draw);
	FGUI_CHECK(!stage.edit() && !stage.m_state.m_focus && name == "123456789" && glyphs(fixture, fixture.part(ui_part::field).m_bounds) == 9);
	fixture.key(VK_TAB);
	fixture.frame(draw);
	FGUI_CHECK(stage.edit() && stage.edit()->m_line.m_text == "b");
	fixture.key(VK_ESCAPE);

	// it became too long in the frame of the press
	name = "1";
	fixture.settle(draw);
	fixture.click(stage.box());
	stage.type("x");
	name.assign(5000, '1');
	desc.m_max_bytes = 100000; // at most 4096
	trace = {};
	fixture.frame(draw);
	fixture.frame(draw);
	FGUI_CHECK(!stage.m_state.m_exclusive.m_id && !stage.edit() && name.size() == 5000 && trace.is(0, 0, 0));
	name.assign(4096, '1');
	fixture.settle(draw);
	fixture.click(stage.box());
	stage.type("x");
	fixture.key(VK_BACK);
	fixture.key(VK_RETURN);
	fixture.frame(draw);
	FGUI_CHECK(name.size() == 4095 && trace.is(1, 1, 0, 1));
}

FGUI_TEST(ui_field_live) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	std::string filter = "start";
	s_ui_text_field_desc desc;
	desc.m_live = true;
	s_ui_trace trace;
	bool shown = true, off = false;
	const auto draw = [&] {
		stage.show([&] {
			auto locked = stage.m_ui.disabled(off);
			if (shown)
				trace.add(stage.m_ui.text_field("filter", {}, filter, desc));
		});
	};
	fixture.settle(draw);
	fixture.key(VK_TAB);
	stage.type("a");
	fixture.frame(draw);
	FGUI_CHECK(filter == "a" && trace.is(1, 0, 0));
	fixture.key(VK_LEFT);
	fixture.frame(draw);
	stage.type("b");
	fixture.frame(draw);
	FGUI_CHECK(filter == "ba" && trace.is(2, 0, 0));
	fixture.key(VK_ESCAPE);
	fixture.frame(draw);
	FGUI_CHECK(filter == "start" && trace.is(3, 0, 1));

	trace = {};
	fixture.key(VK_RETURN);
	stage.type("s");
	fixture.frame(draw);
	fixture.key(VK_RETURN);
	fixture.frame(draw);
	FGUI_CHECK(filter == "starts" && trace.is(1, 1, 0, 1));
	// typed and taken back
	trace = {};
	stage.type("x");
	fixture.key(VK_BACK);
	fixture.key(VK_RETURN);
	fixture.frame(draw);
	FGUI_CHECK(filter == "starts" && !trace.m_committed);

	// gone while typing: it stays as it was typed
	stage.type("x");
	fixture.frame(draw);
	shown = false;
	fixture.frame(draw);
	FGUI_CHECK(filter == "startsx" && stage.m_ui.output().m_lost_id);
	shown = true;
	trace = {};
	fixture.settle(draw);
	FGUI_CHECK(filter == "startsx" && trace.is(0, 0, 0) && !stage.edit());
	// disabled while typing is a cancel
	fixture.click(stage.box());
	fixture.key(VK_END);
	stage.type("y");
	fixture.frame(draw);
	FGUI_CHECK(filter == "startsxy");
	off = true;
	fixture.frame(draw);
	FGUI_CHECK(filter == "startsx" && trace.is(2, 0, 1) && !stage.m_state.m_exclusive.m_id);
}

// M3 of the core review: the field that opens can be called before the one whose edit ends
FGUI_TEST(ui_field_swap) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	std::string values[4]{ "one", "two", "three", "four" };
	s_ui_trace traces[4];
	bool backwards = false;
	const auto draw = [&] {
		stage.show([&] {
			for (int n = 0; n < 4; ++n) {
				const int i = backwards ? 3 - n : n;
				traces[i].add(stage.m_ui.text_field(i, {}, values[i]));
			}
		});
	};
	fixture.settle(draw);
	const auto check = [&](const std::initializer_list<const char*> expected) {
		size_t i = 0;
		for (const char* text : expected)
			if (values[i++] != text) {
				std::printf("field %zu: '%s' instead of '%s'\n", i - 1, values[i - 1].c_str(), text);
				FGUI_CHECK(false);
			}
	};
	fixture.click(stage.box(1));
	fixture.key(VK_END);
	stage.type("b");
	fixture.frame(draw);
	fixture.key(VK_TAB, modifier_shift);
	stage.type("c");
	fixture.frame(draw);
	check({ "one", "twob", "three", "four" });
	FGUI_CHECK(traces[1].is(1, 1, 0));
	fixture.frame(draw);
	FGUI_CHECK(traces[1].is(1, 1, 0) && stage.edit() && stage.edit()->m_line.m_text == "c");
	stage.type("d");
	fixture.click(stage.box(1));
	fixture.frame(draw);
	check({ "cd", "twob", "three", "four" });
	fixture.key(VK_ESCAPE);
	fixture.frame(draw);

	// through all four in one frame, in both orders: one is open before, one after, and two in between
	for (const bool way : { false, true }) {
		for (auto& trace : traces)
			trace = {};
		backwards = way;
		fixture.settle(draw);
		fixture.click(stage.box(0));
		fixture.key('A', modifier_ctrl);
		stage.type("1");
		fixture.frame(draw);
		for (const char* text : { "2", "3", "4" }) {
			fixture.key(VK_TAB);
			stage.type(text);
		}
		fixture.frame(draw);
		const int last = way ? 0 : 3;
		for (int i = 0; i < 4; ++i)
			FGUI_CHECK(traces[i].is(i != last, i != last, 0));
		FGUI_CHECK(stage.edit() && stage.edit()->m_line.m_text == "4");
		fixture.key(VK_RETURN);
		fixture.frame(draw);
		FGUI_CHECK(traces[last].is(1, 1, 0, 1));
		way ? check({ "4", "3", "2", "1" }) : check({ "1", "2", "3", "4" });
		for (int i = 0; i < 4; ++i)
			values[i] = std::to_string(i + 10);
	}

	// pressed, drawn over and typed in one frame: that selects the text, and then replaces it
	backwards = false;
	fixture.settle(draw);
	fixture.click(stage.box(0));
	fixture.frame(draw);
	const auto start = stage.box(1);
	fixture.down({ start.m_x - 180.f, start.m_y });
	fixture.up(start);
	stage.type("0");
	fixture.frame(draw);
	fixture.frame(draw);
	FGUI_CHECK(stage.selected().empty() && stage.edit()->m_line.m_text == "0");
	fixture.key(VK_ESCAPE);
	fixture.frame(draw);

	// opened without an event, as a popup can do it. the first key is not lost
	stage.m_state.m_focus = c_ui_key(3).hash(scope_hash("w", 0));
	stage.m_state.m_exclusive = { stage.m_state.m_focus };
	fixture.frame(draw);
	FGUI_CHECK(stage.selected() == "13");
	fixture.key(VK_ESCAPE);
	fixture.frame(draw);
	stage.m_state.m_exclusive = { stage.m_state.m_focus };
	stage.type("5");
	fixture.key(VK_RETURN);
	fixture.frame(draw);
	check({ "10", "11", "12", "5" });
	values[3] = "13";

	// ended and opened again within one frame, one edit for each call
	fixture.settle(draw);
	fixture.click(stage.box(2));
	fixture.key('A', modifier_ctrl);
	stage.type("x");
	fixture.key(VK_RETURN);
	stage.type("y");
	fixture.key(VK_RETURN);
	stage.type("z");
	fixture.key(VK_ESCAPE);
	for (const char* now : { "x", "xy", "xy" }) {
		fixture.frame(draw);
		check({ "10", "11", now, "13" });
	}
	FGUI_CHECK(stage.m_ui.stats().m_problem_count == 0 && !stage.edit());
}

// what an edit survives, and what it does not
FGUI_TEST(ui_field_kept) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	std::string name = "old";
	bool shown = true;
	s_ui_trace trace;
	const auto draw = [&] {
		stage.show([&] {
			if (shown)
				trace.add(stage.m_ui.text_field("name", {}, name));
			stage.m_ui.button("other", "Other");
		});
	};
	const auto type_new = [&] {
		name = "old";
		trace = {};
		fixture.settle(draw);
		fixture.click(stage.box());
		fixture.key('A', modifier_ctrl);
		stage.type("new");
		fixture.frame(draw);
	};
	fixture.settle(draw);

	// another window has the keyboard. only the caret stops, so the application can sleep
	type_new();
	const float before = stage.m_ui.output().m_redraw_after;
	fixture.move(nowhere);
	fixture.m_input.clear_for(input_cancel::focus_loss);
	for (int i = 0; i < 60; ++i)
		fixture.frame(draw);
	FGUI_CHECK(before >= 0.f && stage.m_ui.output().m_redraw_after < 0.f && stage.edit() && trace.is(0, 0, 0));
	stage.type("er");
	fixture.key(VK_RETURN);
	fixture.frame(draw);
	FGUI_CHECK(name == "newer" && trace.is(1, 1, 0, 1));

	// not called
	type_new();
	shown = false;
	fixture.frame(draw);
	FGUI_CHECK(stage.m_ui.output().m_lost_id);
	shown = true;
	fixture.key(VK_RETURN);
	fixture.settle(draw);
	FGUI_CHECK(name == "old" && trace.is(0, 0, 0));

	// ended in the frame in which it is not called
	type_new();
	shown = false;
	fixture.key(VK_RETURN);
	fixture.frame(draw);
	FGUI_CHECK(stage.m_ui.output().m_lost_id && name == "old");
	shown = true;
	fixture.settle(draw);
	fixture.click(stage.box());
	fixture.frame(draw);
	FGUI_CHECK(name == "old" && trace.is(0, 0, 0) && stage.edit()->m_line.m_text == "old");

	// frames without the ui, and one that was never ended
	type_new();
	stage.type("x");
	fixture.frame_without_ui();
	fixture.frame(draw);
	FGUI_CHECK(name == "old" && trace.is(0, 0, 1) && !stage.edit());
	type_new();
	fixture.begin();
	draw();
	fixture.m_renderer->abandon_frame();
	fixture.frame(draw);
	FGUI_CHECK(name == "old" && trace.is(0, 0, 1) && !stage.edit());

	// Escape and Enter are about the text. the application may have changed the value meanwhile
	type_new();
	name = "elsewhere";
	fixture.key(VK_ESCAPE);
	fixture.frame(draw);
	FGUI_CHECK(name == "elsewhere" && trace.is(0, 0, 1));
}

// M1 of the design review: what ends the edit also reacts, and acts on the new text
FGUI_TEST(ui_field_then_control) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	std::string name = "old", saved;
	bool checked = false;
	float value = 20.f;
	int saves = 0, page = 0;
	s_ui_trace field, check;
	const auto draw = [&] {
		stage.show([&] {
			if (stage.m_ui.button("save", "Save").m_activated) {
				saved = name;
				++saves;
			}
			page += stage.m_ui.button("page", "Page").m_activated;
			if (page % 2 == 0)
				field.add(stage.m_ui.text_field("name", {}, name));
			check.add(stage.m_ui.checkbox("check", "Check", checked));
			stage.m_ui.slider("slider", {}, value, { 0.f, 100.f, 1.f });
		});
	};
	const auto type_new = [&](const char* text) {
		fixture.click(stage.box());
		fixture.key('A', modifier_ctrl);
		stage.type(text);
		fixture.frame(draw);
	};
	fixture.settle(draw);

	// pressed and let go in one frame, above and below the field
	type_new("first");
	fixture.click(fixture.middle(ui_part::button, 0));
	fixture.frame(draw);
	FGUI_CHECK(name == "first" && field.is(1, 1, 0) && !saves);
	fixture.frame(draw);
	fixture.frame(draw);
	FGUI_CHECK(saves == 1 && saved == "first" && field.is(1, 1, 0));
	type_new("second");
	fixture.click(fixture.middle(ui_part::check));
	fixture.frame(draw);
	fixture.frame(draw);
	FGUI_CHECK(name == "second" && checked && check.is(1, 1, 0, 1));
	type_new("third");
	const auto& track = fixture.part(ui_part::track).m_bounds;
	fixture.down({ track.m_right - 2.f, fixture.middle(track).m_y });
	fixture.frame(draw);
	FGUI_CHECK(name == "third" && value == 100.f);
	fixture.up(nowhere);
	fixture.frame(draw);

	// by keys: Shift + Tab twice, Space
	type_new("fourth");
	fixture.key(VK_TAB, modifier_shift);
	fixture.key(VK_TAB, modifier_shift);
	fixture.key(VK_SPACE);
	fixture.frame(draw);
	fixture.frame(draw);
	FGUI_CHECK(name == "fourth" && saved == "fourth" && saves == 2);

	// what hides the field does so a frame later
	type_new("fifth");
	fixture.click(fixture.middle(ui_part::button, 1));
	fixture.frame(draw);
	fixture.frame(draw);
	FGUI_CHECK(name == "fifth" && page == 1 && !stage.m_ui.output().m_lost_id && stage.m_ui.stats().m_problem_count == 0);
}

FGUI_TEST(ui_field_look) {
	for (const float scale : { 1.f, 1.5f }) {
		s_stage stage(scale);
		auto& fixture = stage.m_fixture;
		auto& ui = stage.m_ui;
		std::string name, error;
		const std::string label(80, 'l');
		const auto draw = [&] {
			stage.show([&] {
				s_ui_text_field_desc desc;
				desc.m_hint = "Hint";
				desc.m_error = error;
				ui.text_field("name", {}, name, desc);
				ui.button("below", "B");
				ui.text_field("labelled", "Name", name);
				ui.text_field("cut", label, name);
			});
		};
		const auto pixels = [&](const s_rectf& r) { return s_rectf::from_edges(r.m_left * scale, r.m_top * scale, r.m_right * scale, r.m_bottom * scale); };
		fixture.settle(draw);
		const auto field = fixture.part(ui_part::field).m_bounds;
		const float below = fixture.part(ui_part::button).m_bounds.m_top;
		FGUI_CHECK(glyphs(fixture, pixels(field)) == 4 && !fixture.part(ui_part::field).m_error);
		FGUI_CHECK(near_to(fixture.part(ui_part::field, 1).m_bounds.m_right, field.m_right) && near_to(fixture.part(ui_part::field, 1).m_bounds.width(), field.width() * 0.6, 0.1));
		error = "Bad";
		fixture.settle(draw);
		const auto message = s_rectf::from_edges(field.m_left, field.m_bottom + 1.f, field.m_right, fixture.part(ui_part::button).m_bounds.m_top);
		FGUI_CHECK(fixture.part(ui_part::field).m_error && fixture.part(ui_part::button).m_bounds.m_top > below + 10.f && glyphs(fixture, pixels(message)) == 3);
		error.clear();
		fixture.settle(draw);

		// the caret blinks behind the text, on whole pixels and as wide as the finest line
		const auto ink = ui.color(ui_color::text_primary);
		const auto hint_has = [&](ui_color role) {
			const auto area = pixels(field);
			const auto& color = ui.color(role);
			int right = 0, wrong = 0;
			for (const auto& shape : fixture.m_backend->m_list.instances)
				if (shape.shape_type == text_quad && area.contains({ shape.pos.x + shape.size.x * 0.5f, shape.pos.y + shape.size.y * 0.5f }))
					++(shape.clr.x == color.m_r && shape.clr.y == color.m_g && shape.clr.z == color.m_b ? right : wrong);
			return right == 4 && !wrong;
		};
		FGUI_CHECK(hint_has(ui_color::text_muted));
		fixture.click(fixture.middle(field));
		fixture.frame(draw);
		FGUI_CHECK(hint_has(ui_color::text_secondary)); // muted text cannot be read on the fill of a field with a caret
		stage.type("H");
		fixture.frame(draw);
		FGUI_CHECK(glyphs(fixture, pixels(field)) == 1);
		auto caret = quads(fixture, ink);
		FGUI_CHECK(caret.size() == 1 && caret[0].size.x == 1.f && caret[0].pos.x == std::floor(caret[0].pos.x) && caret[0].pos.x > (field.m_left + 12.f) * scale);
		const float wait = ui.output().m_redraw_after;
		if (wait > 0.f) { // some people switch it off
			fixture.m_elapsed = wait + 0.001f;
			fixture.frame(draw);
			FGUI_CHECK(quads(fixture, ink).empty());
			fixture.frame(draw);
			FGUI_CHECK(quads(fixture, ink).size() == 1);
			fixture.m_elapsed = 1.f / 60.f;
		}
		fixture.key('A', modifier_ctrl);
		fixture.frame(draw);
		const auto band = quads(fixture, ui.color(ui_color::selection));
		FGUI_CHECK(band.size() == 1 && band[0].pos.x == std::floor((field.m_left + 8.f) * scale + 0.5f) && band[0].pos.x + band[0].size.x == caret[0].pos.x);

		// nothing of a long text leaves the field
		for (int i = 0; i < 90; ++i)
			stage.type("m");
		fixture.frame(draw);
		const auto& list = fixture.m_backend->m_list;
		size_t seen = 0;
		for (const auto& command : list.cmds)
			for (uint32_t i = 0; i < command.instance_count; ++i) {
				const auto& shape = list.instances[command.first_instance + i];
				if (shape.shape_type != text_quad || shape.pos.y + shape.size.y <= field.m_top * scale || shape.pos.y >= field.m_bottom * scale)
					continue;
				++seen;
				FGUI_CHECK(command.scissor.left >= field.m_left * scale && command.scissor.right <= field.m_right * scale);
			}
		FGUI_CHECK(seen > 80 && quads(fixture, ink).size() == 1 && quads(fixture, ink)[0].pos.x < field.m_right * scale);
	}
}

// the value boxes -------------------------------------------------------------------------------------------------

FGUI_TEST(ui_typed_values) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	auto& clipboard = stage.m_clipboard;
	float value = 50.3f, wide = 0.f;
	int whole = 5;
	s_ui_trace traces[3];
	const auto draw = [&] {
		stage.show([&] {
			traces[0].add(stage.m_ui.slider("value", "Value", value, { -100.f, 100.f, 0.5f, " %" }));
			traces[1].add(stage.m_ui.slider("wide", "Wide", wide, { -1e9f, 1e9f }));
			traces[2].add(stage.m_ui.slider("whole", "Whole", whole, { -2000000000, 2000000000 }));
		});
	};
	const auto enter = [&](size_t box, std::string_view text) {
		for (auto& trace : traces)
			trace = {};
		fixture.click(stage.box(box));
		fixture.frame(draw);
		stage.type(text);
		fixture.key(VK_RETURN);
		fixture.frame(draw);
	};
	fixture.settle(draw);

	// opened and left: not even the value that lies between two steps is written
	fixture.click(stage.box());
	fixture.frame(draw);
	FGUI_CHECK(stage.selected() == "50.5" && fixture.part(ui_part::field).m_editing && !fixture.part(ui_part::field, 1).m_editing);
	fixture.key(VK_RETURN);
	fixture.frame(draw);
	FGUI_CHECK(value == 50.3f && traces[0].is(0, 0, 0));

	// everything is replaced. comma, unit, sign, and the step nearest to it
	enter(0, "12,6 %");
	FGUI_CHECK(value == 12.5f && traces[0].is(1, 1, 0));
	enter(0, "-7");
	FGUI_CHECK(value == -7.f && traces[0].is(1, 1, 0));
	enter(0, "+3.5e");
	FGUI_CHECK(value == 3.5f);
	// beyond the range, the nearer end
	enter(0, "1000");
	FGUI_CHECK(value == 100.f && traces[0].is(1, 1, 0));
	enter(0, "-1000");
	FGUI_CHECK(value == -100.f);
	// no number: nothing is written, and the box says so before
	for (const char* bad : { "1.2.3", "-", "4-4" }) {
		fixture.click(stage.box());
		stage.type(bad);
		fixture.frame(draw);
		FGUI_CHECK(fixture.part(ui_part::field).m_error == (std::string_view(bad) != "-"));
		traces[0] = {};
		fixture.key(VK_RETURN);
		fixture.frame(draw);
		FGUI_CHECK(value == -100.f && traces[0].is(0, 0, 1) && !fixture.part(ui_part::field).m_error);
	}
	fixture.click(stage.box());
	fixture.key(VK_BACK);
	traces[0] = {};
	fixture.key(VK_RETURN);
	fixture.frame(draw);
	FGUI_CHECK(value == -100.f && traces[0].is(0, 0, 1));

	// large ones. an int is not rounded to a float
	enter(1, "-123456789");
	FGUI_CHECK(wide == -123456789.f);
	enter(1, std::string(100, '9')); // stops at 64
	FGUI_CHECK(wide == 1e9f);
	enter(2, "16777217");
	FGUI_CHECK(whole == 16777217 && traces[2].is(1, 1, 0));
	enter(2, "-1999999999");
	FGUI_CHECK(whole == -1999999999);
	enter(2, "3000000000");
	FGUI_CHECK(whole == 2000000000);
	enter(2, "2.6");
	FGUI_CHECK(whole == 3);

	// pasted
	const auto paste = [&](const char* text) {
		clipboard.m_text = text;
		fixture.click(stage.box());
		fixture.key('V', modifier_ctrl);
		fixture.key(VK_RETURN);
		fixture.frame(draw);
		return value;
	};
	FGUI_CHECK(paste("Speed 42,5 %") == 42.5f && paste("\xe2\x88\x92" "8") == -8.f && paste("1e1") == -8.f && paste("words") == -8.f);

	// Escape, and from slider to slider by keys
	traces[0] = {};
	fixture.click(stage.box());
	stage.type("9");
	fixture.key(VK_ESCAPE);
	fixture.frame(draw);
	FGUI_CHECK(value == -8.f && traces[0].is(0, 0, 1));
	fixture.key(VK_RIGHT);
	fixture.key(VK_RETURN);
	stage.type("6");
	fixture.key(VK_TAB);
	fixture.key(VK_HOME);
	fixture.key(VK_RETURN);
	fixture.frame(draw);
	FGUI_CHECK(value == -7.5f && wide != -1e9f); // the second one keeps its turn
	fixture.frame(draw);
	FGUI_CHECK(value == 6.f && wide == -1e9f);
	fixture.frame(draw); // Home was an edit of its own
	FGUI_CHECK(value == 6.f && wide == -1e9f && stage.selected() == "-1000000000.00");
	fixture.key(VK_ESCAPE);
	fixture.frame(draw);

	// the press that ends it is on the same slider. first the number, in the next call the press, and Escape goes back to the number
	traces[0] = {};
	fixture.click(stage.box());
	stage.type("20");
	fixture.frame(draw);
	const auto& track = fixture.part(ui_part::track).m_bounds;
	fixture.down({ track.m_right - 2.f, fixture.middle(track).m_y });
	fixture.frame(draw);
	FGUI_CHECK(value == 20.f && traces[0].is(1, 1, 0));
	fixture.frame(draw);
	FGUI_CHECK(value == 100.f && traces[0].is(2, 1, 0));
	fixture.key(VK_ESCAPE);
	fixture.frame(draw);
	FGUI_CHECK(value == 20.f && traces[0].is(3, 1, 1));
	fixture.up(nowhere);
	fixture.frame(draw);
	// all of it in one frame, in this order
	fixture.click(stage.box());
	stage.type("30");
	fixture.down({ track.m_right - 2.f, fixture.middle(track).m_y });
	fixture.frame(draw);
	FGUI_CHECK(value == 30.f);
	fixture.frame(draw);
	FGUI_CHECK(value == 100.f);
	fixture.up({ track.m_right - 2.f, fixture.middle(track).m_y });
	fixture.frame(draw);
	fixture.frame(draw);
	FGUI_CHECK(value == 100.f && stage.m_ui.stats().m_problem_count == 0);
}

// a control with a value box is one stop for Tab. the box is typed in by Enter, by a digit or by a press
FGUI_TEST(ui_one_stop) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	auto& ui = stage.m_ui;
	auto& state = stage.m_state;
	float a = 20.f, b = 30.f, low = 40.f, high = 60.f;
	int count = 5;
	s_ui_trace trace[4];
	int focused = -1;
	const auto draw = [&] {
		focused = -1;
		int index = 0;
		const auto look = [&](const s_ui_result& result) {
			if (result.m_focused)
				focused = index;
			if (index < 4)
				trace[index].add(result);
			++index;
		};
		const s_ui_range range(-100.f, 100.f, 1.f);
		stage.show([&] {
			look(ui.slider("a", "A", a, range));
			look(ui.slider("b", "B", b, range));
			look(ui.range_slider("range", "Range", low, high, range));
			look(ui.stepper("count", "Count", count, { 0, 99 }));
			look(ui.button("last", "Last"));
		});
	};
	const auto frame = [&] {
		fixture.frame(draw);
		return ui.stats().m_problem_count == 0 && !ui.output().m_lost_id;
	};
	const auto press = [&](uint8_t key, uint8_t modifiers = 0) {
		fixture.key(key, modifiers);
		FGUI_CHECK(frame());
	};
	const auto type = [&](const char* text) {
		stage.type(text);
		FGUI_CHECK(frame());
	};
	const auto quiet = [&] { return !stage.edit() && !state.m_exclusive.m_id && !ui.output().m_wants_text; };
	const auto reset = [&] {
		a = 20.f;
		b = 30.f;
		for (auto& one : trace)
			one = {};
	};
	fixture.settle(draw);

	// once per control, there and back. nothing is open and nothing changes
	for (const int expected : { 0, 1, 2, 3, 4, 0 }) {
		press(VK_TAB);
		FGUI_CHECK(focused == expected && quiet() && fixture.count(ui_part::focus) == 1);
	}
	for (const int expected : { 4, 3, 2, 1, 0 }) {
		press(VK_TAB, modifier_shift);
		FGUI_CHECK(focused == expected && quiet());
	}
	FGUI_CHECK(a == 20.f && b == 30.f && low == 40.f && high == 60.f && count == 5 && trace[0].is(0, 0, 0));

	// Enter opens with everything selected and the ring around the box, Enter commits, and the arrows go on from there
	press(VK_RETURN);
	const auto box = fixture.part(ui_part::field).m_bounds;
	FGUI_CHECK(stage.selected() == "20" && focused == 0 && ui.output().m_wants_text && fixture.part(ui_part::focus).m_bounds.m_left == box.m_left);
	type("12");
	press(VK_LEFT); // of the text
	FGUI_CHECK(a == 20.f && stage.edit()->m_line.m_caret == 1);
	press(VK_RETURN);
	FGUI_CHECK(a == 12.f && trace[0].is(1, 1, 0) && focused == 0 && quiet() && fixture.part(ui_part::focus).m_bounds.m_right < box.m_left);
	press(VK_RIGHT);
	FGUI_CHECK(a == 13.f && trace[0].is(2, 2, 0));

	// a digit, a minus or a decimal sign opens as well and replaces the value. other text does not
	for (const char* text : { "x", "+", " ", "/" }) {
		type(text);
		FGUI_CHECK(quiet() && a == 13.f && ui.event_used(0));
	}
	const auto replaced = [&](const char* first, const char* rest, float expected) {
		type(first);
		const bool open = stage.edit() && focused == 0;
		type(rest);
		press(VK_RETURN);
		return open && quiet() && a == expected;
	};
	FGUI_CHECK(replaced("4", "5", 45.f) && replaced("-", "7", -7.f) && replaced(".", "6", 1.f) && replaced(",", "2", 0.f));

	// Escape restores, and is over with that
	reset();
	type("9");
	press(VK_ESCAPE);
	FGUI_CHECK(a == 20.f && trace[0].is(0, 0, 1) && focused == 0 && quiet());
	press(VK_LEFT);
	FGUI_CHECK(a == 19.f);

	// Tab commits and goes to the next control, with Shift to the one before
	type("50");
	press(VK_TAB);
	FGUI_CHECK(a == 50.f && focused == 1 && quiet());
	type("51");
	press(VK_TAB, modifier_shift);
	FGUI_CHECK(b == 51.f && focused == 0 && frame() && focused == 0 && quiet());

	// a press into the box types at once, afterwards the slider has the focus
	fixture.click(stage.box(1));
	stage.type("33");
	FGUI_CHECK(frame() && focused == 1 && stage.edit()->m_line.m_text == "33");
	press(VK_RETURN);
	press(VK_UP);
	FGUI_CHECK(b == 34.f && focused == 1 && quiet());
	// one on its own track ends it
	fixture.click(stage.box(1));
	type("35");
	const auto track = fixture.part(ui_part::track, 1).m_bounds;
	const auto blade = fixture.middle(ui_part::blade, 1);
	fixture.click({ track.m_left + 1.f, fixture.middle(track).m_y });
	trace[1] = {};
	FGUI_CHECK(frame() && b == 35.f && trace[1].is(1, 1, 0) && frame() && b == -100.f && trace[1].is(2, 2, 0) && quiet());

	// the range: the box of the blade that keys move
	press(VK_TAB);
	press(VK_RETURN);
	FGUI_CHECK(focused == 2 && stage.selected() == "40");
	press(VK_ESCAPE);
	press(VK_SPACE);
	press(VK_RETURN);
	FGUI_CHECK(stage.selected() == "60");
	type("70");
	press(VK_RETURN);
	press(VK_RIGHT);
	FGUI_CHECK(low == 40.f && high == 71.f && focused == 2);
	fixture.click(stage.box(2)); // the blade of the box that was pressed
	fixture.frame(draw);
	press(VK_RETURN);
	press(VK_LEFT);
	FGUI_CHECK(low == 39.f && high == 71.f);
	fixture.click(stage.box(2)); // from box to box
	fixture.frame(draw);
	stage.type("44");
	fixture.click(stage.box(3));
	FGUI_CHECK(frame() && low == 44.f && frame() && stage.selected() == "71");
	press(VK_ESCAPE);
	press(VK_TAB);
	press(VK_UP);
	FGUI_CHECK(focused == 3 && count == 6 && quiet());
	press(VK_RETURN);
	FGUI_CHECK(stage.selected() == "6");
	type("8");
	press(VK_RETURN);
	press(VK_DOWN);
	FGUI_CHECK(count == 7 && focused == 3 && quiet());

	// everything within one frame, as after a long one. the order counts
	const auto to_first = [&] {
		fixture.click(blade);
		FGUI_CHECK(frame());
		fixture.key(VK_ESCAPE);
		fixture.click(fixture.middle(ui_part::button));
		FGUI_CHECK(frame() && frame() && focused == 4);
		reset();
		FGUI_CHECK(frame());
		reset();
	};
	to_first();
	fixture.key(VK_TAB);
	fixture.key(VK_RETURN);
	fixture.key('4');
	stage.type("4");
	fixture.key(VK_RETURN);
	fixture.key(VK_RIGHT);
	FGUI_CHECK(frame() && a == 4.f && frame() && a == 5.f && quiet());
	to_first();
	fixture.key(VK_TAB);
	fixture.key_down('5');
	stage.type("5");
	fixture.key(VK_RETURN);
	FGUI_CHECK(frame() && a == 5.f && quiet());
	fixture.key_up('5');
	FGUI_CHECK(frame() && trace[0].is(1, 1, 0));
	to_first();
	fixture.key(VK_TAB);
	fixture.key(VK_RETURN);
	fixture.key(VK_RETURN);
	FGUI_CHECK(frame() && quiet() && focused == 0);
	to_first();
	fixture.key(VK_TAB);
	fixture.key(VK_RETURN);
	FGUI_CHECK(frame() && stage.selected() == "20");
	press(VK_ESCAPE);
	to_first();
	fixture.key(VK_TAB);
	fixture.key(VK_RETURN);
	fixture.key(VK_TAB);
	FGUI_CHECK(frame() && focused == 1 && quiet());
	for (const auto& edit : state.m_edit.m_edits)
		FGUI_CHECK(!edit.m_id);

	// a key that came right after Tab is stepped like any other: Escape gives the value back, also later
	to_first();
	fixture.key(VK_TAB);
	fixture.key(VK_RIGHT, modifier_ctrl);
	fixture.key_down(VK_RIGHT);
	FGUI_CHECK(frame() && a == 21.f && trace[0].is(1, 0, 0));
	press(VK_ESCAPE);
	FGUI_CHECK(a == 20.f && trace[0].is(2, 0, 1) && ui.event_used(0));
	fixture.key_up(VK_RIGHT);
	to_first();
	fixture.key(VK_TAB);
	fixture.key_down(VK_RIGHT);
	fixture.key(VK_ESCAPE);
	fixture.key_down(VK_RIGHT, 0, true);
	FGUI_CHECK(frame() && a == 20.f && trace[0].is(0, 0, 1));
	fixture.key_down(VK_RIGHT, 0, true);
	FGUI_CHECK(frame() && a == 20.f && ui.event_used(0));
	fixture.key_up(VK_RIGHT);
	press(VK_RIGHT);
	FGUI_CHECK(a == 21.f && trace[0].m_committed == 1);
	// and Escape right after the press ends the drag
	to_first();
	fixture.down(fixture.middle(ui_part::blade));
	fixture.key(VK_ESCAPE);
	FGUI_CHECK(frame() && !state.m_press && trace[0].is(0, 0, 1));
	fixture.move({ track.m_right, blade.m_y });
	FGUI_CHECK(frame() && a == 20.f);
	fixture.up({ track.m_right, blade.m_y });
	FGUI_CHECK(frame());

	// the pointer lights only the place it is on
	fixture.move(stage.box());
	for (int i = 0; i < 30; ++i)
		fixture.frame(draw);
	FGUI_CHECK(fixture.part(ui_part::field).m_hover == 1.f && fixture.part(ui_part::track).m_hover == 0.f && fixture.part(ui_part::blade).m_hover == 0.f && ui.output().m_cursor == ui_cursor::text);
	fixture.move(nowhere);
	fixture.frame(draw);
	fixture.frame(draw);
	FGUI_CHECK(fixture.part(ui_part::field).m_hover > 0.f && fixture.part(ui_part::track).m_hover == 0.f);
	fixture.move(blade);
	for (int i = 0; i < 30; ++i)
		fixture.frame(draw);
	FGUI_CHECK(fixture.part(ui_part::field, 1).m_hover == 0.f && fixture.part(ui_part::track, 1).m_hover == 1.f && ui.output().m_cursor == ui_cursor::arrow);
}

// what a key would change under a held blade is no edit of its own: Escape goes back to where the drag began
FGUI_TEST(ui_drag_and_keys) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	float value = 50.f;
	s_ui_trace trace;
	const auto draw = [&] { stage.show([&] { trace.add(stage.m_ui.slider("s", {}, value, { 0.f, 100.f, 1.f })); }); };
	fixture.settle(draw);
	const auto blade = fixture.middle(ui_part::blade);
	fixture.click(blade);
	fixture.key_down(VK_RIGHT);
	fixture.frame(draw);
	FGUI_CHECK(value == 51.f);
	fixture.down(fixture.middle(ui_part::blade));
	fixture.move({ blade.m_x + 60.f, blade.m_y });
	fixture.frame(draw);
	const float dragged = value;
	fixture.key_down(VK_RIGHT, 0, true);
	fixture.key_down(VK_RIGHT, 0, true);
	fixture.frame(draw);
	FGUI_CHECK(dragged > 60.f && value == dragged);
	fixture.key(VK_ESCAPE);
	fixture.frame(draw);
	FGUI_CHECK(value == 50.f && trace.m_cancelled == 1 && !trace.m_committed);
	fixture.up(blade);
	fixture.key_up(VK_RIGHT);
	fixture.frame(draw);
	FGUI_CHECK(value == 50.f && !trace.m_committed);
}

namespace {
	enum class number_kind { stepper, slider, range, int_range };

	void check_number_swap(number_kind from, number_kind to, bool keyboard = false, bool move_now = false) {
		s_stage stage;
		auto& fixture = stage.m_fixture;
		auto& ui = stage.m_ui;
		auto kind = from;
		int step = 12, single = 50, low = 20, high = 80;
		float left = 25.f, right = 75.f;
		s_ui_result result;
		const auto draw = [&] {
			stage.show([&] {
				switch (kind) {
				case number_kind::stepper: result = ui.stepper("n", {}, step, { 0, 100 }); break;
				case number_kind::slider: result = ui.slider("n", {}, single, { 0, 100 }); break;
				case number_kind::range: result = ui.range_slider("n", {}, left, right, { 0, 100, 1 }); break;
				case number_kind::int_range: result = ui.range_slider("n", {}, low, high, { 0, 100 }); break;
				}
			});
		};
		fixture.settle(draw);
		if (keyboard) {
			fixture.key(VK_TAB);
			fixture.frame(draw);
			if (from == number_kind::range || from == number_kind::int_range)
				fixture.key(VK_SPACE);
			fixture.key_down(VK_RIGHT);
		} else if (from == number_kind::stepper) {
			const auto box = fixture.part(ui_part::field).m_bounds;
			fixture.down({ box.m_right - 6.f, fixture.middle(box).m_y });
		} else {
			fixture.down(fixture.middle(ui_part::blade));
		}
		fixture.frame(draw);
		auto& state = stage.m_state;
		FGUI_CHECK(keyboard ? state.m_step.m_id != 0 : state.m_drag.m_id != 0);
		kind = to;
		if (move_now)
			fixture.move({ 20.f, 60.f });
		fixture.frame(draw);
		FGUI_CHECK(ui.output().m_lost_id && !state.m_drag.m_id && !state.m_step.m_id && !state.m_press && !state.m_held_key);
		FGUI_CHECK(!result.m_changed && !result.m_committed);
		if (keyboard)
			fixture.key_down(VK_RIGHT, 0, true);
		else
			fixture.move(nowhere);
		fixture.frame(draw);
		FGUI_CHECK(!result.m_changed && !result.m_committed);
		if (keyboard)
			fixture.key_up(VK_RIGHT);
		else
			fixture.up(nowhere);
		fixture.frame(draw);
		FGUI_CHECK(!result.m_changed && !result.m_committed);
	}
}

FGUI_TEST(ui_sign_to_range) {
	for (const auto to : { number_kind::int_range, number_kind::range, number_kind::slider }) {
		check_number_swap(number_kind::stepper, to);
		check_number_swap(number_kind::stepper, to, false, true);
	}
}

FGUI_TEST(ui_range_to_sign) {
	for (const auto from : { number_kind::int_range, number_kind::range, number_kind::slider }) {
		check_number_swap(from, number_kind::stepper);
		check_number_swap(from, number_kind::stepper, false, true);
	}
}

FGUI_TEST(ui_number_swap) {
	for (const auto from : { number_kind::stepper, number_kind::slider, number_kind::range, number_kind::int_range })
		for (const auto to : { number_kind::stepper, number_kind::slider, number_kind::range, number_kind::int_range })
			if (from != to) {
				check_number_swap(from, to, true);
				if (from != number_kind::stepper && to != number_kind::stepper)
					check_number_swap(from, to);
			}
}

FGUI_TEST(ui_number_box_swap) {
	for (const bool first_range : { false, true }) {
		s_stage stage;
		auto& fixture = stage.m_fixture;
		bool range = first_range;
		int low = 20, high = 80, one = 50;
		const auto draw = [&] {
			stage.show([&] {
				if (range)
					stage.m_ui.range_slider("n", {}, low, high, { 0, 100 });
				else
					stage.m_ui.slider("n", {}, one, { 0, 100 });
			});
		};
		fixture.settle(draw);
		fixture.click(stage.box(range ? 1 : 0));
		stage.type("53");
		fixture.frame(draw);
		FGUI_CHECK(stage.edit());
		range = !range;
		fixture.key(VK_RETURN);
		fixture.frame(draw);
		FGUI_CHECK(!stage.edit() && low == 20 && high == 80 && one == 50);
	}
}

FGUI_TEST(ui_int_range) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	int low = -1, high = 1;
	s_ui_int_range range{ INT_MIN, INT_MAX };
	s_ui_result result;
	const auto draw = [&] { stage.show([&] { result = stage.m_ui.range_slider("r", "Range", low, high, range); }); };
	const auto type = [&](size_t box, const char* text) {
		fixture.click(stage.box(box));
		stage.type(text);
		fixture.key(VK_RETURN);
		fixture.frame(draw);
	};
	fixture.settle(draw);
	type(1, "2147483647");
	FGUI_CHECK(high == INT_MAX && low == -1 && result.m_committed);
	type(0, "-2147483649");
	FGUI_CHECK(low == INT_MIN && high == INT_MAX && result.m_committed);
	fixture.key(VK_RIGHT);
	fixture.frame(draw);
	FGUI_CHECK(low == INT_MIN + 1 && high == INT_MAX);
	fixture.key(VK_SPACE);
	fixture.key(VK_LEFT);
	fixture.frame(draw);
	FGUI_CHECK(high == INT_MAX - 1 && low == INT_MIN + 1);
	type(0, "2147483648");
	FGUI_CHECK(low == INT_MAX - 1 && high == low);
	type(1, "0");
	FGUI_CHECK(high == low && !result.m_changed && !result.m_committed);

	// two ends that would be the same float
	range = { INT_MAX - 20, INT_MAX, 2 };
	low = range.m_min + 4;
	high = range.m_max - 4;
	fixture.settle(draw);
	const auto track = fixture.part(ui_part::track).m_bounds;
	const auto at = [&](float part) { return s_pointf(track.m_left + 2.f + part * (static_cast<float>(track.width()) - 4.f), fixture.middle(track).m_y); };
	fixture.down(at(0.2f));
	fixture.move(at(1.f));
	fixture.frame(draw);
	FGUI_CHECK(low == high && high == INT_MAX - 4 && result.m_changed && !result.m_committed);
	fixture.key(VK_ESCAPE);
	fixture.frame(draw);
	FGUI_CHECK(low == INT_MAX - 16 && result.m_cancelled);
	fixture.up(at(1.f));
	fixture.frame(draw);
	fixture.down(at(0.8f));
	fixture.move(at(0.f));
	fixture.up(at(0.f));
	fixture.frame(draw);
	FGUI_CHECK(high == low && low == INT_MAX - 16 && result.m_committed);

	// the program changed the other end while this one was held
	fixture.down(at(0.2f));
	fixture.move(at(0.8f));
	fixture.frame(draw);
	FGUI_CHECK(high == INT_MAX - 4 && low == INT_MAX - 16);
	low = INT_MAX - 8;
	fixture.key(VK_ESCAPE);
	fixture.up(at(0.8f));
	fixture.frame(draw);
	FGUI_CHECK(result.m_cancelled && high == low && low == INT_MAX - 8);

	range = { INT_MIN, INT_MAX, 65536 };
	fixture.frame(draw);
	type(1, "2147483647");
	FGUI_CHECK(high == low); // the other end is off grid
	type(0, "-2147483648");
	type(1, "2147483647");
	FGUI_CHECK(low == INT_MIN && high == INT_MAX - 65535);
	range.m_step = -1;
	fixture.frame(draw);
	FGUI_CHECK(stage.m_ui.problem(0).m_problem == ui_problem::bad_range && !result.m_changed);
}

FGUI_TEST(ui_range) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	float low = 20.f, high = 80.f;
	s_ui_trace trace;
	s_ui_range range(0.f, 100.f, 1.f, " m");
	const auto draw = [&] { stage.show([&] { trace.add(stage.m_ui.range_slider("r", "Range", low, high, range)); }); };
	const auto set = [&](float a, float b) {
		low = a;
		high = b;
		fixture.frame(draw);
		trace = {};
	};
	const auto is = [&](float a, float b) {
		if (low == a && high == b)
			return true;
		std::printf("%g..%g instead of %g..%g\n", low, high, a, b);
		return false;
	};
	fixture.settle(draw);
	FGUI_CHECK(is(20.f, 80.f) && fixture.count(ui_part::blade) == 2 && fixture.count(ui_part::field) == 2);
	const auto track = fixture.part(ui_part::track).m_bounds;
	FGUI_CHECK(near_to(fixture.part(ui_part::track).m_value, 0.2) && near_to(fixture.part(ui_part::track).m_value_end, 0.8));
	const auto at = [&](float value) { return s_pointf(track.m_left + 2.f + value / 100.f * (static_cast<float>(track.width()) - 4.f), fixture.middle(track).m_y); };
	const auto drag = [&](std::initializer_list<float> places) {
		fixture.down(at(*places.begin()));
		fixture.frame(draw);
		for (const float place : places) {
			fixture.move(at(place));
			fixture.frame(draw);
		}
		fixture.up(at(places.end()[-1]));
		fixture.frame(draw);
	};

	// the nearer blade, and none passes the other
	drag({ 10.f });
	FGUI_CHECK(is(10.f, 80.f) && trace.is(1, 1, 0));
	drag({ 60.f });
	FGUI_CHECK(is(10.f, 60.f));
	drag({ 10.f, 50.f, 90.f });
	FGUI_CHECK(is(60.f, 60.f));

	// L19: on one spot the first movement decides
	set(50.f, 50.f);
	drag({ 50.f });
	FGUI_CHECK(is(50.f, 50.f) && trace.is(0, 0, 0));
	drag({ 50.f, 30.f });
	FGUI_CHECK(is(30.f, 50.f));
	set(50.f, 50.f);
	drag({ 50.f, 70.f, 20.f });
	FGUI_CHECK(is(50.f, 50.f)); // it stays with the blade it took
	drag({ 50.f, 70.f });
	FGUI_CHECK(is(50.f, 70.f));
	// at an end only one of them can move, also if the hand trembles to the other side first
	set(100.f, 100.f);
	drag({ 100.f, 101.f, 40.f });
	FGUI_CHECK(is(40.f, 100.f));
	set(0.f, 0.f);
	drag({ 0.f, -1.f, 40.f });
	FGUI_CHECK(is(0.f, 40.f));
	// beside both
	set(50.f, 50.f);
	drag({ 90.f });
	FGUI_CHECK(is(50.f, 90.f));

	// Escape gives back the one that moved
	set(20.f, 80.f);
	fixture.down(at(80.f));
	fixture.move(at(95.f));
	fixture.frame(draw);
	FGUI_CHECK(is(20.f, 95.f));
	fixture.key(VK_ESCAPE);
	fixture.frame(draw);
	FGUI_CHECK(is(20.f, 80.f) && trace.is(2, 0, 1));
	fixture.up(at(95.f));
	fixture.frame(draw);

	// keys move the blade used last, Space takes the other
	trace = {};
	fixture.key(VK_LEFT);
	fixture.frame(draw);
	FGUI_CHECK(is(20.f, 79.f) && trace.is(1, 1, 0));
	const float ring = fixture.middle(ui_part::focus).m_x;
	fixture.key(VK_SPACE);
	fixture.key(VK_RIGHT);
	fixture.frame(draw);
	FGUI_CHECK(is(21.f, 79.f) && fixture.middle(ui_part::focus).m_x < ring);
	fixture.key(VK_END);
	fixture.frame(draw);
	FGUI_CHECK(is(79.f, 79.f));
	fixture.key(VK_SPACE);
	fixture.key(VK_HOME);
	fixture.key(VK_PRIOR);
	fixture.frame(draw);
	FGUI_CHECK(is(79.f, 89.f));

	// typed
	const auto type = [&](size_t box, const char* text) {
		fixture.click(stage.box(box));
		stage.type(text);
		fixture.key(VK_RETURN);
		fixture.frame(draw);
	};
	type(0, "30");
	FGUI_CHECK(is(30.f, 89.f));
	type(1, "60");
	FGUI_CHECK(is(30.f, 60.f));
	type(0, "99");
	FGUI_CHECK(is(60.f, 60.f));
	type(1, "-5");
	FGUI_CHECK(is(60.f, 60.f));

	// a range that the application gives the wrong way round, or between two steps, is only shown
	set(70.4f, 30.f);
	for (int i = 0; i < 3; ++i)
		fixture.frame(draw);
	FGUI_CHECK(is(70.4f, 30.f) && trace.is(0, 0, 0));
	// in a narrow window everything is still there
	stage.m_bounds.m_right = 340.f;
	set(20.f, 80.f);
	fixture.settle(draw);
	FGUI_CHECK(fixture.part(ui_part::track).m_bounds.width() > 150. && fixture.part(ui_part::field).m_bounds.m_right < fixture.part(ui_part::field, 1).m_bounds.m_left);
	range = { 5.f, 5.f };
	fixture.frame(draw);
	FGUI_CHECK(stage.m_ui.problem(0).m_problem == ui_problem::bad_range && is(20.f, 80.f));
}

FGUI_TEST(ui_stepper) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	int count = 3;
	float value = 0.5f;
	bool off = false;
	s_ui_trace trace, other;
	const auto draw = [&] {
		stage.show([&] {
			auto locked = stage.m_ui.disabled(off);
			trace.add(stage.m_ui.stepper("count", "Count", count, { 0, 10 }));
			other.add(stage.m_ui.stepper("value", {}, value, { 0.f, 1.f, 0.25f }));
		});
	};
	fixture.settle(draw);
	const auto box = fixture.part(ui_part::field).m_bounds, inner = fixture.part(ui_part::field).m_inner;
	const s_pointf minus(box.m_left + 6.f, fixture.middle(box).m_y), plus(box.m_right - 6.f, minus.m_y);
	FGUI_CHECK(inner.m_left > box.m_left + 10.f && inner.m_right < box.m_right - 10.f && glyphs(fixture, inner) == 1);

	// each click counts, also several in one frame, one for each call
	fixture.click(plus);
	fixture.frame(draw);
	FGUI_CHECK(count == 4 && trace.is(1, 1, 0));
	for (int i = 0; i < 3; ++i)
		fixture.click(minus);
	for (int i = 0; i < 3; ++i) {
		fixture.frame(draw);
		FGUI_CHECK(count == 3 - i && trace.is(2 + i, 2 + i, 0));
	}
	fixture.click(minus);
	fixture.click(minus);
	fixture.frame(draw);
	FGUI_CHECK(count == 0 && fixture.part(ui_part::field).m_value == 1.f && fixture.part(ui_part::field).m_value_end == 0.f);
	trace = {};
	fixture.click(minus);
	fixture.frame(draw);
	FGUI_CHECK(count == 0 && trace.is(0, 0, 0));

	// let go elsewhere, also on the other sign: nothing. held: once
	count = 5;
	for (const auto& elsewhere : { nowhere, plus, fixture.middle(inner) }) {
		fixture.down(minus);
		fixture.frame(draw);
		fixture.up(elsewhere);
		fixture.frame(draw);
	}
	FGUI_CHECK(count == 5 && trace.is(0, 0, 0));
	count = 0;
	fixture.down(plus);
	for (int i = 0; i < 40; ++i)
		fixture.frame(draw);
	FGUI_CHECK(count == 0 && trace.is(0, 0, 0));
	fixture.up(plus);
	fixture.frame(draw);
	FGUI_CHECK(count == 1 && trace.is(1, 1, 0));
	// a cancel is no release, and there was nothing to give back
	fixture.down(plus);
	fixture.frame(draw);
	fixture.m_input.clear_for(input_cancel::focus_loss);
	fixture.frame(draw);
	fixture.up(plus);
	fixture.frame(draw);
	FGUI_CHECK(count == 1 && trace.is(1, 1, 0));

	// a click gives the focus, so keys go on from there
	fixture.key_down(VK_UP);
	fixture.key_down(VK_UP, 0, true);
	fixture.frame(draw);
	FGUI_CHECK(count == 3 && trace.is(2, 1, 0));
	fixture.key_up(VK_UP);
	fixture.frame(draw);
	FGUI_CHECK(trace.is(2, 2, 0));
	fixture.key(VK_END);
	fixture.frame(draw);
	FGUI_CHECK(count == 10 && fixture.part(ui_part::field).m_value_end == 1.f);
	fixture.key_down(VK_LEFT);
	fixture.frame(draw);
	fixture.key(VK_ESCAPE);
	fixture.frame(draw);
	FGUI_CHECK(count == 10 && trace.m_cancelled == 1);
	fixture.key_up(VK_LEFT);

	// typed, by mouse and by Tab
	fixture.click(fixture.middle(inner));
	stage.type("7");
	fixture.frame(draw);
	FGUI_CHECK(fixture.part(ui_part::field).m_editing && count == 10);
	fixture.key(VK_TAB);
	fixture.key(VK_RIGHT);
	fixture.frame(draw);
	FGUI_CHECK(value == 0.75f);
	stage.type(",3");
	fixture.key(VK_RETURN);
	fixture.frame(draw);
	FGUI_CHECK(count == 7 && value == 0.25f && other.m_committed == 2);
	// a click on a sign ends what is typed and counts from there
	fixture.click(fixture.middle(inner));
	stage.type("2");
	fixture.click(plus);
	fixture.frame(draw);
	fixture.frame(draw);
	FGUI_CHECK(count == 3);
	off = true;
	fixture.frame(draw);
	fixture.click(plus);
	fixture.click(fixture.middle(inner));
	stage.type("9");
	fixture.frame(draw);
	fixture.frame(draw);
	FGUI_CHECK(count == 3 && !stage.edit() && stage.m_ui.stats().m_problem_count == 0);
}

// a row that is exactly as wide as the limit. the window moves, and its width differs in the last bits
FGUI_TEST(ui_form_steady) {
	for (const float scale : { 1.1f, 1.25f, 1.5f, 1.75f })
		for (const bool by_track : { false, true }) { // the limit of the row, or the room that is left beside the label
			s_stage stage(scale);
			auto& fixture = stage.m_fixture;
			auto& ui = stage.m_ui;
			float value = 50.f, limit = 100.f, width = 0.f;
			std::string name;
			const auto place = [&](int step) {
				const float left = 20.f + static_cast<float>(step) * 0.37f, top = 20.f + static_cast<float>(step) * 0.21f;
				stage.m_bounds = s_rectf::from_edges(left, top, left + (by_track ? 226.f : 286.f), top + 300.f);
			};
			const auto draw = [&] {
				stage.show([&] {
					width = static_cast<float>(ui.item("ruler", ui_role::none, { 0.f, 4.f }).m_bounds.width());
					auto inline_min = ui.override_metric(&s_ui_metrics::m_inline_min, limit);
					ui.slider("slider", "Label", value, { 0.f, 100.f, 1.f });
					ui.text_field("name", "Label", name);
				});
			};
			place(0);
			fixture.settle(draw);
			if (!by_track)
				limit = width;
			int beside[2]{}, frames = 0, widths = 0;
			float first = width;
			for (int step = 0; step < 900; ++step, ++frames) {
				place(step);
				fixture.frame(draw);
				widths += width != first;
				beside[0] += fixture.part(ui_part::track).m_bounds.m_top < fixture.part(ui_part::field).m_bounds.m_bottom;
				beside[1] += fixture.part(ui_part::field, 1).m_bounds.width() < width * 0.9f;
			}
			std::printf("%.2f: %d of %d frames with another width, %d and %d beside the label\n", scale, widths, frames, beside[0], beside[1]);
			for (const int count : beside)
				FGUI_CHECK(count == 0 || count == frames);
			FGUI_CHECK(by_track || beside[0] == frames);
		}
}

// text ------------------------------------------------------------------------------------------------------------

FGUI_TEST(ui_wrap) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	auto& ui = stage.m_ui;
	std::string text = "one";
	float above = 0.f, below = 0.f, pitch = 20.f;
	s_ui_label_desc desc;
	desc.m_wrap = true;
	bool culled = false;
	const auto draw = [&] {
		stage.show([&] {
			if (culled)
				ui.item("space", ui_role::none, { 0.f, 2000.f });
			above = ui.item("above", ui_role::none, { 0.f, 10.f }).m_bounds.m_bottom;
			ui.label(text, desc);
			below = ui.item("below", ui_role::none, { 0.f, 10.f }).m_bounds.m_top;
		});
	};
	const auto lines = [&] {
		std::vector<float> found;
		for (const auto& shape : fixture.m_backend->m_list.instances) {
			if (shape.shape_type != text_quad || shape.pos.y < above)
				continue;
			const float row = std::floor((shape.pos.y + shape.size.y * 0.5f - above - 18.f) / pitch + 0.5f);
			if (std::find(found.begin(), found.end(), row) == found.end())
				found.push_back(row);
		}
		return found.size();
	};
	const auto height = [&](std::string_view shown) {
		text = shown;
		fixture.settle(draw);
		return below - above - 2.f * ui.metrics().m_row_gap;
	};
	const float one = height("one"), row = ui.metrics().m_row;
	FGUI_CHECK(near_to(one, row) && lines() == 1);
	pitch = height("one\ntwo") - one;
	FGUI_CHECK(pitch > 14.f && pitch < 24.f && near_to(height("one\r\n\ntwo"), one + 2.f * pitch) && near_to(height(""), one) && near_to(height("one\n"), one + pitch));

	// the same number of lines as counted by hand with the renderer's widths
	const std::string words = "The quick brown fox jumps over the lazy dog and goes on to look for another one that is just as lazy as the first, which takes it a while.";
	const float right = 487.f, left = 113.f;
	std::vector<std::string> expected{ "" };
	fixture.frame([&] {
		stage.show([&] {
			for (size_t at = 0; at < words.size();) {
				const size_t end = std::min(words.find(' ', at), words.size());
				const std::string word = words.substr(at, end - at), longer = expected.back().empty() ? word : expected.back() + " " + word;
				if (ui.measure(longer).m_x > right - left)
					expected.push_back(word);
				else
					expected.back() = longer;
				at = end + 1;
			}
		});
	});
	const float tall = height(words);
	FGUI_CHECK(expected.size() > 2 && near_to(tall, one + pitch * static_cast<float>(expected.size() - 1), 0.1) && lines() == expected.size());
	size_t letters = 0;
	for (const auto& shape : fixture.m_backend->m_list.instances)
		if (shape.shape_type == text_quad && shape.pos.y >= above) {
			++letters;
			FGUI_CHECK(shape.pos.x >= left - 1.f && shape.pos.x + shape.size.x <= right + 2.f);
		}
	FGUI_CHECK(letters == static_cast<size_t>(std::count_if(words.begin(), words.end(), [](char c) { return c != ' '; })));

	// H7: what cannot be seen is as tall, and costs nothing when it stays
	culled = true;
	FGUI_CHECK(near_to(height(words), tall, 0.1));
	fixture.frame(draw);
	FGUI_CHECK(ui.stats().m_measured == 0);
	culled = false;
	fixture.settle(draw);
	fixture.frame(draw);
	FGUI_CHECK(ui.stats().m_measured == 0);

	// a word wider than the line is broken anywhere, but never inside of a character
	std::string umlauts;
	for (int i = 0; i < 120; ++i)
		umlauts += "\xc3\xa4";
	const float broken = height(umlauts);
	letters = 0;
	for (const auto& shape : fixture.m_backend->m_list.instances)
		letters += shape.shape_type == text_quad && shape.pos.y >= above;
	FGUI_CHECK(broken > one + pitch && letters == 120);

	// each line by itself at the end or in the middle
	desc.m_align = ui_align::end;
	height("a\nbbbbbb");
	for (const auto& shape : fixture.m_backend->m_list.instances)
		if (shape.shape_type == text_quad && shape.pos.y >= above)
			FGUI_CHECK(shape.pos.x > right - 80.f && shape.pos.x + shape.size.x <= right + 1.f);
	// a window that is narrower than a letter
	stage.m_bounds.m_right = stage.m_bounds.m_left + 27.f;
	height("abc");
	FGUI_CHECK(ui.stats().m_problem_count == 0);
}

FGUI_TEST(ui_wrap_cache) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	auto& ui = stage.m_ui;
	std::vector<std::string> log;
	for (int i = 0; i < 2500; ++i)
		log.push_back("line " + std::to_string(i) + "\nsecond");
	s_ui_label_desc wrap;
	wrap.m_wrap = true;
	const auto draw = [&] {
		stage.show([&] {
			for (const auto& line : log)
				ui.label(line, wrap);
		});
	};
	fixture.m_log = fixture.m_backend->m_keep = false;
	fixture.frame(draw);
	fixture.frame(draw);
	{
		const s_heap_count counting;
		const size_t before = heap_uses;
		fixture.frame(draw);
		FGUI_CHECK(heap_uses == before);
	}
	FGUI_CHECK(ui.stats().m_texts >= log.size() && ui.stats().m_measured == 0);

	// overflow must still return the right lines, without evicting a hit in the same frame
	fixture.frame([&] {
		const auto font = stage.m_state.font({});
		for (int i = 0; i < 66000; ++i)
			ui.measure(std::to_string(i));
		FGUI_CHECK(stage.m_state.m_text_count == 65536);
		const size_t before = heap_uses;
		const s_heap_count counting;
		c_ui_wrapped lines(stage.m_state, "A\r\nB\n", font, 40.f);
		FGUI_CHECK(lines.count() == 3);
		FGUI_CHECK(lines.next() && lines.m_line == "A");
		FGUI_CHECK(lines.next() && lines.m_line == "B");
		FGUI_CHECK(lines.next() && lines.m_line.empty() && lines.done() && !lines.next());
		const auto calls = stage.m_state.m_stats.m_measured;
		ui.measure("100");
		FGUI_CHECK(stage.m_state.m_stats.m_measured == calls && heap_uses == before);
	});
	log.push_back("a new line");
	fixture.settle(draw);
	FGUI_CHECK(ui.stats().m_measured == 0 && ui.stats().m_texts < 65536);
}

FGUI_TEST(ui_wrap_invalidation) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	auto& ui = stage.m_ui;
	const auto check = [&] {
		const auto font = stage.m_state.font({});
		c_ui_wrapped wide(stage.m_state, "ab\ncd", font, 100.f), tight(stage.m_state, "ab\ncd", font, 1.f);
		FGUI_CHECK(wide.count() == 2 && tight.count() == 4);
		FGUI_CHECK(wide.next() && wide.m_line == "ab" && near_to(wide.m_width, ui.measure("ab").m_x));
		FGUI_CHECK(tight.next() && tight.m_line == "a");
	};
	fixture.settle(check);
	FGUI_CHECK(ui.stats().m_measured == 0);
	fixture.frame([&] {
		check();
		auto& renderer = *fixture.m_renderer;
		const auto handle = renderer.get_font(ui.style().m_family, static_cast<int>(ui.metrics().m_text));
		FGUI_CHECK(handle && !stage.m_state.m_stats.m_measured);
		renderer.unload_font(handle);
		check();
		FGUI_CHECK(stage.m_state.m_stats.m_measured > 0);
	});
	fixture.set_scale(1.5f);
	fixture.frame(check);
	FGUI_CHECK(ui.stats().m_measured > 0);
	auto style = ui.style();
	style.m_family = L"";
	ui.set_style(style);
	fixture.frame([&] {
		c_ui_wrapped missing(stage.m_state, "ab\ncd", stage.m_state.font({}), 100.f);
		FGUI_CHECK(!missing.count() && !missing.next());
	});
	FGUI_CHECK(!ui.stats().m_texts);
	style.m_family = L"Segoe UI";
	ui.set_style(style);
	fixture.frame(check);
	FGUI_CHECK(ui.stats().m_measured > 0);
}

// L29, with an open edit as well
FGUI_TEST(ui_edit_quiet) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	auto& ui = stage.m_ui;
	std::string name = "a name that needs more room than a short one", hint = "A hint", empty;
	float low = 20.f, high = 80.f, value = 5.f;
	int count = 3;
	const auto draw = [&] {
		stage.show([&] {
			s_ui_label_desc wrap;
			wrap.m_wrap = true;
			ui.label("A text that is long enough to need two lines in a window like this one, or three", wrap);
			ui.text_field("name", "Name", name);
			s_ui_text_field_desc desc;
			desc.m_hint = hint;
			desc.m_error = "An error";
			ui.text_field("empty", "Empty", empty, desc);
			ui.range_slider("range", "Range", low, high, { 0.f, 100.f, 1.f, " %" });
			ui.stepper("count", "Count", count, { 0, 10 });
			ui.slider("value", "Value", value, { 0.f, 10.f });
		});
	};
	for (int box = -1; box < 6; ++box) {
		fixture.m_log = true;
		fixture.settle(draw);
		if (box >= 0)
			fixture.click(stage.box(static_cast<size_t>(box)));
		fixture.frame(draw);
		FGUI_CHECK((stage.edit() != nullptr) == (box >= 0));
		fixture.m_log = fixture.m_backend->m_keep = false;
		for (int i = 0; i < 4; ++i)
			fixture.frame(draw);
		const s_heap_count counting;
		const size_t before = heap_uses;
		for (int i = 0; i < 90; ++i) {
			fixture.move({ 110.f + i * 4.f, 100.f + i * 4.f });
			fixture.frame(draw);
			if (ui.stats().m_measured || heap_uses != before)
				std::printf("box %d, frame %d: %u measured, %zu allocations\n", box, i, ui.stats().m_measured, heap_uses - before);
			FGUI_CHECK(ui.stats().m_measured == 0 && heap_uses == before);
		}
		fixture.m_backend->m_keep = true;
		// it can sleep, but for the caret
		fixture.move(nowhere);
		for (int i = 0; i < 40; ++i)
			fixture.frame(draw);
		FGUI_CHECK(ui.output().m_redraw_after != 0.f && (box >= 0 || ui.output().m_redraw_after < 0.f));
		fixture.key(VK_ESCAPE);
	}
}

// the scale and the text size change while something is typed
FGUI_TEST(ui_edit_rescale) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	auto& ui = stage.m_ui;
	std::string name = "some words";
	const auto draw = [&] { stage.show([&] { ui.text_field("name", {}, name); }); };
	fixture.settle(draw);
	const auto field = fixture.part(ui_part::field).m_bounds;
	const float y = fixture.middle(field).m_y;
	fixture.down({ field.m_left + 9.f, y });
	fixture.move({ field.m_left + 50.f, y });
	fixture.frame(draw);
	const std::string selected(stage.selected());
	FGUI_CHECK(selected.size() > 3 && selected.size() < name.size());

	// the pointer rests
	FGUI_CHECK(fixture.m_renderer->set_dpi_scale(1.5f));
	fixture.frame(draw);
	fixture.frame(draw);
	FGUI_CHECK(stage.selected() == selected);
	const auto ends = [&] {
		const auto band = quads(fixture, ui.color(ui_color::selection));
		FGUI_CHECK(band.size() == 1);
		return band[0].size.x;
	};
	const float at_scale = ends();
	auto style = ui.style();
	style.m_metrics.m_text = 21.f;
	ui.set_style(style);
	fixture.frame(draw);
	const float larger = ends();
	FGUI_CHECK(larger > at_scale * 1.3f && stage.selected() == selected);
	style.m_family = L"Courier New"; // each glyph as wide as an m
	ui.set_style(style);
	fixture.frame(draw);
	FGUI_CHECK(ends() > larger * 1.1f && stage.selected() == selected);
}

FGUI_TEST(ui_edit_width) {
	s_stage stage;
	auto& ui = stage.m_ui;
	std::string name;
	float low = 0.f, high = 1.f;
	const auto& metrics = ui.metrics();
	const auto ask = [&](auto&& content) {
		float asked = 0.f;
		stage.m_fixture.settle([&] {
			stage.show([&] {
				stage.m_state.m_layout.m_asked = 0.f;
				content();
				asked = stage.m_state.m_layout.m_asked;
			});
		});
		return asked;
	};
	float label = 0.f, text = 0.f;
	ask([&] {
		label = ui.measure("Label").m_x;
		text = ui.measure("a wrapped text").m_x;
	});
	FGUI_CHECK(near_to(ask([&] { ui.text_field("f", {}, name); }), 120.) && near_to(ask([&] { ui.text_field("f", "Label", name); }), 120. + metrics.m_control_gap + label));
	FGUI_CHECK(near_to(ask([&] { ui.stepper("s", "Label", low, { 0.f, 1.f }); }), metrics.m_value_min + 2. * metrics.m_control + metrics.m_control_gap + label));
	FGUI_CHECK(near_to(ask([&] { ui.range_slider("r", "Label", low, high); }), label + 1.5 * metrics.m_control_gap + 2. * metrics.m_value_min));
	s_ui_label_desc wrap;
	wrap.m_wrap = true;
	FGUI_CHECK(near_to(ask([&] { ui.label("a wrapped text", wrap); }), text));
}

// on a device. compiled only, until window and device tests are allowed again ----------------------------------------

namespace {
	// caret, selection and clipping of an open field, and the two blades of a range
	void check_edit_pixels(c_context& context, const std::function<pixels(const std::function<void()>&)>& show, UINT width) {
		s_clipboard clipboard;
		c_ui_context ui(clipboard.config());
		std::vector<s_ui_paint> parts;
		auto style = ui.style();
		style.m_painter = [](c_ui_context& drawn, const s_ui_paint& paint, void* user) {
			static_cast<std::vector<s_ui_paint>*>(user)->push_back(paint);
			drawn.paint_default(paint);
		};
		style.m_painter_user = &parts;
		ui.set_style(style);
		std::string name(60, 'H');
		float low = 25.f, high = 75.f;
		auto bounds = s_rectf::from_edges(10.f, 10.f, 390.f, 190.f);
		const auto frame = [&] {
			return show([&] {
				parts.clear();
				ui.begin_frame(*context.get_renderer(), 0.f);
				s_ui_window_desc desc;
				desc.m_placement = &bounds;
				if (auto opened = ui.window("w", "Window", desc)) {
					ui.text_field("name", {}, name);
					ui.range_slider("range", {}, low, high, { 0.f, 100.f, 1.f });
				}
				ui.end_frame();
			});
		};
		const auto part = [&](ui_part which, size_t index = 0) {
			for (const auto& paint : parts)
				if (paint.m_part == which && !index--)
					return paint.m_bounds;
			FGUI_CHECK(!"no such part");
			return s_rectf{};
		};
		for (int i = 0; i < 3; ++i)
			frame();
		s_input_event tab;
		tab.m_type = input_event_type::key_down;
		tab.m_key = VK_TAB;
		context.get_input().push(tab);
		const auto image = frame();
		const auto is = [&](float x, float y, ui_color role) {
			const auto& actual = image.at(static_cast<size_t>(y) * width + static_cast<size_t>(x));
			const auto& color = ui.color(role);
			const float expected[] = { color.m_r, color.m_g, color.m_b };
			for (int c = 0; c < 3; ++c)
				if (std::abs(actual[c] - expected[c] * 255.f) > 1.5f)
					return false;
			return true;
		};
		const auto field = part(ui_part::field);
		// everything is selected. the band ends with the padding, the caret stands at its right end
		const float top = field.m_top + 4.f;
		FGUI_CHECK(is(field.m_left + 12.f, top, ui_color::selection) && is(field.m_left + 3.f, top, ui_color::surface_inset));
		FGUI_CHECK(is(field.m_right - 8.f, top, ui_color::text_primary) && is(field.m_right - 4.f, top, ui_color::surface_inset));
		const auto track = part(ui_part::track);
		const float middle = (track.m_top + track.m_bottom) * 0.5f, from = track.m_left + 6.f, to = track.m_right - 6.f;
		FGUI_CHECK(is(from, middle, ui_color::surface_inset) && is(to, middle, ui_color::surface_inset) && !is((from + to) * 0.5f, middle, ui_color::surface_inset));
	}
}

FGUI_TEST(ui_pixels_edit_dx11) {
	if (!owned_worker("ui_pixels_edit_dx11"))
		return;
	c_dx11_host host;
	{
		c_context context;
		FGUI_RESULT(initialize_hosted(context, host.config()), ok);
		const auto target = host.make_target(400, 200);
		check_edit_pixels(context, [&](const std::function<void()>& draw) {
			host.clear(target, background);
			FGUI_RESULT(begin_frame_hosted(context, target.frame()), ok);
			draw();
			FGUI_RESULT(end_frame_hosted(context), ok);
			return host.read(target);
		}, 400);
		FGUI_RESULT(shutdown_hosted(context), ok);
	}
	host.finish();
}

FGUI_DX12_TEST(ui_pixels_edit_dx12) {
	c_dx12_host host;
	c_dx12_ui hosted(host);
	hosted.start();
	hosted.loose();
	const auto target = host.make_target(400, 200);
	check_edit_pixels(hosted.context(), [&](const std::function<void()>& draw) { return host.read(show(host, hosted, target, draw)); }, 400);
	host.check();
	hosted.shutdown();
	finish(host);
}

// a repeat that waits for the edit of a second Enter
FGUI_TEST(ui_seed_110088) {
	for (const bool repeats : { false, true }) {
		c_ui_fixture fixture;
		auto& ui = fixture.m_ui;
		std::string value = "c", saved = value;
		s_rectf bounds = s_rectf::from_edges(10.f, 10.f, 400.f, 300.f);
		const auto frame = [&] {
			fixture.begin();
			s_ui_window_desc desc;
			desc.m_placement = &bounds;
			if (auto opened = ui.window("w", "Window", desc)) {
				s_ui_text_field_desc live;
				live.m_live = true;
				if (ui.text_field("live", "Live", value, live).m_committed)
					saved = value;
			}
			ui.end_frame();
			fixture.m_renderer->end_frame();
		};
		const auto tap = [&](uint8_t key) {
			fixture.key_down(key, 0, false);
			fixture.key_up(key);
		};
		frame();
		frame();
		tap(VK_TAB);
		frame();
		tap(VK_RETURN);
		frame();
		tap(VK_END);
		s_input_event text;
		text.m_type = input_event_type::text;
		text.m_codepoint = '-';
		fixture.m_input.push(text);
		frame();
		FGUI_CHECK(value == "c-");
		fixture.key_down(VK_BACK, 0, false);
		tap(VK_RETURN);
		if (repeats)
			fixture.key_down(VK_BACK, 0, true);
		tap(VK_RETURN);
		frame();
		frame();
		frame();
		fixture.key_up(VK_BACK);
		tap(VK_RETURN);
		for (int i = 0; i < 4; ++i)
			frame();
		FGUI_CHECK(value == saved);
	}
}
