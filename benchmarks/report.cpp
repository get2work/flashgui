#include "bench.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <numeric>

namespace {
	using namespace fgui;
	using namespace fgui::bench;

	using file_ptr = std::unique_ptr<std::FILE, int (*)(std::FILE*)>;

	file_ptr open_output(const std::wstring& path) {
		std::FILE* file = nullptr;
		if (_wfopen_s(&file, path.c_str(), L"wb") != 0)
			file = nullptr;
		return file_ptr(file, std::fclose);
	}

	bool close_output(file_ptr& file) {
		const bool written = !std::ferror(file.get());
		return std::fclose(file.release()) == 0 && written;
	}

	std::string csv_field(std::string_view text) {
		if (text.find_first_of(",\"\r\n") == std::string_view::npos)
			return std::string(text);

		std::string out = "\"";
		for (const char ch : text) {
			if (ch == '"')
				out += '"';
			out += ch;
		}
		return out + '"';
	}

	// one column of both files. the names double as the csv headers
	struct s_metric {
		const char* m_name;
		uint64_t s_frame_row::* m_row; // this program's clock and counters, both modes
		uint64_t s_frame_stats::* m_stat; // the renderer's report, statistics on only
		uint64_t (*m_derive)(const s_frame_row&); // computed from the renderer's report, summary only
	};

	constexpr s_metric bench_metrics[] = {
		{ "bench_begin_ns", &s_frame_row::m_begin_ns, nullptr },
		{ "bench_record_ns", &s_frame_row::m_record_ns, nullptr },
		{ "bench_end_ns", &s_frame_row::m_end_ns, nullptr },
		{ "bench_total_ns", &s_frame_row::m_total_ns, nullptr },
		{ "allocs", &s_frame_row::m_allocs, nullptr },
		{ "alloc_bytes", &s_frame_row::m_alloc_bytes, nullptr },
	};

	constexpr s_metric stat_metrics[] = {
		{ "cpu_ns", nullptr, &s_frame_stats::m_cpu_ns },
		{ "record_ns", nullptr, &s_frame_stats::m_record_ns },
		{ "submit_ns", nullptr, &s_frame_stats::m_submit_ns },
		{ "end_ns", nullptr, &s_frame_stats::m_end_ns },
		{ "gpu_wait_ns", nullptr, &s_frame_stats::m_gpu_wait_ns },
		{ "present_ns", nullptr, &s_frame_stats::m_present_ns },
		{ "instances", nullptr, &s_frame_stats::m_instances },
		{ "commands", nullptr, &s_frame_stats::m_commands },
		{ "draw_calls", nullptr, &s_frame_stats::m_draw_calls },
		{ "drawn_instances", nullptr, &s_frame_stats::m_drawn_instances },
		{ "texture_binds", nullptr, &s_frame_stats::m_texture_binds },
		{ "scissor_sets", nullptr, &s_frame_stats::m_scissor_sets },
		{ "pipeline_binds", nullptr, &s_frame_stats::m_pipeline_binds },
		{ "upload_bytes", nullptr, &s_frame_stats::m_upload_bytes },
		{ "buffer_growths", nullptr, &s_frame_stats::m_buffer_growths },
		{ "dropped_instances", nullptr, &s_frame_stats::m_dropped_instances },
		{ "draw_list_capacity_bytes", nullptr, &s_frame_stats::m_draw_list_capacity_bytes },
	};

	constexpr const s_metric& total_metric = bench_metrics[3];
	static_assert(std::string_view(total_metric.m_name) == "bench_total_ns");
	static_assert(std::string_view(stat_metrics[0].m_name) == "cpu_ns");

	// what the frame thread spent outside the two places it can block
	uint64_t cpu_work(const s_frame_row& row) {
		const uint64_t blocked = row.m_stats.m_gpu_wait_ns + row.m_stats.m_present_ns;
		return row.m_stats.m_cpu_ns > blocked ? row.m_stats.m_cpu_ns - blocked : 0;
	}

	constexpr s_metric work_metric{ "cpu_work_ns", nullptr, nullptr, cpu_work };

