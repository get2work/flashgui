#include "ui_fixture.h"
#include "hosted_dx12_cases.h"
#include "../flashgui/ui_state.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <functional>
#include <limits>
#include <string>
#ifdef _DEBUG
#include <crtdbg.h>
#endif

// tooltips, notifications and what only shows something
namespace {
	using namespace fgui;
	using namespace fgui::tests;

	constexpr uint32_t text_quad = 5; // s_shape_instance::shape_type
	constexpr float step = 1.f / 60.f, delay = 0.35f, fade = 0.09f;
	constexpr s_pointf nowhere(780.f, 20.f);
	const s_rectf whole = s_rectf::from_edges(0.f, 0.f, 800.f, 600.f);

	bool near_to(double a, double b, double tolerance = 0.02) { return std::abs(a - b) <= tolerance; }

	bool same(const s_rectf& a, const s_rectf& b) {
		return near_to(a.m_left, b.m_left) && near_to(a.m_top, b.m_top) && near_to(a.m_right, b.m_right) && near_to(a.m_bottom, b.m_bottom);
	}
	bool inside(const s_rectf& a, const s_rectf& b) { return a.m_left >= b.m_left && a.m_top >= b.m_top && a.m_right <= b.m_right && a.m_bottom <= b.m_bottom; }
	bool apart(const s_rectf& a, const s_rectf& b) { return a.m_right <= b.m_left || b.m_right <= a.m_left || a.m_bottom <= b.m_top || b.m_bottom <= a.m_top; }

	// glyphs in the order in which they are drawn, in target pixels
	std::vector<s_shape_instance> glyphs(const c_ui_fixture& fixture, const s_rectf& bounds = whole, float scale = 1.f) {
		std::vector<s_shape_instance> found;
		const auto& list = fixture.m_backend->m_list;
		for (const auto& cmd : list.cmds)
			for (uint32_t i = 0; i < cmd.instance_count; ++i) {
				const auto& shape = list.instances[cmd.first_instance + i];
				const s_pointf middle((shape.pos.x + shape.size.x * 0.5f) / scale, (shape.pos.y + shape.size.y * 0.5f) / scale);
				if (shape.shape_type == text_quad && bounds.contains(middle))
					found.push_back(shape);
			}
		return found;
	}

	size_t ink_count(std::string_view text) {
		return text.size() - static_cast<size_t>(std::count_if(text.begin(), text.end(), [](char c) { return c == ' ' || c == '\n'; }));
	}

	// three buttons in a window, the first two with a tooltip. nothing but notices changes by time
	class c_stage {
	public:
		explicit c_stage(float scale = 1.f) : m_fixture(scale) {
			change([](s_ui_style& style) { style.m_motion.m_hover_in = style.m_motion.m_hover_out = style.m_motion.m_press_in = style.m_motion.m_press_out = 0.f; });
			m_content = [this] {
				const char* const keys[] = { "a", "b", "c" };
				for (int i = 0; i < 3; ++i) {
					m_results[i] = ui().button(keys[i], keys[i]);
					if (i < 2)
						ui().tooltip(m_texts[i]);
				}
			};
		}

		c_ui_context& ui() { return m_fixture.m_ui; }
		s_ui_state& state() { return s_ui_access::state(m_fixture.m_ui); }

		template <typename fn>
		void change(fn&& set) {
			auto style = ui().style();
			set(style);
			ui().set_style(style);
		}

		void frame(float elapsed = step) {
			m_fixture.m_elapsed = elapsed;
			m_fixture.frame([this] {
				s_ui_window_desc desc;
				desc.m_placement = &m_bounds;
				desc.m_title_bar = !m_filled;
				desc.m_fill_target = m_filled;
				if (auto opened = ui().window("w", "Window", desc))
					m_content();
			});
			FGUI_CHECK(!ui().stats().m_problem_count);
		}
		void settle() {
			for (int i = 0; i < 4; ++i)
				frame();
		}

		s_pointf button(size_t index) const { return m_fixture.middle(ui_part::button, index); }
		void over(size_t index, float elapsed = step) {
			m_fixture.move(button(index));
			frame(elapsed);
		}
		void away(float elapsed = step) {
			m_fixture.move(nowhere);
			frame(elapsed);
		}

		// what is told now, without the line breaks that were added
		std::string shown() {
			if (!m_fixture.count(ui_part::tooltip))
				return {};
			const auto& lines = state().m_notices.m_lines;
			std::string text(lines.m_text, lines.m_size);
			std::replace(text.begin(), text.end(), '\n', ' ');
			return text;
		}
		std::string raw() {
			const auto& lines = state().m_notices.m_lines;
			return { lines.m_text, lines.m_size };
		}
		s_rectf tip() const { return m_fixture.part(ui_part::tooltip).m_bounds; }
		float opacity() const { return m_fixture.part(ui_part::tooltip).m_value; }
		float after() { return ui().output().m_redraw_after; }
		size_t notices() const { return m_fixture.count(ui_part::notification); }
		std::string notice(uint32_t index) {
			const auto& own = state().m_notices;
			FGUI_CHECK(index < own.m_count);
			return { own.m_list[index].m_text, own.m_list[index].m_size };
		}

		// a program that draws only when it has to. returns the seconds until it may sleep for good
		float sleep(int* frames = nullptr) {
			float total = 0.f;
			int count = 0;
			for (; after() >= 0.f; ++count) {
				FGUI_CHECK(count < 200);
				const float next = (std::max)(after(), step);
				total += next;
				frame(next);
			}
			if (frames)
				*frames = count;
			return total;
		}

		c_ui_fixture m_fixture;
		s_rectf m_bounds = s_rectf::from_edges(100.f, 100.f, 500.f, 400.f);
		bool m_filled = false;
		std::string m_texts[2]{ "first", "second" };
		s_ui_result m_results[3]{};
		std::function<void()> m_content;
	};

#ifdef _DEBUG
	long allocated = 0;

	// the counter of ui_tests.cpp is its own
	class c_allocation_watch {
	public:
		c_allocation_watch() {
			allocated = 0;
			m_before = _CrtSetAllocHook([](int kind, void*, size_t, int, long, const unsigned char*, int) -> int {
				allocated += kind != _HOOK_FREE;
				return TRUE;
			});
		}
		~c_allocation_watch() { _CrtSetAllocHook(m_before); }
		bool none() const { return !allocated; }

	private:
		_CRT_ALLOC_HOOK m_before = nullptr;
	};
#else
	struct c_allocation_watch {
		c_allocation_watch() {}
		bool none() const { return true; }
	};
#endif
}

// the delay begins with the frame that finds the pointer there, the fade with its own first frame
FGUI_TEST(ui_tip_delay) {
	c_stage stage;
	stage.settle();
	FGUI_CHECK(stage.after() < 0.f);

	stage.over(0, 5.f);
	FGUI_CHECK(stage.shown().empty() && near_to(stage.after(), delay, 1e-4));
	stage.frame(0.2f);
	FGUI_CHECK(stage.shown().empty() && near_to(stage.after(), 0.15f, 1e-4));
	stage.frame(0.151f);
	FGUI_CHECK(stage.shown().empty() && stage.after() == 0.f);
	stage.frame(fade / 2.f);
	FGUI_CHECK(stage.shown() == "first" && near_to(stage.opacity(), 0.5f, 0.01) && stage.after() == 0.f);
	const auto half = glyphs(stage.m_fixture, stage.tip());
	FGUI_CHECK(half.size() == 5 && near_to(half[0].clr.w, 0.5f, 0.01));
	stage.frame(fade);
	FGUI_CHECK(stage.shown() == "first" && stage.opacity() == 1.f && stage.after() < 0.f);
	stage.frame(60.f);
	FGUI_CHECK(stage.shown() == "first" && stage.after() < 0.f);
	const auto button = stage.m_fixture.part(ui_part::button).m_bounds;
	FGUI_CHECK(near_to(stage.tip().m_left, button.m_left) && near_to(stage.tip().m_top, button.m_bottom + 4.f));

	// at once, and nothing is left to do
	stage.away(5.f);
	FGUI_CHECK(stage.shown().empty() && stage.after() < 0.f);

	// a program that sleeps gets there in a few frames, and one that was asleep does not skip the delay
	stage.away(5.f);
	int frames = 0;
	stage.over(0, 60.f);
	const float needed = stage.sleep(&frames);
	std::printf("%d frames in %.3f s\n", frames, needed);
	FGUI_CHECK(stage.shown() == "first" && frames <= 10 && needed < delay + fade + 3.f * step);

	// a stall is not the end of the fade
	stage.away();
	stage.away(1.f);
	stage.change([](s_ui_style& style) { style.m_motion.m_tooltip_fade = 1000.f; });
	stage.over(0);
	stage.frame(delay + 0.01f);
	stage.frame(30.f);
	FGUI_CHECK(stage.opacity() < 0.2f && stage.after() == 0.f);

	// no motion: the delay stays, the fade does not
	stage.away();
	stage.away(1.f);
	stage.change([](s_ui_style& style) { style.m_motion.m_enabled = false; });
	stage.over(0);
	FGUI_CHECK(stage.shown().empty() && near_to(stage.after(), delay, 1e-4));
	stage.frame(delay + 0.01f);
	FGUI_CHECK(stage.opacity() == 1.f && stage.after() < 0.f);
}

