#pragma once
#include <Windows.h>
#include <chrono>
#include <optional>

using steady_clock = std::chrono::steady_clock;

// 120 frames per second at most, also on a faster display and where Present does not wait
constexpr std::chrono::nanoseconds least_frame_time(1000000000 / 120);

// a resize skips one frame, and what a control changes can be shown further up only in the next
constexpr int frames_after_input = 3;

// nobody tells a window that it is in sight again, so it looks that often
constexpr float covered_interval = 0.5f;

/*
* @brief Decides after each frame whether the next one is needed.
*/
class c_pace {
public:
	// for every message, also for those that arrive while frames are still being drawn
	void wake() { m_frames_left = frames_after_input; }

	/*
	* @param redraw_after - s_ui_output::m_redraw_after.
	* @param covered - the frame was submitted, but nobody could see it.
	* @return Seconds the program may wait for a message, negative for any time. Nothing: draw the next frame.
	*/
	std::optional<float> after_frame(float redraw_after, bool may_sleep, bool minimized, bool covered) {
		if (m_frames_left > 0)
			--m_frames_left;
		if (minimized)
			return -1.f;
		if (covered)
			return covered_interval;

		const bool input_is_shown = m_frames_left == 0;
		const bool ui_is_at_rest = redraw_after != 0.f;
		if (may_sleep && input_is_shown && ui_is_at_rest)
			return redraw_after;
		return {};
	}

private:
	int m_frames_left = frames_after_input;
};

/*
* @brief Waits without using the processor. Sleep alone would turn 8 ms into up to 16.
*/
class c_frame_timer {
public:
	c_frame_timer() : m_timer(CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS)) {}
	~c_frame_timer() {
		if (m_timer)
			CloseHandle(m_timer);
	}
	c_frame_timer(const c_frame_timer&) = delete;
	c_frame_timer& operator=(const c_frame_timer&) = delete;

	void wait_until(steady_clock::time_point due) const {
		using ticks = std::chrono::duration<LONGLONG, std::ratio<1, 10000000>>; // of 100 ns, negative ones count from now
		for (auto now = steady_clock::now(); now < due; now = steady_clock::now()) {
			LARGE_INTEGER left{};
			left.QuadPart = -std::chrono::ceil<ticks>(due - now).count();
			if (!m_timer || !SetWaitableTimer(m_timer, &left, 0, nullptr, nullptr, FALSE) || WaitForSingleObject(m_timer, INFINITE) != WAIT_OBJECT_0)
				Sleep(static_cast<DWORD>(std::chrono::ceil<std::chrono::milliseconds>(due - now).count())); // before windows 10 1803
		}
	}

private:
	HANDLE m_timer = nullptr;
};
