#include "hosted_dx12_cases.h"
#include "ui_fixture.h"
#include "../flashgui/ui_state.h"

#include <algorithm>
#include <crtdbg.h>
#include <cstdio>
#include <functional>
#include <initializer_list>
#include <limits>
#include <string>

namespace {
	using namespace fgui;
	using namespace fgui::tests;

	bool near_to(double a, double b, double tolerance = 0.01) { return std::abs(a - b) <= tolerance; }
	s_pointf mid(const s_rectf& r) { return c_ui_fixture::middle(r); }
	s_pointf at(s_pointf p, float x, float y = 0.f) { return { p.m_x + x, p.m_y + y }; }

	// of a control, all before the last key are scopes
	uint64_t id_of(std::initializer_list<c_ui_key> path) {
		uint64_t id = 0;
		for (const auto& key : path)
			id = &key + 1 == path.end() ? key.hash(id) : scope_hash(key, id);
		return id;
	}

	constexpr s_pointf nowhere(700.f, 550.f); // outside of the window
	constexpr uint32_t text_quad = 5; // s_shape_instance::shape_type
	constexpr float text_inset = 10.f; // of an entry

	struct s_stage {
		c_ui_fixture m_fixture;
		s_rectf m_bounds = s_rectf::from_edges(100, 100, 500, 400);
		std::function<void()> m_draw; // in the window

		explicit s_stage(float scale = 1.f, const s_ui_config& config = {}) : m_fixture(scale, config) {}
		c_ui_context& ui() { return m_fixture.m_ui; }
		s_ui_state& state() { return s_ui_access::state(m_fixture.m_ui); }
		uint32_t open() { return state().m_popups.m_count; }

		void operator()() {
			s_ui_window_desc desc;
			desc.m_placement = &m_bounds;
			if (auto opened = ui().window("w", "Window", desc))
				m_draw();
		}
		void frame(int count = 1) {
			for (int i = 0; i < count; ++i)
				m_fixture.frame(*this);
		}
		void settle() { m_fixture.settle(*this); }
		void click(s_pointf p) {
			m_fixture.click(p);
			frame();
		}
		bool press(uint8_t key, uint8_t modifiers = 0) { // used?
			m_fixture.key(key, modifiers);
			frame();
			return ui().event_used(0);
		}
		s_rectf bounds_of(uint64_t id) {
			for (const auto& record : state().m_last)
				if (record.m_id == id)
					return record.m_bounds;
			FGUI_CHECK(!"no such control");
			return {};
		}
		bool shown(ui_part part, size_t count = 1) { return m_fixture.count(part) == count; }
	};

	s_ui_config with_typeahead() {
		s_ui_config config;
		config.m_typeahead = true;
		return config;
	}

	s_ui_popup_desc modal() {
		s_ui_popup_desc desc;
		desc.m_modal = true;
		return desc;
	}

	// what the application gets to know about the last frame
	bool all_used(const s_stage& stage, size_t count) {
		for (size_t i = 0; i < count; ++i)
			if (!stage.m_fixture.m_ui.event_used(i))
				return false;
		return true;
	}
}

// a popup is drawn over what comes later, takes the focus, and closes by a press elsewhere that nobody else gets (M2)
FGUI_TEST(ui_popup_outside) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	auto& ui = stage.ui();
	auto& state = stage.state();
	int first = 0, second = 0, inner = 0;
	stage.m_draw = [&] {
		if (ui.button("open", "Open").m_activated) {
			++first;
			ui.open_popup("open"); // the same key is no conflict
		}
		if (auto popup = ui.popup("open"))
			inner += ui.button("in", "Inside").m_activated;
		second += ui.button("other", "Other").m_activated;
	};
	stage.settle();
	const auto open = fixture.middle(ui_part::button, 0), other = fixture.middle(ui_part::button, 1);
	const uint64_t open_id = id_of({ "w", "open" }), in_id = id_of({ "w", "open", "in" });

	stage.click(open);
	// measured and not seen, and the next frame is wanted at once
	FGUI_CHECK(first == 1 && stage.open() == 1 && stage.shown(ui_part::popup, 0) && stage.shown(ui_part::button, 2) && ui.output().m_redraw_after == 0.f);
	FGUI_CHECK(ui.output().m_wants_mouse && ui.output().m_wants_keyboard && state.m_focus == in_id);
	stage.frame();
	const auto popup = fixture.part(ui_part::popup).m_bounds, button = fixture.part(ui_part::button, 1).m_bounds;
	FGUI_CHECK(popup.m_left <= button.m_left && popup.m_right >= button.m_right && popup.m_top <= button.m_top && popup.m_bottom >= button.m_bottom);
	FGUI_CHECK(near_to(popup.m_top, stage.bounds_of(open_id).m_bottom + 2.) && near_to(popup.m_left, stage.bounds_of(open_id).m_left));
	const auto later = fixture.part(ui_part::button, 2).m_bounds;
	FGUI_CHECK(fixture.drawn_before(popup) > fixture.drawn_before(later));
	stage.frame();
	FGUI_CHECK(ui.output().m_redraw_after < 0.f && near_to(fixture.part(ui_part::popup).m_bounds.width(), popup.width()));

	stage.click(mid(button));
	FGUI_CHECK(inner == 1 && stage.open() == 1);

	// the control below the pointer looks and feels nothing
	const auto beside = at(other, 150.f, 60.f);
	fixture.move(nowhere);
	stage.frame();
	FGUI_CHECK(ui.output().m_wants_mouse && ui.event_used(0) && !state.m_hover);
	for (const auto& place : { beside, nowhere, open }) {
		for (const uint8_t which : { uint8_t(0), uint8_t(1), uint8_t(2) }) {
			if (!stage.open()) {
				stage.click(open);
				stage.frame();
			}
			FGUI_CHECK(stage.open() == 1);
			const int before = first;
			fixture.move(place);
			stage.frame();
			fixture.down(place, which);
			stage.frame();
			// drawn once more, but gone
			FGUI_CHECK(ui.event_used(0) && stage.shown(ui_part::popup) && !stage.open() && ui.output().m_wants_mouse && state.m_focus == open_id);
			fixture.up(place, which);
			stage.frame();
			FGUI_CHECK(ui.event_used(0) && !ui.output().m_wants_mouse == (place.m_x == nowhere.m_x) && stage.shown(ui_part::popup, 0));
			FGUI_CHECK(first == before && second == 0 && stage.open() == 0);
		}
	}

	// closing, and a click of its own, in one frame
	stage.click(open);
	stage.frame();
	fixture.click(nowhere);
	fixture.click(other);
	stage.frame();
	FGUI_CHECK(second == 1 && !stage.open() && all_used(stage, 6));
	fixture.click(nowhere);
	stage.frame();
	FGUI_CHECK(!ui.event_used(1) && !ui.event_used(2) && !ui.output().m_wants_mouse && !ui.output().m_wants_keyboard);

	// a press of the application stays its own until it ends
	fixture.down(nowhere);
	stage.frame();
	stage.m_draw = [&, draw = stage.m_draw, once = true]() mutable {
		draw();
		if (std::exchange(once, false))
			ui.open_popup("open");
	};
	stage.frame(2);
	FGUI_CHECK(stage.open() == 1 && !ui.output().m_wants_mouse);
	fixture.move(at(nowhere, 5.f));
	fixture.up(nowhere);
	stage.frame();
	FGUI_CHECK(!ui.event_used(0) && !ui.event_used(1) && ui.output().m_wants_mouse && stage.open() == 1);
	FGUI_CHECK(ui.stats().m_problem_count == 0);
}

// Escape closes one at a time (L15), and what follows it goes to the control that opened
FGUI_TEST(ui_popup_escape) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	auto& ui = stage.ui();
	auto& state = stage.state();
	int opened = 0, deeper = 0;
	stage.m_draw = [&] {
		if (ui.button("a", "A").m_activated) {
			++opened;
			ui.open_popup("a");
		}
		if (auto popup = ui.popup("a")) {
			if (ui.button("b", "B").m_activated) {
				++deeper;
				ui.open_popup("b");
			}
			if (auto inner = ui.popup("b"))
				ui.button("c", "C");
		}
	};
	stage.settle();
	const uint64_t a = id_of({ "w", "a" }), b = id_of({ "w", "a", "b" }), c = id_of({ "w", "a", "b", "c" });
	const auto open_both = [&] {
		stage.press(VK_SPACE);
		stage.press(VK_RETURN);
		stage.frame();
		FGUI_CHECK(stage.open() == 2 && state.m_focus == c && stage.shown(ui_part::popup, 2) && stage.shown(ui_part::focus));
	};
	stage.press(VK_TAB);
	FGUI_CHECK(state.m_focus == a);
	open_both();

	// held
	fixture.key_down(VK_ESCAPE);
	stage.frame();
	FGUI_CHECK(ui.event_used(0) && stage.open() == 1 && state.m_focus == b);
	for (int i = 0; i < 3; ++i) {
		fixture.key_down(VK_ESCAPE, 0, true);
		stage.frame();
		FGUI_CHECK(ui.event_used(0) && stage.open() == 1);
	}
	fixture.key_up(VK_ESCAPE);
	stage.frame();
	FGUI_CHECK(ui.event_used(0) && stage.press(VK_ESCAPE) && !stage.open() && state.m_focus == a && stage.shown(ui_part::focus));
	FGUI_CHECK(!stage.press(VK_ESCAPE)); // the next one is the application's

	// both, and open the first one again, in one frame
	open_both();
	const int before = opened;
	fixture.key(VK_ESCAPE);
	fixture.key(VK_ESCAPE);
	fixture.key(VK_SPACE);
	stage.frame();
	FGUI_CHECK(opened == before + 1 && stage.open() == 1);
	stage.frame();
	FGUI_CHECK(state.m_focus == b && stage.press(VK_ESCAPE) && state.m_focus == a);

	// Escape gives back a button that is held first
	open_both();
	fixture.down(fixture.middle(ui_part::button, 2));
	stage.frame();
	FGUI_CHECK(state.m_press == c && stage.press(VK_ESCAPE) && stage.open() == 2 && !state.m_press);
	fixture.up(fixture.middle(ui_part::button, 2));
	stage.frame();

	// a press in the outer one closes the inner one and does nothing else
	const int kept = deeper;
	stage.click(fixture.middle(ui_part::button, 1));
	FGUI_CHECK(stage.open() == 1 && deeper == kept && state.m_focus == b && all_used(stage, 3));
	stage.click(nowhere);
	FGUI_CHECK(!stage.open() && state.m_focus == a && ui.stats().m_problem_count == 0);
}

// who is inside of whom (H4)
FGUI_TEST(ui_popup_parents) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	auto& ui = stage.ui();
	auto& state = stage.state();
	int deleted = 0;
	enum { nothing, wrong_scope, in_menu, another } mode = nothing;
	bool again = false;
	stage.m_draw = [&] {
		if (ui.button("more", "More").m_activated)
			ui.open_popup("more");
		bool ask = false;
		if (auto menu = ui.popup("more")) {
			ask = ui.menu_item("delete", "Delete").m_activated;
			if (ask && mode == in_menu)
				ui.open_popup("confirm"); // the menu is about to go, and with it the scope of this call
		}
		if (ask && mode == nothing)
			ui.open_popup("confirm");
		if (ask && mode == wrong_scope) {
			auto id = ui.push_id("elsewhere");
			ui.open_popup("confirm");
		}
		if (auto confirm = ui.popup("confirm", modal())) {
			ui.label("Delete it?");
			if (ui.button("yes", "Yes").m_activated) {
				++deleted;
				ui.close_popup();
			}
			if (ui.button("list", "List").m_activated)
				ui.open_popup("list");
			if (auto list = ui.popup("list"))
				ui.menu_item("one", "One");
		}
		if (std::exchange(again, false))
			ui.open_popup("third");
		if (auto third = ui.popup("third"))
			ui.button("x", "X");
	};
	stage.settle();
	const uint64_t more = id_of({ "w", "more" }), confirm = scope_hash("confirm", scope_hash("w", 0));
	const auto ask = [&] {
		stage.click(fixture.middle(ui_part::button, 0));
		stage.frame();
		FGUI_CHECK(stage.open() == 1);
		stage.click(fixture.middle(ui_part::item));
	};

	ask();
	FGUI_CHECK(stage.open() == 1 && state.m_popups.m_open[0].m_id == confirm);
	stage.frame(3);
	FGUI_CHECK(stage.open() == 1 && stage.shown(ui_part::popup) && stage.shown(ui_part::shade) && state.m_focus == id_of({ "w", "confirm", "yes" }));
	const auto dialog = fixture.part(ui_part::popup).m_bounds, shade = fixture.part(ui_part::shade).m_bounds;
	FGUI_CHECK(near_to(dialog.m_left + dialog.m_right, 800., 1.01) && near_to(dialog.m_top + dialog.m_bottom, 600., 1.01) && shade.width() == 800. && shade.height() == 600.);

	// neither a press outside nor lost keys close it. one inside keeps it
	stage.click(nowhere);
	FGUI_CHECK(stage.open() == 1 && all_used(stage, 3) && stage.press('K') && ui.output().m_wants_keyboard);
	stage.click(fixture.middle(ui_part::button, 2));
	stage.frame();
	FGUI_CHECK(stage.open() == 2 && stage.shown(ui_part::popup, 2));
	stage.click(nowhere);
	FGUI_CHECK(stage.open() == 1);
	stage.click(fixture.middle(ui_part::button, 1));
	FGUI_CHECK(deleted == 1 && !stage.open() && state.m_focus == more); // of the menu that it came from

	// opening one closes the one that is not around it, with all that is in it
	ask();
	stage.frame();
	stage.click(fixture.middle(ui_part::button, 2));
	stage.frame();
	again = true;
	stage.frame();
	FGUI_CHECK(stage.open() == 1 && state.m_popups.m_open[0].m_id == scope_hash("third", scope_hash("w", 0)));
	stage.frame();
	FGUI_CHECK(stage.shown(ui_part::popup) && stage.press(VK_ESCAPE) && state.m_focus == more);

	// a call that no popup() answers is told once, with its key
	for (const auto wrong : { wrong_scope, in_menu }) {
		mode = wrong;
		ask();
		FGUI_CHECK(ui.stats().m_problem_count == 0 && stage.open() == 1);
		stage.frame();
		FGUI_CHECK(ui.stats().m_problem_count == 1 && ui.problem(0).m_problem == ui_problem::popup_not_drawn && std::string_view(ui.problem(0).m_key) == "confirm");
		FGUI_CHECK(!stage.open() && state.m_focus == more);
		stage.frame();
		FGUI_CHECK(ui.stats().m_problem_count == 0);
	}
}

// eight in each other, not more
FGUI_TEST(ui_popup_limit) {
	s_stage stage;
	auto& ui = stage.ui();
	int from = 9, to = 9;
	const std::function<void(int)> level = [&](int depth) {
		if (depth >= from && depth < to)
			ui.open_popup(depth);
		if (auto popup = ui.popup(depth)) {
			ui.button("b", "B");
			level(depth + 1);
		}
	};
	stage.m_draw = [&] { level(0); };
	stage.settle();
	from = 0;
	to = 8;
	stage.frame();
	from = to;
	stage.frame();
	FGUI_CHECK(stage.open() == 8 && stage.shown(ui_part::popup, 8) && ui.stats().m_problem_count == 0);
	to = 9;
	stage.frame();
	FGUI_CHECK(stage.open() == 8 && ui.stats().m_problem_count == 1 && ui.problem(0).m_problem == ui_problem::entries_full);
	from = 3; // open already: it stays, and what is in it goes
	to = 4;
	stage.frame();
	from = to = 9;
	FGUI_CHECK(stage.open() == 4 && stage.shown(ui_part::popup, 8) && ui.stats().m_problem_count == 0); // seen all the time, the others once more
	stage.frame();
	FGUI_CHECK(stage.shown(ui_part::popup, 4));
	from = to = 9;
	for (int i = 4; i-- > 0;)
		FGUI_CHECK(stage.press(VK_ESCAPE) && stage.open() == static_cast<uint32_t>(i));
	stage.frame();
	FGUI_CHECK(stage.shown(ui_part::popup, 0));

	// outside of every popup
	stage.m_draw = [&] { ui.close_popup(); };
	stage.frame();
	FGUI_CHECK(ui.stats().m_problem_count == 1 && ui.problem(0).m_problem == ui_problem::frame_misuse);
}

// what is typed in a popup is not lost with it (H5)
FGUI_TEST(ui_popup_edit) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	auto& ui = stage.ui();
	auto& state = stage.state();
	bool field = true;
	int commits = 0, cancels = 0, losses = 0;
	std::string typed;
	stage.m_draw = [&] {
		if (ui.button("a", "A").m_activated)
			ui.open_popup("a");
		if (auto outer = ui.popup("a")) {
			if (ui.button("b", "B").m_activated)
				ui.open_popup("b");
			if (auto inner = ui.popup("b")) {
				if (field) {
					const auto item = ui.item("text", ui_role::text_field);
					for (const auto& event : state.m_events) {
						if (event.m_owner == item.m_id && event.m_input.m_type == input_event_type::text)
							typed += static_cast<char>(event.m_input.m_codepoint);
						commits += event.m_ended == item.m_id && event.m_ending == ui_ending::commit;
						cancels += event.m_ended == item.m_id && event.m_ending == ui_ending::cancel;
					}
				} else {
					ui.button("c", "C");
				}
			}
		}
		losses += ui.output().m_lost_id != 0;
	};
	stage.settle();
	const uint64_t text = id_of({ "w", "a", "b", "text" });
	const auto type = [&](char32_t c) {
		s_input_event event;
		event.m_type = input_event_type::text;
		event.m_codepoint = c;
		fixture.m_input.push(event);
	};
	const auto open = [&] {
		fixture.click(fixture.middle(ui_part::button, 0));
		stage.frame(2);
		fixture.click(fixture.middle(ui_part::button, 1));
		stage.frame(2);
		FGUI_CHECK(stage.open() == 2 && state.m_exclusive.m_id == (field ? text : 0)); // the first one is a field: ready to type
	};
	const auto edit = [&] {
		open();
		stage.click(mid(stage.bounds_of(text)));
		type('x');
		stage.frame();
		FGUI_CHECK(state.m_exclusive.m_id == text && ui.output().m_wants_text);
	};

	// typed, and pressed outside, in one frame
	edit();
	type('y');
	fixture.click(nowhere);
	type('z');
	stage.frame();
	FGUI_CHECK(typed == "xy" && commits == 1 && !stage.open() && !ui.output().m_lost_id && all_used(stage, 4));
	stage.frame();
	FGUI_CHECK(!ui.output().m_lost_id && !state.m_exclusive.m_id);

	// Escape ends the edit, the next one its popup
	edit();
	fixture.key(VK_ESCAPE);
	fixture.key(VK_ESCAPE);
	stage.frame();
	FGUI_CHECK(cancels == 1 && commits == 1 && stage.open() == 1);
	stage.click(nowhere);

	// switching to another program: the edit stays, with its popup and the one around it
	edit();
	fixture.m_input.clear_for(input_cancel::focus_loss);
	stage.frame(2);
	FGUI_CHECK(stage.open() == 2 && state.m_exclusive.m_id == text && commits == 1);
	type('w');
	stage.frame();
	FGUI_CHECK(typed.back() == 'w');
	fixture.key(VK_RETURN);
	stage.frame();
	FGUI_CHECK(commits == 2 && stage.open() == 2);
	for (const auto reason : { input_cancel::capture_loss, input_cancel::lost_release }) {
		fixture.m_input.cancel(reason);
		stage.frame();
		FGUI_CHECK(stage.open() == 2);
	}
	fixture.m_input.clear_for(input_cancel::focus_loss);
	stage.frame();
	FGUI_CHECK(!stage.open() && !ui.output().m_wants_keyboard == !state.m_focus);

	// another control first: nobody types
	field = false;
	stage.click(nowhere);
	open();
	FGUI_CHECK(!ui.output().m_wants_text && losses == 0);
}

