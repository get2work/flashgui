#include "pch.h"
#include "window_details.h"
#include "dx12_custody.h"
#include "frame_pacer.h"
#include "include/flashgui/win32_input.h"
#include "include/flashgui/window.h"

#include <tuple>

using namespace fgui;

// every native call below can run a hook or another window's handler that ends the c_window. so the steps take the details and the
// watch, and touch the details again only after asking it

struct s_details_guard {
	explicit s_details_guard(s_window_details& details) : m_lock(details.m_lock) { AcquireSRWLockExclusive(&m_lock); }
	~s_details_guard() { ReleaseSRWLockExclusive(&m_lock); }
	SRWLOCK& m_lock;
};

struct s_placing {
	s_placing(s_window_details& details, const s_window_watch& watch) : m_details(details), m_watch(watch) { ++m_details.m_placing; }
	~s_placing() {
		if (m_watch.alive())
			--m_details.m_placing;
	}
	s_window_details& m_details;
	const s_window_watch& m_watch;
};

static bool on_window_thread(const s_window_details* details, HWND hwnd) noexcept {
	return details && hwnd && GetWindowThreadProcessId(hwnd, nullptr) == GetCurrentThreadId();
}

s_monitor_area fgui::monitor_area(HMONITOR monitor) noexcept {
	MONITORINFO info{};
	info.cbSize = sizeof(info);
	if (!GetMonitorInfoW(monitor, &info))
		GetMonitorInfoW(MonitorFromPoint({}, MONITOR_DEFAULTTOPRIMARY), &info);
	return { info.rcMonitor, info.rcWork };
}

static s_monitor_area monitor_area(HWND hwnd) noexcept {
	return monitor_area(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST));
}

HMONITOR fgui::first_monitor(const s_window_desc& desc) noexcept {
	if (desc.m_position)
		return MonitorFromPoint({ desc.m_position->x, desc.m_position->y }, MONITOR_DEFAULTTONEAREST);
	if (desc.m_monitor)
		return desc.m_monitor;
	return desc.m_owner ? MonitorFromWindow(desc.m_owner, MONITOR_DEFAULTTONEAREST) : MonitorFromPoint({}, MONITOR_DEFAULTTOPRIMARY);
}

// pixels per unit of the sizes in the descriptor
static float unit_scale(const s_window_details& details, HWND hwnd) noexcept {
	return details.m_desc.m_scale_with_dpi ? static_cast<float>(window_dpi_of(hwnd)) / USER_DEFAULT_SCREEN_DPI : 1.f;
}

static RECT insets_at(const s_window_details& details, UINT dpi) noexcept {
	return frame_insets(details.m_desc, false, native_insets(window_styles(details.m_desc, false), dpi));
}

static RECT client_on_screen(HWND hwnd) noexcept {
	RECT client{};
	GetClientRect(hwnd, &client);
	MapWindowPoints(hwnd, nullptr, reinterpret_cast<POINT*>(&client), 2);
	return client;
}

// the client area when the window is neither minimized, maximized nor fullscreen. a child counts from its parent
static RECT normal_client(const s_window_details& details, HWND hwnd) noexcept {
	if (!details.m_fullscreen && !IsIconic(hwnd) && !IsZoomed(hwnd)) {
		RECT client = client_on_screen(hwnd);
		if (details.m_desc.m_parent)
			MapWindowPoints(nullptr, details.m_desc.m_parent, reinterpret_cast<POINT*>(&client), 2);
		return client;
	}

	WINDOWPLACEMENT placement = details.m_before;
	if (!details.m_fullscreen) {
		placement.length = sizeof(placement);
		GetWindowPlacement(hwnd, &placement);
	}
	RECT outer = placement.rcNormalPosition;
	if (!(window_styles(details.m_desc, false).m_ex_style & WS_EX_TOOLWINDOW))
		outer = from_workspace(outer, monitor_area(hwnd));
	return shrink(outer, insets_at(details, window_dpi_of(hwnd)));
}

static bool place(HWND hwnd, const RECT& outer, UINT flags = 0) noexcept {
	return SetWindowPos(hwnd, nullptr, outer.left, outer.top, outer.right - outer.left, outer.bottom - outer.top, SWP_NOZORDER | SWP_NOACTIVATE | flags) != FALSE;
}

static bool set_normal_client(s_window_details& details, const s_window_watch& watch, const RECT& client) noexcept {
	const HWND hwnd = watch.m_hwnd;
	const RECT outer = grow(client, insets_at(details, window_dpi_of(hwnd)));
	const s_placing placing(details, watch);
	if (!details.m_fullscreen && !IsIconic(hwnd) && !IsZoomed(hwnd))
		return place(hwnd, outer) && watch.alive();

	WINDOWPLACEMENT placement = details.m_before;
	if (!details.m_fullscreen) {
		placement.length = sizeof(placement);
		if (!GetWindowPlacement(hwnd, &placement))
			return false;
	}
	const bool tool = window_styles(details.m_desc, false).m_ex_style & WS_EX_TOOLWINDOW;
	placement.rcNormalPosition = tool ? outer : to_workspace(outer, monitor_area(hwnd));
	if (details.m_fullscreen) {
		details.m_before = placement;
		return true;
	}

	// a placement also shows, and what it shows should not come to the front for this
	placement.showCmd = !IsWindowVisible(hwnd) ? SW_HIDE : IsIconic(hwnd) ? SW_SHOWMINNOACTIVE : SW_SHOWMAXIMIZED;
	return SetWindowPlacement(hwnd, &placement) && watch.alive();
}

