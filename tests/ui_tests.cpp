#include "ui_fixture.h"
#include <flashgui/win32_input.h>
#include "../flashgui/ui_state.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <new>
#include <stdexcept>
#include <string>

namespace {
	thread_local size_t allocations = 0;
}

// counts for ui_quiet_frame. everything else in the runner gets the same memory as before
void* operator new(size_t size) {
	++allocations;
	if (void* const block = std::malloc(size ? size : 1))
		return block;
	throw std::bad_alloc();
}
void operator delete(void* block) noexcept { std::free(block); }
void operator delete(void* block, size_t) noexcept { std::free(block); }

namespace {
	using namespace fgui;
	using namespace fgui::tests;

	// of a control, all before the last key are scopes
	uint64_t id_of(std::initializer_list<c_ui_key> path) {
		uint64_t id = 0;
		for (const auto& key : path)
			id = &key + 1 == path.end() ? key.hash(id) : scope_hash(key, id);
		return id;
	}

	template <typename t>
	auto takes_text(int) -> decltype((void)std::declval<t&>().disabled("a reason"), true) { return true; }
	template <typename t>
	bool takes_text(...) { return false; }

	bool close_to(float a, float b, float tolerance = 0.01f) { return std::abs(a - b) <= tolerance; }

	s_pointf at(s_pointf p, float x, float y = 0.f) { return { p.m_x + x, p.m_y + y }; }

	// most cases need one window with something in it
	struct s_panel {
		c_ui_fixture& m_fixture;
		s_rectf m_bounds = s_rectf::from_edges(100, 100, 500, 400);

		template <typename fn>
		void operator()(fn&& content) {
			s_ui_window_desc desc;
			desc.m_placement = &m_bounds;
			if (auto opened = m_fixture.m_ui.window("w", "Window", desc))
				content();
		}
	};

	constexpr s_pointf nowhere(700.f, 500.f); // outside of every window
	constexpr s_pointf background(300.f, 390.f); // of the panel, below its content
	constexpr s_pointf background_of_title(300.f, 120.f);
	constexpr s_ui_range percent(0.f, 100.f, 1.f, " %");

	float slider_x(const c_ui_fixture& fixture, float share, size_t index = 0) {
		const auto& track = fixture.part(ui_part::track, index).m_bounds;
		return track.m_left + 2.f + share * (static_cast<float>(track.width()) - 4.f);
	}
	s_pointf slider_at(const c_ui_fixture& fixture, float share, size_t index = 0) {
		return { slider_x(fixture, share, index), fixture.middle(ui_part::track, index).m_y };
	}
}

// L1, L2: neither the text nor the order of the calls is an identity
FGUI_TEST(ui_ids) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	s_panel panel{ fixture };
	float volume = 50.f;
	bool above = false;
	std::string label = "Volume";
	s_ui_trace trace;
	const auto draw = [&] {
		panel([&] {
			if (above)
				ui.button("late", "Late");
			trace.add(ui.slider("volume", label, volume, percent));
		});
	};
	fixture.settle(draw);
	const auto start = slider_at(fixture, 0.5f);
	fixture.down(start);
	fixture.move(at(start, 10));
	fixture.frame(draw);
	FGUI_CHECK(volume > 50.f && volume < 60.f);
	const float before = volume;
	label = "Lautst\xc3\xa4rke";
	above = true;
	fixture.move(at(start, 20));
	fixture.frame(draw);
	FGUI_CHECK(volume > before);
	fixture.up(at(start, 20));
	fixture.frame(draw);
	FGUI_CHECK(trace.is(2, 1, 0));

	// one text, two keys
	s_ui_trace first, second;
	const auto same_text = [&] {
		panel([&] {
			first.add(ui.button("a", "Save"));
			second.add(ui.button("b", "Save"));
		});
	};
	fixture.settle(same_text);
	fixture.click(fixture.middle(ui_part::button, 1));
	fixture.frame(same_text);
	FGUI_CHECK(first.is(0, 0, 0, 0) && second.is(0, 0, 0, 1));

	// one key, twice. both are drawn, only the first reacts, and the frame itself says so
	first = second = {};
	const auto same_key = [&] {
		panel([&] {
			first.add(ui.button("a", "One"));
			second.add(ui.button("a", "Two"));
		});
	};
	fixture.frame(same_key);
	FGUI_CHECK(ui.stats().m_problem_count == 1 && ui.problem(0).m_problem == ui_problem::duplicate_id);
	FGUI_CHECK(ui.problem(0).m_id == id_of({ "w", "a" }) && std::string_view(ui.problem(0).m_key) == "a");
	fixture.frame(same_key);
	FGUI_CHECK(fixture.count(ui_part::button) == 2);
	fixture.click(fixture.middle(ui_part::button, 1));
	fixture.frame(same_key);
	FGUI_CHECK(first.is(0, 0, 0, 0) && second.is(0, 0, 0, 0));
	fixture.click(fixture.middle(ui_part::button, 0));
	fixture.frame(same_key);
	FGUI_CHECK(first.is(0, 0, 0, 1) && second.is(0, 0, 0, 0));

	// the same key in different scopes, and a number is not its text
	s_ui_trace rows[4];
	const auto scoped = [&] {
		panel([&] {
			for (int i = 0; i < 2; ++i) {
				auto id = ui.push_id(i);
				rows[i].add(ui.button("run", "Run"));
			}
			rows[2].add(ui.button(7, "Number"));
			rows[3].add(ui.button("7", "Text"));
		});
	};
	fixture.settle(scoped);
	for (size_t i = 0; i < 4; ++i)
		fixture.click(fixture.middle(ui_part::button, i));
	fixture.frame(scoped);
	for (const auto& row : rows)
		FGUI_CHECK(row.is(0, 0, 0, 1));
}

// L6, L11: events are handled one by one, also inside of one frame
FGUI_TEST(ui_same_frame) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	s_panel panel{ fixture };
	s_ui_trace a, b, c;
	bool checked = false;
	float volume = 50.f;
	const auto draw = [&] {
		panel([&] {
			a.add(ui.button("a", "A"));
			b.add(ui.button("b", "B"));
			c.add(ui.checkbox("c", "C", checked));
			ui.slider("volume", "Volume", volume, percent);
		});
	};
	fixture.settle(draw);
	const auto on_a = fixture.middle(ui_part::button, 0), on_b = fixture.middle(ui_part::button, 1);
	fixture.click(on_a);
	fixture.click(on_b);
	fixture.move(nowhere);
	fixture.frame(draw);
	FGUI_CHECK(a.is(0, 0, 0, 1) && b.is(0, 0, 0, 1));

	// pressed on one and released on the other is no click on either
	fixture.down(on_a);
	fixture.move(on_b);
	fixture.up(on_b);
	fixture.frame(draw);
	FGUI_CHECK(a.m_activated == 1 && b.m_activated == 1);

	// each click counts
	const auto box = fixture.middle(ui_part::check);
	fixture.click(box);
	fixture.click(box);
	fixture.frame(draw);
	FGUI_CHECK(!checked && c.is(0, 0, 0, 1));
	for (int i = 0; i < 3; ++i)
		fixture.click(box);
	fixture.frame(draw);
	FGUI_CHECK(checked && c.is(1, 1, 0, 2));

	// a drag ends where the button went up, not where the pointer is now
	fixture.down(slider_at(fixture, 0.5f));
	fixture.move(slider_at(fixture, 0.6f));
	fixture.up(slider_at(fixture, 0.7f));
	fixture.move(slider_at(fixture, 0.1f));
	fixture.frame(draw);
	FGUI_CHECK(close_to(volume, 70.f, 1.f));
	fixture.frame(draw);
	FGUI_CHECK(close_to(volume, 70.f, 1.f));
}

// L13: a press belongs to its first owner until it ends, also if that is nobody
FGUI_TEST(ui_press_owner) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	s_panel panel{ fixture };
	s_ui_trace trace;
	s_ui_result last;
	const auto draw = [&] {
		panel([&] { trace.add(last = ui.button("a", "A")); });
	};
	fixture.settle(draw);
	const auto button = fixture.middle(ui_part::button);
	for (const auto start : { background, nowhere }) {
		fixture.down(start);
		fixture.frame(draw);
		fixture.move(button);
		fixture.frame(draw);
		FGUI_CHECK(!last.m_hovered && fixture.part(ui_part::button).m_press == 0.f);
		fixture.up(button);
		fixture.frame(draw);
		FGUI_CHECK(trace.is(0, 0, 0, 0));
	}

	fixture.down(button);
	fixture.frame(draw);
	fixture.move(background);
	fixture.frame(draw);
	fixture.up(background);
	fixture.frame(draw);
	FGUI_CHECK(trace.m_activated == 0);

	fixture.down(button);
	fixture.move(background);
	fixture.frame(draw);
	fixture.move(button);
	fixture.up(button);
	fixture.frame(draw);
	FGUI_CHECK(trace.m_activated == 1);
}

// L10: a cancel is no release
FGUI_TEST(ui_cancel) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	s_panel panel{ fixture };
	s_ui_trace button, slider;
	float volume = 50.f;
	bool off = false;
	const auto draw = [&] {
		panel([&] {
			auto locked = ui.disabled(off);
			button.add(ui.button("a", "A"));
			slider.add(ui.slider("volume", "Volume", volume, percent));
		});
	};
	fixture.settle(draw);
	const auto on_button = fixture.middle(ui_part::button);
	const auto on_blade = slider_at(fixture, 0.5f);

	for (const auto reason : { input_cancel::focus_loss, input_cancel::cleared, input_cancel::source_change, input_cancel::capture_loss }) {
		fixture.down(on_button);
		fixture.frame(draw);
		fixture.m_input.clear_for(reason);
		fixture.up(on_button);
		fixture.frame(draw);
		fixture.frame(draw);
		FGUI_CHECK(button.is(0, 0, 0, 0));

		slider = {};
		fixture.down(on_blade);
		fixture.move(at(on_blade, 40));
		fixture.frame(draw);
		FGUI_CHECK(volume > 60.f);
		fixture.m_input.clear_for(reason);
		fixture.up(at(on_blade, 40));
		fixture.frame(draw);
		fixture.frame(draw);
		FGUI_CHECK(volume == 50.f && slider.is(2, 0, 1));
	}

	// Escape during a drag, then the button is still down for a while
	slider = {};
	fixture.down(on_blade);
	fixture.move(at(on_blade, 40));
	fixture.frame(draw);
	fixture.key_down(VK_ESCAPE);
	fixture.frame(draw);
	FGUI_CHECK(volume == 50.f && slider.is(2, 0, 1) && ui.output().m_wants_mouse);
	fixture.move(at(on_blade, 60));
	fixture.frame(draw);
	fixture.up(at(on_blade, 60));
	fixture.key_up(VK_ESCAPE);
	fixture.frame(draw);
	FGUI_CHECK(volume == 50.f && slider.is(2, 0, 1));

	// Escape during a held arrow. neither its repeats nor its release start anything
	slider = {};
	fixture.key_down(VK_RIGHT);
	fixture.key_down(VK_RIGHT, 0, true);
	fixture.frame(draw);
	FGUI_CHECK(volume == 52.f);
	fixture.key(VK_ESCAPE);
	fixture.key_down(VK_RIGHT, 0, true);
	fixture.key_up(VK_RIGHT);
	fixture.frame(draw);
	FGUI_CHECK(volume == 50.f && slider.is(2, 0, 1));
	fixture.key_down(VK_RIGHT);
	fixture.key(VK_ESCAPE);
	fixture.key_up(VK_RIGHT);
	fixture.frame(draw);
	FGUI_CHECK(volume == 50.f && slider.is(2, 0, 2));

	// only the mouse is gone, a key goes on
	fixture.key_down(VK_RIGHT);
	fixture.frame(draw);
	fixture.down(on_button);
	fixture.m_input.cancel(input_cancel::capture_loss);
	fixture.key_up(VK_RIGHT);
	fixture.frame(draw);
	FGUI_CHECK(volume == 51.f);
	volume = 50.f;

	// a dragged window stays where it was when the mouse is lost
	const s_pointf title(300.f, 120.f);
	fixture.down(title);
	fixture.move(at(title, 10.f));
	fixture.frame(draw);
	fixture.m_input.cancel(input_cancel::capture_loss);
	fixture.frame(draw);
	fixture.move(at(title, 50.f));
	fixture.frame(draw);
	FGUI_CHECK(close_to(panel.m_bounds.m_left, 110.f));
	panel.m_bounds = s_rectf::from_edges(100, 100, 500, 400);
	fixture.frame(draw);

	// disabled while it is held, and enabled again before the release
	slider = {};
	fixture.down(on_blade);
	fixture.move(at(on_blade, 40));
	fixture.frame(draw);
	off = true;
	fixture.frame(draw);
	FGUI_CHECK(volume == 50.f && slider.is(2, 0, 1));
	off = false;
	fixture.frame(draw);
	fixture.up(at(on_blade, 40));
	fixture.frame(draw);
	FGUI_CHECK(volume == 50.f && slider.is(2, 0, 1));
	button = {};
	fixture.down(on_button);
	fixture.frame(draw);
	off = true;
	fixture.frame(draw);
	off = false;
	fixture.frame(draw);
	fixture.up(on_button);
	fixture.frame(draw);
	FGUI_CHECK(button.is(0, 0, 0, 0));
	fixture.down(on_button);
	fixture.frame(draw);
	off = true;
	fixture.up(on_button);
	fixture.key(VK_RETURN);
	fixture.frame(draw);
	fixture.frame(draw);
	FGUI_CHECK(button.is(0, 0, 0, 0) && !ui.output().m_wants_keyboard && !ui.output().m_lost_id);
}

// L9: after frames in which the ui did not run nobody knows what the buttons did
FGUI_TEST(ui_resume) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	s_panel panel{ fixture };
	s_ui_trace button, slider;
	float volume = 50.f;
	const auto draw = [&] {
		panel([&] {
			button.add(ui.button("a", "A"));
			slider.add(ui.slider("volume", "Volume", volume, percent));
		});
	};

	// held since before the first frame
	const s_pointf somewhere(300.f, 170.f);
	fixture.down(somewhere);
	fixture.frame_without_ui();
	fixture.settle(draw);
	const auto on_button = fixture.middle(ui_part::button);
	FGUI_CHECK(fixture.part(ui_part::button).m_bounds.contains(somewhere) && !ui.output().m_wants_mouse);
	fixture.up(somewhere);
	fixture.frame(draw);
	FGUI_CHECK(button.is(0, 0, 0, 0) && ui.output().m_wants_mouse);

	fixture.down(on_button);
	fixture.frame(draw);
	fixture.move(at(on_button, 1));
	fixture.frame_without_ui();
	fixture.up(on_button);
	fixture.frame(draw);
	FGUI_CHECK(button.is(0, 0, 0, 0));

	const auto on_blade = slider_at(fixture, 0.5f);
	fixture.down(on_blade);
	fixture.move(at(on_blade, 40));
	fixture.frame(draw);
	fixture.up(at(on_blade, 40));
	fixture.frame_without_ui();
	fixture.frame(draw);
	FGUI_CHECK(volume == 50.f && slider.is(2, 0, 1));

	// a click right after the pause was aimed at a picture that is not known
	fixture.move(nowhere);
	fixture.frame_without_ui();
	fixture.click(on_button);
	fixture.frame(draw);
	FGUI_CHECK(button.is(0, 0, 0, 0) && !ui.event_used(0));
	fixture.click(on_button);
	fixture.frame(draw);
	FGUI_CHECK(button.is(0, 0, 0, 1));

	// begun and never ended
	button = {};
	fixture.down(on_button);
	fixture.begin();
	fixture.m_renderer->abandon_frame();
	fixture.up(on_button);
	fixture.frame(draw);
	fixture.frame(draw);
	FGUI_CHECK(button.is(0, 0, 0, 0) && ui.stats().m_problem_count == 0);
}

// L3: whatever is not called ends
FGUI_TEST(ui_vanish) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	s_panel panel{ fixture };
	s_ui_trace slider, a, b;
	float volume = 50.f;
	bool shown = true, a_shown = true;
	s_ui_result last_b;
	const auto draw = [&] {
		panel([&] {
			if (a_shown)
				a.add(ui.button("a", "A"));
			b.add(last_b = ui.button("b", "B"));
			if (shown)
				slider.add(ui.slider("volume", "Volume", volume, percent));
		});
	};
	fixture.settle(draw);
	const auto start = slider_at(fixture, 0.5f);
	fixture.down(start);
	fixture.move(at(start, 40));
	fixture.frame(draw);
	const float reached = volume;
	FGUI_CHECK(reached > 60.f && ui.output().m_lost_id == 0);
	shown = false;
	fixture.move(at(start, 60));
	fixture.frame(draw);
	FGUI_CHECK(volume == reached && ui.output().m_lost_id == id_of({ "w", "volume" }));
	shown = true;
	fixture.frame(draw);
	fixture.move(at(start, 80));
	fixture.frame(draw);
	fixture.up(at(start, 80));
	fixture.frame(draw);
	FGUI_CHECK(volume == reached && slider.is(1, 0, 0) && ui.output().m_lost_id == 0);

	// a key step the same way
	const float before = volume;
	fixture.down(slider_at(fixture, before / 100.f));
	fixture.up(slider_at(fixture, before / 100.f));
	fixture.key_down(VK_LEFT);
	fixture.frame(draw);
	FGUI_CHECK(volume == before - 1.f);
	shown = false;
	fixture.frame(draw);
	FGUI_CHECK(ui.output().m_lost_id == id_of({ "w", "volume" }));
	shown = true;
	slider = {};
	fixture.key_up(VK_LEFT);
	fixture.frame(draw);
	FGUI_CHECK(slider.is(0, 0, 0));

	// a button that is gone at the release
	const auto on_a = fixture.middle(ui_part::button, 0);
	fixture.down(on_a);
	fixture.frame(draw);
	a_shown = false;
	fixture.frame(draw);
	a_shown = true;
	fixture.frame(draw);
	fixture.up(on_a);
	fixture.frame(draw);
	FGUI_CHECK(a.m_activated == 0);

	// the focus goes to the next one
	a_shown = false;
	fixture.frame(draw);
	fixture.frame(draw);
	FGUI_CHECK(last_b.m_focused);
	fixture.key(VK_RETURN);
	fixture.frame(draw);
	FGUI_CHECK(b.m_activated == 1);
	fixture.frame([] {});
	FGUI_CHECK(!ui.output().m_wants_keyboard && !ui.output().m_wants_mouse);
}

