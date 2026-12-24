#include "pch.h"
#include "window_frame.h"

#include <cmath>
#include <dwmapi.h>
#include <shellapi.h>

using namespace fgui;

std::optional<std::wstring> fgui::widen_utf8(std::string_view text) {
	if (text.empty())
		return std::wstring();
	if (text.size() > 65536)
		return std::nullopt;

	const int size = static_cast<int>(text.size());
	const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), size, nullptr, 0);
	if (length <= 0)
		return std::nullopt;

	std::wstring wide(static_cast<size_t>(length), L'\0');
	MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), size, wide.data(), length);
	return wide;
}

// false also for nan
static bool valid_extent(float units, float scale) noexcept {
	const double pixels = std::floor(static_cast<double>(units) * scale + 0.5);
	return pixels >= 1. && pixels <= most_client_pixels;
}

bool fgui::valid_client_size(s_pointf size, float scale) noexcept {
	return valid_extent(size.m_x, scale) && valid_extent(size.m_y, scale);
}

bool fgui::valid_size_limits(s_pointf least, s_pointf most, float scale) noexcept {
	const auto valid = [scale](float low, float high) {
		return (low == 0.f || valid_extent(low, scale)) && (high == 0.f || valid_extent(high, scale)) && (low == 0.f || high == 0.f || low <= high);
	};
	return valid(least.m_x, most.m_x) && valid(least.m_y, most.m_y);
}

bool fgui::valid_opacity(float opacity) noexcept {
	return opacity >= 0.f && opacity <= 1.f;
}

bool fgui::valid_theme(const s_window_theme& theme) noexcept {
	const auto channel = [](float v) { return v >= 0.f && v <= 1.f; };
	for (const auto* color : { &theme.m_caption, &theme.m_text, &theme.m_border })
		if (*color && !(channel((*color)->m_r) && channel((*color)->m_g) && channel((*color)->m_b) && channel((*color)->m_a)))
			return false;
	return theme.m_corners <= window_corners::round_small;
}

bool fgui::needs_layer(const s_window_desc& desc) noexcept {
	return desc.m_opacity < 1.f || desc.m_click_through;
}

const char* fgui::window_desc_error(const s_window_desc& desc) {
	// the dpi of its monitor is not known yet, the setup asks again
	if (!valid_client_size(desc.m_size, 1.f))
		return "m_size is not within 1 to 16384";
	if (!valid_size_limits(desc.m_min_size, desc.m_max_size, 1.f))
		return "m_min_size and m_max_size are out of range or contradict each other";
	if (!valid_opacity(desc.m_opacity))
		return "m_opacity is not within 0 to 1";
	if (!valid_theme(desc.m_theme))
		return "m_theme has an unknown value";
	if (desc.m_frame > window_frame::none || desc.m_mode > window_mode::maximized || desc.m_taskbar > window_taskbar::hide ||
		desc.m_dpi > window_dpi::per_monitor || desc.m_buttons > window_button_all)
		return "an enum has an unknown value";
	if (!widen_utf8(desc.m_title))
		return "m_title is not valid utf-8";
	// microsoft documents a layered window for a composition tree, and nothing for the swapchain of an ordinary window. there
	// people report that it fails, with d3d11 as well as d3d12
	if (needs_layer(desc) && !desc.m_transparent)
		return "opacity and click-through need m_transparent";
	if (needs_layer(desc) && (desc.m_class_style & (CS_OWNDC | CS_CLASSDC)))
		return "windows allows no opacity or click-through with CS_OWNDC or CS_CLASSDC";

	if (desc.m_parent) {
		if (desc.m_frame != window_frame::none)
			return "a child needs window_frame::none";
		if (desc.m_owner)
			return "a child has no owner";
		if (desc.m_topmost || desc.m_fullscreen || desc.m_mode != window_mode::normal)
			return "a child is neither topmost nor fullscreen, minimized or maximized";
		if (needs_layer(desc))
			return "a child has no opacity or click-through";
	}
	return nullptr;
}