FGUI_TEST(ui_tip_neighbor) {
	c_stage stage;
	stage.settle();
	const auto show_first = [&] {
		stage.away();
		stage.away(1.f);
		stage.over(0);
		stage.sleep();
		FGUI_CHECK(stage.shown() == "first");
	};

	// straight, however long nothing happened before
	show_first();
	stage.over(1, 30.f);
	FGUI_CHECK(stage.shown() == "second" && stage.opacity() == 1.f && stage.after() < 0.f);

	// across a gap. the time counts from the frame that found the pointer away
	show_first();
	stage.away(30.f);
	FGUI_CHECK(stage.shown().empty());
	stage.over(1, 0.11f);
	FGUI_CHECK(stage.shown() == "second" && stage.opacity() == 1.f);
	show_first();
	stage.away();
	stage.frame(0.07f);
	stage.over(1, 0.07f);
	FGUI_CHECK(stage.shown().empty() && near_to(stage.after(), delay, 1e-4));

	// the first one was not shown yet
	stage.away();
	stage.away(1.f);
	stage.over(0);
	stage.frame(delay - 0.05f);
	stage.over(1, 0.04f);
	FGUI_CHECK(stage.shown().empty() && near_to(stage.after(), delay, 1e-4));

	// a neighbor goes on with a fade that is not over
	stage.away();
	stage.away(1.f);
	stage.over(0);
	stage.frame(delay + 0.01f);
	stage.frame(fade / 3.f);
	const float before = stage.opacity();
	stage.over(1, fade / 3.f);
	FGUI_CHECK(stage.shown() == "second" && stage.opacity() > before && stage.opacity() < 1.f && stage.after() == 0.f);
}

FGUI_TEST(ui_tip_focus) {
	c_stage stage;
	stage.m_content = [&, buttons = stage.m_content] {
		buttons();
		stage.ui().item("rest", ui_role::none, { 0.f, 900.f });
	};
	stage.settle();
	auto& fixture = stage.m_fixture;
	fixture.key(VK_TAB);
	stage.frame(5.f);
	FGUI_CHECK(stage.m_results[0].m_focused && stage.shown().empty() && near_to(stage.after(), delay, 1e-4));
	stage.sleep();
	FGUI_CHECK(stage.shown() == "first");

	// the pointer counts more, and then the focus is told again
	stage.over(1);
	FGUI_CHECK(stage.shown() == "second");
	stage.away();
	FGUI_CHECK(stage.shown() == "first");

	// Tab walks on without a delay, to one without a text too
	fixture.key(VK_TAB);
	stage.frame();
	FGUI_CHECK(stage.shown() == "second" && stage.after() < 0.f);
	fixture.key(VK_TAB);
	stage.frame();
	FGUI_CHECK(stage.shown().empty() && stage.after() < 0.f);
	fixture.key(VK_TAB, modifier_shift);
	stage.frame();
	FGUI_CHECK(stage.shown() == "second");

	// used, so it is not needed any more
	fixture.key(VK_SPACE);
	stage.frame();
	FGUI_CHECK(stage.m_results[1].m_activated && stage.shown().empty() && stage.after() < 0.f);
	stage.frame(5.f);
	FGUI_CHECK(stage.shown().empty() && stage.after() < 0.f);
	fixture.key(VK_TAB, modifier_shift);
	stage.frame();
	FGUI_CHECK(stage.shown().empty() && near_to(stage.after(), delay, 1e-4));
	stage.sleep();
	FGUI_CHECK(stage.shown() == "first");

	// another key leaves it alone, Escape does not
	fixture.key(VK_SHIFT);
	stage.frame();
	FGUI_CHECK(stage.shown() == "first");
	fixture.key(VK_ESCAPE);
	stage.frame();
	FGUI_CHECK(stage.shown().empty());
	fixture.key(VK_TAB);
	stage.frame();
	stage.sleep();
	FGUI_CHECK(stage.shown() == "second");

	// somebody else has the keyboard now
	fixture.m_input.clear_for(input_cancel::focus_loss);
	stage.frame();
	FGUI_CHECK(stage.m_results[1].m_focused && stage.shown().empty() && stage.after() < 0.f);

	// nothing points at what is scrolled out
	fixture.key(VK_TAB, modifier_shift);
	stage.frame();
	stage.sleep();
	FGUI_CHECK(stage.shown() == "first");
	fixture.wheel({ 300.f, 300.f }, -3.f);
	stage.frame();
	stage.sleep();
	FGUI_CHECK(stage.m_results[0].m_focused && stage.shown().empty());

	// a focus by a press has no ring and tells nothing
	c_stage pressed;
	pressed.settle();
	pressed.m_fixture.click(pressed.button(0));
	pressed.frame();
	pressed.away(1.f);
	FGUI_CHECK(pressed.m_results[0].m_focused && pressed.shown().empty() && pressed.after() < 0.f);
}

FGUI_TEST(ui_tip_press) {
	c_stage stage;
	stage.settle();
	auto& fixture = stage.m_fixture;
	const auto a = stage.button(0), b = stage.button(1);
	const auto show_first = [&] {
		stage.away();
		stage.away(1.f);
		stage.over(0);
		stage.sleep();
		FGUI_CHECK(stage.shown() == "first");
	};
	const auto is_hidden = [&] { return stage.shown().empty() && stage.after() < 0.f; };

	for (const uint8_t button : { uint8_t(0), uint8_t(1) }) {
		show_first();
		fixture.down(a, button);
		stage.frame();
		FGUI_CHECK(is_hidden());
		stage.frame(5.f);
		FGUI_CHECK(is_hidden());
		fixture.up(a, button);
		stage.frame();
		FGUI_CHECK(is_hidden());
		stage.frame(5.f);
		FGUI_CHECK(is_hidden());

		// a neighbor waits like the first one
		stage.over(1);
		FGUI_CHECK(stage.shown().empty() && near_to(stage.after(), delay, 1e-4));
	}

	// during the delay, and all in one frame
	stage.away(1.f);
	stage.over(0);
	fixture.click(a);
	stage.frame();
	FGUI_CHECK(is_hidden());
	stage.away(1.f);
	fixture.click(a);
	stage.frame();
	FGUI_CHECK(stage.m_results[0].m_activated && is_hidden());

	// no hover while a right button is down, so both ends have to count
	stage.away(1.f);
	fixture.move(a);
	fixture.down(a, 1);
	stage.frame();
	fixture.up(a, 1);
	stage.frame(5.f);
	FGUI_CHECK(is_hidden());
	show_first();
	fixture.down(a, 1);
	stage.frame();
	fixture.up(a, 1);
	fixture.move(b);
	stage.frame();
	FGUI_CHECK(stage.shown().empty() && near_to(stage.after(), delay, 1e-4));

	// pressed on one, and on the next in the same frame: that one was not pressed
	stage.away(1.f);
	fixture.click(a);
	fixture.move(b);
	stage.frame();
	FGUI_CHECK(stage.shown().empty() && near_to(stage.after(), delay, 1e-4));
	stage.sleep();
	FGUI_CHECK(stage.shown() == "second");
}

