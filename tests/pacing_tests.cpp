#include "test.h"
#include "window_backend.h"
#include "../flashgui/frame_pacer.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <crtdbg.h>
#include <functional>
#include <limits>
#include <thread>

namespace {
	using namespace fgui;
	using namespace fgui::tests;
	using namespace std::chrono_literals;
	using ns = std::chrono::nanoseconds;

	constexpr float not_a_number = std::numeric_limits<float>::quiet_NaN();
	constexpr auto forever = (pace_time::max)();
	const pace_time zero = pace_time(1000s);

	s_frame_pacing rates(float most, float minimized = 0.f, float covered = 0.f, float unfocused = 0.f) {
		s_frame_pacing pacing;
		pacing.m_max_fps = most;
		pacing.m_minimized_fps = minimized;
		pacing.m_covered_fps = covered;
		pacing.m_unfocused_fps = unfocused;
		return pacing;
	}

	// frames that need no time, with a clock of its own
	struct s_clock {
		c_frame_schedule m_schedule;
		s_frame_pacing m_pacing;
		s_pace_view m_view;
		uint64_t m_wakes = 1;
		pace_time m_now = zero;

		explicit s_clock(const s_frame_pacing& pacing) : m_pacing(pacing) {}
		void frame(float redraw_after = 0.f) {
			m_schedule.begin(m_now, m_wakes, m_pacing);
			m_schedule.end(m_now, redraw_after);
		}
		s_pace_plan plan() const { return m_schedule.plan(m_now, m_view, m_wakes, m_pacing); }
		bool due_in(ns earliest, ns latest, frame_pace pace) const {
			const auto next = plan();
			return next.m_earliest == m_now + earliest && next.m_latest == m_now + latest && next.m_pace == pace;
		}
		// as if the last wake were long ago
		void settle() {
			for (int i = 0; i < 3; ++i)
				frame();
		}
	};

	constexpr ns sixtieth(16666667);
}

FGUI_TEST(pace_limit) {
	// 10,000 frames, each up to 1 ms late in an order that repeats
	for (const float fps : { 60.f, 144.f, 59.94f, 7.5f }) {
		s_clock clock(rates(fps));
		clock.frame();
		for (int i = 0; i < 10000; ++i) {
			const auto plan = clock.plan();
			FGUI_CHECK(plan.m_earliest == plan.m_latest && plan.m_latest > clock.m_now && plan.m_pace == frame_pace::limited);
			clock.m_now = plan.m_latest + ns((i * 7919) % 1000001);
			clock.frame();
		}
		const double seconds = std::chrono::duration<double>(clock.m_now - zero).count();
		FGUI_CHECK(std::abs(seconds * fps - 10000.) < 1.);
	}

	// late by less than half an interval: the next one comes on time. by more: it begins anew
	for (const auto& [late, next] : { std::pair<ns, ns>{ ns(6666667), sixtieth - ns(6666667) }, { ns(10000000), sixtieth } }) {
		s_clock clock(rates(60.f));
		clock.frame();
		clock.m_now += sixtieth + late;
		clock.frame();
		FGUI_CHECK(clock.due_in(next, next, frame_pace::limited));
	}

	s_clock clock(rates(60.f));
	clock.frame();
	clock.m_now += 3s; // a hitch: nothing is caught up
	for (int i = 0; i < 3; ++i) {
		clock.frame();
		FGUI_CHECK(clock.due_in(sixtieth, sixtieth, frame_pace::limited));
		clock.m_now += sixtieth;
	}
	clock.m_now -= sixtieth / 2; // and one that comes too early moves nothing into the future
	clock.frame();
	clock.frame();
	FGUI_CHECK(clock.due_in(sixtieth, sixtieth, frame_pace::limited));

	s_clock free(rates(0.f));
	FGUI_CHECK(free.due_in(0ns, 0ns, frame_pace::full)); // before the first frame
	free.frame();
	FGUI_CHECK(free.due_in(0ns, 0ns, frame_pace::full));
}