static bool write_long(HWND hwnd, int index, DWORD value) noexcept {
	if (static_cast<DWORD>(GetWindowLongPtrW(hwnd, index)) == value)
		return true;
	SetLastError(ERROR_SUCCESS);
	return SetWindowLongPtrW(hwnd, index, static_cast<LONG_PTR>(value)) || GetLastError() == ERROR_SUCCESS;
}

static bool write_opacity(HWND hwnd, const s_window_desc& desc) noexcept {
	return !needs_layer(desc) || SetLayeredWindowAttributes(hwnd, 0, static_cast<BYTE>(desc.m_opacity * 255.f + 0.5f), LWA_ALPHA);
}

static bool write_styles(const s_window_details& details, const s_window_watch& watch) noexcept {
	const HWND hwnd = watch.m_hwnd;
	const auto styles = window_styles(details.m_desc, details.m_fullscreen);

	// what windows keeps in there itself stays. topmost is a place in the z order, not a bit to write
	DWORD own = WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_POPUP;
	if (details.m_fullscreen)
		own |= WS_MAXIMIZE;
	constexpr DWORD own_ex = WS_EX_LAYERED | WS_EX_TRANSPARENT;
	const DWORD style = (static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_STYLE)) & ~own) | styles.m_style;
	const DWORD ex = (static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_EXSTYLE)) & ~own_ex) | (styles.m_ex_style & ~DWORD(WS_EX_TOPMOST));
	if (!write_long(hwnd, GWL_STYLE, style) || !watch.alive())
		return false;
	if (!write_long(hwnd, GWL_EXSTYLE, ex) || !watch.alive())
		return false;

	// a layered window shows nothing before this
	return write_opacity(hwnd, details.m_desc) && watch.alive();
}

static void write_close_button(HWND hwnd, const s_window_desc& desc) noexcept {
	if (const HMENU menu = GetSystemMenu(hwnd, FALSE))
		EnableMenuItem(menu, SC_CLOSE, MF_BYCOMMAND | (desc.m_buttons & window_button_close ? MF_ENABLED : MF_GRAYED));
}

static constexpr UINT only_frame = SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE;

// takes over what differs in frame, buttons, opacity or click-through. the client area stays where it is
static bool restyle(s_window_details& details, const s_window_watch& watch, const s_window_desc& next) noexcept {
	const HWND hwnd = watch.m_hwnd;
	const RECT client = normal_client(details, hwnd);
	const bool framed = next.m_frame != details.m_desc.m_frame || next.m_resizable != details.m_desc.m_resizable || next.m_buttons != details.m_desc.m_buttons;
	const s_window_desc before = std::exchange(details.m_desc, next);
	if (!write_styles(details, watch)) {
		if (watch.alive()) {
			details.m_desc = before;
			write_styles(details, watch);
		}
		return false;
	}
	if (!framed)
		return true;

	{
		const s_placing placing(details, watch);
		SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, only_frame);
	}
	return watch.alive() && set_normal_client(details, watch, client);
}

static window_mode current_mode(const s_window_details& details, HWND hwnd) noexcept {
	if (details.m_show_as)
		return *details.m_show_as;
	if (IsIconic(hwnd))
		return window_mode::minimized;
	return details.m_fullscreen ? (details.m_before.showCmd == SW_SHOWMAXIMIZED ? window_mode::maximized : window_mode::normal) :
		IsZoomed(hwnd) ? window_mode::maximized : window_mode::normal;
}

static int show_command(window_mode mode, bool activate) noexcept {
	switch (mode) {
	case window_mode::minimized: return activate ? SW_SHOWMINIMIZED : SW_SHOWMINNOACTIVE;
	case window_mode::maximized: return SW_SHOWMAXIMIZED; // windows has none without the focus
	default: return activate ? SW_SHOWNORMAL : SW_SHOWNOACTIVATE;
	}
}

static void show(s_window_details& details, HWND hwnd, bool activate) noexcept {
	const auto mode = std::exchange(details.m_show_as, std::nullopt);
	ShowWindow(hwnd, mode && *mode != current_mode(details, hwnd) ? show_command(*mode, activate) : activate ? SW_SHOW : SW_SHOWNA);
}

static bool leave_fullscreen(s_window_details& details, const s_window_watch& watch) noexcept;

static bool enter_fullscreen(s_window_details& details, const s_window_watch& watch) noexcept {
	const HWND hwnd = watch.m_hwnd;
	const bool visible = IsWindowVisible(hwnd) != FALSE;
	if (visible && IsIconic(hwnd)) {
		ShowWindow(hwnd, SW_SHOWNOACTIVATE);
		if (!watch.alive())
			return false;
	}

	WINDOWPLACEMENT before{};
	before.length = sizeof(before);
	if (!GetWindowPlacement(hwnd, &before))
		return false;
	if (!visible) {
		before.showCmd = current_mode(details, hwnd) == window_mode::maximized ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL;
		if (details.m_show_as == window_mode::maximized)
			details.m_show_as.reset();
	}

	const RECT area = monitor_area(hwnd).m_monitor;
	details.m_before = before;
	details.m_before_dpi = window_dpi_of(hwnd);
	details.m_fullscreen = true;
	if (!write_styles(details, watch)) {
		if (watch.alive()) {
			details.m_fullscreen = false;
			write_styles(details, watch);
		}
		return false;
	}

	const UINT flags = SWP_FRAMECHANGED | SWP_NOOWNERZORDER | (GetForegroundWindow() == hwnd ? 0 : SWP_NOACTIVATE);
	const bool filled = SetWindowPos(hwnd, details.m_desc.m_topmost ? HWND_TOPMOST : HWND_TOP, area.left, area.top,
		area.right - area.left, area.bottom - area.top, flags) != FALSE;
	if (!filled && watch.alive())
		leave_fullscreen(details, watch);
	return filled && watch.alive();
}