	// only rows whose own sample arrived contribute
	constexpr s_metric gpu_metric{ "gpu_ns", &s_frame_row::m_gpu_ns, nullptr };

	const char* unit_of(std::string_view name) {
		const auto ends_with = [&](std::string_view suffix) {
			return name.size() >= suffix.size() && name.substr(name.size() - suffix.size()) == suffix;
		};
		return ends_with("_ns") ? "ns" : ends_with("_bytes") ? "bytes" : "count";
	}

	const char* phase_name(frame_phase phase) {
		constexpr const char* names[] = { "warmup", "settle", "measure", "drain" };
		return names[static_cast<size_t>(phase)];
	}

	struct s_present_watch {
		const s_frame_row* m_peak = nullptr;
		size_t m_attempts = 0, m_long = 0, m_long_ok = 0, m_pressure = 0;

		constexpr void add(const s_frame_row& row) {
			const auto& stats = row.m_stats;
			if (!row.m_stats_on || !row.m_has_stats || stats.m_frame_id != row.m_begin_index || !stats.m_present_ns)
				return;
			++m_attempts;
			if (!m_peak || stats.m_present_ns > m_peak->m_stats.m_present_ns)
				m_peak = &row;
			if (stats.m_present_ns >= 100'000'000) {
				++m_long;
				m_long_ok += stats.m_presented;
			} else if (stats.m_present_ns >= 500'000) {
				++m_pressure;
			}
		}
	};

	static_assert([] {
		s_present_watch watch;
		constexpr uint64_t times[] = { 499'999, 500'000, 99'999'999, 100'000'000, 100'000'000 };
		s_frame_row rows[std::size(times)]{};
		for (size_t i = 0; i < std::size(rows); ++i) {
			auto& row = rows[i];
			row.m_has_stats = row.m_stats_on = true;
			row.m_stats.m_frame_id = row.m_begin_index = i + 1;
			row.m_stats.m_present_ns = times[i];
			row.m_stats.m_presented = i == 4;
			watch.add(row);
		}
		s_frame_row off{};
		off.m_total_ns = 200'000'000;
		watch.add(off);
		return watch.m_attempts == 5 && watch.m_long == 2 && watch.m_long_ok == 1 && watch.m_pressure == 2 && watch.m_peak == &rows[3];
	}());

	constexpr const char* not_presented_fault = "not_presented";

	const char* gpu_state_name(gpu_state state) {
		constexpr const char* names[] = { "off", "none", "valid", "unresolved" };
		return names[static_cast<size_t>(state)];
	}

	std::string row_prefix(const s_options& options) {
		return csv_field(options.m_run) + ',' + api_name(options.m_api) + ',' + options.m_workload;
	}

	struct s_distribution {
		size_t m_count = 0;
		uint64_t m_min = 0, m_p90 = 0, m_p95 = 0, m_p99 = 0, m_max = 0;
		double m_mean = 0., m_median = 0., m_stddev = 0.;
	};

	// nearest rank for the tails, the mean of the two central samples for an even-sized median
	s_distribution distribute(std::vector<uint64_t>& values) {
		s_distribution out;
		out.m_count = values.size();
		if (values.empty())
			return out;

		std::sort(values.begin(), values.end());
		const size_t count = values.size();
		const auto rank = [&](double quantile) {
			const auto position = static_cast<size_t>(std::ceil(quantile * static_cast<double>(count)));
			return values[(std::min)((std::max)(position, size_t(1)), count) - 1];
		};

		double sum = 0.;
		for (const uint64_t value : values)
			sum += static_cast<double>(value);
		out.m_mean = sum / static_cast<double>(count);

		double squares = 0.;
		for (const uint64_t value : values) {
			const double delta = static_cast<double>(value) - out.m_mean;
			squares += delta * delta;
		}
		out.m_stddev = count > 1 ? std::sqrt(squares / static_cast<double>(count - 1)) : 0.;

		out.m_min = values.front();
		out.m_max = values.back();
		out.m_median = count % 2 ? static_cast<double>(values[count / 2]) :
			(static_cast<double>(values[count / 2 - 1]) + static_cast<double>(values[count / 2])) / 2.;
		out.m_p90 = rank(0.90);
		out.m_p95 = rank(0.95);
		out.m_p99 = rank(0.99);
		return out;
	}