FGUI_TEST(pace_slowdown) {
	const auto pacing = rates(0.f, 5.f, 10.f, 20.f);
	s_clock clock(pacing);
	clock.frame();
	clock.m_view.m_unfocused = true;
	FGUI_CHECK(clock.due_in(0ns, 50ms, frame_pace::unfocused));
	clock.m_view.m_covered = true;
	FGUI_CHECK(clock.due_in(10ms, 100ms, frame_pace::covered));
	clock.m_view.m_minimized = true;
	FGUI_CHECK(clock.due_in(10ms, 200ms, frame_pace::minimized));
	clock.m_view.m_covered = clock.m_view.m_unfocused = false;
	FGUI_CHECK(clock.due_in(10ms, 200ms, frame_pace::minimized));

	// the lowest rate counts, not the last state. of equal ones the last is named
	clock.m_view.m_covered = clock.m_view.m_unfocused = true;
	clock.m_pacing = rates(0.f, 20.f, 10.f, 5.f);
	FGUI_CHECK(clock.due_in(10ms, 200ms, frame_pace::unfocused));
	clock.m_pacing = rates(0.f, 20.f, 5.f, 10.f);
	FGUI_CHECK(clock.due_in(10ms, 200ms, frame_pace::covered));
	clock.m_pacing = rates(0.f, 5.f, 5.f, 5.f);
	FGUI_CHECK(clock.due_in(10ms, 200ms, frame_pace::minimized));

	// 0 is no limit, but nobody sees more than 100 a second
	clock.m_pacing = rates(0.f);
	FGUI_CHECK(clock.due_in(10ms, 10ms, frame_pace::minimized));
	clock.m_view = {};
	clock.m_view.m_unfocused = true;
	FGUI_CHECK(clock.due_in(0ns, 0ns, frame_pace::full));

	// with a limit the lower one wins
	clock.m_pacing = rates(5.f, 0.f, 0.f, 10.f);
	clock.frame();
	FGUI_CHECK(clock.due_in(200ms, 200ms, frame_pace::limited));
	clock.m_pacing = rates(20.f, 0.f, 0.f, 10.f);
	FGUI_CHECK(clock.due_in(50ms, 100ms, frame_pace::unfocused));
}

FGUI_TEST(pace_wake) {
	s_clock clock(rates(60.f, 0.f, 1.f));
	clock.m_view.m_covered = true;
	clock.frame();
	FGUI_CHECK(clock.due_in(sixtieth, 1s, frame_pace::covered));

	// input before the limit is over waits for it, after it the frame is due at once
	++clock.m_wakes;
	FGUI_CHECK(clock.due_in(sixtieth, sixtieth, frame_pace::limited));
	clock.m_now += 500ms;
	FGUI_CHECK(clock.plan().m_latest <= clock.m_now);

	// that frame has seen it, so it asks for no second one
	clock.frame();
	FGUI_CHECK(clock.due_in(sixtieth, 1s, frame_pace::covered));

	// without a limit too, nobody sees more than 100 a second
	clock.m_pacing = rates(0.f, 0.f, 1.f);
	clock.frame();
	++clock.m_wakes;
	FGUI_CHECK(clock.due_in(10ms, 10ms, frame_pace::covered));
}