static bool leave_fullscreen(s_window_details& details, const s_window_watch& watch) noexcept {
	const HWND hwnd = watch.m_hwnd;
	WINDOWPLACEMENT placement = details.m_before;
	const bool maximized = placement.showCmd == SW_SHOWMAXIMIZED;
	details.m_fullscreen = false;
	if (!write_styles(details, watch)) {
		if (watch.alive()) {
			details.m_fullscreen = true;
			write_styles(details, watch);
		}
		return false;
	}

	if (!IsWindowVisible(hwnd)) {
		if (!details.m_show_as)
			details.m_show_as = maximized ? window_mode::maximized : window_mode::normal;
		placement.showCmd = SW_HIDE;
	}
	else if (IsIconic(hwnd)) {
		placement.showCmd = SW_SHOWMINNOACTIVE;
		placement.flags = maximized ? WPF_RESTORETOMAXIMIZED : 0;
	}

	const s_placing placing(details, watch);
	return SetWindowPlacement(hwnd, &placement) && watch.alive() && SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, only_frame) && watch.alive();
}

static void fill_monitor(s_window_details& details, const s_window_watch& watch) noexcept {
	const s_placing placing(details, watch);
	place(watch.m_hwnd, monitor_area(watch.m_hwnd).m_monitor);
}

static void load_icons(s_window_details& details, const s_window_watch& watch) noexcept {
	if (details.m_desc.m_icon || !details.m_desc.m_icon_resource)
		return;

	const UINT dpi = window_dpi_of(watch.m_hwnd);
	const HMODULE module = details.m_desc.m_icon_module ? details.m_desc.m_icon_module : GetModuleHandleW(nullptr);
	const auto load = [&](int width, int height) {
		return owned_icon(static_cast<HICON>(LoadImageW(module, MAKEINTRESOURCEW(details.m_desc.m_icon_resource), IMAGE_ICON,
			system_metric(width, dpi), system_metric(height, dpi), LR_DEFAULTCOLOR)));
	};
	owned_icon large = load(SM_CXICON, SM_CYICON), small_one = load(SM_CXSMICON, SM_CYSMICON);
	if (!large || !small_one) {
		OutputDebugStringA("[flashgui] m_icon_resource was not found, the window keeps its icon\n");
		return;
	}

	SendMessageW(watch.m_hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(large.get()));
	if (watch.alive())
		SendMessageW(watch.m_hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(small_one.get()));
	if (watch.alive()) {
		// the ones before are out of use now
		std::swap(details.m_icon, large);
		std::swap(details.m_small_icon, small_one);
	}
}

static bool write_icons(const s_window_watch& watch, HICON icon, HICON small_icon) noexcept {
	SendMessageW(watch.m_hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(icon));
	if (watch.alive())
		SendMessageW(watch.m_hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(small_icon ? small_icon : icon)); // windows scales it
	return watch.alive();
}

static RECT first_place(const s_window_details& details, HWND hwnd, SIZE client, const RECT& insets) noexcept {
	const auto& desc = details.m_desc;
	RECT outer = grow({ 0, 0, client.cx, client.cy }, insets);
	if (desc.m_parent) {
		RECT area{};
		GetClientRect(desc.m_parent, &area);
		return desc.m_position ? RECT{ desc.m_position->x, desc.m_position->y, desc.m_position->x + client.cx, desc.m_position->y + client.cy } :
			desc.m_center ? center_on(outer, area) : outer;
	}

	const RECT work = monitor_area(first_monitor(desc)).m_work;
	if (desc.m_resizable)
		outer = fit_into(outer, work);
	if (desc.m_position) {
		OffsetRect(&outer, desc.m_position->x, desc.m_position->y);
		return MonitorFromRect(&outer, MONITOR_DEFAULTTONULL) ? outer : move_onto(outer, monitor_area(MonitorFromRect(&outer, MONITOR_DEFAULTTONEAREST)).m_work);
	}
	if (desc.m_center || desc.m_monitor)
		return center_on(outer, work);

	// where windows put it
	RECT chosen{};
	GetWindowRect(hwnd, &chosen);
	OffsetRect(&outer, chosen.left - outer.left, chosen.top - outer.top);
	const RECT there = monitor_area(hwnd).m_work;
	return move_onto(desc.m_resizable ? fit_into(outer, there) : outer, there);
}