// H8, M17
FGUI_TEST(ui_tip_text) {
	c_stage stage;
	auto& ui = stage.ui();
	const auto told = [&](std::function<void()> content) {
		stage.m_content = std::move(content);
		stage.away();
		stage.away(1.f);
		stage.over(0);
		stage.sleep();
		// what was drawn is what is there, nothing was overwritten in between
		if (stage.m_fixture.count(ui_part::tooltip))
			FGUI_CHECK(glyphs(stage.m_fixture, stage.tip()).size() == ink_count(stage.shown()));
		return stage.shown();
	};
	const auto temporary = [](const char* text) { return std::string(text) + ", in a string that is long enough for the heap"; };
	const std::string rest = ", in a string that is long enough for the heap";
	stage.settle();

	FGUI_CHECK(told([&] { ui.button("a", "A"); ui.tooltip(temporary("text")); }) == "text" + rest);

	// the reason first, wherever tooltip() stands
	FGUI_CHECK(told([&] {
		auto off = ui.disabled(true, temporary("reason"));
		ui.button("a", "A");
		ui.tooltip(temporary("text"));
	}) == "reason" + rest + " text" + rest);
	FGUI_CHECK(stage.raw().find("heap\ntext") != std::string::npos);
	FGUI_CHECK(told([&] {
		{
			auto off = ui.disabled(true, temporary("reason"));
			ui.button("a", "A");
		}
		ui.tooltip(temporary("text"));
	}) == "reason" + rest + " text" + rest);
	FGUI_CHECK(told([&] { auto off = ui.disabled(true, temporary("reason")); ui.button("a", "A"); }) == "reason" + rest);

	// the inner one counts, and then the outer one again
	for (const size_t index : { size_t(0), size_t(1) }) {
		stage.m_content = [&] {
			auto outer = ui.disabled(true, temporary("outer"));
			{
				auto inner = ui.disabled(true, temporary("inner"));
				ui.button("a", "A");
			}
			ui.button("b", "B");
		};
		stage.over(index, 1.f);
		stage.sleep();
		FGUI_CHECK(stage.shown() == (index ? "outer" : "inner") + rest);
	}

	// a cut text in full, and an empty tooltip takes nothing away
	const std::string cut(90, 'm');
	const auto joined = [](std::string text) {
		text.erase(std::remove(text.begin(), text.end(), ' '), text.end());
		return text;
	};
	FGUI_CHECK(joined(told([&] { ui.button("a", cut); ui.tooltip({}); })) == cut);
	FGUI_CHECK(told([&] { auto off = ui.disabled(true, "why"); ui.button("a", "A"); ui.tooltip(""); }) == "why");
	FGUI_CHECK(told([&] { ui.button("a", "A"); ui.tooltip(" \r\n"); }).empty());

	// a label has no id
	stage.m_content = [&] {
		ui.label("Label");
		ui.tooltip(temporary("about the label"));
		ui.badge("Badge");
		ui.tooltip("about the badge");
	};
	stage.frame();
	stage.m_fixture.move({ 150.f, 167.f });
	stage.frame(1.f);
	stage.sleep();
	FGUI_CHECK(stage.shown() == "about the label" + rest);
	stage.m_fixture.move(stage.m_fixture.middle(ui_part::badge));
	stage.frame();
	FGUI_CHECK(stage.shown() == "about the badge");
	stage.m_fixture.move({ 400.f, stage.m_fixture.middle(ui_part::badge).m_y }); // beside it
	stage.frame();
	FGUI_CHECK(stage.shown().empty());

	// 512 bytes, but no half of a code point
	stage.m_content = [&] { ui.button("a", "A"); ui.tooltip(std::string(511, 'x') + "\xc3\xa4 and more"); };
	stage.frame();
	stage.over(0, 1.f);
	stage.sleep();
	FGUI_CHECK(joined(stage.shown()) == std::string(511, 'x'));
	stage.m_content = [&] {
		{
			auto off = ui.disabled(true, std::string(509, 'r'));
			ui.button("a", "A");
		}
		ui.tooltip("x\xc3\xa4");
	};
	stage.frame();
	stage.over(0, 1.f);
	stage.sleep();
	FGUI_CHECK(joined(stage.shown()) == std::string(509, 'r') + "x");
}

FGUI_TEST(ui_tip_edges) {
	for (const float scale : { 1.f, 1.25f, 1.5f, 2.f })
		for (const auto target : { s_pointf(800.f, 600.f), s_pointf(360.f, 200.f), s_pointf(120.f, 90.f), s_pointf(24.f, 12.f) }) {
			c_stage stage(scale);
			stage.m_filled = true;
			stage.m_fixture.m_backend->m_width = static_cast<uint32_t>(target.m_x * scale);
			stage.m_fixture.m_backend->m_height = static_cast<uint32_t>(target.m_y * scale);
			s_rectf control;
			stage.m_content = [&] {
				stage.state().add_item("own", ui_role::button, control, control);
				stage.ui().tooltip("A text that is long enough to need more than one line, wherever the control is.");
			};
			const s_pointf size((std::min)(80.f, target.m_x), (std::min)(24.f, target.m_y));
			// also where a part of the control is outside
			for (const float x : { -0.6f * size.m_x, 0.f, (target.m_x - size.m_x) * 0.5f, target.m_x - size.m_x, target.m_x - 0.4f * size.m_x })
				for (const float y : { -0.6f * size.m_y, 0.f, (target.m_y - size.m_y) * 0.5f, target.m_y - size.m_y, target.m_y - 0.4f * size.m_y }) {
					control = s_rectf::from_extent({ x, y }, size);
					const auto seen = s_rectf::from_edges((std::max)(control.m_left, 0.f), (std::max)(control.m_top, 0.f), (std::min)(control.m_right, target.m_x), (std::min)(control.m_bottom, target.m_y));
					stage.m_fixture.move({ -5.f, -5.f });
					stage.frame();
					stage.m_fixture.move(c_ui_fixture::middle(seen));
					stage.frame(1.f);
					stage.sleep();
					const auto tip = stage.tip();
					const auto room = s_rectf::from_edges(0.f, 0.f, target.m_x, target.m_y);
					const bool fits = target.m_x > 100.f;
					if (fits && !inside(tip, room))
						std::printf("scale %g target %g x %g: %g %g %g %g\n", scale, target.m_x, target.m_y, tip.m_left, tip.m_top, tip.m_right, tip.m_bottom);
					FGUI_CHECK(!fits || inside(tip, room));
					FGUI_CHECK(tip.m_left >= 0.f && tip.m_top >= 0.f);
					// where there is room, its control stays visible
					if (target.m_y >= 200.f)
						FGUI_CHECK(apart(tip, control));
					if (fits)
						FGUI_CHECK(glyphs(stage.m_fixture, tip, scale).size() == ink_count(stage.shown()));
				}
		}
}

FGUI_TEST(ui_tip_wrap) {
	c_stage stage;
	stage.settle();
	auto& renderer = *stage.m_fixture.m_renderer;
	const auto show = [&](const std::string& text) {
		stage.away();
		stage.away(1.f);
		stage.m_texts[0] = text;
		stage.over(0);
		stage.sleep();
		return stage.raw();
	};
	// every line has room, its text is not cut
	const auto check_lines = [&](float widest) {
		s_text_desc desc;
		desc.m_family = L"Segoe UI";
		desc.m_size = stage.ui().metrics().m_text_small;
		const auto raw = stage.raw();
		uint32_t count = 0;
		for (size_t at = 0; at <= raw.size(); ++count) {
			const auto end = (std::min)(raw.find('\n', at), raw.size());
			FGUI_CHECK(renderer.measure_text_desc(std::string_view(raw).substr(at, end - at), desc).m_x <= widest);
			at = end + 1;
		}
		FGUI_CHECK(count == stage.state().m_notices.m_lines.m_count && stage.tip().width() <= widest + 20.f + 0.01f);
		return count;
	};

	FGUI_CHECK(show("Save") == "Save" && check_lines(300.f) == 1 && stage.tip().width() < 60.);

	// at spaces, and only there. the words of a line would not have room for one more
	const std::string words = "Turns the shadow of every window off, which saves some time on older cards. Windows  that are  dragged keep theirs.";
	const auto broken = show(words);
	std::printf("%s\n", broken.c_str());
	FGUI_CHECK(check_lines(300.f) >= 2 && check_lines(300.f) <= 4);
	size_t source = 0;
	for (const char c : broken) {
		if (c == '\n') {
			FGUI_CHECK(words[source] == ' ');
			while (words[source] == ' ')
				++source;
		} else {
			FGUI_CHECK(words[source++] == c);
		}
	}
	FGUI_CHECK(source == words.size());

	// own breaks stay, the ones around the text do not
	FGUI_CHECK(show("\none\r\n\ntwo \n") == "one\n\ntwo" && check_lines(300.f) == 3);

	// a word that is wider than a line, without half a code point at the end of one
	std::string umlauts;
	for (int i = 0; i < 120; ++i)
		umlauts += "\xc3\xa4";
	const auto wide = show("so " + umlauts);
	FGUI_CHECK(check_lines(300.f) >= 3 && wide.substr(0, 3) == "so\n");
	for (size_t i = 0; i < wide.size(); ++i)
		FGUI_CHECK(wide[i] != '\n' || i == 2 || (wide[i - 1] == '\xa4' && wide[i + 1] == '\xc3'));

	// a half one is narrower, so it would fit where the room is just right for that
	for (size_t before = 0; before < 12; ++before) {
		const auto shifted = show(std::string(before, 'i') + umlauts);
		for (size_t i = 1; i < shifted.size(); ++i)
			FGUI_CHECK(shifted[i] != '\n' || shifted[i + 1] == '\xc3');
	}

	// no room at all
	stage.change([](s_ui_style& style) { style.m_metrics.m_tooltip_width = 0.f; });
	FGUI_CHECK(show("abc d") == "a\nb\nc\nd");
	stage.change([](s_ui_style& style) { style.m_metrics.m_tooltip_width = 320.f; });

	// bytes that are no text come to an end as well
	for (const char byte : { '\x80', '\xff', '\xc3' }) {
		const auto odd = show(std::string(300, byte));
		FGUI_CHECK(check_lines(300.f) > 2 && odd.size() - static_cast<size_t>(std::count(odd.begin(), odd.end(), '\n')) == 300);
	}

	// more lines than there is room for
	std::string many;
	for (int i = 0; i < 200; ++i)
		many += "a\n";
	auto high = show(many);
	FGUI_CHECK(check_lines(300.f) == ui_line_limit && high.substr(high.size() - 3) == "a.." && inside(stage.tip(), whole));
	stage.m_fixture.m_backend->m_height = 230;
	high = show(many);
	FGUI_CHECK(check_lines(300.f) < 14 && high.substr(high.size() - 2) == ".." && inside(stage.tip(), s_rectf::from_edges(0.f, 0.f, 800.f, 230.f)));
}