FGUI_TEST(pace_rest) {
	s_clock clock(rates(60.f));
	clock.settle();
	const auto rest = [&clock](float seconds) {
		clock.frame(seconds);
		return clock.plan();
	};
	FGUI_CHECK(rest(0.f).m_latest == clock.m_now + sixtieth && rest(not_a_number).m_latest == clock.m_now + sixtieth);
	FGUI_CHECK(rest(0.35f).m_pace == frame_pace::resting && std::abs((rest(0.35f).m_latest - clock.m_now - 350ms).count()) < 1000);
	FGUI_CHECK(rest(-1.f).m_latest == forever && rest(std::numeric_limits<float>::infinity()).m_latest == forever && rest(-1.f).m_earliest == clock.m_now + sixtieth);
	FGUI_CHECK(rest(0.001f).m_latest == clock.m_now + sixtieth && rest(0.001f).m_pace == frame_pace::limited); // never shorter than the limit

	// counts from the end of the frame, the limit from its begin
	clock.m_schedule.begin(clock.m_now, clock.m_wakes, clock.m_pacing);
	clock.m_schedule.end(clock.m_now + 5ms, 1.f);
	FGUI_CHECK(clock.due_in(sixtieth, 1005ms, frame_pace::resting));

	// three frames after a wake, the fourth rests
	++clock.m_wakes;
	FGUI_CHECK(clock.plan().m_latest == clock.m_now + sixtieth);
	for (int i = 0; i < 2; ++i)
		FGUI_CHECK(rest(-1.f).m_latest == clock.m_now + sixtieth);
	FGUI_CHECK(rest(-1.f).m_latest == forever);

	// at the start as well, and the longer of rest and slowdown counts
	s_clock fresh(rates(0.f, 0.f, 0.f, 10.f));
	fresh.m_view.m_unfocused = true;
	for (int i = 0; i < 2; ++i) {
		fresh.frame(1.f);
		FGUI_CHECK(fresh.due_in(0ns, 100ms, frame_pace::unfocused));
	}
	fresh.frame(1.f);
	FGUI_CHECK(fresh.due_in(0ns, 1s, frame_pace::resting));
	fresh.frame(0.05f);
	FGUI_CHECK(fresh.due_in(0ns, 100ms, frame_pace::unfocused));

	// for one frame only
	fresh.m_view = {};
	fresh.m_schedule.begin(fresh.m_now, fresh.m_wakes, fresh.m_pacing);
	FGUI_CHECK(fresh.due_in(0ns, 0ns, frame_pace::full));
}

FGUI_TEST(pace_retry_stopped) {
	s_clock clock(rates(1.f, 1.f, 1.f, 1.f));
	clock.settle();
	clock.frame(-1.f);
	FGUI_CHECK(clock.plan().m_latest == forever);
	clock.m_view.m_retry = clock.m_view.m_minimized = true;
	FGUI_CHECK(clock.due_in(0ns, 0ns, frame_pace::full)); // a resize never waits

	clock.m_view = {};
	clock.m_view.m_stopped = true;
	clock.m_pacing = rates(0.f);
	FGUI_CHECK(clock.due_in(10ms, 10ms, frame_pace::stopped)); // and no rest, or nobody would try to recover
	clock.m_pacing = rates(60.f);
	clock.frame(-1.f);
	FGUI_CHECK(clock.due_in(sixtieth, sixtieth, frame_pace::limited));
}

FGUI_TEST(pace_next_try) {
	// a failed resize: nothing can be drawn until the next try, so no frame before that. a wake gives one all the same
	s_clock clock(rates(0.f, 5.f));
	clock.settle();
	clock.frame();
	clock.m_view.m_stopped = true;
	clock.m_view.m_next_try = clock.m_now + 300ms;
	FGUI_CHECK(clock.due_in(10ms, 300ms, frame_pace::stopped)); // messages count after the first 10 ms
	++clock.m_wakes;
	FGUI_CHECK(clock.due_in(10ms, 10ms, frame_pace::stopped));
	--clock.m_wakes;
	clock.m_view.m_next_try = clock.m_now - 1s;
	FGUI_CHECK(clock.due_in(10ms, 10ms, frame_pace::stopped));

	// with the old buffers it goes on drawing, and rests at most until then
	clock.m_view.m_stopped = false;
	clock.m_view.m_next_try = clock.m_now + 300ms;
	FGUI_CHECK(clock.due_in(0ns, 0ns, frame_pace::full));
	clock.frame(-1.f);
	FGUI_CHECK(clock.due_in(0ns, 300ms, frame_pace::resting));
	clock.frame(0.1f);
	FGUI_CHECK(clock.plan().m_latest < clock.m_now + 101ms);
	clock.frame(-1.f);
	clock.m_view.m_next_try = clock.m_now - 1s;
	FGUI_CHECK(clock.due_in(0ns, 10ms, frame_pace::resting)); // never a loop without a pause
}