const char* fgui::set_up_window(s_window_details& details, const s_window_watch& watch) {
	const HWND hwnd = watch.m_hwnd;
	const auto& desc = details.m_desc;
	constexpr const char* closed = "the window was closed while it was set up";

	// again if that brought it to a monitor with another scale
	for (int i = 0; i < 2; ++i) {
		const UINT dpi = window_dpi_of(hwnd);
		const float scale = unit_scale(details, hwnd);
		if (!valid_client_size(desc.m_size, scale) || !valid_size_limits(desc.m_min_size, desc.m_max_size, scale))
			return "a size is not within 1 to 16384 pixels on this monitor";

		const SIZE client = limit_client(client_pixels(desc.m_size, scale), desc, scale);
		const RECT outer = first_place(details, hwnd, client, insets_at(details, dpi));
		{
			const s_placing placing(details, watch);
			if (!place(hwnd, outer))
				return "windows refused the size";
		}
		if (!watch.alive())
			return closed;
		if (window_dpi_of(hwnd) == dpi)
			break;
	}

	if (desc.m_icon && !write_icons(watch, desc.m_icon, desc.m_small_icon))
		return closed;
	load_icons(details, watch);
	if (!watch.alive())
		return closed;

	const auto& theme = desc.m_theme;
	if (theme.m_dark || theme.m_caption || theme.m_text || theme.m_border || theme.m_corners != window_corners::automatic)
		apply_theme(hwnd, theme);
	if (!(desc.m_buttons & window_button_close) && !desc.m_parent)
		write_close_button(hwnd, desc);
	if (!write_opacity(hwnd, desc))
		return "windows refused the opacity";

	if (desc.m_mode != window_mode::normal)
		details.m_show_as = desc.m_mode;
	if (desc.m_fullscreen && !enter_fullscreen(details, watch))
		return watch.alive() ? "windows refused fullscreen" : closed;
	return nullptr;
}

void fgui::note_state(s_window_details& details, HWND hwnd, bool flags) noexcept {
	const bool iconic = IsIconic(hwnd) != FALSE;
	const bool visible = IsWindowVisible(hwnd) != FALSE;
	if (visible)
		details.m_show_as.reset(); // the program can have shown it without us
	const auto mode = current_mode(details, hwnd);
	const float scale = static_cast<float>(window_dpi_of(hwnd)) / USER_DEFAULT_SCREEN_DPI;
	const RECT client = client_on_screen(hwnd);
	const SIZE size{ client.right - client.left, client.bottom - client.top };
	const bool sized = !iconic && size.cx > 0 && size.cy > 0;
	if (sized)
		details.m_client = size;

	s_details_guard guard(details);
	auto& now = details.m_now;
	now.m_mode_changed |= flags && (now.m_mode != mode || now.m_fullscreen != details.m_fullscreen || now.m_visible != visible);
	now.m_mode = mode;
	now.m_fullscreen = details.m_fullscreen;
	now.m_visible = visible;
	now.m_scale_changed |= flags && now.m_scale != scale;
	now.m_scale = scale;
	if (!iconic) { // windows keeps a minimized one far outside
		now.m_moved |= flags && (now.m_position.x != client.left || now.m_position.y != client.top);
		now.m_position = vec2i(static_cast<int>(client.left), static_cast<int>(client.top));
	}
	if (sized) {
		now.m_resized |= flags && (now.m_size.x != size.cx || now.m_size.y != size.cy);
		now.m_size = vec2i(static_cast<int>(size.cx), static_cast<int>(size.cy));
	}
}

void c_window::publish_state(bool covered) noexcept {
	if (!m_details)
		return;

	auto& now = m_details->m_now;
	s_details_guard guard(*m_details);
	m_details->m_state = now;
	m_details->m_state.m_covered = covered;
	now.m_mode_changed = now.m_focus_changed = now.m_moved = now.m_resized = now.m_scale_changed = now.m_close_requested = false;
}

void c_window::attach_pacer(const std::shared_ptr<c_frame_pacer>& pacer) noexcept {
	m_pacer = pacer;
	if (m_details)
		m_pacer->set_focused(m_details->m_now.m_focused);
}

void c_window::show_first() noexcept {
	// last, whatever this runs can end the window
	const auto& desc = m_details->m_desc;
	if (desc.m_visible && handle)
		show(*m_details, handle, desc.m_activate && desc.m_accepts_focus);
}

void c_window::end_hook() noexcept {
	const auto& desc = m_details->m_desc;
	LRESULT unused = 0;
	if (std::exchange(m_details->m_hook_on, false) && desc.m_on_message)
		desc.m_on_message({ handle, WM_DESTROY, 0, 0 }, unused, desc.m_user);
}

static bool open_system_menu(const s_window_details& details, const s_window_watch& watch) noexcept {
	const HWND hwnd = watch.m_hwnd;
	const HMENU menu = GetSystemMenu(hwnd, FALSE);
	POINT pointer{};
	if (!menu || !GetCursorPos(&pointer))
		return false;

	const auto& desc = details.m_desc;
	const bool normal = !IsZoomed(hwnd) && !IsIconic(hwnd) && !details.m_fullscreen;
	const auto enable = [menu](UINT command, bool enabled) { EnableMenuItem(menu, command, MF_BYCOMMAND | (enabled ? MF_ENABLED : MF_GRAYED)); };
	enable(SC_RESTORE, !normal && !details.m_fullscreen);
	enable(SC_MOVE, normal);
	enable(SC_SIZE, normal && desc.m_resizable && desc.m_frame != window_frame::none);
	enable(SC_MINIMIZE, desc.m_buttons & window_button_minimize);
	enable(SC_MAXIMIZE, normal && desc.m_resizable && (desc.m_buttons & window_button_maximize) && desc.m_frame != window_frame::none);
	enable(SC_CLOSE, desc.m_buttons & window_button_close);

	// has a message loop of its own
	const auto command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pointer.x, pointer.y, 0, hwnd, nullptr);
	if (command && watch.alive())
		PostMessageW(hwnd, WM_SYSCOMMAND, static_cast<WPARAM>(command), MAKELPARAM(pointer.x, pointer.y));
	return true;
}

