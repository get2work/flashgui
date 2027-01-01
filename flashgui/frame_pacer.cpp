#include "pch.h"
#include "frame_pacer.h"
#include "include/flashgui/window.h"
#include "window_frame.h"

#include <cmath>

using namespace fgui;

static constexpr auto least_idle = std::chrono::milliseconds(10); // between two frames that nobody sees
static constexpr auto covered_look = std::chrono::milliseconds(100);
static constexpr auto visible_look = std::chrono::milliseconds(250);
static constexpr auto longest_deaf = std::chrono::milliseconds(100); // without a look at messages, wakes and closing
static constexpr auto forever = (pace_time::max)();
static constexpr size_t most_events = MAXIMUM_WAIT_OBJECTS - 2; // beside the timer and the message queue

static SRWLOCK pacers_lock = SRWLOCK_INIT;
static c_frame_pacer* pacers = nullptr;
static std::atomic<bool> left_to_os = false;

bool fgui::valid_pacing(const s_frame_pacing& pacing) noexcept {
	for (const float rate : { pacing.m_max_fps, pacing.m_minimized_fps, pacing.m_covered_fps, pacing.m_unfocused_fps })
		if (!(rate == 0.f || (rate >= 0.1f && rate <= 10000.f)))
			return false;
	return pacing.m_wait <= frame_wait::manual;
}

static std::chrono::nanoseconds interval(float rate) noexcept {
	return std::chrono::nanoseconds(static_cast<int64_t>(1e9 / rate + 0.5));
}

void c_frame_schedule::begin(pace_time now, uint64_t wakes, const s_frame_pacing& pacing) noexcept {
	m_grid = [&] {
		if (!m_begun || pacing.m_max_fps == 0.f)
			return now;
		const auto step = interval(pacing.m_max_fps);
		const auto planned = m_grid + step;
		// a little late: the next one is not. after a hitch nothing is caught up
		return now >= planned && now - planned <= step / 2 ? planned : now;
	}();
	if (!m_begun || wakes != m_wakes)
		m_frames_left = 3; // a resize skips one, and what a control changes can be shown further up only in the next
	m_wakes = wakes;
	m_start = m_end = now;
	m_redraw_after = 0.f;
	m_begun = true;
}

void c_frame_schedule::end(pace_time now, float redraw_after) noexcept {
	m_end = now;
	m_redraw_after = std::isnan(redraw_after) ? 0.f : redraw_after;
	if (m_frames_left > 0)
		--m_frames_left;
}

s_pace_plan c_frame_schedule::plan(pace_time now, const s_pace_view& view, uint64_t wakes, const s_frame_pacing& pacing) const noexcept {
	if (!m_begun || view.m_retry)
		return { now, now };

	s_pace_plan result{ m_start, m_start };
	const auto add = [&result](pace_time due, frame_pace pace) {
		if (due < result.m_latest)
			return;
		result.m_latest = due;
		result.m_pace = pace;
	};

	if (pacing.m_max_fps != 0.f) {
		result.m_earliest = m_grid + interval(pacing.m_max_fps);
		add(result.m_earliest, frame_pace::limited);
	}
	const bool woken = wakes != m_wakes;
	if (m_redraw_after != 0.f && !m_frames_left && !view.m_stopped && !woken) {
		constexpr float most_seconds = 1e8f;
		const bool endless = m_redraw_after < 0.f || m_redraw_after > most_seconds;
		auto due = endless ? forever : m_end + std::chrono::ceil<std::chrono::nanoseconds>(std::chrono::duration<double>(m_redraw_after));
		if (view.m_next_try != pace_time{}) // the least pause, because one that is overdue can be held up
			due = (std::min)(due, (std::max)(view.m_next_try, m_start + least_idle));
		add(due, frame_pace::resting);
	}

	const auto slow = [&](bool applies, float rate, std::chrono::nanoseconds least, frame_pace pace) {
		if (!applies)
			return;
		result.m_earliest = (std::max)(result.m_earliest, m_start + least);
		add(m_start + (rate != 0.f && !woken ? (std::max)(interval(rate), least) : least), pace);
	};
	if (pacing.m_unfocused_fps != 0.f && !woken)
		slow(view.m_unfocused, pacing.m_unfocused_fps, {}, frame_pace::unfocused);
	slow(view.m_covered, pacing.m_covered_fps, least_idle, frame_pace::covered);
	slow(view.m_minimized, pacing.m_minimized_fps, least_idle, frame_pace::minimized);
	slow(view.m_stopped, 0.f, least_idle, frame_pace::stopped);
	if (view.m_stopped && !woken) // nothing can be drawn until then
		add(view.m_next_try, frame_pace::stopped);
	return result;
}

