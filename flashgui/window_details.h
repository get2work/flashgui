#pragma once
#include <Windows.h>
#include <array>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>

#include "window_frame.h"

namespace fgui {
	class c_window;
	struct s_custody_entry;

	struct s_icon_deleter {
		void operator()(HICON icon) const noexcept { DestroyIcon(icon); }
	};
	using owned_icon = std::unique_ptr<std::remove_pointer_t<HICON>, s_icon_deleter>;

	// what a window of the library is meant to look like and what it does now. belongs to the window's thread, except for what
	// the lock guards and the picture of the last frame. nothing is called while the lock is held
	struct s_window_details {
		s_window_desc m_desc; // as set. m_title looks into the one below
		std::string m_title;
		std::wstring m_class;
		owned_icon m_icon, m_small_icon; // from the resource
		bool m_legacy = false; // initialize(buffer_count): ignores the dpi as ever

		bool m_hook_on = false;   // between WM_CREATE and WM_DESTROY
		bool m_close_now = false; // c_window::close, nobody is asked
		int m_placing = 0;        // the library sets a size of its own, which no limit may change
		std::optional<window_mode> m_show_as; // chosen while hidden, showing it there would be too early
		bool m_fullscreen = false;
		WINDOWPLACEMENT m_before{}; // fullscreen
		UINT m_before_dpi = 0;      // its rectangle is meant for this one
		SIZE m_client{};            // the last one that was not empty
		bool m_track_client = false, m_track_frame = false; // a leave message was asked for

		SRWLOCK m_lock = SRWLOCK_INIT;
		s_window_state m_now; // its flags collect until the next frame
		std::array<s_window_region, most_window_regions> m_regions;
		size_t m_region_count = 0;
		float m_region_scale = 1.f;

		s_window_state m_state; // render thread, as of the last begin_frame
	};

	// whether a window still belongs to its c_window. a native call can run a hook or another window's handler that ends both,
	// so this looks at neither
	struct s_window_watch {
		HWND m_hwnd;
		const c_window* m_window;
		s_custody_entry* m_custody;

		bool alive() const noexcept; // window.cpp
	};

	/*
	* @brief The rest of a new window that is still hidden: size, place, icons, look.
	* @return why it cannot be used, null if it can. Look at the watch first.
	*/
	const char* set_up_window(s_window_details& details, const s_window_watch& watch);

	// reads what windows has now. flags: tell the next frame what is different
	void note_state(s_window_details& details, HWND hwnd, bool flags) noexcept;

	HMONITOR first_monitor(const s_window_desc& desc) noexcept; // where it has to be created to get the right dpi
	s_monitor_area monitor_area(HMONITOR monitor) noexcept;
}