// L4: memory is bounded, and what the user set up survives
FGUI_TEST(ui_store) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	s_panel panel{ fixture };
	bool with_group = true;
	int next = 0, per_frame = 0;
	const auto draw = [&] {
		panel([&] {
			if (with_group)
				if (auto group = ui.group("group", "Group"))
					ui.label("Content");
			for (int i = 0; i < per_frame; ++i)
				ui.button(next++, "x");
		});
	};
	fixture.settle(draw);
	const float open_height = static_cast<float>(fixture.part(ui_part::group).m_bounds.height());
	fixture.click(fixture.middle(fixture.part(ui_part::group).m_inner));
	fixture.frame(draw);
	FGUI_CHECK(fixture.part(ui_part::group).m_value == 0.f && fixture.part(ui_part::group).m_bounds.height() < open_height);

	with_group = false;
	per_frame = 1000;
	for (int i = 0; i < 100; ++i) {
		fixture.frame(draw);
		FGUI_CHECK(ui.stats().m_entries <= 4096 && ui.stats().m_problem_count == 0);
	}
	FGUI_CHECK(next == 100000);
	with_group = true;
	per_frame = 0;
	fixture.frame(draw);
	FGUI_CHECK(fixture.part(ui_part::group).m_value == 0.f);

	// more at once than there is room for. the rest is drawn and reported, and does not react
	c_ui_fixture crowded(1.f, { 64 });
	s_panel tight{ crowded, s_rectf::from_edges(0, 0, 400, 600) };
	s_ui_trace early, late;
	const auto crowd = [&] {
		tight([&] {
			for (int i = 0; i < 100; ++i)
				(i < 50 ? early : late).add(crowded.m_ui.item(i, ui_role::button, { 0.f, 4.f }).m_id ? s_ui_result{} : s_ui_result{ true });
		});
	};
	crowded.frame(crowd);
	crowded.frame(crowd);
	FGUI_CHECK(early.m_changed == 0 && late.m_changed > 0);
	FGUI_CHECK(crowded.m_ui.stats().m_problem_count > 0 && crowded.m_ui.problem(0).m_problem == ui_problem::entries_full);
	FGUI_CHECK(crowded.m_ui.stats().m_entries <= 64 && crowded.m_ui.stats().m_items == 100);

	// windows and scopes are fixed arrays as well
	c_ui_fixture many;
	const auto windows = [&] {
		int open = 0;
		for (int i = 0; i < 40; ++i)
			if (auto opened = many.m_ui.window(i, "x"))
				++open;
		return open;
	};
	for (int i = 0; i < 3; ++i)
		many.frame([&] { FGUI_CHECK(windows() == 32); });
	FGUI_CHECK(many.m_ui.stats().m_problem_count == 8 && many.m_ui.problem(0).m_problem == ui_problem::entries_full);
	many.frame([] {});
	many.frame([] {});
	many.frame([&] {
		const auto another = many.m_ui.window("another", "x");
		FGUI_CHECK(another);
	});
	many.frame([&] {
		std::vector<c_ui_scope> scopes;
		for (int i = 0; i < 70; ++i)
			scopes.push_back(many.m_ui.push_id(i));
		FGUI_CHECK(scopes[63] && !scopes[64]);
		while (!scopes.empty())
			scopes.pop_back();
	});
	FGUI_CHECK(many.m_ui.stats().m_problem_count == 6);
}

// L5: an exception unwinds everything that was open
FGUI_TEST(ui_unwind) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	s_panel panel{ fixture };
	bool fails = false, guarded = false;
	const auto content = [&] {
		auto group = ui.group("group", "Group");
		auto locked = ui.disabled();
		auto color = ui.override_color(ui_color::accent, { 1.f, 0.f, 0.f });
		auto metric = ui.override_metric(&s_ui_metrics::m_row, 60.f);
		auto id = ui.push_id("deep");
		ui.button("a", "A");
		if (fails)
			throw std::runtime_error("application");
		ui.button("b", "B");
	};
	const auto draw = [&] {
		panel([&] {
			try {
				content();
			} catch (const std::runtime_error&) {
				if (!guarded)
					throw;
			}
			ui.button("after", "After");
		});
	};
	const auto same = [](const s_draw_list& a, const s_draw_list& b) {
		return std::equal(a.instances.begin(), a.instances.end(), b.instances.begin(), b.instances.end(), [](const auto& x, const auto& y) { return !std::memcmp(&x, &y, sizeof(x)); }) &&
			std::equal(a.cmds.begin(), a.cmds.end(), b.cmds.begin(), b.cmds.end(), [](const auto& x, const auto& y) {
				return x.texture == y.texture && x.scissor == y.scissor && x.first_instance == y.first_instance && x.instance_count == y.instance_count;
			});
	};
	fixture.settle(draw);
	const auto clean = fixture.m_backend->m_list;
	const auto after = fixture.part(ui_part::button, 2).m_bounds;

	// the frame is lost
	fails = true;
	bool thrown = false;
	try {
		fixture.frame(draw);
	} catch (const std::runtime_error&) {
		thrown = true;
	}
	FGUI_CHECK(thrown);
	fixture.m_renderer->abandon_frame();
	fails = false;
	fixture.frame(draw);
	FGUI_CHECK(ui.stats().m_problem_count == 0 && same(fixture.m_backend->m_list, clean));

	// the application goes on after the group, enabled, in its own style and place
	fails = guarded = true;
	fixture.frame(draw);
	FGUI_CHECK(ui.stats().m_problem_count == 0);
	const auto& rest = fixture.part(ui_part::button, 1);
	FGUI_CHECK(rest.m_enabled && rest.m_bounds.height() == after.height() && rest.m_bounds.m_left == after.m_left);
	FGUI_CHECK(ui.style().m_metrics.m_row == s_ui_metrics{}.m_row);
	fails = false;
	fixture.frame(draw);
	FGUI_CHECK(same(fixture.m_backend->m_list, clean));

	// a frame that never ends leaves nothing open for the next, even if its scopes are still there
	{
		fixture.begin();
		const auto off = ui.disabled();
		const auto row = ui.override_metric(&s_ui_metrics::m_row, 60.f);
		fixture.m_renderer->abandon_frame();
		fixture.frame(draw);
		FGUI_CHECK(same(fixture.m_backend->m_list, clean));
	}

	// one that outlives its frame closes nothing of the next
	fixture.begin();
	auto stale = std::make_unique<c_ui_scope>(ui.push_id("stale"));
	fixture.end();
	FGUI_CHECK(ui.stats().m_problem_count == 1 && ui.problem(0).m_problem == ui_problem::frame_misuse);
	fixture.frame([&] {
		panel([&] {
			stale.reset();
			FGUI_CHECK(ui.item("still", ui_role::button).m_id == id_of({ "w", "still" }));
		});
	});
	FGUI_CHECK(ui.stats().m_problem_count == 0);

	// outside of a frame or window nothing is drawn and nothing breaks
	const auto refused = [](const c_ui_scope& scope) { return !scope; };
	FGUI_CHECK(!ui.button("a", "A").m_activated && refused(ui.window("w", "x")) && refused(ui.disabled()));
	fixture.frame([&] {
		ui.button("a", "A");
		FGUI_CHECK(!ui.item("b", ui_role::button).m_visible && refused(ui.group("c", "C")));
	});
	FGUI_CHECK(ui.stats().m_problem_count == 3 && fixture.m_backend->m_list.instances.empty());
}

// L19, L30: a value changes only by the user, and an edit ends once
FGUI_TEST(ui_idle_value) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	s_panel panel{ fixture };
	float value = 7.3f, odd = std::numeric_limits<float>::quiet_NaN(), wide = 500.f;
	int whole = 3;
	s_ui_trace trace, others;
	const auto draw = [&] {
		panel([&] {
			trace.add(ui.slider("value", "Value", value, { 0.f, 10.f, 1.f }));
			others.add(ui.slider("odd", "Odd", odd, { 0.f, 10.f, 1.f }));
			others.add(ui.slider("wide", "Wide", wide, { 0.f, 10.f, 1.f }));
			others.add(ui.slider("whole", "Whole", whole, { 0.f, 10.f }));
		});
	};
	for (int i = 0; i < 10; ++i)
		fixture.frame(draw);
	FGUI_CHECK(value == 7.3f && odd != odd && wide == 500.f && whole == 3);
	FGUI_CHECK(trace.is(0, 0, 0) && others.is(0, 0, 0) && ui.stats().m_problem_count == 0);

	// touching the blade is no edit. it stands at 7, where the value is shown
	const auto blade = slider_at(fixture, 0.7f);
	fixture.down(blade);
	fixture.frame(draw);
	fixture.up(blade);
	fixture.frame(draw);
	FGUI_CHECK(value == 7.3f && trace.is(0, 0, 0));

	// changed in every frame that moved it, saved once
	fixture.down(blade);
	for (int i = 1; i <= 5; ++i) {
		fixture.move(slider_at(fixture, 0.7f - i * 0.1f));
		fixture.frame(draw);
		FGUI_CHECK(close_to(value, 7.f - i));
	}
	fixture.frame(draw);
	fixture.up(slider_at(fixture, 0.2f));
	fixture.frame(draw);
	FGUI_CHECK(value == 2.f && trace.is(5, 1, 0));

	// back where the drag began, with the blade still under the pointer
	trace = {};
	value = 2.f;
	fixture.down(slider_at(fixture, 0.2f));
	fixture.move(slider_at(fixture, 0.5f));
	fixture.frame(draw);
	fixture.move(slider_at(fixture, 0.2f));
	fixture.frame(draw);
	fixture.up(slider_at(fixture, 0.2f));
	fixture.frame(draw);
	FGUI_CHECK(value == 2.f && trace.is(2, 0, 0));

	// a held key is one edit as well
	trace = {};
	fixture.key_down(VK_RIGHT);
	fixture.frame(draw);
	for (int i = 0; i < 4; ++i) {
		fixture.key_down(VK_RIGHT, 0, true);
		fixture.frame(draw);
	}
	fixture.key_up(VK_RIGHT);
	fixture.frame(draw);
	FGUI_CHECK(value == 7.f && trace.is(5, 1, 0));
	struct s_step { uint8_t m_key; float m_expected; };
	for (const auto& [key, expected] : { s_step{ VK_HOME, 0.f }, { VK_DOWN, 0.f }, { VK_UP, 1.f }, { VK_PRIOR, 10.f }, { VK_NEXT, 0.f }, { VK_END, 10.f } }) {
		fixture.key(key);
		fixture.frame(draw);
		FGUI_CHECK(value == expected);
	}

	// a range that cannot be drawn is reported and left alone
	fixture.frame([&] { panel([&] { ui.slider("value", "Value", value, { 5.f, 5.f }); }); });
	FGUI_CHECK(value == 10.f && ui.stats().m_problem_count == 1 && ui.problem(0).m_problem == ui_problem::bad_range);
}

// L14, L16: order, wrapping, one activation, and a focus that never changes a value by arriving
FGUI_TEST(ui_tab) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	s_panel panel{ fixture };
	const auto locked_row = [&] {
		auto locked = ui.disabled();
		return ui.button("c", "C");
	};
	bool checked = false;
	float volume = 50.f;
	s_ui_trace a, check;
	int focused = -1, others = 20;
	bool ring = false;
	const auto draw = [&] {
		focused = -1;
		panel([&] {
			const auto look = [&](int index, const s_ui_result& result) {
				if (result.m_focused)
					focused = index;
				return result;
			};
			a.add(look(0, ui.button("a", "A")));
			check.add(look(1, ui.checkbox("b", "B", checked)));
			look(2, locked_row());
			look(3, ui.slider("d", "D", volume, percent));
			for (int i = 0; i < others; ++i)
				look(4 + i, ui.button(i, "x"));
		});
		ring = fixture.count(ui_part::focus) == 1;
	};
	const auto press = [&](uint8_t key, uint8_t modifiers = 0) {
		fixture.key(key, modifiers);
		fixture.frame(draw);
	};
	fixture.settle(draw);
	// with the keyboard alone from the start, but not after a press outside until one inside
	press(VK_TAB);
	FGUI_CHECK(focused == 0 && ring && ui.event_used(0));
	fixture.click(nowhere);
	fixture.frame(draw);
	press(VK_TAB);
	FGUI_CHECK(focused == -1 && !ui.event_used(0));
	fixture.click(background_of_title);
	fixture.frame(draw);
	FGUI_CHECK(focused == -1);
	for (int expected : { 0, 1, 3, 4 }) {
		press(VK_TAB);
		FGUI_CHECK(focused == expected && ring);
	}
	press(VK_TAB, modifier_shift);
	FGUI_CHECK(focused == 3 && volume == 50.f);
	press(VK_LEFT);
	FGUI_CHECK(focused == 3 && volume == 49.f);
	press(VK_LEFT, modifier_ctrl);
	FGUI_CHECK(volume == 49.f && !ui.event_used(0));

	// several in one frame, then round the end. what is scrolled out comes into view
	fixture.key(VK_TAB);
	fixture.key(VK_TAB);
	fixture.frame(draw);
	FGUI_CHECK(focused == 5);
	press(VK_TAB, modifier_shift);
	for (int i = 0; i < 3; ++i)
		press(VK_TAB, modifier_shift);
	FGUI_CHECK(focused == 0);
	press(VK_TAB, modifier_shift);
	FGUI_CHECK(focused == 3 + others);
	const auto view = s_rectf::from_edges(100, 140, 500, 400);
	const auto visible = [&] {
		const auto& mark = fixture.part(ui_part::focus).m_bounds;
		return mark.m_top >= view.m_top && mark.m_bottom <= view.m_bottom;
	};
	FGUI_CHECK(ring && visible());
	press(VK_TAB);
	FGUI_CHECK(focused == 0 && ring && visible());

	// once per press, however long it is held
	for (const uint8_t key : { uint8_t(VK_SPACE), uint8_t(VK_RETURN) }) {
		a = {};
		fixture.key_down(key);
		fixture.frame(draw);
		for (int i = 0; i < 5; ++i) {
			fixture.key_down(key, 0, true);
			fixture.frame(draw);
		}
		fixture.key_up(key);
		fixture.frame(draw);
		FGUI_CHECK(a.is(0, 0, 0, 1));
	}
	press(VK_TAB);
	press(VK_SPACE);
	FGUI_CHECK(checked && check.is(1, 1, 0, 1));

	// shortcuts of the system and the host pass by
	struct s_press { uint8_t m_key, m_modifiers; };
	for (const auto& [key, modifiers] : { s_press{ VK_RETURN, modifier_alt }, { VK_SPACE, modifier_ctrl }, { VK_TAB, modifier_alt }, { VK_SPACE, modifier_super } }) {
		press(key, modifiers);
		FGUI_CHECK(checked && focused == 1 && !ui.event_used(0));
	}

	// a press focuses without a ring, the next key shows it
	fixture.click(fixture.middle(ui_part::button, 0));
	fixture.frame(draw);
	FGUI_CHECK(focused == 0 && !ring);
	press(VK_TAB);
	FGUI_CHECK(focused == 1 && ring);

	// sorted differently, the focus stays with its control
	fixture.frame([&] {
		panel([&] {
			ui.button("a", "A");
			ui.button("new", "New");
			FGUI_CHECK(ui.checkbox("b", "B", checked).m_focused);
		});
	});
}

// L7, L8, L18
FGUI_TEST(ui_wheel) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	s_panel panel{ fixture };
	float volume = 50.f;
	const auto draw = [&] {
		panel([&] {
			ui.button("first", "First");
			ui.slider("volume", "Volume", volume, percent);
			for (int i = 0; i < 40; ++i)
				ui.label("Line");
			ui.label("Last");
		});
	};
	fixture.settle(draw);
	const auto raw = [&](int delta) {
		const auto over = slider_at(fixture, 0.8f);
		win32_input_translate(fixture.m_input, WM_MOUSEMOVE, 0, MAKELPARAM(static_cast<int>(over.m_x), static_cast<int>(over.m_y)));
		win32_input_translate(fixture.m_input, WM_MOUSEWHEEL, MAKEWPARAM(0, delta), 0);
		fixture.frame(draw);
	};
	const auto top = [&] { return fixture.part(ui_part::track).m_bounds.m_top; };
	fixture.m_log = true;
	const float start = top();
	raw(-WHEEL_DELTA / 4);
	FGUI_CHECK(close_to(top(), start - 24.f) && volume == 50.f);
	fixture.frame(draw);
	FGUI_CHECK(close_to(top(), start - 24.f));
	raw(WHEEL_DELTA / 4);
	FGUI_CHECK(close_to(top(), start));
	for (int i = 0; i < 3; ++i)
		fixture.wheel(background, -1.f / 12.f);
	fixture.frame(draw);
	FGUI_CHECK(close_to(top(), start - 24.f));

	// a slider in one frame, a page in the next: what is left over stays where it was
	fixture.wheel(background, 100.f);
	fixture.frame(draw);
	FGUI_CHECK(close_to(top(), start));
	fixture.wheel(background, -1.f);
	fixture.wheel(nowhere, -1.f);
	fixture.frame(draw);
	FGUI_CHECK(ui.event_used(0) && !ui.event_used(1));
	fixture.wheel(background, -1000.f);
	fixture.frame(draw);
	fixture.wheel(background, 0.5f);
	fixture.frame(draw);
	const auto thumb = fixture.part(ui_part::scroll_thumb).m_bounds;
	FGUI_CHECK(thumb.m_bottom < 399.f && thumb.m_top > 140.f);

	// the thumb follows the pointer by its grab point, up to both ends
	const auto hold = fixture.middle(thumb);
	fixture.down(hold);
	fixture.move({ hold.m_x, 0.f });
	fixture.frame(draw);
	FGUI_CHECK(close_to(top(), start) && close_to(fixture.part(ui_part::scroll_thumb).m_bounds.m_top, 144.f));
	fixture.wheel({ hold.m_x, 0.f }, -1.f); // not while something is dragged
	fixture.frame(draw);
	FGUI_CHECK(close_to(top(), start));
	fixture.move(hold);
	fixture.up(hold);
	fixture.frame(draw);
	FGUI_CHECK(close_to(fixture.part(ui_part::scroll_thumb).m_bounds.m_top, thumb.m_top, 0.6f));

	// an area in an area. the inner one goes first and passes on what it cannot take
	float inner_top = 0.f, outer_top = 0.f, after_top = 0.f;
	const auto nested = [&] {
		panel([&] {
			outer_top = ui.item("before", ui_role::none).m_bounds.m_top;
			if (auto area = ui.scroll_area("inner", 100.f))
				inner_top = ui.item("inside", ui_role::none, { 0.f, 200.f }).m_bounds.m_top;
			after_top = ui.item("after", ui_role::none, { 0.f, 400.f }).m_bounds.m_top;
		});
	};
	fixture.wheel(background, 100.f);
	fixture.settle(nested);
	const float inner_start = inner_top, outer_start = outer_top;
	FGUI_CHECK(close_to(inner_start, outer_start + 28.f + 4.f) && close_to(after_top, outer_start + 32.f + 104.f));
	const s_pointf over_inner(300.f, outer_start + 80.f);
	fixture.wheel(over_inner, -1.f);
	fixture.frame(nested);
	FGUI_CHECK(close_to(inner_top, inner_start - 96.f) && close_to(outer_top, outer_start));
	fixture.wheel(over_inner, -1.f); // 8 are left inside: 200 and the padding of 4 below it in 100
	fixture.frame(nested);
	FGUI_CHECK(close_to(outer_top, outer_start - 88.f) && close_to(inner_top, inner_start - 104.f - 88.f));

	// a control over the bar, which only a custom one can be, does not take it away
	float covered_top = 0.f;
	const auto covered = [&] {
		panel([&] {
			covered_top = ui.item("tall", ui_role::none, { 0.f, 900.f }).m_bounds.m_top;
			s_ui_record cover;
			cover.m_id = 1;
			cover.m_hit = s_rectf::from_edges(0, 0, 800, 600);
			cover.m_flags = record_enabled | record_press;
			s_ui_access::state(ui).add_record(cover);
		});
	};
	fixture.wheel(background, 100.f);
	fixture.settle(covered);
	const float covered_start = covered_top;
	const auto grip = fixture.middle(ui_part::scroll_thumb);
	fixture.down(grip);
	fixture.move(at(grip, 0.f, 30.f));
	fixture.frame(covered);
	FGUI_CHECK(covered_top < covered_start - 30.f);
	fixture.up(at(grip, 0.f, 30.f));
	fixture.wheel(background, 100.f);
	fixture.frame(covered);

	// without a height it takes what is left of the window
	fixture.wheel(background, 100.f);
	fixture.settle([&] {
		panel([&] {
			ui.button("above", "Above");
			auto area = ui.scroll_area("rest");
			ui.item("inside", ui_role::none, { 0.f, 900.f });
		});
	});
	const auto& bar = fixture.part(ui_part::scroll_thumb).m_bounds;
	FGUI_CHECK(fixture.count(ui_part::scroll_thumb) == 1 && close_to(bar.m_top, 140.f + 12.f + 32.f - 4.f + 4.f) && close_to(bar.m_left, 500.f - 13.f) && close_to(bar.m_right, 500.f - 1.f));
}