FGUI_TEST(pace_two) {
	// two windows drawn by turns, the thread waits for the earlier one after each
	s_clock first(rates(60.f)), second(rates(60.f));
	pace_time now = zero;
	int frames[2] = {};
	const auto draw = [&](s_clock& clock, int& count) {
		clock.m_now = now;
		clock.frame();
		++count;
		now += 1ms; // the work of a frame
		const auto a = first.plan(), b = second.plan();
		const auto due = !frames[1] ? a.m_latest : (std::min)(a.m_latest, b.m_latest);
		now = (std::max)(now, due);
	};
	while (now < zero + 10s) {
		draw(first, frames[0]);
		draw(second, frames[1]);
	}
	FGUI_CHECK(std::abs(frames[0] - 600) <= 2 && std::abs(frames[1] - 600) <= 2);
}

FGUI_TEST(pace_uncovered) {
	const RECT bounds{ 0, 0, 100, 100 };
	const auto left = [&bounds](std::initializer_list<RECT> above) {
		c_uncovered area(bounds);
		for (const auto& each : above)
			area.cover(each);
		return !area.empty();
	};
	FGUI_CHECK(left({}) && !left({ { 0, 0, 100, 100 } }) && !left({ { -50, -50, 500, 500 } }));
	FGUI_CHECK(left({ { 0, 0, 100, 99 } }) && left({ { 0, 1, 100, 100 } }) && left({ { 1, 0, 100, 100 } }) && left({ { 0, 0, 99, 100 } }));
	FGUI_CHECK(!left({ { 0, 0, 50, 100 }, { 50, 0, 100, 100 } }) && left({ { 0, 0, 50, 100 }, { 51, 0, 100, 100 } }));
	FGUI_CHECK(!left({ { 20, 20, 60, 60 }, { 0, 0, 100, 40 }, { 0, 0, 40, 100 }, { 40, 60, 100, 100 }, { 60, 30, 100, 70 } }));
	FGUI_CHECK(left({ { 200, 200, 300, 300 } }) && left({ { 10, 10, 10, 90 } }));
	FGUI_CHECK(c_uncovered({ 5, 5, 5, 9 }).empty());

	// stripes leave more pieces than it keeps. then it stays visible, whatever comes
	c_uncovered area({ 0, 0, 1000, 10 });
	for (int i = 0; i < 100; ++i)
		area.cover({ i * 10, 0, i * 10 + 5, 10 });
	area.cover({ 0, 0, 1000, 10 });
	FGUI_CHECK(!area.empty());
}

namespace {
	// a renderer without a window. standalone: as if it presented itself
	struct s_unseen {
		c_input m_input;
		c_shown_backend* m_backend = nullptr;
		std::unique_ptr<c_renderer> m_renderer;

		explicit s_unseen(render_mode mode) {
			auto backend = std::make_unique<c_shown_backend>();
			m_backend = backend.get();
			backend->set_mode(mode);
			m_renderer = s_backend_access::make_renderer(std::move(backend), m_input, {});
			m_renderer->initialize();
		}
		s_frame_stats frame(float redraw_after = 0.f) {
			m_renderer->begin_frame();
			m_renderer->redraw_after(redraw_after);
			m_renderer->end_frame();
			s_frame_stats stats{};
			(void)m_renderer->get_frame_stats(stats);
			return stats;
		}
	};

	double seconds_since(pace_time start) { return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count(); }
}