// a drag in a popup that closes counts as well, and the press that comes next is another control's
FGUI_TEST(ui_popup_drag) {
	enum class by { button, button_and_press, program };
	for (const bool outside_first : { true, false })
		for (const bool stepper : { false, true })
			for (const auto how : { by::button, by::button_and_press, by::program }) {
				s_stage stage;
				auto& fixture = stage.m_fixture;
				auto& ui = stage.ui();
				float outside = 5.f, inner = 5.f;
				bool opens = false, closes = false;
				int lost = 0;
				s_ui_trace out, in;
				stage.m_draw = [&] {
					if (outside_first)
						out.add(ui.slider("out", {}, outside, { 0.f, 100.f }));
					if (std::exchange(opens, false))
						ui.open_popup("p");
					if (auto popup = ui.popup("p")) {
						if (std::exchange(closes, false))
							ui.close_popup();
						in.add(stepper ? ui.stepper("in", {}, inner, { 0.f, 100.f }) : ui.slider("in", {}, inner, { 0.f, 100.f }));
					}
					if (!outside_first)
						out.add(ui.slider("out", {}, outside, { 0.f, 100.f }));
				};
				const auto frame = [&](int count = 1) {
					for (int i = 0; i < count; ++i) {
						stage.frame();
						lost += ui.output().m_lost_id != 0;
					}
				};
				stage.settle();
				const auto on = [](const s_rectf& r, float share) { return s_pointf(r.m_left + share * static_cast<float>(r.width()), mid(r).m_y); };
				const auto track = fixture.part(ui_part::track).m_bounds;
				opens = true;
				frame(3);
				const uint64_t in_id = id_of({ "w", "p", "in" });
				const auto place = stage.bounds_of(in_id);
				fixture.down(stepper ? s_pointf(place.m_right - 6.f, mid(place).m_y) : on(place, 0.4f));
				frame();
				const float dragged = inner;
				FGUI_CHECK((dragged != 5.f) == !stepper && stage.state().m_drag.m_id == in_id && !in.m_cancelled);
				if (how == by::program) {
					closes = true;
				} else {
					fixture.down(on(track, 0.2f), 1);
					fixture.up(on(track, 0.2f), 1);
					fixture.up(on(track, 0.2f));
					if (how == by::button_and_press)
						fixture.down(on(track, 0.8f));
				}
				frame();
				FGUI_CHECK(inner == dragged && in.is(!stepper, !stepper, 0) && !stage.open());
				if (how == by::button_and_press) {
					FGUI_CHECK(outside > 70.f && out.is(1, 0, 0) && stage.state().m_drag.m_id == id_of({ "w", "out" }));
					fixture.move(on(track, 0.4f));
					frame();
					FGUI_CHECK(outside > 30.f && outside < 50.f && out.is(2, 0, 0));
				}
				fixture.up(on(track, 0.4f));
				frame(3);
				FGUI_CHECK(!lost && inner == dragged && in.is(!stepper, !stepper, 0) && !stage.state().m_drag.m_id);
				FGUI_CHECK(out.is(how == by::button_and_press ? 2 : 0, how == by::button_and_press, 0));
			}
}

// the release waits behind a key that is let go of in a later slider: the last movement still counts
FGUI_TEST(ui_drag_release_waits) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	auto& ui = stage.ui();
	float values[2] = { 5.f, 5.f };
	s_ui_trace traces[2];
	stage.m_draw = [&] {
		for (size_t i = 0; i < 2; ++i)
			traces[i].add(ui.slider(i, {}, values[i], { 0.f, 100.f }));
	};
	stage.settle();
	const auto on = [&](size_t index, float share) {
		const auto track = fixture.part(ui_part::track, index).m_bounds;
		return s_pointf(track.m_left + share * static_cast<float>(track.width()), mid(track).m_y);
	};
	stage.click(on(1, 0.5f));
	fixture.key_down(VK_RIGHT);
	stage.frame();
	fixture.down(on(0, 0.5f));
	stage.frame(2);
	FGUI_CHECK(stage.state().m_drag.m_id && !traces[0].m_committed);
	fixture.key_up(VK_RIGHT);
	fixture.move(on(0, 0.9f));
	fixture.up(on(0, 0.9f));
	stage.frame(3);
	FGUI_CHECK(values[0] > 85.f && traces[0].m_committed == 1 && !traces[0].m_cancelled && !ui.output().m_lost_id);
}

// the same, and a third one is pressed in that frame: its press waits as well, so the two drags never meet
FGUI_TEST(ui_drag_beside) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	auto& ui = stage.ui();
	float values[3] = { 5.f, 5.f, 5.f };
	s_ui_trace traces[3];
	int lost = 0;
	stage.m_draw = [&] {
		for (size_t i = 0; i < 3; ++i)
			traces[i].add(ui.slider(i, {}, values[i], { 0.f, 100.f }));
	};
	const auto frame = [&](int count = 1) {
		for (int i = 0; i < count; ++i) {
			stage.frame();
			lost += ui.output().m_lost_id != 0;
		}
	};
	stage.settle();
	const auto on = [&](size_t index, float share) {
		const auto track = fixture.part(ui_part::track, index).m_bounds;
		return s_pointf(track.m_left + share * static_cast<float>(track.width()), mid(track).m_y);
	};
	stage.click(on(1, 0.5f));
	fixture.key_down(VK_RIGHT);
	frame();
	fixture.down(on(0, 0.5f));
	frame(2);
	fixture.key_up(VK_RIGHT);
	fixture.up(on(0, 0.9f));
	fixture.down(on(2, 0.8f));
	frame();
	fixture.move(on(2, 0.4f));
	frame(2);
	const float moved = values[2];
	fixture.up(on(2, 0.4f));
	frame(3);
	FGUI_CHECK(values[0] > 85.f && moved > 30.f && moved < 50.f && !lost);
	FGUI_CHECK(traces[0].m_committed == 1 && !traces[0].m_cancelled && traces[2].m_committed == 1 && !traces[2].m_cancelled);
}

// closed and opened again within a frame: a press that was still held was meant for the old one. a whole click counts
FGUI_TEST(ui_popup_reopened) {
	enum class by { press, right_too, held, beside, waiting, on_list, on_button, stays_open };
	for (const auto how : { by::press, by::right_too, by::held, by::beside, by::waiting, by::on_list, by::on_button, by::stays_open }) {
		s_stage stage;
		auto& fixture = stage.m_fixture;
		auto& ui = stage.ui();
		float outside = 5.f, inner = 5.f;
		int row = 0, clicks = 0, lost = 0;
		bool opens = false;
		std::string text;
		s_ui_trace out, in;
		const std::string rows[] = { "one", "two", "three" };
		stage.m_draw = [&] {
			out.add(ui.slider("out", {}, outside, { 0.f, 100.f }));
			if (ui.button("open", "Open").m_activated || opens)
				ui.open_popup("p");
			if (auto popup = ui.popup("p")) {
				in.add(ui.slider("in", "A long label for it", inner, { 0.f, 100.f }));
				ui.list_box("l", row, rows, 3);
				clicks += ui.button("b", "B").m_activated;
				ui.text_field("t", {}, text);
			}
		};
		const auto frame = [&](int count = 1) {
			for (int i = 0; i < count; ++i) {
				stage.frame();
				lost += ui.output().m_lost_id != 0;
			}
		};
		stage.settle();
		const auto on = [](const s_rectf& r, float share) { return s_pointf(r.m_left + share * static_cast<float>(r.width()), mid(r).m_y); };
		const auto track = fixture.part(ui_part::track).m_bounds;
		stage.click(fixture.middle(ui_part::button, 0));
		frame(3);
		FGUI_CHECK(stage.open() == 1);
		const auto at_in = on(fixture.part(ui_part::track, 1).m_bounds, 0.8f);
		const auto list = stage.bounds_of(id_of({ "w", "p", "l" }));
		const auto button = mid(stage.bounds_of(id_of({ "w", "p", "b" })));
		if (how == by::waiting) {
			stage.click(mid(stage.bounds_of(id_of({ "w", "p", "t" }))));
			fixture.m_input.add_text(L"x");
			frame();
		}

		if (how == by::on_list)
			fixture.click(mid(list));
		else if (how == by::on_button)
			fixture.click(button);
		else
			fixture.down(at_in);
		if (how == by::right_too) {
			fixture.down(at_in, 1);
			fixture.up(at_in, 1);
		}
		if (how == by::held)
			frame();
		const float dragged = inner;
		opens = how == by::waiting || how == by::stays_open;
		if (how != by::stays_open) {
			fixture.down(nowhere, 1);
			fixture.up(nowhere, 1);
			if (how == by::beside)
				fixture.up(nowhere);
			if (!opens)
				fixture.key(VK_SPACE);
			if (how == by::beside)
				fixture.down(on(track, 0.8f));
		}
		frame();
		opens = how == by::stays_open;
		frame(3);
		FGUI_CHECK(stage.open() == 1 && !lost && ui.stats().m_problem_count == 0 && row == (how == by::on_list) && clicks == (how == by::on_button));
		FGUI_CHECK(text == (how == by::waiting ? "x" : ""));
		if (how == by::stays_open) {
			FGUI_CHECK(inner > 70.f && in.is(1, 0, 0) && stage.state().m_drag.m_id == id_of({ "w", "p", "in" }));
			continue;
		}
		FGUI_CHECK(inner == dragged && (inner > 70.f) == (how == by::held) && in.is(how == by::held, how == by::held, 0));
		FGUI_CHECK((outside > 70.f) == (how == by::beside) && stage.state().m_drag.m_id == (how == by::beside ? id_of({ "w", "out" }) : 0));
		fixture.move(on(track, 0.4f));
		fixture.up(on(track, 0.4f));
		frame(3);
		FGUI_CHECK(inner == dragged && in.is(how == by::held, how == by::held, 0) && out.m_committed == (how == by::beside) && !lost);
	}
}

// an arrow is held in a popup that closes: told once, and its repeats and its release do nothing more
FGUI_TEST(ui_popup_step) {
	enum class kind { slider, range, stepper };
	enum class by { button, program, reopened };
	for (const auto what : { kind::slider, kind::range, kind::stepper })
		for (const auto how : { by::button, by::program, by::reopened })
			for (const bool changes : { true, false }) {
				s_stage stage;
				auto& fixture = stage.m_fixture;
				auto& ui = stage.ui();
				float value = 50.f, high = 100.f;
				bool opens = true, closes = false;
				int lost = 0;
				s_ui_trace trace;
				stage.m_draw = [&] {
					if (std::exchange(opens, false))
						ui.open_popup("p");
					if (auto popup = ui.popup("p")) {
						if (std::exchange(closes, false))
							ui.close_popup();
						ui.button("first", "First"); // or the number is typed in at once
						const s_ui_range range(0.f, 100.f, 1.f);
						trace.add(what == kind::slider ? ui.slider("in", {}, value, range) : what == kind::range ? ui.range_slider("in", {}, value, high, range) : ui.stepper("in", {}, value, range));
					}
				};
				const auto frame = [&](int count = 1) {
					for (int i = 0; i < count; ++i) {
						stage.frame();
						lost += ui.output().m_lost_id != 0;
					}
				};
				const auto focus = [&] { // a press on the blade, or on a sign
					const uint64_t id = id_of({ "w", "p", "in" });
					if (what == kind::stepper) {
						const auto place = stage.bounds_of(id);
						stage.click({ place.m_right - 6.f, mid(place).m_y });
					} else {
						const auto track = fixture.part(ui_part::track).m_bounds;
						stage.click({ track.m_left + 2.f + value * 0.01f * (static_cast<float>(track.width()) - 4.f), mid(track).m_y });
					}
					FGUI_CHECK(stage.state().m_focus == id && !stage.state().m_exclusive.m_id);
				};
				frame(4);
				focus();
				if (!changes)
					stage.press(what == kind::range ? VK_HOME : VK_END);
				const uint8_t key = changes || what != kind::range ? VK_RIGHT : VK_LEFT, other = key == VK_RIGHT ? VK_UP : VK_DOWN;
				const float before = value;
				trace = {};
				fixture.key_down(key);
				fixture.key_down(other);
				frame();
				const float stepped = value;
				FGUI_CHECK((stepped != before) == changes && trace.is(changes, 0, 0) && stage.state().m_step.m_id);
				if (how == by::program) {
					closes = true;
				} else {
					fixture.down(nowhere, 1);
					fixture.up(nowhere, 1);
				}
				opens = how == by::reopened;
				frame();
				FGUI_CHECK(value == stepped && trace.is(changes, changes, 0) && !stage.state().m_step.m_id && stage.open() == (how == by::reopened));
				frame(2);
				if (how == by::reopened) {
					focus();
					frame();
				}
				const float after = value;
				const int commits = trace.m_committed, changed = trace.m_changed;
				for (const uint8_t held : { key, other })
					fixture.key_down(held, 0, true);
				frame();
				FGUI_CHECK(ui.event_used(0) && ui.event_used(1));
				fixture.key_up(key);
				fixture.key_up(other);
				frame(3);
				FGUI_CHECK(value == after && trace.is(changed, commits, 0) && !lost && ui.stats().m_problem_count == 0 && (what == kind::stepper || value == stepped));
			}
}

// the arrow key that was held in the popup does nothing where the focus goes, until it is pressed again
FGUI_TEST(ui_popup_step_ends) {
	enum class by { press, program, escape };
	for (const auto how : { by::press, by::program, by::escape })
		for (const bool two : { false, true }) {
			s_stage stage;
			auto& fixture = stage.m_fixture;
			auto& ui = stage.ui();
			float value = 50.f;
			bool closes = false;
			stage.m_draw = [&] {
				for (int i = 0; i < 6; ++i)
					if (ui.tree_row(i, "Row").m_activated)
						ui.open_popup("p");
				if (auto popup = ui.popup("p")) {
					if (std::exchange(closes, false))
						ui.close_popup();
					ui.button("first", "First");
					ui.slider("in", {}, value, { 0.f, 100.f, 1.f });
				}
			};
			const auto focused = [&](int row) { return stage.state().m_focus == id_of({ "w", row }); };
			const auto repeat = [&] {
				fixture.key_down(VK_DOWN, 0, true);
				stage.frame();
				FGUI_CHECK(ui.event_used(0));
			};
			stage.frame(4);
			stage.click(mid(stage.bounds_of(id_of({ "w", 2 }))));
			stage.frame(4);
			FGUI_CHECK(stage.open());
			const auto track = fixture.part(ui_part::track).m_bounds;
			stage.click(mid(track)); // on the blade
			FGUI_CHECK(value == 50.f && stage.state().m_focus == id_of({ "w", "p", "in" }) && !stage.state().m_exclusive.m_id);
			if (two)
				fixture.key_down(VK_LEFT);
			fixture.key_down(VK_DOWN);
			stage.frame();
			repeat();
			FGUI_CHECK(value < 49.f);

			if (how == by::press) {
				fixture.down(nowhere);
				fixture.up(nowhere);
			} else if (how == by::program) {
				closes = true;
			} else {
				stage.press(VK_ESCAPE); // gives the value back
				FGUI_CHECK(value == 50.f && stage.open());
				stage.press(VK_ESCAPE);
			}
			stage.frame(3);
			const float after = value;
			FGUI_CHECK(!stage.open() && focused(2));
			for (int i = 0; i < 4; ++i) {
				repeat();
				FGUI_CHECK(focused(2));
			}
			fixture.key_up(VK_DOWN);
			stage.frame();
			FGUI_CHECK(ui.event_used(0) && focused(2));

			// pressed again it walks, and goes on
			fixture.key_down(VK_DOWN);
			stage.frame();
			FGUI_CHECK(focused(3));
			repeat();
			FGUI_CHECK(focused(4) && value == after);
		}
}

// the release of the arrow waits behind what is typed in a later slider: it is told in its turn
FGUI_TEST(ui_step_release_waits) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	auto& ui = stage.ui();
	float values[2] = { 5.f, 5.f };
	s_ui_trace traces[2];
	stage.m_draw = [&] {
		for (size_t i = 0; i < 2; ++i)
			traces[i].add(ui.slider(i, {}, values[i], { 0.f, 100.f }));
	};
	stage.settle();
	stage.click(mid(fixture.part(ui_part::track, 0).m_bounds));
	fixture.key_down(VK_RIGHT);
	stage.frame();
	stage.click(fixture.middle(ui_part::field, 1));
	fixture.m_input.add_text(L"7");
	stage.frame();
	traces[0] = {};
	const float stepped = values[0];
	fixture.key(VK_RETURN);
	fixture.key_up(VK_RIGHT);
	stage.frame();
	FGUI_CHECK(!stage.state().m_delayed.empty() && traces[0].is(0, 0, 0) && traces[1].m_committed == 1);
	stage.frame(2);
	FGUI_CHECK(values[0] == stepped && traces[0].is(0, 1, 0) && !ui.output().m_lost_id && !stage.state().m_step.m_id);
}

// the call can stand above the button that opens it (M4)
FGUI_TEST(ui_popup_early) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	auto& ui = stage.ui();
	stage.m_draw = [&] {
		if (auto popup = ui.popup("p"))
			ui.button("in", "In");
		if (ui.button("b", "B").m_activated)
			ui.open_popup("p");
	};
	stage.settle();
	stage.click(fixture.middle(ui_part::button));
	FGUI_CHECK(stage.open() == 1 && ui.stats().m_problem_count == 0 && ui.output().m_redraw_after == 0.f);
	stage.frame(3);
	FGUI_CHECK(stage.open() == 1 && ui.stats().m_problem_count == 0 && stage.shown(ui_part::popup) && stage.state().m_focus == id_of({ "w", "p", "in" }));
}

