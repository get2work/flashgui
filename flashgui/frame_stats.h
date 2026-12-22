#pragma once
#include <chrono>
#include <cstdint>

#include "include/flashgui/frame_stats.h"

namespace fgui {

	class c_stats_timer {
	public:
		explicit c_stats_timer(uint64_t* target) noexcept : m_target(target) {
			if (m_target)
				m_start = std::chrono::steady_clock::now();
		}

		c_stats_timer(const c_stats_timer&) = delete;
		c_stats_timer& operator=(const c_stats_timer&) = delete;

		~c_stats_timer() {
			if (m_target)
				*m_target += std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - m_start).count();
		}

	private:
		uint64_t* m_target;
		std::chrono::steady_clock::time_point m_start{};
	};

	inline bool resolve_gpu_sample(s_frame_stats& stats, uint64_t frame_id, uint64_t start, uint64_t end,
		uint64_t frequency, bool disjoint = false) noexcept {
		if (!frame_id || frame_id >= stats.m_frame_id || disjoint || !frequency || end < start) {
			++stats.m_gpu_missing;
			return false;
		}

		// split whole seconds first so a long interval need not fit as ticks * 1e9
		constexpr uint64_t scale = 1000000000;
		const uint64_t seconds = (end - start) / frequency;
		const uint64_t remainder = (end - start) % frequency;
		if (remainder > UINT64_MAX / scale) {
			++stats.m_gpu_missing;
			return false;
		}

		const uint64_t fraction = remainder * scale / frequency;
		if (seconds > (UINT64_MAX - fraction) / scale) {
			++stats.m_gpu_missing;
			return false;
		}

		stats.m_gpu_frame_id = frame_id;
		stats.m_gpu_ns = seconds * scale + fraction;
		stats.m_gpu_valid = true;
		return true;
	}
}
