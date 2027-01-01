#include "ui_fixture.h"
#include "../flashgui/ui_values.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <initializer_list>
#include <limits>
#include <map>
#include <string>
#include <vector>

// what an application may rely on, whatever comes together in one frame. found by a review, and by the random run at the end
namespace {
	using namespace fgui;
	using namespace fgui::tests;

	constexpr s_pointf nowhere(780.f, 590.f);
	constexpr s_ui_range hundred(0.f, 100.f, 1.f);

	// the clipboard of these tests, never that of the user
	struct s_clip {
		std::string m_text;

		s_ui_config config() {
			s_ui_config config;
			config.m_get_clipboard = [](std::string& text, void* user) {
				text += static_cast<s_clip*>(user)->m_text;
				return true;
			};
			config.m_set_clipboard = [](std::string_view text, void* user) {
				static_cast<s_clip*>(user)->m_text = text;
				return true;
			};
			config.m_clipboard_user = this;
			return config;
		}
	};

	uint64_t id_of(std::initializer_list<c_ui_key> path) {
		uint64_t id = 0;
		for (const auto& key : path)
			id = &key + 1 == path.end() ? key.hash(id) : scope_hash(key, id);
		return id;
	}

	struct s_bench {
		s_clip m_clip;
		c_ui_fixture m_fixture;
		c_ui_context& m_ui = m_fixture.m_ui;
		s_ui_state& m_state = s_ui_access::state(m_ui);
		s_rectf m_bounds = s_rectf::from_edges(100.f, 20.f, 520.f, 590.f);
		std::function<void()> m_draw; // in the window

		explicit s_bench(float scale = 1.f) : m_fixture(scale, m_clip.config()) {}

		void operator()() {
			s_ui_window_desc desc;
			desc.m_placement = &m_bounds;
			if (auto opened = m_ui.window("w", "Window", desc))
				m_draw();
		}
		void frame(int count = 1) {
			for (int i = 0; i < count; ++i)
				m_fixture.frame(*this);
		}
		void settle() { m_fixture.settle(*this); }
		void press(uint8_t key, uint8_t modifiers = 0) {
			m_fixture.key(key, modifiers);
			frame();
		}
		void text(char32_t code) {
			s_input_event event;
			event.m_type = input_event_type::text;
			event.m_codepoint = code;
			m_fixture.m_input.push(event);
		}
		void type(std::string_view ascii) {
			for (const char c : ascii)
				text(static_cast<char32_t>(static_cast<uint8_t>(c)));
		}
		bool editing() const { return m_state.m_exclusive.m_id != 0; }
		bool free() const { return !editing() && !m_ui.output().m_wants_text && !m_state.m_press && !m_state.m_drag.m_id && !m_state.m_step.m_id; }
	};

	// an application that saves when it is told to. the rule: what it saved is what stands, but for an edit that goes on
	struct s_saver {
		double m_saved = 0.;
		int m_saves = 0, m_cancels = 0;

		template <typename t>
		void see(const s_ui_result& result, const t& value) {
			FGUI_CHECK(!(result.m_committed && result.m_cancelled));
			if (result.m_committed) {
				m_saved = static_cast<double>(value);
				++m_saves;
			}
			if (result.m_cancelled) {
				++m_cancels;
				FGUI_CHECK(static_cast<double>(value) == m_saved);
			}
		}
	};

	s_pointf on_track(const c_ui_fixture& fixture, float share, size_t index = 0) {
		const auto& track = fixture.part(ui_part::track, index).m_bounds;
		return { track.m_left + 2.f + share * (static_cast<float>(track.width()) - 4.f), c_ui_fixture::middle(track).m_y };
	}
}

// a commit is final. what a key began that is still down cannot take it back
FGUI_TEST(ui_commit_final) {
	enum class ender { escape, focus_loss, disabled, release };
	for (const auto end : { ender::escape, ender::focus_loss, ender::disabled, ender::release })
		for (const bool repeats : { false, true }) {
			s_bench bench;
			auto& fixture = bench.m_fixture;
			float value = 50.f;
			bool off = false;
			s_saver saver{ 50. };
			bench.m_draw = [&] {
				auto locked = bench.m_ui.disabled(off);
				saver.see(bench.m_ui.slider("s", "Slider", value, hundred), value);
			};
			bench.settle();
			bench.press(VK_TAB);
			fixture.key_down(VK_RIGHT);
			bench.frame();
			FGUI_CHECK(value == 51.f && saver.m_saves == 0);
			bench.type("7");
			bench.frame(2);
			FGUI_CHECK(value == 51.f && saver.m_saved == 51. && bench.editing());
			fixture.key_down(VK_RIGHT, 0, true); // of the text now
			bench.press(VK_RETURN);
			FGUI_CHECK(value == 7.f && saver.m_saved == 7. && saver.m_saves == 2);
			if (repeats) {
				fixture.key_down(VK_RIGHT, 0, true);
				fixture.key_down(VK_RIGHT, 0, true);
				bench.frame();
				FGUI_CHECK(value == 9.f && saver.m_saves == 2);
			}
			if (end == ender::escape)
				fixture.key(VK_ESCAPE);
			else if (end == ender::focus_loss)
				fixture.m_input.clear_for(input_cancel::focus_loss);
			else if (end == ender::release)
				fixture.key_up(VK_RIGHT);
			off = end == ender::disabled;
			bench.frame(2);
			const bool stays = repeats && end == ender::release;
			FGUI_CHECK(value == (stays ? 9.f : 7.f) && saver.m_saved == value && saver.m_cancels == (repeats && !stays) && bench.free());
			// after Escape its repeats are silent
			if (end == ender::escape && repeats) {
				fixture.key_down(VK_RIGHT, 0, true);
				bench.frame();
				FGUI_CHECK(value == 7.f);
			}
		}

	// a stepper, with a key held over clicks on its sign, on its box, and over one that is let go elsewhere
	s_bench bench;
	auto& fixture = bench.m_fixture;
	int value = 3;
	s_saver saver{ 3. };
	bench.m_draw = [&] { saver.see(bench.m_ui.stepper("s", "Stepper", value, { 0, 10 }), value); };
	bench.settle();
	bench.press(VK_TAB);
	fixture.key_down(VK_UP);
	bench.frame();
	const auto box = fixture.part(ui_part::field).m_bounds;
	const s_pointf plus(box.m_right - 4.f, fixture.middle(box).m_y);
	fixture.click(plus);
	bench.frame();
	FGUI_CHECK(value == 4 && saver.m_saved == 4. && saver.m_saves == 1);
	bench.frame();
	FGUI_CHECK(value == 5 && saver.m_saves == 2);
	fixture.click(plus);
	bench.frame();
	FGUI_CHECK(value == 6 && saver.m_saves == 3);
	bench.press(VK_ESCAPE);
	FGUI_CHECK(value == 6 && saver.m_cancels == 0);
	fixture.key_down(VK_UP, 0, true);
	bench.frame();
	FGUI_CHECK(value == 7 && saver.m_saves == 3);
	fixture.down(plus);
	bench.frame(2);
	fixture.up(nowhere);
	fixture.key_up(VK_UP);
	bench.frame(2);
	FGUI_CHECK(value == 7 && saver.m_saved == 7. && saver.m_saves == 4 && bench.free());

	// in a popup: the first Escape after that is not for the slider any more
	float inside = 50.f;
	bool ask = true;
	bench.m_draw = [&] {
		if (std::exchange(ask, false))
			bench.m_ui.open_popup("p");
		if (auto popup = bench.m_ui.popup("p"))
			bench.m_ui.slider("s", "Slider", inside, hundred);
	};
	bench.frame(4);
	fixture.key_down(VK_RIGHT);
	bench.frame();
	bench.type("7");
	bench.frame(2);
	bench.press(VK_RETURN);
	FGUI_CHECK(inside == 7.f && bench.m_state.m_popups.m_count == 1);
	bench.press(VK_ESCAPE);
	bench.frame();
	FGUI_CHECK(inside == 7.f && !bench.m_state.m_popups.m_count);
	fixture.key_up(VK_RIGHT);
	bench.frame();

	// a range: the key moved the other blade
	float low = 20.f, high = 80.f;
	int commits = 0;
	bench.m_draw = [&] {
		const auto result = bench.m_ui.range_slider("r", "Range", low, high, hundred);
		commits += result.m_committed;
		FGUI_CHECK(!(result.m_committed && result.m_cancelled));
	};
	bench.settle();
	bench.press(VK_TAB);
	fixture.key_down(VK_RIGHT);
	bench.frame();
	fixture.down(on_track(fixture, 0.9f));
	bench.frame();
	FGUI_CHECK(low == 21.f && high == 80.f && commits == 1);
	bench.frame();
	FGUI_CHECK(low == 21.f && high == 90.f && commits == 1);
	bench.press(VK_ESCAPE);
	fixture.up(nowhere);
	bench.frame(2);
	FGUI_CHECK(low == 21.f && high == 80.f && commits == 1 && bench.free());
}

// the value that is there with m_committed is the committed one. what begins the next edit in the same frame waits, and is not lost
FGUI_TEST(ui_one_edit) {
	enum class start { typed, key, click };
	for (const auto how : { start::typed, start::key, start::click })
		for (const bool whole_click : { false, true }) {
			s_bench bench;
			auto& fixture = bench.m_fixture;
			float value = 50.f;
			s_saver saver{ 50. };
			bench.m_draw = [&] { saver.see(bench.m_ui.slider("s", "Slider", value, hundred), value); };
			bench.settle();
			const auto right = on_track(fixture, 1.f), left = on_track(fixture, 0.f);
			float first = 20.f;
			if (how == start::typed) {
				fixture.click(fixture.middle(ui_part::field));
				bench.frame();
				bench.type("20");
				bench.frame();
				if (whole_click)
					fixture.key(VK_RETURN); // so that its release waits already
			} else if (how == start::key) {
				bench.press(VK_TAB);
				fixture.key(VK_LEFT);
				first = 49.f;
			} else {
				fixture.click(left);
				first = 0.f;
			}
			fixture.move(right);
			fixture.down(right);
			if (whole_click) {
				fixture.up(right);
				fixture.move(nowhere); // where it was pressed counts
			}
			bench.frame();
			FGUI_CHECK(value == first && saver.m_saved == first && saver.m_saves == 1 && bench.m_ui.output().m_redraw_after == 0.f);
			bench.frame();
			if (whole_click) {
				FGUI_CHECK(value == 100.f && saver.m_saved == 100. && saver.m_saves == 2);
			} else {
				FGUI_CHECK(value == 100.f && saver.m_saves == 1);
				// dragged back to where it began: that was saved before, so nothing is missing
				bench.press(VK_ESCAPE);
				FGUI_CHECK(value == first && saver.m_saved == first && saver.m_cancels == 1);
				fixture.up(right);
			}
			bench.frame(40); // the colors have faded
			FGUI_CHECK(value == saver.m_saved && bench.free());
			FGUI_CHECK(bench.m_ui.output().m_redraw_after != 0.f); // nothing waits for ever
		}

	// a second press that the window's loss ends before its turn came
	s_bench bench;
	auto& fixture = bench.m_fixture;
	auto& ui = bench.m_ui;
	float value = 50.f, other = 50.f;
	s_saver saver{ 50. }, others{ 50. };
	bench.m_draw = [&] {
		saver.see(ui.slider("s", "Slider", value, hundred), value);
		others.see(ui.slider("o", "Other", other, hundred), other);
	};
	bench.settle();
	fixture.click(on_track(fixture, 0.f));
	fixture.down(on_track(fixture, 1.f));
	fixture.m_input.clear_for(input_cancel::focus_loss);
	fixture.down(on_track(fixture, 0.75f, 1)); // must not get that loss once more
	bench.frame();
	FGUI_CHECK(value == 0.f && saver.m_saves == 1);
	bench.frame();
	FGUI_CHECK(value == 0.f && saver.m_saves == 1 && other == 75.f && others.m_cancels == 0);
	fixture.up(on_track(fixture, 0.75f, 1));
	bench.frame();
	FGUI_CHECK(other == 75.f && others.m_saves == 1 && bench.free());

	// all of it at once, one call for each
	value = 50.f;
	saver = { 50. };
	bench.press(VK_ESCAPE);
	bench.press(VK_TAB, modifier_shift);
	for (int i = 0; i < 3; ++i)
		fixture.key(VK_RIGHT);
	bench.type("3");
	fixture.key(VK_RETURN);
	bench.type("4");
	fixture.key(VK_ESCAPE);
	fixture.key(VK_TAB);
	fixture.key(VK_LEFT);
	std::vector<float> seen;
	for (int i = 0; i < 6; ++i) {
		bench.frame();
		seen.push_back(value);
	}
	FGUI_CHECK(seen == (std::vector<float>{ 51.f, 52.f, 53.f, 3.f, 3.f, 3.f }) && saver.m_saves == 4 && saver.m_cancels == 1 && other == 74.f && bench.free());

	// the same for a control of the application
	saver = { 3. };
	bench.m_draw = [&] {
		const auto item = ui.item("own", ui_role::slider, { 0.f, 20.f });
		s_ui_paint track;
		track.m_part = ui_part::track;
		track.m_bounds = item.m_bounds;
		ui.paint(track);
		saver.see(ui.slider_behavior(item, item.m_bounds, value, hundred), value);
	};
	bench.settle();
	fixture.click(on_track(fixture, 0.f));
	fixture.click(on_track(fixture, 1.f));
	bench.frame();
	FGUI_CHECK(value < 2.f && saver.m_saves == 1);
	bench.frame();
	FGUI_CHECK(value > 98.f && saver.m_saves == 2);

	// what is typed later goes on where the waiting begins
	bench.m_draw = [&] { ui.slider("s", "Slider", value, hundred); };
	bench.settle();
	fixture.click(fixture.middle(ui_part::field));
	bench.type("3");
	fixture.key(VK_RETURN);
	fixture.key(VK_RETURN);
	bench.type("45");
	bench.frame();
	fixture.key(VK_BACK);
	bench.type("6");
	fixture.key(VK_RETURN);
	bench.frame();
	FGUI_CHECK(value == 46.f && ui.event_used(0));
	value = 50.f;

	// a right click is told once
	int menus = 0;
	bench.m_draw = [&] {
		const auto result = ui.slider("s", "Slider", value, hundred);
		menus += result.m_context;
	};
	bench.settle();
	fixture.click(on_track(fixture, 1.f));
	fixture.click(on_track(fixture, 0.f));
	fixture.down(on_track(fixture, 0.f), 1);
	fixture.up(on_track(fixture, 0.f), 1);
	bench.frame(4);
	FGUI_CHECK(menus == 1 && value == 0.f);
}

// the same for the others: a field, a stepper, and what is chosen by a click
FGUI_TEST(ui_one_edit_each) {
	s_bench bench;
	auto& fixture = bench.m_fixture;
	auto& ui = bench.m_ui;
	std::string name = "old";
	std::vector<std::string> saved;
	int count = 3, list = 0, mode = 0, saves = 0;
	std::vector<std::string> pressed;
	bench.m_draw = [&] {
		if (ui.button("save", "Save").m_activated)
			pressed.push_back(name);
		const auto result = ui.text_field("name", {}, name);
		if (result.m_committed)
			saved.push_back(name);
		FGUI_CHECK(!(result.m_committed && result.m_cancelled));
		saves += ui.stepper("count", {}, count, { 0, 10 }).m_committed;
		saves += ui.list_box("list", list, { "a", "b", "c", "d" }, 4).m_committed;
		saves += ui.combo("mode", {}, mode, { "one", "two", "three", "four" }).m_committed;
	};
	bench.settle();
	fixture.click(fixture.middle(ui_part::field));
	fixture.key('A', modifier_ctrl);
	bench.type("x");
	fixture.key(VK_RETURN);
	bench.type("y");
	fixture.key(VK_RETURN);
	fixture.click({ fixture.middle(ui_part::field).m_x + 40.f, fixture.middle(ui_part::field).m_y }); // no double click
	bench.type("z");
	bench.frame();
	FGUI_CHECK(name == "x" && saved.size() == 1);
	bench.type("!"); // comes behind what waits
	bench.frame(2);
	FGUI_CHECK(name == "xy" && saved == (std::vector<std::string>{ "x", "xy" }) && bench.editing());
	bench.press(VK_RETURN);
	bench.frame();
	FGUI_CHECK(saved.size() == 3 && saved.back() == "xyz!" && bench.free());

	// ended by another button, which is no edit by itself
	bench.type("1");
	fixture.key(VK_RETURN);
	bench.type("2");
	fixture.down(nowhere, 2);
	fixture.up(nowhere, 2);
	bench.frame(2);
	FGUI_CHECK(name == "xyz!12" && saved.size() == 5 && bench.free());

	// where it was pressed counts, also in another scale
	fixture.click(fixture.middle(ui_part::field));
	fixture.key('A', modifier_ctrl);
	bench.type("0123456789");
	fixture.key(VK_RETURN);
	const auto box = fixture.part(ui_part::field).m_bounds;
	fixture.click({ box.m_left + 9.f, fixture.middle(box).m_y });
	bench.type("-");
	bench.frame();
	fixture.set_scale(1.5f);
	bench.frame();
	bench.press(VK_RETURN);
	bench.frame();
	FGUI_CHECK(name == "-0123456789");
	fixture.set_scale(1.f);
	bench.settle();

	// a button that is called before the field acts on the last of the edits before its click, and once
	fixture.click(fixture.middle(ui_part::field));
	for (const char* text : { "1", "2", "3" }) {
		fixture.key('A', modifier_ctrl);
		bench.type(text);
		fixture.key(VK_RETURN);
		if (*text != '3')
			fixture.key(VK_RETURN); // opens again
	}
	fixture.click(fixture.middle(ui_part::button));
	bench.frame(6);
	FGUI_CHECK(name == "3" && pressed == (std::vector<std::string>{ "3" }) && bench.free());

	const auto field = fixture.part(ui_part::field, 1).m_bounds;
	const s_pointf plus(field.m_right - 4.f, fixture.middle(field).m_y);
	for (int i = 0; i < 3; ++i)
		fixture.click(plus);
	for (int i = 1; i <= 3; ++i) {
		bench.frame();
		FGUI_CHECK(count == 3 + i && saves == i);
	}
	// what waits does not outlive a frame that was given up
	count = 0;
	for (int i = 0; i < 3; ++i)
		fixture.click(plus);
	bench.frame();
	fixture.begin();
	bench();
	fixture.m_renderer->abandon_frame();
	bench.frame(3);
	FGUI_CHECK(count == 2 && bench.free());

	saves = 3;
	fixture.click(fixture.middle(ui_part::item, 2));
	fixture.click(fixture.middle(ui_part::item, 1));
	fixture.key(VK_DOWN);
	fixture.key(VK_DOWN);
	bench.frame();
	FGUI_CHECK(list == 2 && saves == 4);
	bench.frame(2);
	FGUI_CHECK(list == 3 && saves == 6 && bench.free());

	// a key after the choice opens the combo again, a second click on the list does not
	fixture.click(fixture.middle(ui_part::field, 2));
	bench.frame(2);
	const auto entry = fixture.middle(ui_part::item, fixture.count(ui_part::item) - 3);
	fixture.key(VK_DOWN);
	fixture.key(VK_RETURN);
	fixture.key(VK_DOWN);
	bench.frame();
	FGUI_CHECK(mode == 1 && saves == 7 && !bench.m_state.m_popups.m_count);
	bench.frame(2);
	FGUI_CHECK(mode == 1 && saves == 7 && bench.m_state.m_popups.m_count == 1);
	fixture.click(entry);
	fixture.click(entry);
	bench.frame(3);
	FGUI_CHECK(mode == 1 && saves == 7 && !bench.m_state.m_popups.m_count && bench.free());
}

// a key that was down before Enter or Escape begins nothing by its repeats
FGUI_TEST(ui_repeat_ends) {
	for (const uint8_t ender : { uint8_t(VK_ESCAPE), uint8_t(VK_RETURN) })
		for (const uint8_t held : { uint8_t(VK_BACK), uint8_t(VK_DELETE), uint8_t('A') })
			for (const bool live : { true, false }) {
				s_bench bench;
				auto& fixture = bench.m_fixture;
				std::string value = "hello";
				float number = 5.f;
				s_ui_trace trace;
				s_ui_text_field_desc desc;
				desc.m_live = live;
				bench.m_draw = [&] {
					trace.add(bench.m_ui.text_field("f", "Field", value, desc));
					bench.m_ui.slider("s", "Slider", number, { 0.f, 10.f, 1.f });
				};
				bench.settle();
				fixture.click(fixture.middle(ui_part::field));
				fixture.key(VK_HOME);
				fixture.key(VK_RIGHT);
				const auto down = [&](bool repeat) {
					fixture.key_down(held, 0, repeat);
					if (held == 'A')
						bench.type("a");
				};
				down(false);
				bench.frame();
				fixture.key(ender);
				down(true); // in the same frame, and later
				bench.frame(3);
				const std::string after = ender == VK_ESCAPE ? "hello" : held == VK_BACK ? "ello" : held == VK_DELETE ? "hllo" : "haello";
				FGUI_CHECK(value == after && !bench.editing());
				trace = {};
				for (int i = 0; i < 3; ++i) {
					down(true);
					bench.frame();
				}
				FGUI_CHECK(value == after && trace.is(0, 0, 0) && !bench.editing() && bench.m_ui.event_used(0));
				fixture.key_up(held);
				bench.frame();
				// a new press does
				bench.type("b");
				bench.frame();
				FGUI_CHECK(bench.editing());
				bench.press(VK_ESCAPE);

				// the same for a value box
				fixture.click(fixture.middle(ui_part::field, 1));
				fixture.key_down('7');
				bench.type("7");
				bench.press(VK_RETURN);
				FGUI_CHECK(number == 7.f);
				fixture.key_down('7', 0, true);
				bench.type("7");
				bench.frame();
				FGUI_CHECK(!bench.editing());
			}
}