// the wheel never leaves a popup (M15)
FGUI_TEST(ui_popup_wheel) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	auto& ui = stage.ui();
	auto& state = stage.state();
	int index = 0;
	std::vector<std::string> items;
	for (int i = 0; i < 20; ++i)
		items.push_back("Item " + std::to_string(i));
	stage.m_draw = [&] {
		ui.combo("c", "Combo", index, items);
		for (int i = 0; i < 30; ++i)
			ui.label("row");
	};
	stage.settle();
	const auto page = [&] { return state.find(piece_id(scope_hash("w", 0), ui_piece::body))->m_values[0]; };
	const auto list = [&] { return state.find(piece_id(piece_id(id_of({ "w", "c" }), ui_piece::popup), ui_piece::body))->m_values[0]; };
	fixture.wheel({ 300.f, 390.f }, -0.25f);
	stage.frame();
	FGUI_CHECK(page() == 24.f);
	stage.click(fixture.middle(ui_part::field));
	FGUI_CHECK(stage.open() == 1 && stage.shown(ui_part::popup)); // a list knows its size
	const auto inside = fixture.middle(ui_part::popup);
	fixture.wheel(inside, -1.f);
	stage.frame();
	FGUI_CHECK(list() == 96.f && page() == 24.f);
	fixture.wheel(inside, -50.f);
	stage.frame();
	FGUI_CHECK(near_to(list(), 12. * 28.) && page() == 24.f && ui.event_used(0));
	fixture.wheel(inside, -1.f);
	fixture.wheel({ 480.f, 390.f }, -1.f);
	fixture.wheel(nowhere, -1.f);
	stage.frame();
	FGUI_CHECK(near_to(list(), 12. * 28.) && page() == 24.f && all_used(stage, 3) && stage.open() == 1);
	stage.press(VK_ESCAPE);
	fixture.wheel({ 480.f, 390.f }, -0.25f);
	stage.frame();
	FGUI_CHECK(page() == 48.f);
}

// the focus goes in, stays in, and comes back, also when somebody disappears meanwhile
FGUI_TEST(ui_popup_focus) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	auto& ui = stage.ui();
	auto& state = stage.state();
	bool opener = true, called = true, texts = false, open = false;
	auto other = s_rectf::from_edges(520, 100, 780, 300);
	stage.m_draw = [&] {
		ui.button("before", "Before");
		if (opener && ui.button("a", "A").m_activated)
			open = true;
		if (std::exchange(open, false))
			ui.open_popup("p");
		if (called)
			if (auto popup = ui.popup("p", modal())) {
				ui.label("Text");
				if (!texts) {
					ui.button("one", "1");
					{
						auto off = ui.disabled();
						ui.button("off", "-");
					}
					ui.button("two", "2");
				}
			}
		ui.button("after", "After");
	};
	const auto draw = [&] {
		stage();
		s_ui_window_desc desc;
		desc.m_placement = &other;
		if (auto opened = ui.window("other", "Other", desc))
			ui.button("x", "X");
	};
	const auto frame = [&](int count = 1) {
		for (int i = 0; i < count; ++i)
			fixture.frame(draw);
	};
	const auto press = [&](uint8_t key, uint8_t modifiers = 0) {
		fixture.key(key, modifiers);
		frame();
		return ui.event_used(0);
	};
	fixture.settle(draw);
	const uint64_t a = id_of({ "w", "a" }), one = id_of({ "w", "p", "one" }), two = id_of({ "w", "p", "two" });
	const auto open_it = [&] {
		opener = called = true;
		texts = false;
		frame();
		fixture.click(mid(stage.bounds_of(a)));
		frame(2);
		FGUI_CHECK(stage.open() == 1 && state.m_focus == one && stage.shown(ui_part::focus, 0)); // came by the mouse
	};
	open_it();
	FGUI_CHECK(press(VK_TAB) && state.m_focus == two && stage.shown(ui_part::focus) && press(VK_TAB) && state.m_focus == one);
	FGUI_CHECK(press(VK_TAB, modifier_shift) && state.m_focus == two);
	FGUI_CHECK(press(VK_TAB, modifier_ctrl) && state.m_focus == two && press(VK_TAB, modifier_ctrl | modifier_shift) && state.m_focus == two);
	// on the background somebody keeps it, and nothing below is pressed
	const auto dialog = fixture.part(ui_part::popup).m_bounds;
	fixture.click({ dialog.m_left + 3.f, dialog.m_top + 3.f });
	frame();
	FGUI_CHECK(state.m_focus == two && stage.open() == 1);
	FGUI_CHECK(press(VK_ESCAPE) && state.m_focus == a);

	// its opener is gone: the next one
	open_it();
	opener = false;
	frame(3);
	FGUI_CHECK(stage.open() == 1 && press(VK_ESCAPE) && state.m_focus == id_of({ "w", "after" }));

	// itself is gone
	open_it();
	called = false;
	frame();
	FGUI_CHECK(!stage.open() && state.m_focus == a && ui.stats().m_problem_count == 0);
	called = true;
	frame();
	FGUI_CHECK(stage.shown(ui_part::popup, 0));

	// nothing in it can have the focus. the keys still do not reach what is below
	open_it();
	press(VK_ESCAPE);
	texts = true;
	open = true;
	frame(2);
	FGUI_CHECK(stage.open() == 1 && !state.m_focus && ui.output().m_wants_keyboard);
	FGUI_CHECK(press(VK_TAB) && !state.m_focus && press(VK_TAB, modifier_ctrl) && !state.m_focus && press(VK_ESCAPE) && !stage.open() && state.m_focus == a);

	// all that was held or shown before frames without the ui
	texts = false;
	open_it();
	fixture.move({ 1.f, 1.f });
	fixture.frame_without_ui();
	frame();
	FGUI_CHECK(stage.open() == 1); // a question waits
	press(VK_ESCAPE);
}

FGUI_TEST(ui_combined_shortcut) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	auto& ui = stage.ui();
	const auto& focus = stage.state().m_focus;
	const auto row_id = id_of({ "w", "guides" }), picker = id_of({ "w", "guides", "ink" }), binding = id_of({ "w", "guides", "key" });
	bool enabled = false;
	s_color color{ 1.f, 0.f, 0.f };
	s_ui_shortcut shortcut{ 'K', 0 };
	s_ui_trace checks, keys;
	s_ui_result ink;
	int calls = 0;
	stage.m_draw = [&] {
		s_ui_result check;
		if (auto row = ui.check_row("guides", enabled ? "Hide guides" : "Show guides", enabled, { s_ui_track::fixed(128.f), s_ui_track::fixed(112.f) }, &check)) {
			ink = ui.color_field("ink", {}, color);
			keys.add(ui.keybind("key", {}, shortcut));
		}
		checks.add(check);
		if (ui.shortcut_pressed(shortcut)) {
			++calls;
			ui.open_popup("confirm");
			ui.notify(ui_level::success, "Shortcut received", 1.f);
		}
		if (auto popup = ui.popup("confirm", modal())) {
			ui.button("yes", "Yes");
			ui.button("no", "No");
		}
	};
	stage.settle();
	stage.click(fixture.middle(ui_part::check));
	FGUI_CHECK(enabled && focus == row_id);
	stage.click(fixture.middle(ui_part::swatch));
	FGUI_CHECK(ink.m_activated && stage.open() == 1);
	stage.frame();
	FGUI_CHECK(stage.press(VK_HOME) && ink.m_committed && color.m_g == 1.f);
	FGUI_CHECK(stage.press(VK_ESCAPE) && !stage.open() && focus == picker);
	FGUI_CHECK(stage.press(VK_TAB) && focus == binding && stage.press(VK_RETURN));
	fixture.key_down('K');
	stage.frame();
	FGUI_CHECK(!calls && ui.event_used(0) && fixture.part(ui_part::field, 1).m_editing);
	FGUI_CHECK(stage.press(VK_ESCAPE) && focus == binding);
	fixture.key_up('K');
	stage.frame();
	FGUI_CHECK(!calls && ui.event_used(0) && keys.is(0, 0, 1, 1) && shortcut.m_key == 'K' && !shortcut.m_modifiers);

	FGUI_CHECK(stage.press('K') && calls == 1);
	stage.frame();
	const auto yes = id_of({ "w", "confirm", "yes" }), no = id_of({ "w", "confirm", "no" });
	FGUI_CHECK(stage.open() == 1 && focus == yes && stage.shown(ui_part::notification));
	fixture.m_elapsed = 1.f;
	FGUI_CHECK(stage.press(VK_TAB) && focus == no && stage.shown(ui_part::notification, 0));
	FGUI_CHECK(stage.press('K') && calls == 1 && stage.press(VK_TAB) && focus == yes);
	FGUI_CHECK(stage.press(VK_ESCAPE) && !stage.open() && focus == binding);
	FGUI_CHECK(enabled && checks.is(1, 1, 0, 1) && !ui.stats().m_problem_count);
}

// a menu that nobody saw for some frames, or in a frame that failed, is not there any more
FGUI_TEST(ui_popup_resume) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	auto& ui = stage.ui();
	int picked = 0;
	stage.m_draw = [&] {
		if (ui.button("a", "A").m_activated)
			ui.open_popup("a");
		if (auto menu = ui.popup("a"))
			picked += ui.menu_item("i", "Item").m_activated;
	};
	stage.settle();
	const auto open = [&] {
		stage.click(fixture.middle(ui_part::button));
		stage.frame();
		FGUI_CHECK(stage.open() == 1 && stage.shown(ui_part::item));
	};
	open();
	const auto item = fixture.middle(ui_part::item);
	fixture.move(item);
	fixture.frame_without_ui();
	fixture.click(item);
	stage.frame();
	FGUI_CHECK(!stage.open() && picked == 0 && stage.shown(ui_part::popup, 0));

	open();
	fixture.begin();
	stage();
	fixture.m_renderer->abandon_frame();
	fixture.click(item);
	stage.frame();
	FGUI_CHECK(!stage.open() && picked == 0 && ui.stats().m_problem_count == 0);
}

// where it opens is decided once, and it is always seen whole
FGUI_TEST(ui_popup_place) {
	for (const float scale : { 1.f, 1.5f }) {
		s_stage stage(scale);
		auto& fixture = stage.m_fixture;
		auto& ui = stage.ui();
		int rows = 3;
		float width = 0.f;
		stage.m_draw = [&] {
			if (ui.button("a", "A").m_activated)
				ui.open_popup("a");
			s_ui_popup_desc desc;
			desc.m_width = width;
			if (auto popup = ui.popup("a", desc))
				for (int i = 0; i < rows; ++i)
					ui.button(i, "A button of some width");
		};
		const auto popup = [&] { return fixture.part(ui_part::popup).m_bounds; };
		const auto open = [&](s_rectf bounds_of_window) {
			stage.m_bounds = bounds_of_window;
			stage.frame(2);
			stage.click({ bounds_of_window.m_left + 30.f, fixture.middle(ui_part::button).m_y });
			stage.frame();
			FGUI_CHECK(stage.open() == 1);
			const auto bounds = popup();
			FGUI_CHECK(bounds.m_left >= 0.f && bounds.m_top >= 0.f && bounds.m_right <= 800.f && bounds.m_bottom <= 600.f);
			return bounds;
		};
		const auto close = [&] {
			stage.press(VK_ESCAPE);
			stage.frame();
		};
		stage.settle();
		auto bounds = open(s_rectf::from_edges(100, 100, 500, 300));
		auto button = fixture.part(ui_part::button).m_bounds;
		FGUI_CHECK(near_to(bounds.m_top, button.m_bottom + 2., 0.7) && near_to(bounds.m_left, button.m_left, 0.7));
		// as wide as asked, nothing in it is cut
		FGUI_CHECK(near_to(bounds.height(), 2. + 24. + 3. * 28. + 2. * 4., 0.7) && bounds.width() > 150. && bounds.width() < 240.);
		const auto texts = fixture.m_backend->m_list.instances.size();
		stage.frame();
		FGUI_CHECK(fixture.m_backend->m_list.instances.size() == texts && near_to(popup().width(), bounds.width()));
		close();

		// above, and it stays there when it grows
		bounds = open(s_rectf::from_edges(100, 480, 500, 590));
		button = fixture.part(ui_part::button).m_bounds;
		FGUI_CHECK(near_to(bounds.m_bottom, button.m_top - 2., 0.7));
		rows = 6;
		stage.frame(2);
		FGUI_CHECK(near_to(popup().m_bottom, bounds.m_bottom, 0.7) && popup().height() > bounds.height() + 90.);
		rows = 3;
		close();
		// and below, also when there would be more room above by now
		bounds = open(s_rectf::from_edges(100, 330, 500, 440));
		rows = 6;
		stage.frame(2);
		FGUI_CHECK(popup().m_top == bounds.m_top && near_to(popup().m_bottom, 600., 0.7));
		rows = 3;
		close();

		bounds = open(s_rectf::from_edges(700, 100, 1000, 300)); // at the right edge
		FGUI_CHECK(near_to(bounds.m_right, 800., 0.7));
		close();

		// more than there is room for: it scrolls, and does not hide its button
		rows = 40;
		bounds = open(s_rectf::from_edges(100, 200, 500, 400));
		button = fixture.part(ui_part::button).m_bounds;
		FGUI_CHECK(near_to(bounds.m_top, button.m_bottom + 2., 0.7) && near_to(bounds.m_bottom, 600., 0.7) && fixture.count(ui_part::scroll_thumb) == 1);
		for (int i = 0; i < 39; ++i)
			fixture.key(VK_TAB);
		stage.frame(2);
		const auto last = stage.bounds_of(id_of({ "w", "a", 39 }));
		FGUI_CHECK(last.m_top > bounds.m_top && last.m_bottom < bounds.m_bottom);
		close();
		bounds = open(s_rectf::from_edges(100, 200, 500, 400));
		FGUI_CHECK(stage.bounds_of(id_of({ "w", "a", 0 })).m_top > bounds.m_top); // from its start again
		close();
		rows = 0;
		FGUI_CHECK(near_to(open(s_rectf::from_edges(100, 100, 500, 300)).width(), 96., 0.7));
		close();
		rows = 3;
		width = 300.f;
		FGUI_CHECK(near_to(open(s_rectf::from_edges(100, 100, 500, 300)).width(), 300.));
		close();
	}
}

// content that fits has no scroll bar and no room for one, and lies in the middle. in every frame that is seen
FGUI_TEST(ui_popup_fits) {
	enum kind { question, plain, menu, short_list, full_list, box, long_question, long_plain, long_menu, long_list, kinds };
	constexpr const char* names[] = { "question", "plain", "menu", "short list", "full list", "list box", "long question", "long plain", "long menu", "long list" };
	static_assert(std::size(names) == kinds);
	int bars[kinds]{}, insets[kinds]{}, checked = 0;

	for (const float scale : { 1.f, 1.25f, 1.5f, 1.75f, 2.f })
		for (const auto density : { ui_density::normal, ui_density::compact })
			for (const float bar : { 10.f, 20.f }) { // the second is wider than the padding
				s_stage stage(scale);
				auto& fixture = stage.m_fixture;
				auto& ui = stage.ui();
				auto style = ui.style();
				style.m_metrics = make_metrics(density);
				style.m_metrics.m_scrollbar = bar;
				ui.set_style(style);

				int now = plain, rows = 1, index = 0;
				std::vector<std::string> items;
				stage.m_draw = [&] {
					if (now == box) {
						ui.list_box("box", index, items, rows);
					} else if (now == short_list || now == full_list || now == long_list) {
						ui.combo("combo", {}, index, items);
					} else {
						if (ui.button("open", "Open").m_activated)
							ui.open_popup("p");
						s_ui_popup_desc desc;
						desc.m_modal = now == question || now == long_question;
						desc.m_width = now == question ? 280.f : 0.f;
						if (auto popup = ui.popup("p", desc)) {
							if (now == question)
								ui.label("Delete this preset?");
							for (int i = 0; i < rows; ++i)
								if (now == menu || now == long_menu)
									ui.menu_item(i, "An entry", { "Ctrl + E", false });
								else
									ui.button(i, "A button of some width");
						}
					}
				};
				const auto pixel = [&](float v) { return static_cast<int>(std::floor(v * scale + 0.5f + 1.f / 256.f)); };
				const auto look = [&] {
					const auto outside = now == box ? ui_part::list : ui_part::popup;
					if (!fixture.count(outside))
						return;
					const bool buttons = now == question || now == plain || now == long_question || now == long_plain;
					const auto part = buttons ? ui_part::button : ui_part::item;
					const auto outer = fixture.part(outside).m_bounds, inner = fixture.part(part, buttons ? 1 : 0).m_bounds;
					const auto last = fixture.part(part, fixture.count(part) - 1).m_bounds;
					const int left = pixel(inner.m_left) - pixel(outer.m_left), right = pixel(outer.m_right) - pixel(inner.m_right);
					const size_t thumbs = fixture.count(ui_part::scroll_thumb);
					++checked;
					if (now >= long_question) {
						bars[now] += thumbs != 1;
						// entries go on below the bar, their texts and everything else ends before the space that it lies in
						const float end = buttons ? inner.m_right : inner.m_right - (now == long_menu ? ui.metrics().m_panel_padding : text_inset);
						insets[now] += thumbs == 1 && end > fixture.part(ui_part::scroll_thumb).m_bounds.m_left + 0.01f;
						return;
					}
					bars[now] += thumbs != 0;
					// a row, or a button in the middle of its row, can lie between two pixels
					const int above = now == question ? 0 : pixel(inner.m_top) - pixel(outer.m_top), below = now == question ? 0 : pixel(outer.m_bottom) - pixel(last.m_bottom);
					insets[now] += left != right || std::abs(below - above) > 1;
				};

				for (const float top : { 100.f, 131.f, 177.f })
					for (now = 0; now < kinds; ++now)
						for (rows = now == question ? 2 : now >= long_question ? 40 : now == full_list ? 8 : 1; ; rows += 2) {
							items.assign(static_cast<size_t>(rows), "An entry");
							stage.m_bounds = s_rectf::from_edges(100.f, top, 500.f, top + 300.f);
							stage.frame(3);
							look();
							if (now != box) {
								stage.click(fixture.middle(now == short_list || now == full_list || now == long_list ? ui_part::field : ui_part::button));
								for (int i = 0; i < 4; ++i, stage.frame())
									look();
								FGUI_CHECK(stage.open() == 1);
								stage.press(VK_ESCAPE);
								stage.frame();
							}
							FGUI_CHECK(!stage.open() && ui.stats().m_problem_count == 0);
							if (now == question || now == full_list || now >= long_question || rows >= 5)
								break;
						}
			}
	int bad = 0;
	for (int i = 0; i < kinds; ++i) {
		if (bars[i] || insets[i])
			std::printf("%s: %d frames with a wrong scroll bar, %d with wrong insets\n", names[i], bars[i], insets[i]);
		bad += bars[i] + insets[i];
	}
	FGUI_CHECK(bad == 0 && checked > 1000);
}

