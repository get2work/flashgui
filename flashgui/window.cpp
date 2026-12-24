#include "pch.h"
#include "include/flashgui/window.h"
#include "include/flashgui/win32_input.h"
#include "dx12_custody.h"
#include "frame_pacer.h"
#include "mouse_capture.h"
#include "window_details.h"

using namespace fgui;

// a unicode class, so WM_CHAR arrives as utf-16
static constexpr const wchar_t* window_class_name = L"FlashGUIWindowClass";

// a host's pump may be on another thread. count peers only at close, never for dispatch
static SRWLOCK binding_lock = SRWLOCK_INIT;
static c_window* bindings = nullptr;

void c_window::activate(bool legacy) noexcept {
	m_legacy = legacy;
	m_pump_thread = GetWindowThreadProcessId(handle, nullptr);
	if (!m_pump_thread)
		return;

	AcquireSRWLockExclusive(&binding_lock);
	m_next_binding = bindings;
	bindings = this;
	ReleaseSRWLockExclusive(&binding_lock);
}

void c_window::detach() noexcept {
	if (m_pacer)
		m_pacer->close();
	if (!m_pump_thread)
		return;

	bool quit = m_legacy && m_owns_window && m_closing;
	AcquireSRWLockExclusive(&binding_lock);
	auto link = &bindings;
	while (*link) {
		if (*link == this) {
			*link = m_next_binding;
			continue;
		}
		if ((*link)->m_pump_thread == m_pump_thread)
			quit = false;
		link = &(*link)->m_next_binding;
	}
	m_pump_thread = 0;
	m_next_binding = nullptr;
	ReleaseSRWLockExclusive(&binding_lock);

	if (quit)
		PostQuitMessage(0);
}

bool s_window_watch::alive() const noexcept {
	if (m_custody)
		return m_custody->m_record.m_window == m_window && m_custody->m_record.m_hwnd == m_hwnd;
	return GetWindowLongPtrW(m_hwnd, GWLP_USERDATA) == reinterpret_cast<LONG_PTR>(m_window);
}

static bool show_cursor(uint16_t id) {
	const HCURSOR cursor = id ? LoadCursorW(nullptr, MAKEINTRESOURCEW(id)) : nullptr;
	if (cursor)
		SetCursor(cursor);
	return cursor != nullptr;
}

// one procedure per entry, foreign code can replace a window's user data but not which record its class belongs to
template <size_t index>
static LRESULT CALLBACK enrolled_procedure(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
	return custody_entry(index + 1)->m_record.dispatch(hwnd, msg, wparam, lparam);
}

template <size_t... index>
static constexpr std::array<WNDPROC, sizeof...(index)> make_enrolled_procedures(std::index_sequence<index...>) {
	return { enrolled_procedure<index>... };
}

static constexpr auto enrolled_procedures = make_enrolled_procedures(std::make_index_sequence<custody_capacity>{});

LRESULT CALLBACK hk::window_procedure(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
	const auto procedure = reinterpret_cast<WNDPROC>(GetClassLongPtrW(hwnd, GCLP_WNDPROC));
	if (procedure != hk::window_procedure) {
		// a host's subclass forwards here whatever the backend. an enrolled procedure never calls back
		const bool enrolled = std::find(enrolled_procedures.begin(), enrolled_procedures.end(), procedure) != enrolled_procedures.end();
		return (enrolled ? procedure : DefWindowProcW)(hwnd, msg, wparam, lparam);
	}

	if (msg == WM_NCCREATE) {
		if (!lparam || GetWindowLongPtrW(hwnd, GWLP_USERDATA))
			return FALSE;
		auto* creation = reinterpret_cast<const CREATESTRUCTW*>(lparam);
		auto* target = static_cast<c_window*>(creation->lpCreateParams);
		if (!target || !target->m_owns_window || target->handle)
			return FALSE;

		SetLastError(ERROR_SUCCESS);
		if (!SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(target)) && GetLastError() != ERROR_SUCCESS)
			return FALSE;
		target->handle = hwnd;
	}
	else if (auto* target = reinterpret_cast<c_window*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA))) {
		if (msg == WM_NCDESTROY) {
			SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
			target->handle = nullptr;
			target->detach();
		}
		else {
			LRESULT result = 0;
			if (target->handle_message(hwnd, msg, wparam, lparam, result))
				return result;
			if (target->window_proc(hwnd, msg, wparam, lparam))
				return msg == WM_SETCURSOR; // everything else answers 0
		}
	}
	return DefWindowProcW(hwnd, msg, wparam, lparam);
}