// L20, L21
FGUI_TEST(ui_window_drag) {
	c_ui_fixture fixture(1.5f);
	auto& ui = fixture.m_ui;
	s_rectf back = s_rectf::from_edges(100, 100, 400, 300), front = s_rectf::from_edges(200, 150, 500, 350);
	s_ui_trace on_back, on_front;
	bool front_open = true;
	const auto draw = [&] {
		s_ui_window_desc desc;
		desc.m_placement = &back;
		if (auto opened = ui.window("back", "Back", desc))
			on_back.add(ui.button("x", "X"));
		desc.m_placement = &front;
		desc.m_open = &front_open;
		if (auto opened = ui.window("front", "Front", desc))
			on_front.add(ui.button("x", "X"));
	};
	const auto in_front = [&](const s_rectf& a, const s_rectf& b) { return fixture.drawn_before(a) > fixture.drawn_before(b); };
	fixture.settle(draw);
	FGUI_CHECK(in_front(front, back));

	// half pixels: 24 steps of one target pixel are 16 units
	const s_pointf grab(150.f, 110.f);
	fixture.down(grab);
	fixture.frame(draw);
	const auto pixel_width = [&] {
		const auto& bounds = fixture.part(ui_part::window, 0).m_bounds;
		return std::round(bounds.m_right * 1.5f) - std::round(bounds.m_left * 1.5f);
	};
	for (int i = 1; i <= 24; ++i) {
		fixture.move(at(grab, static_cast<float>(i) / 1.5f));
		fixture.frame(draw);
		FGUI_CHECK(close_to(back.m_left, 100.f + i / 1.5f) && close_to(back.m_top, 100.f) && pixel_width() == 450.f);
	}
	// in both directions, and not further than the pointer
	fixture.move(grab);
	fixture.frame(draw);
	FGUI_CHECK(close_to(back.m_left, 100.f) && close_to(back.m_right, 400.f) && close_to(back.m_bottom, 300.f));

	// the title bar stays within reach, and the pointer keeps its place in it on the way back
	fixture.move(at(grab, -2000.f, -2000.f));
	fixture.frame(draw);
	FGUI_CHECK(close_to(back.m_right, 48.f) && close_to(back.m_top, 0.f));
	fixture.move(at(grab, 3000.f, 3000.f));
	fixture.frame(draw);
	FGUI_CHECK(close_to(back.m_left, 800.f - 48.f) && close_to(back.m_top, 600.f - 40.f));
	fixture.move(grab);
	fixture.up(grab);
	fixture.move(at(grab, 50.f));
	fixture.frame(draw);
	FGUI_CHECK(close_to(back.m_left, 100.f) && close_to(back.m_top, 100.f));
	fixture.move(at(grab, 80.f));
	fixture.frame(draw);
	FGUI_CHECK(close_to(back.m_left, 100.f));

	// wherever it is put it keeps its size in pixels, here 450.75
	for (int i = 0; i <= 20; ++i) {
		back = s_rectf::from_edges(100.f + i * 0.1f, 100.f, 400.5f + i * 0.1f, 300.f);
		fixture.frame(draw);
		FGUI_CHECK(pixel_width() == 451.f);
	}
	back = s_rectf::from_edges(100, 100, 400, 300);
	fixture.frame(draw);

	// the press has raised it before that frame was drawn. where both lie, only the upper one reacts
	FGUI_CHECK(in_front(back, front));
	fixture.click({ 450.f, 340.f });
	fixture.frame(draw);
	FGUI_CHECK(in_front(front, back));
	const auto hidden = fixture.middle(ui_part::button, 0);
	FGUI_CHECK(front.contains(hidden));
	fixture.click(hidden);
	fixture.frame(draw);
	FGUI_CHECK(on_back.m_activated == 0);

	// Ctrl + Tab reaches the other window and its first control
	fixture.key(VK_TAB, modifier_ctrl);
	fixture.frame(draw);
	FGUI_CHECK(in_front(back, front));
	fixture.key(VK_RETURN);
	fixture.frame(draw);
	FGUI_CHECK(on_back.m_activated == 1 && on_front.m_activated == 0);
	fixture.key(VK_TAB, modifier_ctrl | modifier_shift);
	fixture.key(VK_RETURN);
	fixture.frame(draw);
	FGUI_CHECK(in_front(front, back) && on_front.m_activated == 1);

	// a placement that makes no sense gives the default instead
	fixture.click({ 482.f, 170.f });
	fixture.frame(draw);
	FGUI_CHECK(!front_open && fixture.count(ui_part::window) == 1);
	back = s_rectf::from_edges(std::numeric_limits<float>::quiet_NaN(), 0, 5, 5);
	front_open = true;
	fixture.frame(draw);
	FGUI_CHECK(fixture.count(ui_part::window) == 2 && !fixture.part(ui_part::window, 0).m_bounds.empty());
	fixture.frame([&] {
		if (auto opened = ui.window("own", "Own")) {}
	});
	const auto& own = fixture.part(ui_part::window).m_bounds;
	FGUI_CHECK(close_to(static_cast<float>(own.width()), 480.f) && close_to(static_cast<float>(own.height()), 360.f));
}

// L29
FGUI_TEST(ui_quiet_frame) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	s_panel panel{ fixture };
	bool checked = true;
	float volume = 42.f;
	const std::string long_text(60, 'm');
	const auto draw = [&] {
		panel([&] {
			if (auto group = ui.group("group", "Group")) {
				ui.label("A label");
				ui.label(long_text);
				ui.checkbox("check", "Check", checked);
				ui.slider("volume", "Volume", volume, percent);
				ui.button("button", "Button");
				for (int i = 0; i < 40; ++i) {
					auto id = ui.push_id(i);
					ui.checkbox("row", "Row", checked);
				}
			}
		});
	};
	fixture.settle(draw);
	fixture.m_log = fixture.m_backend->m_keep = false;
	fixture.frame(draw);
	const auto before = allocations;
	for (int i = 0; i < 60; ++i) {
		fixture.move({ 150.f + i * 5.f, 150.f + i * 4.f });
		fixture.frame(draw);
		if (ui.stats().m_measured || allocations != before)
			std::printf("frame %d: %u measured, %zu allocations\n", i, ui.stats().m_measured, allocations - before);
		FGUI_CHECK(ui.stats().m_measured == 0 && allocations == before);
	}

	// and it can sleep once the transitions are over
	fixture.move(nowhere);
	for (int i = 0; i < 30; ++i)
		fixture.frame(draw);
	FGUI_CHECK(ui.output().m_redraw_after < 0.f && ui.stats().m_transitions == 0);
	fixture.m_log = true;
	fixture.frame(draw);
	fixture.move(fixture.middle(ui_part::check));
	fixture.frame(draw);
	FGUI_CHECK(ui.output().m_redraw_after == 0.f && ui.stats().m_transitions == 1);

	// a cut or second line never reaches past its place, whatever the bytes are
	s_rectf cell = s_rectf::from_edges(150, 200, 230, 224);
	fixture.m_backend->m_keep = true;
	for (const std::string_view text : { std::string_view("a rather long text"), std::string_view("two\nlines"), std::string_view("\xc3\xa4\xc3\xa4\xc3\xa4\xc3\xa4\xc3\xa4\xc3\xa4\xc3\xa4\xc3\xa4\xc3\xa4\xc3\xa4\xc3\xa4"),
			std::string_view("\x80\x80\x80\x80\x80\x80\x80\x80\x80\x80\x80\x80\x80\x80\x80"), std::string_view("\r\n") }) {
		fixture.frame([&] { panel([&] { ui.draw_text(cell, text); }); });
		size_t glyphs = 0;
		constexpr uint32_t text_quad = 5;
		for (const auto& shape : fixture.m_backend->m_list.instances)
			if (shape.shape_type == text_quad && shape.pos.y > cell.m_top - 4.f) {
				++glyphs;
				FGUI_CHECK(shape.pos.x >= cell.m_left - 1.f && shape.pos.x + shape.size.x <= cell.m_right + 2.f && shape.pos.y + shape.size.y <= cell.m_bottom + 4.f);
			}
		std::printf("%zu glyphs of %zu bytes\n", glyphs, text.size());
		FGUI_CHECK(text == "\r\n" ? glyphs == 0 : glyphs > 2);
	}

	// one text in two widths keeps both results
	const auto cells = [&] {
		panel([&] {
			for (const float width : { 80.f, 40.f })
				ui.draw_text(s_rectf::from_edges(150, 200, 150 + width, 224), "a rather long text");
		});
	};
	fixture.frame(cells);
	fixture.frame(cells);
	FGUI_CHECK(ui.stats().m_measured == 0);
	fixture.frame([&] { panel([&] { ui.draw_text(s_rectf::from_edges(150, 200, 190, 224), "a rather long text"); }); });
	for (const auto& shape : fixture.m_backend->m_list.instances)
		FGUI_CHECK(shape.shape_type != 5 || shape.pos.y < cell.m_top - 4.f || shape.pos.x + shape.size.x <= 192.f);
}

FGUI_TEST(ui_output) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	s_panel panel{ fixture };
	s_ui_trace trace;
	const auto draw = [&] {
		panel([&] { trace.add(ui.button("a", "A")); });
	};
	fixture.settle(draw);
	FGUI_CHECK(!ui.output().m_wants_mouse && !ui.output().m_wants_keyboard);
	const auto button = fixture.middle(ui_part::button);

	fixture.move(nowhere);
	fixture.move(button);
	fixture.down(button);
	fixture.up(button);
	fixture.key(VK_F1);
	fixture.frame(draw);
	// the two moves are one, then down, up, key down and key up
	FGUI_CHECK(ui.event_used(0) && ui.event_used(1) && ui.event_used(2) && !ui.event_used(3) && !ui.event_used(4) && !ui.event_used(5));
	FGUI_CHECK(ui.output().m_wants_mouse && ui.output().m_wants_keyboard);

	// held outside of the window it is still ours
	fixture.down(button);
	fixture.move(nowhere);
	fixture.frame(draw);
	FGUI_CHECK(ui.output().m_wants_mouse && ui.event_used(0) && ui.event_used(1));
	fixture.up(nowhere);
	fixture.frame(draw);
	FGUI_CHECK(!ui.output().m_wants_mouse && ui.event_used(0));

	// a press outside gives the keys back, and belongs to the host over the ui as well
	for (const uint8_t which : { uint8_t(0), uint8_t(1) }) {
		fixture.down(nowhere, which);
		fixture.frame(draw);
		FGUI_CHECK(!ui.event_used(0));
		fixture.move(button);
		fixture.frame(draw);
		FGUI_CHECK(!ui.output().m_wants_mouse && !ui.event_used(0));
		fixture.up(button, which);
		fixture.frame(draw);
		FGUI_CHECK(ui.output().m_wants_mouse && !ui.event_used(0) && !ui.output().m_wants_keyboard);
	}
	fixture.key(VK_TAB);
	fixture.key(VK_RETURN);
	fixture.frame(draw);
	FGUI_CHECK(!ui.event_used(0) && !ui.event_used(2) && trace.m_activated == 1);

	// other buttons over the ui are ours, but nobody's
	fixture.down(button, 1);
	fixture.up(nowhere, 1);
	fixture.frame(draw);
	FGUI_CHECK(ui.event_used(0) && ui.event_used(1) && trace.m_activated == 1);

	// two ui frames in one renderer frame
	fixture.click(button);
	fixture.m_renderer->begin_frame();
	for (int i = 0; i < 2; ++i) {
		ui.begin_frame(*fixture.m_renderer, 0.f);
		draw();
		ui.end_frame();
	}
	fixture.m_renderer->end_frame();
	FGUI_CHECK(trace.m_activated == 2 && ui.stats().m_problem_count == 1 && ui.problem(0).m_problem == ui_problem::frame_misuse);
	fixture.click(button);
	fixture.frame(draw);
	FGUI_CHECK(trace.m_activated == 3);
}

// the input of a skipped frame is gone afterwards, so the ui has to see it there
FGUI_TEST(ui_skipped) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	s_panel panel{ fixture };
	s_ui_trace trace;
	const auto draw = [&] {
		panel([&] {
			if (auto group = ui.group("g", "G"))
				trace.add(ui.button("a", "A"));
		});
	};
	fixture.settle(draw);
	const auto button = fixture.middle(ui_part::button);
	fixture.down(button);
	fixture.frame(draw);
	fixture.m_backend->skip(true);
	fixture.m_backend->m_list = {};
	fixture.up(button);
	fixture.frame(draw);
	FGUI_CHECK(fixture.m_backend->m_list.instances.empty());
	FGUI_CHECK(trace.m_activated == 1);
	fixture.m_backend->skip(false);
	fixture.frame(draw);
	FGUI_CHECK(trace.m_activated == 1 && fixture.part(ui_part::button).m_press < 1.f && ui.stats().m_problem_count == 0);
	fixture.click(button);
	fixture.frame(draw);
	FGUI_CHECK(trace.m_activated == 2);

	// a minimized window has no size, that moves and scrolls nothing
	float top = 0.f;
	const auto own = [&] {
		if (auto opened = ui.window("own", "Own"))
			top = ui.item("tall", ui_role::none, { 0.f, 2000.f }).m_bounds.m_top;
	};
	fixture.frame(own);
	fixture.settle(own);
	fixture.wheel(fixture.middle(ui_part::window), -10.f);
	fixture.frame(own);
	const float before = top;
	fixture.m_backend->m_width = fixture.m_backend->m_height = 0;
	fixture.frame(own);
	fixture.frame(own);
	fixture.m_backend->m_width = 800;
	fixture.m_backend->m_height = 600;
	fixture.frame(own);
	FGUI_CHECK(close_to(top, before));
}

// R2: a size that is not known yet delays by one frame, however deep it is
FGUI_TEST(ui_first_frames) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	s_panel panel{ fixture };
	int rows = 3;
	const auto draw = [&] {
		panel([&] {
			if (auto a = ui.group("a", "A"))
				if (auto b = ui.group("b", "B"))
					if (auto c = ui.group("c", "C"))
						for (int i = 0; i < rows; ++i)
							ui.button(i, "x");
			ui.button("after", "After");
		});
	};
	const auto picture = [&] {
		std::vector<s_rectf> bounds;
		for (const auto& paint : fixture.m_parts)
			bounds.push_back(paint.m_bounds);
		return bounds;
	};
	const auto same = [](const std::vector<s_rectf>& a, const std::vector<s_rectf>& b) {
		return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const s_rectf& x, const s_rectf& y) {
			return close_to(x.m_left, y.m_left) && close_to(x.m_top, y.m_top) && close_to(x.m_right, y.m_right) && close_to(x.m_bottom, y.m_bottom);
		});
	};
	// new, then longer than the window, then shorter again
	for (const int count : { 3, 30, 2 }) {
		rows = count;
		fixture.frame(draw);
		FGUI_CHECK(ui.output().m_redraw_after == 0.f);
		fixture.frame(draw);
		const auto second = picture();
		for (int i = 0; i < 3; ++i)
			fixture.frame(draw);
		FGUI_CHECK(same(second, picture()) && ui.output().m_redraw_after < 0.f);
	}
}

// P10-003: another look, the same sequence of values
FGUI_TEST(ui_custom) {
	struct s_row {
		int m_changed, m_committed, m_cancelled;
		float m_value;
		bool operator==(const s_row& o) const { return m_changed == o.m_changed && m_committed == o.m_committed && m_cancelled == o.m_cancelled && m_value == o.m_value; }
	};
	const auto run = [](bool custom, bool manual = false) {
		c_ui_fixture fixture;
		auto& ui = fixture.m_ui;
		s_panel panel{ fixture };
		float gain = 0.5f;
		std::vector<s_row> rows;
		s_rectf track;
		const auto draw = [&] {
			panel([&] {
				s_ui_result result;
				if (custom) {
					const auto item = manual ? ui.item_at("gain", ui_role::slider, s_rectf::from_edges(12.f, 20.f, 300.f, 38.f)) : ui.item("gain", ui_role::slider, { 0.f, 18.f });
					track = item.m_bounds;
					result = ui.slider_behavior(item, track, gain, {});
					FGUI_CHECK(item.m_visible && &ui.renderer() == fixture.m_renderer.get());
					ui.renderer().draw_quad_desc({ item.m_bounds, ui.color(item.m_active ? ui_color::accent : ui_color::accent_deep) });
				} else {
					result = ui.slider("gain", {}, gain);
				}
				rows.push_back({ result.m_changed, result.m_committed, result.m_cancelled, gain });
			});
			if (!custom) {
				track = fixture.part(ui_part::track).m_bounds;
				track.m_left += 2.f;
				track.m_right -= 2.f;
			}
		};
		fixture.settle(draw);
		const auto to = [&](float share) { return s_pointf(track.m_left + share * static_cast<float>(track.width()), fixture.middle(track).m_y); };
		const auto step = [&](auto&& action) {
			action();
			fixture.frame(draw);
		};
		step([&] { fixture.down(to(0.f)); });
		step([&] { fixture.move(to(1.f)); });
		step([&] { fixture.up(to(1.f)); });
		step([&] { fixture.key_down(VK_LEFT); });
		step([&] { fixture.key_down(VK_LEFT, 0, true); });
		step([&] { fixture.key_up(VK_LEFT); });
		step([&] { fixture.down(to(0.f)); });
		step([&] { fixture.key(VK_ESCAPE); });
		step([&] { fixture.up(to(0.5f)); });
		return rows;
	};
	const auto standard = run(false), own = run(true);
	for (size_t i = 0; i < own.size(); ++i)
		std::printf("%zu: %d %d %d %g, %d %d %d %g\n", i, standard[i].m_changed, standard[i].m_committed, standard[i].m_cancelled, standard[i].m_value, own[i].m_changed, own[i].m_committed, own[i].m_cancelled, own[i].m_value);
	FGUI_CHECK(standard == own);
	FGUI_CHECK(standard == run(true, true));
	FGUI_CHECK(standard.back().m_value == 0.98f);

	for (const float scale : { 1.f, 1.25f, 2.f }) {
		c_ui_fixture fixture(scale);
		auto& ui = fixture.m_ui;
		s_panel panel{ fixture };
		s_ui_item button;
		s_rectf lane, after;
		int clicks = 0;
		bool disabled = false, shown = true, modal = false;
		auto local = s_rectf::from_edges(8.f, 2.f, 108.f, 26.f);
		const auto draw = [&] {
			panel([&] {
				if (auto row = ui.row("line", { s_ui_track::fixed(140.f), s_ui_track::flex() })) {
					lane = ui.item("lane", ui_role::none).m_bounds;
					if (shown) {
						auto locked = ui.disabled(disabled);
						button = ui.item_at("custom", ui_role::button, local);
						clicks += ui.button_behavior(button).m_activated;
					}
					after = ui.item("after", ui_role::button).m_bounds;
				}
				if (modal) {
					ui.open_popup("dialog");
					modal = false;
				}
				s_ui_popup_desc dialog;
				dialog.m_modal = true;
				if (auto popup = ui.popup("dialog", dialog))
					ui.button("inside", "Inside");
			});
		};
		fixture.settle(draw);
		FGUI_CHECK(button.m_visible && button.m_id == id_of({ "w", "line", "custom" }));
		FGUI_CHECK(close_to(button.m_bounds.m_left, lane.m_left + 8.f) && close_to(button.m_bounds.m_top, lane.m_top + 2.f));
		FGUI_CHECK(after.m_top == lane.m_top && close_to(after.m_left, lane.m_right + ui.metrics().m_control_gap));
		fixture.key(VK_TAB);
		fixture.frame(draw);
		FGUI_CHECK(button.m_show_focus && ui.event_used(0) && ui.output().m_wants_keyboard);
		fixture.key(VK_SPACE);
		fixture.frame(draw);
		FGUI_CHECK(clicks == 1 && ui.event_used(0) && ui.event_used(1));
		const auto point = fixture.middle(button.m_bounds);
		fixture.click(point);
		fixture.frame(draw);
		FGUI_CHECK(clicks == 2 && button.m_focused && !button.m_show_focus && ui.event_used(1) && ui.event_used(2));
		for (int i = 0; i < 3; ++i) {
			fixture.down(point);
			fixture.frame(draw);
			FGUI_CHECK(button.m_active);
			disabled = i == 0;
			shown = i != 1;
			const auto good = local;
			if (i == 2)
				local.m_right = std::numeric_limits<float>::infinity();
			fixture.frame(draw);
			if (i == 2)
				FGUI_CHECK(!button.m_id && !button.m_enabled && !button.m_visible);
			disabled = false;
			shown = true;
			local = good;
			fixture.frame(draw);
			fixture.up(point);
			fixture.frame(draw);
			FGUI_CHECK(!button.m_active && clicks == 2);
		}
		modal = true;
		fixture.settle(draw);
		fixture.click(point);
		fixture.frame(draw);
		FGUI_CHECK(clicks == 2 && !button.m_hovered && ui.event_used(1));
	}
}

