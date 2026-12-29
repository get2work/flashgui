#pragma once
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <stdexcept>
#include <utility>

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

	// whether d3d12 documents this removal reason. any other one does not prove that the device stopped, see loss_confirmed
	bool removal_documented(int32_t reason) noexcept;

	// when new buffers that could not be had are asked for again, both backends. milliseconds of GetTickCount64
	class c_resize_retry {
	public:
		// true also while nothing has failed, and at once for another size
		bool due(uint32_t width, uint32_t height, uint64_t now) const noexcept {
			return !m_delay || width != m_width || height != m_height || now >= m_at;
		}

		void failed(uint32_t width, uint32_t height, uint64_t now) noexcept {
			m_delay = m_delay && width == m_width && height == m_height ? (std::min)(m_delay * 2, 1000u) : 50u;
			m_width = width;
			m_height = height;
			m_at = now + m_delay;
		}

		void done() noexcept { m_delay = 0; }
		bool failing() const noexcept { return m_delay != 0; }
		uint64_t left(uint64_t now) const noexcept { return m_delay && m_at > now ? m_at - now : 0; }

	private:
		uint32_t m_width = 0, m_height = 0;
		uint32_t m_delay = 0;
		uint64_t m_at = 0;
	};

	// what one outermost call may still wait for the gpu. lives on that call's stack, because the window and the backend can be
	// gone before it ends. whatever it calls finds it through the slot
	class c_wait_budget {
	public:
		c_wait_budget() noexcept = default; // no limit, and nothing finds it

		// does nothing if one is open in the slot
		c_wait_budget(c_wait_budget*& slot, uint32_t milliseconds) noexcept : m_left(std::chrono::milliseconds(milliseconds)) {
			if (slot)
				return;
			m_slot = &slot;
			slot = this;
		}
		~c_wait_budget() { close(); }
		c_wait_budget(const c_wait_budget&) = delete;
		c_wait_budget& operator=(const c_wait_budget&) = delete;

		uint32_t left() const noexcept {
			return static_cast<uint32_t>(std::chrono::ceil<std::chrono::milliseconds>(m_left).count());
		}

		// windows stops a wait's timeout while a debugger holds the process, the clock goes on. a wait that was delivered long
		// after its limit was held, and costs nothing. a little later is an ordinary wake, timer ticks are up to 16 ms apart
		void charge(std::chrono::nanoseconds elapsed, bool delivered) noexcept {
			constexpr std::chrono::milliseconds late_wake(50);
			if (!delivered)
				m_left = {};
			else if (elapsed <= std::chrono::milliseconds(left()) + late_wake)
				m_left -= (std::min)(m_left, elapsed);
		}

		// before the slot can belong to someone else
		void close() noexcept {
			if (m_slot)
				*std::exchange(m_slot, nullptr) = nullptr;
		}

	private:
		c_wait_budget** m_slot = nullptr;
		std::chrono::nanoseconds m_left{};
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

		// hosted only. clear the target even for an empty producer, then replay root with the target available for sampling
		virtual texture_handle create_target(uint32_t, uint32_t) { return 0; }
		virtual bool accepts_target() const noexcept { return false; }
		virtual void submit_target(texture_handle, const s_draw_list&, const s_draw_list&) {
			throw std::logic_error("Backend does not support managed targets");
		}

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

		// retires the texture or target after its last use; hosted backends never wait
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

		// for a call that can wait more than once: keep the result until it returns, then all its waits share one limit. only a
		// contained d3d12 context has one
		virtual c_wait_budget share_waits() noexcept { return {}; }

		// a fresh signal on the queue, then waits for it
		virtual void wait_for_gpu() = 0;

		// waits for all submitted work and frees the textures, the renderer calls it before destroying the backend
		virtual void shutdown() = 0;

		// true when a dll's statics are destroyed at process exit and the backend may not make a native call. nothing else may
		// be called on it then, its owner gives it up without destroying it
		virtual bool process_exiting() const noexcept { return false; }

		// true once the window was destroyed before the renderer, which the globals allow. nobody may touch it then. only a
		// contained d3d12 context knows
		virtual bool window_gone() const noexcept { return false; }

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

		// no frame is drawn any more, unless recover can still bring the context back
		bool stopped() const noexcept { return m_stopped || m_frame_result.terminal(); }

		/*
		* @brief Outside an open frame only. Never waits for the gpu. Brings back what can come back.
		* @return whether the context is healthy.
		*/
		virtual bool recover() noexcept { return !stopped() && !is_device_lost(); }

		// asks nothing outside this object, a program may call it in every frame
		virtual s_context_status status() const noexcept {
			s_context_status result;
			result.m_failure = is_device_lost() ? context_failure::device_lost : stopped() ? context_failure::recording_failed : context_failure::none;
			result.m_first_failure = result.m_failure;
			result.m_state = result.m_failure == context_failure::none ? context_state::healthy : context_state::terminal;
			result.m_uploads_stopped = !accepts_uploads();
			result.m_recording_failed = m_frame_result.terminal();
			if (result.m_failure == context_failure::recording_failed)
				result.m_error = recording_error();
			return result;
		}

		// the last attempt to give the swapchain its window's size failed, begin_frame tries it again
		bool resize_failing() const noexcept { return m_resize_retry.failing(); }

		// false while no upload can succeed, so nothing has to be prepared for one
		bool accepts_uploads() const noexcept { return !m_uploads_stopped; }

	protected:
		s_frame_result m_frame_result{};
		s_frame_result m_last_finish_failure{};

		// the renderer slows minimized frames down itself, so begin_frame need not
		bool m_paced = false;

		// this frame takes over the window's new size and draws nothing. valid during begin_frame
		bool m_window_resized = false;

		// the swapchain does not have the window's size, although it was asked for
		c_resize_retry m_resize_retry;
		void resize_fits() noexcept; // ends that, and says so. a failure is reported where it happens, only the first of a row on std::cerr

		// what quarantined the recording
		int32_t recording_error() const noexcept { return m_frame_result.m_finish_error ? m_frame_result.m_finish_error : m_frame_result.m_reset_error; }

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
		void end_record_stats(const s_draw_list& list, const s_draw_list& producer) noexcept;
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