LRESULT s_window_record::dispatch(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
	auto* target = m_window.load();
	if (msg == WM_NCCREATE) {
		auto* creation = reinterpret_cast<const CREATESTRUCTW*>(lparam);
		if (!creation || creation->lpCreateParams != this || !target || target->handle || m_hwnd || GetWindowLongPtrW(hwnd, GWLP_USERDATA))
			return FALSE;

		// only compared before a window call, never followed
		SetLastError(ERROR_SUCCESS);
		if (!SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this)) && GetLastError() != ERROR_SUCCESS)
			return FALSE;
		m_hwnd = hwnd;
		target->handle = hwnd;
	}
	else if (m_hwnd == hwnd) {
		if (msg == WM_NCDESTROY) {
			m_hwnd = nullptr;
			if (target) {
				m_closed = m_destroyed = true; // by its owner or the hook, nothing may be presented to it any more
				target->handle = nullptr;
				target->detach();
			}
		}
		else if (!target) {
			// its context is gone and only retained gpu work still needs it, collecting that destroys it
			if (msg == WM_CLOSE) {
				ShowWindow(hwnd, SW_HIDE);
				return 0;
			}
		}
		else {
			LRESULT result = 0;
			if (target->handle_message(hwnd, msg, wparam, lparam, result))
				return result;
			if (target->window_proc(hwnd, msg, wparam, lparam))
				return msg == WM_SETCURSOR;
		}
	}
	return DefWindowProcW(hwnd, msg, wparam, lparam);
}

struct s_enum_params {
	DWORD target_pid;
	HWND found_hwnd;
	wchar_t target_class[256];  // Optional class filter
};

static BOOL CALLBACK enum_callback(HWND hwnd, LPARAM lparam) {
	s_enum_params* params = reinterpret_cast<s_enum_params*>(lparam);
	DWORD pid;
	GetWindowThreadProcessId(hwnd, &pid);

	if (pid == params->target_pid) {
		
		wchar_t cls[256];
		GetClassNameW(hwnd, cls, 256);
		OutputDebugStringW((L"DLL Enum: PID=" + std::to_wstring(pid) + L" Class=" + cls + L"\n").c_str());

		// skip console
		if (wcscmp(cls, L"ConsoleWindowClass") == 0) return TRUE;

		// match class OR title
		if (params->target_class[0] && wcscmp(cls, params->target_class) == 0) {
			params->found_hwnd = hwnd;
			return FALSE;  // Stop
		}

		wchar_t title[256];
		GetWindowTextW(hwnd, title, 256);
		if (wcslen(title) > 3) {  // Has title = main window
			params->found_hwnd = hwnd;
			return FALSE;
		}
	}
	return TRUE;
}

static HWND find_process_window(DWORD pid, const wchar_t* class_name = nullptr) {
	s_enum_params params = { pid, nullptr };
	if (class_name) wcscpy_s(params.target_class, class_name);

	EnumWindows(enum_callback, reinterpret_cast<LPARAM>(&params));
	return params.found_hwnd;
}

c_window::c_window(bool create_window, DWORD pid, HINSTANCE module_handle, HWND in_hwnd)
	: c_window(create_window, pid, module_handle, in_hwnd, input) {}