// H3, M1: the slot that text fields and shortcut capture will use. the fields here have no look, they only read their events
FGUI_TEST(ui_exclusive) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	auto& state = s_ui_access::state(ui);
	s_panel panel{ fixture };
	struct s_field {
		std::string m_got;
		int m_commits = 0, m_cancels = 0;
		uint64_t m_id = 0;
		bool is(std::string_view got, int commits, int cancels) const { return m_got == got && m_commits == commits && m_cancels == cancels; }
	} fields[2], box;
	const auto read = [&](s_field& field) {
		for (const auto& event : state.m_events) {
			const auto& raw = event.m_input;
			if (event.m_ended == field.m_id)
				++(event.m_ending == ui_ending::commit ? field.m_commits : field.m_cancels);
			if (event.m_owner != field.m_id)
				continue;
			if (raw.m_type == input_event_type::text)
				field.m_got += static_cast<char>(raw.m_codepoint);
			else if (raw.m_type == input_event_type::key_down)
				field.m_got += raw.m_key == VK_BACK ? '<' : raw.m_key == VK_TAB ? '>' : raw.m_key == VK_RETURN ? '!' : '?';
			else if (raw.m_type == input_event_type::mouse_down && raw.m_button > 1)
				field.m_got += '*';
		}
	};
	bool shown = true, capture = false, off = false;
	int saved_commits = -1;
	s_ui_trace save;
	const auto draw = [&] {
		panel([&] {
			const auto result = ui.button("save", "Save");
			save.add(result);
			if (result.m_activated)
				saved_commits = fields[0].m_commits; // what an application would write now
			for (int i = 0; i < 2 && shown; ++i) {
				auto locked = ui.disabled(off);
				fields[i].m_id = ui.item(i, ui_role::none).m_id;
				state.m_records.back().m_keys = keys_text;
				state.m_records.back().m_flags |= record_tab_stop;
				read(fields[i]);
			}
			box.m_id = ui.item("box", ui_role::button).m_id;
			if (std::exchange(capture, false))
				state.m_exclusive = { box.m_id, true };
			read(box);
		});
	};
	const auto type = [&](wchar_t character) { fixture.m_input.add_text(character); };
	fixture.settle(draw);
	const auto on_save = fixture.middle(ui_part::button);
	const s_pointf on_first = at(on_save, 0.f, 32.f), on_second = at(on_save, 0.f, 64.f);

	// a press opens it, and what follows in the same frame arrives
	fixture.click(on_first);
	fixture.key(VK_BACK);
	type(L'a');
	fixture.key(VK_TAB);
	type(L'b');
	fixture.key(VK_TAB, modifier_shift);
	type(L'c');
	fixture.frame(draw);
	FGUI_CHECK(fields[0].is("<a", 1, 0) && fields[1].is("b", 1, 0));
	fixture.frame(draw); // the first one was called before the edit of the second one ended
	FGUI_CHECK(fields[0].is("<ac", 1, 0) && fields[1].is("b", 1, 0));

	// Escape ends one thing only. the second one is not swallowed
	fixture.key(VK_ESCAPE);
	fixture.key(VK_ESCAPE);
	fixture.frame(draw);
	FGUI_CHECK(fields[0].is("<ac", 1, 1) && ui.event_used(0) && ui.event_used(1) && !ui.event_used(2));

	// Enter commits, its repeats and release are nobody's. the focus stays, so Enter or text starts again
	fixture.key(VK_RETURN);
	type(L'd');
	fixture.key_down(VK_RETURN);
	fixture.key_down(VK_RETURN, 0, true);
	fixture.key_up(VK_RETURN);
	fixture.frame(draw);
	FGUI_CHECK(fields[0].is("<acd", 2, 1) && !state.m_exclusive.m_id);
	type(L'e');
	fixture.frame(draw);
	FGUI_CHECK(fields[0].is("<acde", 2, 1) && state.m_exclusive.m_id == fields[0].m_id);

	// losing the window is no end, a press elsewhere is
	fixture.m_input.clear_for(input_cancel::focus_loss);
	type(L'f');
	fixture.frame(draw);
	FGUI_CHECK(fields[0].is("<acdef", 2, 1));

	// called above the field, Save must not act on the value from before the edit
	fixture.click(on_save);
	fixture.frame(draw);
	FGUI_CHECK(fields[0].m_commits == 3 && save.m_activated == 0 && ui.output().m_redraw_after == 0.f && ui.event_used(2));
	fixture.key(VK_F1);
	fixture.frame(draw);
	FGUI_CHECK(save.m_activated == 1 && saved_commits == 3 && !ui.event_used(0));
	fixture.frame(draw);
	FGUI_CHECK(save.m_activated == 1);
	// nothing was edited, so nothing waits
	fixture.click(on_save);
	fixture.frame(draw);
	FGUI_CHECK(save.m_activated == 2);

	// the same for keys: from the field to Save and on it in one frame
	fixture.click(on_first);
	type(L'5');
	fixture.key(VK_TAB, modifier_shift);
	fixture.key(VK_SPACE);
	fixture.key(VK_RETURN);
	fixture.frame(draw);
	FGUI_CHECK(fields[0].m_commits == 4 && save.m_activated == 2 && ui.event_used(6));
	fixture.frame(draw);
	FGUI_CHECK(save.m_activated == 3 && saved_commits == 4);
	fixture.frame(draw);
	FGUI_CHECK(save.m_activated == 3);

	// a held Tab walks on, also through fields
	fixture.key_down(VK_TAB);
	fixture.key_down(VK_TAB, 0, true);
	fixture.key_up(VK_TAB);
	type(L'g');
	fixture.frame(draw);
	FGUI_CHECK(fields[0].m_commits == 5 && fields[1].m_got == "bg");

	// disabled while it is edited
	off = true;
	fixture.frame(draw);
	type(L'h');
	fixture.frame(draw);
	FGUI_CHECK(!state.m_exclusive.m_id && fields[1].m_got == "bg" && ui.output().m_lost_id == 0);
	off = false;
	fixture.frame(draw);

	// a capture takes everything but Escape and the left button
	capture = true;
	fixture.frame(draw);
	fixture.key(VK_TAB);
	fixture.key(VK_RETURN);
	fixture.down(nowhere, 2);
	fixture.up(nowhere, 2);
	fixture.frame(draw);
	FGUI_CHECK(box.is(">!*", 0, 0) && ui.event_used(4) && ui.event_used(5));
	fixture.key(VK_ESCAPE);
	fixture.frame(draw);
	FGUI_CHECK(box.is(">!*", 0, 1));
	capture = true;
	fixture.frame(draw);
	fixture.m_input.clear_for(input_cancel::focus_loss);
	fixture.frame(draw);
	FGUI_CHECK(box.is(">!*", 0, 2) && !state.m_exclusive.m_id);

	fixture.click(on_second);
	fixture.frame(draw);
	const auto second = fields[1].m_id;
	shown = false;
	fixture.frame(draw);
	FGUI_CHECK(ui.output().m_lost_id == second && !state.m_exclusive.m_id);
}

// H1, H8, M8 to M12, M17, M18 and what ui.h promises besides
FGUI_TEST(ui_contract) {
	static_assert(!std::is_constructible_v<bool, c_ui_scope> && std::is_constructible_v<bool, const c_ui_scope&> && std::is_constructible_v<bool, c_ui_scope&>);
	static_assert(!std::is_copy_constructible_v<c_ui_scope> && std::is_nothrow_move_constructible_v<c_ui_scope>);
	static_assert(!std::is_constructible_v<c_ui_key, std::nullptr_t> && !std::is_constructible_v<c_ui_key, bool>);
	static_assert(c_ui_key("a").hash(1) != c_ui_key("b").hash(1) && c_ui_key(0).hash(1) != c_ui_key("").hash(1) && c_ui_key("a").hash(1) != scope_hash("a", 1));
	FGUI_CHECK(!takes_text<c_ui_context>(0));

	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	auto& state = s_ui_access::state(ui);
	s_panel panel{ fixture };

	// one key for a control and for a scope
	fixture.settle([&] {
		panel([&] {
			ui.button("options", "Options");
			if (auto group = ui.group("options", "Options"))
				ui.button("options", "Options");
		});
	});

	// a scope that was closed already leaves the one in its place alone, whatever the order
	fixture.frame([&] {
		panel([&] {
			auto first = std::make_unique<c_ui_scope>(ui.push_id("first"));
			auto second = std::make_unique<c_ui_scope>(ui.push_id("second"));
			first->close();
			auto third = ui.push_id("third"), fourth = ui.push_id("fourth");
			second.reset();
			FGUI_CHECK(ui.item("a", ui_role::button).m_id == id_of({ "w", "third", "fourth", "a" }));
		});
	});
	FGUI_CHECK(ui.stats().m_problem_count == 0);

	// texts are copied at the call. the reason comes first, and an inner scope gives the outer one back
	const std::string cut_text(80, 'm');
	const auto tip = [&] { return std::string_view(state.m_tip.m_text, state.m_tip.m_id ? state.m_tip.m_size : 0); };
	const auto reasons = [&] {
		panel([&] {
			auto outer = ui.disabled(true, std::string("outer reason, long enough for the heap"));
			{
				auto inner = ui.disabled(true, std::string("inner reason, long enough for the heap"));
				ui.button("a", "A");
			}
			ui.button("b", "B");
			auto no_effect = ui.disabled(false, "unused");
			ui.button("c", cut_text);
			outer.close();
			ui.label(cut_text);
		});
	};
	fixture.settle(reasons);
	const auto over = [&](s_pointf position) {
		fixture.move(position);
		fixture.frame(reasons);
		return tip();
	};
	FGUI_CHECK(over(fixture.middle(ui_part::button, 0)) == "inner reason, long enough for the heap");
	FGUI_CHECK(over(fixture.middle(ui_part::button, 1)) == "outer reason, long enough for the heap");
	FGUI_CHECK(over(fixture.middle(ui_part::button, 2)) == "outer reason, long enough for the heap\n" + cut_text);
	FGUI_CHECK(over(at(fixture.middle(ui_part::button, 2), 0, 32)) == cut_text);
	FGUI_CHECK(over(nowhere).empty());
	const std::string endless = std::string(511, 'x') + "\xc3\xa4";
	fixture.frame([&] { panel([&] { auto off = ui.disabled(true, endless); ui.button("a", "A"); }); });
	fixture.move(fixture.middle(ui_part::button));
	fixture.frame([&] { panel([&] { auto off = ui.disabled(true, endless); ui.button("a", "A"); }); });
	FGUI_CHECK(tip().size() == 511);

	// whole numbers
	int count = 5;
	const int most = 10;
	s_ui_trace trace;
	const auto numbers = [&] {
		panel([&] { trace.add(ui.slider("n", "Count", count, { 0, most })); });
	};
	fixture.settle(numbers);
	fixture.click(slider_at(fixture, 0.5f));
	fixture.key(VK_RIGHT);
	fixture.frame(numbers);
	FGUI_CHECK(count == 6 && trace.is(1, 1, 0));
	fixture.key(VK_END);
	fixture.key(VK_RIGHT);
	fixture.frame(numbers);
	FGUI_CHECK(count == 10);

	// context: a right click that ends where it began, or the menu key
	int contexts = 0;
	const auto menu = [&] {
		panel([&] {
			const auto result = ui.button("a", "A");
			contexts += result.m_context;
			trace.add(result);
		});
	};
	fixture.settle(menu);
	trace = {};
	const auto button = fixture.middle(ui_part::button);
	fixture.down(button, 1);
	fixture.up(button, 1);
	fixture.frame(menu);
	FGUI_CHECK(contexts == 1 && trace.is(0, 0, 0, 0));
	fixture.down(button, 1);
	fixture.up(nowhere, 1);
	fixture.down(nowhere, 1);
	fixture.up(button, 1);
	fixture.frame(menu);
	FGUI_CHECK(contexts == 1);
	fixture.click(button);
	fixture.key(VK_APPS);
	fixture.frame(menu);
	FGUI_CHECK(contexts == 2 && trace.is(0, 0, 0, 1));

	// another input is a new start, and said
	c_ui_fixture other;
	other.m_input.push([] { s_input_event e; e.m_type = input_event_type::text; e.m_codepoint = 'x'; return e; }());
	fixture.down(button);
	fixture.frame(menu);
	other.m_renderer->begin_frame();
	ui.begin_frame(*other.m_renderer, 0.f);
	menu();
	ui.end_frame();
	other.m_renderer->end_frame();
	FGUI_CHECK(ui.stats().m_problem_count == 1 && ui.problem(0).m_problem == ui_problem::frame_misuse && trace.m_activated == 1);

	float segoe = 0.f, verdana = 0.f;
	fixture.frame([&] { segoe = ui.measure("text").m_x; });
	// the family is copied, and an override does not become the style by a round trip
	{
		std::wstring family = L"Verdana";
		auto style = ui.style();
		style.m_family = family.c_str();
		ui.set_style(style);
		family = L"Nothing!!";
	}
	fixture.settle([&] {
		panel([&] {
			auto accent = ui.override_metric(&s_ui_metrics::m_row, 90.f);
			ui.set_style(ui.style());
			FGUI_CHECK(ui.metrics().m_row == 90.f && ui.style().m_metrics.m_row == s_ui_metrics{}.m_row);
			verdana = ui.measure("text").m_x;
		});
	});
	FGUI_CHECK(segoe > 0.f && verdana > segoe);
	FGUI_CHECK(ui.metrics().m_row == s_ui_metrics{}.m_row && std::wstring_view(ui.style().m_family) == L"Verdana");
}

namespace {
	// windows by hand, for the cases with more than one
	template <typename fn>
	void show_window(c_ui_context& ui, const char* key, s_rectf& bounds, fn&& content, bool filled = false) {
		s_ui_window_desc desc;
		desc.m_placement = &bounds;
		desc.m_fill_target = filled;
		if (auto opened = ui.window(key, key, desc))
			content();
	}
}

// a frame that nobody saw changes neither the order of the windows nor which one is active
FGUI_TEST(ui_unfinished) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	auto a = s_rectf::from_edges(50, 50, 250, 250), b = s_rectf::from_edges(150, 150, 350, 350);
	bool on_a = false;
	float value = 20.f;
	s_ui_trace trace;
	const auto draw = [&] {
		show_window(ui, "a", a, [&] { on_a = ui.button("x", "X").m_focused; });
		show_window(ui, "b", b, [&] { trace.add(ui.slider("y", {}, value, percent)); });
	};
	fixture.settle(draw);
	fixture.click({ 60.f, 240.f }); // only a is there
	fixture.frame(draw);
	fixture.frame(draw);
	FGUI_CHECK(fixture.drawn_before(a) > fixture.drawn_before(b));
	for (int i = 0; i < 2; ++i) {
		fixture.begin();
		draw();
		fixture.m_renderer->abandon_frame();
	}
	fixture.key(VK_TAB);
	fixture.frame(draw);
	FGUI_CHECK(fixture.drawn_before(a) > fixture.drawn_before(b) && s_ui_access::state(ui).m_focus == id_of({ "a", "x" }));
	fixture.frame(draw);
	FGUI_CHECK(fixture.drawn_before(a) > fixture.drawn_before(b) && on_a);

	// a drag that went through such a frame still knows what to restore
	fixture.click({ 340.f, 340.f });
	fixture.frame(draw);
	const auto blade = fixture.middle(ui_part::blade);
	fixture.down(blade);
	fixture.move(at(blade, 40.f));
	fixture.frame(draw);
	FGUI_CHECK(value > 20.f);
	fixture.move(at(blade, 60.f));
	fixture.begin();
	draw();
	fixture.m_renderer->abandon_frame();
	fixture.frame(draw);
	FGUI_CHECK(value == 20.f && trace.m_cancelled == 1 && trace.m_committed == 0 && !ui.output().m_lost_id);
}

// what the router ended is named if its field was not there to take it
FGUI_TEST(ui_lost_edit) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	auto& state = s_ui_access::state(ui);
	s_panel panel{ fixture };
	s_ui_item fields[2];
	bool shown = true;
	const auto draw = [&] {
		panel([&] {
			for (int i = 0; i < 2 && shown; ++i)
				fields[i] = ui.item(i, ui_role::text_field);
		});
	};
	for (int way = 0; way < 3; ++way) {
		shown = true;
		fixture.settle(draw);
		fixture.click(fixture.middle(fields[0].m_bounds));
		fixture.m_input.add_text(L'x');
		fixture.frame(draw);
		FGUI_CHECK(state.m_exclusive.m_id == fields[0].m_id && ui.output().m_wants_text && !ui.output().m_lost_id);
		way == 0 ? fixture.key(VK_TAB) : way == 1 ? fixture.click(nowhere) : fixture.key(VK_RETURN);
		shown = false;
		fixture.frame(draw);
		FGUI_CHECK(ui.output().m_lost_id == fields[0].m_id && !ui.output().m_wants_text);
		fixture.frame(draw);
		FGUI_CHECK(!ui.output().m_lost_id);
	}
}

