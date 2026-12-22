#pragma once
#include <flashgui_dx11.h>
#include <cstdint>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace fgui::bench {
	constexpr int exit_passed = 0;
	constexpr int exit_failed = 1;
	constexpr int exit_usage = 2;
	constexpr int exit_skipped = 3;
	constexpr int exit_time_limit = 4;

	enum class backend_api { dx11, dx12 };
	enum class frame_phase : uint8_t { warmup, settle, measure, drain };

	// off: statistics were off. none: on, but the renderer had no snapshot. unresolved: no sample for this frame was
	// delivered before the run ended, the backend discarded it or it was still pending; samples carry no order to tell which
	enum class gpu_state : uint8_t { off, none, valid, unresolved };

	struct s_options {
		backend_api m_api = backend_api::dx12;
		std::string m_workload;
		std::string m_out;
		std::string m_run;
		std::string m_revision = "unspecified";
		uint64_t m_seed = 1;
		uint32_t m_warmup = 240;
		uint32_t m_frames = 1000; // measured frames per block
		uint32_t m_blocks = 4;
		uint32_t m_settle = 16; // unmeasured frames after each statistics toggle
		uint32_t m_drain = 64; // upper bound of extra frames that only collect delayed gpu samples
		uint32_t m_buffers = 4;
		uint32_t m_width = 800;
		uint32_t m_height = 600;
		uint32_t m_count = 0; // 0 takes the workload's default
		uint32_t m_max_seconds = 120;
	};

	// one begin_frame..end_frame pair, the bench_ intervals come from this program's own clock in both modes
	struct s_frame_row {
		uint32_t m_block = 0;
		frame_phase m_phase = frame_phase::warmup;
		bool m_stats_on = false;
		bool m_has_stats = false;
		gpu_state m_gpu = gpu_state::off;
		uint64_t m_scene_frame = 0;
		uint64_t m_begin_index = 0; // begins on the renderer so far, the frame id statistics must report
		uint64_t m_begin_ns = 0;
		uint64_t m_record_ns = 0;
		uint64_t m_end_ns = 0;
		uint64_t m_total_ns = 0;
		uint64_t m_allocs = 0;
		uint64_t m_alloc_bytes = 0;
		uint64_t m_gpu_ns = 0; // this frame's own sample, only with gpu_state::valid
		s_frame_stats m_stats{};
	};

	struct s_alloc_counters {
		uint64_t m_count;
		uint64_t m_bytes;
	};

	// operator new calls of the calling thread since it started, see alloc_counter.cpp for what that covers
	s_alloc_counters alloc_counters() noexcept;

	// a missing prerequisite, never a defect
	struct s_skip {
		std::string m_reason;
	};

	struct s_workload {
		const char* m_name;
		const char* m_summary;
		uint32_t m_count; // default of --count, 0 when the workload has no size
		uint32_t m_count_limit;
		const char* m_count_unit;
		void (*m_setup)(const s_options& options); // after initialization, outside any frame
		void (*m_draw)(uint64_t frame); // between begin_frame and end_frame, depends on the frame index only
	};

	const s_workload* workloads(size_t& count);
	const s_workload* find_workload(std::string_view name);

	class c_meta {
	public:
		void add(std::string key, std::string value) { m_entries.emplace_back(std::move(key), std::move(value)); }

		template <typename t, std::enable_if_t<std::is_arithmetic_v<t>, int> = 0>
		void add(std::string key, t value) { add(std::move(key), std::to_string(value)); }

		bool write(const std::wstring& path) const;
		const std::vector<std::pair<std::string, std::string>>& entries() const { return m_entries; }

	private:
		std::vector<std::pair<std::string, std::string>> m_entries;
	};

	const char* api_name(backend_api api);
	std::wstring output_path(const s_options& options, const wchar_t* suffix);

	// why a profiled frame is kept out of the distributions, nullptr when it counts. the swapchain is the library's here, so a
	// submitted frame it did not present is one of them. a frame without statistics cannot be checked and counts
	const char* frame_fault(const s_frame_row& row);
	inline bool frame_valid(const s_frame_row& row) { return !frame_fault(row); }

	// matches every delayed sample to the row of the frame it measured
	void resolve_gpu_samples(std::vector<s_frame_row>& rows, c_meta& meta);
	bool write_frames(const s_options& options, const std::vector<s_frame_row>& rows);
	// also adds the frame counts, the differences between the statistics modes and the workload signature to meta
	bool write_summary(const s_options& options, const std::vector<s_frame_row>& rows, c_meta& meta);

	// prints the run's last line and returns its exit code: a function of the recorded rows and how the loop ended
	int report_outcome(const s_options& options, const std::vector<s_frame_row>& rows, bool device_lost, bool truncated);
}