// long texts end before the bar, and at the same place without one
FGUI_TEST(ui_bar_text) {
	enum kind { list, combo, menu, kinds };
	for (const float scale : { 1.f, 1.25f, 1.5f, 1.75f, 2.f })
		for (int now = 0; now < kinds; ++now) {
			s_stage stage(scale);
			auto& fixture = stage.m_fixture;
			auto& ui = stage.ui();
			int rows = 3, index = 1;
			std::vector<std::string> items;
			stage.m_draw = [&] {
				if (now == list) {
					ui.list_box("list", index, items, 5);
				} else if (now == combo) {
					ui.combo("combo", {}, index, items);
				} else {
					if (ui.button("open", "Open").m_activated)
						ui.open_popup("menu");
					s_ui_popup_desc desc;
					desc.m_width = 260.f;
					if (auto popup = ui.popup("menu", desc))
						for (int i = 0; i < rows; ++i)
							ui.menu_item(i, items[0], { "Ctrl + Shift + E", false });
				}
			};
			// right edges of the glyphs in the first entries
			const auto look = [&](int count) {
				rows = count;
				items.assign(static_cast<size_t>(count), "An entry whose text has far more letters than a list as narrow as this one has room for, so that it is cut");
				stage.settle();
				if (now != list) {
					stage.click(fixture.middle(now == combo ? ui_part::field : ui_part::button));
					stage.frame(3);
				}
				const auto bounds = fixture.part(now == list ? ui_part::list : ui_part::popup).m_bounds;
				std::vector<float> rights;
				for (const auto& shape : fixture.m_backend->m_list.instances)
					if (const s_pointf middle((shape.pos.x + shape.size.x * 0.5f) / scale, (shape.pos.y + shape.size.y * 0.5f) / scale); shape.shape_type == text_quad && bounds.contains(middle) && middle.m_y < bounds.m_top + 2.f * 28.f)
						rights.push_back(shape.pos.x + shape.size.x);
				const auto last = std::max_element(rights.begin(), rights.end());
				FGUI_CHECK(rights.size() > 40 && *last > (bounds.m_right - 30.f) * scale);
				if (fixture.count(ui_part::scroll_thumb)) {
					const auto space = fixture.part(ui_part::scroll_thumb).m_bounds;
					FGUI_CHECK(*last <= space.m_left * scale + 1.f && space.m_right <= bounds.m_right && space.width() >= 9.9);
				}
				if (now != list) {
					stage.press(VK_ESCAPE);
					stage.frame();
				}
				return rights;
			};
			const auto few = look(3);
			FGUI_CHECK(fixture.count(ui_part::scroll_thumb) == 0);
			const auto many = look(60);
			FGUI_CHECK(few == many);
		}
}

// the right button and the menu key (M18)
FGUI_TEST(ui_context) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	auto& ui = stage.ui();
	bool off = false;
	int contexts = 0, clicks = 0;
	bool above = false;
	stage.m_draw = [&] {
		bool context = false;
		const auto menu = [&] {
			s_ui_popup_desc desc;
			desc.m_at_pointer = true;
			if (auto popup = ui.popup("m", desc))
				ui.menu_item("i", "Item");
		};
		if (above)
			menu();
		{
			auto locked = ui.disabled(off);
			const auto result = ui.button("a", "A");
			context = result.m_context;
			clicks += result.m_activated;
		}
		contexts += context;
		if (context)
			ui.open_popup("m");
		if (!above)
			menu();
		ui.button("b", "B");
	};
	stage.settle();
	const auto a = fixture.middle(ui_part::button, 0), b = fixture.middle(ui_part::button, 1), side = at(a, 37.f, 5.f);
	const auto right = [&](s_pointf down, s_pointf up) {
		fixture.move(down);
		fixture.down(down, 1);
		stage.frame();
		fixture.move(up);
		fixture.up(up, 1);
		fixture.move(at(up, 60.f, 90.f)); // goes on in the same frame
		stage.frame(2);
	};
	for (int i = 0; i < 2; ++i, above = true) {
		contexts = 0;
		right(side, at(side, 4.f, 3.f));
		FGUI_CHECK(contexts == 1 && clicks == 0 && stage.open() == 1);
		stage.frame();
		const auto popup = fixture.part(ui_part::popup).m_bounds;
		FGUI_CHECK(popup.m_left == side.m_x + 4.f && popup.m_top == side.m_y + 3.f);
		FGUI_CHECK(fixture.part(ui_part::item).m_hover == 0.f); // no highlight yet

		// the press that closes it opens no other
		right(side, side);
		FGUI_CHECK(contexts == 1 && !stage.open());
		right(side, b); // dragged off
		FGUI_CHECK(contexts == 1 && !stage.open());
		right(b, side);
		FGUI_CHECK(contexts == 1);
		off = true;
		stage.frame();
		right(side, side);
		FGUI_CHECK(contexts == 1);
		off = false;
		stage.frame();

		// by the key: below the control
		stage.click(a);
		clicks = 0;
		FGUI_CHECK(stage.press(VK_APPS) && contexts == 2);
		stage.frame(2);
		const auto button = stage.bounds_of(id_of({ "w", "a" })), below = fixture.part(ui_part::popup).m_bounds;
		FGUI_CHECK(below.m_left == button.m_left && below.m_top == button.m_bottom + 2.f);
		stage.press(VK_ESCAPE);
		stage.frame();
	}
}

// one highlight, that follows whichever moved last
FGUI_TEST(ui_menu) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	auto& ui = stage.ui();
	auto& state = stage.state();
	std::string picked;
	bool ticked = true;
	stage.m_draw = [&] {
		if (ui.button("a", "A").m_activated)
			ui.open_popup("a");
		if (auto menu = ui.popup("a")) {
			const auto entry = [&](const char* name, const s_ui_menu_item_desc& desc = {}) {
				if (ui.menu_item(name, name, desc).m_activated)
					picked += name;
			};
			entry("one", { "Ctrl + O", false });
			{
				auto off = ui.disabled();
				entry("two");
			}
			entry("three", { {}, ticked });
			entry("four");
		}
	};
	stage.settle();
	const auto id = [](const char* name) { return id_of({ "w", "a", name }); };
	const auto lit = [&] {
		std::string result;
		for (size_t i = 0; i < 4; ++i)
			if (fixture.part(ui_part::item, i).m_hover > 0.f)
				result += static_cast<char>('1' + i);
		return result;
	};
	stage.press(VK_TAB);
	stage.press(VK_SPACE);
	stage.frame();
	const auto popup = fixture.part(ui_part::popup).m_bounds, first = fixture.part(ui_part::item, 0).m_bounds, last = fixture.part(ui_part::item, 3).m_bounds;
	FGUI_CHECK(near_to(first.m_top, popup.m_top + 2.) && near_to(last.m_bottom, popup.m_bottom - 2.) && near_to(first.m_left, popup.m_left + 2.) && near_to(first.m_right, popup.m_right - 2.));
	FGUI_CHECK(near_to(last.m_top - first.m_top, 3. * 28.) && fixture.part(ui_part::item, 2).m_selected && !fixture.part(ui_part::item, 3).m_selected);
	FGUI_CHECK(popup.width() > 100. && lit() == "1" && state.m_focus == id("one") && stage.shown(ui_part::focus));

	// down, past the one that is off, and round
	for (const char* expected : { "3", "4", "1" }) {
		FGUI_CHECK(stage.press(VK_DOWN) && lit() == expected);
		// the ring lies inside of the entry, and beside the bar of a ticked one
		const auto ring = fixture.part(ui_part::focus).m_bounds, entry = fixture.part(ui_part::item, static_cast<size_t>(*expected - '1')).m_bounds;
		FGUI_CHECK(near_to(ring.m_left - entry.m_left, *expected == '3' ? 7. : 2.) && near_to(entry.m_right - ring.m_right, 2.) && near_to(ring.m_top - entry.m_top, 2.));
	}
	for (const char* expected : { "4", "3" })
		FGUI_CHECK(stage.press(VK_UP) && lit() == expected);
	FGUI_CHECK(stage.press(VK_HOME) && lit() == "1" && stage.press(VK_END) && lit() == "4");
	FGUI_CHECK(stage.press(VK_TAB) && lit() == "4" && stage.press(VK_LEFT) == false);

	// held: it walks on
	stage.press(VK_HOME);
	fixture.key_down(VK_DOWN);
	fixture.key_down(VK_DOWN, 0, true);
	stage.frame();
	FGUI_CHECK(lit() == "4" && all_used(stage, 2));
	fixture.key_up(VK_DOWN);
	stage.frame();

	// the pointer, and then the keys while it rests there
	fixture.move(mid(first));
	stage.frame();
	FGUI_CHECK(lit() == "1" && stage.shown(ui_part::focus, 0));
	stage.frame();
	FGUI_CHECK(stage.press(VK_DOWN) && lit() == "3");
	stage.frame(2);
	FGUI_CHECK(lit() == "3");
	fixture.move(at(mid(first), 1.f));
	stage.frame();
	FGUI_CHECK(lit() == "1");
	fixture.move(fixture.middle(ui_part::item, 1)); // off
	stage.frame();
	FGUI_CHECK(lit().empty());

	stage.click(fixture.middle(ui_part::item, 1));
	FGUI_CHECK(picked.empty() && stage.open() == 1);
	stage.click(mid(last));
	FGUI_CHECK(picked == "four" && !stage.open() && state.m_focus == id_of({ "w", "a" }));

	// by the keyboard, all in one frame per step
	stage.press(VK_RETURN);
	fixture.key(VK_DOWN);
	fixture.key(VK_RETURN);
	stage.frame();
	FGUI_CHECK(picked == "fourthree" && !stage.open());
	// Enter that is still held opens nothing
	stage.press(VK_RETURN);
	fixture.key_down(VK_RETURN);
	stage.frame();
	fixture.key_down(VK_RETURN, 0, true);
	stage.frame();
	FGUI_CHECK(picked == "fourthreeone" && !stage.open() && ui.event_used(0));
	fixture.key_up(VK_RETURN);
	stage.frame();
	FGUI_CHECK(ui.stats().m_problem_count == 0);
}

FGUI_TEST(ui_toggle_radio) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	auto& ui = stage.ui();
	bool on = false, off = false;
	int index = 7;
	s_ui_trace toggle, radio;
	stage.m_draw = [&] {
		auto locked = ui.disabled(off);
		toggle.add(ui.toggle("t", "Toggle", on));
		radio.add(ui.radio("r", index, { "One", "Two", "Three" }));
	};
	stage.settle();
	FGUI_CHECK(index == 7 && radio.is(0, 0, 0) && stage.shown(ui_part::radio, 3));
	const auto knob = fixture.part(ui_part::toggle).m_bounds;
	FGUI_CHECK(knob.width() == 28. && knob.height() == 16. && knob.m_right == fixture.part(ui_part::radio).m_bounds.m_right);
	stage.click(at(mid(knob), -200.f)); // on its text
	FGUI_CHECK(on && toggle.is(1, 1, 0, 1) && fixture.part(ui_part::toggle).m_value == 1.f && stage.shown(ui_part::row_hover));
	fixture.click(mid(knob));
	fixture.click(mid(knob));
	stage.frame();
	FGUI_CHECK(on && toggle.is(1, 1, 0, 2));
	stage.press(VK_SPACE);
	FGUI_CHECK(!on && stage.shown(ui_part::focus) && fixture.part(ui_part::focus).m_value == 1.f);

	// one stop, and the keys start where nothing is chosen
	const auto value = [&](size_t i) { return fixture.part(ui_part::radio, i).m_value; };
	stage.press(VK_TAB);
	FGUI_CHECK(stage.state().m_focus == id_of({ "w", "r" }) && index == 7 && stage.shown(ui_part::focus));
	stage.press(VK_DOWN);
	FGUI_CHECK(index == 0 && radio.is(1, 1, 0) && value(0) == 1.f && value(1) == 0.f);
	stage.press(VK_UP);
	FGUI_CHECK(index == 2 && stage.press(VK_RIGHT) && index == 0 && stage.press(VK_END) && index == 2 && stage.press(VK_HOME) && index == 0);
	stage.press(VK_TAB);
	FGUI_CHECK(stage.state().m_focus == id_of({ "w", "t" }));

	const auto place = [&](size_t i) { return at(fixture.middle(ui_part::radio, i), -100.f); };
	radio = {};
	stage.click(place(1));
	FGUI_CHECK(index == 1 && radio.is(1, 1, 0, 1));
	stage.click(place(1));
	FGUI_CHECK(index == 1 && radio.is(1, 1, 0, 2));
	// let go over another one
	fixture.down(place(0));
	stage.frame();
	fixture.move(place(2));
	fixture.up(place(2));
	stage.frame();
	FGUI_CHECK(index == 1 && radio.is(1, 1, 0, 2));

	// aimed at the picture before a new scale
	fixture.click(place(0));
	FGUI_CHECK(fixture.m_renderer->set_dpi_scale(1.5f));
	stage.frame();
	FGUI_CHECK(index == 1);
	FGUI_CHECK(fixture.m_renderer->set_dpi_scale(1.f));
	stage.frame(2);
	fixture.click(place(2));
	off = true;
	stage.frame();
	FGUI_CHECK(index == 1 && !fixture.part(ui_part::radio).m_enabled);
}

FGUI_TEST(ui_list_box) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	auto& ui = stage.ui();
	auto& state = stage.state();
	std::vector<std::string> items;
	for (int i = 0; i < 50; ++i)
		items.push_back(std::string(1, static_cast<char>('a' + i % 10)) + std::to_string(i));
	items[45] = " blank";
	int index = 30;
	s_ui_trace trace;
	stage.m_draw = [&] {
		trace.add(ui.list_box("l", index, items, 5));
		ui.button("b", "B");
	};
	const auto chosen = [&] {
		for (const auto& paint : fixture.m_parts)
			if (paint.m_part == ui_part::item && paint.m_selected)
				return paint.m_bounds;
		return s_rectf{};
	};
	const auto inside = [&](const s_rectf& row) {
		const auto list = fixture.part(ui_part::list).m_bounds;
		return !row.empty() && row.m_top > list.m_top - 0.01f && row.m_bottom < list.m_bottom + 0.01f;
	};
	stage.frame();
	FGUI_CHECK(inside(chosen())); // from the first frame on
	stage.settle();
	const auto list = fixture.part(ui_part::list).m_bounds;
	FGUI_CHECK(near_to(list.height(), 5. * 28. + 4.) && fixture.count(ui_part::item) <= 6 && trace.is(0, 0, 0) && ui.stats().m_items < 5);
	FGUI_CHECK(near_to(chosen().m_left, list.m_left + 2.) && near_to(chosen().m_right, list.m_right - 2.) && fixture.count(ui_part::scroll_thumb) == 1);
	FGUI_CHECK(near_to(fixture.part(ui_part::scroll_thumb).m_bounds.m_left, chosen().m_right - text_inset));

	// as far from the button as that is from the next one
	FGUI_CHECK(near_to(fixture.part(ui_part::button).m_bounds.m_top - list.m_bottom, 8.) && near_to(list.m_top, stage.m_bounds.m_top + 40. + 12. + 2.));

	// into the list and out of it. arriving changes nothing, and moves nothing
	const auto top = chosen().m_top;
	stage.press(VK_TAB);
	FGUI_CHECK(state.m_focus == id_of({ "w", "l" }) && stage.shown(ui_part::focus) && chosen().m_top == top && index == 30);
	stage.press(VK_DOWN);
	FGUI_CHECK(index == 31 && trace.is(1, 1, 0) && inside(chosen()));
	fixture.key_down(VK_DOWN);
	for (int i = 0; i < 9; ++i)
		fixture.key_down(VK_DOWN, 0, true);
	fixture.key_up(VK_DOWN);
	stage.frame();
	FGUI_CHECK(index == 41 && inside(chosen()));
	stage.press(VK_NEXT);
	FGUI_CHECK(index == 45 && stage.press(VK_END) && index == 49 && inside(chosen()) && stage.press(VK_DOWN) && index == 49);
	stage.press(VK_HOME);
	FGUI_CHECK(index == 0 && inside(chosen()) && stage.press(VK_UP) && index == 0 && stage.press(VK_PRIOR) && index == 0);

	// letters go round, and Space is none
	const auto type = [&](char32_t c) {
		s_input_event event;
		event.m_type = input_event_type::text;
		event.m_codepoint = c;
		fixture.m_input.push(event);
		stage.frame();
		return ui.event_used(0);
	};
	FGUI_CHECK(type('C') && index == 2 && type('c') && index == 12 && inside(chosen()) && type('b') && index == 21);
	FGUI_CHECK(type('z') && index == 21 && type(' ') && index == 21);
	FGUI_CHECK(!stage.press(VK_LEFT) && index == 21);

	// a click takes what is seen there. the wheel in the same frame came too late for that picture
	stage.press(VK_HOME);
	const auto row = [&](int i) { return s_pointf(list.m_left + 40.f, list.m_top + 2.f + 28.f * (static_cast<float>(i) + 0.5f)); };
	stage.click(row(3));
	FGUI_CHECK(index == 3);
	fixture.wheel(row(1), -1.f);
	fixture.click(row(1));
	stage.frame();
	FGUI_CHECK(index == 1);
	stage.frame();
	fixture.wheel(row(0), 0.f);
	stage.frame();
	const float scrolled = state.find(piece_id(id_of({ "w", "l" }), ui_piece::body))->m_values[0];
	stage.click(row(2));
	FGUI_CHECK(index == static_cast<int>((scrolled + 70.f) / 28.f));
	// let go over another row, and beside the list
	const int before = index;
	for (const auto& place : { row(4), s_pointf(list.m_left + 40.f, list.m_bottom + 40.f) }) {
		fixture.down(row(1));
		stage.frame();
		fixture.up(place);
		stage.frame();
		FGUI_CHECK(index == before);
	}
	// the thumb is no row
	const auto thumb = fixture.middle(ui_part::scroll_thumb);
	fixture.down(thumb);
	fixture.move(at(thumb, 0.f, 30.f));
	fixture.up(at(thumb, 0.f, 30.f));
	stage.frame();
	FGUI_CHECK(index == before && state.find(piece_id(id_of({ "w", "l" }), ui_piece::body))->m_values[0] > scrolled + 100.f);

	// outside of the items: nothing is chosen, and it stays so
	for (const int wrong : { -1, 50, 1000 }) {
		index = wrong;
		stage.frame(2);
		FGUI_CHECK(index == wrong && chosen().empty());
	}
	stage.click(mid(fixture.part(ui_part::button).m_bounds));
	stage.press(VK_TAB, modifier_shift);
	stage.press(VK_DOWN);
	FGUI_CHECK(index == 0);
	items.clear();
	stage.frame();
	stage.press(VK_DOWN);
	stage.click(row(0));
	FGUI_CHECK(index == 0 && stage.shown(ui_part::item, 0));

	// a second one with the same key is drawn and does nothing
	items = { "a", "b" };
	int second = 0;
	stage.m_draw = [&] {
		ui.list_box("l", index, items, 2);
		ui.list_box("l", second, items, 2);
	};
	stage.frame(2);
	FGUI_CHECK(ui.stats().m_problem_count == 1 && ui.problem(0).m_problem == ui_problem::duplicate_id && stage.shown(ui_part::item, 4));
	stage.click(fixture.middle(ui_part::item, 3));
	FGUI_CHECK(second == 0 && index == 0);
	stage.click(fixture.middle(ui_part::item, 0));
	FGUI_CHECK(stage.press(VK_DOWN) && index == 1 && second == 0);
}