s_window_styles fgui::window_styles(const s_window_desc& desc, bool fullscreen) noexcept {
	s_window_styles styles;
	auto& style = styles.m_style;
	auto& ex = styles.m_ex_style;

	if (desc.m_parent) {
		style = WS_CHILD | WS_CLIPSIBLINGS;
	}
	else if (desc.m_frame == window_frame::none) {
		style = WS_POPUP | WS_SYSMENU | WS_MINIMIZEBOX;
	}
	else {
		const bool custom = desc.m_frame == window_frame::custom;
		style = WS_CAPTION;
		if (custom || desc.m_buttons)
			style |= WS_SYSMENU;
		if (custom || desc.m_resizable)
			style |= WS_THICKFRAME;
		if (desc.m_buttons & window_button_minimize)
			style |= WS_MINIMIZEBOX;
		if ((desc.m_buttons & window_button_maximize) && desc.m_resizable)
			style |= WS_MAXIMIZEBOX;
	}
	if (fullscreen)
		style &= ~DWORD(WS_CAPTION | WS_THICKFRAME | WS_MAXIMIZEBOX | WS_MAXIMIZE);

	if (desc.m_topmost)
		ex |= WS_EX_TOPMOST;
	if (desc.m_taskbar == window_taskbar::hide)
		ex |= WS_EX_TOOLWINDOW;
	else if (desc.m_taskbar == window_taskbar::show)
		ex |= WS_EX_APPWINDOW;
	if (!desc.m_accepts_focus)
		ex |= WS_EX_NOACTIVATE;
	if (desc.m_transparent)
		ex |= WS_EX_NOREDIRECTIONBITMAP;
	if (needs_layer(desc))
		ex |= WS_EX_LAYERED;
	if (desc.m_click_through)
		ex |= WS_EX_TRANSPARENT;

	style |= desc.m_extra_style;
	ex |= desc.m_extra_ex_style;
	return styles;
}

RECT fgui::frame_insets(const s_window_desc& desc, bool fullscreen, const RECT& native) noexcept {
	if (fullscreen || desc.m_parent || desc.m_frame == window_frame::none)
		return {};

	RECT insets = native;
	if (desc.m_frame == window_frame::custom)
		insets.top = 0;
	return insets;
}

SIZE fgui::client_pixels(s_pointf size, float scale) noexcept {
	const auto pixels = [scale](float units) { return static_cast<LONG>(std::floor(static_cast<double>(units) * scale + 0.5)); };
	return { pixels(size.m_x), pixels(size.m_y) };
}

SIZE fgui::limit_client(SIZE client, const s_window_desc& desc, float scale) noexcept {
	if (!desc.m_resizable)
		return client;

	const SIZE least = client_pixels(desc.m_min_size, scale), most = client_pixels(desc.m_max_size, scale);
	const auto limit = [](LONG value, LONG low, LONG high) { return (std::max)(high ? (std::min)(value, high) : value, low); };
	return { limit(client.cx, least.cx, most.cx), limit(client.cy, least.cy, most.cy) };
}

SIZE fgui::rescale_client(SIZE client, UINT from, UINT to, bool scales) noexcept {
	if (!scales || !from)
		return client;
	return { MulDiv(client.cx, static_cast<int>(to), static_cast<int>(from)), MulDiv(client.cy, static_cast<int>(to), static_cast<int>(from)) };
}

RECT fgui::grow(const RECT& client, const RECT& insets) noexcept {
	return { client.left + insets.left, client.top + insets.top, client.right + insets.right, client.bottom + insets.bottom };
}

RECT fgui::shrink(const RECT& outer, const RECT& insets) noexcept {
	return { outer.left - insets.left, outer.top - insets.top, outer.right - insets.right, outer.bottom - insets.bottom };
}

RECT fgui::rescale_outer(const RECT& outer, const s_window_desc& desc, UINT from, UINT to) noexcept {
	const auto insets = [&desc](UINT dpi) { return frame_insets(desc, false, native_insets(window_styles(desc, false), dpi)); };
	const RECT client = shrink(outer, insets(from));
	const SIZE size = rescale_client({ client.right - client.left, client.bottom - client.top }, from, to, desc.m_scale_with_dpi);
	return grow({ client.left, client.top, client.left + size.cx, client.top + size.cy }, insets(to));
}

