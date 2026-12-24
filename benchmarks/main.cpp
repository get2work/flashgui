#include "bench.h"
#include "environment.h"
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <future>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <thread>
#ifdef _DEBUG
#include <d3d12.h>
#include <wrl/client.h>
#endif

namespace {
	using namespace fgui;
	using namespace fgui::bench;
	using clock_type = std::chrono::steady_clock;

	constexpr uint64_t row_limit = 1000000;

	struct s_number_option {
		std::string_view m_name;
		uint32_t s_options::* m_field;
		uint32_t m_minimum;
		uint32_t m_maximum;
	};

	constexpr s_number_option number_options[] = {
		{ "--count", &s_options::m_count, 1, 1000000 },
		{ "--warmup", &s_options::m_warmup, 0, 100000 },
		{ "--frames", &s_options::m_frames, 1, 100000 },
		{ "--blocks", &s_options::m_blocks, 2, 64 },
		{ "--settle", &s_options::m_settle, 0, 10000 },
		{ "--drain", &s_options::m_drain, 0, 10000 },
		{ "--buffers", &s_options::m_buffers, 2, 16 },
		{ "--width", &s_options::m_width, 64, 8192 },
		{ "--height", &s_options::m_height, 64, 8192 },
		{ "--max-seconds", &s_options::m_max_seconds, 1, 3600 },
	};

	void print_usage() {
		std::cerr <<
			"Usage: flashgui_benchmarks --list\n"
			"       flashgui_benchmarks --backend dx11|dx12 --workload <name> --out <directory> [options] --hardware\n"
			"  --run <label>       output file prefix of [A-Za-z0-9._-], default <backend>_<workload>_seed<seed>\n"
			"  --revision <text>   recorded as given, for the commit and its dirty state\n"
			"  --seed <n>          default 1\n"
			"  --count <n>         workload size, --list names its unit and default\n"
			"  --warmup <n>        frames before the first block, default 240\n"
			"  --frames <n>        measured frames per block, default 1000\n"
			"  --blocks <n>        even; statistics off, on, on, off, ...; default 4\n"
			"  --settle <n>        unmeasured frames after each statistics toggle, default 16\n"
			"  --drain <n>         most frames a block spends collecting delayed GPU samples, default 64\n"
			"  --buffers <n>       swapchain buffers, 2 to 16, default 4\n"
			"  --width <n>         client width, default 800\n"
			"  --height <n>        client height, default 600\n"
			"  --max-seconds <n>   time limit of the frame loop, default 120\n";
	}

	bool parse_number(std::string_view text, uint64_t minimum, uint64_t maximum, uint64_t& out) {
		const char* end = text.data() + text.size();
		const auto result = std::from_chars(text.data(), end, out);
		return result.ec == std::errc() && result.ptr == end && out >= minimum && out <= maximum;
	}

	uint64_t row_count(const s_options& options) {
		return options.m_warmup + uint64_t(options.m_blocks) * (uint64_t(options.m_settle) + options.m_frames + options.m_drain);
	}

	// statistics off, on, on, off: both modes get an early and a late block, so drift does not read as overhead
	bool stats_block(uint32_t block) {
		return block % 4 == 1 || block % 4 == 2;
	}