// without a font nothing can be drawn, but everything else goes on
FGUI_TEST(ui_no_font) {
	for (const float size : { 0.f, -1.f }) {
		s_bench bench;
		auto& fixture = bench.m_fixture;
		auto& ui = bench.m_ui;
		std::string value = "hello";
		float number = 5.f, low = 1.f, high = 2.f;
		int index = 0;
		bool broken = true;
		bench.m_draw = [&] {
			std::vector<c_ui_scope> none;
			none.reserve(2);
			if (broken) {
				none.push_back(ui.override_metric(&s_ui_metrics::m_text, size));
				none.push_back(ui.override_metric(&s_ui_metrics::m_text_small, size));
			}
			s_ui_text_field_desc desc;
			desc.m_hint = "hint";
			desc.m_error = "error";
			ui.text_field("f", "Field", value, desc);
			ui.slider("s", "Slider", number, { 0.f, 10.f, 1.f });
			ui.range_slider("r", "Range", low, high, { 0.f, 10.f, 1.f });
			ui.combo("c", "Combo", index, { "one", "two" });
			s_ui_label_desc wrap;
			wrap.m_wrap = true;
			ui.label("a text that is long enough to be broken into lines, if somebody could measure it", wrap);
			ui.tooltip("tip");
			while (!none.empty())
				none.pop_back();
		};
		bench.frame(4);
		for (size_t box = 0; box < 4; ++box) {
			const auto bounds = fixture.part(ui_part::field, box).m_bounds;
			const auto place = fixture.middle(bounds);
			fixture.click(place);
			fixture.click(place); // a double click looks for a word
			bench.frame();
			fixture.down({ bounds.m_left + 1.f, place.m_y });
			fixture.move(nowhere);
			bench.frame(3);
			fixture.up(nowhere);
			fixture.key(VK_HOME, modifier_shift);
			bench.type("4");
			fixture.key(VK_LEFT);
			bench.frame();
			for (const auto& edit : bench.m_state.m_edit.m_edits)
				FGUI_CHECK(edit.m_line.m_caret <= edit.m_line.m_text.size() && edit.m_line.m_anchor <= edit.m_line.m_text.size());
			bench.press(VK_ESCAPE);
			bench.press(VK_ESCAPE);
			bench.frame();
		}
		// gone and back while something is typed
		broken = false;
		bench.frame();
		fixture.click(fixture.middle(ui_part::field));
		bench.type("ab");
		bench.frame();
		broken = true;
		bench.type("c");
		bench.frame();
		fixture.key(VK_BACK);
		bench.frame();
		broken = false;
		bench.press(VK_RETURN);
		FGUI_CHECK(value.find("ab") != std::string::npos && value.find('c') == std::string::npos);
	}
}

// the range becomes none while it is used: cancelled, told once, and nothing stays taken
FGUI_TEST(ui_range_lost) {
	enum class use { typing, dragging, key };
	for (const auto what : { use::typing, use::dragging, use::key })
		for (const int kind : { 0, 1, 2, 3 }) { // slider, range slider, stepper, own control
			s_bench bench;
			auto& fixture = bench.m_fixture;
			auto& ui = bench.m_ui;
			float value = 5.f, high = 9.f;
			int whole = 5;
			s_ui_range range{ 0.f, 10.f, 1.f };
			s_ui_trace trace;
			bench.m_draw = [&] {
				if (kind == 0) {
					trace.add(ui.slider("s", "Slider", value, range));
				} else if (kind == 1) {
					trace.add(ui.range_slider("s", "Range", value, high, range));
				} else if (kind == 2) {
					trace.add(ui.stepper("s", "Stepper", whole, range));
					value = static_cast<float>(whole);
				} else {
					const auto item = ui.item("s", ui_role::slider, { 0.f, 20.f });
					s_ui_paint track;
					track.m_part = ui_part::track;
					track.m_bounds = item.m_bounds;
					ui.paint(track);
					trace.add(ui.slider_behavior(item, item.m_bounds, value, range));
				}
				ui.button("b", "B");
			};
			bench.settle();
			if ((kind == 3 && what == use::typing) || (kind == 2 && what == use::dragging))
				continue; // they have none
			if (what == use::typing) {
				fixture.click(fixture.middle(ui_part::field));
				bench.frame();
				bench.type("7");
				bench.frame();
				FGUI_CHECK(bench.editing());
			} else if (what == use::dragging) {
				fixture.down(on_track(fixture, 0.2f));
				bench.frame();
				FGUI_CHECK(value == 2.f);
			} else {
				bench.press(VK_TAB);
				fixture.key_down(VK_RIGHT);
				bench.frame();
				FGUI_CHECK(value == 6.f);
			}
			trace = {};
			range.m_max = 0.f;
			fixture.m_input.set_mouse_position(vec2i(700, 500));
			bench.frame();
			FGUI_CHECK(value == 5.f && trace.is(what != use::typing, 0, 1) && bench.free() && !ui.output().m_lost_id && ui.problem(0).m_problem == ui_problem::bad_range);
			bench.press('K');
			FGUI_CHECK(!ui.event_used(0));
			range.m_max = 10.f;
			bench.frame(2);
			fixture.up(nowhere);
			fixture.key_up(VK_RIGHT);
			bench.frame(2);
			FGUI_CHECK(value == 5.f && trace.is(what != use::typing, 0, 1) && bench.free());
		}
}

// the program closes a popup in which something is typed. that is no other end than a press outside
FGUI_TEST(ui_popup_commits) {
	for (const bool number : { false, true })
		for (const bool before : { false, true }) { // the call of the field
			s_bench bench;
			auto& fixture = bench.m_fixture;
			auto& ui = bench.m_ui;
			std::string value = "abc";
			float level = 5.f;
			bool close = false, called = true;
			int saves = 0;
			s_ui_trace trace;
			bench.m_draw = [&] {
				saves += ui.button("save", "Save").m_activated && (number ? level == 7.f : value == "xyz");
				if (ui.button("open", "Open").m_activated)
					ui.open_popup("p");
				if (!called)
					return;
				if (auto popup = ui.popup("p")) {
					if (close && before)
						ui.close_popup();
					trace.add(number ? ui.slider("n", "Number", level, { 0.f, 10.f, 1.f }) : ui.text_field("f", "Field", value));
					if (close && !before)
						ui.close_popup();
				}
			};
			const auto type = [&] {
				value = "abc";
				level = 5.f;
				bench.settle();
				fixture.click(fixture.middle(ui_part::button, 1));
				bench.frame(3);
				if (number)
					fixture.key(VK_RETURN);
				fixture.key('A', modifier_ctrl);
				bench.type(number ? "7" : "xyz");
				bench.frame();
				fixture.move(nowhere);
				bench.frame();
				FGUI_CHECK(bench.editing() && bench.m_state.m_popups.m_count == 1);
				trace = {};
			};
			type();
			close = true;
			bench.frame();
			close = false;
			FGUI_CHECK(bench.free() && !ui.output().m_lost_id && bench.m_state.m_focus == id_of({ "w", "open" }) && !ui.output().m_wants_mouse);
			fixture.key('K');
			fixture.click(fixture.middle(ui_part::button, 0)); // Save is called first, and still gets the new value
			bench.frame();
			FGUI_CHECK(!ui.event_used(0) && (number ? level == 7.f : value == "xyz") && trace.is(1, 1, 0) && !bench.m_state.m_popups.m_count && !ui.output().m_lost_id && !saves);
			bench.frame(3);
			FGUI_CHECK(saves == 1 && trace.is(1, 1, 0) && fixture.count(ui_part::popup) == 0 && bench.free());

			// not called any more: lost, and told once
			for (const bool closed : { true, false }) {
				type();
				close = closed;
				if (closed)
					bench.frame();
				close = called = false;
				int lost = 0;
				for (int i = 0; i < 4; ++i) {
					bench.frame();
					lost += ui.output().m_lost_id != 0;
					FGUI_CHECK(bench.free());
				}
				FGUI_CHECK(lost == 1 && (number ? level == 5.f : value == "abc") && trace.is(0, 0, 0) && !bench.m_state.m_popups.m_count);
				called = true;
			}
		}
}

// changed is what the application sees, and lost is what somebody had begun
FGUI_TEST(ui_told_right) {
	s_bench bench;
	auto& fixture = bench.m_fixture;
	auto& ui = bench.m_ui;
	std::string value = "a text that is too long for the small buffer of a string";
	const std::string start = value;
	float number = 5.f;
	bool hide = false;
	s_ui_trace trace;
	s_ui_text_field_desc live;
	live.m_live = true;
	bench.m_draw = [&] {
		ui.button("a", "A");
		if (!hide) {
			trace.add(ui.text_field("f", {}, value, live));
			ui.slider("s", "Slider", number, { 0.f, 10.f, 1.f });
		}
		ui.button("b", "B");
	};
	bench.settle();
	fixture.click(fixture.middle(ui_part::field));
	bench.type("x");
	fixture.key(VK_ESCAPE);
	bench.frame();
	FGUI_CHECK(value == start && trace.is(0, 0, 1));
	bench.type("x");
	fixture.key(VK_BACK);
	bench.frame();
	FGUI_CHECK(value == start && trace.is(0, 0, 1));
	bench.type("x");
	bench.frame();
	bench.press(VK_ESCAPE);
	FGUI_CHECK(value == start && trace.is(2, 0, 2));

	// Tab reaches what is not called in that frame
	const auto lost_after = [&](std::initializer_list<uint8_t> keys, const char* text = "") {
		hide = false;
		bench.settle();
		fixture.click(fixture.middle(ui_part::button, 0));
		bench.frame();
		for (const uint8_t key : keys)
			fixture.key(key);
		bench.type(text);
		hide = true;
		bench.frame();
		FGUI_CHECK(bench.free());
		return ui.output().m_lost_id;
	};
	FGUI_CHECK(!lost_after({ VK_TAB }) && !lost_after({ VK_TAB, VK_TAB }) && !lost_after({ VK_TAB, VK_TAB, VK_TAB }) && !lost_after({ VK_TAB, VK_TAB, VK_RETURN }));
	FGUI_CHECK(lost_after({ VK_TAB }, "x") == id_of({ "w", "f" }) && lost_after({ VK_TAB, VK_TAB }, "4") == id_of({ "w", "s" }));
	hide = false;
	bench.settle();
	fixture.click(fixture.middle(ui_part::field));
	bench.frame();
	hide = true;
	bench.press(VK_RETURN);
	FGUI_CHECK(ui.output().m_lost_id == id_of({ "w", "f" }));

	// typed in the frame that disabled it: dropped, also when it is enabled again
	hide = false;
	bool off = false;
	bench.m_draw = [&, draw = bench.m_draw] {
		auto locked = ui.disabled(off);
		draw();
	};
	bench.settle();
	fixture.click(fixture.middle(ui_part::field));
	bench.type("x");
	bench.frame();
	off = true;
	bench.type("y");
	bench.frame();
	off = false;
	bench.frame(2);
	FGUI_CHECK(value == start && bench.free());

	// two that are lost together are told one after the other: a key that is held on one, and what is typed in the other
	hide = false;
	bench.settle();
	fixture.click(fixture.middle(ui_part::button, 0));
	fixture.key(VK_TAB);
	fixture.key(VK_TAB);
	fixture.key_down(VK_LEFT);
	bench.frame();
	fixture.click(fixture.middle(ui_part::field));
	bench.frame();
	bench.type("x");
	hide = true;
	bench.frame();
	const auto one = ui.output().m_lost_id;
	FGUI_CHECK(ui.output().m_redraw_after == 0.f);
	bench.frame();
	const auto two = ui.output().m_lost_id;
	bench.frame();
	FGUI_CHECK(one == id_of({ "w", "s" }) && two == id_of({ "w", "f" }) && !ui.output().m_lost_id && bench.free());
}

// limits of an int that are no int, and signs that are too many
FGUI_TEST(ui_whole_range) {
	const float inf = std::numeric_limits<float>::infinity(), nan = std::numeric_limits<float>::quiet_NaN();
	const auto is = [](const s_ui_range& range, double low, double high) {
		const auto whole = whole_range(range);
		return valid_range(whole) && whole.m_min == low && whole.m_max == high && whole.m_step == 1.f;
	};
	FGUI_CHECK(is({ 0.f, 10.5f }, 0., 10.) && is({ -1.5f, 1.5f }, -1., 1.) && is({ -inf, 10.f }, -2147483648., 10.) && is({ 0.f, inf }, 0., 2147483520.));
	for (const auto& none : { s_ui_range(0.5f, 0.6f), s_ui_range(1.2f, 1.9f), s_ui_range(0.2f, 1.9f), s_ui_range(nan, 1.f), s_ui_range(0.f, nan), s_ui_range(5.f, 0.f) })
		FGUI_CHECK(!valid_range(whole_range(none)));

	double number = 7.;
	for (const char* bad : { "+-3", "-+3", "++3", "--3", "+", "-", "+-" })
		FGUI_CHECK(!parse_number(bad, number) && number == 7.);
	FGUI_CHECK(parse_number("+3", number) && number == 3.);

	// the blade reaches the end of its track, and that is told
	s_bench bench;
	auto& fixture = bench.m_fixture;
	int value = 3;
	bench.m_draw = [&] { bench.m_ui.slider("s", "Slider", value, { 0.f, 10.5f }); };
	bench.settle();
	bench.press(VK_TAB);
	bench.press(VK_END);
	FGUI_CHECK(value == 10 && fixture.part(ui_part::track).m_value_end == 1.f && bench.m_ui.stats().m_problem_count == 0);
	fixture.click(fixture.middle(ui_part::field));
	bench.type("+-3");
	bench.press(VK_RETURN);
	FGUI_CHECK(value == 10);
	bench.m_draw = [&] { bench.m_ui.slider("s", "Slider", value, { 0.5f, 0.6f }); };
	bench.frame();
	FGUI_CHECK(value == 10 && bench.m_ui.problem(0).m_problem == ui_problem::bad_range);
}

// navigation ------------------------------------------------------------------------------------------------------

FGUI_TEST(ui_nav_rules) {
	s_bench bench;
	auto& fixture = bench.m_fixture;
	auto& ui = bench.m_ui;
	const s_ui_nav_item items[] = { { "General", {} }, { "Appearance", {} }, { "Shortcuts", {} }, { "About", {} } };
	size_t count = 4;
	int page = 1;
	bool off = false, shown = true;
	s_ui_trace trace;
	bench.m_draw = [&] {
		auto locked = ui.disabled(off);
		if (shown)
			trace.add(ui.nav_list("n", page, items, count));
		ui.button("b", "B");
	};
	bench.settle();
	const auto at = [&](size_t entry) { return fixture.middle(ui_part::item, entry); };

	// the mouse: down and up on the same entry, one that is chosen already is only activated
	fixture.click(at(2));
	bench.frame();
	FGUI_CHECK(page == 2 && trace.is(1, 1, 0, 1) && fixture.part(ui_part::item, 2).m_selected);
	fixture.click(at(2));
	bench.frame();
	FGUI_CHECK(page == 2 && trace.is(1, 1, 0, 2));
	fixture.down(at(0));
	bench.frame();
	fixture.up(at(1));
	bench.frame();
	fixture.down(at(0));
	bench.frame();
	fixture.up(nowhere);
	bench.frame();
	fixture.down(at(0));
	bench.frame();
	fixture.m_input.clear_for(input_cancel::focus_loss);
	fixture.up(at(0));
	bench.frame();
	FGUI_CHECK(page == 2 && trace.is(1, 1, 0, 2) && bench.free());
	fixture.down(at(0), 1);
	fixture.up(at(0), 1);
	bench.frame();
	FGUI_CHECK(page == 2 && trace.is(1, 1, 0, 2));

	// keys, held ones as well, and none goes round
	fixture.key_down(VK_UP);
	fixture.key_down(VK_UP, 0, true);
	fixture.key_down(VK_UP, 0, true);
	fixture.key_up(VK_UP);
	bench.frame();
	FGUI_CHECK(page == 0 && trace.is(2, 2, 0, 2) && fixture.count(ui_part::focus) == 1);
	bench.press(VK_NEXT);
	FGUI_CHECK(page == 3);
	bench.press(VK_PRIOR);
	bench.press(VK_LEFT);
	FGUI_CHECK(page == 0 && !ui.event_used(0));
	bench.press(VK_DOWN, modifier_ctrl);
	FGUI_CHECK(page == 0 && !ui.event_used(0));

	// an index outside stays until somebody picks one, and entries can go away under the pointer
	page = -1;
	bench.frame();
	FGUI_CHECK(page == -1);
	bench.press(VK_UP);
	FGUI_CHECK(page == 3);
	const auto last = at(3);
	fixture.down(last);
	bench.frame();
	count = 2;
	fixture.up(last);
	bench.frame();
	FGUI_CHECK(page == 3);
	bench.press(VK_DOWN);
	FGUI_CHECK(page == 0);
	count = 0;
	bench.frame();
	bench.press(VK_DOWN);
	fixture.click(fixture.middle(ui_part::button));
	bench.frame();
	FGUI_CHECK(page == 0 && ui.stats().m_problem_count == 0);
	count = 4;
	bench.frame(2);

	// disabled between down and up, and for keys
	trace = {};
	fixture.down(at(1));
	bench.frame();
	off = true;
	bench.frame();
	off = false;
	fixture.up(at(1));
	bench.frame();
	off = true;
	bench.frame();
	fixture.click(at(1));
	fixture.key(VK_DOWN);
	bench.frame();
	FGUI_CHECK(page == 0 && trace.is(0, 0, 0) && !fixture.part(ui_part::item, 1).m_enabled && bench.free());
	off = false;
	bench.frame();
	// in the frame that disables it
	fixture.click(at(1));
	fixture.key(VK_DOWN);
	off = true;
	bench.frame();
	FGUI_CHECK(page == 0 && trace.is(0, 0, 0));
	off = false;
	bench.frame();

	// gone between down and up. the focus goes to the next control
	const auto second = at(1);
	fixture.down(second);
	bench.frame();
	shown = false;
	bench.frame();
	shown = true;
	fixture.up(second);
	bench.frame();
	FGUI_CHECK(page == 0 && trace.is(0, 0, 0) && bench.m_state.m_focus == id_of({ "w", "b" }) && bench.free() && !ui.output().m_lost_id);
}

FGUI_TEST(ui_tree_rules) {
	s_bench bench;
	auto& fixture = bench.m_fixture;
	auto& ui = bench.m_ui;
	bool open = false, off = false, shown = true;
	ui_check check = ui_check::mixed, plain = ui_check::off;
	s_ui_trace root, leaf;
	bench.m_draw = [&] {
		{
			auto locked = ui.disabled(off);
			s_ui_tree_desc desc;
			desc.m_open = &open;
			desc.m_check = &check;
			if (shown)
				root.add(ui.tree_row("root", "Root", desc));
			s_ui_tree_desc below;
			below.m_depth = 1;
			below.m_check = &plain;
			leaf.add(ui.tree_row("leaf", "Leaf", below));
			ui.tree_row("bare", "Neither", {});
		}
		ui.button("b", "B");
	};
	bench.settle();
	const auto row = [&](size_t i) { return fixture.middle(ui_part::item, i); };
	const auto box = [&](size_t i) { return fixture.middle(ui_part::check, i); };

	// two clicks in one frame open and close, and are both told as one
	fixture.click(row(0));
	fixture.click(row(0));
	bench.frame();
	FGUI_CHECK(!open && root.is(0, 0, 0, 1));
	fixture.click(row(0));
	bench.frame();
	FGUI_CHECK(open && check == ui_check::mixed && root.is(0, 0, 0, 2));
	fixture.click(box(0));
	bench.frame();
	FGUI_CHECK(open && check == ui_check::on && root.is(1, 1, 0, 2));
	// from the row to its box and back is no click, and neither is one that was cancelled
	for (const bool from_box : { false, true }) {
		fixture.down(from_box ? box(0) : row(0));
		bench.frame();
		fixture.up(from_box ? row(0) : box(0));
		bench.frame();
	}
	fixture.down(row(0));
	bench.frame();
	fixture.m_input.cancel(input_cancel::capture_loss);
	bench.frame();
	fixture.up(row(0));
	bench.frame();
	FGUI_CHECK(open && check == ui_check::on && root.is(1, 1, 0, 2) && bench.free());

	// keys. a held one counts once
	fixture.key_down(VK_SPACE);
	fixture.key_down(VK_SPACE, 0, true);
	fixture.key_up(VK_SPACE);
	bench.frame();
	FGUI_CHECK(check == ui_check::off && root.is(2, 2, 0, 2));
	fixture.key_down(VK_RETURN);
	fixture.key_down(VK_RETURN, 0, true);
	fixture.key_up(VK_RETURN);
	bench.frame();
	FGUI_CHECK(!open && root.is(2, 2, 0, 3));
	bench.press(VK_DOWN);
	bench.press(VK_RIGHT); // nothing to open
	bench.press(VK_RETURN);
	FGUI_CHECK(plain == ui_check::on && leaf.is(1, 1, 0));
	bench.press(VK_DOWN);
	bench.press(VK_SPACE);
	bench.press(VK_RETURN);
	FGUI_CHECK(!open && check == ui_check::off && plain == ui_check::on && bench.m_state.m_focus == id_of({ "w", "bare" }));

	// disabled between down and up, then for everything
	fixture.down(row(0));
	bench.frame();
	off = true;
	bench.frame();
	off = false;
	fixture.up(row(0));
	bench.frame();
	off = true;
	bench.frame();
	FGUI_CHECK(bench.m_state.m_focus == id_of({ "w", "b" }));
	fixture.click(row(0));
	fixture.click(box(0));
	fixture.key(VK_SPACE);
	bench.frame();
	FGUI_CHECK(!open && check == ui_check::off && !fixture.part(ui_part::check).m_enabled && bench.free());
	off = false;
	bench.frame(2);

	// gone between down and up
	const auto first = row(0);
	fixture.down(first);
	bench.frame();
	shown = false;
	bench.frame();
	shown = true;
	fixture.up(first);
	bench.frame();
	FGUI_CHECK(!open && bench.m_state.m_focus == id_of({ "w", "leaf" }) && bench.free() && ui.stats().m_problem_count == 0 && !ui.output().m_lost_id);
}