RECT fgui::fit_into(const RECT& outer, const RECT& area) noexcept {
	return { outer.left, outer.top, outer.left + (std::min)(outer.right - outer.left, area.right - area.left),
		outer.top + (std::min)(outer.bottom - outer.top, area.bottom - area.top) };
}

static RECT moved_to(const RECT& outer, LONG left, LONG top) noexcept {
	return { left, top, left + outer.right - outer.left, top + outer.bottom - outer.top };
}

RECT fgui::move_onto(const RECT& outer, const RECT& area) noexcept {
	return moved_to(outer, (std::max)((std::min)(outer.left, area.right - (outer.right - outer.left)), area.left),
		(std::max)((std::min)(outer.top, area.bottom - (outer.bottom - outer.top)), area.top));
}

RECT fgui::center_on(const RECT& outer, const RECT& area) noexcept {
	const LONG free_x = (area.right - area.left) - (outer.right - outer.left), free_y = (area.bottom - area.top) - (outer.bottom - outer.top);
	return moved_to(outer, area.left + (std::max)(free_x, 0L) / 2, area.top + (std::max)(free_y, 0L) / 2);
}

RECT fgui::from_workspace(const RECT& placed, const s_monitor_area& area) noexcept {
	return moved_to(placed, placed.left + area.m_work.left - area.m_monitor.left, placed.top + area.m_work.top - area.m_monitor.top);
}

RECT fgui::to_workspace(const RECT& screen, const s_monitor_area& area) noexcept {
	return moved_to(screen, screen.left - area.m_work.left + area.m_monitor.left, screen.top - area.m_work.top + area.m_monitor.top);
}

RECT fgui::custom_client_rect(const RECT& window, const RECT& native, bool maximized, int border, uint8_t hidden_bars) noexcept {
	RECT client = native;
	client.top = window.top;
	if (!maximized)
		return client;

	client.top += border;
	constexpr LONG opener = 2;
	if (hidden_bars & (1 << ABE_LEFT))
		client.left += opener;
	if (hidden_bars & (1 << ABE_TOP))
		client.top += opener;
	if (hidden_bars & (1 << ABE_RIGHT))
		client.right -= opener;
	if (hidden_bars & (1 << ABE_BOTTOM))
		client.bottom -= opener;
	return client;
}

void fgui::limit_tracking(MINMAXINFO& info, const s_window_desc& desc, const RECT& insets, float scale, const SIZE* fixed, const s_monitor_area* area) noexcept {
	if (area && desc.m_frame == window_frame::none) {
		// counts from the monitor, not from the desktop
		info.ptMaxPosition = { area->m_work.left - area->m_monitor.left, area->m_work.top - area->m_monitor.top };
		info.ptMaxSize = { area->m_work.right - area->m_work.left, area->m_work.bottom - area->m_work.top };
	}

	const LONG extra_x = insets.right - insets.left, extra_y = insets.bottom - insets.top;
	if (fixed) {
		info.ptMinTrackSize = info.ptMaxTrackSize = { fixed->cx + extra_x, fixed->cy + extra_y };
		return;
	}
	if (!desc.m_resizable)
		return;

	const SIZE least = client_pixels(desc.m_min_size, scale), most = client_pixels(desc.m_max_size, scale);
	if (least.cx)
		info.ptMinTrackSize.x = least.cx + extra_x;
	if (least.cy)
		info.ptMinTrackSize.y = least.cy + extra_y;
	if (most.cx) {
		info.ptMaxTrackSize.x = most.cx + extra_x;
		info.ptMaxSize.x = (std::min)(info.ptMaxSize.x, info.ptMaxTrackSize.x);
	}
	if (most.cy) {
		info.ptMaxTrackSize.y = most.cy + extra_y;
		info.ptMaxSize.y = (std::min)(info.ptMaxSize.y, info.ptMaxTrackSize.y);
	}
}