c_uncovered::c_uncovered(const RECT& bounds) noexcept {
	if (bounds.left < bounds.right && bounds.top < bounds.bottom)
		m_pieces[m_count++] = bounds;
}

void c_uncovered::cover(const RECT& by) noexcept {
	if (m_given_up)
		return;

	const auto before = m_pieces;
	const size_t count = std::exchange(m_count, 0);
	for (size_t i = 0; i < count; ++i) {
		const RECT& piece = before[i];
		const RECT shared{ (std::max)(piece.left, by.left), (std::max)(piece.top, by.top), (std::min)(piece.right, by.right), (std::min)(piece.bottom, by.bottom) };
		const bool apart = shared.left >= shared.right || shared.top >= shared.bottom;
		const RECT rest[] = { { piece.left, piece.top, piece.right, shared.top }, { piece.left, shared.bottom, piece.right, piece.bottom },
			{ piece.left, shared.top, shared.left, shared.bottom }, { shared.right, shared.top, piece.right, shared.bottom } };
		for (const RECT& part : rest) {
			const RECT& kept = apart ? piece : part;
			if (kept.left < kept.right && kept.top < kept.bottom) {
				if (m_count == m_pieces.size()) {
					m_given_up = true;
					return;
				}
				m_pieces[m_count++] = kept;
			}
			if (apart)
				break;
		}
	}
}

// only what surely lets nothing through. in doubt our window is visible
static bool opaque(HWND hwnd, RECT& bounds) noexcept {
	if (!IsWindowVisible(hwnd) || IsIconic(hwnd))
		return false;
	SetLastError(ERROR_SUCCESS);
	const auto ex = static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_EXSTYLE));
	if (!ex && GetLastError() != ERROR_SUCCESS)
		return false;
	if (ex & (WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP))
		return false;
	if (ex & WS_EX_LAYERED) {
		BYTE alpha = 0;
		DWORD flags = 0;
		if (!GetLayeredWindowAttributes(hwnd, nullptr, &alpha, &flags) || (flags & LWA_COLORKEY) || ((flags & LWA_ALPHA) && alpha < 255))
			return false;
	}
	RECT region{};
	return GetWindowRgnBox(hwnd, &region) == ERROR && !window_cloaked(hwnd) && visible_bounds(hwnd, bounds);
}

struct s_cover_search {
	HWND m_root;
	c_uncovered m_left;
	bool m_found = false;
};

static BOOL CALLBACK cover_with(HWND hwnd, LPARAM lparam) {
	auto& search = *reinterpret_cast<s_cover_search*>(lparam);
	search.m_found = hwnd == search.m_root;
	if (search.m_found)
		return FALSE; // the rest lies under it

	RECT bounds{};
	if (opaque(hwnd, bounds))
		search.m_left.cover(bounds);
	return !search.m_left.empty();
}

static bool covered_by_windows(HWND hwnd, HWND root, bool empty_is_covered = false) noexcept {
	const c_physical_pixels physical;
	if (window_cloaked(root) || !MonitorFromWindow(hwnd, MONITOR_DEFAULTTONULL))
		return true;

	RECT client{};
	if (!GetClientRect(hwnd, &client))
		return false;
	if (client.right <= 0 || client.bottom <= 0)
		return empty_is_covered;
	// a client at the screen origin also maps with a zero offset
	SetLastError(ERROR_SUCCESS);
	if (!MapWindowPoints(hwnd, nullptr, reinterpret_cast<POINT*>(&client), 2) && GetLastError() != ERROR_SUCCESS)
		return false;
	s_cover_search search{ root, c_uncovered(client) };
	if (search.m_left.empty())
		return false;
	EnumWindows(cover_with, reinterpret_cast<LPARAM>(&search));
	return search.m_left.empty();
}

bool c_window::covered_now() const noexcept {
	if (!handle || !IsWindowVisible(handle) || IsIconic(handle))
		return true;
	const HWND root = GetAncestor(handle, GA_ROOT);
	return root && (IsIconic(root) || covered_by_windows(handle, root, true));
}

c_frame_pacer::c_frame_pacer(HWND hwnd, bool owned) : m_hwnd(hwnd), m_owned(owned) {
	AcquireSRWLockExclusive(&pacers_lock);
	m_next = pacers;
	pacers = this;
	ReleaseSRWLockExclusive(&pacers_lock);
}

c_frame_pacer::~c_frame_pacer() {
	if (left_to_os)
		return;

	AcquireSRWLockExclusive(&pacers_lock);
	auto link = &pacers;
	while (*link != this)
		link = &(*link)->m_next;
	*link = m_next;
	ReleaseSRWLockExclusive(&pacers_lock);

	if (m_timer)
		CloseHandle(m_timer);
	if (const HANDLE event = m_event)
		CloseHandle(event);
}