// another scale, density or family while it is shown: no delay, no fade, and quiet again
FGUI_TEST(ui_tip_rescale) {
	c_stage stage;
	stage.m_filled = true;
	const auto control = s_rectf::from_edges(10.f, 10.f, 300.f, 100.f);
	stage.m_content = [&] {
		stage.state().add_item("own", ui_role::button, control, control);
		stage.ui().tooltip("A text that is long enough to need more than one line, wherever the control is, at any scale.");
	};
	stage.settle();
	stage.m_fixture.move({ 60.f, 60.f });
	stage.frame();
	stage.sleep();
	const auto check = [&](float scale, bool changed = true) {
		stage.frame();
		FGUI_CHECK(stage.opacity() == 1.f && stage.after() < 0.f && (stage.ui().stats().m_measured > 0) == changed);
		const auto tip = stage.tip();
		FGUI_CHECK(near_to(tip.m_top, control.m_bottom + 4.f, 0.5) && near_to(tip.m_left, control.m_left, 0.5) && tip.width() <= 320.01 && tip.width() > 200.);
		FGUI_CHECK(glyphs(stage.m_fixture, tip, scale).size() == ink_count(stage.shown()));
		stage.frame();
		FGUI_CHECK(stage.ui().stats().m_measured == 0 && same(stage.tip(), tip));
		return tip;
	};
	const auto before = check(1.f, false);
	for (const float scale : { 1.5f, 2.f, 1.f }) {
		// as large as before in logical units, so that nothing but the scale is another one
		stage.m_fixture.m_backend->m_width = static_cast<uint32_t>(800.f * scale);
		stage.m_fixture.m_backend->m_height = static_cast<uint32_t>(600.f * scale);
		FGUI_CHECK(stage.m_fixture.m_renderer->set_dpi_scale(scale));
		check(scale);
	}
	FGUI_CHECK(same(before, check(1.f, false)));
	stage.change([](s_ui_style& style) { style.m_metrics.m_text_small = 18.f; });
	FGUI_CHECK(check(1.f).height() > before.height());
	stage.change([](s_ui_style& style) { style.m_metrics.m_text_small = 12.f; });
	FGUI_CHECK(same(before, check(1.f)));
	stage.change([](s_ui_style& style) { style.m_family = L"Verdana"; });
	FGUI_CHECK(!same(before, check(1.f)));
}

// minimized: nothing is drawn and nobody has to wake, but time goes on
FGUI_TEST(ui_tip_no_target) {
	c_stage stage;
	stage.settle();
	auto& backend = *stage.m_fixture.m_backend;
	const auto hide = [&](bool hidden) {
		backend.m_width = hidden ? 0 : 800;
		backend.m_height = hidden ? 0 : 600;
	};
	stage.over(0);
	stage.ui().notify(ui_level::info, "short", 1.f);
	stage.ui().notify(ui_level::info, "long", 5.f);
	stage.frame(0.1f);
	FGUI_CHECK(stage.after() >= 0.f);
	hide(true);
	for (int i = 0; i < 4; ++i) {
		stage.frame(0.5f);
		FGUI_CHECK(stage.after() < 0.f && !stage.notices() && stage.shown().empty() && glyphs(stage.m_fixture).empty());
	}
	hide(false);
	stage.away(); // a tooltip would begin with its delay again
	FGUI_CHECK(stage.notices() == 1 && stage.notice(0) == "long" && stage.after() >= 0.f);
	FGUI_CHECK(inside(stage.m_fixture.part(ui_part::notification).m_bounds, whole));
	const float left = stage.sleep();
	FGUI_CHECK(left > 2.5f && left < 3.2f);
}

FGUI_TEST(ui_notices) {
	c_stage stage;
	stage.settle();
	auto& ui = stage.ui();
	auto& fixture = stage.m_fixture;
	const char* const texts[] = { "one", "two", "three", "four", "five" };

	// outside of a frame, and the program is told that there is something to draw
	for (const char* const text : texts)
		ui.notify(ui_level::success, std::string(text) + " is a text in a string on the heap", 9.f);
	FGUI_CHECK(stage.after() == 0.f);
	stage.frame(40.f); // it slept, that was not their time
	FGUI_CHECK(stage.after() == 0.f);
	stage.frame(fade / 2.f);
	FGUI_CHECK(stage.notices() == 4 && near_to(fixture.part(ui_part::notification).m_value, 0.5, 0.01) && stage.after() == 0.f);
	stage.frame(fade);
	FGUI_CHECK(stage.notices() == 4 && fixture.part(ui_part::notification).m_value == 1.f && stage.after() > 8.f);

	// at the bottom right, the newest is the lowest
	float bottom = 588.f;
	for (size_t i = 0; i < 4; ++i) {
		const auto& box = fixture.part(ui_part::notification, i);
		FGUI_CHECK(near_to(box.m_bounds.m_right, 788.) && near_to(box.m_bounds.width(), 360.) && near_to(box.m_bounds.m_bottom, bottom));
		FGUI_CHECK(!std::memcmp(&box.m_color, &ui.color(ui_color::status_success), sizeof(s_color)));
		const auto text = stage.notice(static_cast<uint32_t>(3 - i));
		FGUI_CHECK(text == std::string(texts[4 - i]) + " is a text in a string on the heap");
		FGUI_CHECK(glyphs(fixture, box.m_bounds).size() == ink_count("Success" + text));
		bottom = box.m_bounds.m_top - 8.f;
	}

	// a new one of the same text and level starts its time again, and does not fade again
	const std::string last = stage.notice(3);
	stage.frame(8.f);
	ui.notify(ui_level::success, last, 9.f);
	stage.frame();
	FGUI_CHECK(stage.notices() == 4 && fixture.part(ui_part::notification).m_value == 1.f);
	stage.frame(1.f);
	FGUI_CHECK(stage.notices() == 1 && stage.notice(0) == last);
	ui.notify(ui_level::error, last, 9.f);
	stage.frame();
	stage.frame();
	FGUI_CHECK(stage.notices() == 2 && !std::memcmp(&fixture.part(ui_part::notification).m_color, &ui.color(ui_color::status_error), sizeof(s_color)));

	// said in every frame it stays, and the program can still sleep
	for (int i = 0; i < 40; ++i) {
		ui.notify(ui_level::error, last, 1.f);
		stage.frame(0.05f);
	}
	FGUI_CHECK(stage.notices() == 2 && stage.after() > 0.5f);
	ui.notify(ui_level::error, last, 1.f);
	FGUI_CHECK(stage.after() > 0.5f);
	stage.sleep();
	FGUI_CHECK(stage.notices() == 0 && stage.after() < 0.f && glyphs(fixture, s_rectf::from_edges(510.f, 400.f, 800.f, 600.f)).empty());

	// 1 to 10 seconds. it wakes for the fades and the end, and for nothing else
	const float nan = std::numeric_limits<float>::quiet_NaN(), infinity = std::numeric_limits<float>::infinity();
	for (const auto& [wanted, real] : { std::pair(0.f, 1.f), std::pair(-3.f, 1.f), std::pair(nan, 1.f), std::pair(3.5f, 3.5f), std::pair(60.f, 10.f), std::pair(infinity, 10.f) }) {
		ui.notify(ui_level::warning, "short", wanted);
		stage.frame(5.f);
		int frames = 0;
		const float lasted = stage.sleep(&frames);
		if (!near_to(lasted, real, 2.5f * step) || frames > 16)
			std::printf("%g seconds: %g in %d frames\n", wanted, lasted, frames);
		FGUI_CHECK(near_to(lasted, real, 2.5f * step) && frames <= 16 && !stage.notices());
	}

	// a long one is cut between two characters and wrapped, nothing is not said at all
	ui.notify(ui_level::info, {});
	FGUI_CHECK(stage.after() < 0.f);
	ui.notify(ui_level::info, std::string(255, 'x') + ' ' + std::string(255, 'y') + "\xc3\xa4");
	stage.frame();
	stage.frame();
	const auto box = fixture.part(ui_part::notification).m_bounds;
	FGUI_CHECK(stage.notice(0).size() == 511 && inside(box, whole) && glyphs(fixture, box).size() == 510 + 4);

	// without motion at once and in full
	stage.sleep();
	stage.change([](s_ui_style& style) { style.m_motion.m_enabled = false; });
	stage.frame();
	ui.notify(ui_level::info, "still", 1.f);
	stage.frame();
	FGUI_CHECK(fixture.part(ui_part::notification).m_value == 1.f && near_to(stage.after(), 1., 1e-4));
	stage.frame(1.f);
	FGUI_CHECK(!stage.notices() && stage.after() < 0.f);

	ui.notify(ui_level::info, "repeat", 10.f);
	stage.frame();
	FGUI_CHECK(stage.notices() == 1 && stage.after() == 10.f);
	ui.notify(ui_level::info, "repeat", 1.f);
	FGUI_CHECK(stage.after() == 0.f);
	FGUI_CHECK(near_to(stage.sleep(), 1.f, 2.f * step) && !stage.notices());

	// they leave out what the program keeps free at the bottom, also one that hardly fits
	const auto show = [&](std::string_view text) {
		ui.notify(ui_level::info, text, 1.f);
		stage.frame();
		stage.frame();
		const auto place = fixture.part(ui_part::notification).m_bounds;
		stage.frame(1.f);
		return place;
	};
	const auto low = show("short");
	stage.change([](s_ui_style& style) { style.m_metrics.m_notice_bottom = 32.f; });
	stage.frame();
	const auto high = show("short");
	FGUI_CHECK(near_to(low.m_bottom, 588.) && near_to(high.m_bottom, 556.) && near_to(high.height(), low.height()));
	stage.change([](s_ui_style& style) { style.m_metrics.m_notice_bottom = 450.f; });
	stage.frame();
	FGUI_CHECK(inside(show(std::string(250, 'x') + ' ' + std::string(250, 'y')), s_rectf::from_edges(0.f, 0.f, 800.f, 150.f)));
}