FGUI_TEST(pace_values) {
	FGUI_CHECK(!set_max_fps(60.f)); // no renderer
	c_context empty;
	FGUI_CHECK(!set_max_fps(empty, 60.f));
	wait_for_frame();
	wait_for_frame({ &empty, nullptr });
	wait_for_frame(nullptr, 0);

	s_unseen unseen(render_mode::hosted);
	auto& renderer = *unseen.m_renderer;
	const auto same = [&renderer](const s_frame_pacing& pacing) {
		const auto& now = renderer.frame_pacing();
		return now.m_max_fps == pacing.m_max_fps && now.m_minimized_fps == pacing.m_minimized_fps && now.m_covered_fps == pacing.m_covered_fps &&
			now.m_unfocused_fps == pacing.m_unfocused_fps && now.m_wait == pacing.m_wait;
	};
	FGUI_CHECK(same(s_frame_pacing::off()));
	const auto kept = rates(60.f, 2.f, 3.f, 4.f);
	FGUI_CHECK(renderer.set_frame_pacing(kept) && same(kept));
	for (const float bad : { 0.05f, 10001.f, -1.f, not_a_number, std::numeric_limits<float>::infinity() }) {
		FGUI_CHECK(!renderer.set_frame_pacing(rates(bad)) && !renderer.set_frame_pacing(rates(1.f, bad)));
		FGUI_CHECK(!renderer.set_frame_pacing(rates(1.f, 1.f, bad)) && !renderer.set_frame_pacing(rates(1.f, 1.f, 1.f, bad)) && same(kept));
	}
	auto unknown = kept;
	unknown.m_wait = static_cast<frame_wait>(2);
	FGUI_CHECK(!renderer.set_frame_pacing(unknown) && same(kept));
	FGUI_CHECK(renderer.set_frame_pacing(rates(0.1f)) && renderer.set_frame_pacing(rates(10000.f)));

	const s_frame_pacing standard, off = s_frame_pacing::off();
	FGUI_CHECK(!standard.m_max_fps && standard.m_minimized_fps == 10.f && standard.m_covered_fps == 10.f && !standard.m_unfocused_fps && standard.m_wait == frame_wait::automatic);
	FGUI_CHECK(!off.m_max_fps && !off.m_minimized_fps && !off.m_covered_fps && !off.m_unfocused_fps);
}

FGUI_TEST(pace_hosted) {
	s_unseen unseen(render_mode::hosted);
	auto& renderer = *unseen.m_renderer;
	renderer.set_frame_stats(true);
	unseen.frame();
	FGUI_CHECK(renderer.time_to_next_frame() == 0.f); // nothing is limited

	// end_frame never waits there, the host asks
	FGUI_CHECK(renderer.set_frame_pacing(rates(2.f, 1.f, 1.f, 1.f))); // the states of a window do not count without one
	const auto start = std::chrono::steady_clock::now();
	for (int i = 0; i < 4; ++i)
		FGUI_CHECK(!unseen.frame().m_pace_wait_ns);
	FGUI_CHECK(seconds_since(start) < 0.4);
	const float left = renderer.time_to_next_frame();
	FGUI_CHECK(left > 0.f && left <= 0.5f);

	FGUI_CHECK(renderer.set_frame_pacing(s_frame_pacing::off()));
	unseen.frame(-1.f);
	FGUI_CHECK(renderer.time_to_next_frame() == -1.f);
	renderer.wake();
	FGUI_CHECK(renderer.time_to_next_frame() == 0.f);

	// a stopped one of a host that asked for nothing stays as fast as it was
	unseen.m_backend->skip(true);
	unseen.frame();
	FGUI_CHECK(renderer.time_to_next_frame() == 0.f);
}

