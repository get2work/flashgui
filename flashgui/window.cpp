#include "pch.h"
#include "include/flashgui.h"

using namespace fgui;

// a unicode class, so WM_CHAR arrives as utf-16
static constexpr const wchar_t* window_class_name = L"FlashGUIWindowClass";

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

c_window::c_window(bool create_window, DWORD pid, HINSTANCE module_handle, HWND in_hwnd) {
	m_pid = pid;
	m_hinstance = module_handle;
	m_owns_window = create_window;

	if (create_window) {
		WNDCLASSEXW wc = {};
		wc.cbSize = sizeof(WNDCLASSEXW);
		wc.lpfnWndProc = hk::window_procedure; // Set the window procedure
		wc.hInstance = m_hinstance ? m_hinstance : GetModuleHandle(nullptr); // Use provided instance handle or current module handle
		wc.lpszClassName = window_class_name; // Set a class name for the window
		wc.style = CS_HREDRAW | CS_VREDRAW; // Redraw on resize
		wc.hCursor = LoadCursor(nullptr, IDC_ARROW); // Set the default cursor
		wc.hIcon = LoadIcon(nullptr, IDI_APPLICATION); // Set a default icon
		wc.hIconSm = LoadIcon(nullptr, IDI_APPLICATION); // Set a small icon

		// already registered by another live c_window, the last one out unregisters it
		if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
			throw std::runtime_error("Failed to register window class");
		}

		// Adjust so the CLIENT area is exactly width x height
		RECT rc = { 0, 0, static_cast<LONG>(width), static_cast<LONG>(height) };
		AdjustWindowRectEx(&rc, WS_OVERLAPPEDWINDOW, FALSE, 0);

		handle = CreateWindowExW(
			0, // No extended styles
			wc.lpszClassName, // Class name	
			L"FlashGUI", // Window title
			WS_OVERLAPPEDWINDOW, // Window style
			CW_USEDEFAULT, CW_USEDEFAULT, rc.right - rc.left,   // adjusted width (includes borders)
			rc.bottom - rc.top,   // adjusted height (includes title bar + borders)
			nullptr, // No parent window
			nullptr, // No menu
			wc.hInstance, // Use provided instance handle or current module handle
			this // Pass this instance as user data
		);
			
		if (!handle) {
			UnregisterClassW(window_class_name, wc.hInstance); // the destructor does not run for a throwing constructor
			throw std::runtime_error("Failed to create window");
		}

		ShowWindow(handle, SW_SHOW); // show the window
		UpdateWindow(handle); // update the window to ensure it is drawn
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
	// the host's window and class are not ours
	if (!handle || !m_owns_window)
		return;

	if (IsWindow(handle))
		DestroyWindow(handle);

	// fails while another c_window still has a window of this class, which is what we want
	UnregisterClassW(window_class_name, m_hinstance ? m_hinstance : GetModuleHandle(nullptr));
}

// the host's WM_SIZE never reaches us
bool c_window::minimized() const {
	return m_owns_window ? m_minimized.load() : IsIconic(handle) != FALSE;
}

LRESULT c_window::window_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
	switch (msg) {
	case WM_DESTROY:
		PostQuitMessage(0);
		return 0;
	case WM_CLOSE:
		DestroyWindow(hwnd);
		return 0;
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

	if (m_window_input)
		win32_input_translate(input, msg, wparam, lparam);

	// an up's wparam has the buttons still held
	if (msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN || msg == WM_MBUTTONDOWN || msg == WM_XBUTTONDOWN)
		SetCapture(hwnd);
	else if ((msg == WM_LBUTTONUP || msg == WM_RBUTTONUP || msg == WM_MBUTTONUP || msg == WM_XBUTTONUP) &&
		!(GET_KEYSTATE_WPARAM(wparam) & (MK_LBUTTON | MK_RBUTTON | MK_MBUTTON | MK_XBUTTON1 | MK_XBUTTON2)))
		ReleaseCapture();
	else if (msg == WM_KILLFOCUS && GetCapture() == hwnd)
		ReleaseCapture();

	return 0;
}
