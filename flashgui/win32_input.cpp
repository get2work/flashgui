#include "pch.h"
#include "include/flashgui/win32_input.h"
#include "ansi_input.h"
#include "mouse_capture.h"

using namespace fgui;

// window properties on a subclassed host window
static constexpr const char* input_prop = "fgui_win32_input";
static constexpr const char* original_proc_prop = "fgui_original_proc";

// held while the host's thread uses the c_win32_input behind input_prop, so it cannot be destroyed under it.
// a plain srwlock has no destructor to race static destruction
static SRWLOCK subclass_lock = SRWLOCK_INIT;

struct s_subclass_guard {
	s_subclass_guard() { AcquireSRWLockExclusive(&subclass_lock); }
	~s_subclass_guard() { ReleaseSRWLockExclusive(&subclass_lock); }
};

// calls inside subclass_procedure on any thread, and this thread's share of them (it cannot wait for its own)
static std::atomic<int> subclass_calls = 0;
static thread_local int subclass_depth = 0;

// a host's modal size/move loop runs inside our forwarding call, so the drain is bounded
static constexpr std::chrono::milliseconds subclass_drain_timeout(2000);

struct s_subclass_call {
	s_subclass_call() { ++subclass_calls; ++subclass_depth; }
	~s_subclass_call() { --subclass_depth; --subclass_calls; }
};

// true once no other thread runs subclass_procedure. a thread that fetched the procedure but has not entered it yet
// is not counted, the first sleep covers it
static bool wait_for_subclass_calls() {
	const auto deadline = std::chrono::steady_clock::now() + subclass_drain_timeout;

	do {
		Sleep(1);

		if (subclass_calls <= subclass_depth)
			return true;
	} while (std::chrono::steady_clock::now() < deadline);

	return false;
}

// the A/W variant has to match the window, otherwise windows hands back thunks and converts WM_CHAR
static LONG_PTR get_window_proc(HWND hwnd) {
	return IsWindowUnicode(hwnd) ? GetWindowLongPtrW(hwnd, GWLP_WNDPROC) : GetWindowLongPtrA(hwnd, GWLP_WNDPROC);
}

static LONG_PTR set_window_proc(HWND hwnd, LONG_PTR proc) {
	return IsWindowUnicode(hwnd) ? SetWindowLongPtrW(hwnd, GWLP_WNDPROC, proc) : SetWindowLongPtrA(hwnd, GWLP_WNDPROC, proc);
}

static LRESULT CALLBACK subclass_procedure(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);

// caller holds subclass_lock. if something subclassed on top of us since, we stay in the chain and keep forwarding
static void remove_subclass(HWND hwnd, bool destroying) {
	RemovePropA(hwnd, input_prop);

	if (get_window_proc(hwnd) == reinterpret_cast<LONG_PTR>(subclass_procedure)) {
		set_window_proc(hwnd, reinterpret_cast<LONG_PTR>(GetPropA(hwnd, original_proc_prop)));
		RemovePropA(hwnd, original_proc_prop);
	}
	else if (destroying) {
		RemovePropA(hwnd, original_proc_prop);
	}
}

namespace fgui {
	// all under subclass_lock
	struct s_win32_input_access {
		static detail::capture_change next_capture(c_win32_input& owner, HWND hwnd, UINT msg, WPARAM wparam) {
			const bool enabled = owner.m_capture_mouse;
			if (!enabled && !owner.m_has_mouse)
				return detail::capture_change::none;
			return detail::capture_for_host(owner.m_has_mouse, enabled, hwnd, GetCapture(), msg, wparam);
		}

		static bool let_go(c_win32_input& owner) { return std::exchange(owner.m_has_mouse, false); }
	};
}

// without the lock, the window gets a message from it. the capture belongs to the window's thread, another one can only ask for it:
// DefWindowProc lets go of the mouse then. posted, so nobody waits for a thread that may be waiting for this one
static void release_mouse(HWND hwnd) {
	if (GetCapture() == hwnd)
		ReleaseCapture();
	else if (GetWindowThreadProcessId(hwnd, nullptr) != GetCurrentThreadId())
		PostMessageW(hwnd, WM_CANCELMODE, 0, 0);
}

