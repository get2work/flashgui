#pragma once
#include <memory>

#include "flashgui/renderer.h"
#include "flashgui/window.h"
#include "flashgui/input.h"
#include "flashgui/win32_input.h"

namespace fgui {

	/*
	* @brief Standalone D3D12 mode: creates the library's own window, device and swapchain.
	* @return true on success or if D3D12 is already active, false otherwise.
	*/
	bool initialize(UINT buffer_count = 4);

	/*
	* @param hwnd - a window the caller created and keeps owning, required. Its styles, position and display affinity are
	* never touched, it is not destroyed with the library.
	* @param buffer_count - swapchain buffer count.
	* @param per_pixel_alpha - true for a composition swapchain with premultiplied alpha bound through directcomposition: what
	* is not drawn shows what lies under the window. Needed for layered and WS_EX_NOREDIRECTIONBITMAP windows. false for a
	* plain hwnd swapchain like the standalone one.
	* @brief Your window mode (D3D12): the library creates the device and swapchain for the caller's window. Every frame is cleared to
	* transparent black, the client size is polled in begin_frame (WM_SIZE never reaches the library) and frames are skipped
	* while it is 0x0 or minimised. No input is read from the window: push it into fgui::input, or capture it with a
	* c_win32_input of your own.
	* @return true on success or if D3D12 is already active, false otherwise.
	*/
	bool initialize(HWND hwnd, UINT buffer_count = 4, bool per_pixel_alpha = false);

	/*
	* @brief For an external swapchain, call before ResizeBuffers to drop flashgui's references to the old buffers.
	* Frames are skipped between this call and recreate_swapchain_buffers; use the two calls as a pair.
	*/
	void release_swapchain_buffers();

	/*
	* @brief Call after a successful ResizeBuffers to read the external swapchain's actual size and format.
	* @return false if the targets could not be rebuilt or the device is lost.
	*/
	bool recreate_swapchain_buffers();

	/*
	* @brief True if the active window's HWND is valid, independent of device loss or minimization.
	*/
	bool is_window_alive();

	// true once the device was removed or reset, every frame is skipped from then on. the device is not recreated
	bool is_device_lost();

	// sync interval 1 or 0 for the library's own swapchain, on by default. tearing is used with it off when the system supports it
	// (never with per_pixel_alpha)
	void set_vsync(bool enabled);

	namespace hk {
		// window procedure of the standalone window, forwards to c_window::window_proc (which feeds fgui::input)
		extern LRESULT window_procedure(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);
	}

	extern std::unique_ptr<c_renderer> render;
	extern std::unique_ptr<c_window> window; // the window rendered into, the library's own or the host's
}