FGUI_TEST(ui_notice_dismiss) {
	c_stage stage;
	auto& ui = stage.ui();
	stage.change([](s_ui_style& style) { style.m_motion.m_enabled = false; });
	stage.settle();
	ui.clear_notices();
	FGUI_CHECK(!ui.dismiss_notice() && stage.after() < 0.f);

	for (const char* text : { "one", "two", "three", "four", "five", "five" })
		ui.notify(ui_level::info, text, 6.f);
	FGUI_CHECK(ui.dismiss_notice());
	stage.frame(10.f);
	FGUI_CHECK(stage.notices() == 3 && stage.notice(0) == "two" && stage.notice(2) == "four");
	ui.notify(ui_level::info, "four", 1.f);
	stage.frame();
	FGUI_CHECK(stage.notices() == 3 && stage.after() == 1.f);
	stage.frame(1.f);
	FGUI_CHECK(stage.notices() == 2 && stage.notice(1) == "three");
	FGUI_CHECK(ui.dismiss_notice() && stage.after() == 0.f);
	stage.frame(0.5f);
	FGUI_CHECK(stage.notices() == 1 && stage.notice(0) == "two" && near_to(stage.after(), 4.5f - step, 1e-4));
	ui.clear_notices();
	FGUI_CHECK(stage.after() == 0.f && !ui.dismiss_notice());
	stage.frame();
	FGUI_CHECK(!stage.notices() && stage.after() < 0.f);

	const auto buttons = stage.m_content;
	stage.m_content = [&] {
		buttons();
		ui.notify(ui_level::info, "keep", 3.f);
		ui.notify(ui_level::info, "drop", 1.f);
		FGUI_CHECK(ui.dismiss_notice());
	};
	stage.frame();
	FGUI_CHECK(stage.notices() == 1 && stage.notice(0) == "keep" && stage.after() == 3.f);
	stage.m_content = [&] {
		buttons();
		ui.notify(ui_level::error, "another");
		ui.clear_notices();
		FGUI_CHECK(!ui.dismiss_notice());
	};
	stage.frame();
	FGUI_CHECK(!stage.notices() && stage.after() < 0.f);
}

FGUI_TEST(ui_notice_dismiss_focus) {
	c_stage stage;
	auto& ui = stage.ui();
	auto& fixture = stage.m_fixture;
	stage.m_content = [&, buttons = stage.m_content] {
		buttons();
		if (stage.m_results[0].m_activated)
			FGUI_CHECK(ui.dismiss_notice());
	};
	stage.settle();
	fixture.key(VK_TAB);
	stage.frame();
	ui.notify(ui_level::info, "first", 5.f);
	ui.notify(ui_level::info, "second", 5.f);
	stage.frame(fade);
	stage.frame(fade);
	FGUI_CHECK(stage.notices() == 2 && stage.m_results[0].m_focused);
	ui.clear_notices();
	stage.frame();
	FGUI_CHECK(!stage.notices() && stage.m_results[0].m_focused && !stage.m_results[0].m_activated);
	FGUI_CHECK(near_to(stage.after(), delay - 2.f * fade - step, 1e-4));
	stage.sleep();
	FGUI_CHECK(stage.shown() == "first");

	ui.notify(ui_level::info, "first", 5.f);
	ui.notify(ui_level::info, "second", 5.f);
	fixture.key(VK_SPACE);
	stage.frame();
	FGUI_CHECK(stage.m_results[0].m_focused && stage.m_results[0].m_activated);
	stage.frame(fade);
	FGUI_CHECK(stage.notices() == 1 && stage.notice(0) == "first" && !stage.m_results[0].m_activated);
	FGUI_CHECK(stage.m_results[0].m_focused && fixture.count(ui_part::focus) == 1);

	const auto outside = fixture.middle(ui_part::notification);
	fixture.down(outside);
	fixture.up(outside);
	FGUI_CHECK(ui.dismiss_notice());
	stage.frame();
	FGUI_CHECK(!stage.notices() && !ui.output().m_wants_mouse && !ui.event_used(0) && !ui.event_used(1));
}

FGUI_TEST(ui_notice_dismiss_painter) {
	c_stage stage;
	int calls = 0;
	stage.change([&](s_ui_style& style) {
		style.m_motion.m_enabled = false;
		style.set_painter(ui_part::notification, [](c_ui_context& ui, const s_ui_paint& paint, void* user) {
			++*static_cast<int*>(user);
			FGUI_CHECK(!ui.dismiss_notice());
			ui.clear_notices();
			ui.notify(ui_level::error, "extra");
			ui.paint_default(paint);
		}, &calls);
	});
	stage.settle();
	stage.ui().notify(ui_level::info, "first", 3.f);
	stage.ui().notify(ui_level::info, "second", 3.f);
	stage.frame();
	FGUI_CHECK(calls == 2 && stage.after() == 3.f && stage.state().m_notices.m_count == 2);
	FGUI_CHECK(stage.notice(0) == "first" && stage.notice(1) == "second");
	FGUI_CHECK(stage.ui().dismiss_notice());
	stage.frame();
	FGUI_CHECK(calls == 3 && stage.notice(0) == "first");
}

// whatever a program sets as the room below them, a short one is seen in full
FGUI_TEST(ui_notice_room) {
	for (const auto& target : { vec2i(800, 600), vec2i(300, 200) })
		for (const float room : { -50.f, 0.f, 60.f, 590.f, 1000.f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity() }) {
			c_stage stage;
			auto& fixture = stage.m_fixture;
			fixture.m_backend->m_width = static_cast<uint32_t>(target.x);
			fixture.m_backend->m_height = static_cast<uint32_t>(target.y);
			stage.change([&](s_ui_style& style) { style.m_metrics.m_notice_bottom = room; });
			stage.settle();
			stage.ui().notify(ui_level::info, "short", 1.f);
			stage.frame();
			stage.frame();
			FGUI_CHECK(stage.notices() == 1);
			const auto place = fixture.part(ui_part::notification).m_bounds;
			FGUI_CHECK(inside(place, s_rectf::from_edges(0.f, 0.f, static_cast<float>(target.x), static_cast<float>(target.y))) && place.height() > 40.);
			if (!(room > 60.f) || std::isinf(room))
				FGUI_CHECK(near_to(place.m_bottom, target.y - 12. - (room == 60.f ? 60. : 0.)));
		}
}