// every change of a value ends once, whatever else happens in its last frame
FGUI_TEST(ui_change_ends) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	s_panel panel{ fixture };
	float values[2]{ 20.f, 20.f };
	bool bad = false;
	s_ui_trace traces[2];
	const auto draw = [&] {
		panel([&] {
			for (int i = 0; i < 2; ++i)
				traces[i].add(ui.slider(i, {}, values[i], bad ? s_ui_range(0.f, 0.f) : percent));
		});
	};
	const auto reset = [&] {
		values[0] = values[1] = 20.f;
		traces[0] = traces[1] = {};
	};
	fixture.settle(draw);

	// the range is none any more, so the drag is cancelled. another cancel long afterwards must not bring the old value back
	fixture.down(slider_at(fixture, 0.5f));
	fixture.frame(draw);
	FGUI_CHECK(values[0] == 50.f);
	bad = true;
	fixture.up(slider_at(fixture, 0.5f));
	fixture.frame(draw);
	FGUI_CHECK(!ui.output().m_lost_id && values[0] == 20.f && traces[0].is(2, 0, 1));
	bad = false;
	values[0] = 80.f;
	fixture.frame(draw);
	fixture.m_input.clear_for(input_cancel::focus_loss);
	fixture.frame(draw);
	FGUI_CHECK(values[0] == 80.f && traces[0].is(2, 0, 1));

	// one ends and the other begins in the same frame. the control that begins is called before and after the other
	for (int first = 0; first < 2; ++first) {
		const int second = 1 - first;
		reset();
		fixture.frame(draw);
		fixture.down(slider_at(fixture, 0.5f, first));
		fixture.frame(draw);
		fixture.up(slider_at(fixture, 0.6f, first));
		fixture.down(slider_at(fixture, 0.7f, second));
		fixture.frame(draw);
		FGUI_CHECK(values[first] == 60.f && values[second] == (first ? 20.f : 70.f));
		fixture.frame(draw); // one that is called before the other follows a frame later
		FGUI_CHECK(values[first] == 60.f && traces[first].m_committed == 1 && values[second] == 70.f && traces[second].m_committed == 0);
		fixture.move(slider_at(fixture, 0.8f, second));
		fixture.frame(draw);
		fixture.up(slider_at(fixture, 0.8f, second));
		fixture.frame(draw);
		FGUI_CHECK(values[second] == 80.f && traces[second].m_committed == 1 && traces[first].m_committed == 1 && !ui.output().m_lost_id);

		// all of the first one, too
		reset();
		fixture.frame(draw);
		fixture.click(slider_at(fixture, 0.4f, first));
		fixture.down(slider_at(fixture, 0.7f, second));
		fixture.frame(draw);
		fixture.up(slider_at(fixture, 0.7f, second));
		fixture.frame(draw);
		FGUI_CHECK(values[first] == 40.f && traces[first].is(1, 1, 0) && values[second] == 70.f && traces[second].is(1, 1, 0));
	}

	// a key goes on with the control that it stepped first. another one does not step meanwhile
	reset();
	fixture.click(slider_at(fixture, 0.2f, 0));
	fixture.key_down(VK_RIGHT);
	fixture.frame(draw);
	fixture.key(VK_TAB);
	fixture.key(VK_UP);
	fixture.frame(draw);
	FGUI_CHECK(values[1] == 20.f && ui.event_used(2) && traces[0].is(1, 0, 0));
	fixture.key_up(VK_RIGHT);
	fixture.key(VK_UP);
	fixture.frame(draw);
	FGUI_CHECK(values[0] == 21.f && traces[0].is(1, 1, 0) && values[1] == 21.f && traces[1].is(1, 1, 0));

	// two keys are one edit until the last one goes up, and Escape takes back all of it
	reset();
	fixture.key_down(VK_LEFT);
	fixture.key_down(VK_RIGHT);
	fixture.key_down(VK_RIGHT, 0, true);
	fixture.key_up(VK_RIGHT);
	fixture.frame(draw);
	FGUI_CHECK(values[1] == 21.f && traces[1].is(1, 0, 0));
	fixture.key_down(VK_LEFT, 0, true);
	fixture.frame(draw);
	FGUI_CHECK(values[1] == 20.f);
	fixture.key_down(VK_LEFT, 0, true);
	fixture.key(VK_ESCAPE);
	fixture.key_down(VK_LEFT, 0, true);
	fixture.key_up(VK_LEFT);
	fixture.frame(draw);
	FGUI_CHECK(values[1] == 20.f && traces[1].m_cancelled == 1 && traces[1].m_committed == 0 && ui.event_used(1));
	fixture.key_down(VK_LEFT);
	fixture.key_down(VK_DOWN);
	fixture.key_up(VK_DOWN);
	fixture.key_up(VK_LEFT);
	fixture.frame(draw);
	FGUI_CHECK(values[1] == 18.f && traces[1].m_committed == 1);

	// two title bars in one frame, each window ends where its button went up
	auto left = s_rectf::from_edges(50, 50, 250, 250), right = s_rectf::from_edges(400, 50, 600, 250);
	const auto windows = [&] {
		show_window(ui, "left", left, [] {});
		show_window(ui, "right", right, [] {});
	};
	fixture.settle(windows);
	fixture.down({ 500.f, 60.f });
	fixture.frame(windows);
	fixture.move({ 520.f, 60.f });
	fixture.up({ 520.f, 60.f });
	fixture.down({ 100.f, 60.f });
	fixture.frame(windows);
	FGUI_CHECK(close_to(right.m_left, 420.f));
	fixture.move({ 130.f, 60.f });
	fixture.frame(windows);
	fixture.up({ 130.f, 60.f });
	fixture.frame(windows);
	FGUI_CHECK(close_to(left.m_left, 80.f) && close_to(right.m_left, 420.f));
}

// L1: a field knows how it was opened
FGUI_TEST(ui_opened) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	auto& state = s_ui_access::state(ui);
	s_panel panel{ fixture };
	s_ui_item fields[2];
	std::string seen;
	const auto draw = [&] {
		seen.clear();
		panel([&] {
			for (int i = 0; i < 2; ++i)
				fields[i] = ui.item(i, ui_role::text_field);
			for (const auto& event : state.m_events) {
				if (event.m_ended)
					seen += event.m_ended == fields[0].m_id ? "a)" : "b)";
				if (event.m_opened)
					seen += std::string(event.m_opened == fields[0].m_id ? "(a" : "(b") + (event.m_input.m_type == input_event_type::mouse_down ? "press " :
						event.m_input.m_type == input_event_type::text ? "text " : event.m_input.m_key == VK_TAB ? "tab " : "enter ");
			}
		});
	};
	fixture.settle(draw);
	fixture.click(fixture.middle(fields[0].m_bounds));
	fixture.click(fixture.middle(fields[0].m_bounds));
	fixture.key(VK_TAB);
	fixture.key(VK_RETURN);
	fixture.key(VK_RETURN);
	fixture.key(VK_ESCAPE);
	fixture.m_input.add_text(L'x');
	fixture.click(fixture.middle(fields[0].m_bounds));
	fixture.frame(draw);
	FGUI_CHECK(seen == "(apress a)(btab b)(benter b)(btext b)");
	fixture.frame(draw); // a is called before b
	FGUI_CHECK(seen == "(apress ");

	// a Tab that a held button swallowed opens nothing
	fixture.key(VK_RETURN);
	fixture.down(fixture.middle(fields[0].m_bounds));
	fixture.key(VK_ESCAPE);
	fixture.key(VK_TAB);
	fixture.m_input.add_text(L'x');
	fixture.up(fixture.middle(fields[0].m_bounds));
	fixture.frame(draw);
	FGUI_CHECK(seen == "a)(apress a)(atext ");
}

// L4: a capture that has a mouse button in it needs the mouse, others go on without
FGUI_TEST(ui_capture) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	auto& state = s_ui_access::state(ui);
	s_panel panel{ fixture };
	uint64_t box = 0;
	std::string seen;
	bool start = false;
	const auto draw = [&] {
		panel([&] {
			box = ui.item("box", ui_role::keybind).m_id;
			if (std::exchange(start, false))
				state.m_exclusive = { box, true };
			for (const auto& event : state.m_events) {
				if (event.m_ended == box)
					seen += '!';
				if (event.m_owner == box)
					seen += event.m_input.m_type == input_event_type::mouse_down ? 'D' : event.m_input.m_type == input_event_type::mouse_up ? 'U' : 'k';
			}
		});
	};
	const auto begin = [&] {
		start = true;
		fixture.frame(draw);
		fixture.frame(draw);
		seen.clear();
	};
	fixture.settle(draw);
	for (const auto reason : { input_cancel::capture_loss, input_cancel::lost_release }) {
		begin();
		fixture.key_down(VK_SHIFT);
		fixture.m_input.cancel(reason);
		fixture.key_down('K');
		fixture.frame(draw);
		FGUI_CHECK(seen == "kk" && state.m_exclusive.m_id == box && ui.output().m_wants_keyboard && !ui.output().m_wants_text);
		fixture.down(nowhere, 3);
		fixture.m_input.cancel(reason);
		fixture.frame(draw);
		FGUI_CHECK(seen == "kkD!" && !state.m_exclusive.m_id);
		fixture.up(nowhere, 3);
		fixture.key_up(VK_SHIFT);
		fixture.key_up('K');
		fixture.frame(draw);
	}

	// pressed and released, so the mouse has nothing to do with it any more
	begin();
	fixture.down(nowhere, 3);
	fixture.up(nowhere, 3);
	fixture.m_input.cancel(input_cancel::capture_loss);
	fixture.frame(draw);
	FGUI_CHECK(seen == "DU" && state.m_exclusive.m_id == box);

	// a button that was down before belongs to whoever got it
	fixture.key(VK_ESCAPE);
	fixture.frame(draw);
	fixture.down(background, 1);
	fixture.frame(draw);
	begin();
	fixture.up(background, 1);
	fixture.frame(draw);
	FGUI_CHECK(seen.empty() && ui.event_used(0));

	// so losing it is no reason to stop
	for (const auto reason : { input_cancel::capture_loss, input_cancel::lost_release }) {
		fixture.down(background, 1);
		fixture.frame(draw);
		begin();
		fixture.m_input.cancel(reason);
		fixture.key('K');
		fixture.frame(draw);
		FGUI_CHECK(fixture.m_input.events().begin()->m_type == input_event_type::cancel && seen == "kk" && state.m_exclusive.m_id == box);
	}
}

// L5, L6, L7
FGUI_TEST(ui_limits) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	auto& state = s_ui_access::state(ui);
	s_panel panel{ fixture };
	s_ui_item field;
	std::vector<uint8_t> order;
	const auto draw = [&] {
		panel([&] {
			const auto item = ui.item("save", ui_role::button);
			for (const auto& event : state.m_events)
				if (event.m_owner == item.m_id && event.m_input.m_type == input_event_type::key_down)
					order.push_back(event.m_input.m_key);
			field = ui.item("field", ui_role::text_field);
		});
	};
	fixture.settle(draw);
	fixture.click(fixture.middle(field.m_bounds));
	fixture.frame(draw);
	fixture.key(VK_TAB, modifier_shift);
	for (int i = 0; i < 6; ++i)
		fixture.key(i % 2 ? VK_RETURN : VK_SPACE);
	fixture.frame(draw);
	FGUI_CHECK(order.empty());
	for (size_t i = 0; i < 14; ++i)
		FGUI_CHECK(ui.event_used(i));
	fixture.frame(draw);
	fixture.frame(draw);
	FGUI_CHECK((order == std::vector<uint8_t>{ VK_SPACE, VK_RETURN, VK_SPACE, VK_RETURN, VK_SPACE, VK_RETURN }));

	// a reason without room leaves the outer one
	const std::string outer(ui_reason_limit, 'o');
	s_ui_item inside;
	const auto reasons = [&] {
		panel([&] {
			auto first = ui.disabled(true, outer);
			auto second = ui.disabled(true, "inner");
			inside = ui.item("x", ui_role::button);
		});
	};
	fixture.settle(reasons);
	fixture.move(fixture.middle(inside.m_bounds));
	fixture.frame(reasons);
	FGUI_CHECK(std::string_view(state.m_tip.m_text, state.m_tip.m_size) == std::string_view(outer).substr(0, ui_tip_limit));

	// a second pass in one renderer frame does nothing again, and does not deny the first one
	fixture.frame(draw);
	fixture.click(fixture.middle(field.m_bounds));
	fixture.click(nowhere);
	fixture.m_renderer->begin_frame();
	for (int i = 0; i < 2; ++i) {
		ui.begin_frame(*fixture.m_renderer, 0.f);
		int ends = 0;
		panel([&] {
			field = ui.item("field", ui_role::text_field);
			for (const auto& event : state.m_events)
				ends += event.m_ended == field.m_id;
		});
		FGUI_CHECK(ends == (i == 0) && ui.event_used(0) && ui.event_used(1) && ui.event_used(2) && !ui.event_used(4) && !ui.event_used(5));
		ui.end_frame();
	}
	fixture.m_renderer->end_frame();

	// two pages that each fit replace each other without a dead control
	c_ui_fixture book(1.f, { 32 });
	s_panel leaf{ book };
	int page = 0;
	const auto pages = [&] {
		leaf([&] {
			auto id = book.m_ui.push_id(page);
			for (int i = 0; i < 20; ++i)
				FGUI_CHECK(book.m_ui.item(i, ui_role::button).m_id);
		});
	};
	book.settle(pages);
	for (page = 1; page < 5; ++page) {
		book.frame(pages);
		FGUI_CHECK(book.m_ui.stats().m_problem_count == 0);
	}
}

// L3: what throws inside of a container's own begin leaves nothing open
FGUI_TEST(ui_painter_throws) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	auto& state = s_ui_access::state(ui);
	constexpr auto none = static_cast<ui_part>(255);
	static ui_part failing = none;
	auto style = ui.style();
	style.m_painter = [](c_ui_context& context, const s_ui_paint& paint, void*) {
		if (paint.m_part == failing)
			throw std::runtime_error("painter");
		context.paint_default(paint);
	};
	ui.set_style(style);
	auto bounds = s_rectf::from_edges(100, 100, 500, 400);
	const auto draw = [&] {
		show_window(ui, "w", bounds, [&] {
			if (auto area = ui.scroll_area("area", 100.f))
				for (int i = 0; i < 9; ++i)
					ui.label("x");
			if (auto group = ui.group("group", "Group"))
				ui.label("x");
		});
	};
	fixture.settle(draw);
	const auto clean = fixture.m_backend->m_list.instances.size();
	for (const auto part : { ui_part::window, ui_part::scroll_thumb, ui_part::group }) {
		failing = part;
		fixture.begin();
		bool thrown = false;
		try {
			draw();
		} catch (const std::runtime_error&) {
			thrown = true;
		}
		failing = none;
		FGUI_CHECK(thrown && state.m_depth == 0 && state.m_layout.m_order == 0 && !ui.item("outside", ui_role::button).m_id);
		fixture.end();
		FGUI_CHECK(ui.stats().m_problem_count == 1); // the item outside
		fixture.frame(draw);
		FGUI_CHECK(ui.stats().m_problem_count == 0 && fixture.m_backend->m_list.instances.size() == clean);
	}
}

// H6: a filled window lies below all others, and is active all the same
FGUI_TEST(ui_filled) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	s_rectf ignored[2]{ s_rectf::from_edges(10, 10, 20, 20), s_rectf::from_edges(10, 10, 20, 20) };
	auto tool = s_rectf::from_edges(300, 200, 700, 500);
	bool tool_first = false, second_page = false;
	const char* focused = "";
	const auto draw = [&] {
		focused = "";
		const auto content = [&](const char* name) {
			if (ui.button("a", "A").m_focused)
				focused = name;
		};
		const auto show_tool = [&] { show_window(ui, "tool", tool, [&] { content("tool"); }); };
		if (tool_first)
			show_tool();
		show_window(ui, "main", ignored[0], [&] { content("main"); }, true);
		if (second_page)
			show_window(ui, "page", ignored[1], [&] { content("page"); }, true);
		if (!tool_first)
			show_tool();
	};
	const auto press = [&](uint8_t key, uint8_t modifiers = 0) {
		fixture.key(key, modifiers);
		fixture.frame(draw);
		return std::string_view(focused);
	};
	const auto whole = s_rectf::from_edges(0, 0, 800, 600);
	for (const bool first : { false, true }) {
		tool_first = first;
		fixture.frame([] {});
		fixture.settle(draw);
		FGUI_CHECK(fixture.drawn_before(tool) > fixture.drawn_before(whole) && press(VK_TAB) == "tool");

		// a press makes it active and hides nothing. then Tab stays in it
		const s_pointf empty(100.f, 550.f);
		fixture.click(empty);
		fixture.frame(draw);
		FGUI_CHECK(fixture.drawn_before(tool) > fixture.drawn_before(whole) && press(VK_TAB) == "main" && press(VK_TAB) == "main");
		FGUI_CHECK(press(VK_TAB, modifier_ctrl) == "tool" && press(VK_TAB, modifier_ctrl) == "main");
		FGUI_CHECK(press(VK_TAB, modifier_ctrl | modifier_shift) == "tool" && fixture.drawn_before(tool) > fixture.drawn_before(whole));
		// neither its title nor a placement moves it
		fixture.down({ 100.f, 20.f });
		fixture.move({ 200.f, 90.f });
		fixture.up({ 200.f, 90.f });
		fixture.frame(draw);
		fixture.drawn_before(whole);
		FGUI_CHECK(ignored[0].m_left == 10.f);
	}

	// two of them share a layer. one that appears does not take the focus order from the active one
	fixture.click({ 400.f, 480.f });
	fixture.frame(draw);
	second_page = true;
	fixture.settle(draw);
	FGUI_CHECK(press(VK_TAB) == "tool");
	fixture.click({ 100.f, 550.f });
	fixture.frame(draw);
	FGUI_CHECK(press(VK_TAB) == "page" && press(VK_TAB) == "page");
	std::string round;
	for (int i = 0; i < 3; ++i)
		round += press(VK_TAB, modifier_ctrl);
	FGUI_CHECK(round == "maintoolpage" && ui.stats().m_problem_count == 0);
}

// L-m: what a content cell or free popup is told, also by what cannot be seen
FGUI_TEST(ui_natural_width) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	auto& state = s_ui_access::state(ui);
	const auto& metrics = ui.metrics();
	s_panel panel{ fixture };
	const std::string text(70, 'm'); // wider than the panel, so it is cut
	bool checked = false, culled = false;
	float value = 0.f, wide = 0.f, asked = 0.f;
	const auto run = [&](auto&& content) {
		const auto draw = [&] {
			panel([&] {
				wide = ui.measure(text).m_x;
				if (culled)
					ui.item("above", ui_role::none, { 0.f, 5000.f });
				state.m_layout.m_asked = 0.f;
				content();
				asked = state.m_layout.m_asked;
			});
		};
		fixture.settle(draw);
		return asked;
	};
	for (const bool hidden : { false, true }) {
		culled = hidden;
		FGUI_CHECK(run([&] { ui.button("b", text); }) == wide + 2.f * metrics.m_control_padding && wide > 400.f);
		FGUI_CHECK(run([&] { ui.label(text); }) == wide);
		FGUI_CHECK(run([&] { ui.checkbox("c", text, checked); }) == wide + metrics.m_control_gap + metrics.m_check);
		FGUI_CHECK(run([&] { ui.slider("s", text, value, percent); }) == wide + metrics.m_control_gap + metrics.m_value_min);
		FGUI_CHECK(run([&] { ui.slider("s", {}, value, percent); }) == 48.f + metrics.m_control_gap + metrics.m_value_min);
		FGUI_CHECK(run([&] { ui.item("i", ui_role::none, { 900.f, 10.f }); }) == 900.f);
		FGUI_CHECK(run([&] {
			if (auto group = ui.group("g", "G")) {
				ui.button("b", "short");
				ui.label(text);
			}
		}) == wide + 2.f * metrics.m_panel_padding);
		FGUI_CHECK(run([&] { ui.group("closed", text, { 0, true, false }).close(); }) > wide);
	}
	// nobody asks, so nothing is measured for it
	fixture.frame([&] { panel([&] { ui.item("above", ui_role::none, { 0.f, 5000.f }); ui.button("b", "never seen"); ui.label("neither"); }); });
	FGUI_CHECK(ui.stats().m_measured == 0);
}