static LRESULT CALLBACK subclass_procedure(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
	s_subclass_call call;

	WNDPROC original = nullptr;
	LRESULT swallow = 0;
	auto capture = detail::capture_change::none;

	{
		s_subclass_guard guard;
		original = reinterpret_cast<WNDPROC>(GetPropA(hwnd, original_proc_prop));

		if (c_win32_input* owner = static_cast<c_win32_input*>(GetPropA(hwnd, input_prop))) {
			swallow = owner->window_proc(hwnd, msg, wparam, lparam);
			capture = s_win32_input_access::next_capture(*owner, hwnd, msg, wparam);
		}

		if (msg == WM_NCDESTROY)
			remove_subclass(hwnd, true);
	}

	// before the host: it can open a dialog from its up, or take the mouse itself from its down
	if (capture == detail::capture_change::take)
		SetCapture(hwnd);
	else if (capture == detail::capture_change::release)
		release_mouse(hwnd);

	// forwarded outside the lock, the host may send messages to itself from in there
	if (swallow)
		return 0;

	if (!original)
		return IsWindowUnicode(hwnd) ? DefWindowProcW(hwnd, msg, wparam, lparam) : DefWindowProcA(hwnd, msg, wparam, lparam);

	return IsWindowUnicode(hwnd) ? CallWindowProcW(original, hwnd, msg, wparam, lparam) : CallWindowProcA(original, hwnd, msg, wparam, lparam);
}

// as of the message being handled, not of now. keys pressed before the window had the focus were never sent to it
static uint8_t message_modifiers() {
	const auto down = [](int vk) { return GetKeyState(vk) < 0; };
	uint8_t modifiers = 0;

	if (down(VK_SHIFT))
		modifiers |= modifier_shift;
	if (down(VK_CONTROL))
		modifiers |= modifier_ctrl;
	if (down(VK_MENU))
		modifiers |= modifier_alt;
	if (down(VK_LWIN) || down(VK_RWIN))
		modifiers |= modifier_super;
	return modifiers;
}

static void push_mouse(c_input& target, input_event_type type, int button, WPARAM wparam, POINT pos) {
	s_input_event event;
	event.m_type = type;
	event.m_button = static_cast<uint8_t>(button);
	event.m_position = vec2i(static_cast<int>(pos.x), static_cast<int>(pos.y));
	event.m_has_position = true;
	event.m_modifiers = message_modifiers();

	if (wparam & MK_SHIFT)
		event.m_modifiers |= modifier_shift;
	if (wparam & MK_CONTROL)
		event.m_modifiers |= modifier_ctrl;
	target.push(event);
}

static void push_wheel(c_input& target, HWND hwnd, WPARAM wparam, LPARAM lparam, bool horizontal) {
	const float notches = GET_WHEEL_DELTA_WPARAM(wparam) / static_cast<float>(WHEEL_DELTA);

	s_input_event event;
	event.m_type = input_event_type::wheel;
	event.m_wheel = horizontal ? vec2f(notches, 0.f) : vec2f(0.f, notches);
	event.m_modifiers = message_modifiers();

	// the only mouse message in screen coordinates
	POINT pos = { GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) };
	if (hwnd && ScreenToClient(hwnd, &pos)) {
		event.m_position = vec2i(static_cast<int>(pos.x), static_cast<int>(pos.y));
		event.m_has_position = true;
	}
	target.push(event);
}

static void push_key(c_input& target, WPARAM wparam, LPARAM lparam, bool down) {
	s_input_event event;
	event.m_type = down ? input_event_type::key_down : input_event_type::key_up;
	event.m_key = static_cast<uint8_t>(wparam);
	event.m_repeat = down && (HIWORD(lparam) & KF_REPEAT);
	event.m_modifiers = message_modifiers();
	target.push(event);
}

static uint8_t held_buttons(WPARAM wparam) {
	const WORD keys = GET_KEYSTATE_WPARAM(wparam);
	return static_cast<uint8_t>((keys & MK_LBUTTON ? 1 : 0) | (keys & MK_RBUTTON ? 2 : 0) | (keys & MK_MBUTTON ? 4 : 0) |
		(keys & MK_XBUTTON1 ? 8 : 0) | (keys & MK_XBUTTON2 ? 16 : 0));
}

bool fgui::win32_input_translate(c_input& target, UINT msg, WPARAM wparam, LPARAM lparam) {
	return win32_input_message(target, nullptr, msg, wparam, lparam);
}