	// the measured rows of one mode, and of one block unless block is negative
	struct s_selection {
		std::vector<const s_frame_row*> m_rows; // those that count: every row with statistics off, the valid ones with them on
		size_t m_total = 0;
	};

	s_selection select(const std::vector<s_frame_row>& rows, bool stats_on, int block) {
		s_selection out;
		for (const s_frame_row& row : rows) {
			if (row.m_phase != frame_phase::measure || row.m_stats_on != stats_on || (block >= 0 && row.m_block != static_cast<uint32_t>(block)))
				continue;
			++out.m_total;
			if (frame_valid(row))
				out.m_rows.push_back(&row);
		}
		return out;
	}

	s_distribution distribute(const s_selection& selection, const s_metric& metric, std::vector<uint64_t>& values) {
		values.clear();
		for (const s_frame_row* row : selection.m_rows) {
			if (&metric == &gpu_metric && row->m_gpu != gpu_state::valid)
				continue;
			values.push_back(metric.m_derive ? metric.m_derive(*row) : metric.m_row ? row->*metric.m_row : row->m_stats.*metric.m_stat);
		}
		return distribute(values);
	}

	void write_distribution(std::FILE* file, const std::string& prefix, const s_metric& metric, bool stats_on, int block,
		const s_selection& selection, std::vector<uint64_t>& values) {
		const s_distribution d = distribute(selection, metric, values);
		const std::string where = block < 0 ? "all" : std::to_string(block);
		std::fprintf(file, "%s,%s,%s,%s,%s,%zu,%zu", prefix.c_str(), metric.m_name, unit_of(metric.m_name), stats_on ? "on" : "off",
			where.c_str(), d.m_count, selection.m_total - d.m_count);

		// no samples leaves the fields empty, a zero would read as a measurement
		if (d.m_count) {
			std::fprintf(file, ",%llu,%.1f,%.1f,%llu,%llu,%llu,%llu,%.1f\n", d.m_min, d.m_mean, d.m_median, d.m_p90, d.m_p95, d.m_p99,
				d.m_max, d.m_stddev);
		} else {
			std::fputs(",,,,,,,,\n", file);
		}
	}

	bool median_of(const std::vector<s_frame_row>& rows, bool stats_on, int block, const s_metric& metric, double& out) {
		std::vector<uint64_t> values;
		const s_distribution d = distribute(select(rows, stats_on, block), metric, values);
		out = d.m_median;
		return d.m_count != 0;
	}
}

namespace fgui::bench {
	const char* api_name(backend_api api) {
		return api == backend_api::dx11 ? "dx11" : "dx12";
	}

	std::wstring output_path(const s_options& options, const wchar_t* suffix) {
		// the run label is validated ascii
		const std::wstring run(options.m_run.begin(), options.m_run.end());
		return (std::filesystem::path(options.m_out) / (run + suffix)).wstring();
	}

	const char* frame_fault(const s_frame_row& row) {
		if (!row.m_stats_on)
			return nullptr;
		if (!row.m_has_stats)
			return "no_snapshot";

		const s_frame_stats& stats = row.m_stats;
		if (stats.m_frame_id != row.m_begin_index)
			return "frame_id";
		if (stats.m_abandoned)
			return "abandoned";
		if (stats.m_skipped || !stats.m_submitted)
			return "not_submitted";
		if (stats.m_dropped_instances)
			return "dropped_instances";
		return stats.m_presented ? nullptr : not_presented_fault;
	}

	bool c_meta::write(const std::wstring& path) const {
		file_ptr file = open_output(path);
		if (!file)
			return false;

		std::fputs("key,value\n", file.get());
		for (const auto& entry : m_entries)
			std::fprintf(file.get(), "%s,%s\n", csv_field(entry.first).c_str(), csv_field(entry.second).c_str());
		return close_output(file);
	}