FGUI_TEST(pace_wait) {
	s_unseen unseen(render_mode::standalone);
	auto& renderer = *unseen.m_renderer;
	renderer.set_frame_stats(true);

	// the wait lies before the next frame, and that one names it
	FGUI_CHECK(renderer.set_frame_pacing(rates(100.f)));
	auto start = std::chrono::steady_clock::now();
	FGUI_CHECK(!unseen.frame().m_pace_wait_ns);
	double waited = 0.;
	for (int i = 0; i < 5; ++i) {
		const auto stats = unseen.frame();
		FGUI_CHECK(stats.m_pace == frame_pace::limited && stats.m_pace_wait_ns > 1000000 && stats.m_cpu_ns < stats.m_pace_wait_ns);
		waited += stats.m_pace_wait_ns / 1e9;
	}
	FGUI_CHECK(waited > 0.03 && waited <= seconds_since(start) && seconds_since(start) >= 0.0599);

	// by hand nothing waits by itself
	auto by_hand = rates(2.f);
	by_hand.m_wait = frame_wait::manual;
	FGUI_CHECK(renderer.set_frame_pacing(by_hand));
	start = std::chrono::steady_clock::now();
	unseen.frame();
	unseen.frame();
	FGUI_CHECK(seconds_since(start) < 0.3);

	// one that was abandoned does not wait either
	FGUI_CHECK(renderer.set_frame_pacing(rates(2.f)));
	start = std::chrono::steady_clock::now();
	renderer.begin_frame();
	renderer.abandon_frame();
	FGUI_CHECK(seconds_since(start) < 0.3);

	// a wake from another thread ends a rest that would last
	FGUI_CHECK(renderer.set_frame_pacing(s_frame_pacing::off()));
	for (int i = 0; i < 3; ++i)
		unseen.frame();
	start = std::chrono::steady_clock::now();
	std::thread other([&renderer] {
		Sleep(50);
		renderer.wake();
	});
	unseen.frame(1.f);
	other.join();
	FGUI_CHECK(seconds_since(start) > 0.04 && seconds_since(start) < 0.9);
	FGUI_CHECK(unseen.frame().m_pace == frame_pace::resting);
	FGUI_CHECK(!unseen.frame().m_pace_wait_ns);
}

namespace {
	// something that another thread does while this one waits
	template <typename fn>
	double wait_with(fn&& wait, std::function<void()> meanwhile) {
		const auto start = std::chrono::steady_clock::now();
		std::thread other([&] {
			Sleep(30);
			meanwhile();
		});
		wait();
		const double seconds = seconds_since(start);
		other.join();
		return seconds;
	}
}

FGUI_TEST(pace_close) {
	// closing ends a rest that nothing else would end, and a long limit too
	for (const float most : { 0.f, 0.1f }) {
		const auto pacer = std::make_shared<c_frame_pacer>(nullptr, true);
		FGUI_CHECK(pacer->set_pacing(rates(most)));
		s_frame_end frame;
		frame.m_may_wait = true;
		const auto draw = [&](float redraw_after) {
			pacer->begin(std::chrono::steady_clock::now());
			pacer->redraw_after(redraw_after);
			pacer->end(frame);
		};
		if (most == 0.f)
			for (int i = 0; i < 2; ++i)
				draw(-1.f);
		const double seconds = wait_with([&] { draw(-1.f); }, [&] { pacer->close(); });
		FGUI_CHECK(seconds > 0.02 && seconds < 0.5 && pacer->time_left() == -1.f);
	}
}

FGUI_TEST(pace_listen) {
	MSG msg{};
	PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE); // makes the queue
	const DWORD thread = GetCurrentThreadId();
	const auto post = [thread] { PostThreadMessageW(thread, WM_APP, 0, 0); };
	const auto taken = [&msg] { return PeekMessageW(&msg, nullptr, WM_APP, WM_APP, PM_REMOVE) != FALSE; };

	// a limit of one frame per second gives way to a message, but not before 0.1 s
	s_unseen slow(render_mode::standalone);
	FGUI_CHECK(slow.m_renderer->set_frame_pacing(rates(1.f)));
	const double early = wait_with([&] { slow.frame(); }, post);
	FGUI_CHECK(early > 0.09 && early < 0.5 && taken());

	// one of 12 does not, and a wake lifts neither
	s_unseen fast(render_mode::standalone);
	FGUI_CHECK(fast.m_renderer->set_frame_pacing(rates(12.f)));
	FGUI_CHECK(wait_with([&] { fast.frame(); }, post) > 0.08 && taken());
	FGUI_CHECK(fast.m_renderer->set_frame_pacing(rates(4.f)));
	FGUI_CHECK(wait_with([&] { fast.frame(); }, [&] { fast.m_renderer->wake(); }) > 0.24);
}