// while a dialog is open no shortcut gets behind it. what was down before and releases stay with whom they belong to
FGUI_TEST(ui_modal_keys) {
	s_bench bench;
	auto& fixture = bench.m_fixture;
	auto& ui = bench.m_ui;
	bool ask = false, modal = false, inner = false;
	bench.m_draw = [&] {
		if (std::exchange(ask, false))
			ui.open_popup("p");
		s_ui_popup_desc desc;
		desc.m_modal = modal;
		if (auto popup = ui.popup("p", desc)) {
			ui.button("a", "A");
			if (std::exchange(inner, false))
				ui.open_popup("q");
			if (auto second = ui.popup("q"))
				ui.button("b", "B");
		}
	};
	bench.settle();
	const auto taken = [&](uint8_t key, uint8_t modifiers) {
		fixture.key_down(key, modifiers);
		fixture.key_down(key, modifiers, true);
		fixture.key_up(key, modifiers);
		bench.frame();
		FGUI_CHECK(ui.event_used(0) == ui.event_used(1) && ui.event_used(0) == ui.event_used(2));
		return ui.event_used(0);
	};
	const auto open = [&](bool as_modal) {
		modal = as_modal;
		ask = true;
		bench.frame(3);
		FGUI_CHECK(bench.m_state.m_popups.m_count == 1);
	};
	const auto all = [&](bool used) {
		for (const uint8_t modifiers : { uint8_t(modifier_ctrl), uint8_t(modifier_alt), uint8_t(modifier_ctrl | modifier_shift) })
			if (taken('S', modifiers) != used)
				return false;
		return true;
	};
	FGUI_CHECK(all(false) && !taken('S', 0));
	open(false);
	FGUI_CHECK(all(false));
	bench.press(VK_ESCAPE);

	fixture.key_down(VK_CONTROL, modifier_ctrl);
	bench.frame();
	open(true);
	FGUI_CHECK(all(true));
	FGUI_CHECK(taken('K', 0));
	FGUI_CHECK(taken('K', modifier_shift));
	FGUI_CHECK(taken(VK_F5, 0));
	FGUI_CHECK(!taken(VK_CONTROL, modifier_ctrl)); // held since before
	FGUI_CHECK(taken(VK_CONTROL, modifier_ctrl));
	inner = true;
	bench.frame(3);
	FGUI_CHECK(bench.m_state.m_popups.m_count == 2 && all(true));
	bench.press(VK_ESCAPE);
	fixture.key_down(VK_F6);
	bench.press(VK_ESCAPE);
	FGUI_CHECK(!bench.m_state.m_popups.m_count);
	fixture.key_up(VK_F6);
	bench.frame();
	FGUI_CHECK(ui.event_used(0) && all(false));

	// down before it opened
	fixture.key_down('S', modifier_ctrl);
	bench.frame();
	open(true);
	fixture.key_down('S', modifier_ctrl, true);
	fixture.key_up('S', modifier_ctrl);
	bench.frame();
	FGUI_CHECK(!ui.event_used(0) && !ui.event_used(1) && all(true));
}

// Enter in a field can confirm a dialog, everything else that commits can not
FGUI_TEST(ui_field_enter) {
	for (const bool live : { false, true }) {
		s_bench bench;
		auto& fixture = bench.m_fixture;
		std::string value = "abc";
		s_ui_trace trace;
		s_ui_text_field_desc desc;
		desc.m_live = live;
		bench.m_draw = [&] {
			trace.add(bench.m_ui.text_field("f", {}, value, desc));
			bench.m_ui.button("b", "B");
		};
		bench.settle();
		const auto edit = [&](const char* text) {
			fixture.click(fixture.middle(ui_part::field));
			fixture.key(VK_END);
			bench.type(text);
			bench.frame();
			trace = {};
		};
		edit("1");
		bench.press(VK_RETURN);
		FGUI_CHECK(value == "abc1" && trace.is(!live, 1, 0, 1));
		edit("");
		bench.press(VK_RETURN);
		FGUI_CHECK(value == "abc1" && trace.is(0, 0, 0, 1));
		for (const int way : { 0, 1, 2, 3 }) {
			edit("2");
			if (way == 0)
				fixture.key(VK_TAB);
			else if (way == 1)
				fixture.click(fixture.middle(ui_part::button));
			else if (way == 2)
				fixture.click(nowhere);
			else
				fixture.key(VK_ESCAPE);
			bench.frame();
			FGUI_CHECK(trace.is(way < 3 ? !live : live, way < 3, way == 3, 0));
		}
		// Enter on what is unchanged, and an edit that Tab ends, are two calls
		edit("");
		fixture.key(VK_RETURN);
		bench.type("3");
		fixture.key(VK_TAB);
		bench.frame();
		FGUI_CHECK(value == "abc1222" && trace.is(0, 0, 0, 1));
		bench.frame();
		FGUI_CHECK(value == "abc12223" && trace.is(1, 1, 0, 1));
	}
}

// a click that ends an edit counts a frame later, whatever button it is. the list is called first, and with its new row the edited value is gone
FGUI_TEST(ui_click_after_edit) {
	enum class then { nothing, left_press, left_click, right_click };
	struct s_case {
		uint8_t m_button;
		then m_next;
	};
	for (const auto& [button, next] : { s_case{ 0, then::nothing }, s_case{ 0, then::left_press }, s_case{ 0, then::left_click }, s_case{ 0, then::right_click }, s_case{ 1, then::nothing }, s_case{ 1, then::left_press },
			s_case{ 1, then::left_click }, s_case{ 1, then::right_click } }) {
		s_bench bench;
		auto& fixture = bench.m_fixture;
		auto& ui = bench.m_ui;
		float values[] = { 10.f, 20.f, 30.f };
		int index = 1, menus = 0, about = -1, contexts = 0;
		s_ui_trace chosen;
		s_saver saver{ 20. };
		bench.m_draw = [&] {
			contexts += ui.button("above", "Above").m_context;
			const auto result = ui.list_box("l", index, { "a", "b", "c" }, 5);
			chosen.add(result);
			if (result.m_context) {
				++menus;
				about = index;
			}
			auto id = ui.push_id(index);
			const auto moved = ui.slider("s", "Slider", values[index], hundred);
			if (index == 1)
				saver.see(moved, values[1]);
		};
		bench.settle();
		const auto click = [&](s_pointf place, uint8_t which) {
			fixture.move(place);
			fixture.down(place, which);
			fixture.up(place, which);
		};
		const auto type = [&](std::string_view digits) {
			fixture.click(fixture.middle(ui_part::field));
			bench.frame();
			FGUI_CHECK(bench.editing());
			bench.type(digits);
		};
		const auto first = fixture.middle(ui_part::item, 0), last = fixture.middle(ui_part::item, 2);

		type("77");
		click(first, button);
		if (next == then::left_press)
			fixture.down(last);
		else if (next != then::nothing)
			click(last, next == then::right_click);
		bench.frame();
		FGUI_CHECK(values[1] == 77.f && saver.m_saved == 77. && saver.m_saves == 1 && index == 1 && !menus && chosen.is(0, 0, 0));
		bench.frame();
		FGUI_CHECK(index == 0 && menus == button && (!button || about == 0) && chosen.m_changed == 1 && chosen.m_committed == 1);
		if (next == then::left_press)
			fixture.up(last);
		bench.frame(3);
		const bool two = next != then::nothing, menu = next == then::right_click;
		FGUI_CHECK(index == (two ? 2 : 0) && chosen.m_changed == 1 + two && chosen.m_committed == 1 + two && menus == button + menu && (!menu || about == 2));
		FGUI_CHECK(values[0] == 10.f && values[1] == 77.f && values[2] == 30.f && saver.m_saves == 1 && !saver.m_cancels && bench.free() && !ui.output().m_lost_id);

		// a menu of a control that was called before
		index = 1;
		bench.settle();
		type("5");
		click(fixture.middle(ui_part::button), 1);
		bench.frame();
		FGUI_CHECK(values[1] == 5.f && saver.m_saves == 2 && !contexts);
		bench.frame(3);
		FGUI_CHECK(contexts == 1 && saver.m_saves == 2);
	}
}

// what a key or a press does within a frame has nothing to do with those that come later in it
FGUI_TEST(ui_later_input) {
	s_bench bench;
	auto& fixture = bench.m_fixture;
	int whole = 5;
	s_saver steps{ 5. };
	bench.m_draw = [&] { steps.see(bench.m_ui.slider("s", "Slider", whole, { -5, 20 }), whole); };
	bench.settle();
	bench.press(VK_TAB);
	// text gives the slider the whole keyboard for this frame, so it gets Ctrl + Up as well, and has no use for it
	bench.type("b");
	fixture.key(VK_RIGHT);
	fixture.key_down(VK_UP, modifier_ctrl);
	bench.frame();
	FGUI_CHECK(whole == 6 && steps.m_saves == 1);
	fixture.key_up(VK_UP);
	bench.frame(2);
	FGUI_CHECK(whole == 6 && steps.m_saves == 1 && bench.free() && !bench.m_state.m_held_key);
	// an older key goes on
	fixture.key_down(VK_RIGHT);
	fixture.key_down(VK_UP);
	fixture.key_up(VK_UP);
	bench.frame();
	FGUI_CHECK(whole == 8 && steps.m_saves == 1);
	fixture.key_up(VK_RIGHT);
	bench.frame();
	FGUI_CHECK(whole == 8 && steps.m_saves == 2 && bench.free());

	// Escape ends the drag before it, not the press after it
	float value = 0.f;
	s_saver saver;
	bench.m_draw = [&] { saver.see(bench.m_ui.slider("s", "Slider", value, hundred), value); };
	bench.settle();
	const auto place = on_track(fixture, 0.74f);
	fixture.down(place);
	bench.frame();
	FGUI_CHECK(value == 74.f);
	bench.type("c");
	fixture.key(VK_ESCAPE);
	fixture.up(place);
	fixture.down(place);
	bench.frame();
	FGUI_CHECK(value == 0.f && saver.m_cancels == 1 && bench.m_state.m_press);
	fixture.up(place);
	fixture.down(place);
	fixture.key(VK_ESCAPE);
	bench.frame();
	FGUI_CHECK(value == 74.f && saver.m_saves == 1 && saver.m_cancels == 1);
	bench.frame();
	FGUI_CHECK(value == 74.f && saver.m_saves == 1 && saver.m_cancels == 2);
	fixture.up(place);
	bench.frame();
	FGUI_CHECK(value == 74.f && saver.m_saves == 1 && bench.free());

	// the same after a whole click, and the release of the second press comes a frame later
	value = 0.f;
	saver = {};
	bench.settle();
	fixture.click(place);
	fixture.key(VK_ESCAPE);
	fixture.down(on_track(fixture, 0.2f));
	bench.frame();
	FGUI_CHECK(value == 74.f && saver.m_saves == 1 && bench.m_state.m_press && !bench.m_ui.output().m_lost_id);
	fixture.up(on_track(fixture, 0.2f));
	for (int i = 0; i < 3; ++i) {
		bench.frame();
		FGUI_CHECK(!bench.m_ui.output().m_lost_id);
	}
	FGUI_CHECK(value == 20.f && saver.m_saved == 20. && saver.m_saves == 2 && !saver.m_cancels && bench.free());

	// a whole drag ends over another control before either is called
	auto& ui = bench.m_ui;
	s_ui_item first, second;
	s_ui_result slider;
	bool disabled = false, open = false;
	bench.m_draw = [&] {
		first = ui.item("first", ui_role::none);
		{
			auto locked = ui.disabled(disabled);
			second = ui.item("second", ui_role::checkbox);
		}
		slider = ui.slider("s", "Slider", value, hundred);
		if (std::exchange(open, false))
			ui.open_popup("menu");
		if (auto popup = ui.popup("menu"))
			ui.button("close", "Close");
	};
	bench.settle();
	const auto a = fixture.middle(first.m_bounds), b = fixture.middle(second.m_bounds);
	fixture.down(a);
	fixture.move(b);
	fixture.up(b);
	fixture.down(b);
	fixture.up(b);
	fixture.move(nowhere);
	fixture.begin();
	FGUI_CHECK(fixture.m_input.events().m_count == 6 && !ui.event_owned(first, 0));
	bench();
	FGUI_CHECK(!first.m_active && !second.m_active);
	for (size_t i = 0; i < 5; ++i) {
		FGUI_CHECK(ui.event_owned(first, i) == (i < 3));
		FGUI_CHECK(ui.event_owned(second, i) == (i >= 3));
	}
	FGUI_CHECK(!ui.event_used(5) && !ui.event_owned({}, 5) && !ui.event_owned(first, 5));
	FGUI_CHECK(!ui.event_owned(first, 6) && !ui.event_owned(first, SIZE_MAX));
	s_input_event event;
	size_t cursor = SIZE_MAX;
	FGUI_CHECK(!ui.next_pointer_event(first, cursor, event));
	cursor = 0;
	FGUI_CHECK(!ui.next_pointer_event({}, cursor, event));
	ui.end_frame();
	FGUI_CHECK(ui.event_used(0) && !ui.event_owned(first, 0) && !ui.next_pointer_event(first, cursor, event));
	fixture.m_renderer->end_frame();

	// the earlier item waits behind a commit. its replay has no index in the next input
	fixture.down(b);
	fixture.up(b);
	fixture.down(a);
	fixture.up(a);
	bench.frame();
	FGUI_CHECK(!bench.m_state.m_delayed.empty());
	fixture.down(b);
	fixture.up(b);
	fixture.begin();
	bench();
	FGUI_CHECK(ui.event_owned(second, 0) && !ui.event_owned(first, 0) && !ui.event_owned(first, SIZE_MAX));
	fixture.end();

	// a slider release defers the entire drag, including the release over another item
	const auto track = on_track(fixture, 0.8f);
	fixture.down(track);
	bench.frame();
	fixture.up(track);
	fixture.key_down(VK_SHIFT);
	fixture.down(a);
	fixture.move(b);
	fixture.up(b);
	fixture.key_up(VK_SHIFT);
	fixture.begin();
	bench();
	cursor = 0;
	FGUI_CHECK(slider.m_committed && !ui.next_pointer_event(first, cursor, event));
	const auto order = fixture.m_input.events().m_first_order + 2;
	fixture.end();

	// replay precedes a new press, which Escape cancels only for its owner
	fixture.down(a);
	fixture.key(VK_ESCAPE);
	fixture.up(a);
	fixture.begin();
	bench();
	cursor = 0;
	FGUI_CHECK(ui.next_pointer_event(first, cursor, event) && event.m_type == input_event_type::mouse_down);
	FGUI_CHECK(event.m_order == order && (event.m_modifiers & modifier_shift));
	FGUI_CHECK(ui.next_pointer_event(first, cursor, event) && event.m_type == input_event_type::mouse_move && event.m_order == order + 1);
	FGUI_CHECK(ui.next_pointer_event(first, cursor, event) && event.m_type == input_event_type::mouse_up && event.m_order == order + 2);
	FGUI_CHECK(ui.next_pointer_event(first, cursor, event) && event.m_type == input_event_type::mouse_down);
	FGUI_CHECK(event.m_order == fixture.m_input.events().m_first_order);
	FGUI_CHECK(ui.next_pointer_event(first, cursor, event) && event.m_type == input_event_type::cancel && !event.m_key);
	FGUI_CHECK(!ui.next_pointer_event(first, cursor, event));
	cursor = 0;
	FGUI_CHECK(!ui.next_pointer_event(second, cursor, event));
	fixture.end();

	fixture.down(b);
	fixture.m_input.cancel(input_cancel::capture_loss);
	fixture.begin();
	bench();
	cursor = 0;
	FGUI_CHECK(ui.next_pointer_event(first, cursor, event) && event.m_type == input_event_type::cancel && event.m_cancel == input_cancel::capture_loss);
	FGUI_CHECK(!ui.next_pointer_event(first, cursor, event));
	fixture.end();

	const auto previous = second;
	disabled = true;
	fixture.down(b);
	fixture.up(b);
	fixture.begin();
	bench();
	FGUI_CHECK(ui.event_used(0) && !ui.event_owned(second, 0) && !ui.event_owned(previous, 0));
	cursor = 0;
	FGUI_CHECK(!ui.next_pointer_event(second, cursor, event) && !ui.next_pointer_event(previous, cursor, event));
	fixture.end();
	disabled = false;
	open = true;
	bench.frame(2);
	fixture.down(a);
	fixture.up(a);
	fixture.begin();
	bench();
	FGUI_CHECK(ui.event_used(0) && !ui.event_owned({ ui_used }, 0) && !ui.event_owned(first, 0) && !ui.event_owned(first, 1));
	fixture.end();
}

FGUI_TEST(ui_viewport_drag) {
	s_bench bench(1.5f);
	auto& fixture = bench.m_fixture;
	auto& ui = bench.m_ui;
	s_ui_item view;
	bool disabled = false, hidden = false, modal = false, value = false;
	bench.m_draw = [&] {
		if (std::exchange(modal, false))
			ui.open_popup("dialog");
		s_ui_popup_desc desc;
		desc.m_modal = true;
		if (auto popup = ui.popup("dialog", desc))
			ui.button("stop", "Stop");
		if (!hidden) {
			auto off = ui.disabled(disabled);
			view = ui.item("view", ui_role::viewport, { 180.f, 80.f });
			FGUI_CHECK(!ui.button_behavior(view).m_context);
		}
		ui.checkbox("check", "Check", value);
	};
	bench.settle();
	const auto inside = fixture.middle(view.m_bounds);
	const auto next = [&](size_t& cursor, input_event_type type, uint8_t button = 0) {
		s_input_event event;
		FGUI_CHECK(ui.next_pointer_event(view, cursor, event) && event.m_type == type && event.m_button == button);
	};
	s_input_event event;
	for (const uint8_t first : { uint8_t(0), uint8_t(1) }) {
		const uint8_t second = static_cast<uint8_t>(first ^ 1);
		fixture.down(inside, first);
		fixture.down(inside, second);
		fixture.move(nowhere);
		fixture.up(nowhere, second);
		fixture.begin();
		bench();
		FGUI_CHECK(view.m_active && view.m_focused && !view.m_hovered);
		FGUI_CHECK(ui.event_owned(view, 0) && !ui.event_owned(view, 1) && ui.event_owned(view, 2) && !ui.event_owned(view, 3));
		size_t cursor = 0;
		next(cursor, input_event_type::mouse_down, first);
		next(cursor, input_event_type::mouse_move);
		FGUI_CHECK(!ui.next_pointer_event(view, cursor, event));
		fixture.end();

		fixture.up(nowhere, first);
		fixture.begin();
		bench();
		cursor = 0;
		next(cursor, input_event_type::mouse_up, first);
		FGUI_CHECK(!view.m_active && ui.event_owned(view, 0));
		fixture.end();
	}
	fixture.down(inside, 1);
	fixture.up(inside, 1);
	fixture.key(VK_LEFT);
	fixture.key(VK_NEXT);
	fixture.begin();
	bench();
	FGUI_CHECK(view.m_show_focus && !ui.stats().m_problem_count);
	for (size_t i = 0; i < 6; ++i)
		FGUI_CHECK(ui.event_owned(view, i));
	fixture.end();

	for (const bool escape : { true, false }) {
		fixture.down(inside, 1);
		if (escape)
			fixture.key(VK_ESCAPE);
		else
			fixture.m_input.cancel(input_cancel::capture_loss);
		fixture.up(inside, 1);
		fixture.begin();
		bench();
		size_t cursor = 0;
		next(cursor, input_event_type::mouse_down, 1);
		next(cursor, input_event_type::cancel);
		FGUI_CHECK(!ui.next_pointer_event(view, cursor, event) && !view.m_active);
		fixture.end();
	}

	// the later checkbox commits first. wheel input has no replay index; a removed viewport loses its queued drag
	const auto check = fixture.middle(ui_part::check);
	fixture.down(check);
	fixture.up(check);
	fixture.wheel(inside, 0.5f);
	fixture.begin();
	bench();
	FGUI_CHECK(value && ui.event_owned(view, 2));
	fixture.end();
	fixture.down(check);
	fixture.up(check);
	fixture.down(inside, 1);
	fixture.up(inside, 1);
	hidden = true;
	bench.frame();
	FGUI_CHECK(!value && !bench.m_state.m_delayed.empty());
	hidden = false;
	fixture.begin();
	bench();
	size_t replay = 0;
	FGUI_CHECK(!ui.next_pointer_event(view, replay, event));
	fixture.end();

	// the click and Left wait behind the checkbox, then arrive before fresh input
	fixture.down(check);
	fixture.up(check);
	fixture.down(inside);
	fixture.up(inside);
	fixture.key(VK_LEFT);
	fixture.begin();
	bench();
	const auto order = fixture.m_input.events().m_first_order + 2;
	size_t cursor = 0;
	FGUI_CHECK(value && ui.event_used(4) && !ui.event_owned(view, 4));
	FGUI_CHECK(!ui.next_viewport_event(view, cursor, event));
	fixture.end();

	fixture.wheel(inside, 0.5f);
	fixture.key(VK_HOME);
	fixture.begin();
	bench();
	FGUI_CHECK(ui.event_owned(view, 0) && ui.event_owned(view, 1));
	cursor = 0;
	FGUI_CHECK(ui.next_viewport_event(view, cursor, event) && event.m_type == input_event_type::mouse_down && event.m_order == order);
	FGUI_CHECK(ui.next_viewport_event(view, cursor, event) && event.m_type == input_event_type::mouse_up && event.m_order == order + 1);
	FGUI_CHECK(ui.next_viewport_event(view, cursor, event) && event.m_type == input_event_type::key_down && event.m_key == VK_LEFT);
	FGUI_CHECK(ui.next_viewport_event(view, cursor, event) && event.m_type == input_event_type::key_up && event.m_key == VK_LEFT);
	FGUI_CHECK(ui.next_viewport_event(view, cursor, event) && event.m_type == input_event_type::wheel && event.m_wheel.y == 0.5f);
	FGUI_CHECK(ui.next_viewport_event(view, cursor, event) && event.m_type == input_event_type::key_down && event.m_key == VK_HOME);
	FGUI_CHECK(ui.next_viewport_event(view, cursor, event) && event.m_type == input_event_type::key_up && event.m_key == VK_HOME);
	FGUI_CHECK(!ui.next_viewport_event(view, cursor, event));
	cursor = 0;
	next(cursor, input_event_type::mouse_down);
	next(cursor, input_event_type::mouse_up);
	FGUI_CHECK(!ui.next_pointer_event(view, cursor, event));
	fixture.end();

	for (bool* block : { &disabled, &hidden, &modal }) {
		fixture.down(inside, 1);
		bench.frame();
		FGUI_CHECK(view.m_active);
		*block = true;
		fixture.move(nowhere);
		fixture.begin();
		bench();
		FGUI_CHECK(!ui.event_owned(view, 0));
		fixture.end();
		*block = false;
		fixture.up(inside, 1);
		fixture.begin();
		bench();
		FGUI_CHECK(!view.m_active && !ui.event_owned(view, 0));
		fixture.end();
	}
	fixture.wheel(inside, 1.f);
	fixture.begin();
	bench();
	FGUI_CHECK(ui.event_used(0) && !ui.event_owned(view, 0));
	fixture.end();
}