c_window::c_window(bool create_window, DWORD pid, HINSTANCE module_handle, HWND in_hwnd, c_input& target)
	: c_window(create_window, pid, module_handle, in_hwnd, target, nullptr) {}

c_window::c_window(bool create_window, DWORD pid, HINSTANCE module_handle, HWND in_hwnd, c_input& target, s_custody_entry* custody, const s_window_desc* desc)
	: m_input(target), m_custody_slot(custody ? custody->slot() : 0), m_pid(pid), m_hinstance(module_handle), m_owns_window(create_window) {

	if (create_window) {
		// complete before CreateWindowExW, which already asks for the frame and the limits
		m_details = std::make_unique<s_window_details>();
		if (desc) {
			// one of another thread would join both input queues, and what waits here would hold up its input
			for (const HWND other : { desc->m_parent, desc->m_owner })
				if (other && GetWindowThreadProcessId(other, nullptr) != GetCurrentThreadId())
					throw std::runtime_error("m_parent or m_owner is no window of this thread");
			m_details->m_desc = *desc;
		}
		else {
			m_details->m_legacy = true;
			m_details->m_desc.m_scale_with_dpi = false;
		}
		m_details->m_title = m_details->m_desc.m_title;
		m_details->m_desc.m_title = m_details->m_title;

		// d3d11 windows share a class, one for each style
		auto& class_name = m_details->m_class;
		class_name = custody ? custody->m_record.m_class : window_class_name;
		const UINT class_style = m_details->m_desc.m_class_style;
		if (!custody && class_style != (CS_HREDRAW | CS_VREDRAW)) {
			wchar_t suffix[16];
			swprintf_s(suffix, L"_%x", class_style);
			class_name += suffix;
		}

		// the destructor does not run for a throwing constructor
		const auto fail = [&](const char* what) {
			if (custody)
				custody->m_record.m_window = nullptr; // its guard cleans up
			else {
				destroy_own();
				UnregisterClassW(class_name.c_str(), m_hinstance ? m_hinstance : GetModuleHandle(nullptr));
			}
			throw std::runtime_error(what);
		};

		WNDCLASSEXW wc = {};
		wc.cbSize = sizeof(WNDCLASSEXW);
		wc.lpfnWndProc = custody ? enrolled_procedures[m_custody_slot - 1] : hk::window_procedure; // Set the window procedure
		wc.hInstance = m_hinstance ? m_hinstance : GetModuleHandle(nullptr); // Use provided instance handle or current module handle
		wc.lpszClassName = class_name.c_str(); // Set a class name for the window
		wc.style = class_style;
		wc.hCursor = LoadCursor(nullptr, IDC_ARROW); // Set the default cursor
		wc.hIcon = LoadIcon(nullptr, IDI_APPLICATION); // Set a default icon
		wc.hIconSm = LoadIcon(nullptr, IDI_APPLICATION); // Set a small icon

		if (!RegisterClassExW(&wc)) {
			const DWORD error = GetLastError();
			WNDCLASSEXW existing{};
			existing.cbSize = sizeof(existing);
			if (error != ERROR_CLASS_ALREADY_EXISTS || !GetClassInfoExW(wc.hInstance, wc.lpszClassName, &existing) ||
				existing.lpfnWndProc != wc.lpfnWndProc || existing.hInstance != wc.hInstance)
				throw std::runtime_error("Failed to register window class");
		}

		// Adjust so the CLIENT area is exactly width x height
		RECT rc = { 0, 0, static_cast<LONG>(width), static_cast<LONG>(height) };
		s_window_styles styles{ WS_OVERLAPPEDWINDOW, 0 };
		std::wstring title = L"FlashGUI";
		int x = CW_USEDEFAULT, y = CW_USEDEFAULT;
		if (desc) {
			// hidden and roughly right, set_up_window knows the dpi of its monitor
			styles = window_styles(*desc, false);
			title = *widen_utf8(desc->m_title);
			const SIZE client = client_pixels(desc->m_size, 1.f);
			rc = { 0, 0, client.cx, client.cy };
			if (desc->m_parent)
				x = y = 0;
			else if (desc->m_position || desc->m_center || desc->m_monitor) {
				const RECT work = monitor_area(first_monitor(*desc)).m_work;
				x = work.left;
				y = work.top;
			}
		}
		AdjustWindowRectEx(&rc, styles.m_style, FALSE, styles.m_ex_style);

		if (custody) {
			custody->m_record.m_class_owned = true;
			custody->m_record.m_window = this;
		}

		const HWND created = CreateWindowExW(
			styles.m_ex_style,
			wc.lpszClassName, // Class name	
			title.c_str(), // Window title
			styles.m_style, // Window style
			x, y, rc.right - rc.left,   // adjusted width (includes borders)
			rc.bottom - rc.top,   // adjusted height (includes title bar + borders)
			desc ? (desc->m_parent ? desc->m_parent : desc->m_owner) : nullptr,
			nullptr, // No menu
			wc.hInstance, // Use provided instance handle or current module handle
			custody ? static_cast<void*>(&custody->m_record) : this // becomes the window's user data
		);
			
		if (!created || handle != created)
			fail("Failed to create window");

		if (desc) {
			const char* const problem = set_up_window(*m_details, { created, this, custody });
			if (!handle)
				fail("Window closed during creation");
			if (problem)
				fail(problem);

			RECT client{};
			GetClientRect(handle, &client);
			width = static_cast<UINT>((std::max)(client.right, 1L));
			height = static_cast<UINT>((std::max)(client.bottom, 1L));
			m_needs_resize = false; // there are no buffers yet
		}
		else {
			ShowWindow(handle, SW_SHOW);
			if (handle)
				UpdateWindow(handle);
			if (!handle)
				fail("Window closed during creation");
		}
		note_state(*m_details, handle, false);
	}
	else {
		// attach to the window we were handed, otherwise go looking for one in the target process
		handle = in_hwnd ? in_hwnd : find_process_window(pid, window_class_name);

		if (!handle) {
			printf("Failed to find window for PID %lu\n", pid);
			throw std::runtime_error("Failed to find window for PID " + std::to_string(pid));
		}

		// a minimised host reports 0x0, keep the defaults rather than hand that downstream
		RECT client_rect;
		if (GetClientRect(handle, &client_rect) && client_rect.right > client_rect.left && client_rect.bottom > client_rect.top) {
			width = static_cast<UINT>(client_rect.right - client_rect.left);
			height = static_cast<UINT>(client_rect.bottom - client_rect.top);
		}
	}
}