FGUI_TEST(pace_not_presented) {
	// a resize that failed is tried again only in a later frame, so that has to come
	s_unseen unseen(render_mode::standalone);
	auto& renderer = *unseen.m_renderer;
	renderer.set_frame_stats(true);
	for (int i = 0; i < 2; ++i)
		unseen.frame(-1.f);
	unseen.m_backend->m_presents = false;
	const auto start = std::chrono::steady_clock::now();
	for (int i = 0; i < 4; ++i)
		unseen.frame(-1.f);
	FGUI_CHECK(seconds_since(start) >= 0.0399 && seconds_since(start) < 0.5);
	FGUI_CHECK(unseen.frame(-1.f).m_pace == frame_pace::stopped);

	// with buffers of the old size it can rest, but not for longer than until the next try
	s_unseen stretched(render_mode::standalone);
	stretched.m_renderer->set_frame_stats(true);
	for (int i = 0; i < 4; ++i)
		stretched.frame(0.f);
	stretched.m_backend->fail_resize();
	const auto rest = std::chrono::steady_clock::now();
	stretched.frame(-1.f);
	FGUI_CHECK(seconds_since(rest) > 0.02 && seconds_since(rest) < 0.5);
	FGUI_CHECK(stretched.frame(0.f).m_pace == frame_pace::resting && stretched.m_renderer->time_to_next_frame() == 0.f); // an animation goes on

	// what a host presents is not known here
	s_unseen hosted(render_mode::hosted);
	hosted.m_backend->m_presents = false;
	for (int i = 0; i < 3; ++i)
		hosted.frame(-1.f);
	FGUI_CHECK(hosted.m_renderer->time_to_next_frame() == -1.f);
}

FGUI_TEST(pace_abandoned) {
	// the backend sleeps itself while minimized, unless end_frame does it
	s_unseen unseen(render_mode::standalone);
	const auto paced = [&](bool ends) {
		unseen.m_renderer->begin_frame();
		ends ? unseen.m_renderer->end_frame() : unseen.m_renderer->abandon_frame();
		return unseen.m_backend->m_saw_paced;
	};
	FGUI_CHECK(unseen.m_renderer->set_frame_pacing(rates(0.f, 10.f)));
	FGUI_CHECK(!paced(true) && paced(true) && paced(false) && !paced(false) && !paced(true) && paced(true));
	FGUI_CHECK(unseen.m_renderer->set_frame_pacing(s_frame_pacing::off()));
	FGUI_CHECK(!paced(true) && !paced(true));
}

FGUI_TEST(pace_milliseconds) {
	// without a timer this goes to Sleep, where a negative one never ends
	const auto now = std::chrono::steady_clock::now();
	using std::chrono::nanoseconds;
	for (const auto late : { nanoseconds(0), nanoseconds(1), nanoseconds(1000000), nanoseconds(1500000), nanoseconds(5000000000) })
		FGUI_CHECK(milliseconds_until(now - late, now) == 0);
	FGUI_CHECK(milliseconds_until(now + nanoseconds(1), now) == 1 && milliseconds_until(now + nanoseconds(1500000), now) == 2);
	FGUI_CHECK(milliseconds_until((pace_time::max)(), now) == 24 * 3600 * 1000);
}

FGUI_TEST(pace_rest_unpaced) {
	// the frames without any pacing count as well, so one that asks to rest long after the last input does it at once
	auto pacer = std::make_shared<c_frame_pacer>(nullptr, false);
	const auto frame = [&](float after) {
		pacer->begin(std::chrono::steady_clock::now());
		pacer->redraw_after(after);
		pacer->end({});
	};
	for (const auto& pacing : { rates(10000.f), s_frame_pacing::off() }) {
		pacer = std::make_shared<c_frame_pacer>(nullptr, false);
		FGUI_CHECK(pacer->set_pacing(pacing));
		for (int i = 0; i < 5; ++i)
			frame(0.f);
		frame(-1.f);
		FGUI_CHECK(pacer->time_left() == -1.f);
	}

	// but not before the three after it
	pacer->wake();
	for (int i = 0; i < 2; ++i) {
		frame(-1.f);
		FGUI_CHECK(pacer->time_left() == 0.f);
	}
	frame(-1.f);
	FGUI_CHECK(pacer->time_left() == -1.f);
}

