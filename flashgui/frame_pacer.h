#pragma once
#include <Windows.h>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include "include/flashgui/frame_pacing.h"

namespace fgui {
	using pace_time = std::chrono::steady_clock::time_point;

	bool valid_pacing(const s_frame_pacing& pacing) noexcept;

	struct s_pace_view {
		bool m_minimized = false, m_covered = false, m_unfocused = false;
		bool m_stopped = false; // context stopped, the device lost, or the frame was not presented although it could be seen
		bool m_retry = false;   // the frame was skipped for a resize
		pace_time m_next_try{}; // a resize failed and is tried again then
	};

	struct s_pace_plan {
		pace_time m_earliest, m_latest; // messages count only between both. m_latest = max(): only a wake ends it
		frame_pace m_pace = frame_pace::full;
	};

	// when the next frame is due. takes every time as a parameter and calls nothing
	class c_frame_schedule {
	public:
		/*
		* @param wakes - how many there were so far. a new one gives three frames without a rest.
		*/
		void begin(pace_time now, uint64_t wakes, const s_frame_pacing& pacing) noexcept;
		void end(pace_time now, float redraw_after) noexcept; // nan counts as 0
		s_pace_plan plan(pace_time now, const s_pace_view& view, uint64_t wakes, const s_frame_pacing& pacing) const noexcept;

	private:
		bool m_begun = false;
		pace_time m_start{}; // of the last frame
		pace_time m_grid{};  // where the limit counts from, so its errors do not add up
		pace_time m_end{};
		float m_redraw_after = 0.f;
		uint64_t m_wakes = 0;
		int m_frames_left = 0;
	};

	// what is left of a rectangle after others were laid over it. with too many pieces it gives up and stays uncovered
	class c_uncovered {
	public:
		explicit c_uncovered(const RECT& bounds) noexcept;
		void cover(const RECT& by) noexcept;
		bool empty() const noexcept { return !m_count; }

	private:
		std::array<RECT, 64> m_pieces;
		size_t m_count = 0;
		bool m_given_up = false;
	};

	struct s_pace_wait {
		uint64_t m_ns = 0;
		frame_pace m_pace = frame_pace::full;
	};

	// how a frame went
	struct s_frame_end {
		bool m_stopped = false, m_retry = false; // see s_pace_view
		bool m_failed = false;   // it should have been presented and was not
		bool m_occluded = false; // Present said that nobody sees it
		bool m_may_wait = false; // false for a swapchain of the host
		std::chrono::milliseconds m_next_try{ -1 }; // from now, after a failed resize. negative: none failed
	};

	// rounded up, 0 for one that has passed: as a DWORD a negative one would be INFINITE
	DWORD milliseconds_until(pace_time due, pace_time now) noexcept;

	// which thread is in calls of a renderer or has a frame open. one word, so another thread sees all of it at once
	class c_renderer_use {
	public:
		struct s_now {
			uint32_t m_thread = 0; // that came last
			uint32_t m_calls = 0;  // running, one inside of the other
			bool m_frame = false;

			bool any() const noexcept { return m_calls || m_frame; }
		};

		s_now now() const noexcept {
			const uint64_t state = m_state;
			return { static_cast<uint32_t>(state), static_cast<uint32_t>((state & ~frame_open) >> 32), (state & frame_open) != 0 };
		}
		void enter() noexcept {
			uint64_t state = m_state;
			while (!m_state.compare_exchange_weak(state, (state & ~thread_bits) + one_call + GetCurrentThreadId())) {}
		}
		void leave() noexcept { m_state -= one_call; }
		void leave(bool open) noexcept {
			uint64_t state = m_state;
			while (!m_state.compare_exchange_weak(state, (state & ~frame_open) - one_call + (open ? frame_open : 0))) {}
		}

	private:
		static constexpr uint64_t thread_bits = 0xffffffff, one_call = uint64_t(1) << 32, frame_open = uint64_t(1) << 63;
		std::atomic<uint64_t> m_state = 0;
	};