namespace {
	double alternating(int edge) {
		return 42.25 * (edge / 2) + (edge % 2 ? 17.25 : 0.);
	}

	struct s_rows {
		static constexpr uint64_t base = 0x9000000000000000ull;
		int m_count = 1000000, m_inserted = 0;
		bool m_reverse = false, m_duplicate = false, m_swap = false, m_bad_find = false, m_first_match = false;
		int m_keys = 0, m_finds = 0, m_cells = 0, m_first = -1, m_last = -1;
		std::function<double(int)> m_offset;
		int m_offsets = 0;
		char m_buffer[32]{};
		uint64_t m_selected = 0;
		s_ui_table_column m_columns[2]{ { "Name", 0.f, ui_align::start, true }, { "Bytes", 82.f, ui_align::end, true } };
		s_ui_table_desc m_desc{ m_columns, 2, 5 };
		s_ui_table_result m_result;

		int swap_rows(int index) const { return m_swap && (index == 1 || index == 2) ? 3 - index : index; }
		uint64_t key(int index) const {
			FGUI_CHECK(index >= 0 && index < m_count);
			if (m_duplicate && index == 2)
				index = 1;
			return base + (m_reverse ? m_count - 1 - index : swap_rows(index)) - m_inserted;
		}
		int find(uint64_t key) const {
			if (m_bad_find)
				return m_count;
			const uint64_t index = key + m_inserted - base;
			if (index >= static_cast<uint64_t>(m_count) || (m_duplicate && !m_first_match && index == 1))
				return -1;
			return m_reverse ? m_count - 1 - static_cast<int>(index) : swap_rows(static_cast<int>(index));
		}
		void draw(c_ui_context& ui) {
			m_keys = m_finds = m_cells = 0;
			m_first = m_last = -1;
			s_ui_table_source source{ m_count, this };
			source.m_key = [](void* user, int index) {
				auto& rows = *static_cast<s_rows*>(user);
				++rows.m_keys;
				return rows.key(index);
			};
			source.m_find = [](void* user, uint64_t key) {
				auto& rows = *static_cast<s_rows*>(user);
				++rows.m_finds;
				return rows.find(key);
			};
			source.m_cell = [](void* user, int index, int column) -> std::string_view {
				auto& rows = *static_cast<s_rows*>(user);
				FGUI_CHECK(index >= 0 && index < rows.m_count && column >= 0 && column < 2);
				if (!rows.m_cells++)
					rows.m_first = index;
				rows.m_last = index;
				std::snprintf(rows.m_buffer, sizeof(rows.m_buffer), column ? "%d" : "Report %d", index);
				return rows.m_buffer;
			};
			m_offsets = 0;
			if (m_offset)
				source.m_row_offset = [](void* user, int edge) {
					auto& rows = *static_cast<s_rows*>(user);
					FGUI_CHECK(edge >= 0 && edge <= rows.m_count && ++rows.m_offsets <= 256);
					return rows.m_offset(edge);
				};
			m_result = ui.table("files", m_selected, source, m_desc);
		}
	};
}

FGUI_TEST(ui_table_variable_pixel) {
	s_stage stage(1.5f);
	s_rows rows;
	const int last = rows.m_count - 5;
	rows.m_offset = [last](int edge) {
		// repeat the same near-half-pixel edges at both ends of a long scroll
		constexpr double edges[]{ 0., 2.3307292, 2.9973960, 3.6640628, 4.3307296, 140. };
		if (edge <= 5)
			return edges[edge];
		const double base = 140. + 32. * ((std::min)(edge, last) - 5);
		return edge < last ? base : base + edges[edge - last];
	};
	stage.m_draw = [&] { rows.draw(stage.ui()); };
	stage.settle();
	const auto check = [&](int first) {
		FGUI_CHECK(!stage.ui().stats().m_problem_count && rows.m_first == first && rows.m_cells == 10);
		const auto view = stage.bounds_of(id_of({ "w", "files" }));
		for (int i = 1; i <= 3; ++i) {
			const auto row = stage.m_fixture.part(ui_part::item, 2 + i).m_bounds;
			FGUI_CHECK(near_to((row.m_top - view.m_top) * 1.5, 3 + i));
			FGUI_CHECK(near_to((row.m_bottom - view.m_top) * 1.5, 4 + i));
		}
	};
	check(0);
	stage.click(stage.m_fixture.middle(ui_part::item, 6));
	FGUI_CHECK(stage.press(VK_END) && rows.m_selected == rows.key(rows.m_count - 1));
	check(last);
}

FGUI_TEST(ui_table_variable_reference) {
	s_stage stage(1.25f);
	s_rows rows;
	rows.m_count = 10003;
	rows.m_offset = alternating;
	stage.m_draw = [&] { rows.draw(stage.ui()); };
	stage.settle();
	auto& fixture = stage.m_fixture;
	const auto view = stage.bounds_of(id_of({ "w", "files" }));
	FGUI_CHECK(rows.m_first == 0 && rows.m_last == 6 && rows.m_cells == 14 && rows.m_keys >= 8);
	double offset = 0.;
	for (float notches : { 0.f, -1.f, -0.125f, -117.f, 15.f, -3000.f, 0.5f, 4000.f }) {
		fixture.wheel(mid(view), notches);
		stage.frame();
		offset = std::clamp(offset - 96. * notches, 0., alternating(rows.m_count) - 140.);
		const auto pixel = [&](int edge) { return std::floor((alternating(edge) - offset) * 1.25 + 0.5 + 1. / 256.); };
		int count = 0;
		for (int i = 0; i < rows.m_count; ++i) {
			if (pixel(i + 1) <= 0. || pixel(i) >= 175.)
				continue;
			FGUI_CHECK(rows.m_first + count == i);
			const auto row = fixture.part(ui_part::item, 2 + count).m_bounds;
			FGUI_CHECK(near_to((row.m_top - view.m_top) * 1.25, pixel(i)) && near_to((row.m_bottom - view.m_top) * 1.25, pixel(i + 1)));
			++count;
		}
		FGUI_CHECK(count > 0 && rows.m_cells == 2 * count && stage.shown(ui_part::item, count + 2));
		FGUI_CHECK(!stage.ui().stats().m_problem_count);
	}
	const auto second = fixture.part(ui_part::item, 3).m_bounds;
	stage.click({ mid(second).m_x, second.m_top - 0.8f });
	FGUI_CHECK(rows.m_selected == rows.key(0) && rows.m_result.m_activated);
	stage.click({ mid(second).m_x, second.m_top });
	FGUI_CHECK(rows.m_selected == rows.key(1) && rows.m_result.m_committed);
	fixture.down(mid(second));
	rows.m_offset = [](int edge) { return edge ? alternating(edge) + 25. : 0.; };
	stage.frame();
	fixture.up(mid(second));
	stage.frame();
	FGUI_CHECK(!rows.m_result.m_activated && rows.m_selected == rows.key(1));
	fixture.down(mid(second), 1);
	fixture.up(mid(second), 1);
	stage.frame();
	FGUI_CHECK(rows.m_result.m_context && rows.m_selected == rows.key(0));
	const auto pressed = rows.key(1);
	fixture.down(fixture.middle(ui_part::item, 3));
	rows.m_swap = true;
	stage.frame();
	fixture.up(fixture.middle(ui_part::item, 4));
	stage.frame();
	FGUI_CHECK(rows.m_result.m_activated && rows.m_selected == pressed && rows.find(pressed) == 2);
}

FGUI_TEST(ui_table_variable_anchor) {
	s_stage stage;
	s_rows rows;
	rows.m_count = 300;
	rows.m_offset = alternating;
	stage.m_draw = [&] { rows.draw(stage.ui()); };
	stage.settle();
	auto& fixture = stage.m_fixture;
	fixture.wheel(fixture.middle(ui_part::list), -1.f);
	stage.frame();
	const auto anchor = rows.key(4);
	const auto inset = [&] { return fixture.part(ui_part::item).m_bounds.m_bottom - fixture.part(ui_part::item, 2).m_bounds.m_top; };
	FGUI_CHECK(rows.m_first == 4 && near_to(inset(), 11.)); // 11.5 units hidden out of 17.25
	rows.m_inserted = 3;
	rows.m_count += 3;
	stage.frame();
	FGUI_CHECK(rows.m_first == 7 && rows.key(rows.m_first) == anchor && near_to(inset(), 17.));
	rows.m_offset = [](int edge) { return alternating(edge) + (edge ? 30. : 0.) + (edge > 7 ? 9.5 : 0.); };
	stage.frame(3);
	FGUI_CHECK(rows.m_first == 7 && near_to(inset(), 23.));
	rows.m_reverse = true;
	stage.frame();
	FGUI_CHECK(rows.m_first == rows.find(anchor) && near_to(inset(), 17.));
	rows.m_reverse = false;
	rows.m_inserted = 0;
	rows.m_count -= 3;
	stage.frame();
	FGUI_CHECK(rows.m_first == 4 && near_to(inset(), 11.));
	rows.m_selected = anchor;
	rows.m_inserted = -5;
	rows.m_count -= 5;
	stage.frame();
	FGUI_CHECK(rows.m_first == 4 && rows.m_selected == anchor && !rows.m_result.m_committed && !stage.ui().stats().m_problem_count);
	rows.m_count = 0;
	stage.frame();
	FGUI_CHECK(!rows.m_cells && !rows.m_offsets && !rows.m_keys && stage.shown(ui_part::scroll_thumb, 0));
	rows.m_count = 100;
	stage.frame();
	FGUI_CHECK(rows.m_first == 0 && near_to(inset(), 0.));
}

FGUI_TEST(ui_table_variable_million) {
	s_stage stage;
	s_rows rows;
	rows.m_offset = alternating;
	rows.m_selected = rows.key(999998);
	stage.m_draw = [&] { rows.draw(stage.ui()); };
	stage.settle();
	const auto entries = stage.ui().stats().m_entries;
	const auto bounded = [&] {
		FGUI_CHECK(rows.m_offsets > 0 && rows.m_offsets <= 128 && rows.m_keys <= 16 && rows.m_finds <= 16 && rows.m_cells <= 16);
		FGUI_CHECK(stage.ui().stats().m_entries == entries && !stage.ui().stats().m_problem_count);
	};
	FGUI_CHECK(rows.m_last == 999998 && stage.press(VK_TAB) && stage.press(VK_TAB) && stage.press(VK_TAB));
	FGUI_CHECK(stage.press(VK_HOME) && rows.m_selected == rows.key(0) && rows.m_first == 0);
	bounded();
	FGUI_CHECK(stage.press(VK_NEXT) && rows.m_selected == rows.key(5));
	bounded();
	FGUI_CHECK(stage.press(VK_PRIOR) && rows.m_selected == rows.key(0));
	FGUI_CHECK(stage.press(VK_END) && rows.m_selected == rows.key(999999) && rows.m_last == 999999);
	bounded();
	auto& fixture = stage.m_fixture;
	fixture.wheel(fixture.middle(ui_part::list), 400.f);
	stage.frame();
	FGUI_CHECK(rows.m_last < 999998 && rows.m_result.m_focused);
	FGUI_CHECK(stage.press(VK_UP) && rows.m_selected == rows.key(999998) && rows.m_last == 999998);
	bounded();
	rows.m_count = INT_MAX;
	FGUI_CHECK(stage.press(VK_END) && rows.m_last == INT_MAX - 1 && rows.m_selected == rows.key(INT_MAX - 1));
	bounded();
	stage.click(fixture.middle(ui_part::item, 3));
	FGUI_CHECK(rows.m_result.m_activated && rows.m_selected == rows.key(rows.m_first + 1));
	rows.m_offset = [](int edge) { return 240. * edge; };
	FGUI_CHECK(stage.press(VK_HOME) && rows.m_first == 0 && rows.m_last == 0);
	FGUI_CHECK(stage.press(VK_NEXT) && rows.m_selected == rows.key(1) && rows.m_first == 1 && rows.m_last == 1);
	FGUI_CHECK(stage.press(VK_PRIOR) && rows.m_selected == rows.key(0));
}

FGUI_TEST(ui_table_variable_nested) {
	s_stage stage;
	s_rows rows;
	rows.m_count = 10;
	rows.m_offset = alternating;
	stage.m_draw = [&] {
		if (auto area = stage.ui().scroll_area("outer", 112.f)) {
			rows.draw(stage.ui());
			stage.ui().space(400.f);
		}
	};
	stage.settle();
	FGUI_CHECK(rows.m_first == 0 && rows.m_last == 3 && rows.m_cells == 8);
	const auto body = stage.bounds_of(id_of({ "w", "outer", "files" }));
	stage.click({ mid(body).m_x, body.m_bottom - 10.f });
	FGUI_CHECK(!rows.m_selected && !rows.m_result.m_activated);
	auto& fixture = stage.m_fixture;
	const auto outer = [&] { return stage.state().find(scope_hash("outer", scope_hash("w", 0)))->m_values[0]; };
	fixture.wheel(fixture.middle(ui_part::item, 3), -1.f);
	stage.frame();
	FGUI_CHECK(near_to(outer(), 24.75) && rows.m_first == 3 && rows.m_last < 9);
	stage.click(fixture.middle(ui_part::item, fixture.count(ui_part::item) - 2));
	FGUI_CHECK(stage.press(VK_END) && rows.m_selected == rows.key(9));
	stage.frame();
	FGUI_CHECK(rows.m_last == 9 && outer() > 24.75);
	FGUI_CHECK(stage.press(VK_HOME) && rows.m_selected == rows.key(0));
	stage.frame();
	FGUI_CHECK(rows.m_first == 0 && !stage.ui().stats().m_problem_count);
}

FGUI_TEST(ui_combined_table) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	s_rows rows;
	rows.m_count = 40;
	rows.m_offset = alternating;
	stage.m_draw = [&] {
		if (auto area = stage.ui().scroll_area("outer", 112.f)) {
			rows.draw(stage.ui());
			stage.ui().space(200.f);
		}
	};
	stage.settle();
	const auto selected = rows.key(2);
	stage.click(fixture.middle(ui_part::item, 4));
	FGUI_CHECK(rows.m_selected == selected && rows.m_result.m_committed);
	fixture.wheel(fixture.middle(ui_part::item, 3), -2.f);
	stage.frame();
	FGUI_CHECK(rows.m_first == 9 && rows.m_result.m_focused);
	const auto anchor = rows.key(rows.m_first);

	// the selected key and the top key move independently of the parent clip
	rows.m_reverse = true;
	rows.m_offset = [](int edge) { return 1.5 * alternating(edge); };
	rows.m_desc.m_visible_rows = 4;
	stage.frame();
	FGUI_CHECK(rows.m_first == rows.find(anchor) && rows.m_last < rows.find(selected));
	FGUI_CHECK(rows.m_result.m_focused && rows.m_selected == selected && !rows.m_result.m_changed && !rows.m_result.m_committed);
	const int next = rows.find(selected) + 1;
	const auto body = id_of({ "w", "outer", "files" });
	const float top = stage.bounds_of(body).m_top;
	FGUI_CHECK(stage.press(VK_DOWN) && rows.m_result.m_committed && rows.m_selected == rows.key(next));
	stage.frame();
	FGUI_CHECK(stage.bounds_of(body).m_top < top && rows.m_last == next && rows.m_result.m_focused && !rows.m_result.m_committed);
	const auto row = fixture.part(ui_part::item, fixture.count(ui_part::item) - 1);
	FGUI_CHECK(row.m_selected);
	stage.click(mid(row.m_bounds));
	FGUI_CHECK(rows.m_result.m_activated && rows.m_selected == rows.key(next) && !stage.ui().stats().m_problem_count);
}

FGUI_TEST(ui_table_variable_dense) {
	s_stage stage;
	s_rows rows;
	rows.m_offset = [](int edge) { return edge * 2.; };
	stage.m_draw = [&] { rows.draw(stage.ui()); };
	stage.settle();
	auto& fixture = stage.m_fixture;
	FGUI_CHECK(rows.m_first == 0 && rows.m_last == 69 && rows.m_cells == 140);
	FGUI_CHECK(stage.state().m_last_table_hits.size() == 70);
	stage.click(fixture.middle(ui_part::item, 71));
	FGUI_CHECK(rows.m_selected == rows.key(69) && rows.m_result.m_activated);
	for (int i = 0; i < 8; ++i) {
		fixture.wheel(fixture.middle(ui_part::list), -1.f / 384.f);
		stage.frame();
	}
	FGUI_CHECK(rows.m_first == 1 && rows.m_last == 70 && stage.state().m_last_table_hits.size() == 70);
	rows.m_offset = {};
	stage.frame();
	FGUI_CHECK(rows.m_first == 1 && rows.m_last == 5 && !rows.m_offsets && stage.state().m_last_table_hits.empty());
	rows.m_offset = alternating;
	stage.frame();
	FGUI_CHECK(rows.m_first == 1 && rows.m_selected == rows.key(69));
	rows.m_count = 2;
	stage.frame();
	stage.click(fixture.middle(ui_part::list));
	FGUI_CHECK(rows.m_first == 0 && rows.m_last == 1 && !rows.m_result.m_activated && !stage.ui().stats().m_problem_count);
}