static LRESULT test_hit(s_window_details& details, HWND hwnd, WPARAM wparam, LPARAM lparam) noexcept {
	const auto& desc = details.m_desc;
	s_hit_view view;
	view.m_client = client_on_screen(hwnd);
	view.m_frame = desc.m_frame;
	view.m_resizable = desc.m_resizable;
	view.m_can_maximize = desc.m_resizable && (desc.m_buttons & window_button_maximize);
	view.m_minimized = IsIconic(hwnd) != FALSE;
	view.m_maximized = IsZoomed(hwnd) != FALSE;
	view.m_fullscreen = details.m_fullscreen;
	view.m_border = resize_border(window_dpi_of(hwnd));
	if (desc.m_frame == window_frame::custom)
		view.m_native = DefWindowProcW(hwnd, WM_NCHITTEST, wparam, lparam);

	std::array<s_window_region, most_window_regions> regions;
	{
		s_details_guard guard(details);
		regions = details.m_regions;
		view.m_region_count = details.m_region_count;
		view.m_scale = details.m_region_scale;
	}
	view.m_regions = regions.data();
	return hit_test(view, { GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) });
}

// windows tells once when the pointer leaves, and only on demand
static void track_leave(HWND hwnd, bool& tracked, DWORD flags) noexcept {
	if (std::exchange(tracked, true))
		return;
	TRACKMOUSEEVENT track{ sizeof(track), TME_LEAVE | flags, hwnd, 0 };
	TrackMouseEvent(&track);
}

void c_window::push_mouse(HWND hwnd, UINT msg, WPARAM wparam, POINT client) {
	if (m_window_input)
		win32_input_message(m_input, hwnd, msg, wparam, MAKELPARAM(client.x, client.y));
}

// a title bar that the program draws: windows runs it, but the controls in it need the mouse as anywhere else
bool c_window::handle_frame_message(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam, LRESULT& result) {
	auto& details = *m_details;
	const s_window_watch watch{ hwnd, this, custody_entry(m_custody_slot) };
	POINT point{ GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam) };

	switch (msg) {
	case WM_NCCALCSIZE:
	{
		if (details.m_desc.m_frame != window_frame::custom)
			return false;

		// both forms begin with the rectangle
		auto& rect = *reinterpret_cast<RECT*>(lparam);
		const RECT window = rect;
		result = 0;
		if (details.m_fullscreen)
			return true;

		DefWindowProcW(hwnd, msg, wparam, lparam);
		const bool maximized = IsZoomed(hwnd) != FALSE;
		const uint8_t bars = maximized ? find_hidden_bars(monitor_area(MonitorFromRect(&window, MONITOR_DEFAULTTONEAREST)).m_monitor) : uint8_t(0);
		rect = custom_client_rect(window, rect, maximized, resize_border(window_dpi_of(hwnd)), bars);
		return true;
	}
	case WM_NCHITTEST:
		result = test_hit(details, hwnd, wparam, lparam);
		return true;
	case WM_MOUSEMOVE:
		track_leave(hwnd, details.m_track_client, 0);
		return false;
	case WM_NCMOUSEMOVE:
		track_leave(hwnd, details.m_track_frame, TME_NONCLIENT);
		ScreenToClient(hwnd, &point);
		push_mouse(hwnd, WM_MOUSEMOVE, 0, point); // with a button held the window has the capture, and this does not come
		// DefWindowProcW would paint a button of its own there
		result = 0;
		return wparam == HTMAXBUTTON;
	case WM_NCLBUTTONDOWN:
	case WM_NCLBUTTONDBLCLK:
		if (wparam != HTMAXBUTTON)
			return false;
		ScreenToClient(hwnd, &point);
		push_mouse(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, point);
		SetCapture(hwnd); // so the release comes as WM_LBUTTONUP
		result = 0;
		return true;
	case WM_MOUSELEAVE:
	case WM_NCMOUSELEAVE:
	{
		(msg == WM_MOUSELEAVE ? details.m_track_client : details.m_track_frame) = false;
		const DWORD pointer = GetMessagePos();
		const HWND under = WindowFromPoint({ GET_X_LPARAM(pointer), GET_Y_LPARAM(pointer) });
		if (GetCapture() != hwnd && under != hwnd)
			push_mouse(hwnd, WM_MOUSEMOVE, 0, { -1, -1 }); // a control at the edge would stay lit
		return false;
	}
	case WM_NCRBUTTONUP:
		if (wparam != HTCAPTION)
			return false;
		open_system_menu(details, watch);
		result = 0;
		return true;
	}
	return false;
}