	bool parse_options(int argc, char** argv, s_options& options, std::string& error) {
		bool has_api = false;
		for (int i = 1; i < argc; i += 2) {
			const std::string_view name = argv[i];
			if (i + 1 >= argc) {
				error = "missing value for " + std::string(name);
				return false;
			}

			const std::string_view value = argv[i + 1];
			const auto number = std::find_if(std::begin(number_options), std::end(number_options),
				[&](const s_number_option& option) { return option.m_name == name; });
			uint64_t parsed = 0;
			if (number != std::end(number_options)) {
				if (!parse_number(value, number->m_minimum, number->m_maximum, parsed)) {
					error = std::string(name) + " takes " + std::to_string(number->m_minimum) + " to " + std::to_string(number->m_maximum);
					return false;
				}
				options.*number->m_field = static_cast<uint32_t>(parsed);
			} else if (name == "--seed") {
				if (!parse_number(value, 0, UINT64_MAX, options.m_seed)) {
					error = "--seed takes an unsigned 64-bit number";
					return false;
				}
			} else if (name == "--backend") {
				if (value != "dx11" && value != "dx12") {
					error = "--backend takes dx11 or dx12";
					return false;
				}
				options.m_api = value == "dx11" ? backend_api::dx11 : backend_api::dx12;
				has_api = true;
			} else if (name == "--workload") {
				options.m_workload = value;
			} else if (name == "--out") {
				options.m_out = value;
			} else if (name == "--run") {
				options.m_run = value;
			} else if (name == "--revision") {
				options.m_revision = value;
			} else {
				error = "unknown option " + std::string(name);
				return false;
			}
		}

		if (!has_api || options.m_workload.empty() || options.m_out.empty()) {
			error = "--backend, --workload and --out are required";
			return false;
		}
		if (options.m_blocks % 2) {
			error = "--blocks has to be even, each statistics mode needs the same number";
			return false;
		}
		if (row_count(options) > row_limit) {
			error = "warmup + blocks * (settle + frames + drain) exceeds " + std::to_string(row_limit) + " frames";
			return false;
		}

		if (options.m_run.empty())
			options.m_run = std::string(api_name(options.m_api)) + '_' + options.m_workload + "_seed" + std::to_string(options.m_seed);
		const auto allowed = [](char ch) {
			return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '.' || ch == '_' || ch == '-';
		};
		if (!std::all_of(options.m_run.begin(), options.m_run.end(), allowed)) {
			error = "--run takes letters, digits, '.', '_' and '-'";
			return false;
		}
		return true;
	}

	int list_workloads() {
		size_t count = 0;
		const s_workload* table = workloads(count);
		for (size_t i = 0; i < count; ++i) {
			std::cout << table[i].m_name;
			if (table[i].m_count)
				std::cout << " (--count: " << table[i].m_count_unit << ", default " << table[i].m_count << ", at most " << table[i].m_count_limit << ')';
			std::cout << "\n  " << table[i].m_summary << '\n';
		}
		return exit_passed;
	}

	// a wait inside the library cannot be interrupted from the thread that is in it
	class c_watchdog {
	public:
		explicit c_watchdog(std::chrono::seconds limit) : m_thread([limit, done = m_done.get_future()] {
			if (done.wait_for(limit) == std::future_status::timeout) {
				std::fflush(stdout);
				std::fprintf(stderr, "FAIL the run exceeded its %lld second watchdog, nothing was written\n", static_cast<long long>(limit.count()));
				std::fflush(stderr);
				std::_Exit(exit_time_limit);
			}
		}) {}

		~c_watchdog() {
			m_done.set_value();
			m_thread.join();
		}

	private:
		std::promise<void> m_done;
		std::thread m_thread;
	};

