#pragma once
#include <cstdint>
#include <memory>

#include "flashgui/handles.h"
#include "flashgui/renderer.h"
#include "flashgui/window.h"
#include "flashgui/input.h"
#include "flashgui/win32_input.h"

namespace fgui {

	enum class render_mode : uint8_t {
		none,          // not initialized
		standalone,    // the library's own window, device and swapchain
		caller_window, // the caller's window, the library's device and swapchain
		external,      // the caller's swapchain, the library submits its own work
		hosted         // the caller owns everything, the library only adds its draws
	};

	/*
	* @brief Owns one renderer and window binding. Use distinct targets and serialize lifecycle and rendering.
	* Create, pump and destroy standalone windows on their owning thread. The library never enables the
	* D3D12 debug layer; do that before the first device in the process if wanted.
	*/
	class c_context {
	public:
		explicit c_context() = default;

		/*
		* @param config - retained across shutdown; initialization fails for capacities outside 1..texture_capacity.
		* @brief Selects the logical resource limit for each renderer created on this context.
		*/
		explicit c_context(s_context_config config) : m_config(config) {}

		c_context(const c_context&) = delete;
		c_context& operator=(const c_context&) = delete;
		c_context(c_context&&) = delete;
		c_context& operator=(c_context&&) = delete;

		/*
		* @brief Input belongs to the context. Pending input and frame count survive shutdown.
		*/
		c_input& get_input() noexcept { return m_input; }

		/*
		* @brief Borrows the window until shutdown, or returns nullptr when not initialized.
		*/
		c_window* get_window() const noexcept { return m_window.get(); }

		/*
		* @brief Borrows the renderer until shutdown, or returns nullptr when not initialized.
		*/
		c_renderer* get_renderer() const noexcept { return m_render.get(); }

		/*
		* @brief Releases renderer then window. Stop input sources and check capture_input(false) first.
		* Keep the host window and external graphics objects alive through shutdown or destruction.
		*/
		void shutdown() noexcept;

	private:
		friend struct s_context_binding;
		friend struct s_hosted_access;
		s_context_config m_config{};
		c_input m_input;
		std::unique_ptr<c_window> m_window;
		std::unique_ptr<c_renderer> m_render;
	};

	/*
	* @brief Standalone D3D12 mode: creates the library's own window, device and swapchain.
	* @return true on success or if D3D12 is already active, false otherwise.
	*/
	bool initialize(UINT buffer_count = 4);
	bool initialize(c_context& context, UINT buffer_count = 4);

	/*
	* @param hwnd - a window the caller created and keeps owning, required. Its styles, position and display affinity are
	* never touched, it is not destroyed with the library.
	* @param buffer_count - swapchain buffer count.
	* @param per_pixel_alpha - true for a composition swapchain with premultiplied alpha bound through directcomposition: what
	* is not drawn shows what lies under the window. Needed for layered and WS_EX_NOREDIRECTIONBITMAP windows. false for a
	* plain hwnd swapchain like the standalone one.
	* @brief Your window mode (D3D12): the library creates the device and swapchain for the caller's window. Every frame is cleared to
	* transparent black, the client size is polled in begin_frame (WM_SIZE never reaches the library) and frames are skipped
	* while it is 0x0 or minimised. No input is read from the window: push it into context.get_input() (fgui::input
	* for the default binding), or pass that input to a c_win32_input of your own.
	* @return true on success or if D3D12 is already active, false otherwise.
	*/
	bool initialize(HWND hwnd, UINT buffer_count = 4, bool per_pixel_alpha = false);
	bool initialize(c_context& context, HWND hwnd, UINT buffer_count = 4, bool per_pixel_alpha = false);

	/*
	* @brief For an external swapchain, call before ResizeBuffers to drop flashgui's references to the old buffers.
	* Frames are skipped between this call and recreate_swapchain_buffers; use the two calls as a pair.
	*/
	void release_swapchain_buffers();
	void release_swapchain_buffers(c_context& context);

	/*
	* @brief Call after a successful ResizeBuffers to read the external swapchain's actual size and format.
	* @return false if the targets could not be rebuilt or the device is lost.
	*/
	bool recreate_swapchain_buffers();
	bool recreate_swapchain_buffers(c_context& context);

	/*
	* @brief True if the active window's HWND is valid, independent of device loss or minimization.
	*/
	bool is_window_alive();
	bool is_window_alive(const c_context& context);

	/*
	* @brief True once the device was removed or reset. Frames are then skipped; the device is not recreated.
	*/
	bool is_device_lost();
	bool is_device_lost(const c_context& context);

	/*
	* @return How the context was initialized, none before initialization and after shutdown. A stopped context and one whose
	* device was lost keep their mode.
	*/
	render_mode get_render_mode() noexcept;
	render_mode get_render_mode(const c_context& context) noexcept;

	/*
	* @param enabled - on by default. Off allows tearing where supported (never with per_pixel_alpha).
	* @brief Sets sync interval 1 or 0 for the library's own swapchain.
	*/
	void set_vsync(bool enabled);
	void set_vsync(c_context& context, bool enabled);

	extern std::unique_ptr<c_renderer> render;
	extern std::unique_ptr<c_window> window; // the window rendered into, the library's own or the host's
}