c_window::~c_window() {
	s_custody_entry* const custody = custody_entry(m_custody_slot);
	if (handle && m_owns_window && !(custody && custody->exiting()) && GetWindowThreadProcessId(handle, nullptr) == GetCurrentThreadId())
		end_hook();

	if (custody) {
		const HWND hwnd = custody->m_record.m_hwnd;
		custody->m_record.m_window = nullptr;

		// the loader lock is held, no lock, window or class call from here. the entry stays as it is, and so do our icons
		if (custody->exiting()) {
			(void)m_details.release();
			c_frame_pacer::leave_to_os();
			return;
		}

		detach();
		custody->detach_window();

		// the entry can keep the window hidden for longer than its icons live
		if (hwnd && m_details && (m_details->m_icon || m_details->m_desc.m_icon) && GetWindowThreadProcessId(hwnd, nullptr) == GetCurrentThreadId() &&
			GetWindowLongPtrW(hwnd, GWLP_USERDATA) == reinterpret_cast<LONG_PTR>(&custody->m_record)) {
			SendMessageW(hwnd, WM_SETICON, ICON_BIG, 0);
			SendMessageW(hwnd, WM_SETICON, ICON_SMALL, 0);
		}
		return;
	}

	detach();
	if (!m_owns_window)
		return;

	destroy_own();

	// fails while another c_window still has a window of this class, which is what we want
	UnregisterClassW(m_details->m_class.c_str(), m_hinstance ? m_hinstance : GetModuleHandle(nullptr));
}