FGUI_TEST(ui_viewport_wheel) {
	s_bench bench;
	auto& fixture = bench.m_fixture;
	auto& ui = bench.m_ui;
	s_ui_item view;
	bool disabled = false, clipped = false;
	bench.m_draw = [&] {
		if (auto area = ui.scroll_area("scroll", 120.f)) {
			auto off = ui.disabled(disabled);
			const float top = clipped ? 220.f : 0.f;
			view = ui.item_at("view", ui_role::viewport, s_rectf::from_edges(0, top, 200, top + 90.f));
			ui.item_at("overlay", ui_role::button, s_rectf::from_edges(0, 0, 40, 90));
			ui.space(300.f);
		}
	};
	bench.settle();
	const auto bounds = view.m_bounds;
	const auto inside = fixture.middle(bounds);
	fixture.wheel(inside, -0.5f);
	fixture.begin();
	bench();
	size_t cursor = 0;
	s_input_event event;
	FGUI_CHECK(ui.event_used(0) && ui.event_owned(view, 0) && !ui.next_pointer_event(view, cursor, event));
	FGUI_CHECK(view.m_bounds.m_top == bounds.m_top);
	fixture.end();
	fixture.wheel({ bounds.m_left + 20.f, inside.m_y }, -0.25f);
	fixture.begin();
	bench();
	FGUI_CHECK(!ui.event_owned(view, 0) && view.m_bounds.m_top < bounds.m_top);
	fixture.end();
	disabled = true;
	bench.frame();
	const float before = view.m_bounds.m_top;
	fixture.wheel(inside, -0.25f);
	fixture.begin();
	bench();
	FGUI_CHECK(!ui.event_owned(view, 0) && view.m_bounds.m_top < before);
	fixture.end();
	disabled = false;
	bench.frame();
	fixture.down({ inside.m_x, bounds.m_top + 12.f }, 1);
	bench.frame();
	FGUI_CHECK(view.m_active);
	clipped = true;
	fixture.move(nowhere);
	fixture.begin();
	bench();
	FGUI_CHECK(!view.m_visible && !view.m_active && !ui.event_owned(view, 0));
	fixture.end();
	fixture.up(nowhere, 1);
	bench.frame();
}

FGUI_TEST(ui_leading_checkbox) {
	s_bench bench(1.5f);
	auto& fixture = bench.m_fixture;
	auto& ui = bench.m_ui;
	bool leading = false, ordinary = false, disabled = false;
	s_ui_result result;
	bench.m_draw = [&] {
		auto off = ui.disabled(disabled);
		result = ui.leading_checkbox("first", "Show labels", leading);
		ui.checkbox("last", "Ordinary", ordinary);
	};
	bench.settle();
	const auto left = fixture.part(ui_part::check).m_bounds, right = fixture.part(ui_part::check, 1).m_bounds;
	FGUI_CHECK(left.m_right < right.m_left);
	// at 1.5x the snapped row edges have fractional logical coordinates.
	const double side = ui.style().m_metrics.m_check;
	for (const auto& box : { left, right }) {
		FGUI_CHECK(std::abs(box.width() - side) < 0.0001);
		FGUI_CHECK(std::abs(box.height() - side) < 0.0001);
	}
	fixture.click({ left.m_right + 24.f, fixture.middle(left).m_y });
	bench.frame();
	FGUI_CHECK(leading && !ordinary && result.m_activated && result.m_changed && result.m_committed && result.m_focused);
	bench.press(VK_SPACE);
	FGUI_CHECK(!leading && result.m_committed && fixture.part(ui_part::focus).m_bounds.m_left == left.m_left);
	fixture.down(fixture.middle(left), 1);
	fixture.up(fixture.middle(left), 1);
	bench.frame();
	FGUI_CHECK(result.m_context && !result.m_activated && !leading);
	disabled = true;
	fixture.click(fixture.middle(left));
	bench.frame();
	FGUI_CHECK(!leading && !result.m_changed && !fixture.part(ui_part::check).m_enabled);
}

FGUI_TEST(ui_combined_capture) {
	struct s_view {
		s_bench m_bench;
		c_ui_fixture& m_fixture = m_bench.m_fixture;
		s_ui_item m_button;
		int m_clicks = 0;
		float m_value = 0.f;
		s_ui_trace m_slider;
		std::vector<input_event_type> m_events;

		s_view() {
			m_bench.m_draw = [this] {
				auto& ui = m_bench.m_ui;
				if (auto area = ui.scroll_area("clip", 40.f)) {
					m_button = ui.item_at("action", ui_role::button, s_rectf::from_edges(0, 4, 120, 76));
					m_clicks += ui.button_behavior(m_button).m_activated;
					s_input_event event;
					size_t cursor = 0;
					while (ui.next_pointer_event(m_button, cursor, event))
						m_events.push_back(event.m_type);
				}
				ui.space(80.f);
				m_slider.add(ui.slider("gain", {}, m_value, hundred));
			};
			m_bench.settle();
		}
	} a, b;
	FGUI_CHECK(a.m_button.m_id && a.m_button.m_id == b.m_button.m_id);
	const auto box = a.m_button.m_bounds;
	const s_pointf inside(box.m_left + 10.f, box.m_top + 10.f);
	a.m_fixture.click({ inside.m_x, box.m_bottom - 5.f });
	a.m_bench.frame();
	FGUI_CHECK(!a.m_button.m_hovered && !a.m_clicks && a.m_events.empty());

	// only the first context has a commit ahead of its press
	a.m_fixture.click(on_track(a.m_fixture, 0.5f));
	a.m_fixture.down(inside);
	a.m_bench.frame();
	FGUI_CHECK(a.m_slider.m_committed == 1 && a.m_value == 50.f && a.m_events.empty() && !a.m_bench.m_state.m_delayed.empty());
	b.m_fixture.down(inside);
	b.m_bench.frame();
	FGUI_CHECK(b.m_button.m_active && b.m_value == 0.f);
	a.m_fixture.m_input.cancel(input_cancel::capture_loss);
	a.m_bench.frame();
	FGUI_CHECK(a.m_events.size() == 2 && a.m_events[0] == input_event_type::mouse_down && a.m_events[1] == input_event_type::cancel);
	FGUI_CHECK(!a.m_clicks && a.m_bench.free() && a.m_bench.m_state.m_delayed.empty());
	b.m_fixture.up(inside);
	b.m_bench.frame();
	FGUI_CHECK(b.m_clicks == 1 && b.m_button.m_focused && b.m_bench.free());
	a.m_fixture.up(inside);
	a.m_bench.frame();
	b.m_bench.press(VK_SPACE);
	FGUI_CHECK(!a.m_clicks && a.m_value == 50.f && a.m_slider.m_committed == 1 && !a.m_slider.m_cancelled);
	FGUI_CHECK(b.m_clicks == 2 && b.m_button.m_show_focus && b.m_bench.m_ui.event_used(0) && b.m_bench.m_ui.event_used(1));
}

namespace {
	enum class ui_key_end { release, escape, key_up };

	// a number that belongs to the chosen row, and whatever can choose another one. all of it is called before the number, or after it
	struct s_rows {
		s_bench m_bench;
		bool m_first;
		float m_values[3]{ 10.f, 20.f, 30.f };
		int m_index = 1, m_clicks = 0, m_menus = 0, m_lost = 0, m_presses = 0;
		std::string m_filter;
		s_saver m_number{ 20. };
		std::vector<int> m_chosen;

		explicit s_rows(bool first) : m_first(first) {
			m_bench.m_draw = [this] {
				auto& ui = m_bench.m_ui;
				const auto number = [&] {
					auto id = ui.push_id(m_index);
					const int row = m_index;
					const auto result = ui.slider("number", "Number", m_values[row], hundred);
					if (row == 1)
						m_number.see(result, m_values[1]);
				};
				if (!m_first)
					number();
				const auto choose = [this](const s_ui_result& result) {
					if (result.m_changed)
						m_chosen.push_back(m_index);
					m_menus += result.m_context;
				};
				choose(ui.list_box("list", m_index, { "a", "b", "c" }, 4));
				choose(ui.slider("pick", "Pick", m_index, { 0, 2 }));
				s_ui_text_field_desc live;
				live.m_live = true;
				if (ui.text_field("filter", {}, m_filter, live).m_changed)
					m_index = static_cast<int>(m_filter.size() % 3);
				m_presses += ui.button("next", "Next").m_activated;
				if (m_first)
					number();
			};
			m_bench.settle();
		}

		c_ui_fixture& fixture() { return m_bench.m_fixture; }
		void frame(int count = 1) {
			for (int i = 0; i < count; ++i) {
				m_bench.frame();
				m_lost += m_bench.m_ui.output().m_lost_id != 0;
			}
		}
		void type() {
			fixture().click(fixture().middle(ui_part::field, m_first ? 2 : 0));
			frame();
			FGUI_CHECK(m_bench.editing());
			m_bench.type("77");
		}
		bool kept() const { return m_values[0] == 10.f && m_values[1] == 77.f && m_values[2] == 30.f && m_number.m_saves == 1 && !m_number.m_cancels && !m_lost; }
	};
}

// a number is typed, and what comes in the same frame chooses another row. the number is written first, then everything else, in order and once
FGUI_TEST(ui_edit_first) {
	for (const bool first : { true, false }) {
		enum { two_presses, clicks, track, arrows, letters, filter, menu, many, count };
		for (int variant = 0; variant < 2 * count; ++variant) {
			const int what = variant / 2;
			s_rows rows(first);
			auto& fixture = rows.fixture();
			auto& bench = rows.m_bench;
			const auto row = [&](size_t i) { return fixture.middle(ui_part::item, i); };
			const auto pick = [&](float share) { return on_track(fixture, share, first ? 0 : 1); };
			const uint8_t back = first ? modifier_shift : 0;
			const int tabs = first ? 4 : 1; // to the list
			const auto to_list = [&] {
				for (int i = 0; i < tabs; ++i)
					fixture.key(VK_TAB, back);
			};
			rows.type();
			if (variant % 2) // then only the end of the edit is in the frame of the press
				rows.frame();
			std::vector<int> chosen;
			int menus = 0;
			switch (what) {
			case two_presses:
				fixture.click(row(0));
				fixture.down(row(2));
				chosen = { 0, 2 };
				break;
			case clicks:
				fixture.click(row(0));
				fixture.click(row(2));
				fixture.click(row(0));
				chosen = { 0, 2, 0 };
				break;
			case track:
				fixture.down(pick(0.f));
				chosen = { 0 };
				break;
			case arrows:
				to_list();
				fixture.key(VK_UP);
				chosen = { 0 };
				break;
			case letters:
				to_list();
				bench.type("c");
				chosen = { 2 };
				break;
			case filter:
				fixture.click(fixture.middle(ui_part::field, first ? 1 : 2));
				bench.type("xy");
				chosen = {};
				break;
			case menu:
				fixture.down(row(2), 1);
				fixture.up(row(2), 1);
				fixture.click(row(0));
				chosen = { 2, 0 };
				menus = 1;
				break;
			case many: // more than there was room for once
				for (int i = 0; i < 40; ++i)
					fixture.click(row(i % 2 ? 2 : 0));
				for (int i = 0; i < 40; ++i)
					chosen.push_back(i % 2 ? 2 : 0);
				break;
			default:
				break;
			}
			rows.frame();
			FGUI_CHECK(rows.kept());
			rows.frame(2);
			if (what == two_presses)
				fixture.up(row(2));
			else if (what == track)
				fixture.up(pick(0.f));
			rows.frame(45);
			if (rows.m_chosen != chosen || !rows.kept())
				std::printf("first %d, what %d: %zu chosen, lost %d, number %g\n", first, what, rows.m_chosen.size(), rows.m_lost, rows.m_values[1]);
			FGUI_CHECK(rows.kept() && rows.m_chosen == chosen && rows.m_menus == menus && (what != filter || (rows.m_filter == "xy" && rows.m_index == 2)));
			fixture.key(VK_ESCAPE);
			rows.frame(2);
			FGUI_CHECK(rows.kept() && bench.free() && bench.m_state.m_delayed.empty());
		}
	}

	// every input in a frame of its own: the press ends the typing, and that is written before the row changes
	for (int variant = 0; variant < 3; ++variant) {
		s_rows rows(true);
		auto& pointer = rows.fixture();
		rows.type();
		rows.frame();
		const auto first = pointer.middle(ui_part::item, 0);
		pointer.down(first);
		if (variant == 1)
			pointer.up(first);
		else if (variant == 2) // let go of on another row, that is no click
			pointer.up(pointer.middle(ui_part::item, 2));
		rows.frame();
		FGUI_CHECK(rows.kept() && rows.m_index == 1 && !rows.m_bench.m_state.m_delayed.empty());
		if (!variant)
			pointer.up(first);
		rows.frame();
		FGUI_CHECK(rows.kept() && rows.m_index == (variant < 2 ? 0 : 1) && rows.m_bench.m_state.m_delayed.empty());
		rows.frame(2);
		FGUI_CHECK(rows.kept() && rows.m_chosen.size() == (variant < 2 ? 1u : 0u) && rows.m_bench.free());
	}

	// a control that is not called in the frame in which its input waits
	s_bench bench;
	auto& fixture = bench.m_fixture;
	auto& ui = bench.m_ui;
	std::string text = "old", above = "above";
	int hidden = 0;
	bench.m_draw = [&] {
		if (hidden)
			--hidden;
		else
			ui.text_field("above", {}, above);
		ui.text_field("text", {}, text);
	};
	const auto edit = [&](int frames) {
		text = "old";
		above = "above";
		bench.settle();
		fixture.click(fixture.middle(ui_part::field, 1));
		bench.frame();
		bench.type("x");
		fixture.key(VK_TAB, modifier_shift);
		bench.type("new");
		hidden = frames;
		int lost = 0;
		for (int i = 0; i < 5; ++i) {
			bench.frame();
			FGUI_CHECK(!ui.output().m_lost_id || ui.output().m_lost_id == id_of({ "w", "above" }));
			lost += ui.output().m_lost_id != 0;
		}
		return lost;
	};
	FGUI_CHECK(edit(1) == 0 && bench.editing());
	bench.press(VK_RETURN);
	FGUI_CHECK(above == "new" && text.find('x') != std::string::npos && bench.free());
	FGUI_CHECK(edit(3) == 1 && above == "above" && text.find('x') != std::string::npos && bench.free());

	// a key and a button that go up after an edit of the list and a click on something above: their release waits, and is no loss
	{
		s_bench both;
		auto& pointer = both.m_fixture;
		float value = 50.f;
		int clicks = 0, menus = 0, chosen = 0;
		s_saver saver{ 50. };
		both.m_draw = [&] {
			const auto pressed = both.m_ui.button("above", "Above");
			clicks += pressed.m_activated;
			menus += pressed.m_context;
			saver.see(both.m_ui.slider("s", "Slider", value, hundred), value);
			both.m_ui.list_box("list", chosen, { "a", "b", "c" }, 4);
		};
		both.settle();
		const auto button = pointer.middle(ui_part::button), row = pointer.middle(ui_part::item, 2);
		both.press(VK_TAB);
		both.press(VK_TAB);
		pointer.key_down(VK_RIGHT);
		pointer.click(row);
		pointer.click(button);
		pointer.key_up(VK_RIGHT);
		both.frame();
		FGUI_CHECK(value == 51.f && !saver.m_saves && !clicks);
		both.frame(3);
		FGUI_CHECK(value == 51.f && saver.m_saves == 1 && clicks == 1 && both.free() && !both.m_state.m_held_key);

		const auto place = on_track(pointer, 0.2f);
		pointer.down(place);
		pointer.down(row, 1);
		pointer.up(row, 1);
		pointer.down(button, 1);
		pointer.up(button, 1);
		pointer.up(place);
		for (int i = 0; i < 4; ++i) {
			both.frame();
			FGUI_CHECK(!both.m_ui.output().m_lost_id);
		}
		FGUI_CHECK(value == 20.f && saver.m_saves == 2 && !saver.m_cancels && menus == 1 && both.free());
	}

	// one control is stepped at a time, also if the router saw the older key go up already and its release still waits. in both orders of the calls
	for (const bool swapped : { false, true }) {
		s_bench both;
		auto& pointer = both.m_fixture;
		float older = 50.f, last = 20.f;
		int count = 5;
		s_saver saved_older{ 50. }, saved_count{ 5. }, saved_last{ 20. };
		both.m_draw = [&] {
			for (const bool stepper : { swapped, !swapped })
				if (stepper)
					saved_count.see(both.m_ui.stepper("count", "Count", count, { 0, 10 }), count);
				else
					saved_older.see(both.m_ui.slider("older", "Older", older, hundred), older);
			saved_last.see(both.m_ui.slider("last", "Last", last, hundred), last);
		};
		both.settle();
		for (int i = 0; i < 1 + swapped; ++i)
			both.press(VK_TAB);
		pointer.key_down(VK_RIGHT);
		both.frame();
		FGUI_CHECK(older == 51.f && !saved_older.m_saves);
		// Tab gives the stepper the whole keyboard until the end of the frame, so the router does not ask whose key is held
		pointer.key(VK_TAB, swapped ? modifier_shift : 0);
		pointer.key_down(VK_DOWN);
		pointer.click(on_track(pointer, 0.4f, 1));
		pointer.key_up(VK_RIGHT);
		pointer.key_up(VK_DOWN);
		for (int i = 0; i < 5; ++i) {
			both.frame();
			FGUI_CHECK(!both.m_ui.output().m_lost_id);
		}
		if (older != 51.f || saved_older.m_saves != 1 || count != 5 || saved_count.m_saves || last != 40.f || saved_last.m_saves != 1)
			std::printf("swapped %d: older %g saves %d, count %d saves %d, last %g saves %d\n", swapped, older, saved_older.m_saves, count, saved_count.m_saves, last, saved_last.m_saves);
		FGUI_CHECK(older == 51.f && saved_older.m_saves == 1 && count == 5 && !saved_count.m_saves && last == 40.f && saved_last.m_saves == 1);
		FGUI_CHECK(both.free() && !both.m_state.m_held_key);
	}

	// disabled in the frame in which its input waits: that is dropped like the rest, also when it is enabled again
	for (const bool click : { true, false }) {
		s_bench both;
		auto& pointer = both.m_fixture;
		std::string live = "live";
		float number = 20.f;
		int clicks = 0;
		bool off = false;
		both.m_draw = [&] {
			auto locked = both.m_ui.disabled(off);
			s_ui_text_field_desc desc;
			desc.m_live = true;
			clicks += both.m_ui.button("above", "Above").m_activated;
			both.m_ui.text_field("live", {}, live, desc);
			both.m_ui.slider("s", "Slider", number, hundred);
		};
		both.settle();
		pointer.click(pointer.middle(ui_part::field, 1));
		both.frame();
		both.type("7");
		if (click) {
			pointer.click(pointer.middle(ui_part::button));
		} else {
			pointer.click(pointer.middle(ui_part::field, 0));
			both.type("x");
		}
		off = true;
		both.frame();
		off = false;
		both.frame();
		FGUI_CHECK(!pointer.part(ui_part::field, 0).m_editing);
		both.frame(3);
		FGUI_CHECK(!clicks && live == "live" && number == 20.f && both.free() && both.m_state.m_delayed.empty());
	}

	// a number that is dragged or stepped, and its row is left in the frame in which that ends
	for (const auto end : { ui_key_end::release, ui_key_end::escape, ui_key_end::key_up }) {
		s_rows rows(true);
		auto& pointer = rows.fixture();
		const auto row = pointer.middle(ui_part::item, 0);
		const auto place = on_track(pointer, 0.77f, 1);
		if (end == ui_key_end::key_up) {
			pointer.click(place);
			rows.frame(2);
			rows.m_number = { rows.m_values[1] };
			pointer.key_down(VK_RIGHT);
		} else {
			pointer.down(place);
		}
		rows.frame();
		const float held = rows.m_values[1];
		FGUI_CHECK(held != 20.f && !rows.m_number.m_saves);
		if (end == ui_key_end::release)
			pointer.up(place);
		else if (end == ui_key_end::escape)
			pointer.key_down(VK_ESCAPE);
		else
			pointer.key_up(VK_RIGHT);
		if (end == ui_key_end::escape)
			pointer.up(place);
		pointer.click(row);
		rows.frame(4);
		pointer.key_up(VK_ESCAPE);
		rows.frame();
		const bool escaped = end == ui_key_end::escape;
		FGUI_CHECK(rows.m_values[1] == (escaped ? 20.f : held) && rows.m_number.m_saves == (escaped ? 0 : 1) && rows.m_number.m_cancels == (escaped ? 1 : 0));
		FGUI_CHECK(rows.m_index == 0 && !rows.m_lost && rows.m_bench.free());
	}

	// the router and a control with more edits than calls leave the same loss for the next frame. it is one, or there would be more in every frame
	{
		s_bench both;
		auto& pointer = both.m_fixture;
		float values[2]{};
		both.m_draw = [&] {
			for (int i = 0; i < 2; ++i)
				both.m_ui.slider(i, "Slider", values[i], hundred);
		};
		both.settle();
		for (const int i : { 0, 0, 1, 0, 1, 1 })
			pointer.click(on_track(pointer, 0.2f, i));
		pointer.m_input.clear_for(input_cancel::focus_loss);
		for (int i = 0; i < 2; ++i) {
			both.frame();
			const auto& delayed = both.m_state.m_delayed;
			FGUI_CHECK(std::count_if(delayed.begin(), delayed.end(), [](const s_ui_event& event) { return event.m_input.m_type == input_event_type::cancel; }) == 1);
		}
		both.frame(4);
		FGUI_CHECK(values[0] == 20.f && values[1] == 20.f && both.m_state.m_delayed.empty() && both.free());
	}

	// the window is lost after the click: the click counts, a press that is still down does not
	for (const bool released : { true, false }) {
		s_rows rows(true);
		auto& rows_input = rows.fixture();
		rows.type();
		rows_input.down(on_track(rows_input, 0.f));
		if (released)
			rows_input.up(on_track(rows_input, 0.f));
		rows_input.m_input.clear_for(input_cancel::focus_loss);
		rows.frame(3);
		FGUI_CHECK(rows.kept() && rows.m_index == (released ? 0 : 1) && rows.m_bench.free());
	}
}