// the first line can be the program's own, in its language
FGUI_TEST(ui_notice_heading) {
	c_stage stage;
	stage.settle();
	auto& ui = stage.ui();
	auto& fixture = stage.m_fixture;
	const auto show_two = [&] { stage.frame(); stage.frame(0.1f); stage.frame(0.1f); };
	const auto drawn = [&](size_t index) { return glyphs(fixture, fixture.part(ui_part::notification, index).m_bounds); };

	ui.notify(ui_level::error, "text", 9.f);
	show_two();
	FGUI_CHECK(stage.notices() == 1 && drawn(0).size() == ink_count("Errortext"));
	const auto plain = fixture.part(ui_part::notification).m_bounds;

	// copied, in the color of the level, over the text as before
	ui.notify(ui_level::error, "text", 9.f, std::string("F\xc3\xbcr ") + "einen Fehler, der auf dem Heap liegt");
	show_two();
	const auto own = fixture.part(ui_part::notification).m_bounds;
	const auto shapes = drawn(0);
	const auto& error = ui.color(ui_color::status_error);
	FGUI_CHECK(stage.notices() == 2 && shapes.size() == ink_count("Fur einen Fehler, der auf dem Heap liegt" "text"));
	FGUI_CHECK(same(own, plain) && near_to(shapes[0].clr.x, error.m_r, 1e-4) && near_to(shapes[0].clr.y, error.m_g, 1e-4));

	// the same again starts its time again, another heading is another notification
	ui.notify(ui_level::error, "text", 9.f, "F\xc3\xbcr einen Fehler, der auf dem Heap liegt");
	show_two();
	FGUI_CHECK(stage.notices() == 2);
	ui.notify(ui_level::error, "text", 9.f, "Fehler");
	ui.notify(ui_level::error, "text", 9.f);
	show_two();
	FGUI_CHECK(stage.notices() == 4 && drawn(0).size() == ink_count("Errortext") && drawn(1).size() == ink_count("Fehlertext"));

	// one line in any case, and never outside of the box
	for (const auto& heading : { std::string(100, 'm'), std::string("two\nlines"), std::string(127, 'i') + "\xc3\xa4" }) {
		ui.notify(ui_level::error, "text", 9.f, heading);
		show_two();
		const auto box = fixture.part(ui_part::notification).m_bounds;
		FGUI_CHECK(same(box, plain));
		const auto all = drawn(0);
		FGUI_CHECK(all.size() > 6 && all.size() < heading.size() + 6 && (heading != "two\nlines" || all.size() == ink_count("two..text")));
		for (const auto& shape : all)
			FGUI_CHECK(shape.pos.x >= box.m_left + 12.f - 1.f && shape.pos.x + shape.size.x <= box.m_right - 12.f + 1.f);
	}
	FGUI_CHECK(stage.state().m_notices.m_list[3].m_heading_size == 127);

	// nothing is measured for one that stands
	stage.frame();
	FGUI_CHECK(ui.stats().m_measured == 0);
}

// what nobody could see is no heading, and no notification
FGUI_TEST(ui_notice_blank) {
	c_stage stage;
	stage.settle();
	auto& ui = stage.ui();
	auto& fixture = stage.m_fixture;
	const auto& own = stage.state().m_notices;
	const auto show_all = [&] { stage.frame(); stage.frame(0.1f); stage.frame(0.1f); };
	const auto drawn = [&](size_t index) { return glyphs(fixture, fixture.part(ui_part::notification, index).m_bounds).size(); };

	const std::string empties[] = { "", " ", "    ", "\n", "\n\r\n", "\t", " \t \r\n ", std::string(600, ' '), std::string(600, ' ') + "beyond what is kept" };
	for (const auto& text : empties) {
		ui.notify(ui_level::error, text, 9.f);
		if (text.size() < 512)
			ui.notify(ui_level::error, text, 9.f, text);
		FGUI_CHECK(!own.m_count && stage.after() < 0.f);
		stage.frame();
		FGUI_CHECK(!own.m_count && stage.after() < 0.f && !stage.notices());
	}

	// none of them takes a place from one that is there, or gives it more time
	for (const char* const text : { "one", "two", "three", "four" })
		ui.notify(ui_level::info, text, 9.f);
	show_all();
	const float left = stage.after();
	for (const auto& text : empties)
		ui.notify(ui_level::error, text, 9.f);
	FGUI_CHECK(stage.after() == left && stage.notices() == 4 && stage.notice(0) == "one" && stage.notice(3) == "four");
	stage.sleep();

	// the level instead of a heading like that, and it is the same notification as without one
	for (const char* const heading : { "", " ", "\n", " \t\r\n " }) {
		ui.notify(ui_level::error, "text", 9.f, heading);
		show_all();
		FGUI_CHECK(stage.notices() == 1 && drawn(0) == ink_count("Errortext"));
	}
	const auto both = fixture.part(ui_part::notification).m_bounds;
	// what is around a heading does not hide it
	ui.notify(ui_level::error, "text", 9.f, " \n Heading \n");
	ui.notify(ui_level::error, "text", 9.f, "Heading");
	show_all();
	FGUI_CHECK(stage.notices() == 2 && drawn(0) == ink_count("Headingtext"));

	// only a heading: one line, and room for no other
	ui.notify(ui_level::error, " \n", 9.f, "Heading");
	show_all();
	const auto alone = fixture.part(ui_part::notification).m_bounds;
	FGUI_CHECK(stage.notices() == 3 && drawn(0) == ink_count("Heading") && near_to(alone.height(), 24. + (both.height() - 24.) / 2., 1.));
	stage.frame();
	FGUI_CHECK(ui.stats().m_measured == 0);
	stage.sleep();
	FGUI_CHECK(!stage.notices() && stage.after() < 0.f);
}

// the time of what was shown goes on while nobody looks
FGUI_TEST(ui_notice_hidden) {
	c_stage stage;
	stage.settle();
	auto& ui = stage.ui();
	ui.notify(ui_level::info, "before", 10.f);
	stage.frame();
	stage.frame();
	FGUI_CHECK(stage.notices() == 1);
	for (int i = 0; i < 3; ++i)
		stage.m_fixture.frame_without_ui();
	stage.frame(60.f);
	FGUI_CHECK(!stage.notices() && !stage.state().m_notices.m_count && stage.after() < 0.f);

	// said while hidden, nobody has seen it yet
	stage.m_fixture.frame_without_ui();
	ui.notify(ui_level::info, "meanwhile", 1.f);
	stage.frame(60.f);
	stage.frame();
	FGUI_CHECK(stage.notices() == 1);

	// frames that the renderer leaves out count
	stage.m_fixture.m_backend->skip(true);
	for (int i = 0; i < 3; ++i)
		stage.frame(0.4f);
	stage.m_fixture.m_backend->skip(false);
	stage.frame();
	FGUI_CHECK(!stage.notices());

	// a target that is too small for all of them shows the newest
	for (const char* const text : { "one", "two", "three", "four" })
		ui.notify(ui_level::info, text, 5.f);
	stage.m_fixture.m_backend->m_height = 150;
	stage.frame();
	stage.frame();
	FGUI_CHECK(stage.notices() == 2);
	for (size_t i = 0; i < 2; ++i)
		FGUI_CHECK(inside(stage.m_fixture.part(ui_part::notification, i).m_bounds, s_rectf::from_edges(0.f, 0.f, 800.f, 150.f)));
	stage.m_fixture.m_backend->m_width = 60;
	stage.frame();
	FGUI_CHECK(!stage.notices());
	stage.m_fixture.m_backend->m_width = 800;
	stage.m_fixture.m_backend->m_height = 600;
	stage.frame();
	FGUI_CHECK(stage.notices() == 4);
}

FGUI_TEST(ui_notice_input) {
	c_stage stage;
	stage.m_bounds = s_rectf::from_edges(440.f, 420.f, 800.f, 600.f);
	stage.settle();
	auto& ui = stage.ui();
	auto& fixture = stage.m_fixture;
	fixture.key(VK_TAB);
	stage.frame();
	fixture.key(VK_TAB);
	stage.frame();
	FGUI_CHECK(stage.m_results[1].m_focused);
	for (const char* const text : { "one", "two", "three", "four" })
		ui.notify(ui_level::warning, text, 10.f);
	stage.frame();
	stage.frame();
	FGUI_CHECK(stage.notices() == 4 && stage.m_results[1].m_focused && fixture.count(ui_part::focus) == 1);

	// what lies below one is hovered, pressed and scrolled as before
	const auto place = stage.button(2);
	size_t covering = 0;
	for (size_t i = 0; i < 4; ++i)
		covering += fixture.part(ui_part::notification, i).m_bounds.contains(place);
	FGUI_CHECK(covering == 1);
	fixture.click(place);
	stage.frame();
	FGUI_CHECK(stage.m_results[2].m_activated && stage.m_results[2].m_hovered && stage.m_results[2].m_focused);
	fixture.key(VK_TAB);
	stage.frame();
	FGUI_CHECK(stage.m_results[0].m_focused);

	// beside the window they lie over the application, and that gets the press
	const s_pointf outside(600.f, 400.f);
	FGUI_CHECK(fixture.part(ui_part::notification, 2).m_bounds.contains(outside) || fixture.part(ui_part::notification, 3).m_bounds.contains(outside));
	fixture.move(outside);
	stage.frame();
	FGUI_CHECK(!ui.output().m_wants_mouse && !ui.event_used(0));
	fixture.down(outside);
	fixture.up(outside);
	stage.frame();
	FGUI_CHECK(!ui.output().m_wants_mouse && !ui.output().m_wants_keyboard && !ui.event_used(0) && !ui.event_used(1));

	// a tooltip lies over the next button, that is there all the same
	c_stage tips;
	tips.settle();
	tips.over(0);
	tips.sleep();
	const auto tip = tips.tip();
	const s_pointf covered(tip.m_left + 5.f, tips.button(1).m_y);
	FGUI_CHECK(tip.contains(covered));
	tips.m_fixture.click(covered);
	tips.frame();
	FGUI_CHECK(tips.m_results[1].m_activated && tips.shown().empty());
}