LRESULT fgui::hit_test(const s_hit_view& view, POINT screen) noexcept {
	if (view.m_minimized || view.m_fullscreen)
		return HTCLIENT;

	const LONG x = screen.x - view.m_client.left, y = screen.y - view.m_client.top;
	const LONG width = view.m_client.right - view.m_client.left, height = view.m_client.bottom - view.m_client.top;
	const bool inside = x >= 0 && y >= 0 && x < width && y < height;

	auto named = std::optional<window_part>();
	if (inside) {
		// whole pixels against the scaled edges, so a pixel belongs to the control that is drawn there
		const auto contains = [&view](const s_rectf& bounds, double px, double py) {
			const double scale = view.m_scale;
			return !bounds.empty() && px >= bounds.m_left * scale && px < bounds.m_right * scale && py >= bounds.m_top * scale && py < bounds.m_bottom * scale;
		};
		for (size_t i = view.m_region_count; i-- && !named;)
			if (contains(view.m_regions[i].m_bounds, x, y))
				named = view.m_regions[i].m_part;
	}

	const bool custom = view.m_frame == window_frame::custom;
	if (named == window_part::maximize_button)
		return custom && view.m_can_maximize ? HTMAXBUTTON : HTCLIENT;
	if (named == window_part::client)
		return HTCLIENT;

	// for a maximized one that is the strip left for a taskbar that hides itself
	if (custom && !inside)
		return view.m_resizable || view.m_maximized ? view.m_native : HTBORDER;
	const bool edge = custom && !view.m_maximized && y < view.m_border;
	if (edge && view.m_resizable)
		return x < view.m_border ? HTTOPLEFT : x >= width - view.m_border ? HTTOPRIGHT : HTTOP;
	return named == window_part::caption ? HTCAPTION : edge ? HTBORDER : HTCLIENT;
}

bool fgui::wakes_frames(UINT msg) noexcept {
	if ((msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) || (msg >= WM_NCMOUSEMOVE && msg <= WM_NCXBUTTONDBLCLK) || (msg >= WM_KEYFIRST && msg <= WM_KEYLAST))
		return true;

	switch (msg) {
	case WM_MOUSELEAVE:
	case WM_NCMOUSELEAVE:
	case WM_SIZE:
	case WM_MOVE:
	case WM_SHOWWINDOW:
	case WM_SETFOCUS:
	case WM_KILLFOCUS:
	case WM_ACTIVATE:
	case WM_ACTIVATEAPP:
	case WM_CLOSE:
	case WM_DPICHANGED:
	case WM_DISPLAYCHANGE:
	case WM_SETTINGCHANGE:
	case WM_THEMECHANGED:
	case WM_POWERBROADCAST:
	case WM_CAPTURECHANGED:
		return true;
	default:
		return false;
	}
}

COLORREF fgui::to_colorref(const s_color& color) noexcept {
	const auto byte = [](float v) { return static_cast<BYTE>(v * 255.f + 0.5f); };
	return RGB(byte(color.m_r), byte(color.m_g), byte(color.m_b));
}

template <typename fn>
static fn find_function(const wchar_t* library, const char* name) noexcept {
	const HMODULE module = library ? LoadLibraryExW(library, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32) : GetModuleHandleW(L"user32.dll");
	return module ? reinterpret_cast<fn>(GetProcAddress(module, name)) : nullptr;
}

UINT fgui::window_dpi_of(HWND hwnd) noexcept {
	static const auto get = find_function<UINT (WINAPI*)(HWND)>(nullptr, "GetDpiForWindow");
	const UINT dpi = get ? get(hwnd) : 0;
	return dpi ? dpi : USER_DEFAULT_SCREEN_DPI;
}

int fgui::system_metric(int index, UINT dpi) noexcept {
	static const auto get = find_function<int (WINAPI*)(int, UINT)>(nullptr, "GetSystemMetricsForDpi");
	return get ? get(index, dpi) : GetSystemMetrics(index);
}

int fgui::resize_border(UINT dpi) noexcept {
	return system_metric(SM_CYSIZEFRAME, dpi) + system_metric(SM_CXPADDEDBORDER, dpi);
}