// only the end of an edit makes something wait. one input, or several without such an end, act in the frame in which they come, in every order
FGUI_TEST(ui_no_wait) {
	s_bench bench;
	auto& fixture = bench.m_fixture;
	auto& ui = bench.m_ui;
	auto& waiting = bench.m_state.m_delayed;
	int clicks[2]{}, menus = 0, index = 0, count = 5;
	bool check = false;
	float value = 50.f;
	std::string text = "text";
	s_ui_shortcut shortcut{ 'A', 0 };
	s_ui_trace list, box, slider, stepper, field, key;
	bench.m_draw = [&] {
		const auto above = ui.button("above", "Above");
		clicks[0] += above.m_activated;
		menus += above.m_context;
		list.add(ui.list_box("list", index, { "a", "b", "c" }, 4));
		box.add(ui.checkbox("check", "Check", check));
		slider.add(ui.slider("s", "Slider", value, hundred));
		stepper.add(ui.stepper("n", "Count", count, { 0, 10 }));
		field.add(ui.text_field("text", {}, text));
		clicks[1] += ui.button("below", "Below").m_activated;
		key.add(ui.keybind("key", {}, shortcut));
	};
	bench.settle();
	const auto above = fixture.middle(ui_part::button, 0), below = fixture.middle(ui_part::button, 1);

	// one at a time, from the last to the first
	fixture.click(below);
	bench.frame();
	FGUI_CHECK(clicks[1] == 1 && waiting.empty());
	fixture.click(fixture.middle(ui_part::field, 2));
	bench.frame();
	FGUI_CHECK(bench.editing() && waiting.empty());
	bench.press(VK_END);
	bench.type("x");
	bench.frame();
	FGUI_CHECK(waiting.empty());
	bench.press(VK_RETURN);
	FGUI_CHECK(text == "textx" && field.m_committed == 1 && waiting.empty());
	fixture.click(on_track(fixture, 0.2f));
	bench.frame();
	FGUI_CHECK(value == 20.f && slider.is(1, 1, 0) && waiting.empty());
	bench.press(VK_RIGHT);
	FGUI_CHECK(value == 21.f && slider.is(2, 2, 0) && waiting.empty());
	fixture.click(fixture.middle(ui_part::check));
	bench.frame();
	FGUI_CHECK(check && box.m_changed == 1 && box.m_committed == 1 && waiting.empty());
	fixture.click(fixture.middle(ui_part::item, 2));
	bench.frame();
	FGUI_CHECK(index == 2 && list.m_changed == 1 && list.m_committed == 1 && waiting.empty());

	// several, and all of them end nothing before something above gets its own
	fixture.click(below);
	fixture.click(above);
	fixture.down(above, 1);
	fixture.up(above, 1);
	bench.frame();
	FGUI_CHECK(clicks[0] == 1 && clicks[1] == 2 && menus == 1 && waiting.empty());
	fixture.down(on_track(fixture, 0.6f));
	fixture.move(on_track(fixture, 0.7f));
	fixture.wheel(above, 1.f);
	fixture.down(above, 1);
	fixture.up(above, 1);
	bench.frame();
	FGUI_CHECK(slider.m_changed == 3 && slider.m_committed == 2 && menus == 2 && waiting.empty());
	fixture.up(on_track(fixture, 0.7f));
	bench.frame();
	FGUI_CHECK(slider.m_committed == 3 && waiting.empty());
	const auto track = on_track(fixture, 0.3f);
	fixture.down(track, 1);
	fixture.up(track, 1);
	fixture.down(above, 1);
	fixture.up(above, 1);
	bench.frame();
	FGUI_CHECK(menus == 3 && slider.m_committed == 3 && waiting.empty());
	const float before = value;
	fixture.key_down(VK_RIGHT);
	fixture.click(above);
	fixture.key_up(VK_RIGHT);
	bench.frame();
	FGUI_CHECK(value == before + 1.f && slider.m_committed == 4 && clicks[0] == 2 && waiting.empty());

	fixture.click(fixture.middle(ui_part::field, 3));
	fixture.click(above);
	bench.frame();
	FGUI_CHECK(clicks[0] == 3 && key.is(0, 0, 1, 1) && waiting.empty() && bench.free());
	clicks[0] = 2;

	// a box in which nothing was typed ends without a wait: opened before, or in the same frame, also with the caret moved
	for (int way = 0; way < 3; ++way) {
		const float share = 0.2f + 0.1f * static_cast<float>(way);
		fixture.click(fixture.middle(ui_part::field, 2));
		if (way < 2)
			bench.frame();
		if (way)
			fixture.key(VK_LEFT);
		if (way == 1)
			bench.frame();
		fixture.down(on_track(fixture, share));
		bench.frame();
		FGUI_CHECK(value == std::round(share * 100.f) && waiting.empty() && !bench.editing());
		fixture.up(on_track(fixture, share));
		bench.frame();
		FGUI_CHECK(waiting.empty() && bench.free() && text == "textx" && field.m_committed == 1);
	}
	slider.m_committed = 4;

	// what ends an edit, and then something below, also of the control itself but without another edit
	fixture.click(fixture.middle(ui_part::item, 0));
	fixture.click(on_track(fixture, 0.2f));
	fixture.click(below);
	bench.frame();
	FGUI_CHECK(index == 0 && list.m_changed == 2 && list.m_committed == 2 && value == 20.f && slider.m_committed == 5 && clicks[1] == 3 && waiting.empty());
	// and the other way round, for the control
	fixture.click(below);
	fixture.click(fixture.middle(ui_part::check));
	fixture.click(above);
	bench.frame();
	FGUI_CHECK(!check && clicks[1] == 4 && clicks[0] == 2 && !waiting.empty());
	bench.frame();
	FGUI_CHECK(clicks[0] == 3 && waiting.empty() && bench.free());
	// a right click chooses a row, and what comes above it is for that one
	fixture.down(fixture.middle(ui_part::item, 1), 1);
	fixture.up(fixture.middle(ui_part::item, 1), 1);
	fixture.down(above, 1);
	fixture.up(above, 1);
	bench.frame();
	FGUI_CHECK(index == 1 && menus == 3);
	bench.frame();
	FGUI_CHECK(menus == 4 && waiting.empty());
	// a key that chooses at once
	fixture.click(fixture.middle(ui_part::item, 0));
	bench.frame();
	for (const bool letter : { false, true }) {
		if (letter)
			bench.type("c");
		else
			fixture.key(VK_DOWN);
		fixture.click(above);
		bench.frame();
		FGUI_CHECK(index == 1 + letter && clicks[0] == 3 + letter);
		bench.frame();
		FGUI_CHECK(clicks[0] == 4 + letter && waiting.empty() && bench.free());
		fixture.click(fixture.middle(ui_part::item, index));
		bench.frame();
	}
}

// a key that waits is not recorded meanwhile, it would count twice. the page keys are for the area, which is called before the number
FGUI_TEST(ui_wait_once) {
	s_bench bench;
	auto& fixture = bench.m_fixture;
	s_ui_shortcut shortcut{ 'A', 0 };
	float value = 20.f;
	s_ui_trace trace;
	bench.m_draw = [&] {
		if (auto area = bench.m_ui.scroll_area("area", 200.f)) {
			bench.m_ui.slider("s", "Slider", value, hundred);
			trace.add(bench.m_ui.keybind("k", {}, shortcut));
			for (int i = 0; i < 300; ++i)
				bench.m_ui.label("x");
		}
	};
	bench.settle();
	fixture.click(fixture.middle(ui_part::field, 0));
	bench.frame();
	bench.type("7");
	fixture.click(fixture.middle(ui_part::field, 1));
	fixture.key(VK_NEXT);
	fixture.key_down(VK_NEXT);
	bench.frame();
	FGUI_CHECK(value == 7.f && trace.m_activated == 1 && trace.m_committed == 0 && !bench.m_state.m_delayed.empty() && bench.m_ui.event_used(5));
	bench.frame();
	fixture.key_up(VK_NEXT);
	bench.frame();
	FGUI_CHECK(bench.m_ui.event_used(0) && shortcut.m_key == 'A' && trace.m_committed == 0 && bench.editing());
	bench.press('K');
	FGUI_CHECK(shortcut.m_key == 'K' && trace.m_committed == 1 && bench.free());

	// Enter twice closes and opens a field again, the second time a frame later. the press after that is for a slider that was called already
	std::string text = "text";
	s_saver saver{ 7. };
	s_ui_trace field;
	bench.m_draw = [&] {
		saver.see(bench.m_ui.slider("s", "Slider", value, hundred), value);
		field.add(bench.m_ui.text_field("text", {}, text));
	};
	bench.settle();
	fixture.click(fixture.middle(ui_part::field, 1));
	bench.frame();
	FGUI_CHECK(bench.editing() && value == 7.f);
	fixture.key(VK_RETURN);
	fixture.key(VK_RETURN);
	fixture.down(on_track(fixture, 0.4f));
	bench.frame();
	FGUI_CHECK(value == 40.f && !saver.m_saves);
	fixture.up(on_track(fixture, 0.4f));
	bench.frame();
	FGUI_CHECK(value == 40.f && saver.m_saves == 1 && !saver.m_cancels);
	bench.frame(2);
	FGUI_CHECK(value == 40.f && saver.m_saves == 1 && field.is(0, 0, 0, 1) && bench.free() && bench.m_state.m_delayed.empty() && !bench.m_ui.output().m_lost_id);
}

// what waits comes to an end: each frame takes at least one of it, more than there is room for is dropped, and so it is by a frame without the ui
FGUI_TEST(ui_waiting_ends) {
	s_bench bench;
	auto& fixture = bench.m_fixture;
	auto& waiting = bench.m_state.m_delayed;
	int count = 0;
	s_saver saver;
	float value = 50.f;
	s_saver slider{ 50. };
	bench.m_draw = [&] {
		saver.see(bench.m_ui.stepper("n", "Count", count, { 0, 1000000 }), count);
		slider.see(bench.m_ui.slider("s", "Slider", value, hundred), value);
	};
	bench.settle();
	const auto& box = fixture.part(ui_part::field).m_bounds;
	const s_pointf plus(box.m_right - 6.f, c_ui_fixture::middle(box).m_y);
	const auto push = [&](int clicks) {
		for (int i = 0; i < clicks; ++i) {
			fixture.down(plus);
			fixture.up(plus);
		}
	};
	fixture.move(plus);
	bench.frame(2);
	push(1);
	bench.frame();
	FGUI_CHECK(count == 1 && saver.m_saves == 1);

	// nearly as much as an input takes in a frame. all of it counts, and no frame is without progress
	constexpr int clicks = static_cast<int>(input_event_capacity) / 2 - 2;
	push(clicks);
	const int all = 1 + clicks;
	for (size_t left = input_event_capacity; count < all;) {
		bench.frame();
		FGUI_CHECK(waiting.size() < left && (waiting.empty() || bench.m_ui.output().m_redraw_after == 0.f));
		left = waiting.size();
	}
	FGUI_CHECK(count == all && saver.m_saves == all && waiting.empty() && bench.free());
	bench.frame(2);
	FGUI_CHECK(count == all && bench.m_ui.output().m_redraw_after != 0.f);

	// thousands in one frame: the input keeps those after its last cancel
	push(3000);
	bench.frame(clicks);
	FGUI_CHECK(count <= all + clicks + 2 && saver.m_saves == count && waiting.empty() && !bench.m_state.m_drag.m_id);
	fixture.m_input.clear_for(input_cancel::cleared);
	bench.frame();

	// an edit that ends in every frame, and as many new ones: it stays as it is, and is done soon after the last one
	const int start = count;
	push(4);
	for (int i = 0; i < 200; ++i) {
		push(1);
		bench.frame();
		FGUI_CHECK(waiting.size() <= 12);
	}
	bench.frame(8);
	FGUI_CHECK(count == start + 204 && saver.m_saves == count && waiting.empty() && bench.free());

	// more in every frame than a call reports. what was saved stands, and what comes afterwards counts again
	size_t most = 0;
	for (int i = 0; i < 400; ++i) {
		push(8);
		bench.frame();
		most = (std::max)(most, waiting.size());
		FGUI_CHECK(count == saver.m_saves);
	}
	FGUI_CHECK(most > input_event_capacity && most <= input_event_capacity + 16);
	bench.frame(static_cast<int>(input_event_capacity));
	FGUI_CHECK(waiting.empty() && count == saver.m_saves && bench.free());
	const int now = count;
	push(1);
	bench.frame();
	FGUI_CHECK(count == now + 1 && saver.m_saves == now + 1);

	// something is held when it gets too much. that ends, and gives back what it had
	fixture.down(on_track(fixture, 0.2f));
	bench.frame();
	FGUI_CHECK(value == 20.f);
	fixture.up(on_track(fixture, 0.2f));
	fixture.key_down(VK_RIGHT);
	bench.frame();
	FGUI_CHECK(slider.m_saves == 1);
	bench.frame();
	FGUI_CHECK(value == 21.f);
	for (int i = 0; i < 80; ++i) {
		push(8);
		bench.frame();
	}
	FGUI_CHECK(value == 20.f && slider.m_saves == 1 && slider.m_cancels == 1);
	fixture.key_up(VK_RIGHT);
	bench.frame(static_cast<int>(input_event_capacity));
	FGUI_CHECK(value == 20.f && slider.m_saves == 1 && slider.m_cancels == 1 && waiting.empty() && bench.free());

	// frames without the ui, without and with input in them, abandoned ones and the loss of the window
	for (int way = 0; way < 4; ++way) {
		const int before = count;
		fixture.move(plus);
		push(10);
		bench.frame();
		FGUI_CHECK(count == before + 1 && !waiting.empty());
		const bool dropped = way == 1 || way == 2;
		if (way < 2) {
			if (way)
				fixture.move(nowhere);
			fixture.frame_without_ui();
		} else if (way == 2) {
			fixture.begin();
			fixture.m_renderer->abandon_frame();
		} else {
			fixture.m_input.clear_for(input_cancel::focus_loss);
		}
		bench.frame(12);
		if (count != before + (dropped ? 1 : 10) || saver.m_saves != count || !waiting.empty() || !bench.free())
			std::printf("way %d: from %d to %d, saved %d, %zu wait, free %d\n", way, before, count, saver.m_saves, waiting.size(), bench.free());
		FGUI_CHECK(count == before + (dropped ? 1 : 10) && saver.m_saves == count && waiting.empty() && bench.free());
	}
}

// the same inputs in one frame and in a frame each end the same way, whatever they are
FGUI_TEST(ui_same_in_one_frame) {
	uint32_t seed = 20261224;
	const auto below = [&seed](uint32_t count) {
		seed ^= seed << 13;
		seed ^= seed >> 17;
		seed ^= seed << 5;
		return seed % count;
	};
	for (int round = 0; round < 400; ++round) {
		const bool first = round % 2 != 0;
		std::vector<uint32_t> inputs(1 + below(9));
		for (auto& what : inputs)
			what = below(9);
		s_rows together(first), apart(first);
		for (auto* rows : { &together, &apart }) {
			auto& fixture = rows->fixture();
			// where everything is at the start, nothing of it moves
			std::vector<s_pointf> places;
			for (size_t i = 0; i < 3; ++i)
				places.push_back(fixture.middle(ui_part::item, i));
			for (const float share : { 0.f, 0.5f, 1.f })
				places.push_back(on_track(fixture, share, first ? 0 : 1));
			const auto next = fixture.middle(ui_part::button);
			rows->type();
			bool ended = false;
			for (const uint32_t what : inputs) {
				if (what < 6)
					fixture.click(places[what]);
				else if (what == 6)
					fixture.click(next);
				else if (what == 7)
					fixture.key(VK_RETURN, ended ? modifier_ctrl : 0); // only the first one is for the number
				else
					fixture.wheel(nowhere, 1.f);
				ended = true;
				if (rows == &apart)
					rows->frame(3);
			}
			rows->frame(40);
		}
		const auto text = [](s_rows& rows) {
			std::string all = std::to_string(rows.m_values[0]) + " " + std::to_string(rows.m_values[1]) + " " + std::to_string(rows.m_values[2]) + " index " + std::to_string(rows.m_index) + " saves " + std::to_string(rows.m_number.m_saves) +
				" lost " + std::to_string(rows.m_lost) + " chosen";
			for (const int row : rows.m_chosen)
				all += " " + std::to_string(row);
			return all;
		};
		if (text(together) != text(apart)) {
			std::printf("round %d, number %s:", round, first ? "last" : "first");
			for (const uint32_t what : inputs)
				std::printf(" %u", what);
			std::printf("\n  one frame:   %s\n  each its own: %s\n", text(together).c_str(), text(apart).c_str());
			FGUI_CHECK(false);
		}
		FGUI_CHECK(together.kept() || inputs[0] == 8);
	}
}

