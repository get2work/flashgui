#pragma once
#include <Windows.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "include/flashgui/window_desc.h"

namespace fgui {
	// the rules of a window of the library. numbers in, numbers out, none of them has or needs a window

	constexpr int most_client_pixels = 16384;
	constexpr size_t most_window_regions = 32;

	// nothing for text that is not utf-8
	std::optional<std::wstring> widen_utf8(std::string_view text);

	bool valid_client_size(s_pointf size, float scale) noexcept;
	bool valid_size_limits(s_pointf least, s_pointf most, float scale) noexcept;
	bool valid_opacity(float opacity) noexcept;
	bool valid_theme(const s_window_theme& theme) noexcept;

	/*
	* @brief Everything that can be told before windows is asked for anything.
	* @return why it cannot be created, null if it can.
	*/
	const char* window_desc_error(const s_window_desc& desc);

	struct s_window_styles {
		DWORD m_style = 0;
		DWORD m_ex_style = 0;
	};
	s_window_styles window_styles(const s_window_desc& desc, bool fullscreen) noexcept;

	// opacity and click-through are properties of a layered window
	bool needs_layer(const s_window_desc& desc) noexcept;

	/*
	* @param native - AdjustWindowRectExForDpi of an empty rectangle.
	* @return how far the window reaches beyond its client area, left and top negative.
	*/
	RECT frame_insets(const s_window_desc& desc, bool fullscreen, const RECT& native) noexcept;

	SIZE client_pixels(s_pointf size, float scale) noexcept;
	SIZE limit_client(SIZE client, const s_window_desc& desc, float scale) noexcept; // a fixed size has no limits
	SIZE rescale_client(SIZE client, UINT from, UINT to, bool scales) noexcept;

	// a whole window that is neither maximized nor fullscreen, on another dpi. its client area stays at its place
	RECT rescale_outer(const RECT& outer, const s_window_desc& desc, UINT from, UINT to) noexcept;

	RECT grow(const RECT& client, const RECT& insets) noexcept;
	RECT shrink(const RECT& outer, const RECT& insets) noexcept;
	RECT fit_into(const RECT& outer, const RECT& area) noexcept;   // no larger than the area, the place stays
	RECT move_onto(const RECT& outer, const RECT& area) noexcept;  // the size stays, one that is too large begins at its upper left
	RECT center_on(const RECT& outer, const RECT& area) noexcept;

	struct s_monitor_area {
		RECT m_monitor{};
		RECT m_work{};
	};
	// WINDOWPLACEMENT counts from the work area, except for tool windows
	RECT from_workspace(const RECT& placed, const s_monitor_area& area) noexcept;
	RECT to_workspace(const RECT& screen, const s_monitor_area& area) noexcept;

	/*
	* @param window - what WM_NCCALCSIZE proposes for the whole window.
	* @param native - what DefWindowProcW makes of it.
	* @param border - the sizing border at the window's dpi: a maximized window reaches beyond the monitor by that.
	* @param hidden_bars - 1 << ABE_* for every edge with a bar that hides itself. it needs two pixels to be opened again.
	*/
	RECT custom_client_rect(const RECT& window, const RECT& native, bool maximized, int border, uint8_t hidden_bars) noexcept;

	/*
	* @param fixed - the client area that has to stay, for a custom frame that keeps its sizing border.
	* @param area - of its monitor, without a frame only: maximized it would cover the taskbar.
	*/
	void limit_tracking(MINMAXINFO& info, const s_window_desc& desc, const RECT& insets, float scale, const SIZE* fixed, const s_monitor_area* area) noexcept;

	struct s_hit_view {
		RECT m_client{}; // screen pixels
		window_frame m_frame = window_frame::custom;
		bool m_resizable = true;
		bool m_can_maximize = true;
		bool m_minimized = false;
		bool m_maximized = false;
		bool m_fullscreen = false;
		int m_border = 0;             // sizing border in pixels
		LRESULT m_native = HTCLIENT;  // what DefWindowProcW says
		const s_window_region* m_regions = nullptr;
		size_t m_region_count = 0;
		float m_scale = 1.f; // pixels per unit of the regions
	};
	LRESULT hit_test(const s_hit_view& view, POINT screen) noexcept;

	// input and everything else after which a ui may look different
	bool wakes_frames(UINT msg) noexcept;

	COLORREF to_colorref(const s_color& color) noexcept;

	// windows calls that the first windows 10 or its import libraries lack. each has an answer for a windows without it -------

	UINT window_dpi_of(HWND hwnd) noexcept;
	int system_metric(int index, UINT dpi) noexcept;
	int resize_border(UINT dpi) noexcept;
	RECT native_insets(const s_window_styles& styles, UINT dpi) noexcept;

	// coordinates of all windows without the scaling that windows adds for programs that do not know it, on this thread
	class c_physical_pixels {
	public:
		c_physical_pixels() noexcept;
		~c_physical_pixels();
		c_physical_pixels(const c_physical_pixels&) = delete;
		c_physical_pixels& operator=(const c_physical_pixels&) = delete;

	private:
		DPI_AWARENESS_CONTEXT m_before = nullptr;
	};

	// window_dpi: this thread from now on, or until a setup that failed
	class c_monitor_dpi {
	public:
		explicit c_monitor_dpi(bool wanted) noexcept;
		~c_monitor_dpi();
		c_monitor_dpi(const c_monitor_dpi&) = delete;
		c_monitor_dpi& operator=(const c_monitor_dpi&) = delete;
		void keep() noexcept { m_before = nullptr; }

	private:
		DPI_AWARENESS_CONTEXT m_before = nullptr;
	};

	void apply_theme(HWND hwnd, const s_window_theme& theme) noexcept;
	bool window_cloaked(HWND hwnd) noexcept;
	bool visible_bounds(HWND hwnd, RECT& bounds) noexcept; // physical pixels, without the shadow
	uint8_t find_hidden_bars(const RECT& monitor) noexcept; // asks the shell, which can let other messages in
}