	uint64_t nanoseconds(clock_type::duration duration) {
		return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(duration).count());
	}

	// the library goes before the window it renders into
	class c_session {
	public:
		c_session() = default;
		c_session(const c_session&) = delete;
		c_session& operator=(const c_session&) = delete;

		~c_session() {
			close(nullptr);
		}

		uint64_t timed_wait() {
			const auto start = clock_type::now();
			render->wait_for_gpu();
			m_wait_called = true;
			return nanoseconds(clock_type::now() - start);
		}

		void close(c_meta* meta) {
			if (render)
				render->abandon_frame();

			// nothing submits after the final wait. backend shutdown still handles pending work.
			const bool fallback = render && !m_wait_called;
			const auto wait_ns = fallback ? timed_wait() : 0;
			const auto releasing = clock_type::now();
			render.reset();
			window.reset();
			if (meta) {
				const auto release_ns = nanoseconds(clock_type::now() - releasing);
				meta->add("teardown_wait_elapsed_ns", fallback ? std::to_string(wait_ns) : "");
				meta->add("teardown_release_elapsed_ns", release_ns);
			}
		}

	private:
		bool m_wait_called = false;
	};

	struct s_run {
		const s_workload* m_workload = nullptr;
		std::vector<s_frame_row> m_rows; // sized before the first frame, the loop never allocates
		size_t m_used = 0;
		clock_type::time_point m_deadline;
		clock_type::time_point m_frame_start;
		clock_type::time_point m_frame_end;
		uint64_t m_first_measured = 0; // begin indices of the current block's measured frames
		uint64_t m_last_measured = 0;
		uint64_t m_resolved = 0; // how many of them have had their gpu sample delivered
		bool m_truncated = false;
		bool m_lost = false;
	};

	void pump_messages() {
		MSG msg{};
		while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
			TranslateMessage(&msg);
			DispatchMessageW(&msg);
		}
	}

	// false once the run has to stop
	bool run_frame(s_run& run, uint32_t block, frame_phase phase, bool stats_on, uint64_t scene_frame) {
		pump_messages();

		s_frame_row& row = run.m_rows[run.m_used];
		const s_alloc_counters before = alloc_counters();
		const auto start = clock_type::now();
		render->begin_frame();
		const auto recording = clock_type::now();
		run.m_workload->m_draw(scene_frame);
		const auto recorded = clock_type::now();
		render->end_frame();
		const auto end = clock_type::now();
		const s_alloc_counters after = alloc_counters();

		row.m_block = block;
		row.m_phase = phase;
		row.m_stats_on = stats_on;
		row.m_scene_frame = scene_frame;
		row.m_begin_index = ++run.m_used;
		row.m_begin_ns = nanoseconds(recording - start);
		row.m_record_ns = nanoseconds(recorded - recording);
		row.m_end_ns = nanoseconds(end - recorded);
		row.m_total_ns = nanoseconds(end - start);
		row.m_allocs = after.m_count - before.m_count;
		row.m_alloc_bytes = after.m_bytes - before.m_bytes;

		// read after the timed interval, the copy is not part of the statistics cost reported here
		row.m_has_stats = stats_on && render->get_frame_stats(row.m_stats);
		if (row.m_has_stats && row.m_stats.m_gpu_valid && row.m_stats.m_gpu_frame_id >= run.m_first_measured &&
			row.m_stats.m_gpu_frame_id <= run.m_last_measured)
			++run.m_resolved;

		run.m_frame_start = start;
		run.m_frame_end = end;
		if (is_device_lost() || !is_window_alive()) {
			run.m_lost = true;
			return false;
		}
		if (end >= run.m_deadline) {
			run.m_truncated = true;
			return false;
		}
		return true;
	}

	void run_blocks(s_run& run, const s_options& options, c_environment& environment, c_meta& meta) {
		// with statistics on, so growth and cold costs of the first frames are in the raw rows
		render->set_frame_stats(true);
		for (uint32_t i = 0; i < options.m_warmup; ++i) {
			if (!run_frame(run, 0, frame_phase::warmup, true, i))
				return;
		}
		environment.sample_memory(meta, "warmup");

		for (uint32_t block = 0; block < options.m_blocks; ++block) {
			const bool stats_on = stats_block(block);
			render->set_frame_stats(stats_on);

			// every block replays the same frame indices
			uint64_t scene_frame = 0;
			for (uint32_t i = 0; i < options.m_settle; ++i) {
				if (!run_frame(run, block, frame_phase::settle, stats_on, scene_frame++))
					return;
			}

			run.m_first_measured = run.m_used + 1;
			run.m_last_measured = run.m_used + options.m_frames;
			run.m_resolved = 0;
			clock_type::time_point first;
			for (uint32_t i = 0; i < options.m_frames; ++i) {
				if (!run_frame(run, block, frame_phase::measure, stats_on, scene_frame++))
					return;
				if (i == 0)
					first = run.m_frame_start;
			}

			const std::string key = "block" + std::to_string(block);
			meta.add(key + "_stats", stats_on ? "on" : "off");
			meta.add(key + "_measure_elapsed_ns", nanoseconds(run.m_frame_end - first));

			// more of the same frames until every measured one has its sample, never a wait. samples come back by id in no
			// promised order, and a discarded one never comes, so this can run to its limit
			for (uint32_t i = 0; stats_on && i < options.m_drain && run.m_resolved < options.m_frames; ++i) {
				if (!run_frame(run, block, frame_phase::drain, true, scene_frame++))
					return;
			}
			environment.sample_memory(meta, key);
		}
	}

	void describe_options(c_meta& meta, const s_options& options, const s_workload& workload) {
		meta.add("format_version", 2);
		meta.add("run", options.m_run);
		meta.add("revision", options.m_revision);
		meta.add("backend", api_name(options.m_api));
		meta.add("workload", options.m_workload);
		meta.add("workload_summary", workload.m_summary);
		meta.add("seed", options.m_seed);
		meta.add("count", options.m_count ? options.m_count : workload.m_count);
		meta.add("count_unit", workload.m_count_unit);
		meta.add("warmup_frames", options.m_warmup);
		meta.add("measured_frames_per_block", options.m_frames);
		meta.add("blocks", options.m_blocks);
		meta.add("settle_frames", options.m_settle);
		meta.add("drain_frames_limit", options.m_drain);
		meta.add("max_seconds", options.m_max_seconds);
		meta.add("buffers_requested", options.m_buffers);
		meta.add("width", options.m_width);
		meta.add("height", options.m_height);
		meta.add("vsync", "off, set_vsync(false)");
		meta.add("window", "this program's WS_POPUP with WS_EX_NOACTIVATE, never shown");
		meta.add("swapchain", "created by the library for that window, per_pixel_alpha false");

		// read from the backend sources when this was written, the public API offers no way to query them
		meta.add("source_swapchain_format", "R8G8B8A8_UNORM");
		meta.add("source_swap_effect", options.m_api == backend_api::dx11 ? "FLIP_SEQUENTIAL" : "FLIP_DISCARD");
		meta.add("source_present", "Present(0, ALLOW_TEARING when system_allows_tearing)");

#ifdef NDEBUG
		meta.add("build_configuration", "Release");
#else
		meta.add("build_configuration", "Debug");
#endif
		meta.add("compiler", _MSC_FULL_VER);
		meta.add("language", _MSVC_LANG);
		meta.add("clock", "std::chrono::steady_clock");
		meta.add("alloc_scope", "operator new on the frame thread, begin_frame to end_frame, statically linked code only");
	}

	int run_benchmark(const s_options& options, const s_workload& workload) {
		std::error_code error;
		std::filesystem::create_directories(options.m_out, error);
		if (!std::filesystem::is_directory(options.m_out, error)) {
			std::cerr << "--out is not a directory that could be created\n";
			return exit_usage;
		}
		for (const wchar_t* suffix : { L"_frames.csv", L"_summary.csv", L"_meta.csv" }) {
			if (std::filesystem::exists(output_path(options, suffix), error)) {
				std::cerr << "refusing to overwrite the outputs of run " << options.m_run << ", pick another --run or --out\n";
				return exit_usage;
			}
		}

#ifdef _DEBUG
		if (options.m_api == backend_api::dx12) {
			Microsoft::WRL::ComPtr<ID3D12Debug> debug;
			if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug))))
				debug->EnableDebugLayer();
		}
