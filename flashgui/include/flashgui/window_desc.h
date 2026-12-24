#pragma once
#include <Windows.h>
#include <cstdint>
#include <optional>
#include <string_view>

#include "drawing.h"
#include "vec2.h"

// what a window of the library looks like and how it behaves. s_pointf is in window units, vec2i in screen pixels
namespace fgui {
	enum class window_mode : uint8_t { normal, minimized, maximized };

	enum class window_frame : uint8_t {
		system, // title bar and borders of windows
		custom, // the program draws the title bar, see c_window::set_regions. shadow, snapping and resizing stay native
		none    // the client area is all there is. no shadow, no snapping, no resizing by the user
	};

	enum class window_taskbar : uint8_t {
		automatic, // as windows does it: a button unless the window has an owner
		show,
		hide       // not in alt + tab either, and a system title bar gets the small one of a tool window
	};

	enum class window_dpi : uint8_t {
		inherit,    // whatever the program chose, in its manifest or with SetProcessDpiAwarenessContext
		per_monitor // switches the calling thread to per monitor (v2) and leaves it there, the process stays as it is
	};

	// windows 11, without effect before
	enum class window_corners : uint8_t { automatic, square, round, round_small };

	enum window_button : uint8_t {
		window_button_minimize = 1,
		window_button_maximize = 2,
		window_button_close = 4, // without it alt + f4 is off too
		window_button_all = 7
	};

	struct s_window_theme {
		bool m_dark = false; // title bar and system menu. documented for windows 11, late windows 10 builds take it too

		// windows 11. alpha counts for the border only: 0 draws none. empty: the colors of windows
		std::optional<s_color> m_caption{};
		std::optional<s_color> m_text{};
		std::optional<s_color> m_border{};
		window_corners m_corners = window_corners::automatic;

		s_window_theme() noexcept {}
	};

	enum class window_part : uint8_t {
		client,         // an ordinary control in the title bar, also where the upper edge would resize
		caption,        // drags, snaps, maximizes with a double click, right click for the system menu
		maximize_button // a control like any other, but windows 11 shows the snap layouts over it
	};

	struct s_window_region {
		s_rectf m_bounds{};
		window_part m_part = window_part::client;
	};

	struct s_window_message {
		HWND m_hwnd = nullptr;
		UINT m_message = 0;
		WPARAM m_wparam = 0;
		LPARAM m_lparam = 0;
	};

	/*
	* @brief A window for initialize and initialize_dx11 to create. Sizes are those of the client area in window units: 1/96 inch
	* with m_scale_with_dpi, else pixels. What contradicts itself makes the initialization fail before anything is created.
	*/
	struct s_window_desc {
		std::string_view m_title = "FlashGUI"; // utf-8, copied

		// yours, keep them until they are replaced or the window is gone. an empty small one is made from the large one
		HICON m_icon = nullptr;
		HICON m_small_icon = nullptr;
		uint16_t m_icon_resource = 0; // without m_icon: loaded from m_icon_module in both sizes and freed by the library
		HMODULE m_icon_module = nullptr; // null: the program

		s_pointf m_size{ 800.f, 600.f }; // a resizable window is made to fit the monitor
		s_pointf m_min_size{};           // per axis, 0: the limit of windows
		s_pointf m_max_size{};
		std::optional<vec2i> m_position{}; // of the client area. moved onto the nearest monitor if it lies on none
		bool m_center = false;             // without m_position. otherwise windows picks the place
		HMONITOR m_monitor = nullptr;      // without m_position: center on this one. null: that of the owner, else the primary one

		window_frame m_frame = window_frame::system;
		bool m_resizable = true; // by the user
		uint8_t m_buttons = window_button_all; // window_button bits. for a custom frame: what system menu and keyboard may do
		window_mode m_mode = window_mode::normal;
		bool m_fullscreen = false; // borderless, on the monitor where the window would be. leaving it goes back to all of the above
		bool m_visible = true;     // false: call set_visible later, for example before the end_frame of the first frame
		bool m_activate = true;    // take the focus when it is shown first

		HWND m_owner = nullptr;  // stay above this window, and minimize and close with it. same thread
		HWND m_parent = nullptr; // a child in its client area, same thread. needs window_frame::none, positions count from its client area
		window_taskbar m_taskbar = window_taskbar::automatic;
		bool m_topmost = false;
		bool m_accepts_focus = true; // false: a click does not activate it

		// opacity below 1 and click-through need m_transparent: for an ordinary swapchain in such a window nothing is documented, and
		// it is reported to fail on both apis
		float m_opacity = 1.f;       // of the whole window, 0 to 1. at 0 the mouse goes through as well
		bool m_transparent = false;  // what is not drawn shows what lies under the window. never tears
		bool m_click_through = false; // the mouse goes to what lies under it. no mouse message arrives then
		s_window_theme m_theme{};

		// what the user's close asks for is up to you: s_window_state::m_close_requested, then c_window::close. otherwise it closes.
		// not for the end of the session: windows then ends the program without a close request. see m_on_message
		bool m_ask_before_close = false;

		window_dpi m_dpi = window_dpi::inherit;
		bool m_scale_with_dpi = true; // sizes follow the monitor and the renderer starts with use_window_dpi. false: all in pixels

		/*
		* @param result - what the window answers if you return true. The library then does not see the message, so leave WM_SIZE and
		* WM_WINDOWPOSCHANGED to it, or the picture keeps its old size.
		* @brief For what is missing here. Called on the window's thread before the library, from WM_CREATE to WM_DESTROY. Must not
		* throw. May destroy the window, better with c_window::close, or shut the context down. Windows can call it inside
		* begin_frame and end_frame too: there c_context::shutdown only takes note, and render.reset() is not allowed.
		* WM_QUERYENDSESSION and WM_ENDSESSION arrive only here: save when the second one comes with a wparam that is not 0, the
		* program can be ended as soon as it is answered.
		*/
		bool (*m_on_message)(const s_window_message& message, LRESULT& result, void* user) = nullptr;
		void* m_user = nullptr;

		UINT m_class_style = CS_HREDRAW | CS_VREDRAW;
		// added to what the fields above give. the library neither checks nor keeps track of them. leave WS_EX_LAYERED and
		// WS_EX_NOREDIRECTIONBITMAP to m_transparent, without it nothing may be visible
		DWORD m_extra_style = 0;
		DWORD m_extra_ex_style = 0;

		// too many fields to tell apart by position
		s_window_desc() noexcept {}
	};

	/*
	* @brief The window as of the last begin_frame, like s_input_state. Right after the initialization it is filled already.
	*/
	struct s_window_state {
		window_mode m_mode = window_mode::normal;
		bool m_fullscreen = false;
		bool m_visible = false;
		bool m_focused = false;
		bool m_covered = false; // nobody can see it. only known while s_frame_pacing::m_covered_fps is not 0
		vec2i m_position;       // client area, screen pixels
		vec2i m_size;           // client area, pixels. the last one that was not empty
		float m_scale = 1.f;    // pixels per 1/96 inch on its monitor

		// true for one frame
		bool m_mode_changed = false; // also m_fullscreen and m_visible
		bool m_focus_changed = false;
		bool m_moved = false;
		bool m_resized = false;
		bool m_scale_changed = false;
		bool m_close_requested = false; // with m_ask_before_close
	};
}