bool fgui::win32_input_message(c_input& target, HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
	const POINT pos = { GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) };

	switch (msg) {
	case WM_MOUSEMOVE:
		// without the capture a release outside the window never gets here
		target.check_buttons(held_buttons(wparam));
		push_mouse(target, input_event_type::mouse_move, 0, wparam, pos);
		return true;
	case WM_LBUTTONDOWN:
	case WM_LBUTTONDBLCLK: // replaces the second down on CS_DBLCLKS classes
	case WM_LBUTTONUP:
		push_mouse(target, msg != WM_LBUTTONUP ? input_event_type::mouse_down : input_event_type::mouse_up, 0, wparam, pos);
		return true;
	case WM_RBUTTONDOWN:
	case WM_RBUTTONDBLCLK:
	case WM_RBUTTONUP:
		push_mouse(target, msg != WM_RBUTTONUP ? input_event_type::mouse_down : input_event_type::mouse_up, 1, wparam, pos);
		return true;
	case WM_MBUTTONDOWN:
	case WM_MBUTTONDBLCLK:
	case WM_MBUTTONUP:
		push_mouse(target, msg != WM_MBUTTONUP ? input_event_type::mouse_down : input_event_type::mouse_up, 2, wparam, pos);
		return true;
	case WM_XBUTTONDOWN:
	case WM_XBUTTONDBLCLK:
	case WM_XBUTTONUP:
		if (GET_XBUTTON_WPARAM(wparam) == XBUTTON1 || GET_XBUTTON_WPARAM(wparam) == XBUTTON2)
			push_mouse(target, msg != WM_XBUTTONUP ? input_event_type::mouse_down : input_event_type::mouse_up,
				GET_XBUTTON_WPARAM(wparam) == XBUTTON1 ? 3 : 4, wparam, pos);
		return true;
	case WM_MOUSEWHEEL:
		push_wheel(target, hwnd, wparam, lparam, false);
		return true;
	case WM_MOUSEHWHEEL:
		if (GET_WHEEL_DELTA_WPARAM(wparam))
			push_wheel(target, hwnd, wparam, lparam, true);
		return false;
	case WM_KEYDOWN:
	case WM_SYSKEYDOWN:
		push_key(target, wparam, lparam, true); // autorepeat downs are no new press
		return true;
	case WM_KEYUP:
	case WM_SYSKEYUP:
		push_key(target, wparam, lparam, false);
		return true;
	case WM_CHAR:
		if (wparam >= 32) // printable
			target.add_text(static_cast<wchar_t>(wparam));
		return true;
	case WM_SETFOCUS:
		target.check_buttons(0xff); // knows nothing, but the next loss is a new one
		return false;
	case WM_KILLFOCUS:
		target.clear_for(input_cancel::focus_loss);
		return true;
	case WM_ACTIVATE:
		if (LOWORD(wparam) != WA_INACTIVE) {
			target.check_buttons(0xff);
			return false;
		}
		target.clear_for(input_cancel::focus_loss);
		return true;
	case WM_CAPTURECHANGED:
		// SetCapture on the window that has it already sends this too
		if (hwnd && reinterpret_cast<HWND>(lparam) != hwnd)
			target.cancel(input_cancel::capture_loss);
		return false;
	case WM_DESTROY: // a window that is destroyed with the capture gets no WM_CAPTURECHANGED
		target.cancel(input_cancel::source_change);
		return false;
	default:
		return false;
	}
}

c_win32_input::c_win32_input(HWND hwnd, c_input& target) : m_hwnd(hwnd), m_input(target) {}

c_win32_input::~c_win32_input() {
	bool has_mouse = false;
	{
		s_subclass_guard guard;
		if (m_hwnd && IsWindow(m_hwnd) && GetPropA(m_hwnd, input_prop) == this) {
			remove_subclass(m_hwnd, false);
			has_mouse = s_win32_input_access::let_go(*this);
		}
	}
	if (has_mouse)
		release_mouse(m_hwnd);
}

bool c_win32_input::capture_input(bool enable) {
	if (!enable) {
		bool chained = false;
		bool removed = false;
		bool has_mouse = false;

		if (m_hwnd && IsWindow(m_hwnd)) {
			s_subclass_guard guard;

			removed = GetPropA(m_hwnd, input_prop) == this;
			if (removed) {
				remove_subclass(m_hwnd, false);
				has_mouse = s_win32_input_access::let_go(*this);
			}

			// something subclassed the window after us, its procedure still forwards through ours
			chained = GetPropA(m_hwnd, original_proc_prop) != nullptr;
		}

		if (has_mouse)
			release_mouse(m_hwnd);

		// the releases go past us from here
		const bool drained = wait_for_subclass_calls();
		if (removed)
			m_input.cancel(input_cancel::source_change);

		return drained && !chained;
	}

	if (!m_hwnd || !IsWindow(m_hwnd))
		return false;

	s_subclass_guard guard;

	void* owner = GetPropA(m_hwnd, input_prop);

	if (owner)
		return owner == this;

	// still chained from an earlier capture that could not be undone, reuse it
	if (!GetPropA(m_hwnd, original_proc_prop)) {
		// the prop has to exist before the swap, the host's thread may call us straight away
		LONG_PTR original = get_window_proc(m_hwnd);
		if (!original || !SetPropA(m_hwnd, original_proc_prop, reinterpret_cast<HANDLE>(original)))
			return false;

		// fails for a window of another process
		if (!set_window_proc(m_hwnd, reinterpret_cast<LONG_PTR>(subclass_procedure))) {
			RemovePropA(m_hwnd, original_proc_prop);
			return false;
		}
	}

	return SetPropA(m_hwnd, input_prop, this) != FALSE;
}