// they lie over every window, the notifications over the tooltip
FGUI_TEST(ui_notice_order) {
	c_stage stage;
	stage.m_filled = true;
	auto tool = s_rectf::from_edges(400.f, 300.f, 780.f, 580.f);
	const auto control = s_rectf::from_edges(420.f, 420.f, 700.f, 440.f);
	stage.m_content = [&] {
		s_ui_window_desc desc;
		desc.m_placement = &tool;
		if (auto opened = stage.ui().window("tool", "Tool", desc)) {
			stage.state().add_item("own", ui_role::button, control, control);
			stage.ui().tooltip("mmmm");
		}
	};
	stage.settle();
	stage.m_fixture.move(c_ui_fixture::middle(control));
	stage.frame();
	stage.sleep();
	for (int i = 0; i < 3; ++i)
		stage.ui().notify(ui_level::error, std::string(size_t(i) + 1, 'w'), 5.f);
	stage.frame();
	stage.frame(0.2f);
	const auto& fixture = stage.m_fixture;
	const size_t tip = fixture.drawn_before(stage.tip());
	FGUI_CHECK(tip > fixture.drawn_before(tool) && fixture.drawn_before(tool) > fixture.drawn_before(whole));
	const auto all = glyphs(fixture);
	const size_t notes = 3 * 5 + 6;
	FGUI_CHECK(all.size() > notes + 4 && stage.notices() == 3);
	for (size_t i = 0; i < notes; ++i) {
		const auto& glyph = all[all.size() - 1 - i];
		const s_pointf middle(glyph.pos.x + glyph.size.x * 0.5f, glyph.pos.y + glyph.size.y * 0.5f);
		FGUI_CHECK(fixture.part(ui_part::notification, i < 6 ? 2 : i < 13 ? 1 : 0).m_bounds.contains(middle));
	}
	for (size_t i = notes; i < notes + 4; ++i)
		FGUI_CHECK(std::abs(all[all.size() - 1 - i].pos.y - stage.tip().m_top - 11.f) < 8.f);
}

// L29, with everything of this file on the screen
FGUI_TEST(ui_notice_quiet) {
	c_stage stage;
	auto& ui = stage.ui();
	const std::string text = "A text that is long enough to need more than one line, wherever the control is, at any scale.";
	stage.m_content = [&] {
		{
			auto off = ui.disabled(true, "A reason");
			ui.button("a", "A");
		}
		ui.tooltip(text);
		ui.section("Section");
		ui.progress(0.4f, "Progress");
		ui.progress(0.4f);
		ui.badge("Badge", ui_color::status_warning);
	};
	stage.settle();
	stage.over(0);
	stage.sleep();
	for (const char* const each : { "one", "two", "three", "four" })
		ui.notify(ui_level::warning, each + text, 10.f);
	stage.frame();
	stage.frame(0.1f);
	stage.frame(0.1f);
	FGUI_CHECK(stage.notices() == 4 && !stage.shown().empty());
	auto& fixture = stage.m_fixture;
	fixture.m_log = fixture.m_backend->m_keep = false;
	const auto middle = stage.state().m_tip.m_bounds;
#ifdef _DEBUG
	{
		const c_allocation_watch watch;
		const auto something = std::make_unique<int>(1);
		FGUI_CHECK(something && !watch.none());
	}
#endif
	{
		const c_allocation_watch watch;
		for (int i = 0; i < 60; ++i) {
			fixture.move({ middle.m_left + 20.f + i * 3.f, middle.m_top + 10.f + (i % 5) });
			stage.frame();
			FGUI_CHECK(ui.stats().m_measured == 0 && watch.none() && stage.after() > 1.f);
		}

		// not for one that comes back either
		for (int i = 0; i < 60; ++i) {
			fixture.move(i % 20 < 5 ? nowhere : c_ui_fixture::middle(middle));
			stage.frame(0.05f);
			FGUI_CHECK(ui.stats().m_measured == 0 && watch.none());
		}
	}
	FGUI_CHECK(stage.state().m_notices.m_shown);
}

FGUI_TEST(ui_progress) {
	c_stage stage;
	auto& ui = stage.ui();
	auto& fixture = stage.m_fixture;
	float value = 0.25f;
	bool off = false;
	stage.m_content = [&] {
		auto disabled = ui.disabled(off, "why");
		ui.progress(value, "Loading");
		ui.progress(value);
		ui.button("a", "A");
	};
	stage.settle();
	const auto button = fixture.part(ui_part::button).m_bounds;
	const auto labelled = fixture.part(ui_part::track, 0), bare = fixture.part(ui_part::track, 1);
	FGUI_CHECK(near_to(labelled.m_bounds.m_right, button.m_right) && near_to(labelled.m_bounds.m_left, button.m_left + button.width() * 0.4) && near_to(labelled.m_bounds.height(), 6.));
	FGUI_CHECK(near_to(bare.m_bounds.m_left, button.m_left) && near_to(bare.m_bounds.m_right, button.m_right) && near_to(bare.m_bounds.m_top - labelled.m_bounds.m_top, 32.));
	FGUI_CHECK(labelled.m_value == 0.f && labelled.m_value_end == 0.25f && labelled.m_enabled && stage.after() < 0.f);
	FGUI_CHECK(glyphs(fixture, s_rectf::from_edges(button.m_left, labelled.m_bounds.m_top - 11.f, labelled.m_bounds.m_left, labelled.m_bounds.m_bottom + 11.f)).size() == 7);
	for (const auto& [given, drawn] : { std::pair(-1.f, 0.f), std::pair(7.f, 1.f), std::pair(std::numeric_limits<float>::quiet_NaN(), 0.f) }) {
		value = given;
		stage.frame();
		FGUI_CHECK(fixture.part(ui_part::track).m_value_end == drawn);
	}
	FGUI_CHECK(ui.stats().m_items == 3 && !fixture.count(ui_part::focus));

	// a narrow one has the label above it. what is off says why, like a label only where it is told to
	stage.m_bounds = s_rectf::from_edges(100.f, 100.f, 300.f, 400.f);
	off = true;
	stage.settle();
	const auto narrow = fixture.part(ui_part::track, 0);
	FGUI_CHECK(!narrow.m_enabled && near_to(narrow.m_bounds.m_left, 113.) && near_to(narrow.m_bounds.m_right, 287.) && near_to(narrow.m_bounds.m_top, 140.f + 12.f + 22.f + 3.f));
	FGUI_CHECK(fixture.part(ui_part::track, 1).m_bounds.m_top > narrow.m_bounds.m_bottom + 4.f);
}