// a key that waited for the box was the ui's when it came, and its release is too: it is the program that would get the release alone
FGUI_TEST(ui_key_waited) {
	s_bench bench;
	auto& fixture = bench.m_fixture;
	s_ui_shortcut shortcut{ 'A', 0 };
	float value = 20.f;
	bench.m_draw = [&] {
		if (auto area = bench.m_ui.scroll_area("area", 200.f)) {
			bench.m_ui.keybind("k", {}, shortcut);
			bench.m_ui.slider("s", "Slider", value, hundred);
			for (int i = 0; i < 300; ++i)
				bench.m_ui.label("x");
		}
	};
	bench.settle();
	fixture.click(fixture.middle(ui_part::field, 1));
	bench.frame();
	bench.type("7");
	fixture.click(fixture.middle(ui_part::field, 0));
	fixture.key(VK_NEXT); // scrolls, and is what the box records
	fixture.key_down(VK_NEXT);
	bench.frame();
	FGUI_CHECK(value == 7.f && shortcut.m_key == 'A' && bench.m_ui.event_used(5));
	bench.frame();
	FGUI_CHECK(shortcut.m_key == VK_NEXT && !shortcut.m_modifiers && bench.free());
	fixture.key_up(VK_NEXT);
	bench.frame();
	FGUI_CHECK(bench.m_ui.event_used(0));
	// and nothing of it stays
	fixture.key(VK_F1);
	bench.frame();
	FGUI_CHECK(!bench.m_ui.event_used(0) && !bench.m_ui.event_used(1));
}

namespace {
	enum class ui_rows { list, radio, navigation, tabs, count };

	s_ui_result show_rows(c_ui_context& ui, ui_rows kind, const char* key, int& index, const std::vector<std::string>& items) {
		if (kind == ui_rows::list)
			return ui.list_box(key, index, items, 5);
		if (kind == ui_rows::radio)
			return ui.radio(key, index, items);
		if (kind == ui_rows::tabs)
			return ui.tabs(key, index, items);
		std::vector<s_ui_nav_item> entries;
		for (const auto& item : items)
			entries.push_back({ item });
		return ui.nav_list(key, index, entries.data(), entries.size());
	}

	const s_ui_record* record_of(const s_bench& bench, uint64_t id, size_t index = 0) {
		for (const auto& record : bench.m_state.m_last)
			if (record.m_id == id && !index--)
				return &record;
		return nullptr;
	}
}

// what moves the picture acts at once, and a click that waits still chooses the row that it was aimed at
FGUI_TEST(ui_click_keeps_row) {
	enum { wheel, tab, back_tab, page, arrow, row_comes, row_comes_later, count };
	for (int kind = 0; kind < static_cast<int>(ui_rows::count); ++kind)
		for (int what = 0; what < count; ++what)
			for (const bool typed : { false, true }) {
				s_bench bench;
				auto& fixture = bench.m_fixture;
				auto& ui = bench.m_ui;
				const std::vector<std::string> names{ "a", "b", "c", "d", "e", "f", "g", "h" };
				int index = 0;
				bool above = false;
				float number = 20.f;
				std::vector<int> chosen;
				s_saver saver{ 20. };
				bench.m_draw = [&] {
					if (auto area = ui.scroll_area("area", 260.f)) {
						ui.button("top", "Top");
						if (above)
							ui.button("above", "Above");
						for (int i = 0; i < 4; ++i)
							ui.label("x");
						if (show_rows(ui, static_cast<ui_rows>(kind), "rows", index, names).m_changed)
							chosen.push_back(index);
						for (int i = 0; i < 30; ++i)
							ui.label("x");
						for (int i = 0; i < 3; ++i)
							ui.tree_row(i, "Row");
					}
					saver.see(ui.slider("number", "Number", number, hundred), number);
				};
				bench.settle();
				const auto part = kind == static_cast<int>(ui_rows::radio) ? ui_part::radio : ui_part::item;
				// the button at the top is out of view
				fixture.wheel(fixture.middle(ui_part::button), -0.5f);
				bench.frame(2);
				const auto row = [&](size_t i) { return fixture.middle(part, i); };
				const s_pointf places[] = { row(1), row(3) };

				if (typed) {
					fixture.click(fixture.middle(ui_part::field, fixture.count(ui_part::field) - 1));
					bench.frame();
					bench.type("77");
				} else {
					fixture.click(places[0]);
				}
				fixture.click(places[1]);
				if (what == wheel) {
					fixture.wheel(places[1], -0.2f);
				} else if (what == back_tab) {
					fixture.key(VK_TAB, modifier_shift);
				} else if (what < row_comes) {
					fixture.key(VK_TAB);
					if (what > tab)
						fixture.key(what == page ? VK_PRIOR : VK_DOWN);
				} else {
					above = what == row_comes;
				}
				const auto offset = [&](uint64_t id) { return bench.m_state.find(id)->m_values[0]; };
				std::vector<std::pair<uint64_t, float>> before; // of the area, and of the list in it
				for (const auto& record : bench.m_state.m_last)
					if (record.m_role == ui_role::scroll_area)
						before.emplace_back(record.m_id, offset(record.m_id));
				bench.frame();
				FGUI_CHECK(!bench.m_state.m_delayed.empty() && (typed ? chosen.empty() && number == 77.f && saver.m_saves == 1 : chosen == std::vector<int>{ 1 }));
				const bool moved = std::any_of(before.begin(), before.end(), [&](const auto& known) { return offset(known.first) != known.second; });
				FGUI_CHECK(moved == (what < row_comes));
				above = what >= row_comes;
				bench.frame();
				const auto expected = typed ? std::vector<int>{ 3 } : std::vector<int>{ 1, 3 };
				if (chosen != expected)
					std::printf("rows %d, what %d, typed %d: %d\n", kind, what, typed, index);
				FGUI_CHECK(chosen == expected);
				bench.frame(2); // Tab can have opened the box below
				FGUI_CHECK(chosen == expected && number == (typed ? 77.f : 20.f) && bench.m_state.m_delayed.empty() && !bench.m_state.m_press);
			}

	// what waits behind a control that goes on with its keys
	s_bench bench;
	auto& fixture = bench.m_fixture;
	int first = 0, second = 0;
	bench.m_draw = [&] {
		if (auto area = bench.m_ui.scroll_area("area", 300.f)) {
			bench.m_ui.radio("first", first, { "a", "b", "c", "d" });
			bench.m_ui.radio("second", second, { "a", "b", "c", "d" });
			for (int i = 0; i < 30; ++i)
				bench.m_ui.label("x");
		}
	};
	bench.settle();
	const auto place = fixture.middle(ui_part::radio, 6);
	fixture.click(fixture.middle(ui_part::radio, 1));
	fixture.key(VK_DOWN);
	fixture.click(place);
	fixture.wheel(place, -0.3f);
	bench.frame();
	FGUI_CHECK(first == 1 && second == 0);
	bench.frame(3);
	FGUI_CHECK(first == 2 && second == 2 && bench.free());
}

// the rows can be other ones by the time a click acts that waited. it is for the one with the same text, or for none
FGUI_TEST(ui_click_same_row) {
	struct s_change {
		std::vector<std::string> m_items;
		int m_index; // the click is on c, and b is chosen
	};
	const s_change changes[] = { { { "a", "b", "c", "d" }, 2 }, { { "a", "b", "c" }, 2 }, { { "x", "a", "b", "c", "d" }, 3 }, { { "c", "d" }, 0 }, { { "a", "b", "d", "e" }, 1 }, { { "a", "b" }, 1 }, { { "c", "x", "y", "c" }, 1 },
		{ { "c", "x", "c", "c" }, 2 }, { {}, 1 } };
	for (int kind = 0; kind < static_cast<int>(ui_rows::count); ++kind)
		for (const auto& change : changes) {
			s_bench bench;
			auto& fixture = bench.m_fixture;
			std::vector<std::string> items = changes[0].m_items;
			int index = 1, commits = 0;
			float number = 20.f;
			bench.m_draw = [&] {
				commits += show_rows(bench.m_ui, static_cast<ui_rows>(kind), "rows", index, items).m_committed;
				bench.m_ui.slider("number", "Number", number, hundred);
			};
			bench.settle();
			const auto place = fixture.middle(kind == static_cast<int>(ui_rows::radio) ? ui_part::radio : ui_part::item, 2);
			fixture.click(fixture.middle(ui_part::field));
			bench.frame();
			bench.type("77");
			fixture.click(place);
			bench.frame();
			FGUI_CHECK(number == 77.f && index == 1 && !commits);
			items = change.m_items;
			bench.frame(3);
			if (index != change.m_index)
				std::printf("rows %d, %zu items: %d instead of %d\n", kind, items.size(), index, change.m_index);
			FGUI_CHECK(index == change.m_index && commits == (index != 1) && bench.free() && bench.m_state.m_delayed.empty());
		}

	// a list that was away for a frame: nothing knows what the click was for
	s_bench bench;
	auto& fixture = bench.m_fixture;
	int index = 0;
	float number = 20.f;
	bool shown = true;
	bench.m_draw = [&] {
		if (shown)
			bench.m_ui.radio("rows", index, { "a", "b", "c" });
		bench.m_ui.slider("number", "Number", number, hundred);
	};
	bench.settle();
	const auto place = fixture.middle(ui_part::radio, 2);
	fixture.click(fixture.middle(ui_part::field));
	bench.frame();
	bench.type("77");
	fixture.click(place);
	shown = false;
	bench.frame();
	shown = true;
	bench.frame(3);
	FGUI_CHECK(index == 0 && number == 77.f && bench.free() && bench.m_state.m_delayed.empty());
}

namespace {
	// rows, two fields and a button in an area, and a number below that has to be written first
	struct s_order {
		s_bench m_bench;
		int m_index = 0, m_clicks = 0, m_lost = 0;
		std::string m_texts[2]{ "one", "two" };
		float m_number = 20.f;

		s_order() {
			m_bench.m_draw = [this] {
				auto& ui = m_bench.m_ui;
				if (auto area = ui.scroll_area("area", 260.f)) {
					ui.radio("rows", m_index, { "a", "b", "c", "d" });
					ui.text_field("one", {}, m_texts[0]);
					for (int i = 0; i < 12; ++i)
						ui.label("x");
					ui.text_field("two", {}, m_texts[1]);
					m_clicks += ui.button("button", "Button").m_activated;
				}
				ui.slider("number", "Number", m_number, hundred);
			};
			m_bench.settle();
		}
		void frame(int count) {
			for (int i = 0; i < count; ++i) {
				m_bench.frame();
				m_lost += m_bench.m_ui.output().m_lost_id != 0;
			}
		}
		// where it is now. nothing: out of view
		s_pointf row(int i) const {
			const auto* const record = record_of(m_bench, id_of({ "w", "area", "rows" }));
			const float part = static_cast<float>(record->m_bounds.height()) / 4.f, y = record->m_bounds.m_top + (static_cast<float>(i) + 0.5f) * part;
			return record->m_hit.m_top + 2.f < y && record->m_hit.m_bottom - 2.f > y ? s_pointf(record->m_bounds.m_left + 20.f, y) : s_pointf{};
		}
		s_pointf middle(const s_ui_record* record) const {
			return record && record->m_hit.height() > 4. ? c_ui_fixture::middle(record->m_hit) : s_pointf{};
		}
		void type() {
			m_bench.m_fixture.click(middle(record_of(m_bench, id_of({ "w", "number" }), 1)));
			frame(1);
			FGUI_CHECK(m_bench.editing());
			m_bench.type("77");
		}
		std::string text() const {
			return std::to_string(m_index) + " '" + m_texts[0] + "' '" + m_texts[1] + "' " + std::to_string(m_clicks) + " " + std::to_string(m_number) + " lost " + std::to_string(m_lost);
		}
	};
}

// Tab moves the focus at once also behind a click that waits, and what is typed next goes where it would go with an input in each frame
FGUI_TEST(ui_tab_in_order) {
	for (const bool enter : { false, true }) {
		s_order order;
		auto& bench = order.m_bench;
		order.type();
		bench.m_fixture.click(order.middle(record_of(bench, id_of({ "w", "area", "one" }))));
		bench.m_fixture.key(VK_TAB);
		bench.type("x");
		if (enter)
			bench.m_fixture.key(VK_RETURN);
		order.frame(1);
		FGUI_CHECK(order.m_number == 77.f && order.m_texts[0] == "one" && order.m_texts[1] == "two");
		order.frame(4);
		FGUI_CHECK(order.m_texts[0] == "one" && order.m_texts[1] == (enter ? "x" : "two") && bench.editing() != enter && bench.m_state.m_focus == id_of({ "w", "area", "two" }));
		bench.m_fixture.key(VK_RETURN);
		order.frame(1);
		FGUI_CHECK(order.m_texts[0] == "one" && order.m_texts[1] == "x" && !order.m_lost);
	}

	uint32_t seed = 20261225;
	const auto below = [&seed](uint32_t count) {
		seed ^= seed << 13;
		seed ^= seed >> 17;
		seed ^= seed << 5;
		return seed % count;
	};
	enum { row_0, row_3 = 3, one, two, button, tab, back_tab, sign, digit, enter, escape, down, page, wheel, wheel_back, focus_loss, count };
	int compared = 0;
	for (int round = 0; round < 600; ++round) {
		std::vector<uint32_t> inputs(1 + below(7));
		for (auto& what : inputs)
			what = below(count);
		s_order together, apart;
		bool seen = true;
		for (auto* order : { &together, &apart }) {
			auto& bench = order->m_bench;
			auto& fixture = bench.m_fixture;
			order->type();
			for (const uint32_t what : inputs) {
				const auto place = what <= row_3 ? order->row(static_cast<int>(what)) : what > button ? s_pointf(1.f, 1.f) : order->middle(record_of(bench, id_of({ "w", "area", what == one ? "one" : what == two ? "two" : "button" })));
				if (place.m_x == 0.f) {
					seen = false;
					break;
				}
				switch (what) {
				case tab: fixture.key(VK_TAB); break;
				case back_tab: fixture.key(VK_TAB, modifier_shift); break;
				case sign: bench.type("x"); break;
				case digit: bench.type("5"); break;
				case enter: fixture.key(VK_RETURN); break;
				case escape: fixture.key(VK_ESCAPE); break;
				case down: fixture.key(VK_DOWN); break;
				case page: fixture.key(VK_NEXT); break;
				case wheel: fixture.wheel({ 200.f, 150.f }, -0.3f); break;
				case wheel_back: fixture.wheel({ 200.f, 150.f }, 0.3f); break;
				case focus_loss: fixture.m_input.clear_for(input_cancel::focus_loss); break;
				default: fixture.click(place); break;
				}
				if (order == &apart)
					order->frame(3);
			}
			order->frame(16);
			fixture.key(VK_RETURN);
			order->frame(2);
			fixture.key(VK_ESCAPE);
			order->frame(3);
			FGUI_CHECK(bench.free() && bench.m_state.m_delayed.empty());
		}
		if (!seen)
			continue;
		++compared;
		if (together.text() != apart.text()) {
			std::printf("round %d:", round);
			for (const uint32_t what : inputs)
				std::printf(" %u", what);
			std::printf("\n  one frame:   %s\n  each its own: %s\n", together.text().c_str(), apart.text().c_str());
			FGUI_CHECK(false);
		}
	}
	FGUI_CHECK(compared > 200);
}

// Escape, a press outside and the loss of the window close a popup at once. a click in it that waits comes before that
FGUI_TEST(ui_click_before_close) {
	enum { nothing, escape, outside, focus_loss, ways };
	for (int way = 0; way < ways; ++way)
		for (const bool twice : { false, true }) {
			s_bench bench;
			auto& fixture = bench.m_fixture;
			auto& ui = bench.m_ui;
			int index = 0;
			float number = 20.f;
			std::vector<int> chosen;
			s_saver saver{ 20. };
			bench.m_draw = [&] {
				if (ui.button("open", "Open").m_activated)
					ui.open_popup("popup");
				if (auto popup = ui.popup("popup")) {
					if (ui.radio("rows", index, { "a", "b", "c", "d" }).m_changed)
						chosen.push_back(index);
					saver.see(ui.slider("number", "Number", number, hundred), number);
				}
			};
			bench.settle();
			fixture.click(fixture.middle(ui_part::button));
			bench.frame(4);
			const s_pointf rows[] = { fixture.middle(ui_part::radio, 1), fixture.middle(ui_part::radio, 2) };
			fixture.click(fixture.middle(ui_part::field));
			bench.frame();
			bench.type("77");
			fixture.click(rows[0]);
			if (twice)
				fixture.click(rows[1]);
			if (way == escape)
				fixture.key(VK_ESCAPE);
			else if (way == outside)
				fixture.click(nowhere);
			else if (way == focus_loss)
				fixture.m_input.clear_for(input_cancel::focus_loss);
			bench.frame();
			FGUI_CHECK(number == 77.f && saver.m_saves == 1 && chosen.empty() && !bench.editing());
			bench.frame(3);
			if (chosen.size() != (twice ? 2u : 1u))
				std::printf("way %d, twice %d: %zu chosen\n", way, twice, chosen.size());
			FGUI_CHECK(chosen == (twice ? std::vector<int>{ 1, 2 } : std::vector<int>{ 1 }) && saver.m_saves == 1 && !saver.m_cancels);
			FGUI_CHECK(bench.m_state.m_popups.m_count == (way ? 0u : 1u) && fixture.count(ui_part::popup) == (way ? 0u : 1u) && bench.free() && bench.m_state.m_delayed.empty() && !ui.output().m_lost_id);
		}
}

namespace {
	// the number below has to be saved first
	struct s_waiting_popup {
		s_bench m_bench;
		c_ui_fixture& m_fixture = m_bench.m_fixture;
		float m_value = 20.f, m_number = 5.f;
		s_saver m_saved{ 20. }, m_typed{ 5. };
		bool m_open = false;

		s_waiting_popup(bool stepper, bool modal = false) {
			m_bench.m_draw = [this, stepper, modal] {
				auto& ui = m_bench.m_ui;
				if (ui.button("open", "Open").m_activated || std::exchange(m_open, false))
					ui.open_popup("popup");
				s_ui_popup_desc desc;
				desc.m_width = 360.f;
				desc.m_modal = modal;
				if (auto popup = ui.popup("popup", desc)) {
					ui.button("first", "First");
					m_saved.see(stepper ? ui.stepper("value", {}, m_value, hundred) : ui.slider("value", {}, m_value, hundred), m_value);
					m_typed.see(ui.slider("number", {}, m_number, hundred), m_number);
				}
			};
			m_bench.settle();
			m_fixture.click(m_fixture.middle(ui_part::button));
			m_bench.frame(4);
			m_fixture.click(m_fixture.middle(ui_part::field, 1));
			m_bench.frame();
			m_bench.type("7");
			m_bench.frame();
			m_bench.type("7");
		}

		void frame(int count = 1) {
			for (int i = 0; i < count; ++i) {
				m_bench.frame();
				FGUI_CHECK(m_number == 77.f && m_typed.m_saves == 1 && !m_bench.m_ui.output().m_lost_id);
			}
		}
	};
}

// the last movement before the other button closes the popup, not the position of that button or a later movement
FGUI_TEST(ui_waiting_drag_close) {
	for (const bool apart : { true, false })
		for (const bool reopen : { false, true }) {
			if (apart && reopen)
				continue;
			s_waiting_popup test(false);
			auto& fixture = test.m_fixture;
			const auto down = on_track(fixture, 0.7f), last = on_track(fixture, 0.4f);
			if (apart)
				test.m_bench.frame();
			fixture.down(down);
			if (apart)
				test.frame(2);
			fixture.move(last);
			if (apart)
				test.frame();
			fixture.down(nowhere, 1);
			test.m_open = reopen;
			if (apart)
				test.frame();
			fixture.move({ 0.f, 0.f });
			test.frame();
			if (!apart)
				FGUI_CHECK(test.m_value == 20.f && !test.m_saved.m_saves);
			fixture.up(nowhere, 1);
			if (apart)
				test.frame();
			fixture.up(nowhere);
			test.frame(4);
			FGUI_CHECK(test.m_value == (reopen ? 20.f : 40.f) && test.m_saved.m_saves == !reopen && !test.m_saved.m_cancels);
			FGUI_CHECK(test.m_bench.m_state.m_popups.m_count == (reopen ? 1u : 0u) && test.m_bench.free() && test.m_bench.m_state.m_delayed.empty());
		}

	// losing focus after the popup closed cannot undo the commit
	s_waiting_popup test(false);
	test.m_fixture.down(on_track(test.m_fixture, 0.7f));
	test.m_fixture.move(nowhere);
	test.m_fixture.down(nowhere, 1);
	test.m_fixture.m_input.clear_for(input_cancel::focus_loss);
	test.frame(4);
	FGUI_CHECK(test.m_value == 100.f && test.m_saved.m_saves == 1 && !test.m_saved.m_cancels && test.m_bench.free());

	// the last movement was in an earlier frame. only a loss before closure can cancel it
	for (const bool loss_first : { false, true })
		for (const bool reopen : { false, true }) {
			s_waiting_popup split(false);
			auto& fixture = split.m_fixture;
			fixture.down(on_track(fixture, 0.7f));
			split.frame(3);
			fixture.move(on_track(fixture, 0.4f));
			split.frame();
			FGUI_CHECK(split.m_value == 40.f && !split.m_saved.m_saves && split.m_bench.m_state.m_drag.m_id);
			if (loss_first)
				fixture.m_input.clear_for(input_cancel::focus_loss);
			fixture.down(nowhere, 1);
			if (!loss_first)
				fixture.m_input.clear_for(input_cancel::focus_loss);
			split.m_open = reopen;
			split.frame(4);
			FGUI_CHECK(split.m_value == (loss_first ? 20.f : 40.f) && split.m_saved.m_saves == !loss_first && split.m_saved.m_cancels == (loss_first ? 1 : 0));
			FGUI_CHECK(split.m_bench.m_state.m_popups.m_count == (reopen ? 1u : 0u) && split.m_bench.free() && split.m_bench.m_state.m_delayed.empty());
		}

	// an unreleased sign has no value to commit
	s_waiting_popup sign(true);
	const auto box = sign.m_fixture.part(ui_part::field).m_bounds;
	sign.m_fixture.down({ box.m_right - 5.f, sign.m_fixture.middle(box).m_y });
	sign.frame(3);
	sign.m_fixture.down(nowhere, 1);
	sign.m_fixture.m_input.clear_for(input_cancel::focus_loss);
	sign.frame(4);
	FGUI_CHECK(sign.m_value == 20.f && !sign.m_saved.m_saves && !sign.m_saved.m_cancels && sign.m_bench.free());

	// the repeat comes before the popup closes, while the drag still owns the value
	for (const bool escape : { false, true }) {
		s_waiting_popup held(false);
		auto& fixture = held.m_fixture;
		fixture.click(on_track(fixture, 0.2f));
		held.frame(2);
		fixture.key_down(VK_RIGHT);
		held.frame();
		FGUI_CHECK(held.m_value == 21.f);
		fixture.down(on_track(fixture, 0.7f));
		fixture.move(on_track(fixture, 0.4f));
		if (escape)
			fixture.key(VK_ESCAPE);
		fixture.key_down(VK_RIGHT, 0, true);
		if (!escape)
			fixture.down(nowhere, 1);
		held.frame(3);
		fixture.key_up(VK_RIGHT);
		fixture.up(nowhere);
		held.frame(3);
		FGUI_CHECK(held.m_value == (escape ? 20.f : 40.f) && held.m_saved.m_saves == !escape && held.m_saved.m_cancels == (escape ? 1 : 0));
		FGUI_CHECK(held.m_bench.free() && held.m_bench.m_state.m_popups.live() == (escape ? 1u : 0u));
	}
}