void c_window::destroy_own() noexcept {
	if (handle && GetWindowLongPtrW(handle, GWLP_USERDATA) == reinterpret_cast<LONG_PTR>(this)) {
		const HWND hwnd = handle;
		SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
		handle = nullptr;
		DestroyWindow(hwnd);
	}
}

// the host's WM_SIZE never reaches us
bool c_window::minimized() const {
	return m_owns_window ? m_minimized.load() : IsIconic(handle) != FALSE;
}

void c_window::set_window_input(bool enabled) {
	if (m_window_input.exchange(enabled) != enabled)
		m_input.cancel(input_cancel::source_change);
}

LRESULT c_window::window_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
	s_custody_entry* custody = custody_entry(m_custody_slot);

	// closed and hidden, its size and input no longer count
	if (custody && handle != hwnd)
		return msg == WM_CLOSE;

	// hiding or destroying a window runs hooks and other windows' handlers, one of them can shut this context down
	const auto alive = [watch = s_window_watch{ hwnd, this, custody }] { return watch.alive(); };

	switch (msg) {
	case WM_CLOSE:
		if (m_owns_window && handle == hwnd && !m_closing) {
			m_closing = true;
			if (custody && custody->m_record.m_issued) {
				// queued work can still present here, ~c_window destroys it once that is settled
				custody->m_record.m_closed = true;
				ShowWindow(hwnd, SW_HIDE);
				if (!alive())
					return 1;
				// destroying it would take its owned windows along, hiding does not
				ShowOwnedPopups(hwnd, FALSE);
				if (!alive())
					return 1;
				end_hook();
				if (!alive())
					return 1;

				handle = nullptr;
				detach();

				// no message is read from here on, the release of a held button neither
				if (m_window_input)
					m_input.cancel(input_cancel::source_change);

				// last, its message can destroy us as well
				if (GetCapture() == hwnd)
					ReleaseCapture();
			}
			else if (!DestroyWindow(hwnd) && alive())
				m_closing = false;
		}
		return 1;
	case WM_SETCURSOR:
		// wparam is the window under the pointer, a child has a cursor of its own
		if (m_owns_window && handle == hwnd && reinterpret_cast<HWND>(wparam) == hwnd && LOWORD(lparam) == HTCLIENT && show_cursor(m_cursor))
			return 1;
		break;
	case WM_MOUSEMOVE:
		// windows sends no WM_SETCURSOR while the mouse is captured
		if (m_owns_window && handle == hwnd && GetCapture() == hwnd)
			show_cursor(m_cursor);
		break;
	case WM_SIZE:
	{
		m_minimized = (wparam == SIZE_MINIMIZED);

		if (m_minimized) return 0;

		UINT new_width = LOWORD(lparam);
		UINT new_height = HIWORD(lparam);

		if (new_width == 0 || new_height == 0) return 0;

		if (new_width != width || new_height != height) {
			width = new_width;
			height = new_height;
			m_needs_resize = true;
		}
		return 0;
	}
	}

	if (m_window_input) {
		win32_input_message(m_input, hwnd, msg, wparam, lparam);

		// another thread switched it off meanwhile, its cancel can have come before this message
		if (!m_window_input)
			m_input.cancel(input_cancel::source_change);
	}

	const auto change = detail::capture_for(msg, wparam);
	if (change == detail::capture_change::take)
		SetCapture(hwnd);
	else if (change == detail::capture_change::release && GetCapture() == hwnd)
		ReleaseCapture();

	return 0;
}
