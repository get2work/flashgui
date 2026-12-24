#pragma once
#include <Windows.h>
#include <atomic>
#include <cstdint>
#include "input.h"

namespace fgui {
	/*
	* @brief The win32 provider: pushes one window message into `target` (mouse move, buttons, wheel, keys, WM_CHAR text,
	* a focus loss clears it). Call it from a window procedure of your own, c_win32_input does it for a host's window.
	* WM_CHAR is read as utf-16, so the window has to be a unicode one (c_win32_input converts an ansi window's itself).
	* @return true if the message was input (or a focus loss) and went into target. false for those that only reach
	* c_input::events(): the horizontal wheel, WM_DESTROY, and a lost mouse capture.
	*/
	bool win32_input_translate(c_input& target, UINT msg, WPARAM wparam, LPARAM lparam);

	/*
	* @param hwnd - the window that got the message.
	* @brief win32_input_translate for users of c_input::events(). Only with the window is the position of a wheel event its own
	* and a lost mouse capture reported.
	*/
	bool win32_input_message(c_input& target, HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);

	// subclasses a window the caller does not own (a host's), so its messages reach a c_input. The library's own window
	// is already fed by c_window
	class c_win32_input {
	public:
		explicit c_win32_input(HWND hwnd, c_input& target = input);

		// takes the subclass out like capture_input(false), without waiting for other threads
		~c_win32_input();

		c_win32_input(const c_win32_input&) = delete;
		c_win32_input& operator=(const c_win32_input&) = delete;

		/*
		* @brief Subclasses the window so its messages reach the target input.
		* @param enable - false puts the original window procedure back, then waits (up to 2 s) for calls still running in ours
		* on other threads.
		* @return enable: true if the window's input is captured. disable: true once our procedure is out of the window's chain
		* and no other thread runs it; false while a later subclass still forwards through it or a call did not return in
		* time, the code of the library must then stay loaded.
		*/
		bool capture_input(bool enable);

		/*
		* @brief Hide mouse/keyboard messages from the window. Call every frame it is wanted, it applies from the call until the
		* end of the frame after the last call. Button/key ups always pass.
		*/
		void block_input(bool mouse, bool keyboard);

		/*
		* @brief Off by default. On: while a mouse button is held the window keeps the mouse (SetCapture), so a drag goes on outside of it.
		* It is given back with the last button, on a lost focus and by capture_input(false). A window that takes the mouse itself keeps its
		* own way. Needs capture_input(true), any thread can call it.
		* Called on another thread than that of the window while the mouse is held, capture_input(false) and the destructor post
		* WM_CANCELMODE to it: DefWindowProc gives the mouse back, a window that does not pass the message on keeps it.
		* The message comes later, so it can also end a capture that the window took itself in the meantime.
		*/
		void set_mouse_capture(bool enabled) noexcept { m_capture_mouse = enabled; }

		HWND get_window() const { return m_hwnd; }

		// nonzero = the message is swallowed. runs on the window's thread, which is not the render thread for a host window
		LRESULT window_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);
	private:
		friend struct s_win32_input_access;

		// an ansi window's WM_CHAR, in the code page of its keyboard layout
		void add_ansi_char(WPARAM wparam);

		HWND m_hwnd = nullptr;
		c_input& m_input;

		std::atomic<bool> m_capture_mouse = false;
		bool m_has_mouse = false; // by m_capture_mouse and not by the host

		char m_lead_byte = 0; // first half of a dbcs character, window thread only

		// c_input::get_frame of the last block_input call, the block holds during that frame and the one after it
		std::atomic<int64_t> m_block_mouse_frame = -2;
		std::atomic<int64_t> m_block_keyboard_frame = -2;
	};
}