bool c_window::handle_message(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam, LRESULT& result) {
	// closed and hidden, only its procedure is left
	if (handle != hwnd)
		return false;

	auto& details = *m_details;
	const s_window_watch watch{ hwnd, this, custody_entry(m_custody_slot) };
	if (msg == WM_CREATE)
		details.m_hook_on = true;
	if (details.m_hook_on && details.m_desc.m_on_message) {
		const bool answered = details.m_desc.m_on_message({ hwnd, msg, wparam, lparam }, result, details.m_desc.m_user);
		if (!watch.alive()) {
			// DefWindowProcW would destroy a window that queued work can still present to
			if (!answered)
				result = msg == WM_CLOSE ? 0 : DefWindowProcW(hwnd, msg, wparam, lparam);
			return true;
		}
		if (msg == WM_DESTROY)
			details.m_hook_on = false;
		if (answered)
			return true;
		if (handle != hwnd)
			return false;
	}

	if (m_pacer) {
		if (msg == WM_SETFOCUS || msg == WM_KILLFOCUS)
			m_pacer->set_focused(msg == WM_SETFOCUS);
		if (wakes_frames(msg))
			m_pacer->wake();
	}

	const auto& desc = details.m_desc;
	switch (msg) {
	case WM_WINDOWPOSCHANGED: // also for showing and hiding, WM_SHOWWINDOW does not always come
	case WM_SIZE:
	case WM_MOVE:
	case WM_SHOWWINDOW:
		note_state(details, hwnd, true);
		break;
	case WM_SETFOCUS:
	case WM_KILLFOCUS:
	{
		s_details_guard guard(details);
		details.m_now.m_focus_changed |= details.m_now.m_focused != (msg == WM_SETFOCUS);
		details.m_now.m_focused = msg == WM_SETFOCUS;
		break;
	}
	case WM_CLOSE:
		if (desc.m_ask_before_close && !details.m_close_now) {
			s_details_guard guard(details);
			details.m_now.m_close_requested = true;
			result = 0;
			return true;
		}
		break;
	case WM_SYSCOMMAND:
		// alt + f4 and the taskbar do not look at the menu
		if ((wparam & 0xFFF0) == SC_CLOSE && !(desc.m_buttons & window_button_close)) {
			result = 0;
			return true;
		}
		break;
	case WM_GETMINMAXINFO:
	{
		if (details.m_fullscreen)
			break;

		auto& info = *reinterpret_cast<MINMAXINFO*>(lparam);
		const auto area = monitor_area(hwnd);
		const bool bare = desc.m_frame == window_frame::none && !desc.m_parent;
		// a custom frame keeps its sizing border for the shadow, so windows has to be told that it does not resize
		const bool fixed = desc.m_frame == window_frame::custom && !desc.m_resizable && details.m_client.cx && !IsZoomed(hwnd) && !IsIconic(hwnd);
		auto limits = desc;
		if (details.m_placing)
			limits.m_min_size = limits.m_max_size = {};
		limit_tracking(info, limits, insets_at(details, window_dpi_of(hwnd)), unit_scale(details, hwnd),
			fixed && !details.m_placing ? &details.m_client : nullptr, bare ? &area : nullptr);
		result = 0;
		return true;
	}
	case WM_GETDPISCALEDSIZE:
	{
		if (details.m_legacy || details.m_fullscreen || !details.m_client.cx || IsZoomed(hwnd) || IsIconic(hwnd))
			break;

		const UINT dpi = static_cast<UINT>(wparam);
		const SIZE client = rescale_client(details.m_client, window_dpi_of(hwnd), dpi, desc.m_scale_with_dpi);
		const RECT insets = insets_at(details, dpi);
		*reinterpret_cast<SIZE*>(lparam) = { client.cx + insets.right - insets.left, client.cy + insets.bottom - insets.top };
		result = TRUE;
		return true;
	}
	case WM_DPICHANGED:
	{
		if (details.m_legacy)
			break;

		result = 0;
		if (details.m_fullscreen) {
			// the window to come back to, windows only knows the fullscreen one
			auto& before = details.m_before.rcNormalPosition;
			const UINT dpi = window_dpi_of(hwnd);
			before = rescale_outer(before, desc, std::exchange(details.m_before_dpi, dpi), dpi);
			fill_monitor(details, watch);
		}
		else {
			const s_placing placing(details, watch);
			place(hwnd, *reinterpret_cast<const RECT*>(lparam));
		}
		if (watch.alive())
			load_icons(details, watch);
		if (watch.alive())
			note_state(details, hwnd, true);
		return true;
	}
	case WM_DPICHANGED_AFTERPARENT:
	{
		// a child gets no suggestion. its last noted scale is the one it was made for
		const float ratio = static_cast<float>(window_dpi_of(hwnd)) / USER_DEFAULT_SCREEN_DPI / details.m_now.m_scale;
		if (!desc.m_parent || !desc.m_scale_with_dpi || ratio == 1.f)
			break;

		const RECT client = normal_client(details, hwnd);
		const SIZE position = client_pixels({ static_cast<float>(client.left), static_cast<float>(client.top) }, ratio);
		const SIZE size = client_pixels({ static_cast<float>(client.right - client.left), static_cast<float>(client.bottom - client.top) }, ratio);
		set_normal_client(details, watch, { position.cx, position.cy, position.cx + size.cx, position.cy + size.cy });
		if (watch.alive())
			note_state(details, hwnd, true);
		result = 0;
		return true;
	}
	case WM_DISPLAYCHANGE:
		if (details.m_fullscreen) {
			fill_monitor(details, watch);
			if (!watch.alive()) {
				result = 0;
				return true;
			}
		}
		break;
	}

	return desc.m_frame != window_frame::system && handle_frame_message(hwnd, msg, wparam, lparam, result);
}

