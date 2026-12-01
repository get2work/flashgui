#pragma once
#include <Windows.h>
#include <atomic>
#include "vec2.h"

namespace fgui {
	class c_window {
	public:
		c_window(bool create_window = true,
			DWORD pid = GetCurrentProcessId(),
			HINSTANCE module_handle = GetModuleHandleA(nullptr),
			HWND in_hwnd = nullptr);
		~c_window();

		c_window(const c_window&) = delete;
		c_window& operator=(const c_window&) = delete;

		bool needs_resize() const { return m_needs_resize; }
		void resize_complete() { m_needs_resize = false; }
		bool minimized() const; // width/height keep the last non-zero size meanwhile
		HINSTANCE get_instance() const { return m_hinstance; }
		DWORD get_pid() const { return m_pid; }

		HWND handle = nullptr;
		UINT width = 800;
		UINT height = 600;

		vec2i get_size() const {
			return vec2i(static_cast<int>(width), static_cast<int>(height));
		}

		void set_size(UINT new_width, UINT new_height) {
			width = new_width;
			height = new_height;
		}

		// standalone: whether the window's mouse/keyboard messages reach fgui::input, on by default. off for a source of your own
		void set_window_input(bool enabled) { m_window_input = enabled; }

		// the standalone window's procedure, hk::window_procedure forwards to it. nonzero = the message is consumed
		LRESULT window_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);
	private:
		friend class c_renderer;
		DWORD m_pid = 0;
		HINSTANCE m_hinstance = nullptr;
		bool m_needs_resize = false;
		bool m_owns_window = false;

		std::atomic<bool> m_minimized = false;
		std::atomic<bool> m_window_input = true;
	};
}
