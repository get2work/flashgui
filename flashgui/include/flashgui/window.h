#pragma once
#include <Windows.h>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <string_view>
#include "vec2.h"
#include "window_desc.h"

namespace fgui {
	class c_input;
	class c_dx12_backend;
	class c_frame_pacer;
	struct s_custody_entry;
	struct s_window_details;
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

		/*
		* @brief On the window thread, before begin_frame. Checks now, independent of pacing and state().
		* @return True if closed, hidden, minimized, cloaked, off all monitors, empty or fully covered by opaque windows.
		* Partial or uncertain coverage counts as visible.
		*/
		bool covered_now() const noexcept;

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

		// a window that the library created, however it was initialized -----------------------------------------------------
		// call these on the thread that initialized, inside or outside of a frame. false: another thread, a window that is not the
		// library's or closed, a value out of range, or windows refused. then nothing changed. the units are those of s_window_desc

		/*
		* @return As of the last begin_frame, read it on the render thread. Stays at its defaults for a window of yours.
		*/
		const s_window_state& state() const noexcept;

		/*
		* @return What is in force now, with m_mode, m_fullscreen, and the size and position of the window when it is neither
		* maximized nor fullscreen: keep them to open it in the same place next time. m_title is valid until the next set_title. Defaults for a
		* window of yours and on another thread.
		*/
		s_window_desc desc() const;

		bool set_title(std::string_view title);
		bool set_icon(HICON icon, HICON small_icon = nullptr); // null: the default icon

		/*
		* @brief Kept within the limits. While maximized or fullscreen it is the size to come back to. set_size is something else:
		* it only changes what width and height say.
		*/
		bool set_client_size(s_pointf size);
		bool set_position(vec2i position); // of the client area, in screen pixels
		bool center(); // on its monitor
		bool set_size_limits(s_pointf least, s_pointf most);

		bool set_frame(window_frame frame);
		bool set_resizable(bool enabled);
		bool set_buttons(uint8_t buttons); // window_button bits
		bool set_theme(const s_window_theme& theme); // true also where this windows has no such color or corner

		bool set_mode(window_mode mode); // leaves fullscreen, unless it is minimized
		bool set_fullscreen(bool enabled); // off: back to where it was, maximized too
		bool set_visible(bool visible, bool activate = true);
		bool bring_to_front(); // windows may only let the taskbar button flash

		bool set_topmost(bool enabled);
		bool set_opacity(float opacity);         // both only for a window with m_transparent, which is decided at creation
		bool set_click_through(bool enabled);

		/*
		* @param regions - copied, at most 32. A later one lies above an earlier one.
		* @param scale - pixels per unit of the bounds: render->dpi_scale() for what was drawn with descriptors or the ui, 1 for pixels.
		* @brief The title bar of a custom frame, or where a window without a frame can be dragged. Applies until the next call, so call it
		* in every frame that moves something, from the render thread. What no region names is client area, and with a custom frame its
		* upper edge resizes. The mouse reaches your input as anywhere else, only presses on a caption belong to windows.
		* @return false for more than 32 or a scale that is not positive, the old ones stay.
		*/
		bool set_regions(const s_window_region* regions, size_t count, float scale);
		bool set_regions(std::initializer_list<s_window_region> regions, float scale) { return set_regions(regions.begin(), regions.size(), scale); }

		/*
		* @brief At the mouse pointer, for an icon in a title bar of your own. Returns when it is closed again, so call it after end_frame.
		*/
		bool show_system_menu();

		/*
		* @brief Closes without asking, like the user does without m_ask_before_close. An open frame is dropped.
		*/
		bool close();
		bool set_ask_before_close(bool enabled);
	private:
		friend class c_renderer;
		friend class c_dx12_backend;
		friend struct s_context_binding;
		friend struct s_window_record;
		friend LRESULT CALLBACK hk::window_procedure(HWND, UINT, WPARAM, LPARAM);

		// custody accounts for the window and what the gpu may still present to it, nullptr outside the standalone dx12 mode
		// desc is null for a borrowed window and for the fixed one of initialize(buffer_count)
		c_window(bool create_window, DWORD pid, HINSTANCE module_handle, HWND in_hwnd, c_input& target, s_custody_entry* custody, const s_window_desc* desc = nullptr);

		void activate(bool legacy) noexcept;
		void detach() noexcept;

		// true: result is the whole answer, and the window can be gone. else window_proc comes next
		bool handle_message(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam, LRESULT& result);
		bool handle_frame_message(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam, LRESULT& result); // without the title bar of windows
		void push_mouse(HWND hwnd, UINT msg, WPARAM wparam, POINT client);
		void attach_pacer(const std::shared_ptr<c_frame_pacer>& pacer) noexcept;
		void publish_state(bool covered) noexcept; // begin_frame
		void show_first() noexcept;
		void end_hook() noexcept; // when WM_DESTROY will not reach it
		void destroy_own() noexcept; // a d3d11 one, custody destroys its own

		c_input& m_input;
		c_window* m_next_binding = nullptr;
		DWORD m_pump_thread = 0;
		bool m_legacy = false;
		bool m_closing = false;
		uint8_t m_custody_slot = 0; // in padding, so the size stays what consumers were built with. 0 = no custody
		DWORD m_pid = 0;
		HINSTANCE m_hinstance = nullptr;
		std::atomic<bool> m_needs_resize = false; // set after the size and cleared before it is read, so the last one is never lost
		bool m_owns_window = false;

		std::atomic<bool> m_minimized = false;
		std::atomic<bool> m_window_input = true;
		std::atomic<uint16_t> m_cursor = 0; // in padding like m_custody_slot. 0 = never set, 32512 = IDC_ARROW

		std::unique_ptr<s_window_details> m_details; // null for a borrowed window
		std::shared_ptr<c_frame_pacer> m_pacer;      // that of its renderer, window_proc wakes it
	};
}