FGUI_TEST(ui_table_variable_invalid) {
	s_stage stage;
	s_rows rows;
	rows.m_count = 100;
	rows.m_selected = rows.key(0);
	rows.m_offset = alternating;
	stage.m_draw = [&] { rows.draw(stage.ui()); };
	stage.settle();
	const auto second = stage.m_fixture.middle(ui_part::item, 3);
	for (int edge : { 0, 2, 8, 50, 100 }) {
		for (double value : { -1., (std::numeric_limits<double>::infinity)(), (std::numeric_limits<double>::quiet_NaN)(), 1.e80, alternating(edge ? edge - 1 : 1) }) {
			rows.m_offset = [=](int i) { return i == edge ? value : alternating(i); };
			stage.click(second);
			FGUI_CHECK(stage.ui().stats().m_problem_count && stage.ui().problem(0).m_problem == ui_problem::bad_table);
			FGUI_CHECK(!rows.m_cells && !rows.m_result.m_activated && !rows.m_result.m_changed && rows.m_selected == rows.key(0));
			rows.m_offset = alternating;
			stage.click(second);
			FGUI_CHECK(!stage.ui().stats().m_problem_count && !rows.m_result.m_activated && rows.m_selected == rows.key(0) && rows.m_first == 0);
		}
	}
}

FGUI_TEST(ui_table_million) {
	s_stage stage;
	s_rows rows;
	stage.m_draw = [&] { rows.draw(stage.ui()); };
	stage.settle();
	FGUI_CHECK(rows.m_first == 0 && rows.m_last == 4 && rows.m_cells == 10 && rows.m_keys <= 10 && rows.m_finds <= 10);
	const auto entries = stage.ui().stats().m_entries;
	std::printf("table first: %d keys, %d finds, %d cells, %u entries\n", rows.m_keys, rows.m_finds, rows.m_cells, entries);
	FGUI_CHECK(stage.press(VK_TAB) && stage.press(VK_TAB) && stage.press(VK_TAB) && rows.m_result.m_focused);
	FGUI_CHECK(stage.press(VK_END) && rows.m_selected == rows.key(rows.m_count - 1) && rows.m_result.m_committed);
	FGUI_CHECK(rows.m_first == rows.m_count - 5 && rows.m_last == rows.m_count - 1 && rows.m_cells == 10 && rows.m_keys <= 12);
	FGUI_CHECK(stage.press(VK_PRIOR) && rows.m_selected == rows.key(rows.m_count - 5));
	FGUI_CHECK(stage.press(VK_UP) && rows.m_first == rows.m_count - 6 && rows.m_selected == rows.key(rows.m_first));
	FGUI_CHECK(stage.press(VK_NEXT) && stage.press(VK_DOWN) && stage.press(VK_RETURN) && rows.m_result.m_activated && !rows.m_result.m_changed);
	stage.frame(3);
	FGUI_CHECK(stage.ui().stats().m_entries == entries && stage.ui().stats().m_measured == 0 && stage.ui().output().m_redraw_after < 0.f);
	std::printf("table end: %d keys, %d finds, %d cells, %u entries\n", rows.m_keys, rows.m_finds, rows.m_cells, entries);
	FGUI_CHECK(stage.press(VK_HOME) && rows.m_selected == rows.key(0));
	rows.m_count = INT_MAX;
	FGUI_CHECK(stage.press(VK_END) && rows.m_selected == rows.key(INT_MAX - 1) && rows.m_first == INT_MAX - 5);
	FGUI_CHECK(stage.press(VK_UP) && rows.m_selected == rows.key(INT_MAX - 2));
}

FGUI_TEST(ui_table_anchor) {
	{
		s_stage stage(1.25f);
		s_rows rows;
		rows.m_count = 200;
		stage.m_draw = [&] {
			auto height = stage.ui().override_metric(&s_ui_metrics::m_item, 27.2f);
			rows.draw(stage.ui());
		};
		stage.settle();
		auto& fixture = stage.m_fixture;
		fixture.wheel(fixture.middle(ui_part::list), -17.f); // 2040 pixels, exactly 60 rows
		stage.frame();
		FGUI_CHECK(rows.m_first == 60);
		const auto key = rows.key(rows.m_first);
		const auto top = fixture.part(ui_part::item, 2).m_bounds.m_top;
		rows.m_reverse = true;
		stage.frame();
		FGUI_CHECK(rows.m_first == 139 && rows.key(rows.m_first) == key);
		FGUI_CHECK(near_to(fixture.part(ui_part::item, 2).m_bounds.m_top, top));
	}
	s_stage stage;
	s_rows rows;
	stage.m_draw = [&] { rows.draw(stage.ui()); };
	stage.settle();
	auto& fixture = stage.m_fixture;
	stage.click(fixture.middle(ui_part::item, 4)); // two headers, third row
	FGUI_CHECK(rows.m_selected == rows.key(2) && rows.m_result.m_activated);
	fixture.wheel(fixture.middle(ui_part::list), -1.f);
	stage.frame();
	FGUI_CHECK(rows.m_first == 3 && rows.m_last == 8 && rows.m_cells == 12);
	const auto top = fixture.part(ui_part::item, 2).m_bounds.m_top;
	const auto anchor = rows.key(3), selected = rows.m_selected;
	rows.m_inserted = 7;
	rows.m_count += 7;
	stage.frame();
	FGUI_CHECK(rows.m_first == 10 && near_to(fixture.part(ui_part::item, 2).m_bounds.m_top, top));
	rows.m_reverse = true;
	stage.frame();
	FGUI_CHECK(rows.m_first == rows.find(anchor) && rows.m_selected == selected && !rows.m_result.m_changed);
	FGUI_CHECK(stage.press(VK_DOWN) && rows.m_selected == selected - 1);
	FGUI_CHECK(rows.m_first == rows.find(anchor) && rows.m_first + 2 == rows.find(rows.m_selected) && fixture.part(ui_part::item, 4).m_selected);
	rows.m_reverse = false;
	rows.m_count = 8; // anchor and selection gone
	stage.frame();
	FGUI_CHECK(rows.m_last == 7 && rows.m_selected == selected - 1 && !rows.m_result.m_committed);
	FGUI_CHECK(stage.press(VK_DOWN) && rows.m_selected == rows.key(0) && rows.m_first == 0);
	rows.m_count = 0;
	stage.frame();
	FGUI_CHECK(!rows.m_keys && !rows.m_cells && !rows.m_finds && stage.press(VK_END) && !rows.m_result.m_changed);
	FGUI_CHECK(stage.shown(ui_part::scroll_thumb, 0) && !stage.ui().stats().m_problem_count);
}

FGUI_TEST(ui_table_keys) {
	for (const bool delayed : { false, true }) {
		s_stage stage;
		s_rows rows;
		stage.m_draw = [&] { rows.draw(stage.ui()); };
		stage.settle();
		auto& fixture = stage.m_fixture;
		if (delayed)
			fixture.click(fixture.middle(ui_part::item, 2));
		fixture.click(fixture.middle(ui_part::item, 3));
		if (delayed) {
			stage.frame();
			FGUI_CHECK(rows.m_selected == rows.key(0) && !stage.state().m_delayed.empty());
		}
		s_ui_result result;
		stage.m_draw = [&] { result = stage.ui().button("files", "Replace"); };
		stage.frame();
		FGUI_CHECK(!result.m_activated && !result.m_context);
		stage.click(fixture.middle(ui_part::button));
		FGUI_CHECK(result.m_activated);
	}
	{
		s_stage stage;
		s_rows rows;
		stage.m_draw = [&] { rows.draw(stage.ui()); };
		stage.settle();
		stage.m_fixture.click(stage.m_fixture.middle(ui_part::item, 3));
		int choice = 0;
		stage.m_draw = [&] { stage.ui().list_box("files", choice, { "A", "B", "C" }, 3); };
		stage.frame();
		FGUI_CHECK(choice == 0);
		stage.click(stage.m_fixture.middle(ui_part::item, 1));
		FGUI_CHECK(choice == 1);
	}
	s_stage stage;
	s_rows rows;
	stage.m_draw = [&] { rows.draw(stage.ui()); };
	stage.settle();
	auto& fixture = stage.m_fixture;
	const auto second = fixture.middle(ui_part::item, 3), third = fixture.middle(ui_part::item, 4);
	fixture.down(second);
	rows.m_swap = true;
	stage.frame();
	fixture.up(second);
	stage.frame();
	FGUI_CHECK(!rows.m_selected && !rows.m_result.m_activated);
	fixture.down(second);
	rows.m_swap = false;
	stage.frame();
	fixture.up(third); // release on the same key at its new place
	stage.frame();
	FGUI_CHECK(rows.m_selected == rows.key(2) && rows.m_result.m_committed);
	fixture.click(second);
	fixture.click(third);
	stage.frame();
	FGUI_CHECK(rows.m_selected == rows.key(1));
	rows.m_swap = true;
	stage.frame();
	FGUI_CHECK(rows.m_selected == rows.key(1) && rows.m_result.m_activated);
	rows.m_swap = false;
	rows.m_duplicate = true;
	stage.frame();
	FGUI_CHECK(stage.ui().stats().m_problem_count && stage.ui().problem(0).m_problem == ui_problem::bad_table);
	stage.click(second);
	FGUI_CHECK(!rows.m_result.m_activated && !rows.m_result.m_changed);
	rows.m_first_match = true; // even a broken inverse cannot make a visible duplicate safe
	stage.frame();
	stage.click(second);
	FGUI_CHECK(!rows.m_result.m_activated && !rows.m_result.m_changed);
	rows.m_duplicate = false;
	rows.m_bad_find = true;
	stage.frame();
	FGUI_CHECK(stage.ui().stats().m_problem_count && !rows.m_result.m_changed);
	rows.m_bad_find = false;
	rows.m_desc.m_columns = nullptr;
	stage.frame();
	FGUI_CHECK(!rows.m_cells && stage.ui().problem(0).m_problem == ui_problem::bad_table);
}

FGUI_TEST(ui_table_headers) {
	{
		s_stage stage;
		s_ui_item item;
		s_ui_result result;
		stage.m_draw = [&] {
			item = stage.ui().item("custom", ui_role::table);
			result = stage.ui().button_behavior(item);
		};
		stage.settle();
		stage.click(mid(item.m_bounds));
		FGUI_CHECK(result.m_activated && result.m_focused);
		FGUI_CHECK(stage.press(VK_RETURN) && result.m_activated);
	}
	for (const auto scale : { 1.25f, 2.f }) {
		s_stage stage(scale);
		s_rows rows;
		bool disabled = false, show = false;
		stage.m_bounds.m_right = 340.f;
		auto& fixture = stage.m_fixture;
		auto& ui = stage.ui();
		stage.m_draw = [&] {
			if (std::exchange(show, false))
				ui.open_popup("dialog");
			if (auto dialog = ui.popup("dialog", modal()))
				ui.button("x", "OK");
			auto off = ui.disabled(disabled);
			rows.draw(ui);
		};
		stage.settle();
		FGUI_CHECK(stage.shown(ui_part::item, 7));
		const auto a = fixture.part(ui_part::item).m_bounds, b = fixture.part(ui_part::item, 1).m_bounds;
		FGUI_CHECK(a.m_right == b.m_left && near_to(b.width(), 82., 0.5) && a.m_left == fixture.part(ui_part::item, 2).m_bounds.m_left);
		stage.click(mid(b));
		FGUI_CHECK(rows.m_result.m_request.m_column == 1 && !rows.m_result.m_request.m_descending && rows.m_desc.m_sort.m_column == -1);
		rows.m_desc.m_sort = rows.m_result.m_request;
		FGUI_CHECK(stage.press(VK_SPACE) && rows.m_result.m_request.m_column == 1 && rows.m_result.m_request.m_descending && !rows.m_selected);
		FGUI_CHECK(fixture.part(ui_part::sort_mark).m_value == 0.f && fixture.part(ui_part::sort_mark).m_bounds.m_left >= b.m_left);
		rows.m_desc.m_sort = rows.m_result.m_request;
		stage.frame();
		FGUI_CHECK(fixture.part(ui_part::sort_mark).m_value == 1.f);
		const auto point = fixture.middle(ui_part::item, 4);
		stage.click(point);
		FGUI_CHECK(rows.m_selected == rows.key(2) && rows.m_result.m_committed);
		rows.m_selected = 0;
		fixture.down(point);
		stage.frame();
		disabled = true;
		fixture.wheel(point, -1.f);
		stage.frame();
		fixture.up(point);
		fixture.wheel(point, -1.f);
		fixture.click(mid(a));
		stage.frame();
		FGUI_CHECK(rows.m_first == 0 && !rows.m_selected && rows.m_result.m_request.m_column < 0);
		disabled = false;
		stage.frame();
		fixture.wheel(point, -1.f);
		fixture.click(point);
		show = true;
		stage.frame(3);
		fixture.click(mid(a));
		fixture.wheel(point, -1.f);
		stage.frame();
		FGUI_CHECK(!rows.m_selected && rows.m_first == 0 && rows.m_result.m_request.m_column < 0 && stage.open());
		FGUI_CHECK(!ui.stats().m_problem_count);
	}
}

FGUI_TEST(ui_table_reference) {
	s_stage stage(1.25f);
	s_rows rows;
	rows.m_count = 10003;
	float pitch = 29.f;
	stage.m_draw = [&] {
		auto height = stage.ui().override_metric(&s_ui_metrics::m_item, pitch);
		rows.draw(stage.ui());
	};
	stage.settle();
	auto& fixture = stage.m_fixture;
	int offset = 0;
	for (int notches : { 0, -1, -43, 17, -1200, 1, 4000 }) {
		fixture.wheel(fixture.middle(ui_part::list), static_cast<float>(notches));
		stage.frame();
		offset = std::clamp(offset - 120 * notches, 0, 36 * (rows.m_count - 5));
		int first = -1, last = -1;
		for (int i = 0; i < rows.m_count; ++i) {
			const int y = 36 * i - offset;
			if (y < 180 && y + 36 > 0) {
				if (first < 0)
					first = i;
				last = i;
			}
		}
		FGUI_CHECK(rows.m_first == first && rows.m_last == last && rows.m_cells == 2 * (last - first + 1));
	}
	fixture.wheel(fixture.middle(ui_part::list), -1.f);
	stage.frame();
	const int anchor = rows.m_first;
	pitch = 35.f;
	stage.frame();
	FGUI_CHECK(rows.m_first == anchor);
	const auto thumb = fixture.middle(ui_part::scroll_thumb);
	fixture.down(thumb);
	fixture.up(at(thumb, 0.f, 300.f));
	stage.frame();
	FGUI_CHECK(rows.m_first == rows.m_count - 5 && rows.m_last == rows.m_count - 1);
	const auto point = fixture.middle(ui_part::item, 3);
	fixture.down(point, 1);
	fixture.up(point, 1);
	stage.frame();
	FGUI_CHECK(rows.m_result.m_context && !rows.m_result.m_activated && rows.m_selected == rows.key(rows.m_count - 4));
}

FGUI_TEST(ui_table_nested) {
	s_stage stage;
	s_rows rows;
	rows.m_count = 7;
	stage.m_draw = [&] {
		if (auto area = stage.ui().scroll_area("outer", 126.f)) {
			rows.draw(stage.ui());
			stage.ui().space(400.f);
		}
	};
	stage.settle();
	FGUI_CHECK(rows.m_first == 0 && rows.m_last <= 3);
	auto& fixture = stage.m_fixture;
	const auto outer = [&] { return stage.state().find(scope_hash("outer", scope_hash("w", 0)))->m_values[0]; };
	fixture.wheel(fixture.middle(ui_part::item, 3), -1.f);
	stage.frame();
	FGUI_CHECK(near_to(outer(), 40.) && rows.m_first == 2);
	stage.click(fixture.middle(ui_part::item, fixture.count(ui_part::item) - 2));
	FGUI_CHECK(stage.press(VK_END) && rows.m_selected == rows.key(6));
	stage.frame();
	FGUI_CHECK(rows.m_last == 6 && outer() > 40.f);
	FGUI_CHECK(stage.press(VK_HOME) && rows.m_selected == rows.key(0));
	stage.frame();
	FGUI_CHECK(rows.m_first == 0 && !stage.ui().stats().m_problem_count);
}

FGUI_TEST(ui_typeahead_list) {
	s_stage stage(1.f, with_typeahead());
	auto& fixture = stage.m_fixture;
	std::vector<std::string> items(40, "Other");
	items[1] = "Bay";
	items[2] = "Reed";
	items[38] = "Brick";
	items[39] = "Brook";
	int index = -1;
	s_ui_result result;
	stage.m_draw = [&] { result = stage.ui().list_box("l", index, items, 3); };
	const auto type = [&](const wchar_t* letters) {
		fixture.m_input.add_text(letters);
		stage.frame();
		FGUI_CHECK(stage.ui().event_used(0) && !stage.ui().output().m_wants_text);
	};
	stage.settle();
	stage.press(VK_TAB);
	type(L"B");
	FGUI_CHECK(index == 1 && result.m_changed && result.m_committed && !result.m_activated);
	type(L"rO");
	FGUI_CHECK(index == 39 && result.m_committed && all_used(stage, 2) && fixture.part(ui_part::item, 2).m_selected);
	type(L"x");
	FGUI_CHECK(index == 39 && !result.m_changed);
	stage.press(VK_HOME);
	type(L"bB");
	FGUI_CHECK(index == 38);
	type(L"b");
	FGUI_CHECK(index == 39);
	type(L"b");
	FGUI_CHECK(index == 1);
	fixture.wheel(fixture.middle(ui_part::item), -5.f);
	stage.frame();
	type(L"a"); // reveal even without changing the index
	FGUI_CHECK(index == 1 && !result.m_changed && fixture.part(ui_part::item).m_selected);

	stage.press(VK_HOME);
	type(L"b");
	// age the last push without sleeping or relying on a particular frame rate
	stage.state().m_typeahead.m_time -= std::chrono::milliseconds(750);
	type(L"r");
	FGUI_CHECK(index == 2);
	stage.press(VK_HOME);
	type(L"b");
	items[1] = "Birch";
	type(L"r");
	FGUI_CHECK(index == 2 && !stage.ui().stats().m_problem_count);
}

