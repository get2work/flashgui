#pragma once
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <memory>

#include "flashgui/handles.h"
#include "flashgui/renderer.h"
#include "flashgui/draw_batch.h"
#include "flashgui/window.h"
#include "flashgui/input.h"
#include "flashgui/win32_input.h"

namespace fgui {

	enum class render_mode : uint8_t {
		none,          // not initialized
		standalone,    // the library's own window, device and swapchain
		caller_window, // the caller's window, the library's device and swapchain
		external,      // the caller's swapchain, the library submits its own work
		hosted         // the caller owns the root target, recording context or list, submission and presentation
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
		* @param config - kept across shutdown and used by every initialization on this context, which fails for a value out of range.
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
		* Called by a message handler inside begin_frame, end_frame or another call of the renderer, it frees nothing yet:
		* is_window_alive turns false, and the next shutdown, initialize or the end of the context does it.
		* On another thread than the render loop's, join that thread first, c_window::close wakes it. While it has a frame open, is
		* in a call of the renderer or in wait_for_frame, this refuses: a line on std::cerr, get_renderer stays, and nothing may be
		* destroyed yet. Between two frames nobody can see whether the loop goes on, so never repeat this or get_renderer until it
		* works. The destructor does not ask at all. A frame that was left open on a thread that goes on with other work also
		* refuses, until get_renderer()->abandon_frame() ends it.
		*/
		void shutdown() noexcept;

	private:
		friend struct s_context_binding;
		friend struct s_hosted_access;
		s_context_config m_config{};
		c_input m_input;
		std::unique_ptr<c_window> m_window;
		std::unique_ptr<c_renderer> m_render;
		bool m_shutdown_asked = false; // while a call of the renderer was running
	};

	/*
	* @brief Standalone D3D12 mode: creates the library's own window, device and swapchain.
	* @return true on success or if D3D12 is already active, false otherwise. Also false while the context is stopped, and
	* over a limit, which get_retention_stats counts.
	*/
	bool initialize(UINT buffer_count = 4);
	bool initialize(c_context& context, UINT buffer_count = 4);

	/*
	* @param desc - only read during the call.
	* @brief Standalone D3D12 mode with a window of your choice. It is shown once everything else succeeded. Change it later through
	* window or context.get_window().
	* @return Like initialize(buffer_count), and false if desc contradicts itself. An active context ignores desc.
	*/
	bool initialize(const s_window_desc& desc, UINT buffer_count = 4);
	bool initialize(c_context& context, const s_window_desc& desc, UINT buffer_count = 4);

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
	* @brief True once the device was removed or reset. Frames are then skipped; the device is not recreated. A standalone
	* D3D12 context can also stop without a loss, see get_context_status.
	*/
	bool is_device_lost();
	bool is_device_lost(const c_context& context);

	/*
	* @brief Never waits and never asks the device. Call it on the thread that renders.
	*/
	s_context_status get_context_status() noexcept;
	s_context_status get_context_status(const c_context& context) noexcept;

	/*
	* @brief Brings a stopped standalone D3D12 context back once the gpu has finished what was queued. Never waits for it. Call it
	* after end_frame on the thread that called initialize, until it returns true, the state is terminal or you do not want to
	* wait any longer: a gpu that never finishes keeps it false for good. Go on calling begin_frame and end_frame meanwhile,
	* and sleep a little: nothing is presented then, so nothing slows the loop down.
	* Images, fonts and handles stay valid, only an upload that was interrupted is lost. A closed window stays closed.
	* Shutting down before it returned true keeps the memory until a later initialize can free it, possibly until exit.
	* @return true if the context is healthy, also when it was before. Always false inside an open frame, and for standalone
	* D3D12 on another thread, which the debug output reports once. No other mode comes back, there it only tells whether
	* the context is healthy.
	*/
	bool try_recover() noexcept;
	bool try_recover(c_context& context) noexcept;

	/*
	* @brief For every context of this library copy, from any thread.
	*/
	s_retention_stats get_retention_stats() noexcept;

	/*
	* @param bytes - 1 GiB by default.
	* @brief New D3D12 memory of standalone and hosted contexts is refused while retained ones hold this much or more. Not
	* a ceiling: retention always succeeds, and shutdown and try_recover are never refused. Existing frames go on, but draws
	* that need a larger instance buffer can be missing. From any thread.
	* @return false for 0. A lower value frees nothing.
	*/
	bool set_retention_limit(uint64_t bytes) noexcept;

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

	/*
	* @param fps - 0 for no limit, which is the default, or 0.1 to 10000. With vsync the lower one wins. Below 10 a message such
	* as a moving mouse brings the next frame after 0.1 s.
	* @brief s_frame_pacing::m_max_fps, the rest of the pacing stays. After initialize, like set_vsync.
	* @return false for another value or without a renderer.
	*/
	bool set_max_fps(float fps) noexcept;
	bool set_max_fps(c_context& context, float fps) noexcept;

	/*
	* @param contexts - all windows this thread draws, null and closed ones are left out.
	* @brief For frame_wait::manual, before the message loop: returns when one of them is due, a message for this thread arrived or wake
	* was called. Then handle the messages and draw those whose time_to_next_frame is 0. Without any window or limit left it returns at once.
	*/
	void wait_for_frame(c_context* const* contexts, size_t count) noexcept;
	void wait_for_frame(std::initializer_list<c_context*> contexts) noexcept;
	void wait_for_frame() noexcept; // the global one

	extern std::unique_ptr<c_renderer> render;
	extern std::unique_ptr<c_window> window; // the window rendered into, the library's own or the host's
}