FGUI_TEST(ui_value_boxes) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	s_panel panel{ fixture };
	float values[4]{};
	fixture.settle([&] {
		panel([&] {
			ui.slider(0, "Opacity", values[0], percent);
			ui.slider(1, "Rate", values[1], { 0.f, 60.f, 1.f, " Hz" });
			ui.slider(2, "Factor", values[2]);
			ui.slider(3, "Distance", values[3], { 0.f, 100000.f, 1.f, " metres" });
		});
	});
	const auto& widest = fixture.part(ui_part::track, 0).m_bounds;
	for (size_t i = 0; i < 3; ++i)
		FGUI_CHECK(close_to(fixture.part(ui_part::track, i).m_bounds.m_right, widest.m_right) && close_to(static_cast<float>(fixture.part(ui_part::field, i).m_bounds.width()), 64.f));
	FGUI_CHECK(fixture.part(ui_part::field, 3).m_bounds.width() > 80. && fixture.part(ui_part::track, 3).m_bounds.m_right < widest.m_right - 20.f);
}

// the tooltip and notifications are painted outside of every window, also by a painter that leaves them to the default
FGUI_TEST(ui_paint_outside) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	s_ui_paint tip;
	tip.m_part = ui_part::tooltip;
	tip.m_bounds = s_rectf::from_edges(10, 10, 110, 40);
	tip.m_value = 1.f;
	fixture.frame([&] { ui.paint(tip); });
	FGUI_CHECK(ui.stats().m_problem_count == 0 && fixture.count(ui_part::tooltip) == 1 && !fixture.m_backend->m_list.instances.empty());
	ui.paint_default(tip);
	FGUI_CHECK(ui.stats().m_problem_count == 1);
}

// Escape gives back an int that no float can hold, and the box shows it
FGUI_TEST(ui_large_int) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	s_panel panel{ fixture };
	constexpr int start = 16777217;
	int value = start;
	s_ui_trace trace;
	const auto draw = [&] { panel([&] { trace.add(ui.slider("n", {}, value, { 0, 40000000 })); }); };
	fixture.settle(draw);
	FGUI_CHECK(value == start && trace.is(0, 0, 0));
	const auto box = fixture.part(ui_part::field).m_bounds;
	const auto digits = [&] {
		std::vector<std::pair<float, float>> places; // in the atlas
		for (const auto& shape : fixture.m_backend->m_list.instances)
			if (shape.shape_type == 5 && shape.pos.x >= box.m_left && shape.pos.x < box.m_right && shape.pos.y >= box.m_top - 4.f && shape.pos.y < box.m_bottom)
				places.emplace_back(shape.uv.x, shape.uv.y);
		return places;
	};
	const auto shown = digits();
	const auto written = [&](std::string_view text) {
		s_ui_label_desc centre;
		centre.m_align = ui_align::center;
		fixture.frame([&] { panel([&] { ui.draw_text(box, text, centre); }); });
		return digits();
	};
	FGUI_CHECK(shown.size() == 8 && shown == written("16777217") && shown != written("16777216"));
	fixture.settle(draw);

	fixture.down(slider_at(fixture, 0.8f));
	fixture.frame(draw);
	FGUI_CHECK(value > 30000000);
	fixture.key(VK_ESCAPE);
	fixture.up(slider_at(fixture, 0.8f));
	fixture.frame(draw);
	FGUI_CHECK(value == start && trace.is(2, 0, 1));

	// from one whole number to the next, there is no float between them
	trace = {};
	fixture.key(VK_RIGHT);
	fixture.frame(draw);
	FGUI_CHECK(value == start + 1 && trace.is(1, 1, 0));
	fixture.key_down(VK_LEFT);
	fixture.key_down(VK_LEFT, 0, true);
	fixture.frame(draw);
	fixture.key(VK_ESCAPE);
	fixture.frame(draw);
	FGUI_CHECK(value == start + 1 && trace.m_cancelled == 1);
	fixture.key_up(VK_LEFT);
	fixture.frame(draw);

	// touched without a movement
	value = start;
	trace = {};
	fixture.frame(draw);
	fixture.click(fixture.middle(ui_part::blade));
	fixture.frame(draw);
	FGUI_CHECK(value == start && trace.is(0, 0, 0));
}

// a window is read and closed without a mouse
FGUI_TEST(ui_window_keys) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	auto& state = s_ui_access::state(ui);
	auto bounds = s_rectf::from_edges(100, 100, 500, 400);
	bool open = true, many = true, inner = false;
	float value = 50.f;
	const auto draw = [&] {
		s_ui_window_desc desc;
		desc.m_placement = &bounds;
		desc.m_open = &open;
		if (auto opened = ui.window("w", "Window", desc)) {
			for (int i = 0; i < (many ? 20 : 2); ++i)
				ui.label("text");
			ui.button("a", "A");
			ui.slider("s", {}, value, percent);
			if (inner) {
				if (auto area = ui.scroll_area("inner", 80.f))
					for (int i = 0; i < 8; ++i)
						ui.button(i, "x");
			}
			for (int i = 0; i < (many ? 20 : 2); ++i)
				ui.label("text");
		}
	};
	const auto body = [&] { return state.find(piece_id(scope_hash("w", 0), ui_piece::body)); };
	const auto offset = [&] { return body()->m_values[0]; };
	const auto press = [&](uint8_t key, uint8_t modifiers = 0) {
		fixture.key(key, modifiers);
		fixture.frame(draw);
		return ui.event_used(0);
	};
	fixture.settle(draw);
	const float limit = body()->m_values[1] - body()->m_values[2], page = body()->m_values[2] - ui.metrics().m_row;
	FGUI_CHECK(limit > 2.f * page);

	// without a focus: the active window
	fixture.click(background_of_title);
	fixture.frame(draw);
	FGUI_CHECK(press(VK_NEXT) && close_to(offset(), page) && press(VK_NEXT) && close_to(offset(), 2.f * page));
	FGUI_CHECK(press(VK_PRIOR) && close_to(offset(), page) && press(VK_END) && close_to(offset(), limit));
	FGUI_CHECK(press(VK_NEXT) && close_to(offset(), limit) && press(VK_HOME) && offset() == 0.f);
	for (const uint8_t modifier : { modifier_ctrl, modifier_alt, modifier_super })
		FGUI_CHECK(!press(VK_NEXT, modifier) && offset() == 0.f);

	// held
	fixture.key_down(VK_NEXT);
	fixture.key_down(VK_NEXT, 0, true);
	fixture.frame(draw);
	FGUI_CHECK(close_to(offset(), 2.f * page) && ui.event_used(1));
	fixture.key_up(VK_NEXT);
	fixture.frame(draw);
	FGUI_CHECK(ui.event_used(0));
	press(VK_HOME);

	// Tab starts at the content, the close button lies before it
	press(VK_TAB);
	FGUI_CHECK(state.m_focus == id_of({ "w", "a" }));
	press(VK_TAB, modifier_shift);
	FGUI_CHECK(state.m_focus == piece_id(scope_hash("w", 0), ui_piece::close) && fixture.count(ui_part::focus) == 1);

	// a button has no use for these keys, a slider has
	press(VK_TAB);
	FGUI_CHECK(state.m_focus == id_of({ "w", "a" }));
	FGUI_CHECK(press(VK_END) && close_to(offset(), limit) && press(VK_HOME) && offset() == 0.f);
	press(VK_TAB);
	const float before = offset();
	FGUI_CHECK(press(VK_NEXT) && value == 40.f && offset() == before);

	// the area around the focus, not the one around that
	inner = true;
	fixture.settle(draw);
	press(VK_TAB);
	const auto* const area = state.find(scope_hash("inner", scope_hash("w", 0)));
	FGUI_CHECK(area && area->m_values[0] == 0.f);
	const float outer = offset();
	FGUI_CHECK(press(VK_END) && area->m_values[0] > 50.f && offset() == outer);
	inner = false;

	// nothing to scroll: the application may have the key
	many = false;
	fixture.settle(draw);
	fixture.click({ 300.f, 390.f });
	fixture.frame(draw);
	FGUI_CHECK(!state.m_focus && !press(VK_NEXT) && !press(VK_END));
	many = true;
	fixture.settle(draw);
	fixture.click(nowhere); // now the application is active
	fixture.frame(draw);
	FGUI_CHECK(!press(VK_NEXT) && offset() == 0.f);

	// closed by a key
	fixture.click({ 300.f, 390.f });
	fixture.frame(draw);
	press(VK_TAB);
	press(VK_TAB, modifier_shift);
	press(VK_SPACE);
	FGUI_CHECK(!open && ui.stats().m_problem_count == 0);
	fixture.frame(draw);
	FGUI_CHECK(!state.m_focus && !ui.output().m_wants_keyboard);
}

// what is held stays where it is if the scale or the metrics change under a pointer at rest
FGUI_TEST(ui_held_rescale) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	auto& state = s_ui_access::state(ui);
	auto bounds = s_rectf::from_edges(100, 100, 500, 400);
	float value = 75.f;
	bool rows = false;
	const auto draw = [&] {
		show_window(ui, "w", bounds, [&] {
			ui.slider("s", "Label", value, percent);
			for (int i = 0; i < 30 && rows; ++i)
				ui.label("x");
		});
	};
	const auto rescale = [&](int way) {
		if (way == 0) {
			FGUI_CHECK(fixture.m_renderer->set_dpi_scale(1.5f));
			return;
		}
		auto style = ui.style();
		if (way == 1)
			style.m_metrics = make_metrics(ui_density::compact);
		else
			style.m_theme = make_theme(make_palette(ui_preset::basalt));
		ui.set_style(style);
	};
	const auto restore = [&] {
		fixture.m_input.clear_for(input_cancel::focus_loss);
		FGUI_CHECK(fixture.m_renderer->set_dpi_scale(1.f));
		auto style = ui.style();
		style.m_metrics = {};
		ui.set_style(style);
		bounds = s_rectf::from_edges(100, 100, 500, 400);
		value = 75.f;
		fixture.settle(draw);
	};
	for (int way = 0; way < 2; ++way) {
		restore();
		const auto blade = fixture.middle(ui_part::blade);
		fixture.down(at(blade, 2.f));
		fixture.move(at(blade, 30.f));
		fixture.frame(draw);
		const float held = value;
		FGUI_CHECK(held > 80.f && held < 95.f);
		rescale(way);
		for (int i = 0; i < 3; ++i) {
			fixture.frame(draw);
			FGUI_CHECK(value == held);
		}
		// and goes on from there
		fixture.move(at(blade, 20.f));
		fixture.frame(draw);
		FGUI_CHECK(value < held && value > held - 15.f);
		fixture.up(at(blade, 20.f));
		fixture.frame(draw);

		// released in the same frame
		restore();
		fixture.down(fixture.middle(ui_part::blade));
		fixture.move(at(fixture.middle(ui_part::blade), -40.f));
		fixture.frame(draw);
		const float last = value;
		fixture.up(at(fixture.middle(ui_part::blade), 0.f));
		rescale(way);
		fixture.frame(draw);
		FGUI_CHECK(last < 75.f && value == last);

		// a window by its title, a page by its thumb
		restore();
		fixture.down({ 300.f, 120.f });
		fixture.move({ 320.f, 130.f });
		fixture.frame(draw);
		const auto moved = bounds;
		rescale(way);
		fixture.frame(draw);
		fixture.frame(draw);
		FGUI_CHECK(close_to(bounds.m_left, moved.m_left) && close_to(bounds.m_top, moved.m_top));

		rows = true;
		restore();
		const auto thumb = fixture.middle(ui_part::scroll_thumb);
		fixture.down(thumb);
		fixture.move(at(thumb, 0.f, 60.f));
		fixture.frame(draw);
		const auto* const body = state.find(piece_id(scope_hash("w", 0), ui_piece::body));
		const float offset = body->m_values[0];
		rescale(way);
		fixture.frame(draw);
		FGUI_CHECK(offset > 100.f && close_to(body->m_values[0], offset, 0.1f));
		rows = false;
	}

	// other colors are no reason to let go
	restore();
	const auto blade = fixture.middle(ui_part::blade);
	fixture.down(blade);
	fixture.frame(draw);
	for (int i = 1; i < 5; ++i) {
		rescale(2);
		fixture.move(at(blade, -10.f * static_cast<float>(i)));
		const float before = value;
		fixture.frame(draw);
		FGUI_CHECK(value < before && ui.stats().m_measured <= 1); // the new number
	}
}

// a text that starts with a line break says that there is more, and costs nothing when it stays
FGUI_TEST(ui_line_break) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	auto& state = s_ui_access::state(ui);
	s_panel panel{ fixture };
	const auto draw = [&] { panel([&] { ui.label("\nsecond line"); }); };
	fixture.settle(draw);
	const auto with = fixture.m_backend->m_list.instances.size();
	fixture.move({ 120.f, 165.f });
	fixture.frame(draw);
	FGUI_CHECK(std::string_view(state.m_tip.m_text, state.m_tip.m_size) == "\nsecond line" && ui.stats().m_measured == 0);
	fixture.settle([&] { panel([&] { ui.label({}); }); });
	FGUI_CHECK(with == fixture.m_backend->m_list.instances.size() + 2); // two dots
}

// the blade is set off from the filled part by its rim, also while it is held
FGUI_TEST(ui_held_blade) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	s_panel panel{ fixture };
	float value = 50.f;
	const auto draw = [&] { panel([&] { ui.slider("s", {}, value, percent); }); };
	fixture.settle(draw);
	// both halves of its packed color, at rest it is that of the window
	const auto rim = [&] {
		const auto& blade = fixture.part(ui_part::blade).m_bounds;
		uint64_t packed = 0;
		for (const auto& shape : fixture.m_backend->m_list.instances)
			if (shape.size.x == 6.f && shape.size.y == 16.f && shape.pos.y == blade.m_top)
				std::memcpy(&packed, &shape.uv.z, sizeof(packed));
		FGUI_CHECK(packed != 0);
		return packed;
	};
	const auto rest = rim();
	fixture.move(fixture.middle(ui_part::blade));
	for (int i = 0; i < 30; ++i)
		fixture.frame(draw);
	FGUI_CHECK(rim() != rest);
	fixture.down(fixture.middle(ui_part::blade));
	for (int i = 0; i < 30; ++i)
		fixture.frame(draw);
	FGUI_CHECK(rim() == rest);
}

// two texts can be cut on one slider. each is told where it is, and the reason of a disabled one comes along
FGUI_TEST(ui_slider_tips) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	auto& state = s_ui_access::state(ui);
	s_panel panel{ fixture };
	const std::string label(80, 'l'), unit(80, 'u');
	const s_ui_range range(0.f, 10.f, 1.f, unit.c_str());
	float value = 5.f;
	bool off = false;
	const auto draw = [&] {
		panel([&] {
			auto locked = ui.disabled(off, "reason");
			ui.slider("s", label, value, range);
		});
	};
	const auto tip = [&] { return std::string(state.m_tip.m_text, state.m_tip.m_id ? state.m_tip.m_size : 0); };
	const auto over = [&](s_pointf position) {
		fixture.move(position);
		fixture.frame(draw);
		return tip();
	};
	fixture.settle(draw);
	const auto track = fixture.middle(ui_part::track), box = fixture.middle(ui_part::field);
	const double row = 400. - 2. - 2. * ui.metrics().m_panel_padding;
	FGUI_CHECK(fixture.part(ui_part::field).m_bounds.width() < row * 0.6 + 0.1 && fixture.part(ui_part::track).m_bounds.width() > row - 0.1);
	const std::string number = "5" + unit;
	FGUI_CHECK(over(track) == label && over(box) == number && over(nowhere).empty());
	fixture.key(VK_TAB);
	fixture.frame(draw);
	FGUI_CHECK(fixture.count(ui_part::focus) == 1 && tip() == label);
	FGUI_CHECK(over(box) == number && over(nowhere) == label);
	off = true;
	fixture.frame(draw);
	FGUI_CHECK(over(track) == "reason\n" + label && over(box) == "reason\n" + number);
}

// a press that ends an edit and lets go in the same frame. both come a frame later, however much waits before them
FGUI_TEST(ui_drag_after_edit) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	s_panel panel{ fixture };
	float value = 20.f;
	int clicks = 0;
	s_ui_item field;
	s_ui_trace trace;
	const auto draw = [&] {
		panel([&] {
			trace.add(ui.slider("s", {}, value, percent));
			clicks += ui.button("b", "B").m_activated;
			field = ui.item("field", ui_role::text_field);
		});
	};
	fixture.settle(draw);
	fixture.click(fixture.middle(field.m_bounds));
	fixture.frame(draw);
	fixture.click(slider_at(fixture, 0.8f));
	fixture.frame(draw);
	FGUI_CHECK(value == 20.f && trace.is(0, 0, 0) && !ui.output().m_lost_id);
	fixture.frame(draw);
	FGUI_CHECK(value == 80.f && trace.is(1, 1, 0) && !ui.output().m_lost_id);

	trace = {};
	fixture.click(fixture.middle(field.m_bounds));
	fixture.frame(draw);
	fixture.key(VK_TAB, modifier_shift);
	for (int i = 0; i < 20; ++i)
		fixture.key(VK_SPACE);
	fixture.click(slider_at(fixture, 0.3f));
	fixture.frame(draw);
	FGUI_CHECK(value == 80.f && trace.is(0, 0, 0) && !clicks && !ui.output().m_lost_id);
	fixture.frame(draw);
	FGUI_CHECK(value == 30.f && trace.is(1, 1, 0) && clicks == 1 && !ui.output().m_lost_id);
	fixture.m_input.clear_for(input_cancel::focus_loss);
	fixture.frame(draw);
	FGUI_CHECK(value == 30.f && trace.is(1, 1, 0));
}

// what a developer reads in the debugger. only in a debug build
FGUI_TEST(ui_problem_text) {
	static std::string output;
	output.clear();
	void* const handler = AddVectoredExceptionHandler(1, [](EXCEPTION_POINTERS* e) -> LONG {
		constexpr DWORD debug_print = 0x40010006;
		if (e->ExceptionRecord->ExceptionCode == debug_print)
			output += reinterpret_cast<const char*>(e->ExceptionRecord->ExceptionInformation[1]);
		return EXCEPTION_CONTINUE_SEARCH;
	});
	FGUI_CHECK(handler);

	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	s_panel panel{ fixture };
	float value = 5.f;
	for (int i = 0; i < 2; ++i)
		fixture.frame([&] { panel([&] { ui.slider("level", {}, value, { 0.f, 10.f, -1.f }); }); });
	RemoveVectoredExceptionHandler(handler);
	FGUI_CHECK(ui.problem(0).m_problem == ui_problem::bad_range && value == 5.f);
#ifdef _DEBUG
	const auto at = output.find("level: ");
	FGUI_CHECK(at != output.npos && output.find("the step must not be negative", at) != output.npos && output.find("level: ", at + 1) == output.npos);
#else
	FGUI_CHECK(output.find("level: ") == output.npos);
#endif
}