FGUI_TEST(ui_typeahead_combo) {
	s_stage stage(1.f, with_typeahead());
	auto& fixture = stage.m_fixture;
	std::vector<std::string> items(36, "Other");
	items[1] = "Bay";
	items[2] = "Reed";
	items[35] = "Brook";
	int index = 0;
	s_ui_result result;
	stage.m_draw = [&] { result = stage.ui().combo("c", "Name", index, items); };
	stage.settle();
	stage.click(fixture.middle(ui_part::field));
	fixture.m_input.add_text(L"br");
	stage.frame();
	const auto hot = fixture.part(ui_part::item, 7);
	FGUI_CHECK(hot.m_hover > 0.f && !hot.m_selected && stage.shown(ui_part::focus));
	FGUI_CHECK(index == 0 && !result.m_changed && !result.m_committed && stage.open());
	FGUI_CHECK(stage.press(VK_ESCAPE) && result.m_cancelled && index == 0 && stage.state().m_focus == id_of({ "w", "c" }));
	stage.press(VK_DOWN);
	fixture.m_input.add_text(L"r");
	fixture.key(VK_RETURN);
	stage.frame();
	FGUI_CHECK(!stage.open() && index == 2 && result.m_committed);
	stage.press(VK_DOWN);
	fixture.m_input.add_text(L"br");
	fixture.key(VK_RETURN);
	stage.frame();
	FGUI_CHECK(!stage.open() && index == 35 && result.m_committed && !stage.ui().stats().m_problem_count);
}

FGUI_TEST(ui_typeahead_focus) {
	s_stage stage(1.f, with_typeahead());
	auto& fixture = stage.m_fixture;
	auto& ui = stage.ui();
	int a = 0, b = 0;
	std::string text;
	bool replace = false;
	const std::string items[] = { "Bay", "Reed", "Brook" };
	stage.m_draw = [&] {
		if (replace)
			ui.text_field("a", {}, text);
		else
			ui.list_box("a", a, items, 2);
		ui.list_box("b", b, items, 2);
		ui.text_field("field", {}, text);
	};
	stage.settle();
	stage.press(VK_TAB);
	const auto start = [&] {
		stage.press(VK_HOME);
		fixture.m_input.add_text(L"b");
		stage.frame();
		FGUI_CHECK(a == 2);
	};
	start();
	fixture.m_input.add_text(L"r");
	fixture.key(VK_TAB);
	fixture.m_input.add_text(L"r");
	fixture.key(VK_TAB);
	fixture.m_input.add_text(L"br");
	stage.frame();
	FGUI_CHECK(a == 2 && b == 1 && ui.output().m_wants_text);
	stage.press(VK_TAB);
	FGUI_CHECK(text == "br" && !ui.output().m_wants_text);
	start();
	fixture.key(VK_TAB);
	fixture.key(VK_TAB, modifier_shift);
	fixture.m_input.add_text(L"r");
	stage.frame();
	FGUI_CHECK(a == 1);
	start();
	fixture.m_input.clear_for(input_cancel::focus_loss);
	fixture.m_input.add_text(L"r");
	stage.frame();
	FGUI_CHECK(a == 1);
	start();
	stage.press(VK_ESCAPE);
	fixture.m_input.add_text(L"r");
	stage.frame();
	FGUI_CHECK(a == 1);
	start();
	replace = true;
	stage.frame();
	fixture.m_input.add_text(L"r"); // aimed at the former field, not its replacement
	replace = false;
	stage.frame();
	FGUI_CHECK(a == 2 && !ui.output().m_wants_text);
	fixture.m_input.add_text(L"r");
	stage.frame();
	FGUI_CHECK(a == 1 && !ui.stats().m_problem_count);
}

FGUI_TEST(ui_typeahead_replaced) {
	s_stage stage(1.f, with_typeahead());
	auto& fixture = stage.m_fixture;
	auto& ui = stage.ui();
	bool field = true;
	std::string text;
	int index = -1;
	stage.m_draw = [&] {
		if (field)
			ui.text_field("same", {}, text);
		else
			ui.combo("same", {}, index, { "Bay", "Reed", "Brook" });
	};
	stage.settle();
	stage.press(VK_TAB);
	FGUI_CHECK(ui.output().m_wants_text);
	fixture.m_input.add_text(L"b");
	fixture.key(VK_DOWN); // both were sent to the field
	field = false;
	stage.frame();
	FGUI_CHECK(!stage.open() && !ui.output().m_wants_text && index == -1);
	stage.press(VK_DOWN);
	fixture.m_input.add_text(L"br");
	fixture.key(VK_RETURN);
	stage.frame();
	FGUI_CHECK(!stage.open() && index == 2 && !ui.stats().m_problem_count);
}

FGUI_TEST(ui_typeahead_utf8) {
	s_stage stage(1.f, with_typeahead());
	auto& fixture = stage.m_fixture;
	const std::string full = "b" + std::string(31, 'a');
	const std::string items[] = { "\xc3", "\xc3\xa9tude", "\xc3\x89\xf0\x9f\x8c\x8d", "x", full, full + "x" };
	int index = -1;
	stage.m_draw = [&] { stage.ui().list_box("l", index, items, 2); };
	stage.settle();
	stage.press(VK_TAB);
	fixture.m_input.add_text(L"\u00c9\U0001f30d");
	stage.frame();
	FGUI_CHECK(index == 2);
	stage.press(VK_HOME);
	fixture.m_input.add_text((L"b" + std::wstring(31, L'a') + L"x").c_str());
	stage.frame();
	FGUI_CHECK(index == 4 && !stage.ui().stats().m_problem_count);
}

FGUI_TEST(ui_combo) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	auto& ui = stage.ui();
	auto& state = stage.state();
	int index = 1;
	bool off = false;
	std::vector<std::string> items = { "Balanced", "Fast", "Precise", "Slow" };
	s_ui_trace trace;
	stage.m_draw = [&] {
		{
			auto locked = ui.disabled(off);
			trace.add(ui.combo("c", "Mode", index, items));
		}
		ui.button("b", "B");
	};
	stage.settle();
	const uint64_t id = id_of({ "w", "c" });
	const auto field = [&] { return fixture.part(ui_part::field); };
	const auto lit = [&] {
		int result = -1;
		for (size_t i = 0; i < fixture.count(ui_part::item); ++i)
			if (fixture.part(ui_part::item, i).m_hover > 0.f) {
				FGUI_CHECK(result < 0);
				result = static_cast<int>(i);
			}
		return result;
	};
	FGUI_CHECK(!field().m_selected && near_to(field().m_bounds.width(), (400. - 2. - 24.) * 0.6, 0.1));

	// closed: Up, Left and Right change nothing (L16)
	stage.press(VK_TAB);
	FGUI_CHECK(state.m_focus == id && stage.press(VK_UP) && !stage.press(VK_LEFT) && !stage.press(VK_RIGHT) && index == 1 && !stage.open() && trace.is(0, 0, 0));
	for (const uint8_t key : { uint8_t(VK_DOWN), uint8_t(VK_SPACE), uint8_t(VK_RETURN) }) {
		FGUI_CHECK(stage.press(key) && stage.open() == 1 && stage.shown(ui_part::popup) && field().m_selected);
		stage.frame();
		FGUI_CHECK(lit() == 1 && fixture.part(ui_part::item, 1).m_selected && stage.shown(ui_part::focus));
		// the highlight is not the choice
		stage.press(VK_DOWN);
		FGUI_CHECK(lit() == 2 && index == 1 && fixture.part(ui_part::item, 1).m_selected);
		trace = {};
		FGUI_CHECK(stage.press(VK_ESCAPE) && index == 1 && trace.is(0, 0, 1) && !stage.open() && state.m_focus == id);
		stage.frame();
		FGUI_CHECK(trace.is(0, 0, 1) && !field().m_selected);
	}

	// one after the other in one frame
	stage.press(VK_DOWN);
	trace = {};
	fixture.key(VK_DOWN);
	fixture.key(VK_RETURN);
	fixture.key(VK_DOWN);
	stage.frame();
	FGUI_CHECK(index == 2 && trace.is(1, 1, 0) && !stage.open());
	FGUI_CHECK(stage.press(VK_SPACE) && fixture.part(ui_part::popup).m_bounds.m_left == std::round(field().m_bounds.m_left) && near_to(fixture.part(ui_part::popup).m_bounds.m_right, std::round(field().m_bounds.m_right)));
	trace = {};
	FGUI_CHECK(stage.press(VK_SPACE) && index == 2 && trace.is(0, 0, 0) && !stage.open()); // the same again
	fixture.key_down(VK_DOWN); // held over the opening
	fixture.key_down(VK_DOWN, 0, true);
	stage.frame();
	fixture.key_down(VK_DOWN, 0, true);
	stage.frame();
	FGUI_CHECK(stage.open() == 1 && lit() == 2);
	fixture.key_up(VK_DOWN);
	stage.press(VK_ESCAPE);
	stage.frame();

	// with the mouse
	fixture.click(mid(field().m_bounds));
	stage.frame(2);
	FGUI_CHECK(stage.open() == 1 && lit() == -1);
	fixture.move(fixture.middle(ui_part::item, 3));
	stage.frame();
	FGUI_CHECK(lit() == 3 && index == 2);
	stage.press(VK_UP);
	FGUI_CHECK(lit() == 2);
	trace = {};
	stage.click(fixture.middle(ui_part::item, 0));
	FGUI_CHECK(index == 0 && trace.is(1, 1, 0) && !stage.open() && state.m_focus == id);
	stage.click(mid(field().m_bounds));
	stage.click(mid(field().m_bounds));
	FGUI_CHECK(!stage.open() && index == 0 && trace.is(1, 1, 1, 1));
	stage.frame();

	// lost while it is open
	stage.click(mid(field().m_bounds));
	off = true;
	stage.frame();
	FGUI_CHECK(!stage.open() && index == 0 && state.m_focus == id_of({ "w", "b" }));
	off = false;
	index = 9;
	stage.frame(2);
	FGUI_CHECK(index == 9);
	stage.click(mid(field().m_bounds));
	stage.frame();
	FGUI_CHECK(!fixture.part(ui_part::item, 0).m_selected && stage.press(VK_RETURN) && stage.open() == 1 && index == 9);
	FGUI_CHECK(stage.press(VK_DOWN) && stage.press(VK_RETURN) && index == 0);

	// near the lower edge it opens upward, with the chosen one in view
	for (int i = 0; i < 40; ++i)
		items.push_back("Item " + std::to_string(i));
	index = 30;
	stage.m_bounds = s_rectf::from_edges(100, 450, 500, 590);
	stage.frame(2);
	stage.click(mid(field().m_bounds));
	const auto popup = fixture.part(ui_part::popup).m_bounds;
	FGUI_CHECK(near_to(popup.m_bottom, field().m_bounds.m_top - 2.) && near_to(popup.height(), 8. * 28. + 4.) && fixture.count(ui_part::item) <= 9);
	bool seen = false;
	for (const auto& paint : fixture.m_parts)
		seen |= paint.m_part == ui_part::item && paint.m_selected && paint.m_bounds.m_top >= popup.m_top && paint.m_bounds.m_bottom <= popup.m_bottom;
	FGUI_CHECK(seen && stage.press(VK_END) && stage.press(VK_RETURN) && index == 43);

	// narrow: below its label
	stage.m_bounds = s_rectf::from_edges(100, 100, 340, 300);
	stage.frame(2);
	FGUI_CHECK(near_to(field().m_bounds.width(), 240. - 26.) && near_to(field().m_bounds.m_top, 100. + 40. + 12. + 22.) && ui.stats().m_problem_count == 0);
}

FGUI_TEST(ui_tabs_nav) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	auto& ui = stage.ui();
	auto& state = stage.state();
	int tab = 0, page = -1;
	s_ui_trace tabs, pages;
	const s_ui_nav_item items[] = { { "General", {} }, { "Appearance", {} }, { "Shortcuts", {} } };
	stage.m_draw = [&] {
		tabs.add(ui.tabs("t", tab, { "Theme", "Text and more", "Motion" }));
		pages.add(ui.nav_list("n", page, items, std::size(items)));
	};
	stage.settle();
	const auto item = [&](size_t i) { return fixture.part(ui_part::item, i).m_bounds; };
	const auto selected = [&](size_t i) { return fixture.part(ui_part::item, i).m_selected; };
	FGUI_CHECK(fixture.count(ui_part::item) == 6 && selected(0) && !selected(3) && !selected(4) && page == -1);
	const s_rectf before[] = { item(0), item(1), item(2) };
	float bold = 0.f;
	fixture.frame([&] {
		s_ui_label_desc desc;
		desc.m_semibold = true;
		bold = ui.measure("Text and more", desc).m_x;
	});
	stage.frame(2);
	FGUI_CHECK(item(1).width() >= bold + 28. && item(1).width() < bold + 29.01);

	stage.click(mid(item(1)));
	FGUI_CHECK(tab == 1 && tabs.is(1, 1, 0, 1) && selected(1) && !selected(0));
	for (size_t i = 0; i < 3; ++i) // semibold moves nothing
		FGUI_CHECK(item(i).m_left == before[i].m_left && item(i).m_right == before[i].m_right);
	fixture.down(mid(item(0)));
	stage.frame();
	fixture.up(mid(item(2)));
	stage.frame();
	stage.click({ item(2).m_right + 30.f, item(2).m_top + 10.f });
	FGUI_CHECK(tab == 1 && tabs.is(1, 1, 0, 1));
	stage.click(mid(item(1)));
	FGUI_CHECK(stage.press(VK_RIGHT) && tab == 2 && stage.press(VK_RIGHT) && tab == 2 && stage.press(VK_HOME) && tab == 0 && stage.press(VK_LEFT) && tab == 0);
	FGUI_CHECK(!stage.press(VK_DOWN) && stage.shown(ui_part::focus) && stage.press(VK_TAB) && state.m_focus == id_of({ "w", "n" }) && page == -1);

	FGUI_CHECK(stage.press(VK_DOWN) && page == 0 && stage.press(VK_DOWN) && page == 1 && stage.press(VK_END) && page == 2 && stage.press(VK_DOWN) && page == 2 && pages.is(3, 3, 0));
	FGUI_CHECK(near_to(item(4).m_top - item(3).m_top, 32.) && item(3).m_bottom == item(4).m_top);
	stage.click(mid(item(3)));
	FGUI_CHECK(page == 0 && selected(3) && stage.press(VK_TAB) && state.m_focus == id_of({ "w", "t" }));

	// narrower than its tabs
	stage.m_bounds.m_right = 260.f;
	stage.frame(2);
	FGUI_CHECK(item(2).m_right <= 260.f && item(0).width() > 20. && ui.stats().m_problem_count == 0);
	stage.click(mid(item(2)));
	FGUI_CHECK(tab == 2);
	ui.stats();
	stage.m_draw = [&] { ui.nav_list("n", page, nullptr, 3); };
	stage.frame();
	FGUI_CHECK(stage.shown(ui_part::item, 0) && page == 0);
}

// rows are one stop for Tab, the box is its own target
FGUI_TEST(ui_tree) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	auto& ui = stage.ui();
	auto& state = stage.state();
	bool open = true;
	ui_check all = ui_check::mixed, leaf = ui_check::off;
	s_ui_trace root, child;
	stage.m_draw = [&] {
		ui.button("before", "Before");
		s_ui_tree_desc desc;
		desc.m_open = &open;
		desc.m_check = &all;
		desc.m_note = "2/3";
		root.add(ui.tree_row("root", "Root", desc));
		if (open) {
			s_ui_tree_desc below;
			below.m_depth = 1;
			below.m_check = &leaf;
			child.add(ui.tree_row("leaf", "Leaf", below));
			below.m_check = nullptr;
			ui.tree_row("plain", "Plain", below);
		}
		ui.button("after", "After");
	};
	stage.settle();
	const auto id = [](const char* name) { return id_of({ "w", name }); };
	const auto row = [&](size_t i) { return fixture.part(ui_part::item, i); };
	FGUI_CHECK(stage.shown(ui_part::item, 3) && row(0).m_value_end == 1.f && !row(0).m_inner.empty() && row(1).m_inner.empty() && row(0).m_bounds.m_bottom == row(1).m_bounds.m_top);

	// the box, and the row beside it
	const auto box = fixture.middle(ui_part::check, 0);
	stage.click(box);
	FGUI_CHECK(open && all == ui_check::on && root.is(1, 1, 0) && state.m_focus == id("root"));
	fixture.move(box);
	stage.frame();
	FGUI_CHECK(row(0).m_hover == 0.f);
	stage.click(mid(row(0).m_bounds));
	FGUI_CHECK(!open && all == ui_check::on && root.is(1, 1, 0, 1));
	stage.frame();
	FGUI_CHECK(stage.shown(ui_part::item, 1) && row(0).m_value_end == 0.f);
	// pressed on one, let go on the other
	fixture.down(box);
	stage.frame();
	fixture.up(mid(row(0).m_bounds));
	stage.frame();
	FGUI_CHECK(!open && all == ui_check::on);

	// Right opens, Left closes, and neither does the other
	FGUI_CHECK(stage.press(VK_LEFT) && !open && stage.press(VK_RIGHT) && open && stage.press(VK_RIGHT) && open && root.is(1, 1, 0, 2));
	fixture.key(VK_LEFT);
	fixture.key(VK_RIGHT);
	fixture.key(VK_RIGHT);
	stage.frame();
	FGUI_CHECK(open);
	FGUI_CHECK(stage.press(VK_SPACE) && all == ui_check::off && open && stage.press(VK_RETURN) && !open && stage.press(VK_RETURN) && open);

	// up and down stay in the tree, and end there
	stage.frame();
	FGUI_CHECK(stage.press(VK_UP) && state.m_focus == id("root") && stage.press(VK_DOWN) && state.m_focus == id("leaf") && stage.press(VK_DOWN) && state.m_focus == id("plain"));
	FGUI_CHECK(stage.press(VK_DOWN) && state.m_focus == id("plain") && stage.press(VK_HOME) && state.m_focus == id("root") && stage.press(VK_END) && state.m_focus == id("plain"));
	stage.press(VK_UP);
	FGUI_CHECK(stage.press(VK_SPACE) && leaf == ui_check::on && child.is(1, 1, 0) && stage.press(VK_LEFT) && open);
	stage.click(at(mid(row(1).m_bounds), -50.f));
	FGUI_CHECK(leaf == ui_check::off && child.is(2, 2, 0));

	// one stop, from both sides, also from its middle
	FGUI_CHECK(stage.press(VK_TAB) && state.m_focus == id("after") && stage.press(VK_TAB, modifier_shift) && state.m_focus == id("root"));
	stage.press(VK_END);
	FGUI_CHECK(stage.press(VK_TAB, modifier_shift) && state.m_focus == id("before") && stage.press(VK_TAB) && state.m_focus == id("root") && stage.press(VK_TAB) && state.m_focus == id("after"));
	FGUI_CHECK(ui.stats().m_problem_count == 0);
}