	void resolve_gpu_samples(std::vector<s_frame_row>& rows, c_meta& meta) {
		for (s_frame_row& row : rows)
			row.m_gpu = !row.m_stats_on ? gpu_state::off : row.m_has_stats ? gpu_state::unresolved : gpu_state::none;

		// every begin is one row, so a frame id is a row index plus one
		uint64_t unmatched = 0;
		for (const s_frame_row& row : rows) {
			if (!row.m_has_stats || !row.m_stats.m_gpu_valid)
				continue;

			const uint64_t id = row.m_stats.m_gpu_frame_id;
			if (id == 0 || id > rows.size() || rows[id - 1].m_gpu != gpu_state::unresolved) {
				++unmatched;
				continue;
			}
			rows[id - 1].m_gpu = gpu_state::valid;
			rows[id - 1].m_gpu_ns = row.m_stats.m_gpu_ns;
		}

		meta.add("gpu_samples_unmatched", unmatched);
	}

	bool write_frames(const s_options& options, const std::vector<s_frame_row>& rows) {
		file_ptr owner = open_output(output_path(options, L"_frames.csv"));
		if (!owner)
			return false;

		std::FILE* file = owner.get();
		std::fputs("run,backend,workload,seed,block,phase,stats,scene_frame,begin_index", file);
		for (const s_metric& metric : bench_metrics)
			std::fprintf(file, ",%s", metric.m_name);
		std::fputs(",valid,fault,frame_id", file);
		for (const s_metric& metric : stat_metrics)
			std::fprintf(file, ",%s", metric.m_name);
		std::fputs(",submitted,presented,abandoned,skipped,delivered_gpu_frame_id,delivered_gpu_ns,gpu_missing_total,gpu_state,gpu_ns\n", file);

		const std::string prefix = row_prefix(options) + ',' + std::to_string(options.m_seed);
		for (const s_frame_row& row : rows) {
			std::fprintf(file, "%s,%u,%s,%s,%llu,%llu", prefix.c_str(), row.m_block, phase_name(row.m_phase), row.m_stats_on ? "on" : "off",
				row.m_scene_frame, row.m_begin_index);
			for (const s_metric& metric : bench_metrics)
				std::fprintf(file, ",%llu", row.*metric.m_row);

			// a faulted frame keeps every field the renderer reported. without a snapshot they all stay empty
			const char* fault = frame_fault(row);
			if (row.m_has_stats) {
				const s_frame_stats& stats = row.m_stats;
				std::fprintf(file, ",%d,%s,%llu", fault ? 0 : 1, fault ? fault : "", stats.m_frame_id);
				for (const s_metric& metric : stat_metrics)
					std::fprintf(file, ",%llu", stats.*metric.m_stat);
				std::fprintf(file, ",%d,%d,%d,%d", stats.m_submitted ? 1 : 0, stats.m_presented ? 1 : 0, stats.m_abandoned ? 1 : 0,
					stats.m_skipped ? 1 : 0);
				if (stats.m_gpu_valid)
					std::fprintf(file, ",%llu,%llu", stats.m_gpu_frame_id, stats.m_gpu_ns);
				else
					std::fputs(",,", file);
				std::fprintf(file, ",%llu", stats.m_gpu_missing);
			} else {
				if (row.m_stats_on)
					std::fprintf(file, ",0,%s,", fault);
				else
					std::fputs(",,,", file);
				for (size_t i = 0; i < std::size(stat_metrics) + 7; ++i)
					std::fputc(',', file);
			}

			if (row.m_gpu == gpu_state::valid)
				std::fprintf(file, ",%s,%llu\n", gpu_state_name(row.m_gpu), row.m_gpu_ns);
			else
				std::fprintf(file, ",%s,\n", gpu_state_name(row.m_gpu));
		}
		return close_output(owner);
	}

