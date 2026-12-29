#pragma once
#include <cstdint>

#include "frame_pacing.h"

namespace fgui {

	/*
	* @brief One renderer frame on the render thread. CPU intervals are wall time in nanoseconds;
	* waits and Present are subsets, not extra phases. Submission is not GPU completion.
	*/
	struct s_frame_stats {
		uint64_t m_frame_id; // counts all begins on this renderer, starting at 1
		uint64_t m_cpu_ns; // begin through end or abandon, including caller work
		uint64_t m_record_ns; // between begin returning and end or abandon
		uint64_t m_submit_ns; // backend submit
		uint64_t m_end_ns; // remaining end or abandon work, including deferred releases
		uint64_t m_gpu_wait_ns;
		uint64_t m_present_ns;

		uint64_t m_instances; // recorded, after clip rejection
		uint64_t m_commands; // that draw something, in an abandoned frame before layers are merged
		uint64_t m_draw_calls; // backend draw commands issued
		uint64_t m_drawn_instances;
		uint64_t m_texture_binds;
		uint64_t m_scissor_sets;
		uint64_t m_pipeline_binds;
		uint64_t m_upload_bytes; // instances, vertices and indices, excluding textures and constants
		// not comparable: DX11 counts the first lazy allocation; DX12 grows per slot after preallocation
		uint64_t m_buffer_growths;
		// offered to submit but not recorded in a draw; excludes clipping, abandonment before submit and later execution failures
		uint64_t m_dropped_instances;

		// at most one older result per profiled begin, including after re-enabling; use its ID, not a fixed delay
		// DX11 owned polls the oldest query; DX12 revisits the current buffer slot, so IDs can arrive out of order
		// a slot removed by shrink can stay pending until regrowth and reuse; shutdown does not drain results
		uint64_t m_gpu_frame_id; // only meaningful with m_gpu_valid, as is m_gpu_ns
		uint64_t m_gpu_ns;
		// unavailable or discarded samples, cumulative across toggles, excluding pending results
		// external DX11 adds one per submitted profiled frame: no timing queries on the borrowed context
		uint64_t m_gpu_missing;
		bool m_gpu_valid;
		bool m_submitted;
		bool m_presented; // renderer-owned Present returned S_OK
		bool m_abandoned; // caller abandoned or began again without ending
		bool m_skipped; // ended without submission

		uint64_t m_draw_list_capacity_bytes; // reserved CPU instances, commands, vertices and indices, excluding allocator overhead

		// before this frame began, so it is no part of m_cpu_ns: what the pacing waited, in end_frame or wait_for_frame, and why.
		// a wait of your own is not in it, and the wait for vsync is m_present_ns
		uint64_t m_pace_wait_ns;
		frame_pace m_pace;
	};
}