FGUI_TEST(ui_waiting_caret) {
	for (const bool twice : { false, true })
		for (const bool apart : { true, false }) {
			s_bench bench;
			auto& fixture = bench.m_fixture;
			std::string text = "one two three", other = "other";
			float number = 5.f, width = 0.f;
			bool swap = false;
			bench.m_draw = [&] {
				width = bench.m_ui.measure("one t").m_x;
				if (swap)
					bench.m_ui.text_field("other", {}, other);
				bench.m_ui.text_field("text", {}, text);
				bench.m_ui.slider("number", {}, number, hundred);
			};
			bench.settle();
			const auto field = fixture.part(ui_part::field).m_bounds;
			const s_pointf at(field.m_left + bench.m_ui.metrics().m_control_padding + width, fixture.middle(field).m_y);
			fixture.click(fixture.middle(ui_part::field, 1));
			bench.frame();
			bench.type("77");
			fixture.click(at);
			if (twice)
				fixture.click(at);
			if (apart)
				bench.frame(2);
			swap = true;
			bench.m_bounds.m_left -= 30.f;
			bench.frame();
			FGUI_CHECK(number == 77.f && bench.m_state.m_delayed.empty() == apart);
			bench.frame();
			bench.type("X");
			bench.press(VK_RETURN);
			FGUI_CHECK(text == (twice ? "one X three" : "one tXwo three") && other == "other" && bench.free());
		}
}

FGUI_TEST(ui_waiting_popup_end) {
	for (const bool stepper : { false, true })
		for (const bool loss : { false, true })
			for (const bool held : { false, true })
				for (const bool modal : { false, true }) {
					s_waiting_popup test(stepper, modal);
					auto& fixture = test.m_fixture;
					const auto box = fixture.part(ui_part::field).m_bounds;
					const auto at = stepper ? s_pointf(box.m_right - 5.f, fixture.middle(box).m_y) : on_track(fixture, 0.7f);
					fixture.down(at);
					if (!held)
						fixture.up(at);
					if (loss)
						fixture.m_input.clear_for(input_cancel::focus_loss);
					else
						fixture.key(VK_ESCAPE);
					test.frame();
					FGUI_CHECK(test.m_value == 20.f && !test.m_bench.m_state.m_delayed.empty());
					if (held)
						fixture.up(at);
					test.frame(4);
					FGUI_CHECK(test.m_value == (held ? 20.f : stepper ? 21.f : 70.f) && test.m_saved.m_saves == !held && test.m_saved.m_cancels == (held && !stepper));
					FGUI_CHECK(test.m_bench.m_state.m_popups.m_count == ((loss ? modal : held) ? 1u : 0u) && test.m_bench.free() && test.m_bench.m_state.m_delayed.empty());
				}
}

// a box really does take the keyboard. an arrow that is still down also gets Escape before the popup
FGUI_TEST(ui_waiting_popup_keys) {
	for (const bool stepper : { false, true })
		for (const bool box : { false, true }) {
			s_waiting_popup test(stepper);
			auto& fixture = test.m_fixture;
			const auto place = fixture.part(ui_part::field).m_bounds;
			if (box) {
				fixture.click(fixture.middle(place));
				test.m_bench.type("33");
				fixture.m_input.clear_for(input_cancel::focus_loss);
				test.frame(3);
				FGUI_CHECK(test.m_bench.editing() && test.m_bench.m_state.m_popups.live() == 1);
			} else {
				fixture.click(stepper ? s_pointf(place.m_left + 5.f, fixture.middle(place).m_y) : on_track(fixture, 0.7f));
				fixture.key_down(VK_RIGHT);
			}
			fixture.key(VK_ESCAPE);
			test.frame(4);
			FGUI_CHECK(test.m_bench.free() && test.m_bench.m_state.m_popups.live() == 1 && test.m_saved.m_cancels == 1);
			FGUI_CHECK(test.m_value == (box ? 20.f : stepper ? 19.f : 70.f) && test.m_saved.m_saves == !box);
			if (!box) {
				fixture.key_down(VK_RIGHT, 0, true);
				fixture.key_up(VK_RIGHT);
			}
			fixture.key(VK_ESCAPE);
			test.frame(3);
			FGUI_CHECK(!test.m_bench.m_state.m_popups.m_count && test.m_saved.m_saves == !box && test.m_bench.free());
		}
}

// a control that moves in the frame of a press still gets it where it was aimed, also when it acts a frame later. a box that was missed was
// a press beside the end of the track
FGUI_TEST(ui_press_moved) {
	enum { row_goes, wheel, sideways, ways };
	enum { box, low_box, high_box, plus, track, targets };
	for (const bool waits : { false, true })
		for (int way = 0; way < ways; ++way)
			for (int what = 0; what < targets; ++what) {
				s_bench bench;
				auto& fixture = bench.m_fixture;
				auto& ui = bench.m_ui;
				float value = 20.f, low = 20.f, high = 80.f, number = 20.f;
				int steps = 5;
				bool above = true;
				bench.m_draw = [&] {
					if (auto area = ui.scroll_area("area", 300.f)) {
						if (above)
							ui.button("above", "Above");
						ui.slider("slider", "Slider", value, hundred);
						ui.range_slider("range", "Range", low, high, hundred);
						ui.stepper("steps", "Steps", steps, { -50, 50 });
						for (int i = 0; i < 30; ++i)
							ui.label("x");
					}
					ui.slider("number", "Number", number, hundred);
				};
				bench.settle();
				const auto& face = fixture.part(ui_part::field, 3).m_bounds;
				const auto place = what < plus ? fixture.middle(ui_part::field, what) : what == track ? on_track(fixture, 0.9f) : s_pointf(face.m_right - 5.f, c_ui_fixture::middle(face).m_y);
				if (waits) {
					fixture.click(fixture.middle(ui_part::field, 4));
					bench.frame();
					bench.type("77");
				}
				fixture.click(place);
				if (way == wheel)
					fixture.wheel(place, -0.4f);
				else if (way == sideways)
					bench.m_bounds = s_rectf::from_edges(137.f, 20.f, 557.f, 590.f);
				else
					above = false;
				bench.frame();
				if (waits) {
					FGUI_CHECK(number == 77.f && value == 20.f && steps == 5 && !bench.m_state.m_delayed.empty());
					bench.frame();
				}
				if (value != (what == track ? 90.f : 20.f) || steps != (what == plus ? 6 : 5) || bench.editing() != (what < plus))
					std::printf("waits %d, way %d, what %d: value %g, steps %d, editing %d\n", waits, way, what, value, steps, bench.editing());
				FGUI_CHECK(value == (what == track ? 90.f : 20.f) && low == 20.f && high == 80.f && steps == (what == plus ? 6 : 5) && bench.editing() == (what < plus));
				if (what < plus) {
					bench.type("50");
					bench.press(VK_RETURN);
				}
				FGUI_CHECK(value == (what == box ? 50.f : what == track ? 90.f : 20.f) && low == (what == low_box ? 50.f : 20.f) && high == (what == high_box ? 50.f : 80.f) && bench.free());
			}

	// one that waits for two frames, and a drag that goes on after it
	s_bench bench;
	auto& fixture = bench.m_fixture;
	int steps = 5;
	float value = 20.f, number = 20.f;
	bench.m_draw = [&] {
		bench.m_ui.stepper("steps", "Steps", steps, { -50, 50 });
		bench.m_ui.slider("slider", "Slider", value, hundred);
		bench.m_ui.slider("number", "Number", number, hundred);
	};
	bench.settle();
	const auto& face = fixture.part(ui_part::field, 0).m_bounds;
	const s_pointf plus_sign(face.m_right - 5.f, c_ui_fixture::middle(face).m_y);
	for (int i = 0; i < 3; ++i)
		fixture.click(plus_sign);
	for (const float left : { 140.f, 180.f, 180.f }) {
		bench.m_bounds = s_rectf::from_edges(left, 20.f, left + 420.f, 590.f);
		bench.frame();
	}
	FGUI_CHECK(steps == 8 && bench.free());

	fixture.click(fixture.middle(ui_part::field, 2));
	bench.frame();
	bench.type("77");
	const auto place = on_track(fixture, 0.5f);
	fixture.down(place);
	bench.m_bounds = s_rectf::from_edges(140.f, 20.f, 560.f, 590.f);
	bench.frame(2);
	FGUI_CHECK(value == 50.f && number == 77.f);
	bench.frame(2);
	FGUI_CHECK(value == 50.f);
	fixture.up({ place.m_x + on_track(fixture, 0.8f).m_x - on_track(fixture, 0.5f).m_x, place.m_y });
	bench.frame();
	FGUI_CHECK(value == 80.f && bench.free());
}

// input that waits while the window comes to another monitor. what was typed is kept, and a press does what it was aimed at or nothing
FGUI_TEST(ui_wait_rescaled) {
	enum { list, track, box, minus, plus, blade, button, count };
	for (const float scale : { 0.75f, 1.1f, 1.25f, 1.5f, 1.75f, 2.f })
		for (int what = 0; what < count; ++what) {
			s_bench bench;
			auto& fixture = bench.m_fixture;
			auto& ui = bench.m_ui;
			int index = 1, steps = 5, clicks = 0;
			float value = 20.f, low = 20.f, high = 80.f, number = 20.f;
			s_saver saver{ 20. };
			s_ui_trace others;
			bench.m_draw = [&] {
				others.add(ui.list_box("list", index, { "a", "b", "c", "d" }, 4));
				others.add(ui.slider("slider", "Slider", value, hundred));
				others.add(ui.stepper("steps", "Steps", steps, { -50, 50 }));
				others.add(ui.range_slider("range", "Range", low, high, hundred));
				clicks += ui.button("button", "Button").m_activated;
				saver.see(ui.slider("number", "Number", number, hundred), number);
			};
			bench.settle();
			const auto stepper = [&](float share) {
				const auto& face = fixture.part(ui_part::field, 1).m_bounds;
				return s_pointf(share < 0.5f ? face.m_left + 5.f : face.m_right - 5.f, c_ui_fixture::middle(face).m_y);
			};
			const s_pointf places[count] = { fixture.middle(ui_part::item, 3), on_track(fixture, 0.9f), fixture.middle(ui_part::field, 0), stepper(0.f), stepper(1.f), on_track(fixture, 0.8f, 1), fixture.middle(ui_part::button) };
			const size_t boxes = fixture.count(ui_part::field);
			fixture.click(fixture.middle(ui_part::field, boxes - 1));
			bench.frame();
			bench.type("77");
			const auto place = places[what];
			fixture.down(place);
			if (what != blade)
				fixture.up(place);
			bench.frame();
			FGUI_CHECK(number == 77.f && saver.m_saves == 1 && !bench.m_state.m_delayed.empty());

			fixture.set_scale(scale);
			bench.frame();
			FGUI_CHECK(bench.m_state.m_delayed.empty() && !ui.output().m_lost_id);
			if (what == blade) { // ten units on, that is the upper one
				fixture.move({ place.m_x / scale + 20.f, place.m_y / scale });
				bench.frame();
				FGUI_CHECK(low == 20.f && high > 85.f);
				fixture.up({ place.m_x / scale + 20.f, place.m_y / scale });
				bench.frame();
				high = 80.f;
			}
			const bool as_aimed = steps == (what == minus ? 4 : what == plus ? 6 : 5) && clicks == (what == button ? 1 : 0) && bench.editing() == (what == box);
			if (!as_aimed || index != (what == list ? 3 : 1) || value != 20.f)
				std::printf("scale %g, what %d: index %d, value %g, steps %d, clicks %d, editing %d\n", scale, what, index, value, steps, clicks, bench.editing());
			FGUI_CHECK(as_aimed && index == (what == list ? 3 : 1) && value == 20.f && low == 20.f && high == 80.f && others.m_committed == (what == track || what == box || what == button ? 0 : 1));
			fixture.key(VK_ESCAPE);
			bench.frame(2);
			FGUI_CHECK(number == 77.f && saver.m_saves == 1 && !saver.m_cancels && bench.free());
		}

	// a box that is all of its control. its owner has put the press there already
	for (const float scale : { 1.25f, 1.5f, 1.75f }) {
		s_bench bench;
		auto& fixture = bench.m_fixture;
		s_color color = s_color::from_rgba8(200, 100, 50);
		bench.m_draw = [&] { bench.m_ui.color_field("c", "Color", color); };
		bench.settle();
		fixture.click(fixture.middle(ui_part::field));
		bench.frame(4);
		const auto green = fixture.middle(ui_part::field, 2);
		fixture.click(fixture.middle(ui_part::field, 1));
		bench.frame();
		bench.type("136");
		fixture.click(green);
		fixture.set_scale(scale);
		bench.frame(2);
		FGUI_CHECK(bench.editing());
		bench.type("7");
		fixture.key(VK_RETURN);
		bench.frame(2);
		FGUI_CHECK(std::lround(color.m_g * 255.f) == 7 && std::lround(color.m_r * 255.f) == 136);
	}
}

// a menu for m_context is about the row that index names
FGUI_TEST(ui_list_menu) {
	s_bench bench;
	auto& fixture = bench.m_fixture;
	auto& ui = bench.m_ui;
	int index = 0, menus = 0, about = -1;
	s_ui_trace trace;
	bench.m_draw = [&] {
		const auto result = ui.list_box("l", index, { "a", "b", "c" }, 5);
		trace.add(result);
		if (result.m_context) {
			++menus;
			about = index;
		}
	};
	bench.settle();
	const auto at = [&](size_t row) { return fixture.middle(ui_part::item, row); };
	const auto right_click = [&](s_pointf place) {
		fixture.down(place, 1);
		fixture.up(place, 1);
	};
	right_click(at(2));
	bench.frame();
	FGUI_CHECK(index == 2 && menus == 1 && about == 2 && trace.is(1, 1, 0, 0));
	right_click(at(2));
	bench.frame();
	FGUI_CHECK(index == 2 && menus == 2 && trace.is(1, 1, 0, 0));
	const auto view = fixture.part(ui_part::list).m_bounds;
	right_click({ view.m_left + 20.f, view.m_bottom - 10.f });
	bench.frame();
	FGUI_CHECK(index == 2 && menus == 3 && trace.is(1, 1, 0, 0));
	// let go elsewhere, and the middle button
	fixture.down(at(0), 1);
	fixture.up(nowhere, 1);
	fixture.down(at(0), 2);
	fixture.up(at(0), 2);
	bench.frame();
	FGUI_CHECK(index == 2 && menus == 3);

	// each is about the row of its moment
	fixture.click(at(1));
	right_click(at(0));
	fixture.click(at(2));
	bench.frame();
	FGUI_CHECK(index == 1 && menus == 3);
	bench.frame();
	FGUI_CHECK(index == 0 && menus == 4 && about == 0);
	bench.frame();
	FGUI_CHECK(index == 2 && menus == 4);
	fixture.key(VK_UP);
	fixture.key(VK_APPS);
	fixture.key(VK_UP);
	bench.frame();
	FGUI_CHECK(index == 1 && menus == 5 && about == 1);
	bench.frame(2);
	FGUI_CHECK(index == 0 && menus == 5 && bench.free());

	// the list of a combo has no menu
	bench.m_draw = [&] { trace.add(ui.combo("c", {}, index, { "a", "b", "c" })); };
	bench.settle();
	trace = {};
	fixture.click(fixture.middle(ui_part::field));
	bench.frame(2);
	right_click(at(2));
	bench.frame(2);
	FGUI_CHECK(index == 0 && !trace.m_committed && bench.m_state.m_popups.m_count == 1);
}

FGUI_TEST(ui_tree_leaf) {
	s_bench bench;
	auto& fixture = bench.m_fixture;
	bool open = false;
	ui_check check = ui_check::off;
	s_ui_trace bare, boxed;
	bench.m_draw = [&] {
		bare.add(bench.m_ui.tree_row("bare", "Bare"));
		s_ui_tree_desc desc;
		desc.m_check = &check;
		boxed.add(bench.m_ui.tree_row("boxed", "Boxed", desc));
	};
	bench.settle();
	fixture.click(fixture.middle(ui_part::item, 0));
	bench.frame();
	FGUI_CHECK(bare.is(0, 0, 0, 1));
	bench.press(VK_SPACE);
	bench.press(VK_RETURN);
	bench.press(VK_RIGHT);
	FGUI_CHECK(bare.is(0, 0, 0, 3) && !open);
	fixture.click(fixture.middle(ui_part::item, 1));
	bench.frame();
	FGUI_CHECK(bare.is(0, 0, 0, 3) && boxed.is(1, 1, 0, 0) && check == ui_check::on);
}

// random input ----------------------------------------------------------------------------------------------------

namespace {
	const char* yes_no(bool value) { return value ? "yes" : "no"; }

	struct s_rng {
		uint32_t m_seed = 1;
		uint32_t next() {
			m_seed ^= m_seed << 13;
			m_seed ^= m_seed >> 17;
			return m_seed ^= m_seed << 5;
		}
		uint32_t below(uint32_t count) { return next() % count; }
		bool chance(uint32_t percent) { return below(100) < percent; }
		float unit() { return static_cast<float>(below(10001)) / 10000.f; }
	};

	bool valid_utf8(std::string_view text) {
		for (size_t at = 0; at < text.size();) {
			const auto lead = static_cast<uint8_t>(text[at]);
			const size_t extra = lead < 0x80 ? 0 : lead >= 0xc2 && lead <= 0xdf ? 1 : lead >= 0xe0 && lead <= 0xef ? 2 : lead >= 0xf0 && lead <= 0xf4 ? 3 : 9;
			if (extra == 9 || at + extra >= text.size() + (extra ? 0 : 1))
				return false;
			for (size_t i = 1; i <= extra; ++i)
				if ((static_cast<uint8_t>(text[at + i]) & 0xc0) != 0x80)
					return false;
			at += extra + 1;
		}
		return true;
	}

	std::string number(double value) {
		char text[48];
		snprintf(text, sizeof(text), "%.9g", value);
		return text;
	}

	struct s_watch {
		const char* m_name = "";
		std::function<std::string()> m_get;
		uint64_t m_id = 0;
		std::string m_saved;
	};

	enum : size_t { w_name, w_live, w_float, w_int, w_range, w_step, w_combo, w_list, w_radio, w_tabs, w_check, w_toggle, w_pname, w_pfloat, w_pcombo, w_tname, w_tfloat, w_count };

	// one window over another, with everything that has a value
	struct s_world {
		s_clip m_clip;
		c_ui_fixture m_fixture;
		c_ui_context& m_ui = m_fixture.m_ui;
		s_ui_state& m_state = s_ui_access::state(m_ui);
		s_rng m_rng;
		s_rectf m_bounds{}, m_tool{};

		std::string m_name = "alpha", m_live = "beta", m_pname = "gamma", m_tname = "delta";
		float m_float = 50.f, m_low = 20.f, m_high = 80.f, m_pfloat = 1.f, m_tfloat = 7.f;
		int m_int = 5, m_step = 3, m_combo = 1, m_list = 2, m_radio = 0, m_tab = 0, m_pcombo = 0;
		bool m_check = false, m_toggle = false, m_ask = false, m_modal = false;
		std::vector<std::string> m_items;
		bool m_hide[4]{}, m_disable = false, m_has_tool = true;
		s_watch m_watch[w_count];

		// what the fuzzer believes is down
		bool m_buttons[3]{}, m_keys[256]{};
		s_pointf m_pointer{ 400.f, 300.f };
		int m_down_used[3]{ -1, -1, -1 }, m_key_used[256];

		uint32_t m_seed = 0;
		int m_round = 0, m_step_number = 0;
		bool m_trace = false;
		bool m_hold = true; // keys may stay down over frames
		std::vector<std::string> m_log;
		std::map<std::string, int>& m_counts;