bool c_frame_pacer::set_pacing(const s_frame_pacing& pacing) noexcept {
	if (!valid_pacing(pacing))
		return false;
	m_pacing = pacing;
	if (pacing.m_covered_fps == 0.f)
		m_covered = m_looked = false;
	return true;
}

bool c_frame_pacer::closed() const noexcept {
	return m_owned ? m_closed.load() : m_hwnd && !IsWindow(m_hwnd);
}

bool c_frame_pacer::active() const noexcept {
	return m_redraw_after != 0.f || m_pacing.m_max_fps != 0.f || m_pacing.m_minimized_fps != 0.f || m_pacing.m_covered_fps != 0.f || m_pacing.m_unfocused_fps != 0.f;
}

s_pace_wait c_frame_pacer::begin(pace_time now) noexcept {
	m_schedule.begin(now, m_wakes, m_pacing);
	m_begun_before = std::exchange(m_begun, now);
	m_thread = GetCurrentThreadId();
	m_redraw_after = 0.f;
	return std::exchange(m_waited, {});
}

void c_frame_pacer::end(const s_frame_end& frame) noexcept {
	m_stopped = frame.m_stopped;
	m_retry = frame.m_retry;
	m_failed = frame.m_failed;
	m_occluded = frame.m_occluded;

	// one without any pacing counts as a frame too, but does not look at the clock
	const bool paced = active();
	const auto now = paced ? std::chrono::steady_clock::now() : m_begun;
	m_next_try = frame.m_next_try.count() < 0 ? pace_time{} : now + frame.m_next_try;
	m_schedule.end(now, m_redraw_after);
	if (!paced || !frame.m_may_wait || m_pacing.m_wait == frame_wait::manual || closed() || plan(now).m_latest <= now)
		return;

	gather_thread();
	wait_gathered(false);
}

float c_frame_pacer::time_left() noexcept {
	if (closed())
		return -1.f;

	const auto now = std::chrono::steady_clock::now();
	const auto due = plan(now).m_latest;
	return due <= now ? 0.f : due == forever ? -1.f : std::chrono::duration<float>(due - now).count();
}

s_pace_plan c_frame_pacer::plan(pace_time now) noexcept {
	if (!active())
		return { now, now };

	s_pace_view view;
	view.m_stopped = m_stopped || m_failed; // the old picture is still there, so the next try must not rest
	view.m_retry = m_retry;
	view.m_next_try = m_stopped ? pace_time{} : m_next_try;
	if (m_hwnd && !m_retry) {
		// a state without a rate is not asked for, unless it explains why nothing was presented
		RECT client{};
		const bool minimized = (m_failed || m_next_try != pace_time{} || m_pacing.m_minimized_fps != 0.f) && (IsIconic(m_hwnd) || !IsWindowVisible(m_hwnd) ||
			!GetClientRect(m_hwnd, &client) || client.right <= 0 || client.bottom <= 0);
		view.m_minimized = minimized && m_pacing.m_minimized_fps != 0.f;
		view.m_stopped = m_stopped || (m_failed && !minimized);
		if (minimized) // no size to take over
			view.m_next_try = {};
		view.m_unfocused = m_pacing.m_unfocused_fps != 0.f && !(m_owned ? m_focused.load() : GetForegroundWindow() == GetAncestor(m_hwnd, GA_ROOT));
		view.m_covered = m_pacing.m_covered_fps != 0.f && !view.m_minimized && look_covered(now);
	}
	return m_schedule.plan(now, view, m_wakes, m_pacing);
}

bool c_frame_pacer::look_covered(pace_time now) noexcept {
	if (m_looked && now - m_look < (m_covered ? std::chrono::milliseconds(covered_look) : visible_look))
		return m_covered;

	m_looked = true;
	m_look = now;
	const HWND root = GetAncestor(m_hwnd, GA_ROOT);
	if (GetForegroundWindow() == root)
		return m_covered = false;

	// only the first look after a frame: the next one may be long in coming, and until then nobody would take it back
	return m_covered = std::exchange(m_occluded, false) || covered_by_windows(m_hwnd, root);
}

void c_frame_pacer::gather(std::shared_ptr<c_frame_pacer> pacer) noexcept {
	try {
		if (std::find(m_group.begin(), m_group.end(), pacer) != m_group.end())
			return;
		m_group.push_back(std::move(pacer));
		m_group.back()->m_use.enter();
	} catch (const std::bad_alloc&) {
		// that one is not waited for
	}
}

void c_frame_pacer::gather_thread() noexcept {
	const DWORD thread = m_thread;
	AcquireSRWLockExclusive(&pacers_lock);
	for (auto* pacer = pacers; pacer; pacer = pacer->m_next) {
		// one that the program no longer draws would be due for good
		if (pacer->m_thread != thread || pacer->m_begun < m_begun_before)
			continue;
		try {
			m_group.reserve(m_group.size() + 1);
		} catch (const std::bad_alloc&) {
			break;
		}
		// one that is being destroyed on another thread gives none, its destructor waits for the lock
		if (auto shared = pacer->weak_from_this().lock())
			m_group.push_back(std::move(shared));
	}
	ReleaseSRWLockExclusive(&pacers_lock);
}