// what a window shows is cut at the same pixels of it, wherever it is dragged. the shapes themselves are in ui_drag_steady
FGUI_TEST(ui_clip_steady) {
	for (const float scale : { 1.f, 1.25f, 1.5f, 1.75f, 2.f }) {
		c_ui_fixture fixture(scale);
		auto& ui = fixture.m_ui;
		s_panel panel{ fixture };
		const auto draw = [&] {
			panel([&] {
				for (int i = 0; i < 30; ++i)
					ui.button(i, "x");
			});
		};
		fixture.settle(draw);
		std::vector<s_rect> first;
		for (int step = 0; step < 80; ++step) {
			panel.m_bounds = s_rectf::from_extent({ 60.f + static_cast<float>(step) / scale, 50.f + static_cast<float>(step) / scale }, { 400.f, 300.f });
			fixture.frame(draw);
			std::vector<s_rect> clips;
			for (const auto& cmd : fixture.m_backend->m_list.cmds) {
				auto clip = cmd.scissor;
				const int left = static_cast<int>(std::lround(60.f * scale)) + step, top = static_cast<int>(std::lround(50.f * scale)) + step;
				if (clip.left > 0) {
					clip.left -= left;
					clip.right -= left;
					clip.top -= top;
					clip.bottom -= top;
				}
				if (std::find(clips.begin(), clips.end(), clip) == clips.end())
					clips.push_back(clip);
			}
			if (!step)
				first = clips;
			if (clips != first)
				std::printf("scale %g, step %d\n", scale, step);
			FGUI_CHECK(first.size() == 2 && clips == first);
		}
	}
}

// whose keys these are, and what they scroll
FGUI_TEST(ui_page_keys) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	auto& state = s_ui_access::state(ui);
	auto bounds = s_rectf::from_edges(100, 100, 500, 400);
	bool open = true, inner = false;
	const auto draw = [&] {
		s_ui_window_desc desc;
		desc.m_placement = &bounds;
		desc.m_open = &open;
		if (auto opened = ui.window("w", "Window", desc)) {
			if (inner)
				if (auto area = ui.scroll_area("inner", 80.f))
					ui.button("only", "Only");
			for (int i = 0; i < 30; ++i)
				ui.label("text");
		}
	};
	const uint64_t id = scope_hash("w", 0);
	const auto offset = [&] { return state.find(piece_id(id, ui_piece::body))->m_values[0]; };
	const auto press = [&](uint8_t key, uint8_t modifiers = 0) {
		fixture.key(key, modifiers);
		fixture.frame(draw);
		return ui.event_used(0);
	};

	// before anyone touched the ui they are the application's, Tab is not
	fixture.settle(draw);
	for (const uint8_t key : { uint8_t(VK_END), uint8_t(VK_NEXT), uint8_t(VK_PRIOR), uint8_t(VK_HOME) })
		FGUI_CHECK(!press(key) && offset() == 0.f);
	FGUI_CHECK(press(VK_TAB) && state.m_focus == piece_id(id, ui_piece::close));

	// only the close button can have the focus here. it lies beside what scrolls
	const auto* const body = state.find(piece_id(id, ui_piece::body));
	const float limit = body->m_values[1] - body->m_values[2];
	FGUI_CHECK(press(VK_NEXT) && offset() > 100.f && press(VK_END) && close_to(offset(), limit) && press(VK_HOME) && offset() == 0.f);

	fixture.click(nowhere);
	fixture.frame(draw);
	FGUI_CHECK(!press(VK_END) && offset() == 0.f);
	fixture.click(background_of_title);
	fixture.frame(draw);
	FGUI_CHECK(!state.m_focus && press(VK_END) && close_to(offset(), limit) && press(VK_HOME));
	fixture.click(nowhere); // gives them back
	fixture.frame(draw);
	FGUI_CHECK(!press(VK_END) && offset() == 0.f);

	// not while the mouse holds something, a new key as little as one that was down before
	fixture.down(background_of_title);
	fixture.frame(draw);
	press(VK_NEXT);
	FGUI_CHECK(offset() == 0.f);
	fixture.up(background_of_title);
	fixture.key_down(VK_NEXT);
	fixture.frame(draw);
	const float page = offset();
	FGUI_CHECK(page > 100.f);
	fixture.down(background_of_title);
	fixture.key_down(VK_NEXT, 0, true);
	fixture.frame(draw);
	FGUI_CHECK(offset() == page && ui.event_used(1));
	fixture.up(background_of_title);
	fixture.key_up(VK_NEXT);
	fixture.frame(draw);
	press(VK_HOME);

	// an area that shows everything passes them on
	inner = true;
	fixture.settle(draw);
	press(VK_TAB);
	FGUI_CHECK(state.m_focus == id_of({ "w", "inner", "only" }));
	FGUI_CHECK(press(VK_NEXT) && offset() > 100.f && state.find(scope_hash("inner", id))->m_values[0] == 0.f);
}

// several events of a frame scroll one after the other, and what the last Tab reached is on the screen
FGUI_TEST(ui_tab_places) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	auto& state = s_ui_access::state(ui);
	s_panel panel{ fixture };
	const auto draw = [&] {
		panel([&] {
			for (int i = 0; i < 30; ++i)
				ui.button(i, "x");
			if (auto area = ui.scroll_area("inner", 100.f))
				for (int i = 0; i < 20; ++i)
					ui.button(i, "y");
		});
	};
	const auto offset = [&] { return state.find(piece_id(scope_hash("w", 0), ui_piece::body))->m_values[0]; };
	const auto shown = [&](uint64_t id) {
		for (const auto& record : state.m_last)
			if (record.m_id == id)
				return state.m_focus == id && fixture.count(ui_part::focus) == 1 && record.m_hit.m_top == record.m_bounds.m_top && record.m_hit.m_bottom == record.m_bounds.m_bottom;
		return false;
	};
	fixture.settle(draw);
	fixture.wheel(background, -1000.f);
	fixture.frame(draw);
	for (int i = 0; i < 14; ++i)
		fixture.key(VK_TAB);
	fixture.frame(draw);
	FGUI_CHECK(shown(id_of({ "w", 13 })));

	fixture.wheel(background, -1000.f);
	fixture.key(VK_TAB);
	fixture.frame(draw);
	FGUI_CHECK(shown(id_of({ "w", 14 })));

	// who turns the wheel afterwards wants to look elsewhere
	fixture.key(VK_TAB);
	fixture.wheel(background, 1000.f);
	fixture.frame(draw);
	FGUI_CHECK(state.m_focus == id_of({ "w", 15 }) && offset() == 0.f);

	// back over the end into an area in the area
	for (int i = 0; i < 20; ++i)
		fixture.key(VK_TAB, modifier_shift);
	fixture.frame(draw);
	FGUI_CHECK(shown(id_of({ "w", "inner", 15 })));
}

// the scale or a metric changes under a pointer that moves. nothing of that movement is lost, and nothing is added
FGUI_TEST(ui_rescale_drag) {
	enum class ui_held { slider, window, thumb };
	const auto drag = [](ui_held what, float step, int changes) {
		c_ui_fixture fixture;
		auto& ui = fixture.m_ui;
		auto& state = s_ui_access::state(ui);
		auto bounds = s_rectf::from_edges(100, 100, 500, 400);
		float value = 20.f;
		const auto draw = [&] {
			show_window(ui, "w", bounds, [&] {
				ui.slider("s", {}, value, { 0.f, 100.f, step });
				for (int i = 0; i < 30; ++i)
					ui.label("x");
			});
		};
		fixture.settle(draw);
		const auto start = what == ui_held::slider ? fixture.middle(ui_part::blade) : what == ui_held::window ? background_of_title : fixture.middle(ui_part::scroll_thumb);
		fixture.down(start);
		fixture.frame(draw);
		for (int i = 1; i <= 60; ++i) {
			if (changes && i % changes == 0) {
				auto style = ui.style();
				style.m_metrics.m_tree_indent += 0.25f; // of nothing that is here
				ui.set_style(style);
			}
			fixture.move(what == ui_held::thumb ? at(start, 0.f, static_cast<float>(i)) : at(start, static_cast<float>(i)));
			fixture.frame(draw);
		}
		return what == ui_held::slider ? value : what == ui_held::window ? bounds.m_left : state.find(piece_id(scope_hash("w", 0), ui_piece::body))->m_values[0];
	};
	// steps are wider than what the pointer moves in a frame
	FGUI_CHECK(drag(ui_held::slider, 10.f, 0) == 40.f);
	for (const int changes : { 1, 2, 7 }) {
		FGUI_CHECK(drag(ui_held::slider, 10.f, changes) == 40.f);
		FGUI_CHECK(close_to(drag(ui_held::slider, 0.f, changes), drag(ui_held::slider, 0.f, 0)));
		FGUI_CHECK(close_to(drag(ui_held::window, 0.f, changes), 160.f));
		FGUI_CHECK(close_to(drag(ui_held::thumb, 0.f, changes), drag(ui_held::thumb, 0.f, 0), 0.1f));
	}

	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	auto& state = s_ui_access::state(ui);
	auto bounds = s_rectf::from_edges(100, 100, 500, 400);
	float value = 50.f, radius = 2.f;
	s_ui_item field;
	s_ui_trace trace;
	bool own = false, field_first = false;
	const auto draw = [&] {
		show_window(ui, "w", bounds, [&] {
			if (field_first)
				field = ui.item("field", ui_role::text_field);
			trace.add(ui.slider("s", {}, value, { 0.f, 100.f }));
			if (own && ui.slider("r", {}, radius, { 0.f, 12.f }).m_changed) {
				auto style = ui.style();
				style.m_metrics.m_radius_control = radius;
				ui.set_style(style);
			}
			if (!field_first)
				field = ui.item("field", ui_role::text_field);
		});
	};
	const auto restore = [&] {
		fixture.m_input.clear_for(input_cancel::focus_loss);
		FGUI_CHECK(fixture.m_renderer->set_dpi_scale(1.f));
		auto style = ui.style();
		style.m_metrics = {};
		ui.set_style(style);
		fixture.settle(draw);
		value = 50.f;
		fixture.frame(draw);
		trace = {};
	};
	const auto per_unit = [&](size_t index) { return 1. / (fixture.part(ui_part::track, index).m_bounds.width() - 4.); };

	// a slider for a metric changes it by its own movement. one large move, then another in the frame that applies the first
	own = true;
	restore();
	const auto blade_r = fixture.middle(ui_part::blade, 1);
	fixture.down(blade_r);
	fixture.move(at(blade_r, 80.f));
	fixture.frame(draw);
	const float first = radius;
	FGUI_CHECK(close_to(first, 2.f + static_cast<float>(80. * per_unit(1) * 12.)));
	fixture.move(at(blade_r, 160.f));
	fixture.frame(draw);
	FGUI_CHECK(ui.metrics().m_radius_control == first && close_to(radius - first, first - 2.f));
	fixture.up(at(blade_r, 160.f));
	fixture.frame(draw);
	own = false;

	// the scale changes in the frame of the movement
	restore();
	const auto blade = fixture.middle(ui_part::blade);
	fixture.down(blade);
	fixture.frame(draw);
	FGUI_CHECK(fixture.m_renderer->set_dpi_scale(1.5f));
	fixture.move(at(blade, 30.f));
	fixture.frame(draw);
	FGUI_CHECK(close_to(value, 50.f + static_cast<float>(20. * per_unit(0) * 100.), 0.02f));

	// at rest it stays, to the last bit and at any place
	for (const float scale : { 1.1f, 1.25f, 1.5f })
		for (int i = 1; i <= 24; ++i) {
			restore();
			fixture.down(blade);
			fixture.move(at(blade, i * 3.f));
			fixture.frame(draw);
			const float held = value;
			FGUI_CHECK(held > 50.f && fixture.m_renderer->set_dpi_scale(scale));
			fixture.frame(draw);
			fixture.frame(draw);
			FGUI_CHECK(value == held);
		}

	// the application moves the window, no scale and no style is involved
	restore();
	fixture.down(blade);
	fixture.move(at(blade, 10.f));
	fixture.frame(draw);
	const float held = value;
	bounds = s_rectf::from_edges(130, 100, 530, 400);
	fixture.frame(draw);
	FGUI_CHECK(value == held);
	fixture.move(at(blade, 20.f));
	fixture.frame(draw);
	FGUI_CHECK(close_to(value - held, held - 50.f));
	bounds = s_rectf::from_edges(100, 100, 500, 400);

	// a press in that frame was aimed at the picture before it
	for (int way = 0; way < 2; ++way) {
		restore();
		value = 75.f;
		fixture.frame(draw);
		const auto place = fixture.middle(ui_part::blade);
		trace = {};
		if (way) {
			auto style = ui.style();
			style.m_metrics = make_metrics(ui_density::compact);
			ui.set_style(style);
		} else {
			FGUI_CHECK(fixture.m_renderer->set_dpi_scale(1.5f));
		}
		fixture.down(place);
		fixture.frame(draw);
		fixture.frame(draw);
		FGUI_CHECK(value == 75.f && state.m_press == id_of({ "w", "s" }));
		fixture.up(place);
		fixture.frame(draw);
		FGUI_CHECK(value == 75.f && trace.is(0, 0, 0));
	}

	// a click that ended an edit, and then another scale. for one that still waits then see ui_wait_rescaled
	field_first = true; // so that the press does not
	restore();
	fixture.click(fixture.middle(field.m_bounds));
	fixture.frame(draw);
	fixture.click(slider_at(fixture, 0.8f));
	fixture.frame(draw);
	const float pressed = value;
	FGUI_CHECK(close_to(pressed, 80.f, 1.f) && fixture.m_renderer->set_dpi_scale(1.5f));
	fixture.frame(draw);
	FGUI_CHECK(value == pressed && trace.is(1, 1, 0));
}

// windows without a place of their own
FGUI_TEST(ui_default_place_next) {
	for (const auto& [width, height] : { std::pair(320u, 240u), { 480u, 360u }, { 500u, 380u }, { 800u, 600u } }) {
		c_ui_fixture fixture;
		auto& ui = fixture.m_ui;
		fixture.m_backend->m_width = width;
		fixture.m_backend->m_height = height;
		bool open = true;
		fixture.settle([&] {
			for (int i = 0; i < 3; ++i) {
				s_ui_window_desc desc;
				desc.m_open = &open;
				if (auto opened = ui.window(i, "Window", desc))
					ui.label("x");
			}
		});
		for (size_t i = 0; i < 3; ++i) {
			const auto& bounds = fixture.part(ui_part::window, i).m_bounds;
			FGUI_CHECK(bounds.m_left >= 0.f && bounds.m_top >= 0.f && bounds.m_right <= static_cast<float>(width) && bounds.m_bottom <= static_cast<float>(height));
			// each one can be told from the one below it where there is room
			FGUI_CHECK(width < 800 || !i || bounds.m_left > fixture.part(ui_part::window, i - 1).m_bounds.m_left);
		}
	}
}

// what tooltip() and open_popup() refer to
FGUI_TEST(ui_named) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	auto& state = s_ui_access::state(ui);
	auto bounds = s_rectf::from_edges(100, 100, 500, 400), other = s_rectf::from_edges(520, 100, 700, 300);
	float value = 5.f;
	const auto is = [&](uint64_t id, const s_rectf& where) {
		const auto& named = state.m_layout.m_named_bounds;
		return state.m_layout.m_named == id && named.m_left == where.m_left && named.m_top == where.m_top && named.m_right == where.m_right && named.m_bottom == where.m_bottom;
	};
	const auto none = [&] { return !state.m_layout.m_named && state.m_layout.m_named_bounds.empty(); };
	int problems = 0;
	const auto draw = [&] {
		show_window(ui, "w", bounds, [&] {
			FGUI_CHECK(none()); // neither its title nor its body
			ui.button("a", "A");
			const uint64_t a = id_of({ "w", "a" });
			const auto a_bounds = state.m_records.back().m_bounds;
			FGUI_CHECK(is(a, a_bounds));

			// a control of several records names itself first, its pieces are not it
			state.add_item(piece_id(a, ui_piece::plus), ui_role::button, a_bounds, a_bounds);
			FGUI_CHECK(is(a, a_bounds));

			show_window(ui, "other", other, [&] {
				FGUI_CHECK(none());
				ui.button("b", "B");
			});
			FGUI_CHECK(is(a, a_bounds));

			ui.button("a", "The same key"); // not the first one with it
			FGUI_CHECK(!state.m_layout.m_named && state.m_layout.m_named_bounds.m_top > a_bounds.m_bottom);
			ui.slider("s", "Label", value, percent);
			FGUI_CHECK(state.m_layout.m_named == id_of({ "w", "s" }) && close_to(static_cast<float>(state.m_layout.m_named_bounds.width()), static_cast<float>(a_bounds.width())));

			if (auto group = ui.group("g", "Group")) {
				FGUI_CHECK(state.m_layout.m_named == scope_hash("g", scope_hash("w", 0)) && !state.m_layout.m_named_bounds.empty());
				auto deeper = ui.push_id("deeper");
				ui.item("own", ui_role::button);
			}
			FGUI_CHECK(state.m_layout.m_named == id_of({ "w", "g", "deeper", "own" }));
			ui.label("A label has no id, but a place");
			FGUI_CHECK(!state.m_layout.m_named && close_to(static_cast<float>(state.m_layout.m_named_bounds.height()), ui.metrics().m_row));
		});
		FGUI_CHECK(none());
		problems += ui.stats().m_problem_count;
	};
	for (int i = 0; i < 3; ++i)
		fixture.frame(draw);
	FGUI_CHECK(problems == 3); // the key that is there twice
}

// parts that have no look of their own yet reach a painter, with their color
FGUI_TEST(ui_new_parts) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	fixture.frame([&] {
		for (int part = static_cast<int>(ui_part::shade); part <= static_cast<int>(ui_part::separator); ++part) {
			s_ui_paint paint;
			paint.m_part = static_cast<ui_part>(part);
			paint.m_bounds = s_rectf::from_edges(10, 10, 60, 60);
			paint.m_value = 1.f;
			paint.m_color = { 1.f, 0.5f, 0.f, 0.25f };
			ui.paint(paint);
		}
	});
	FGUI_CHECK(fixture.m_parts.size() == 8 && ui.stats().m_problem_count == 0);
	for (const auto& paint : fixture.m_parts)
		FGUI_CHECK(paint.m_color.m_g == 0.5f && paint.m_color.m_a == 0.25f);
}

// a check box in a row that is not only a check box
FGUI_TEST(ui_check_at) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	auto& state = s_ui_access::state(ui);
	s_panel panel{ fixture };
	auto value = ui_check::mixed;
	bool whole = false, off = false;
	s_ui_trace trace;
	s_rectf box;
	const auto draw = [&] {
		panel([&] {
			auto locked = ui.disabled(off);
			const auto row = state.place(state.row_height());
			box = state.centred(row, 16.f);
			box.m_right = box.m_left + 16.f;
			trace.add(state.check_at(state.add_item("c", ui_role::checkbox, whole ? row : box, whole ? row : box), box, value));
		});
	};
	fixture.settle(draw);
	const auto middle = fixture.middle(box);
	fixture.click(at(middle, 40.f)); // beside it
	fixture.frame(draw);
	FGUI_CHECK(trace.is(0, 0, 0) && value == ui_check::mixed);
	fixture.click(middle);
	fixture.frame(draw);
	FGUI_CHECK(trace.is(1, 1, 0, 1) && value == ui_check::on && fixture.count(ui_part::row_hover) == 0 && fixture.count(ui_part::check) == 1);

	// two clicks on a mixed one are on and off, and that is a change
	value = ui_check::mixed;
	trace = {};
	fixture.click(middle);
	fixture.click(middle);
	fixture.frame(draw);
	FGUI_CHECK(value == ui_check::off && trace.is(1, 1, 0, 1));
	fixture.click(middle);
	fixture.click(middle);
	fixture.frame(draw);
	FGUI_CHECK(value == ui_check::off && trace.is(1, 1, 0, 2));

	fixture.key(VK_SPACE);
	fixture.frame(draw);
	FGUI_CHECK(value == ui_check::on && fixture.count(ui_part::focus) == 1 && fixture.part(ui_part::focus).m_bounds.m_right == box.m_right);
	whole = true;
	fixture.settle(draw);
	fixture.click(at(middle, 40.f));
	fixture.frame(draw);
	FGUI_CHECK(value == ui_check::off && fixture.count(ui_part::row_hover) == 1);
	off = true;
	fixture.frame(draw);
	fixture.click(middle);
	fixture.frame(draw);
	FGUI_CHECK(value == ui_check::off && !fixture.part(ui_part::check).m_enabled);
}