		s_world(uint32_t seed, std::map<std::string, int>& counts) : m_fixture(1.f, m_clip.config()), m_seed(seed), m_counts(counts) {
			m_rng.m_seed = seed * 2654435761u + 12345u;
			m_fixture.m_log = false;
			m_fixture.m_backend->m_keep = false;
			std::fill(std::begin(m_key_used), std::end(m_key_used), -1);
			m_clip.m_text = "12,5";
			m_watch[w_name] = { "text_field", [this] { return m_name; }, id_of({ "w", "name" }) };
			m_watch[w_live] = { "live text_field", [this] { return m_live; }, id_of({ "w", "live" }) };
			m_watch[w_float] = { "float slider", [this] { return number(m_float); }, id_of({ "w", "float" }) };
			m_watch[w_int] = { "int slider", [this] { return number(m_int); }, id_of({ "w", "int" }) };
			m_watch[w_range] = { "range slider", [this] { return number(m_low) + "/" + number(m_high); }, id_of({ "w", "range" }) };
			m_watch[w_step] = { "stepper", [this] { return number(m_step); }, id_of({ "w", "step" }) };
			m_watch[w_combo] = { "combo", [this] { return number(m_combo); }, id_of({ "w", "combo" }) };
			m_watch[w_list] = { "list_box", [this] { return number(m_list); }, id_of({ "w", "list" }) };
			m_watch[w_radio] = { "radio", [this] { return number(m_radio); }, id_of({ "w", "radio" }) };
			m_watch[w_tabs] = { "tabs", [this] { return number(m_tab); }, id_of({ "w", "tabs" }) };
			m_watch[w_check] = { "checkbox", [this] { return number(m_check); }, id_of({ "w", "check" }) };
			m_watch[w_toggle] = { "toggle", [this] { return number(m_toggle); }, id_of({ "w", "toggle" }) };
			m_watch[w_pname] = { "text_field in a popup", [this] { return m_pname; }, id_of({ "w", "pop", "pname" }) };
			m_watch[w_pfloat] = { "slider in a popup", [this] { return number(m_pfloat); }, id_of({ "w", "pop", "pfloat" }) };
			m_watch[w_pcombo] = { "combo in a popup", [this] { return number(m_pcombo); }, id_of({ "w", "pop", "pcombo" }) };
			m_watch[w_tname] = { "text_field in a tool window", [this] { return m_tname; }, id_of({ "tool", "tname" }) };
			m_watch[w_tfloat] = { "slider in a tool window", [this] { return number(m_tfloat); }, id_of({ "tool", "tfloat" }) };
			for (auto& watch : m_watch)
				watch.m_saved = watch.m_get();
			tidy();
		}

		void tidy() {
			m_bounds = s_rectf::from_edges(100.f, 10.f, 540.f, 595.f);
			m_items = { "apple", "banana", "cherry", "date", "elder" };
			std::fill(std::begin(m_hide), std::end(m_hide), false);
			m_disable = m_modal = false;
			m_has_tool = true;
			m_tool = s_rectf::from_edges(420.f, 40.f, 780.f, 260.f); // over a part of the other one
		}

		void note(std::string entry) {
			if (m_trace)
				std::printf("    %s\n", entry.c_str());
			m_log.push_back(std::move(entry));
		}

		void report(const char* kind, const std::string& detail) {
			const int seen = m_counts[kind]++;
			if (seen >= 3)
				return;
			std::printf("VIOLATION [%s] %s (seed %u, keys %s, round %d, step %d)\n", kind, detail.c_str(), m_seed, m_hold ? "held" : "tapped", m_round, m_step_number);
			const size_t first = m_log.size() > 90 ? m_log.size() - 90 : 0;
			std::string tail;
			for (size_t i = first; i < m_log.size(); ++i)
				tail += m_log[i] + " ";
			std::printf("    last events: %s\n", tail.c_str());
		}

		template <typename fn>
		s_ui_result watch(size_t which, fn&& call) {
			auto& watched = m_watch[which];
			const std::string before = watched.m_get();
			const s_ui_result result = call();
			const std::string after = watched.m_get();
			if ((before != after) != result.m_changed)
				report((std::string("m_changed disagrees with the value: ") + watched.m_name).c_str(), before + " -> " + after + ", m_changed " + yes_no(result.m_changed));
			if (before != after || result.m_changed || result.m_committed || result.m_cancelled)
				note(std::string("{") + watched.m_name + " " + before + ">" + after + (result.m_changed ? " changed" : "") + (result.m_committed ? " COMMITTED" : "") + (result.m_cancelled ? " CANCELLED" : "") + "}");
			if (result.m_committed)
				watched.m_saved = after;
			if (result.m_cancelled && after != watched.m_saved)
				report("a cancel gives back another value than the last one committed", std::string(watched.m_name) + ": saved " + watched.m_saved + ", now " + after);
			if (result.m_cancelled && result.m_committed)
				report("two ends in one call", watched.m_name);
			return result;
		}

		void draw() {
			auto& ui = m_ui;
			s_ui_window_desc desc;
			desc.m_placement = &m_bounds;
			auto opened = ui.window("w", "Window", desc);
			if (!opened)
				return;
			{
				auto locked = ui.disabled(m_disable);
				if (!m_hide[0])
					watch(w_name, [&] { return ui.text_field("name", "Name", m_name); });
				s_ui_text_field_desc live;
				live.m_live = true;
				watch(w_live, [&] { return ui.text_field("live", "Live", m_live, live); });
				if (!m_hide[1])
					watch(w_float, [&] { return ui.slider("float", "Float", m_float, { 0.f, 100.f, 0.5f, " %" }); });
				watch(w_int, [&] { return ui.slider("int", "Int", m_int, { -5, 20 }); });
				if (!m_hide[2])
					watch(w_range, [&] { return ui.range_slider("range", "Range", m_low, m_high, { 0.f, 100.f, 1.f }); });
				watch(w_step, [&] { return ui.stepper("step", "Step", m_step, { 0, 10 }); });
				if (!m_hide[3])
					watch(w_combo, [&] { return ui.combo("combo", "Combo", m_combo, m_items); });
				watch(w_list, [&] { return ui.list_box("list", m_list, m_items, 3); });
				watch(w_radio, [&] { return ui.radio("radio", m_radio, { "one", "two", "three" }); });
				watch(w_tabs, [&] { return ui.tabs("tabs", m_tab, { "A", "B", "C" }); });
				watch(w_check, [&] { return ui.checkbox("check", "Check", m_check); });
				watch(w_toggle, [&] { return ui.toggle("toggle", "Toggle", m_toggle); });
			}
			const auto open = ui.button("open", "Open");
			if (open.m_activated)
				ui.open_popup("pop");
			if (open.m_context)
				ui.open_popup("menu");
			s_ui_popup_desc dialog;
			dialog.m_modal = m_modal;
			if (auto pop = ui.popup("pop", dialog)) {
				watch(w_pname, [&] { return ui.text_field("pname", "Name", m_pname); });
				watch(w_pfloat, [&] { return ui.slider("pfloat", "Value", m_pfloat, { 0.f, 10.f, 0.25f }); });
				watch(w_pcombo, [&] { return ui.combo("pcombo", "Combo", m_pcombo, m_items); });
				if (ui.button("ok", "OK").m_activated)
					ui.close_popup();
			}
			s_ui_popup_desc context;
			context.m_at_pointer = true;
			if (auto menu = ui.popup("menu", context)) {
				ui.menu_item("one", "One");
				if (ui.menu_item("ask", "Ask").m_activated)
					m_ask = true;
			}
			if (std::exchange(m_ask, false))
				ui.open_popup("pop");
			opened.close();

			if (!m_has_tool)
				return;
			desc.m_placement = &m_tool;
			if (auto tool = ui.window("tool", "Tool", desc)) {
				watch(w_tname, [&] { return ui.text_field("tname", "Name", m_tname); });
				watch(w_tfloat, [&] { return ui.slider("tfloat", "Value", m_tfloat, { 0.f, 10.f, 0.5f }); });
			}
		}

		void check_values() {
			if (!(m_float >= 0.f && m_float <= 100.f) || m_float * 2.f != std::round(m_float * 2.f))
				report("value off its range or grid", "float slider " + number(m_float));
			if (m_int < -5 || m_int > 20)
				report("value off its range or grid", "int slider " + number(m_int));
			if (!(m_low <= m_high) || m_low < 0.f || m_high > 100.f || m_low != std::round(m_low) || m_high != std::round(m_high))
				report("value off its range or grid", "range slider " + number(m_low) + "/" + number(m_high));
			if (m_step < 0 || m_step > 10)
				report("value off its range or grid", "stepper " + number(m_step));
			if (!(m_pfloat >= 0.f && m_pfloat <= 10.f) || m_pfloat * 4.f != std::round(m_pfloat * 4.f))
				report("value off its range or grid", "popup slider " + number(m_pfloat));
			if (m_radio < 0 || m_radio > 2 || m_tab < 0 || m_tab > 2)
				report("index outside of the entries", "radio " + number(m_radio) + " tabs " + number(m_tab));
			if (!(m_tfloat >= 0.f && m_tfloat <= 10.f) || m_tfloat * 2.f != std::round(m_tfloat * 2.f))
				report("value off its range or grid", "tool slider " + number(m_tfloat));
			for (const std::string* each : { &m_name, &m_live, &m_pname, &m_tname })
				if (each->size() > 256 || !valid_utf8(*each))
					report("text too long or broken", *each);
		}

		// what the application gets to know: a release belongs to whoever had the press
		void check_events() {
			const auto& events = m_fixture.m_input.events();
			for (size_t i = 0; i < events.m_count; ++i) {
				const auto& event = events.m_data[i];
				const int used = m_ui.event_used(i);
				switch (event.m_type) {
				case input_event_type::mouse_down:
					if (event.m_button < 3)
						m_down_used[event.m_button] = used;
					break;
				case input_event_type::mouse_up:
					if (event.m_button < 3) {
						if (m_down_used[event.m_button] >= 0 && m_down_used[event.m_button] != used)
							report(used ? "release used, its press was the host's" : "press used, its release given to the host", "button " + number(event.m_button));
						m_down_used[event.m_button] = -1;
					}
					break;
				case input_event_type::key_down:
					if (!event.m_repeat)
						m_key_used[event.m_key] = used;
					break;
				case input_event_type::key_up:
					if (m_key_used[event.m_key] >= 0 && m_key_used[event.m_key] != used)
						report(used ? "key up used, its down was the host's" : "key down used, its up given to the host", "key " + number(event.m_key));
					m_key_used[event.m_key] = -1;
					break;
				case input_event_type::cancel:
					forget_owners();
					break;
				default:
					break;
				}
			}
		}

		void forget_owners() {
			std::fill(std::begin(m_down_used), std::end(m_down_used), -1);
			std::fill(std::begin(m_key_used), std::end(m_key_used), -1);
		}

		bool idle() const {
			const auto& s = m_state;
			return !s.m_exclusive.m_id && !s.m_press && !s.m_right_press && !s.m_drag.m_id && !s.m_step.m_id && !s.m_ui_buttons && !s.m_host_buttons && s.m_delayed.empty() &&
				!s.m_popups.m_count && !s.m_held_key;
		}

		void frame() {
			note("|");
			m_fixture.begin();
			draw();
			m_ui.end_frame();
			check_events();
			m_fixture.m_renderer->end_frame();
			check_values();
			if (m_ui.output().m_lost_id) {
				// the value stays as last written, and the application is told whose
				bool known = false;
				for (auto& watched : m_watch)
					if (watched.m_id == m_ui.output().m_lost_id) {
						watched.m_saved = watched.m_get();
						known = true;
						note(std::string("{lost: ") + watched.m_name + "}");
					}
				if (!known)
					report("something else was lost", number(static_cast<double>(m_ui.output().m_lost_id)));
			}
			if (m_ui.stats().m_problem_count)
				report("a problem was reported", "kind " + number(static_cast<int>(m_ui.problem(0).m_problem)) + " key " + m_ui.problem(0).m_key);
		}

		s_pointf pick_point() {
			const auto& last = m_state.m_last;
			if (!last.empty() && m_rng.chance(80)) {
				const auto& hit = last[m_rng.below(static_cast<uint32_t>(last.size()))].m_hit;
				if (!hit.empty())
					return { hit.m_left + static_cast<float>(hit.width()) * m_rng.unit(), hit.m_top + static_cast<float>(hit.height()) * m_rng.unit() };
			}
			return { static_cast<float>(m_rng.below(800)), static_cast<float>(m_rng.below(600)) };
		}

		void move(s_pointf to) {
			m_pointer = to;
			m_fixture.move(to);
			note("move(" + number(to.m_x) + "," + number(to.m_y) + ")");
		}
		void down(uint8_t button) {
			m_buttons[button] = true;
			m_fixture.down(m_pointer, button);
			note("down" + number(button));
		}
		void up(uint8_t button) {
			m_buttons[button] = false;
			m_fixture.up(m_pointer, button);
			note("up" + number(button));
		}
		void key_down(uint8_t key, uint8_t modifiers) {
			const bool repeat = std::exchange(m_keys[key], true);
			m_fixture.key_down(key, modifiers, repeat);
			note(std::string(repeat ? "repeat" : "key") + number(key) + (modifiers ? "+m" + number(modifiers) : ""));
		}
		void key_up(uint8_t key) {
			m_keys[key] = false;
			m_fixture.key_up(key);
			note("keyup" + number(key));
		}
		void text(char32_t code) {
			s_input_event event;
			event.m_type = input_event_type::text;
			event.m_codepoint = code;
			m_fixture.m_input.push(event);
			note("text" + number(static_cast<double>(code)));
		}

		void random_event() {
			static constexpr uint8_t keys[] = { VK_TAB, VK_TAB, VK_TAB, VK_RETURN, VK_RETURN, VK_RETURN, VK_ESCAPE, VK_ESCAPE, VK_SPACE, VK_SPACE, VK_LEFT, VK_RIGHT, VK_UP, VK_DOWN,
				VK_DOWN, VK_HOME, VK_END, VK_PRIOR, VK_NEXT, VK_BACK, VK_BACK, VK_DELETE, 'A', 'C', 'V', 'X', VK_APPS };
			static constexpr char32_t texts[] = { '1', '2', '5', '9', '0', ',', '.', '-', '+', 'a', 'b', 'e', ' ', 0xe9, 0x1f600, 'c', 'd' };
			const uint32_t kind = m_rng.below(100);
			if (kind < 18) {
				move(pick_point());
			} else if (kind < 34) {
				const uint8_t button = m_rng.chance(85) ? 0 : static_cast<uint8_t>(1 + m_rng.below(2));
				if (m_rng.chance(60))
					move(pick_point());
				if (m_buttons[button])
					up(button);
				else
					down(button);
			} else if (kind < 46) {
				// a whole click
				const uint8_t button = m_rng.chance(88) ? 0 : 1;
				move(pick_point());
				if (!m_buttons[button]) {
					down(button);
					up(button);
				}
			} else if (kind < 50) {
				m_fixture.wheel(m_pointer, m_rng.chance(50) ? 1.f : -1.f);
				note("wheel");
			} else if (kind < 76) {
				const uint8_t key = keys[m_rng.below(static_cast<uint32_t>(std::size(keys)))];
				uint8_t modifiers = key >= 'A' && key <= 'Z' ? modifier_ctrl : 0;
				if (m_rng.chance(12))
					modifiers |= modifier_shift;
				if (m_rng.chance(3))
					modifiers |= modifier_ctrl;
				if (m_keys[key] && m_rng.chance(60)) {
					key_up(key);
				} else {
					key_down(key, modifiers);
					if (!m_hold && m_rng.chance(15))
						key_down(key, modifiers);
					if (!m_hold || m_rng.chance(75))
						key_up(key);
				}
			} else if (kind < 94) {
				text(texts[m_rng.below(static_cast<uint32_t>(std::size(texts)))]);
			} else if (kind < 96) {
				if (m_rng.chance(50)) {
					m_fixture.m_input.clear_for(input_cancel::focus_loss);
					std::fill(std::begin(m_keys), std::end(m_keys), false);
					note("focus_loss");
				} else {
					m_fixture.m_input.cancel(input_cancel::capture_loss);
					note("capture_loss");
				}
				std::fill(std::begin(m_buttons), std::end(m_buttons), false);
			} else {
				// the program changes something
				switch (m_rng.below(11)) {
				case 0: case 1: case 2: case 3: {
					const uint32_t which = m_rng.below(4);
					m_hide[which] = !m_hide[which];
					note("hide" + number(which) + "=" + number(m_hide[which]));
					break;
				}
				case 4:
					m_disable = !m_disable;
					note("disable=" + number(m_disable));
					break;
				case 5:
					m_items.resize(m_rng.below(7), "item");
					note("items=" + number(static_cast<double>(m_items.size())));
					break;
				case 6:
					m_modal = !m_modal;
					note("modal=" + number(m_modal));
					break;
				case 7:
				case 8: {
					static constexpr float scales[] = { 1.f, 1.1f, 1.25f, 1.5f, 1.75f, 2.f };
					const float scale = scales[m_rng.below(static_cast<uint32_t>(std::size(scales)))];
					m_fixture.set_scale(scale);
					note("scale=" + number(scale));
					break;
				}
				case 9:
					m_has_tool = !m_has_tool;
					note("tool=" + number(m_has_tool));
					break;
				default:
					if (m_rng.chance(50)) {
						note("frame_without_ui");
						m_fixture.frame_without_ui();
					} else {
						note("abandoned_frame");
						m_fixture.begin();
						m_fixture.m_renderer->abandon_frame();
					}
					forget_owners();
					break;
				}
			}
		}

		void calm() {
			note("calm:");
			for (uint8_t button = 0; button < 3; ++button)
				if (m_buttons[button])
					up(button);
			for (int key = 0; key < 256; ++key)
				if (m_keys[key])
					key_up(static_cast<uint8_t>(key));
			tidy();
			frame();
			frame();
			for (int i = 0; i < 12 && !idle(); ++i) {
				if (m_state.m_exclusive.m_id) {
					key_down(VK_RETURN, 0);
					key_up(VK_RETURN);
				} else if (m_state.m_popups.m_count) {
					key_down(VK_ESCAPE, 0);
					key_up(VK_ESCAPE);
				}
				frame();
				frame();
			}
			if (!idle()) {
				const auto& s = m_state;
				report("not at rest after everything was released", std::string("exclusive ") + yes_no(s.m_exclusive.m_id != 0) + " press " + yes_no(s.m_press != 0) + " right " + yes_no(s.m_right_press != 0) + " drag " +
					yes_no(s.m_drag.m_id != 0) + " step " + yes_no(s.m_step.m_id != 0) + " ui_buttons " + number(s.m_ui_buttons) + " host_buttons " + number(s.m_host_buttons) + " delayed " +
					number(static_cast<double>(s.m_delayed.size())) + " popups " + number(s.m_popups.m_count) + " held_key " + number(s.m_held_key));
				// start again from a state that is known
				m_fixture.m_input.clear_for(input_cancel::cleared);
				frame();
				frame();
				for (auto& watched : m_watch)
					watched.m_saved = watched.m_get();
				return;
			}

			for (auto& watched : m_watch) {
				const std::string now = watched.m_get();
				if (now != watched.m_saved) {
					report("value changed without m_committed", std::string(watched.m_name) + ": saved " + watched.m_saved + ", now " + now);
					watched.m_saved = now;
				}
			}

			// nothing moves any more
			move({ 790.f, 598.f });
			m_fixture.m_elapsed = 0.25f;
			for (int i = 0; i < 24; ++i)
				frame();
			m_fixture.m_elapsed = 1.f / 60.f;
			if (m_ui.stats().m_measured)
				report("a quiet frame measures text", number(m_ui.stats().m_measured));
			if (m_ui.output().m_redraw_after >= 0.f)
				report("a quiet frame asks for the next one", number(m_ui.output().m_redraw_after));
		}

		void run(int rounds) {
			for (int i = 0; i < 4; ++i)
				frame();
			for (m_round = 0; m_round < rounds; ++m_round) {
				m_log.clear();
				const int steps = 8 + static_cast<int>(m_rng.below(40));
				for (m_step_number = 0; m_step_number < steps; ++m_step_number) {
					const uint32_t count = m_rng.chance(55) ? 1 : m_rng.below(6);
					for (uint32_t i = 0; i < count; ++i)
						random_event();
					frame();
				}
				calm();
			}
		}
	};
}

// FGUI_FUZZ_SEEDS=first:count:rounds for a longer run, FGUI_FUZZ_TRACE=1 to see one
FGUI_TEST(ui_random_input) {
	uint32_t first = 1, count = 8;
	int rounds = 12;
	char text[64]{};
	size_t size = 0;
	if (!getenv_s(&size, text, sizeof(text), "FGUI_FUZZ_SEEDS") && size)
		sscanf_s(text, "%u:%u:%d", &first, &count, &rounds);
	const bool trace = !getenv_s(&size, text, sizeof(text), "FGUI_FUZZ_TRACE") && size;

	std::map<std::string, int> counts;
	for (uint32_t seed = first; seed < first + count; ++seed)
		for (const bool hold : { true, false }) {
			if (trace)
				std::printf("seed %u, keys %s\n", seed, hold ? "may stay down" : "go up in the frame of their press");
			s_world world(seed, counts);
			world.m_trace = trace;
			world.m_hold = hold;
			world.run(rounds);
		}
	for (const auto& [kind, seen] : counts)
		std::printf("    %6d x %s\n", seen, kind.c_str());
	FGUI_CHECK(counts.empty());
}