FGUI_TEST(ui_badge) {
	c_stage stage;
	auto& ui = stage.ui();
	auto& fixture = stage.m_fixture;
	std::string text = "Not verified";
	auto role = ui_color::status_warning;
	bool off = false;
	float asked = 0.f;
	stage.m_content = [&] {
		auto disabled = ui.disabled(off);
		stage.state().m_layout.m_asked = 0.f; // like a content track
		ui.badge(text, role);
		asked = stage.state().m_layout.m_asked;
		ui.section("Status");
		ui.section({});
	};
	stage.settle();
	const auto badge = fixture.part(ui_part::badge);
	float width = 0.f;
	fixture.frame([&] { width = ui.measure(text, { ui_color::text_primary, ui_align::start, true }).m_x; });
	stage.frame();
	FGUI_CHECK(near_to(badge.m_bounds.width(), width + 16.) && near_to(badge.m_bounds.height(), 18.) && near_to(badge.m_bounds.m_left, 113.) && near_to(asked, width + 16.));
	const auto drawn = glyphs(fixture, badge.m_bounds);
	const auto& warning = ui.color(ui_color::status_warning);
	FGUI_CHECK(drawn.size() == 11 && drawn[0].clr.x == warning.m_r && badge.m_color.m_g == warning.m_g);

	// small text, then a line to the end
	const auto line = fixture.part(ui_part::separator, 0).m_bounds, bare = fixture.part(ui_part::separator, 1).m_bounds;
	const auto label = glyphs(fixture, s_rectf::from_edges(113.f, line.m_top - 10.f, line.m_left, line.m_bottom + 10.f));
	FGUI_CHECK(label.size() == 6 && near_to(line.m_right, 487.) && near_to(line.height(), 1.) && line.m_left - (label.back().pos.x + label.back().size.x) > 6.f);
	FGUI_CHECK(near_to(bare.m_left, 113.) && near_to(bare.m_right, 487.) && near_to(bare.m_top - line.m_top, 32.));
	FGUI_CHECK(label[0].clr.x == ui.color(ui_color::text_muted).m_r);

	// one that is too long is cut inside of its capsule and can be read
	text = std::string(200, 'm');
	stage.frame();
	const auto cut = fixture.part(ui_part::badge).m_bounds;
	FGUI_CHECK(near_to(cut.m_right, 487.));
	fixture.move(c_ui_fixture::middle(cut));
	stage.frame(1.f);
	stage.sleep();
	auto told = stage.shown();
	told.erase(std::remove(told.begin(), told.end(), ' '), told.end());
	FGUI_CHECK(told == text);

	text = "x";
	off = true;
	role = ui_color::count;
	stage.frame();
	FGUI_CHECK(!fixture.part(ui_part::badge).m_enabled && fixture.part(ui_part::badge).m_color.m_r == ui.color(ui_color::text_disabled).m_r);
	off = false;
	stage.frame();
	FGUI_CHECK(fixture.part(ui_part::badge).m_color.m_r == ui.color(ui_color::status_info).m_r);
	text.clear();
	stage.frame();
	FGUI_CHECK(!fixture.count(ui_part::badge) && near_to(fixture.part(ui_part::separator, 0).m_bounds.m_top, line.m_top));

	// more room above one than below it, but none is added at the start
	stage.m_content = [&] {
		ui.section("Status");
		ui.button("a", "A");
		ui.section("Status");
	};
	stage.settle();
	const auto between = fixture.part(ui_part::button).m_bounds;
	const auto above = fixture.part(ui_part::separator, 0).m_bounds, below = fixture.part(ui_part::separator, 1).m_bounds;
	FGUI_CHECK(near_to(c_ui_fixture::middle(above).m_y, stage.m_bounds.m_top + 40. + 12. + 10.));
	FGUI_CHECK(near_to(between.m_top - c_ui_fixture::middle(above).m_y, 16.) && near_to(c_ui_fixture::middle(below).m_y - between.m_bottom, 24.));

	// outside of a window nobody knows where
	fixture.begin();
	ui.badge("x");
	ui.section("x");
	ui.progress(1.f);
	ui.tooltip("x");
	fixture.end();
	FGUI_CHECK(ui.stats().m_problem_count == 4 && ui.problem(0).m_problem == ui_problem::frame_misuse);
}

// needs a device ---------------------------------------------------------------------------------------------------

namespace {
	constexpr UINT pixel_width = 480, pixel_height = 320; // logical

	using show_frame = std::function<pixels(const std::function<void()>& draw)>;

	// a tooltip in the middle of its fade and after it, over a button, and two notifications
	std::vector<pixels> notice_pixels(c_context& context, float scale, const show_frame& show_on) {
		std::vector<pixels> frames;
		c_ui_context ui;
		auto& renderer = *context.get_renderer();
		FGUI_CHECK(renderer.set_dpi_scale(scale));
		std::vector<s_ui_paint> parts;
		auto style = ui.style();
		style.m_painter = [](c_ui_context& owner, const s_ui_paint& paint, void* user) {
			static_cast<std::vector<s_ui_paint>*>(user)->push_back(paint);
			owner.paint_default(paint);
		};
		style.m_painter_user = &parts;
		ui.set_style(style);

		auto placement = s_rectf::from_edges(20.f, 20.f, 300.f, 220.f);
		const auto frame = [&](float elapsed) {
			frames.push_back(show_on([&] {
				parts.clear();
				ui.begin_frame(renderer, elapsed);
				s_ui_window_desc desc;
				desc.m_placement = &placement;
				if (auto opened = ui.window("w", "Window", desc)) {
					ui.button("a", "A");
					ui.tooltip("A tooltip that lies over the next button and has two lines of text.");
					ui.button("b", "B");
					ui.progress(0.5f, "Progress");
					ui.section("Section");
					ui.badge("Badge", ui_color::status_warning);
				}
				ui.end_frame();
			}));
		};
		const auto part = [&](ui_part which) {
			for (const auto& paint : parts)
				if (paint.m_part == which)
					return paint.m_bounds;
			FGUI_CHECK(!"no such part");
			return s_rectf{};
		};
		const auto at = [&](float x, float y) {
			const auto column = static_cast<size_t>(std::floor(x * scale)), row = static_cast<size_t>(std::floor(y * scale));
			return frames.back().at(row * static_cast<size_t>(pixel_width * scale) + column);
		};
		const auto is = [&](const rgba& pixel, ui_color role) {
			const auto& color = ui.color(role);
			const float wanted[] = { color.m_r, color.m_g, color.m_b };
			for (int c = 0; c < 3; ++c)
				if (std::abs(pixel[c] - static_cast<int>(std::lround(wanted[c] * 255.f))) > 1)
					return false;
			return true;
		};

		for (int i = 0; i < 3; ++i)
			frame(step);
		s_input_event event;
		event.m_type = input_event_type::mouse_move;
		event.m_has_position = true;
		event.m_position = vec2i(static_cast<int>(100.f * scale), static_cast<int>(86.f * scale));
		context.get_input().push(event);
		frame(step);
		frame(0.36f);
		frame(fade / 2.f);
		const auto half = part(ui_part::tooltip);
		FGUI_CHECK(!is(at(half.m_left + 5.f, half.m_top + 4.f), ui_color::surface_popup));
		ui.notify(ui_level::error, "The file is in use by another program.", 10.f);
		ui.notify(ui_level::info, "Saved.", 10.f);
		frame(0.1f);
		frame(0.1f);
		frame(0.1f);
		const auto tip = part(ui_part::tooltip);
		FGUI_CHECK(is(at(tip.m_left + 5.f, tip.m_top + 4.f), ui_color::surface_popup) && is(at(tip.m_left + 5.f, tip.m_bottom - 4.f), ui_color::surface_popup));
		FGUI_CHECK(is(at(static_cast<float>(tip.m_left + tip.width() * 0.5), tip.m_top + 0.5f), ui_color::border_strong));

		// the names of the levels in their colors, on a plane of one color
		for (const auto role : { ui_color::status_error, ui_color::status_info }) {
			size_t found = 0;
			for (const auto& pixel : frames.back())
				found += is(pixel, role);
			FGUI_CHECK(found > 4);
		}
		return frames;
	}

	std::vector<pixels> notice_pixels_dx11(c_dx11_host& host) {
		c_context context;
		FGUI_RESULT(initialize_hosted(context, host.config()), ok);
		std::vector<pixels> all;
		for (const float scale : { 1.f, 1.5f }) {
			const auto target = host.make_target(UINT(pixel_width * scale), UINT(pixel_height * scale));
			for (auto& frame : notice_pixels(context, scale, [&](const std::function<void()>& draw) {
					host.clear(target, background);
					FGUI_RESULT(begin_frame_hosted(context, target.frame()), ok);
					draw();
					FGUI_RESULT(end_frame_hosted(context), ok);
					return host.read(target);
				}))
				all.push_back(std::move(frame));
		}
		FGUI_RESULT(shutdown_hosted(context), ok);
		return all;
	}
}

FGUI_TEST(ui_pixels_notices_dx11) {
	if (!owned_worker("ui_pixels_notices_dx11"))
		return;
	c_dx11_host host;
	notice_pixels_dx11(host);
	host.finish();
}

// the same checks, and the same pixels as DX11
FGUI_DX12_TEST(ui_pixels_notices_dx12) {
	c_dx12_host host;
	c_dx12_ui hosted(host);
	hosted.start();
	hosted.loose();
	std::vector<pixels> frames;
	for (const float scale : { 1.f, 1.5f }) {
		const auto target = host.make_target(UINT(pixel_width * scale), UINT(pixel_height * scale));
		for (auto& frame : notice_pixels(hosted.context(), scale, [&](const std::function<void()>& draw) { return host.read(show(host, hosted, target, draw)); }))
			frames.push_back(std::move(frame));
	}
	host.check();
	hosted.shutdown();
	finish(host);

	std::vector<pixels> reference;
	{
		const c_host_scope scope;
		c_dx11_host other;
		reference = notice_pixels_dx11(other);
		other.finish();
	}
	FGUI_CHECK(frames.size() == reference.size());
	int worst = 0;
	for (size_t i = 0; i < frames.size(); ++i) {
		FGUI_CHECK(frames[i].size() == reference[i].size());
		for (size_t p = 0; p < frames[i].size(); ++p)
			for (int c = 0; c < 4; ++c)
				worst = (std::max)(worst, std::abs(frames[i][p][c] - reference[i][p][c]));
	}
	FGUI_CHECK(worst <= 1);
}
