#pragma once
#include <cstddef>
#include <cstdint>

namespace fgui {
	// backend slots 0 and 1 are white and transparent, images, atlases and targets share the rest
	using texture_handle = uint16_t;
	constexpr uint32_t texture_capacity = 254;

	/*
	* @brief Used by every initialization on the context, in every mode. One value out of range makes it fail. The globals
	* always use the defaults.
	*/
	struct s_context_config {
		uint32_t m_resource_capacity = texture_capacity; // live images, fonts and targets together, 1..254

		// standalone D3D12 only: what one call may wait for the gpu in total, 1..600000. after that the context stops and draws
		// nothing until try_recover brings it back. with your window or your swapchain the waits have no limit, and hosted
		// contexts never wait. time inside Present or a driver is not limited. holding the process in a debugger normally
		// does not count
		uint32_t m_wait_timeout_ms = 5000;
		uint32_t m_recovery_attempts = 3; // standalone D3D12: queue signals that try_recover may send per stop, 1..16

		// standalone and hosted D3D12: bytes of one context, not 0. over it initialize fails, new resources are empty,
		// the last draws of a frame can be missing and a resize keeps the old size. s_context_status::m_rejections counts these
		uint64_t m_memory_limit = 512ull * 1024 * 1024;
	};

	enum class context_state : uint8_t {
		inactive,    // not initialized
		healthy,     // no stop is known. a closed window does not change it, see is_window_alive
		recoverable, // stopped, call try_recover after end_frame
		recovering,  // the same, but only the gpu still has to finish. try_recover sends nothing any more
		terminal     // stopped for good, shut down
	};

	// a later one outranks those before it
	enum class context_failure : uint8_t {
		none,
		recording_failed,   // a command list, shutdown still waits for what was queued
		wait_setup_failed,  // out of memory while preparing a wait
		wait_timeout,       // m_wait_timeout_ms passed, the gpu may still be working
		completion_unknown, // standalone D3D12: a call or a fence reported removal, the device did not
		signal_failed,
		recovery_exhausted, // the last of m_recovery_attempts failed
		counter_exhausted,
		event_unknown,      // a wait failed or woke up too early
		device_unconfirmed, // the device gave an undocumented reason, or, hosted only, just a call reported the removal
		device_lost         // outside standalone D3D12 and hosted contexts also a loss that only a call reported
	};

	enum class capacity_limit : uint8_t {
		none,
		contexts,      // s_retention_stats::m_entry_limit
		context_bytes, // s_context_config::m_memory_limit
		retained_bytes // set_retention_limit
	};

	/*
	* @brief D3D11, your window and your swapchain are only ever healthy or terminal, and with D3D12 a failed wait goes
	* unnoticed there. Counts and bytes are for standalone and hosted D3D12, 0 otherwise. Bytes are what flashgui asked D3D12
	* for, swapchain and descriptors are estimates, driver memory is missing.
	*/
	struct s_context_status {
		context_state m_state = context_state::inactive;
		context_failure m_failure = context_failure::none;       // what decides m_state
		context_failure m_first_failure = context_failure::none; // what stopped the context first, none again once it recovered

		// new images and fonts come back empty. possible while healthy. after a device loss they always do, but only standalone
		// D3D12 sets it then
		bool m_uploads_stopped = false;
		bool m_recording_failed = false;  // permanent, try_recover cannot make this context draw again
		int32_t m_error = 0;              // HRESULT of m_failure, or a win32 code after a failed wait. 0 if none is known, as for a timeout
		uint32_t m_attempts_left = 0;     // standalone D3D12 only
		uint32_t m_events = 0;            // fence events, standalone D3D12 only
		uint32_t m_native_resources = 0;  // buffers and textures, not images and fonts
		uint64_t m_bytes = 0;
		uint64_t m_peak_bytes = 0;        // with upload buffers and replaced heaps
		uint64_t m_descriptor_bytes = 0;  // part of m_bytes
		uint64_t m_memory_limit = 0;
		uint64_t m_rejections = 0;        // new memory refused by a limit
		capacity_limit m_last_rejection = capacity_limit::none;
	};

	/*
	* @brief The D3D12 contexts of this linked library copy that are standalone or hosted, and what earlier ones left
	* because the gpu may still use it: that is retained.
	*/
	struct s_retention_stats {
		uint32_t m_entries = 0;           // contexts, live and retained
		uint32_t m_entry_limit = 0;
		uint32_t m_retained_entries = 0;  // earlier contexts that still take one of m_entry_limit, also if only their window is left
		uint32_t m_retained_events = 0;
		uint32_t m_retained_resources = 0;
		uint64_t m_retained_bytes = 0;
		uint64_t m_peak_retained_bytes = 0;
		uint64_t m_retained_limit = 0;    // see set_retention_limit
		uint64_t m_rejections = 0;        // by any limit, in every context and failed initialize. compare it before and after a call
		capacity_limit m_last_rejection = capacity_limit::none;

		// of the newest one that left gpu objects or events, also once those are freed. none if that was hosted
		context_failure m_last_failure = context_failure::none;
	};

	struct s_resource_stats {
		uint32_t m_capacity = 0;
		uint32_t m_live_images = 0;
		uint32_t m_live_fonts = 0;
		uint32_t m_pending_releases = 0; // queued on the cpu, not a gpu completion count
		uint32_t m_exhausted_slots = 0;
		uint32_t m_live_targets = 0;
	};

	enum class resource_kind : uint8_t { none, image, font, target };

	/*
	* @brief Opaque renderer-local identity. Literal 0 and nullptr are empty. A nonempty handle
	* may have been unloaded; use the renderer's is_valid to check liveness.
	*/
	template <resource_kind kind>
	class c_handle {
	public:
		constexpr c_handle() noexcept = default;
		constexpr c_handle(std::nullptr_t) noexcept {}
		explicit constexpr operator bool() const noexcept { return m_owner != 0; }

		friend constexpr bool operator==(const c_handle& a, const c_handle& b) noexcept {
			return a.m_owner == b.m_owner && a.m_generation == b.m_generation && a.m_index == b.m_index && a.m_kind == b.m_kind;
		}

		friend constexpr bool operator!=(const c_handle& a, const c_handle& b) noexcept { return !(a == b); }

	private:
		friend class c_resources;
		constexpr c_handle(uint64_t owner, uint32_t generation, uint16_t index) noexcept
			: m_owner(owner), m_generation(generation), m_index(index), m_kind(kind) {}

		uint64_t m_owner = 0;
		uint32_t m_generation = 0;
		uint16_t m_index = 0;
		resource_kind m_kind = resource_kind::none;
	};

	using image_handle = c_handle<resource_kind::image>;
	using font_handle = c_handle<resource_kind::font>;
	using target_handle = c_handle<resource_kind::target>;
}
