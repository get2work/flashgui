#pragma once
#include <cstdint>

#include "handles.h"

// hosted rendering: the application owns device, recording, root target, submission and presentation.
// serialize every call on one context, drawing and reports included, also when another thread submits
namespace fgui {
	class c_context;

	enum class hosted_status : uint8_t {
		ok,
		skipped,             // zero-sized target, no frame was opened
		busy,                // the gpu has not reached a reported fence value yet, try again later. or another thread, see shutdown_hosted
		unreported,          // frames wait for a report, trying again does not help
		not_initialized,
		already_initialized,
		wrong_mode,          // not a hosted context, or hosted on the other api
		invalid_argument,
		device_mismatch,
		unsupported_device,
		unsupported_format,  // format or sample count
		frame_open,
		no_frame,
		invalid_ticket,      // from another context or an earlier initialization
		already_reported,
		limit_reached,       // D3D12 setup: too many contexts or too much retained in this library copy, or m_memory_limit is too small
		device_lost,
		failed               // see m_error and the debug output
	};

	/*
	* @brief Names one D3D12 frame in its reports. Copyable, never reused. Always empty on D3D11.
	*/
	class c_hosted_ticket {
	public:
		constexpr c_hosted_ticket() noexcept = default;
		explicit constexpr operator bool() const noexcept { return m_owner != 0; }
		friend constexpr bool operator==(const c_hosted_ticket& a, const c_hosted_ticket& b) noexcept {
			return a.m_owner == b.m_owner && a.m_serial == b.m_serial;
		}
		friend constexpr bool operator!=(const c_hosted_ticket& a, const c_hosted_ticket& b) noexcept { return !(a == b); }

	private:
		friend class c_hosted_frames;
		constexpr c_hosted_ticket(uint64_t owner, uint64_t serial) noexcept : m_owner(owner), m_serial(serial) {}

		uint64_t m_owner = 0;
		uint64_t m_serial = 0;
	};

	struct [[nodiscard]] s_hosted_result {
		hosted_status m_status = hosted_status::failed;
		int32_t m_error = 0;              // HRESULT behind the status, if any
		c_hosted_ticket m_ticket{};       // begin and end return the same one
		uint32_t m_missing_draws = 0;     // end: draw commands whose texture has no copy in this frame's lists
		uint32_t m_uploads = 0;           // texture copies recorded for this frame so far. execute its lists again only if the value from end is 0
		uint64_t m_dropped_instances = 0; // end: the instance buffer could not grow

		explicit operator bool() const noexcept { return m_status == hosted_status::ok; }
	};

	struct s_hosted_info { // D3D12, zero on D3D11. asks no fence: one that passed since the last begin, report or shutdown can still count
		uint32_t m_frame_slots = 0;
		uint32_t m_unreported = 0;        // ended or abandoned, waiting for a report
		uint32_t m_in_flight = 0;         // submitted with a fence value
		uint32_t m_unknown = 0;           // submitted without one
		uint32_t m_pending_uploads = 0;
		uint32_t m_retiring_textures = 0; // unloaded, still used by unresolved frames
	};

	/*
	* @brief Replays the frame into the host's list or context, the only call that binds state. Closes the frame whatever it
	* returns. If drawing throws, call get_renderer()->abandon_frame() instead, or every later begin returns frame_open.
	* On D3D12 report every frame whose begin returned ok, also after a failed end, an abandoned or an empty frame.
	* report_submitted may follow itself to change a fence value that has not passed. report_idle settles all frames at once.
	*/
	s_hosted_result end_frame_hosted(c_context& context) noexcept;

	/*
	* @brief For hosts without a fence: the gpu has finished every execution of this frame's lists and none will follow.
	* flashgui cannot check that. If it is wrong, memory the gpu still uses is freed.
	* Close first: see report_discarded.
	* @return already_reported for a frame that has a fence value, only the fence counts then. ok for an empty ticket.
	*/
	s_hosted_result report_completed(c_context& context, c_hosted_ticket ticket) noexcept;

	/*
	* @brief None of this frame's lists was or ever will be executed, for example because Close failed. Its uploads are
	* recorded again. The same warning applies.
	* Close or release every list with this frame's commands first, even just a managed target clear or uploads. The debug
	* layer does not always notice an open list. If Close failed, the list may be released later, but never closed again.
	* If nothing was recorded, only the report is needed.
	* @return ok also for an empty ticket.
	*/
	s_hosted_result report_discarded(c_context& context, c_hosted_ticket ticket) noexcept;

	/*
	* @brief Settles every frame at once, for lost tickets and before shutdown: each list with this context's commands
	* (even a managed clear alone) has finished executing or will never be executed. The same warning applies.
	* Close first: see report_discarded, for the lists of all these frames.
	* @return busy while a reported fence value has not passed, then the call settles nothing itself. Wait for it, or withdraw
	* it with report_submitted if it never will.
	*/
	s_hosted_result report_idle(c_context& context) noexcept;

	/*
	* @brief Never waits. ok if everything was released or nothing was initialized. busy and unreported change nothing, the
	* context stays usable. Join the thread that draws first, as for c_context::shutdown.
	* @return busy, on D3D11 too, and a line on std::cerr: another thread is in a call of this context. Join it, never try again
	* until it works: between two calls nobody can see whether that thread goes on. busy without that line, D3D12 only: the gpu
	* has not reached a reported fence value yet, trying again later is right.
	* frame_open: also for a frame that another thread left open. As soon as no thread is in a call of this context, any one may
	* end it with get_renderer()->abandon_frame(). On D3D12 it has to be reported then, like every frame.
	* After a device loss it can be ok with unreported frames. On D3D12 do this before it, and before context.shutdown() or the
	* destructor: close or release their lists as for report_discarded, then release the last reference to the command queue,
	* swapchains created on it included. Work still queued there can otherwise crash the process.
	*/
	s_hosted_result shutdown_hosted(c_context& context) noexcept;

	s_hosted_info get_hosted_info(const c_context& context) noexcept;

	/*
	* @brief True until a frame with this image's or font's upload was reported submitted or completed. Always false on D3D11.
	*/
	bool is_upload_pending(const c_context& context, image_handle image) noexcept;
	bool is_upload_pending(const c_context& context, font_handle font) noexcept;
}