// a fade that begins after a sleep is seen from its start. own controls get the same one
FGUI_TEST(ui_fade) {
	c_ui_fixture fixture;
	auto& ui = fixture.m_ui;
	s_panel panel{ fixture };
	s_ui_item own;
	const auto draw = [&] {
		panel([&] {
			ui.button("a", "A");
			own = ui.item("own", ui_role::button);
		});
	};
	constexpr float sleep = 5.f, step = 1.f / 60.f;
	const auto frame = [&](float elapsed) {
		fixture.m_elapsed = elapsed;
		fixture.frame(draw);
	};
	fixture.settle(draw);
	std::vector<std::pair<float, float>> looks[2];
	for (const bool custom : { false, true }) {
		const auto place = custom ? fixture.middle(own.m_bounds) : fixture.middle(ui_part::button);
		const auto look = [&] {
			const auto& paint = fixture.part(ui_part::button);
			looks[custom].push_back(custom ? std::pair(own.m_hover, own.m_press) : std::pair(paint.m_hover, paint.m_press));
			return looks[custom].back();
		};
		fixture.move(nowhere);
		frame(sleep);
		frame(sleep);
		FGUI_CHECK(look() == std::pair(0.f, 0.f) && ui.output().m_redraw_after < 0.f);

		// in, down, up and out, each after a sleep
		fixture.move(place);
		frame(sleep);
		FGUI_CHECK(look() == std::pair(0.f, 0.f) && ui.output().m_redraw_after == 0.f);
		frame(step);
		FGUI_CHECK(look().first > 0.f && looks[custom].back().first < 1.f);
		for (int i = 0; i < 10; ++i)
			frame(step);
		FGUI_CHECK(look() == std::pair(1.f, 0.f) && ui.output().m_redraw_after < 0.f);
		fixture.down(place);
		frame(sleep);
		FGUI_CHECK(look() == std::pair(1.f, 0.f) && ui.output().m_redraw_after == 0.f);
		frame(step);
		FGUI_CHECK(look().second > 0.f && looks[custom].back().second < 1.f);
		frame(sleep);
		FGUI_CHECK(look() == std::pair(1.f, 1.f));
		fixture.up(place);
		frame(sleep);
		FGUI_CHECK(look() == std::pair(1.f, 1.f));
		frame(sleep);
		FGUI_CHECK(look() == std::pair(1.f, 0.f));
		fixture.move(nowhere);
		frame(sleep);
		FGUI_CHECK(look() == std::pair(1.f, 0.f) && ui.stats().m_transitions == 1);
		frame(step);
		FGUI_CHECK(look().first > 0.f && looks[custom].back().first < 1.f);
		frame(sleep); // counts as a tenth of a second
		frame(sleep);
		FGUI_CHECK(look() == std::pair(0.f, 0.f) && ui.stats().m_transitions == 0);
	}
	FGUI_CHECK(looks[0] == looks[1]);

	// switched off, everything is at its end at once
	auto style = ui.style();
	style.m_motion.m_enabled = false;
	ui.set_style(style);
	fixture.move(fixture.middle(own.m_bounds));
	frame(step);
	FGUI_CHECK(own.m_hover == 1.f && ui.output().m_redraw_after < 0.f);
}

namespace {
	constexpr float gap_sample = std::numeric_limits<float>::quiet_NaN();
	constexpr float infinity_sample = std::numeric_limits<float>::infinity();
	constexpr float large_sample = (std::numeric_limits<float>::max)();

	struct s_chart {
		c_ui_fixture m_fixture;
		s_panel m_panel{ m_fixture };
		s_ui_plot_desc m_desc;
		s_ui_plot_result m_result;
		std::vector<float> m_data;
		float m_width = 0.f;
		bool m_off = false, m_open = false, m_scroll = false;

		void draw() {
			auto& ui = m_fixture.m_ui;
			m_panel([&] {
				if (std::exchange(m_open, false))
					ui.open_popup("confirm");
				if (auto modal = ui.popup("confirm", { 160.f, false, true }))
					ui.button("close", "Close");
				const auto chart = [&] {
					auto off = ui.disabled(m_off);
					m_result = ui.plot("chart", m_data.data(), m_data.size(), m_desc);
				};
				if (m_scroll) {
					if (auto area = ui.scroll_area("view", 80.f)) {
						chart();
						ui.space(400.f);
					}
				} else if (m_width > 0.f) {
					if (auto row = ui.row("size", { s_ui_track::fixed(m_width), s_ui_track::flex() })) {
						chart();
						ui.button("next", "Next");
					}
				} else {
					chart();
				}
			});
		}
		void frame() { m_fixture.frame([&] { draw(); }); }
		void settle() { m_fixture.settle([&] { draw(); }); }
		s_rectf area() const { return m_fixture.part(ui_part::list).m_inner; }
		s_rect pixels(float scale = 1.f) const {
			const auto edge = [scale](float x) { return static_cast<int>(std::lround(x * scale)); };
			const auto r = area();
			return { edge(r.m_left), edge(r.m_top), edge(r.m_right), edge(r.m_bottom) };
		}
		std::vector<s_shape_instance> ink(float scale = 1.f) const {
			const auto& list = m_fixture.m_backend->m_list;
			std::vector<s_shape_instance> result;
			for (const auto& cmd : list.cmds)
				if (cmd.scissor == pixels(scale))
					for (uint32_t i = 0; i < cmd.instance_count; ++i)
						result.push_back(list.instances[cmd.first_instance + i]);
			return result;
		}
	};
}

FGUI_TEST(ui_plot_ranges) {
	s_chart chart;
	auto& ui = chart.m_fixture.m_ui;
	const auto& result = chart.m_result;
	chart.settle();
	FGUI_CHECK(!result.m_has_data && chart.ink().empty());
	chart.m_data = { gap_sample, infinity_sample, -infinity_sample };
	chart.frame();
	FGUI_CHECK(!result.m_has_data && !result.m_hovered && chart.ink().empty());
	chart.m_data = { -large_sample, large_sample };
	chart.frame();
	FGUI_CHECK(result.m_has_data && result.m_range.m_min == -large_sample && result.m_range.m_max == large_sample);
	const auto box = chart.area();
	const auto middle = chart.m_fixture.middle(box);
	chart.m_data = { large_sample, large_sample, large_sample };
	chart.frame();
	FGUI_CHECK(result.m_range.m_min == large_sample && result.m_range.m_max == large_sample && chart.ink().size() == 2);
	for (const auto& shape : chart.ink())
		FGUI_CHECK(shape.shape_type == 4 && close_to(shape.params.y, middle.m_y) && close_to(shape.params.w, middle.m_y));
	chart.m_data = { -7.f };
	chart.frame();
	FGUI_CHECK(chart.ink().size() == 1 && close_to(chart.ink()[0].params.x, middle.m_x));
	chart.m_data = { -2.f, 2.f };
	chart.m_desc.m_range = s_ui_plot_range{ -1.f, 1.f };
	chart.frame();
	const auto clipped = chart.ink();
	FGUI_CHECK(result.m_range.m_min == -1.f && result.m_range.m_max == 1.f && !clipped.empty());
	const auto ends = clipped.back().params;
	FGUI_CHECK(clipped.back().shape_type == 4 && close_to(ends.x, box.m_left + 0.25f * float(box.width()), 1.f));
	FGUI_CHECK(close_to(ends.z, box.m_right - 0.25f * float(box.width()), 1.f) && ends.y > ends.w);
	chart.m_data = { -large_sample, large_sample };
	chart.frame();
	const auto extremes = chart.ink();
	FGUI_CHECK(!extremes.empty() && extremes.back().shape_type == 4);
	const auto crossing = extremes.back().params;
	FGUI_CHECK(close_to(crossing.x, middle.m_x) && close_to(crossing.z, middle.m_x) && crossing.y > crossing.w);
	chart.m_data = { 2.f, 4.f };
	chart.frame();
	for (const auto& shape : chart.ink())
		FGUI_CHECK(shape.shape_type != 4);
	for (const s_ui_plot_range range : { s_ui_plot_range{ 2.f, 1.f }, { 0.f, 0.f }, { gap_sample, 1.f }, { 0.f, infinity_sample } }) {
		chart.m_desc.m_range = range;
		chart.frame();
		FGUI_CHECK(!result.m_has_data && !result.m_hovered && ui.problem(0).m_problem == ui_problem::bad_range);
	}
	chart.m_fixture.frame([&] {
		chart.m_panel([&] {
			FGUI_CHECK(!ui.plot("null", nullptr, 3).m_has_data);
			FGUI_CHECK(!ui.plot("overflow", chart.m_data.data(), SIZE_MAX).m_has_data);
		});
	});
	chart.m_desc.m_range.reset();
	for (const float height : { -1.f, infinity_sample, gap_sample, large_sample }) {
		chart.m_desc.m_height = height;
		chart.frame();
		const auto size = chart.m_fixture.part(ui_part::list).m_bounds.height();
		FGUI_CHECK(size >= ui.metrics().m_row && size <= 4096. && !ui.stats().m_problem_count);
	}
}

FGUI_TEST(ui_plot_bars) {
	s_chart chart;
	chart.m_desc.m_kind = ui_plot_kind::bars;
	chart.m_data = { -8.f, -4.f, gap_sample, -2.f };
	chart.settle();
	const auto& result = chart.m_result;
	FGUI_CHECK(result.m_has_data && result.m_range.m_min == -8.f && result.m_range.m_max == 0.f);
	const auto box = chart.area();
	const auto middle = chart.m_fixture.middle(box);
	const auto bars = chart.ink();
	FGUI_CHECK(bars.size() == 3 && bars[0].size.y > bars[1].size.y && bars[1].size.y > bars[2].size.y);
	FGUI_CHECK(bars[0].pos.y == bars[2].pos.y && bars[2].pos.x - bars[1].pos.x > bars[1].pos.x - bars[0].pos.x);
	chart.m_fixture.move(at(middle, 2.f));
	chart.frame();
	FGUI_CHECK(!result.m_hovered);
	chart.m_fixture.move(at(middle, -2.f));
	chart.frame();
	FGUI_CHECK(result.m_hovered && result.m_index == 1 && result.m_value == -4.f);
	chart.m_fixture.move(nowhere);
	chart.m_data = { -large_sample, large_sample };
	chart.frame();
	const auto mixed = chart.ink();
	FGUI_CHECK(mixed.size() == 3 && mixed[1].pos.y == middle.m_y && mixed[2].pos.y == box.m_top);
	FGUI_CHECK(mixed[1].size.y == mixed[2].size.y && mixed[1].pos.y + mixed[1].size.y == box.m_bottom);
	chart.m_desc.m_range = s_ui_plot_range{ 1.f, 3.f };
	chart.frame();
	FGUI_CHECK(chart.ink().size() == 1 && chart.ink()[0].size.y == box.height());
	chart.m_data = { 0.f, 0.f };
	chart.m_desc.m_range.reset();
	chart.frame();
	FGUI_CHECK(result.m_has_data && chart.ink().size() == 1 && chart.ink()[0].pos.y == middle.m_y);
}

FGUI_TEST(ui_plot_pointer) {
	s_chart chart;
	auto& f = chart.m_fixture;
	const auto& result = chart.m_result;
	chart.m_data = { 2.f, gap_sample, 4.f, infinity_sample, 8.f };
	for (const float scale : { 1.f, 1.25f, 1.5f, 2.f }) {
		f.set_scale(scale);
		chart.m_width = 51.f;
		chart.settle();
		const auto box = chart.area();
		const auto middle = f.middle(box);
		f.move(nowhere);
		chart.frame();
		const auto marks = chart.ink(scale);
		FGUI_CHECK(marks.size() == 3);
		for (const auto& shape : marks)
			FGUI_CHECK(shape.shape_type == 4 && shape.params.x == shape.params.z && shape.params.y == shape.params.w);
		for (size_t i = 0; i < 5; ++i) {
			const float x = box.m_left + (float(box.width()) - 1.f / scale) * float(i) / 4.f;
			f.move({ x, middle.m_y });
			chart.frame();
			FGUI_CHECK(result.m_hovered == (i % 2 == 0));
			if (result.m_hovered)
				FGUI_CHECK(result.m_index == i && result.m_value == chart.m_data[i] && chart.ink(scale).size() <= marks.size() + 2);
		}
		f.move({ box.m_right, middle.m_y });
		chart.frame();
		FGUI_CHECK(!result.m_hovered);
		f.move(middle);
		chart.frame();
		FGUI_CHECK(result.m_hovered && result.m_index == 2);
		f.down(middle);
		chart.frame();
		FGUI_CHECK(!s_ui_access::state(f.m_ui).m_press && !result.m_hovered);
		f.up(middle);
		chart.m_off = true;
		chart.frame();
		FGUI_CHECK(!result.m_hovered && !f.part(ui_part::list).m_enabled && chart.ink(scale).size() == 3);
		chart.m_off = false;
		chart.m_width = 2.f;
		chart.frame();
		FGUI_CHECK(!result.m_hovered && f.count(ui_part::button) == 1);
	}
	chart.m_width = 0.f;
	chart.settle();
	f.move(f.middle(chart.area()));
	chart.frame();
	FGUI_CHECK(result.m_hovered);
	chart.m_open = true;
	chart.frame();
	FGUI_CHECK(!result.m_hovered);
	chart.settle();
	FGUI_CHECK(!result.m_hovered && f.count(ui_part::shade) == 1);
}

FGUI_TEST(ui_plot_scroll) {
	s_chart chart;
	auto& f = chart.m_fixture;
	chart.m_scroll = true;
	chart.m_desc.m_height = 160.f;
	chart.m_data = { 2.f, 5.f, 2.f };
	chart.settle();
	const auto box = chart.area();
	const auto mid = f.middle(box);
	f.move(at(mid, 0.f, 20.f));
	chart.frame();
	FGUI_CHECK(!chart.m_result.m_hovered);
	const auto inside = at(mid, 0.f, -40.f);
	f.move(inside);
	chart.frame();
	FGUI_CHECK(chart.m_result.m_hovered);
	bool clipped = false;
	for (const auto& cmd : f.m_backend->m_list.cmds)
		if (cmd.scissor.left == box.m_left && cmd.scissor.right == box.m_right)
			clipped |= cmd.scissor.top == box.m_top && cmd.scissor.bottom <= mid.m_y;
	FGUI_CHECK(clipped);
	f.wheel(inside, -4.f);
	chart.settle();
	FGUI_CHECK(!chart.m_result.m_hovered && !chart.m_result.m_has_data && !f.count(ui_part::list));
}

FGUI_TEST(ui_plot_dense) {
	s_chart chart;
	auto& f = chart.m_fixture;
	chart.m_width = 64.f;
	chart.m_data.resize(1000000, 5.f);
	auto& data = chart.m_data;
	data[42] = 9.f;
	data[43] = gap_sample;
	data[44] = 1.f;
	chart.settle();
	const auto box = chart.area();
	const auto mid = f.middle(box);
	const auto ink = chart.ink();
	FGUI_CHECK(ink.size() <= box.width() * 4);
	bool low = false, high = false;
	for (const auto& shape : ink) {
		const auto& p = shape.params;
		FGUI_CHECK(shape.shape_type == 4 && p.x <= p.z && std::abs(p.y - p.w) <= box.height() / 2.);
		low |= close_to(p.y, box.m_bottom, 1.f) || close_to(p.w, box.m_bottom, 1.f);
		high |= close_to(p.y, box.m_top, 1.f) || close_to(p.w, box.m_top, 1.f);
	}
	FGUI_CHECK(low && high);
	f.move(mid);
	chart.frame();
	FGUI_CHECK(chart.m_result.m_hovered && chart.m_result.m_index > 400000 && chart.m_result.m_index < 600000);
	data[chart.m_result.m_index] = 6.f;
	chart.frame();
	FGUI_CHECK(chart.m_result.m_value == 6.f);
	f.move(nowhere);
	chart.m_desc.m_kind = ui_plot_kind::bars;
	chart.frame();
	const auto bars = chart.ink();
	FGUI_CHECK(bars.size() <= 2 * box.width() && bars.size() >= 2 && bars[0].pos.x == bars[1].pos.x);
	FGUI_CHECK(bars[0].size.y + bars[1].size.y == box.height() && (std::min)(bars[0].size.y, bars[1].size.y) > 0.f);
	for (size_t i = 0; i < data.size(); i += 2)
		data[i] = gap_sample;
	chart.m_desc.m_kind = ui_plot_kind::line;
	chart.frame();
	const auto broken = chart.ink();
	FGUI_CHECK(!broken.empty() && broken.size() <= box.width() * 4);
	for (const auto& mark : broken)
		FGUI_CHECK(mark.params.x == mark.params.z && mark.params.y == mark.params.w);

	chart.m_width = 0.f;
	chart.m_panel.m_bounds = s_rectf::from_edges(10, 10, 780, 400);
	f.set_scale(4.f);
	data.resize(50000);
	for (size_t i = 0; i < data.size(); ++i)
		data[i] = float(i % 7);
	chart.settle();
	FGUI_CHECK(chart.area().width() * 4 > 2048 && chart.ink(4.f).size() <= 4 * 2048);
	chart.m_desc.m_kind = ui_plot_kind::bars;
	chart.frame();
	// the old pointer in client pixels is over the much wider plot after rescaling
	FGUI_CHECK(chart.m_result.m_hovered && chart.ink(4.f).size() == 2048 + 2);
	f.move(nowhere);
	chart.frame();
	FGUI_CHECK(!chart.m_result.m_hovered && chart.ink(4.f).size() == 2048);
}

FGUI_TEST(ui_plot_cost) {
	s_chart chart;
	auto& f = chart.m_fixture;
	using clock = std::chrono::steady_clock;
	for (const size_t count : { 256u, 1000000u }) {
		chart.m_data.resize(count);
		for (size_t i = 0; i < count; ++i)
			chart.m_data[i] = float(i % 79);
		for (const auto kind : { ui_plot_kind::line, ui_plot_kind::bars }) {
			chart.m_desc.m_kind = kind;
			chart.settle();
			f.move(f.middle(chart.area()));
			chart.settle();
			const auto instances = chart.ink().size();
			FGUI_CHECK(instances && instances <= 4 * chart.area().width() + 2);
			const auto entries = f.m_ui.stats().m_entries;
			const auto start = clock::now();
			const auto before = allocations;
			constexpr int frames = 12;
			for (int i = 0; i < frames; ++i) {
				chart.frame();
				FGUI_CHECK(chart.m_result.m_hovered && f.m_ui.stats().m_entries == entries);
				FGUI_CHECK(!f.m_ui.stats().m_measured && allocations == before);
			}
			const auto elapsed = std::chrono::duration<double, std::micro>(clock::now() - start).count();
			FGUI_CHECK(f.m_ui.output().m_redraw_after < 0.f);
			std::printf("%s %zu samples, %.0f px, %zu instances, %.1f us/frame including recording\n",
				kind == ui_plot_kind::line ? "line" : "bars", count, chart.area().width(), instances, elapsed / frames);
		}
	}
}