RECT fgui::native_insets(const s_window_styles& styles, UINT dpi) noexcept {
	static const auto adjust = find_function<BOOL (WINAPI*)(RECT*, DWORD, BOOL, DWORD, UINT)>(nullptr, "AdjustWindowRectExForDpi");
	RECT insets{};
	if (!adjust || !adjust(&insets, styles.m_style, FALSE, styles.m_ex_style, dpi))
		AdjustWindowRectEx(&insets, styles.m_style, FALSE, styles.m_ex_style);
	return insets;
}

static DPI_AWARENESS_CONTEXT set_thread_awareness(DPI_AWARENESS_CONTEXT context) noexcept {
	static const auto set = find_function<DPI_AWARENESS_CONTEXT (WINAPI*)(DPI_AWARENESS_CONTEXT)>(nullptr, "SetThreadDpiAwarenessContext");
	return set ? set(context) : nullptr;
}

c_monitor_dpi::c_monitor_dpi(bool wanted) noexcept {
	if (!wanted)
		return;
	m_before = set_thread_awareness(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
	if (!m_before)
		m_before = set_thread_awareness(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE);
}

c_monitor_dpi::~c_monitor_dpi() {
	if (m_before)
		set_thread_awareness(m_before);
}

c_physical_pixels::c_physical_pixels() noexcept : m_before(set_thread_awareness(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE)) {}

c_physical_pixels::~c_physical_pixels() {
	if (m_before)
		set_thread_awareness(m_before);
}

// numbers instead of the sdk's names, an older one lacks them. a windows that does not know one refuses it
void fgui::apply_theme(HWND hwnd, const s_window_theme& theme) noexcept {
	static const auto set = find_function<HRESULT (WINAPI*)(HWND, DWORD, LPCVOID, DWORD)>(L"dwmapi.dll", "DwmSetWindowAttribute");
	if (!set)
		return;

	constexpr DWORD dark_mode = 20, corner_preference = 33, border_color = 34, caption_color = 35, text_color = 36;
	constexpr COLORREF no_color = 0xFFFFFFFE, default_color = 0xFFFFFFFF;
	const auto apply = [hwnd](DWORD attribute, auto value) { (void)set(hwnd, attribute, &value, sizeof(value)); };

	apply(dark_mode, static_cast<BOOL>(theme.m_dark));
	apply(corner_preference, static_cast<int>(theme.m_corners)); // in the order of DWM_WINDOW_CORNER_PREFERENCE
	apply(border_color, !theme.m_border ? default_color : theme.m_border->m_a == 0.f ? no_color : to_colorref(*theme.m_border));
	apply(caption_color, theme.m_caption ? to_colorref(*theme.m_caption) : default_color);
	apply(text_color, theme.m_text ? to_colorref(*theme.m_text) : default_color);
}

static bool get_attribute(HWND hwnd, DWORD attribute, void* value, DWORD size) noexcept {
	static const auto get = find_function<HRESULT (WINAPI*)(HWND, DWORD, PVOID, DWORD)>(L"dwmapi.dll", "DwmGetWindowAttribute");
	return get && SUCCEEDED(get(hwnd, attribute, value, size));
}

bool fgui::window_cloaked(HWND hwnd) noexcept {
	DWORD cloaked = 0;
	return get_attribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked)) && cloaked;
}

bool fgui::visible_bounds(HWND hwnd, RECT& bounds) noexcept {
	return get_attribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &bounds, sizeof(bounds));
}

uint8_t fgui::find_hidden_bars(const RECT& monitor) noexcept {
	static const auto send = find_function<UINT_PTR (WINAPI*)(DWORD, APPBARDATA*)>(L"shell32.dll", "SHAppBarMessage");
	APPBARDATA bar{};
	bar.cbSize = sizeof(bar);
	if (!send || !(send(ABM_GETSTATE, &bar) & ABS_AUTOHIDE))
		return 0;

	uint8_t edges = 0;
	for (const UINT edge : { ABE_LEFT, ABE_TOP, ABE_RIGHT, ABE_BOTTOM }) {
		bar.uEdge = edge;
		bar.rc = monitor;
		if (send(ABM_GETAUTOHIDEBAREX, &bar))
			edges |= static_cast<uint8_t>(1 << edge);
	}
	return edges;
}
