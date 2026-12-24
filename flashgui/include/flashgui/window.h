#pragma once
#include <Windows.h>
#include <atomic>
#include <cstdint>
#include "vec2.h"

namespace fgui {
	class c_input;
	class c_dx12_backend;
	struct s_custody_entry;
	struct s_window_record;

	namespace hk {
		LRESULT CALLBACK window_procedure(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);
	}

	class c_window {
	public:
		c_window(bool create_window = true,
			DWORD pid = GetCurrentProcessId(),
			HINSTANCE module_handle = GetModuleHandleA(nullptr),
			HWND in_hwnd = nullptr);

		/*
		* @param target - borrowed for the lifetime of this window; the shorter overload uses fgui::input.
		* @brief Creates a standalone window with its own input destination, or borrows a host HWND without subclassing it.
		*/
		c_window(bool create_window, DWORD pid, HINSTANCE module_handle, HWND in_hwnd, c_input& target);
		~c_window();

		c_window(const c_window&) = delete;
		c_window& operator=(const c_window&) = delete;

		bool needs_resize() const { return m_needs_resize; }
		void resize_complete() { m_needs_resize = false; }
		bool minimized() const; // width/height keep the last non-zero size meanwhile
		HINSTANCE get_instance() const { return m_hinstance; }
		DWORD get_pid() const { return m_pid; }

		/*
		* @param id - a system cursor such as IDC_IBEAM, or MAKEINTRESOURCEW(32513) without UNICODE. Null or a name gives the default.
		* @brief Cursor over the client area of a standalone window, the arrow by default. From any thread, shown with the next
		* mouse movement, while a button is held also outside the window. A borrowed window ignores it, its owner answers
		* WM_SETCURSOR.
		*/
		void set_cursor(LPCWSTR id) noexcept { m_cursor = id && IS_INTRESOURCE(id) ? static_cast<uint16_t>(reinterpret_cast<uintptr_t>(id)) : uint16_t(32512); }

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

		// standalone: whether the window's mouse/keyboard messages reach its input target, on by default. off for a source of your own
		void set_window_input(bool enabled);

		// the standalone window's procedure, hk::window_procedure forwards to it. nonzero = the message is consumed
		LRESULT window_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);
	private:
		friend class c_renderer;
		friend class c_dx12_backend;
		friend struct s_context_binding;
		friend struct s_window_record;
		friend LRESULT CALLBACK hk::window_procedure(HWND, UINT, WPARAM, LPARAM);

		// custody accounts for the window and what the gpu may still present to it, nullptr outside the standalone dx12 mode
		c_window(bool create_window, DWORD pid, HINSTANCE module_handle, HWND in_hwnd, c_input& target, s_custody_entry* custody);

		void activate(bool legacy) noexcept;
		void detach() noexcept;

		c_input& m_input;
		c_window* m_next_binding = nullptr;
		DWORD m_pump_thread = 0;
		bool m_legacy = false;
		bool m_closing = false;
		uint8_t m_custody_slot = 0; // in padding, so the size stays what consumers were built with. 0 = no custody
		DWORD m_pid = 0;
		HINSTANCE m_hinstance = nullptr;
		bool m_needs_resize = false;
		bool m_owns_window = false;

		std::atomic<bool> m_minimized = false;
		std::atomic<bool> m_window_input = true;
		std::atomic<uint16_t> m_cursor = 0; // in padding like m_custody_slot. 0 = never set, 32512 = IDC_ARROW
	};
}