#endif

		c_meta meta;
		describe_options(meta, options, workload);
		c_environment environment(options.m_api);
		environment.sample_memory(meta, "start");

		const std::unique_ptr<HWND__, decltype(&DestroyWindow)> hwnd(CreateWindowExW(WS_EX_NOACTIVATE, L"STATIC", nullptr, WS_POPUP, 0, 0,
			static_cast<int>(options.m_width), static_cast<int>(options.m_height), nullptr, nullptr, GetModuleHandleW(nullptr), nullptr), DestroyWindow);
		if (!hwnd || IsWindowVisible(hwnd.get()))
			throw std::runtime_error("the hidden window could not be created");

		s_run run;
		clock_type::time_point teardown;
		{
			// initialization, asset creation and teardown get a minute on top of the frame loop
			c_watchdog watchdog(std::chrono::seconds(options.m_max_seconds + 60));
			c_session session;
			const auto created = clock_type::now();
			const bool initialized = options.m_api == backend_api::dx11 ? initialize_dx11(hwnd.get(), options.m_buffers, false) :
				initialize(hwnd.get(), options.m_buffers, false);
			if (!initialized)
				throw std::runtime_error("the backend did not initialize; an unsupported adapter is not told apart from a defect here");

			const auto ready = clock_type::now();
			set_vsync(false);
			const vec2i size = window->get_size();
			if (size.x != static_cast<int>(options.m_width) || size.y != static_cast<int>(options.m_height))
				throw std::runtime_error("the client area is not the requested size");
			environment.describe(meta, hwnd.get());
			environment.sample_memory(meta, "initialized");

			const auto assets = clock_type::now();
			workload.m_setup(options);
			meta.add("initialize_elapsed_ns", nanoseconds(ready - created));
			meta.add("setup_elapsed_ns", nanoseconds(clock_type::now() - assets));
			environment.sample_memory(meta, "setup");

			run.m_workload = &workload;
			run.m_rows.resize(static_cast<size_t>(row_count(options)));
			const auto start = clock_type::now();
			run.m_deadline = start + std::chrono::seconds(options.m_max_seconds);
			run_blocks(run, options, environment, meta);
			meta.add("loop_elapsed_ns", nanoseconds(clock_type::now() - start));

			if (!run.m_lost) {
				meta.add("final_wait_elapsed_ns", session.timed_wait());
				run.m_lost = is_device_lost();
			} else {
				meta.add("final_wait_elapsed_ns", "");
			}
			environment.sample_memory(meta, "end");
			meta.add("window_visible_at_end", IsWindowVisible(hwnd.get()) != FALSE);
			teardown = clock_type::now();
			session.close(&meta);
		}
		meta.add("teardown_elapsed_ns", nanoseconds(clock_type::now() - teardown));
		environment.describe_growth(meta);

		run.m_rows.resize(run.m_used);
		meta.add("frames_run", run.m_used);
		meta.add("truncated_by_time_limit", run.m_truncated);
		meta.add("device_lost", run.m_lost);
		resolve_gpu_samples(run.m_rows, meta);

		// the frames first: the summary adds its totals to meta
		if (!write_frames(options, run.m_rows) || !write_summary(options, run.m_rows, meta) || !meta.write(output_path(options, L"_meta.csv"))) {
			std::cerr << "FAIL the outputs could not be written\n";
			return exit_failed;
		}

		for (const auto& entry : meta.entries()) {
			const std::string_view key = entry.first;
			for (const std::string_view prefix : { "measured_", "invalid_", "not_presented_", "faulted_", "gpu_", "median_", "stats_on_minus_off_", "workload_signature", "adapter_expected",
				"final_wait_", "teardown_" }) {
				if (key.substr(0, prefix.size()) == prefix)
					std::cout << "  " << key << " = " << entry.second << '\n';
			}
		}

		return report_outcome(options, run.m_rows, run.m_lost, run.m_truncated);
	}

	int run(int argc, char** argv) {
		if (argc == 2 && std::string_view(argv[1]) == "--list")
			return list_workloads();

		s_options options;
		std::string error;
		if (!parse_options(argc, argv, options, error)) {
			std::cerr << error << '\n';
			print_usage();
			return exit_usage;
		}

		const s_workload* workload = find_workload(options.m_workload);
		if (!workload) {
			std::cerr << "unknown workload " << options.m_workload << ", see --list\n";
			return exit_usage;
		}
		if (options.m_count && (!workload->m_count || options.m_count > workload->m_count_limit)) {
			std::cerr << "--count does not apply to " << options.m_workload << " or exceeds its limit, see --list\n";
			return exit_usage;
		}

		try {
			return run_benchmark(options, *workload);
		} catch (const s_skip& skip) {
			std::cout << "SKIP " << options.m_run << ": " << skip.m_reason << '\n';
			return exit_skipped;
		}
	}
}

int main(int argc, char** argv) {
	// the only program of the tests and benchmarks that opens the graphics card without FGUI_HARDWARE=1
	const bool card = argc > 1 && std::string_view(argv[argc - 1]) == "--hardware";
	if (!card && !(argc == 2 && std::string_view(argv[1]) == "--list")) {
		std::cerr << "not run: this program opens the graphics card and a window, which needs --hardware as the last argument\n";
		return exit_usage;
	}
	try {
		return run(argc - card, argv);
	} catch (const std::exception& error) {
		std::cerr << "FAIL " << error.what() << '\n';
		return exit_failed;
	}
}
