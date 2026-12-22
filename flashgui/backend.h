#pragma once
#include <cstdint>

#include "frame_stats.h"
#include "include/flashgui/draw_list.h"
#include "include/flashgui/handles.h"

namespace fgui {

	enum class render_mode : uint8_t; // flashgui.h

	enum class frame_recording : uint8_t {
		skipped, recording, closed, discarded, end_failed, abandon_failed, allocator_reset_failed, list_reset_failed
	};
	enum class frame_present : uint8_t { not_attempted, external, presented, other_status, failed };

	struct s_frame_result {
		frame_recording m_recording = frame_recording::skipped;
		frame_present m_present = frame_present::not_attempted;
		bool m_issued = false;
		int32_t m_finish_error = 0;
		int32_t m_signal_error = 0;
		int32_t m_present_hr = 0;
		bool m_quarantined = false;
		uint64_t m_attempt = 0;
		uint32_t m_slot = UINT32_MAX;
		int32_t m_reset_error = 0;

		bool terminal() const noexcept { return m_quarantined; }
	};

	// what c_renderer needs from a graphics api
	class c_backend {
	public:
		virtual ~c_backend() = default;

		// starts recording a frame into the current back buffer. the frame is skipped (submit and end_frame do nothing)
		// while the target is 0x0, minimised, between release_resources and resize, or after the device was lost.
		// a frame that was begun but never ended is closed unexecuted first
		virtual void begin_frame() = 0;

		/*
		* @param list - this frame's instances and commands, read only during the call.
		* @brief Uploads the instance stream once and replays the commands in order, binding the white texture for texture 0
		* and a transparent one for destroyed or unknown textures.
		*/
		virtual void submit(const s_draw_list& list) = 0;

		// finishes the frame, presents it when the backend owns the swapchain
		virtual void end_frame() = 0;

		// closes a frame that was begun but never ended without drawing it and drops its back buffer, so the owner of an
		// external swapchain can resize it at once. call it when an exception skipped end_frame, begin_frame and
		// release_resources do it on their own
		virtual void abandon_frame() = 0;

		// the owner of an external swapchain presented it
		virtual void post_present() = 0;

		/*
		* @param width, height - texture size in pixels.
		* @param rgba_pixels - width * height tightly packed rgba8 pixels.
		* @brief Safe to call mid-frame, the upload does not go through the frame's command list.
		* @return the texture handle, 0 on failure.
		*/
		virtual texture_handle create_texture(uint32_t width, uint32_t height, const uint8_t* rgba_pixels) = 0;

		// waits until the gpu no longer reads the texture, then frees it and its handle
		virtual void destroy_texture(texture_handle texture) = 0;

		// how many textures destroy_texture has freed so far, a change means a create_texture that failed may succeed now
		virtual uint32_t texture_free_count() const = 0;

		// abandons an open frame, waits for the gpu and drops every reference to the swapchain buffers, call before the
		// swapchain gets resized
		virtual void release_resources() = 0;

		/*
		* @param width, height - new size when the backend owns the swapchain, 0 = the window's client size.
		* @brief Recreates the size dependent resources from the swapchain's real description (size, format, buffer count),
		* resizing the swapchain first when the backend owns it. An external swapchain was already resized by its owner.
		*/
		virtual void resize(uint32_t width, uint32_t height) = 0;

		// a fresh signal on the queue, then waits for it
		virtual void wait_for_gpu() = 0;

		// waits for all submitted work and frees the textures, the renderer calls it before destroying the backend
		virtual void shutdown() = 0;

		// true when a dll's statics are destroyed at process exit and the backend may not make a native call. nothing else may
		// be called on it then, its owner gives it up without destroying it
		virtual bool process_exiting() const noexcept { return false; }

		// render target size in pixels
		virtual uint32_t get_width() const = 0;
		virtual uint32_t get_height() const = 0;

		// the device was removed or reset, every frame call is a no-op from then on
		virtual bool is_device_lost() const = 0;

		// only applies when the backend presents
		virtual void set_vsync(bool enabled) = 0;

		// render thread only, copy before the next mutation. issue is not gpu completion
		const s_frame_result& frame_result() const noexcept { return m_frame_result; }
		const s_frame_result& last_finish_failure() const noexcept { return m_last_finish_failure; }

		// set once by whoever creates the backend
		render_mode mode() const noexcept { return m_mode; }
		void set_mode(render_mode mode) noexcept { m_mode = mode; }

		// no frame is drawn any more, only a new context helps
		bool stopped() const noexcept { return m_stopped || m_frame_result.terminal(); }

		// false once no upload can succeed any more, so nothing has to be prepared for one
		bool accepts_uploads() const noexcept { return !m_uploads_stopped; }

	protected:
		s_frame_result m_frame_result{};
		s_frame_result m_last_finish_failure{};

		// set by contained d3d12 contexts only, every other one keeps going after what does not lose the device
		bool m_stopped = false;
		bool m_uploads_stopped = false;

		// borrowed only for the active renderer frame, including deferred texture releases
		s_frame_stats* frame_stats() noexcept { return m_stats_active ? &m_stats : nullptr; }

	private:
		friend class c_renderer;

		render_mode m_mode{}; // none

		void begin_stats() noexcept;
		void begin_record_stats() noexcept;
		void end_record_stats(const s_draw_list& list) noexcept;
		void end_submit_stats() noexcept;
		void end_stats(bool abandoned) noexcept;

		bool m_stats_enabled = false;
		bool m_stats_active = false;
		uint64_t m_stats_frame_id = 0;
		std::chrono::steady_clock::time_point m_stats_start{};
		std::chrono::steady_clock::time_point m_phase_start{};
		s_frame_stats m_stats{};
		s_frame_stats m_last_stats{};
	};
}