void c_win32_input::block_input(bool mouse, bool keyboard) {
	const int64_t frame = static_cast<int64_t>(m_input.get_frame());

	if (mouse)
		m_block_mouse_frame = frame;
	if (keyboard)
		m_block_keyboard_frame = frame;
}

// windows converts an ansi window's WM_CHAR with the code page of its thread's keyboard layout, not CP_ACP. a layout
// without one (hindi, ...) leaves it at CP_ACP
static std::optional<UINT> ansi_code_page(HWND hwnd) {
	const HKL layout = GetKeyboardLayout(GetWindowThreadProcessId(hwnd, nullptr));
	UINT code_page = CP_ACP;

	if (!GetLocaleInfoW(MAKELCID(LOWORD(reinterpret_cast<UINT_PTR>(layout)), SORT_DEFAULT), LOCALE_IDEFAULTANSICODEPAGE | LOCALE_RETURN_NUMBER,
		reinterpret_cast<LPWSTR>(&code_page), sizeof(code_page) / sizeof(wchar_t)))
		return std::nullopt;

	return code_page;
}

// a multibyte character comes packed in one wparam, low byte first (Send/PostMessageW), or a dbcs one as lead then trail
// byte (WM_IME_CHAR through DefWindowProcA). a utf-8 one split over several WM_CHARs is not reassembled
fgui::detail::s_ansi_char fgui::detail::decode_ansi_char(WPARAM wparam, char lead_byte, std::optional<UINT> layout_cp, UINT acp) {
	s_ansi_char result;
	const UINT code_page = layout_cp && *layout_cp ? *layout_cp : acp;
	const char byte = static_cast<char>(wparam & 0xFF);
	char bytes[4] = { byte };
	int count = 1;

	if (wparam > 0xFF) {
		for (count = 0; wparam && count < 4; wparam >>= 8)
			bytes[count++] = static_cast<char>(wparam & 0xFF);
	}
	else if (lead_byte) {
		bytes[0] = lead_byte;
		bytes[1] = byte;
		count = 2;
	}
	else if (IsDBCSLeadByteEx(code_page, static_cast<BYTE>(byte))) {
		result.m_lead_byte = byte;
		return result;
	}

	result.m_length = MultiByteToWideChar(code_page, 0, bytes, count, result.m_text, 2);
	return result;
}

void c_win32_input::add_ansi_char(WPARAM wparam) {
	const auto decoded = detail::decode_ansi_char(wparam, m_lead_byte, ansi_code_page(m_hwnd), CP_ACP);
	m_lead_byte = decoded.m_lead_byte;
	for (int i = 0; i < decoded.m_length; ++i) {
		if (decoded.m_text[i] >= 32) // printable
			m_input.add_text(decoded.m_text[i]);
	}
}

LRESULT c_win32_input::window_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
	if (msg == WM_CHAR && !IsWindowUnicode(hwnd))
		add_ansi_char(wparam);
	else if (win32_input_message(m_input, hwnd, msg, wparam, lparam) && (msg == WM_KILLFOCUS || msg == WM_ACTIVATE))
		m_lead_byte = 0; // its trail never comes, it would eat the next character

	// ups always reach the host so nothing stays held there
	if (msg == WM_LBUTTONUP || msg == WM_RBUTTONUP || msg == WM_MBUTTONUP || msg == WM_XBUTTONUP || msg == WM_KEYUP || msg == WM_SYSKEYUP)
		return 0;

	const bool mouse_msg = msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST;
	const bool key_msg = msg >= WM_KEYFIRST && msg <= WM_KEYLAST;
	const int64_t frame = static_cast<int64_t>(m_input.get_frame());

	// the frame of the call too, a message between block_input and end_frame must not slip through
	return (mouse_msg && frame <= m_block_mouse_frame + 1) || (key_msg && frame <= m_block_keyboard_frame + 1);
}