void c_frame_pacer::close() noexcept {
	m_closed = true;
	wake();
}

void c_frame_pacer::leave_to_os() noexcept {
	left_to_os = true;
}

void c_frame_pacer::wake() noexcept {
	// counted first. the waiter makes its event first and then reads the count, so one of both sees the other
	++m_wakes;
	if (const HANDLE event = m_event)
		SetEvent(event);
}

HANDLE c_frame_pacer::wake_event() noexcept {
	if (!m_event)
		m_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
	return m_event;
}

DWORD fgui::milliseconds_until(pace_time due, pace_time now) noexcept {
	if (due <= now)
		return 0;
	constexpr auto most = std::chrono::hours(24);
	return static_cast<DWORD>(std::chrono::ceil<std::chrono::milliseconds>((std::min)(std::chrono::nanoseconds(due - now), std::chrono::nanoseconds(most))).count());
}

bool c_frame_pacer::arm_timer(pace_time due, pace_time now) noexcept {
	if (!std::exchange(m_timer_asked, true)) {
		m_timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
		if (!m_timer) // before windows 10 1803
			m_timer = CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);
	}
	if (!m_timer)
		return false;

	using ticks = std::chrono::duration<LONGLONG, std::ratio<1, 10000000>>; // of 100 ns, negative ones count from now
	LARGE_INTEGER left{};
	left.QuadPart = -std::chrono::ceil<ticks>(due - now).count();
	return SetWaitableTimer(m_timer, &left, 0, nullptr, nullptr, FALSE) != FALSE;
}

void c_frame_pacer::pass_time(pace_time due) noexcept {
	for (auto now = std::chrono::steady_clock::now(); now < due; now = std::chrono::steady_clock::now())
		if (!arm_timer(due, now) || WaitForSingleObject(m_timer, INFINITE) != WAIT_OBJECT_0)
			Sleep(milliseconds_until(due, std::chrono::steady_clock::now()));
}

void c_frame_pacer::wait_gathered(bool by_hand) noexcept {
	const auto self = weak_from_this().lock(); // the group can hold the last reference

	// the events exist before any plan reads the count of its wakes
	std::array<HANDLE, most_events + 1> handles{};
	DWORD events = 0;
	for (const auto& pacer : m_group)
		if (const HANDLE event = events < most_events ? pacer->wake_event() : nullptr)
			handles[events++] = event;

	const auto first = std::chrono::steady_clock::now();
	auto now = first;
	for (bool planned = false;; planned = true) {
		s_pace_plan next{ forever, forever };
		bool any = false;
		for (const auto& pacer : m_group) {
			if (pacer->closed())
				continue;
			const auto plan = pacer->plan(now);
			if (!planned)
				pacer->m_waited.m_pace = plan.m_pace;
			if (!any || plan.m_latest < next.m_latest || (plan.m_latest == next.m_latest && plan.m_earliest < next.m_earliest))
				next = plan;
			any = true;
		}
		if (!any || next.m_latest <= now)
			break;

		// a mouse would lift the limit, so messages do not count at first. one below 10 per second gives way to them, or windows
		// takes the program for hanging
		if (const auto deaf = (std::min)(next.m_earliest, first + longest_deaf); !by_hand && now < deaf) {
			pass_time(deaf);
			now = std::chrono::steady_clock::now();
			continue;
		}

		// nobody tells a window that it is in sight again
		auto due = next.m_latest;
		if (next.m_pace == frame_pace::covered || m_group.size() > events)
			due = (std::min)(due, now + covered_look);

		DWORD count = events, timeout = INFINITE;
		if (due != forever) {
			if (arm_timer(due, now))
				handles[count++] = m_timer;
			else
				timeout = milliseconds_until(due, now);
		}
		const DWORD result = MsgWaitForMultipleObjectsEx(count, handles.data(), timeout, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
		now = std::chrono::steady_clock::now();
		if (result == WAIT_OBJECT_0 + count || result == WAIT_FAILED || (by_hand && result < WAIT_OBJECT_0 + events))
			break;
	}

	const auto waited = std::chrono::duration_cast<std::chrono::nanoseconds>(now - first).count();
	for (const auto& pacer : m_group) {
		pacer->m_waited.m_ns += waited;
		if (!pacer->m_waited.m_ns)
			pacer->m_waited.m_pace = frame_pace::full;
		if (by_hand)
			pacer->m_use.leave();
	}
	m_group.clear();
}