const s_window_state& c_window::state() const noexcept {
	static const s_window_state none;
	return m_details ? m_details->m_state : none;
}

s_window_desc c_window::desc() const {
	if (!on_window_thread(m_details.get(), handle))
		return {};

	s_window_desc desc = m_details->m_desc;
	const float scale = unit_scale(*m_details, handle);
	const RECT client = normal_client(*m_details, handle);
	desc.m_size = { static_cast<float>(client.right - client.left) / scale, static_cast<float>(client.bottom - client.top) / scale };
	desc.m_position = vec2i(static_cast<int>(client.left), static_cast<int>(client.top));
	desc.m_mode = current_mode(*m_details, handle);
	desc.m_fullscreen = m_details->m_fullscreen;
	desc.m_visible = (GetWindowLongPtrW(handle, GWL_STYLE) & WS_VISIBLE) != 0;
	return desc;
}

bool c_window::set_title(std::string_view title) {
	if (!on_window_thread(m_details.get(), handle))
		return false;
	const auto wide = widen_utf8(title);
	if (!wide)
		return false;

	std::string kept(title); // before the call, it can throw and title may look into the old one
	const s_window_watch watch{ handle, this, custody_entry(m_custody_slot) };
	if (!SetWindowTextW(watch.m_hwnd, wide->c_str()) || !watch.alive())
		return false;
	m_details->m_title = std::move(kept);
	m_details->m_desc.m_title = m_details->m_title;
	return true;
}

bool c_window::set_icon(HICON icon, HICON small_icon) {
	if (!on_window_thread(m_details.get(), handle))
		return false;

	const s_window_watch watch{ handle, this, custody_entry(m_custody_slot) };
	if (!write_icons(watch, icon, small_icon))
		return false;
	auto& desc = m_details->m_desc;
	desc.m_icon = icon;
	desc.m_small_icon = small_icon;
	desc.m_icon_resource = 0;
	m_details->m_icon.reset();
	m_details->m_small_icon.reset();
	return true;
}

bool c_window::set_client_size(s_pointf size) {
	if (!on_window_thread(m_details.get(), handle))
		return false;
	const float scale = unit_scale(*m_details, handle);
	if (!valid_client_size(size, scale))
		return false;

	const SIZE pixels = limit_client(client_pixels(size, scale), m_details->m_desc, scale);
	const RECT before = normal_client(*m_details, handle);
	return set_normal_client(*m_details, { handle, this, custody_entry(m_custody_slot) }, { before.left, before.top, before.left + pixels.cx, before.top + pixels.cy });
}

bool c_window::set_position(vec2i position) {
	if (!on_window_thread(m_details.get(), handle))
		return false;

	RECT client = normal_client(*m_details, handle);
	OffsetRect(&client, position.x - client.left, position.y - client.top);
	return set_normal_client(*m_details, { handle, this, custody_entry(m_custody_slot) }, client);
}

bool c_window::center() {
	if (!on_window_thread(m_details.get(), handle))
		return false;

	RECT area = ::monitor_area(handle).m_work;
	if (m_details->m_desc.m_parent)
		GetClientRect(m_details->m_desc.m_parent, &area);
	const RECT insets = insets_at(*m_details, window_dpi_of(handle));
	return set_normal_client(*m_details, { handle, this, custody_entry(m_custody_slot) }, shrink(center_on(grow(normal_client(*m_details, handle), insets), area), insets));
}

bool c_window::set_size_limits(s_pointf least, s_pointf most) {
	if (!on_window_thread(m_details.get(), handle))
		return false;
	const float scale = unit_scale(*m_details, handle);
	if (!valid_size_limits(least, most, scale))
		return false;

	auto& desc = m_details->m_desc;
	const auto before = std::pair(std::exchange(desc.m_min_size, least), std::exchange(desc.m_max_size, most));
	const RECT client = normal_client(*m_details, handle);
	const SIZE now{ client.right - client.left, client.bottom - client.top }, next = limit_client(now, desc, scale);
	if (now.cx == next.cx && now.cy == next.cy)
		return true;

	const s_window_watch watch{ handle, this, custody_entry(m_custody_slot) };
	if (set_normal_client(*m_details, watch, { client.left, client.top, client.left + next.cx, client.top + next.cy }))
		return true;
	if (watch.alive())
		std::tie(desc.m_min_size, desc.m_max_size) = before;
	return false;
}

bool c_window::set_frame(window_frame frame) {
	if (!on_window_thread(m_details.get(), handle) || frame > window_frame::none || (m_details->m_desc.m_parent && frame != window_frame::none))
		return false;
	auto next = m_details->m_desc;
	next.m_frame = frame;
	return restyle(*m_details, { handle, this, custody_entry(m_custody_slot) }, next);
}

bool c_window::set_resizable(bool enabled) {
	if (!on_window_thread(m_details.get(), handle))
		return false;
	auto next = m_details->m_desc;
	next.m_resizable = enabled;
	return restyle(*m_details, { handle, this, custody_entry(m_custody_slot) }, next);
}