	bool write_summary(const s_options& options, const std::vector<s_frame_row>& rows, c_meta& meta) {
		file_ptr owner = open_output(output_path(options, L"_summary.csv"));
		if (!owner)
			return false;

		std::FILE* file = owner.get();
		std::fputs("run,backend,workload,metric,unit,stats,block,count,excluded,min,mean,median,p90,p95,p99,max,stddev\n", file);

		const std::string prefix = row_prefix(options);
		std::vector<uint64_t> values;
		std::vector<int> off_blocks, on_blocks;
		for (const bool stats_on : { false, true }) {
			std::vector<int> blocks{ -1 };
			for (const s_frame_row& row : rows) {
				const int block = static_cast<int>(row.m_block);
				if (row.m_phase == frame_phase::measure && row.m_stats_on == stats_on && blocks.back() != block)
					blocks.push_back(block);
			}
			(stats_on ? on_blocks : off_blocks).assign(blocks.begin() + 1, blocks.end());

			for (const int block : blocks) {
				const s_selection selection = select(rows, stats_on, block);
				for (const s_metric& metric : bench_metrics)
					write_distribution(file, prefix, metric, stats_on, block, selection, values);
				if (!stats_on)
					continue;
				for (const s_metric& metric : stat_metrics)
					write_distribution(file, prefix, metric, stats_on, block, selection, values);
				write_distribution(file, prefix, work_metric, stats_on, block, selection, values);
				write_distribution(file, prefix, gpu_metric, stats_on, block, selection, values);
			}
		}

		uint64_t measured[2]{}, invalid = 0, mismatched = 0, not_presented = 0, unmeasured = 0, gpu[4]{}, reported_missing = 0;
		uint64_t instances = 0, draw_calls = 0;
		uint64_t signature = 0xCBF29CE484222325ull;
		const auto mix = [&](uint64_t value) {
			for (int i = 0; i < 8; ++i) {
				signature ^= (value >> (i * 8)) & 0xFF;
				signature *= 0x100000001B3ull;
			}
		};
		for (const s_frame_row& row : rows) {
			if (row.m_has_stats)
				reported_missing = row.m_stats.m_gpu_missing;

			const char* fault = frame_fault(row);
			if (row.m_phase != frame_phase::measure) {
				if (fault)
					++unmeasured;
				continue;
			}

			++measured[row.m_stats_on ? 1 : 0];
			if (!row.m_stats_on)
				continue;

			++gpu[static_cast<size_t>(row.m_gpu)];
			if (fault) {
				++invalid;
				if (row.m_has_stats && row.m_stats.m_frame_id != row.m_begin_index)
					++mismatched;
				if (fault == not_presented_fault)
					++not_presented;
				continue;
			}

			instances += row.m_stats.m_instances;
			draw_calls += row.m_stats.m_draw_calls;
			if (!on_blocks.empty() && row.m_block == static_cast<uint32_t>(on_blocks.front())) {
				mix(row.m_scene_frame);
				mix(row.m_stats.m_instances);
				mix(row.m_stats.m_commands);
			}
		}

		meta.add("measured_frames_off", measured[0]);
		meta.add("measured_frames_on", measured[1]);
		meta.add("invalid_frames_on", invalid);
		meta.add("frame_id_mismatches_on", mismatched);
		meta.add("not_presented_frames_on", not_presented);
		meta.add("faulted_frames_unmeasured_on", unmeasured);
		meta.add("gpu_valid_frames", gpu[static_cast<size_t>(gpu_state::valid)]);
		meta.add("gpu_unresolved_frames", gpu[static_cast<size_t>(gpu_state::unresolved)]);
		meta.add("gpu_no_snapshot_frames", gpu[static_cast<size_t>(gpu_state::none)]);
		meta.add("gpu_missing_reported_total", reported_missing);
		meta.add("sum_instances_on", instances);
		meta.add("sum_draw_calls_on", draw_calls);

		char text[32];
		std::snprintf(text, sizeof(text), "%016llx", signature);
		meta.add("workload_signature", text);

		// on minus off of the same frame sequence per phase of this program's clock, pooled and then for each block pair in run
		// order. a difference between two modes, not a cost: the profiled path also changes how end_frame blocks
		for (const s_metric& metric : bench_metrics) {
			if (unit_of(metric.m_name) != std::string_view("ns"))
				continue;

			const std::string key = std::string("stats_on_minus_off_median_") + metric.m_name;
			const auto add_difference = [&](int off_block, int on_block, const std::string& name) {
				double off = 0., on = 0.;
				if (!median_of(rows, false, off_block, metric, off) || !median_of(rows, true, on_block, metric, on))
					return;
				std::snprintf(text, sizeof(text), "%.1f", on - off);
				meta.add(name, text);
			};
			add_difference(-1, -1, key);
			for (size_t i = 0; i < (std::min)(off_blocks.size(), on_blocks.size()); ++i)
				add_difference(off_blocks[i], on_blocks[i], key + "_blocks_" + std::to_string(off_blocks[i]) + "_" + std::to_string(on_blocks[i]));
		}

		const std::pair<const s_metric*, bool> medians[] = { { &total_metric, false }, { &total_metric, true }, { &stat_metrics[0], true }, { &work_metric, true }, { &gpu_metric, true } };
		for (const auto& [metric, stats_on] : medians) {
			double median = 0.;
			if (!median_of(rows, stats_on, -1, *metric, median))
				continue;
			std::snprintf(text, sizeof(text), "%.1f", median);
			meta.add(std::string("median_") + metric->m_name + (stats_on ? "_on" : "_off"), text);
		}

		// how coarse the gpu samples are: the values that each hold at least 1% of them and the largest step all of those lie
		// on. rare values are left out, one stray sample would otherwise set the step
		distribute(select(rows, true, -1), gpu_metric, values);
		uint64_t common = 0, held = 0, step = 0, previous = 0;
		for (size_t i = 0, end = 0; i < values.size(); i = end) {
			for (end = i; end < values.size() && values[end] == values[i];)
				++end;
			if ((end - i) * 100 < values.size())
				continue;
			if (common)
				step = std::gcd(step, values[i] - previous);
			previous = values[i];
			held += end - i;
			++common;
		}
		if (!values.empty()) {
			meta.add("gpu_ns_common_values", common);
			meta.add("gpu_ns_common_samples", held);
			meta.add("gpu_ns_common_step", step);
		}
		return close_output(owner);
	}