FGUI_TEST(pace_manual) {
	// through the pacer, wait_for_frame only gathers contexts
	const auto pacer = std::make_shared<c_frame_pacer>(nullptr, false), other = std::make_shared<c_frame_pacer>(nullptr, false);
	const auto frame = [](c_frame_pacer& target, float redraw_after) {
		target.begin(std::chrono::steady_clock::now());
		target.redraw_after(redraw_after);
		target.end({});
	};
	const auto wait = [&] {
		pacer->gather(pacer);
		pacer->gather(other);
		pacer->gather(other);
		pacer->wait_gathered(true);
	};
	FGUI_CHECK(pacer->set_pacing(rates(20.f)) && other->set_pacing(rates(1.f)));
	frame(*pacer, 0.f);
	frame(*other, 0.f);
	auto start = std::chrono::steady_clock::now();
	while (pacer->time_left() != 0.f)
		wait();
	FGUI_CHECK(seconds_since(start) > 0.03 && seconds_since(start) < 0.5 && other->time_left() > 0.f); // the earlier one counts

	// a wake comes back at once, but the limit still holds
	frame(*pacer, 0.f);
	start = std::chrono::steady_clock::now();
	other->wake();
	wait();
	FGUI_CHECK(seconds_since(start) < 0.04 && pacer->time_left() > 0.f);

	// a message of this thread too
	MSG msg{};
	PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE);
	FGUI_CHECK(PostThreadMessageW(GetCurrentThreadId(), WM_APP, 0, 0));
	start = std::chrono::steady_clock::now();
	wait();
	FGUI_CHECK(seconds_since(start) < 0.04);
	FGUI_CHECK(PeekMessageW(&msg, nullptr, WM_APP, WM_APP, PM_REMOVE));

	// nobody waits for a closed one
	const auto closed = std::make_shared<c_frame_pacer>(nullptr, true);
	FGUI_CHECK(closed->set_pacing(rates(0.1f)));
	frame(*closed, 0.f);
	FGUI_CHECK(closed->time_left() > 0.f);
	closed->close();
	FGUI_CHECK(closed->time_left() == -1.f);
	start = std::chrono::steady_clock::now();
	closed->gather(closed);
	closed->wait_gathered(true);
	FGUI_CHECK(seconds_since(start) < 0.5);
}

FGUI_TEST(pace_last_reference) {
	// the renderer went away during the wait, so the pacer itself holds the last reference and lets go of it at the end
	auto pacer = std::make_shared<c_frame_pacer>(nullptr, false);
	const std::weak_ptr<c_frame_pacer> watch = pacer;
	auto& waiting = *pacer;
	waiting.gather(std::move(pacer));
	[[maybe_unused]] const int flags = _CrtSetDbgFlag(_CRTDBG_REPORT_FLAG);
	_CrtSetDbgFlag(flags | _CRTDBG_DELAY_FREE_MEM_DF); // a freed block is kept, and a write to it shows
	waiting.wait_gathered(true);
	const bool untouched = _CrtCheckMemory() != FALSE;
	_CrtSetDbgFlag(flags);
	FGUI_CHECK(watch.expired() && untouched);
}

FGUI_TEST(pace_thread) {
	// several renderers of one thread: none slows another, and one that is no longer drawn does not count
	s_unseen fast(render_mode::standalone), slow(render_mode::standalone), idle(render_mode::standalone);
	FGUI_CHECK(fast.m_renderer->set_frame_pacing(rates(50.f)) && slow.m_renderer->set_frame_pacing(rates(1.f)));
	idle.frame();
	const auto start = std::chrono::steady_clock::now();
	for (int i = 0; i < 6; ++i) {
		fast.frame();
		if (!i)
			slow.frame();
	}
	FGUI_CHECK(seconds_since(start) > 0.09 && seconds_since(start) < 0.7);

	// a limited one next to one that is not: the thread stays free
	const auto again = std::chrono::steady_clock::now();
	for (int i = 0; i < 6; ++i) {
		slow.frame();
		idle.frame();
	}
	FGUI_CHECK(seconds_since(again) < 1.5);
}