bool c_window::set_buttons(uint8_t buttons) {
	if (!on_window_thread(m_details.get(), handle) || buttons > window_button_all)
		return false;
	auto next = m_details->m_desc;
	next.m_buttons = buttons;
	const s_window_watch watch{ handle, this, custody_entry(m_custody_slot) };
	if (!restyle(*m_details, watch, next))
		return false;
	if (!next.m_parent)
		write_close_button(watch.m_hwnd, next);
	return true;
}

bool c_window::set_theme(const s_window_theme& theme) {
	if (!on_window_thread(m_details.get(), handle) || !valid_theme(theme))
		return false;
	m_details->m_desc.m_theme = theme;
	apply_theme(handle, theme);
	return true;
}

bool c_window::set_mode(window_mode mode) {
	if (!on_window_thread(m_details.get(), handle) || mode > window_mode::maximized || (m_details->m_desc.m_parent && mode != window_mode::normal))
		return false;

	auto& details = *m_details;
	const s_window_watch watch{ handle, this, custody_entry(m_custody_slot) };
	if (details.m_fullscreen && mode != window_mode::minimized) {
		details.m_before.showCmd = mode == window_mode::maximized ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL;
		if (!leave_fullscreen(details, watch))
			return false;
	}
	if (!IsWindowVisible(watch.m_hwnd)) {
		details.m_show_as = mode;
		note_state(details, watch.m_hwnd, true);
		return true;
	}
	if (current_mode(details, watch.m_hwnd) != mode)
		ShowWindow(watch.m_hwnd, show_command(mode, true));
	return watch.alive();
}

bool c_window::set_fullscreen(bool enabled) {
	if (!on_window_thread(m_details.get(), handle) || m_details->m_desc.m_parent)
		return false;
	if (m_details->m_fullscreen == enabled)
		return true;

	const s_window_watch watch{ handle, this, custody_entry(m_custody_slot) };
	if (!(enabled ? enter_fullscreen(*m_details, watch) : leave_fullscreen(*m_details, watch)))
		return false;
	note_state(*m_details, watch.m_hwnd, true); // a monitor of the same size sends no message
	return true;
}

bool c_window::set_visible(bool visible, bool activate) {
	if (!on_window_thread(m_details.get(), handle))
		return false;

	const s_window_watch watch{ handle, this, custody_entry(m_custody_slot) };
	if (visible)
		show(*m_details, watch.m_hwnd, activate);
	else
		ShowWindow(watch.m_hwnd, SW_HIDE);
	return watch.alive();
}

bool c_window::bring_to_front() {
	if (!on_window_thread(m_details.get(), handle) || !IsWindowVisible(handle))
		return false;

	const s_window_watch watch{ handle, this, custody_entry(m_custody_slot) };
	if (IsIconic(watch.m_hwnd))
		ShowWindow(watch.m_hwnd, SW_RESTORE);
	return watch.alive() && SetForegroundWindow(watch.m_hwnd) && watch.alive();
}

bool c_window::set_topmost(bool enabled) {
	if (!on_window_thread(m_details.get(), handle) || m_details->m_desc.m_parent)
		return false;

	const s_window_watch watch{ handle, this, custody_entry(m_custody_slot) };
	if (!SetWindowPos(watch.m_hwnd, enabled ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER) || !watch.alive())
		return false;
	m_details->m_desc.m_topmost = enabled;
	return true;
}

// see window_desc_error
static bool allows_layer(const s_window_desc& desc) noexcept {
	return !needs_layer(desc) || (desc.m_transparent && !desc.m_parent && !(desc.m_class_style & (CS_OWNDC | CS_CLASSDC)));
}

bool c_window::set_opacity(float opacity) {
	if (!on_window_thread(m_details.get(), handle) || !valid_opacity(opacity))
		return false;
	auto next = m_details->m_desc;
	next.m_opacity = opacity;
	return allows_layer(next) && restyle(*m_details, { handle, this, custody_entry(m_custody_slot) }, next);
}

bool c_window::set_click_through(bool enabled) {
	if (!on_window_thread(m_details.get(), handle))
		return false;
	auto next = m_details->m_desc;
	next.m_click_through = enabled;
	return allows_layer(next) && restyle(*m_details, { handle, this, custody_entry(m_custody_slot) }, next);
}

bool c_window::set_regions(const s_window_region* regions, size_t count, float scale) {
	if (!m_details || !handle || count > most_window_regions || (count && !regions) || !(scale > 0.f && scale <= 1000.f))
		return false;

	s_details_guard guard(*m_details);
	std::copy_n(regions, count, m_details->m_regions.begin());
	m_details->m_region_count = count;
	m_details->m_region_scale = scale;
	return true;
}

bool c_window::show_system_menu() {
	return on_window_thread(m_details.get(), handle) && open_system_menu(*m_details, { handle, this, custody_entry(m_custody_slot) });
}

bool c_window::close() {
	if (!on_window_thread(m_details.get(), handle))
		return false;

	const s_window_watch watch{ handle, this, custody_entry(m_custody_slot) };
	m_details->m_close_now = true;
	SendMessageW(watch.m_hwnd, WM_CLOSE, 0, 0);
	if (!watch.alive() || handle != watch.m_hwnd)
		return true;
	m_details->m_close_now = false; // a hook kept it
	return false;
}

bool c_window::set_ask_before_close(bool enabled) {
	if (!on_window_thread(m_details.get(), handle))
		return false;
	m_details->m_desc.m_ask_before_close = enabled;
	return true;
}