	int report_outcome(const s_options& options, const std::vector<s_frame_row>& rows, bool device_lost, bool truncated) {
		size_t faults = 0, not_presented = 0, unmeasured = 0;
		s_present_watch watch;
		for (const s_frame_row& row : rows) {
			watch.add(row);
			const char* fault = frame_fault(row);
			if (!fault)
				continue;
			if (row.m_phase != frame_phase::measure) {
				++unmeasured;
				continue;
			}
			++faults;
			if (fault == not_presented_fault)
				++not_presented;
		}

		const char* run = options.m_run.c_str();
		if (const auto* peak = watch.m_peak) {
			std::printf("Present %s: stats-on attempts=%zu >=100ms=%zu (S_OK=%zu) peak_ns=%llu phase=%s begin_index=%llu "
				"peak_S_OK=%d [0.5,100)ms/<100ms=%zu/%zu\n", run, watch.m_attempts, watch.m_long, watch.m_long_ok,
				peak->m_stats.m_present_ns, phase_name(peak->m_phase), peak->m_begin_index, peak->m_stats.m_presented,
				watch.m_pressure, watch.m_attempts - watch.m_long);
		} else {
			std::printf("Present %s: no timed stats-on attempts\n", run);
		}
		if (unmeasured)
			std::printf("NOTE %s: %zu warmup, settle or drain frames have a fault, see the fault column of the frames file\n", run, unmeasured);
		if (device_lost) {
			std::printf("FAIL %s: the device was lost or the window died after %zu frames\n", run, rows.size());
			return exit_failed;
		}
		if (truncated) {
			std::printf("LIMIT %s: stopped by --max-seconds after %zu frames, the outputs are partial\n", run, rows.size());
			return exit_time_limit;
		}
		if (faults) {
			std::printf("FAIL %s: %zu measured frames are out of the distributions, %zu of them submitted but not presented; see the "
				"fault column of the frames file\n", run, faults, not_presented);
			return exit_failed;
		}
		std::printf("DONE %s: %zu frames\n", run, rows.size());
		return exit_passed;
	}
}