// all of them at rest, with a menu and a list open: nothing is measured, allocated or asked for (L29)
FGUI_TEST(ui_choice_quiet) {
	for (const int which : { 0, 1 }) {
		s_stage stage;
		auto& fixture = stage.m_fixture;
		auto& ui = stage.ui();
		int index = 1;
		bool on = true;
		ui_check check = ui_check::mixed;
		const s_ui_nav_item items[] = { { "General", {} }, { "Appearance", {} } };
		stage.m_bounds = s_rectf::from_edges(10, 10, 790, 590);
		stage.m_draw = [&] {
			if (ui.button("menu", "Menu").m_activated)
				ui.open_popup("menu");
			if (auto menu = ui.popup("menu")) {
				ui.menu_item("a", "First", { "Ctrl + A", true });
				ui.menu_item("b", "Second");
			}
			ui.combo("c", "Combo", index, { "One", "Two", "Three" });
			ui.tabs("t", index, { "One", "Two" });
			ui.nav_list("n", index, items, 2);
			ui.toggle("g", "Toggle", on);
			ui.radio("r", index, { "One", "Two" });
			ui.list_box("l", index, { "One", "Two", "Three", "Four" }, 3);
			s_ui_tree_desc desc;
			desc.m_open = &on;
			desc.m_check = &check;
			ui.tree_row("x", "Tree", desc);
		};
		stage.settle();
		stage.click(which ? fixture.middle(ui_part::field) : fixture.middle(ui_part::button));
		stage.frame(40);
		FGUI_CHECK(stage.open() == 1 && stage.shown(ui_part::popup));
		fixture.m_log = fixture.m_backend->m_keep = false;
		fixture.m_parts.clear();
#ifdef _DEBUG
		_CrtMemState before{}, after{};
		_CrtMemCheckpoint(&before);
#endif
		for (int i = 0; i < 60; ++i) {
			stage.frame();
			FGUI_CHECK(ui.stats().m_measured == 0 && ui.output().m_redraw_after < 0.f && ui.stats().m_problem_count == 0);
		}
#ifdef _DEBUG
		_CrtMemCheckpoint(&after);
		FGUI_CHECK(after.lTotalCount == before.lTotalCount);
#endif
	}
}

// a program that sleeps until the ui asks for a frame sees what is under a pointer at rest
FGUI_TEST(ui_hover_returns) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	auto& ui = stage.ui();
	bool extra = false;
	stage.m_draw = [&] {
		if (extra)
			ui.label("moves the button down");
		ui.button("a", "A");
	};
	const auto asleep = [&] { return ui.output().m_redraw_after < 0.f; };
	const auto wake = [&] { // as often as it is asked for
		int frames = 0;
		for (; !asleep() && frames < 60; ++frames)
			stage.frame();
		FGUI_CHECK(frames < 60);
	};
	stage.settle();
	const auto button = fixture.middle(ui_part::button);
	fixture.move(button);
	stage.frame();
	wake();
	FGUI_CHECK(fixture.part(ui_part::button).m_hover == 1.f);

	// minimized and restored
	fixture.m_backend->m_width = fixture.m_backend->m_height = 0;
	stage.frame();
	FGUI_CHECK(asleep()); // nobody sees anything
	stage.frame(10);
	fixture.m_backend->m_width = 800;
	fixture.m_backend->m_height = 600;
	stage.frame();
	FGUI_CHECK(!asleep());
	wake();
	FGUI_CHECK(stage.state().m_hover == id_of({ "w", "a" }) && fixture.part(ui_part::button).m_hover == 1.f);

	// it moves away, and back
	for (const bool moved : { true, false }) {
		extra = moved;
		stage.frame();
		FGUI_CHECK(!asleep());
		wake();
		FGUI_CHECK(fixture.part(ui_part::button).m_hover == (moved ? 0.f : 1.f));
	}
}

// what is typed in a popup (H5)
FGUI_TEST(ui_popup_field) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	auto& ui = stage.ui();
	auto& state = stage.state();
	std::string name = "old", outside = "text", saved;
	float value = 10.f;
	bool nested = false, open_now = false;
	s_ui_trace field, number;
	stage.m_draw = [&] {
		ui.text_field("outside", {}, outside);
		if (ui.button("open", "Open").m_activated || std::exchange(open_now, false))
			ui.open_popup("p");
		const auto content = [&] {
			if (ui.button("save", "Save").m_activated) { // above what it saves
				saved = name;
				ui.close_popup();
			}
			field.add(ui.text_field("name", {}, name));
			number.add(ui.slider("value", {}, value, { 0.f, 100.f, 1.f }));
		};
		if (auto popup = ui.popup("p")) {
			if (!nested) {
				content();
			} else {
				if (ui.button("deeper", "Deeper").m_activated)
					ui.open_popup("q");
				if (auto inner = ui.popup("q"))
					content();
			}
		}
	};
	const auto type = [&](std::string_view text) {
		for (const char c : text) {
			s_input_event event;
			event.m_type = input_event_type::text;
			event.m_codepoint = static_cast<unsigned char>(c);
			fixture.m_input.push(event);
		}
	};
	const auto id = [&](const char* key) { return nested ? id_of({ "w", "p", "q", key }) : id_of({ "w", "p", key }); };
	const auto open = [&] {
		stage.click(mid(stage.bounds_of(id_of({ "w", "open" }))));
		stage.frame();
		if (nested) {
			stage.click(mid(stage.bounds_of(id_of({ "w", "p", "deeper" }))));
			stage.frame();
		}
		name = "old";
		value = 10.f;
		field = number = {};
		stage.frame();
		FGUI_CHECK(stage.open() == (nested ? 2u : 1u));
	};
	const auto edit = [&] {
		open();
		stage.click(mid(stage.bounds_of(id("name"))));
		stage.press(VK_END);
		FGUI_CHECK(state.m_exclusive.m_id == id("name") && ui.output().m_wants_text);
	};
	stage.settle();

	for (int i = 0; i < 2; ++i, nested = true) {
		// typed and pressed outside in one frame
		edit();
		type("er");
		fixture.click(nowhere);
		stage.frame();
		FGUI_CHECK(name == "older" && field.is(1, 1, 0) && !stage.open() && !ui.output().m_lost_id);
		stage.frame(2);
		FGUI_CHECK(name == "older" && field.is(1, 1, 0) && !state.m_exclusive.m_id && !ui.output().m_wants_text);

		// and in two, with the right button
		edit();
		type("er");
		stage.frame();
		FGUI_CHECK(name == "old");
		fixture.down(nowhere, 1);
		fixture.up(nowhere, 1);
		stage.frame();
		FGUI_CHECK(name == "older" && field.is(1, 1, 0) && !stage.open());

		// another program and back: nothing is written, nothing is lost
		edit();
		type("er");
		stage.frame();
		fixture.m_input.clear_for(input_cancel::focus_loss);
		stage.frame(5);
		FGUI_CHECK(name == "old" && field.is(0, 0, 0) && stage.open() == (nested ? 2u : 1u) && state.m_exclusive.m_id == id("name") && !ui.output().m_lost_id);
		type("!");
		fixture.key(VK_RETURN);
		stage.frame();
		FGUI_CHECK(name == "older!" && field.is(1, 1, 0, 1) && stage.open() == (nested ? 2u : 1u));
		stage.click(nowhere);

		// Escape: the text, then the popup
		edit();
		type("er");
		stage.press(VK_ESCAPE);
		FGUI_CHECK(name == "old" && field.is(0, 0, 1) && stage.open() == (nested ? 2u : 1u));
		stage.press(VK_ESCAPE);
		FGUI_CHECK(stage.open() == (nested ? 1u : 0u));
		stage.click(nowhere);

		// a button of the popup that stands above the field gets the new text (M1)
		edit();
		type("er");
		fixture.click(mid(stage.bounds_of(id("save"))));
		stage.frame(2);
		FGUI_CHECK(saved == "older" && name == "older" && stage.open() == (nested ? 1u : 0u));
		saved.clear();
		stage.click(nowhere);

		// a number typed in the value box of a slider
		open();
		stage.click(fixture.middle(ui_part::field, fixture.count(ui_part::field) - 1)); // the box of the last control
		type("42");
		fixture.click(nowhere);
		stage.frame();
		FGUI_CHECK(value == 42.f && number.is(1, 1, 0) && !stage.open() && !ui.output().m_lost_id);
	}

	// a window's field is being edited when the program opens a popup: typing goes on, then the focus follows
	nested = false;
	stage.click(mid(stage.bounds_of(id_of({ "w", "outside" }))));
	stage.press(VK_END);
	open_now = true;
	stage.frame(3);
	type("s");
	stage.frame();
	FGUI_CHECK(stage.open() == 1 && state.m_exclusive.m_id == id_of({ "w", "outside" }) && outside == "text");
	stage.press(VK_RETURN);
	FGUI_CHECK(outside == "texts" && stage.open() == 1 && state.m_focus == id("save") && ui.stats().m_problem_count == 0);
}

// a popup that starts with a field is ready to type, and everything in it is selected
FGUI_TEST(ui_popup_rename) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	auto& ui = stage.ui();
	std::string name = "old name";
	stage.m_draw = [&] {
		if (ui.button("rename", "Rename").m_activated)
			ui.open_popup("rename");
		if (auto popup = ui.popup("rename"))
			if (ui.text_field("name", {}, name).m_committed)
				ui.close_popup();
	};
	stage.settle();
	stage.press(VK_TAB);
	fixture.key(VK_RETURN);
	stage.frame();
	s_input_event event;
	event.m_type = input_event_type::text;
	event.m_codepoint = 'x';
	fixture.m_input.push(event); // in the very next frame, before anything was seen
	stage.frame(2);
	FGUI_CHECK(ui.output().m_wants_text && name == "old name");
	stage.press(VK_RETURN);
	FGUI_CHECK(name == "x" && !stage.open() && stage.state().m_focus == id_of({ "w", "rename" }) && !ui.output().m_wants_text);
}

// tooltips over popups
FGUI_TEST(ui_popup_tooltip) {
	s_stage stage;
	auto& fixture = stage.m_fixture;
	auto& ui = stage.ui();
	int index = 0;
	stage.m_draw = [&] {
		if (ui.button("a", "A").m_activated)
			ui.open_popup("p");
		ui.tooltip("of the opener");
		if (auto popup = ui.popup("p")) {
			ui.tooltip("of nobody"); // nothing stands before it
			ui.button("in", "In");
			ui.tooltip("of the inner one");
		}
		ui.button("below", "Below");
		ui.tooltip("of the one below");
		ui.combo("c", {}, index, { "One", "A second entry that is so long that no field in this window has room for all of it, not even nearly" });
	};
	const auto told = [&](s_pointf place) {
		fixture.move(place);
		fixture.m_elapsed = 0.2f;
		stage.frame(5);
		const auto& tip = stage.state().m_tip;
		return fixture.count(ui_part::tooltip) ? std::string(tip.m_text, tip.m_size) : std::string();
	};
	stage.settle();
	const auto opener = fixture.middle(ui_part::button, 0), below = fixture.middle(ui_part::button, 1);
	FGUI_CHECK(told(opener) == "of the opener" && told(below) == "of the one below");
	stage.click(opener);
	stage.frame(2);
	const auto inner = fixture.middle(ui_part::button, 1);
	FGUI_CHECK(told(inner) == "of the inner one");
	const auto tip = fixture.part(ui_part::tooltip).m_bounds, popup = fixture.part(ui_part::popup).m_bounds;
	FGUI_CHECK(fixture.drawn_before(tip) > fixture.drawn_before(popup));
	// what the popup keeps from reacting says nothing either
	FGUI_CHECK(told(opener).empty() && told({ 480.f, below.m_y }).empty() && told(nowhere).empty() && stage.open() == 1);
	stage.press(VK_ESCAPE);
	FGUI_CHECK(told({ 480.f, below.m_y }) == "of the one below");

	// a cut entry of an open list, over the list
	stage.click(fixture.middle(ui_part::field));
	stage.frame();
	FGUI_CHECK(told(fixture.middle(ui_part::item, 0)).empty() && told(fixture.middle(ui_part::item, 1)).substr(0, 14) == "A second entry");
	FGUI_CHECK(fixture.drawn_before(fixture.part(ui_part::tooltip).m_bounds) > fixture.drawn_before(fixture.part(ui_part::popup).m_bounds));
	stage.press(VK_ESCAPE);

	// restored after it was minimized: the program wakes only when it is asked to
	told(nowhere);
	fixture.m_backend->m_width = fixture.m_backend->m_height = 0;
	fixture.move(below);
	stage.frame(3);
	fixture.m_backend->m_width = 800;
	fixture.m_backend->m_height = 600;
	stage.frame();
	float slept = 0.f;
	for (int i = 0; i < 40 && ui.output().m_redraw_after >= 0.f; ++i) {
		fixture.m_elapsed = (std::max)(ui.output().m_redraw_after, 0.016f);
		slept += fixture.m_elapsed;
		stage.frame();
	}
	FGUI_CHECK(fixture.count(ui_part::tooltip) == 1 && fixture.part(ui_part::tooltip).m_value == 1.f && slept < 1.f);
}

// needs a device ---------------------------------------------------------------------------------------------------

namespace {
	// a list over a window that is called later and over the edge of its own, and a question over everything
	void check_popups(c_context& context, const std::function<pixels(const std::function<void()>&)>& show, UINT width, UINT height, float scale) {
		auto& renderer = *context.get_renderer();
		FGUI_CHECK(renderer.set_dpi_scale(scale));
		c_ui_context ui;
		std::vector<s_ui_paint> parts;
		auto style = ui.style();
		style.m_painter = [](c_ui_context& self, const s_ui_paint& paint, void* user) {
			static_cast<std::vector<s_ui_paint>*>(user)->push_back(paint);
			self.paint_default(paint);
		};
		style.m_painter_user = &parts;
		ui.set_style(style);

		int index = 1;
		bool ask = false;
		auto under = s_rectf::from_edges(20, 20, 300, 120), later = s_rectf::from_edges(150, 100, 380, 280);
		const s_color later_body{ 0.f, 0.f, 0.5f };
		const auto draw = [&] {
			s_ui_window_desc desc;
			desc.m_placement = &under;
			if (auto opened = ui.window("under", "Under", desc)) {
				ui.combo("c", {}, index, { "One", "Two", "Three", "Four" });
				if (std::exchange(ask, false))
					ui.open_popup("ask");
				if (auto question = ui.popup("ask", modal()))
					ui.button("yes", "Yes");
			}
			desc.m_placement = &later;
			auto color = ui.override_color(ui_color::surface_window, later_body);
			if (auto opened = ui.window("later", "Later", desc))
				ui.label("later");
		};
		const auto frame = [&] {
			auto result = show([&] {
				parts.clear();
				ui.begin_frame(renderer, 1.f);
				draw();
				ui.end_frame();
			});
			FGUI_CHECK(result.size() == size_t(width) * height && !ui.stats().m_problem_count);
			return result;
		};
		const auto part = [&](ui_part which, size_t index_of = 0) {
			for (const auto& paint : parts)
				if (paint.m_part == which && !index_of--)
					return paint.m_bounds;
			FGUI_CHECK(!"no such part");
			return s_rectf{};
		};
		const auto check = [&](const pixels& image, const char* what, s_pointf place, const s_color& color, float share = 1.f) {
			const auto& actual = image.at(size_t(place.m_y * scale) * width + size_t(place.m_x * scale));
			const float expected[] = { color.m_r, color.m_g, color.m_b };
			int worst = 0;
			for (int c = 0; c < 3; ++c)
				worst = std::max(worst, std::abs(actual[c] - static_cast<int>(std::lround(expected[c] * share * 255.f))));
			if (worst > 1)
				std::printf("%s: [%d,%d,%d]\n", what, actual[0], actual[1], actual[2]);
			FGUI_CHECK(worst <= 1);
		};
		const auto push = [&](input_event_type type, s_pointf place, uint8_t key = 0) {
			s_input_event event;
			event.m_type = type;
			event.m_position = vec2i(static_cast<int>(place.m_x * scale), static_cast<int>(place.m_y * scale));
			event.m_has_position = !key;
			event.m_key = key;
			context.get_input().push(event);
		};

		for (int i = 0; i < 3; ++i)
			frame();
		const auto field = part(ui_part::field);
		push(input_event_type::mouse_down, mid(field));
		push(input_event_type::mouse_up, mid(field));
		push(input_event_type::mouse_move, { 5.f, 290.f });
		frame();
		const auto list = frame();
		const auto popup = part(ui_part::popup);
		FGUI_CHECK(popup.m_bottom > under.m_bottom + 40.f && popup.m_bottom > later.m_top + 40.f && popup.m_right > later.m_left + 40.f);
		// right of the texts, in the last row: on the later window, and outside of its own
		const s_pointf inside(popup.m_right - 6.f, popup.m_bottom - 12.f), beside(popup.m_left + 6.f, popup.m_bottom - 6.f);
		check(list, "list over the later window", inside, ui.color(ui_color::surface_popup));
		check(list, "list over the edge of its window", beside, ui.color(ui_color::surface_popup));
		check(list, "later window beside it", { later.m_right - 10.f, later.m_bottom - 10.f }, later_body);

		push(input_event_type::key_down, {}, VK_ESCAPE);
		push(input_event_type::key_up, {}, VK_ESCAPE);
		frame();
		check(frame(), "later window again", inside, later_body);

		ask = true;
		frame();
		const auto question = frame();
		const auto dialog = part(ui_part::popup);
		check(question, "question", { dialog.m_left + 5.f, dialog.m_top + 5.f }, ui.color(ui_color::surface_popup));
		check(question, "dimmed", { later.m_right - 10.f, later.m_bottom - 10.f }, later_body, 0.5f);
	}
}

FGUI_TEST(ui_pixels_popup_dx11) {
	if (!owned_worker("ui_pixels_popup_dx11"))
		return;
	c_dx11_host host;
	c_context context;
	FGUI_RESULT(initialize_hosted(context, host.config()), ok);
	for (const float scale : { 1.f, 1.5f }) {
		const UINT width = UINT(400 * scale), height = UINT(300 * scale);
		const auto target = host.make_target(width, height);
		check_popups(context, [&](const std::function<void()>& draw) {
			host.clear(target, background);
			FGUI_RESULT(begin_frame_hosted(context, target.frame()), ok);
			draw();
			FGUI_RESULT(end_frame_hosted(context), ok);
			return host.read(target);
		}, width, height, scale);
	}
	FGUI_RESULT(shutdown_hosted(context), ok);
	host.finish();
}

FGUI_DX12_TEST(ui_pixels_popup_dx12) {
	c_dx12_host host;
	c_dx12_ui hosted(host);
	hosted.start();
	hosted.loose();
	for (const float scale : { 1.f, 1.5f }) {
		const UINT width = UINT(400 * scale), height = UINT(300 * scale);
		const auto target = host.make_target(width, height);
		check_popups(hosted.context(), [&](const std::function<void()>& draw) { return host.read(show(host, hosted, target, draw)); }, width, height, scale);
	}
	host.check();
	hosted.shutdown();
	finish(host);
}