	// during a call that can run the window procedure or needs the renderer until its end
	struct s_call_mark {
		// frame_open: for the calls that begin or end a frame, read when they end
		explicit s_call_mark(c_renderer_use& use, const bool* frame_open = nullptr) noexcept : m_use(use), m_frame_open(frame_open) { use.enter(); }
		~s_call_mark() { m_frame_open ? m_use.leave(*m_frame_open) : m_use.leave(); }
		s_call_mark(const s_call_mark&) = delete;
		s_call_mark& operator=(const s_call_mark&) = delete;

		c_renderer_use& m_use;
		const bool* const m_frame_open;
	};

	// the schedule of one renderer, what its window looks like, and the wait. render thread unless marked
	class c_frame_pacer : public std::enable_shared_from_this<c_frame_pacer> {
	public:
		/*
		* @param hwnd - null for hosted rendering, which has only the limit and redraw_after.
		* @param owned - a window of the library: its c_window tells about focus and closing.
		*/
		c_frame_pacer(HWND hwnd, bool owned);
		~c_frame_pacer();
		c_frame_pacer(const c_frame_pacer&) = delete;
		c_frame_pacer& operator=(const c_frame_pacer&) = delete;

		bool set_pacing(const s_frame_pacing& pacing) noexcept;
		const s_frame_pacing& pacing() const noexcept { return m_pacing; }
		void redraw_after(float seconds) noexcept { m_redraw_after = seconds; }
		bool covered() const noexcept { return m_covered; } // as of the last look
		c_renderer_use& use() noexcept { return m_use; }    // any thread

		// what was waited since the frame before
		s_pace_wait begin(pace_time now) noexcept;

		void end(const s_frame_end& frame) noexcept;

		float time_left() noexcept; // see c_renderer::time_to_next_frame

		// wait_for_frame: gather the contexts in one of them, then wait there. from the first to the second they are in use
		void gather(std::shared_ptr<c_frame_pacer> pacer) noexcept;
		void wait_gathered(bool by_hand) noexcept;

		// any thread
		void wake() noexcept;
		void set_focused(bool focused) noexcept { m_focused = focused; }
		void close() noexcept; // and wakes, nothing else ends a rest

		// the process ends and other threads are gone, one of them can have held the lock. from now on no destructor asks for it
		static void leave_to_os() noexcept;

	private:
		bool closed() const noexcept;
		bool active() const noexcept; // else nothing is asked or waited for, as before there was any pacing
		s_pace_plan plan(pace_time now) noexcept;
		bool look_covered(pace_time now) noexcept;
		void gather_thread() noexcept;
		HANDLE wake_event() noexcept;
		bool arm_timer(pace_time due, pace_time now) noexcept;
		void pass_time(pace_time due) noexcept;

		const HWND m_hwnd;
		const bool m_owned;
		s_frame_pacing m_pacing = s_frame_pacing::off();
		c_frame_schedule m_schedule;
		pace_time m_begun{}, m_begun_before{}; // the last two frames
		float m_redraw_after = 0.f; // this frame's
		bool m_stopped = false, m_retry = false, m_failed = false, m_occluded = false;
		pace_time m_next_try{}; // see s_pace_view
		bool m_covered = false;
		bool m_looked = false;
		pace_time m_look{};
		s_pace_wait m_waited;
		std::vector<std::shared_ptr<c_frame_pacer>> m_group; // of the current wait
		HANDLE m_timer = nullptr;
		bool m_timer_asked = false;

		c_renderer_use m_use;
		std::atomic<uint64_t> m_wakes = 1; // the first frame counts as one
		std::atomic<HANDLE> m_event = nullptr;
		std::atomic<bool> m_focused = false;
		std::atomic<bool> m_closed = false;
		std::atomic<DWORD> m_thread = 0; // that began the last frame
		c_frame_pacer* m_next = nullptr; // of all in this copy, behind a lock
	};
}
