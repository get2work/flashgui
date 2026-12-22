#include "../bench.h"
#include <backend.h>
#include <algorithm>
#include <charconv>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <stdexcept>

namespace {
	using namespace fgui;
	using namespace fgui::bench;

	constexpr uint32_t warmup = 120;
	constexpr uint32_t settle = 16;
	static_assert(sizeof(s_shape_instance) == 76 && std::is_trivially_copyable_v<s_shape_instance>);

	void check(bool ok, const char* message) {
		if (!ok)
			throw std::runtime_error(message);
	}

	uint64_t number(std::string_view text) {
		uint64_t value = 0;
		const auto end = text.data() + text.size();
		const auto result = std::from_chars(text.data(), end, value);
		check(result.ec == std::errc{} && result.ptr == end, "invalid unsigned integer");
		return value;
	}

	int64_t ticks() {
		LARGE_INTEGER value{};
		check(QueryPerformanceCounter(&value) != 0, "QPC failed");
		return value.QuadPart;
	}

	uint64_t stream_hash(const s_draw_list& list) {
		uint64_t hash = 14695981039346656037ull;
		const auto add = [&](const auto& value) {
			const auto* data = reinterpret_cast<const unsigned char*>(&value);
			for (size_t i = 0; i < sizeof(value); ++i)
				hash = (hash ^ data[i]) * 1099511628211ull;
		};
		for (const auto& shape : list.instances)
			add(shape);
		for (const auto& cmd : list.cmds) {
			// exclude the padding after texture
			add(cmd.texture);
			add(cmd.scissor.left);
			add(cmd.scissor.top);
			add(cmd.scissor.right);
			add(cmd.scissor.bottom);
			add(cmd.first_instance);
			add(cmd.instance_count);
		}
		return hash;
	}

	class c_sink final : public c_backend {
	public:
		c_sink(size_t instances, size_t commands) {
			m_copy.instances.resize(instances);
			m_copy.cmds.resize(commands);
		}

		void begin_frame() override {
			check(!m_open && !m_received, "overlapping frame");
			m_open = true;
		}

		void submit(const s_draw_list& list) override {
			check(m_open && !m_received, "unexpected sink submit");
			check(list.instances.size() == m_copy.instances.size() && list.cmds.size() == m_copy.cmds.size(), "wrong draw counts");
			// the renderer clears both vectors before end_frame returns
			std::copy(list.instances.begin(), list.instances.end(), m_copy.instances.begin());
			std::copy(list.cmds.begin(), list.cmds.end(), m_copy.cmds.begin());
			m_capacity = list.instances.capacity() * sizeof(s_shape_instance) + list.cmds.capacity() * sizeof(s_draw_cmd);
			m_received = true;
		}

		void end_frame() override {
			check(m_open && m_received, "sink missed submit");
			if (auto* stats = frame_stats())
				stats->m_submitted = true; // cpu sink only, no draws issued or presented
			m_open = false;
		}

		const s_draw_list& take() {
			check(!m_open && m_received, "missing sink frame");
			m_received = false;
			return m_copy;
		}

		uint64_t capacity() const { return m_capacity; }
		void abandon_frame() override { m_open = m_received = false; }
		void post_present() override { throw std::runtime_error("unexpected presentation"); }
		texture_handle create_texture(uint32_t, uint32_t, const uint8_t*) override { throw std::runtime_error("unexpected texture"); }
		void destroy_texture(texture_handle) override { throw std::runtime_error("unexpected texture release"); }
		uint32_t texture_free_count() const override { return 0; }
		void release_resources() override {}
		void resize(uint32_t, uint32_t) override { throw std::runtime_error("unexpected resize"); }
		void wait_for_gpu() override { throw std::runtime_error("unexpected wait"); }
		void shutdown() override {}
		uint32_t get_width() const override { return 800; }
		uint32_t get_height() const override { return 600; }
		bool is_device_lost() const override { return false; }
		void set_vsync(bool) override { throw std::runtime_error("unexpected vsync"); }

	private:
		s_draw_list m_copy;
		uint64_t m_capacity = 0;
		bool m_open = false;
		bool m_received = false;
	};

	class c_fixture {
	public:
		c_fixture() {
			check(!window && !render, "globals in use");
			const auto module = GetModuleHandleW(nullptr);
			check(module != nullptr, "missing module");
			m_handle.reset(CreateWindowExW(0, L"STATIC", nullptr, 0, 0, 0, 800, 600, HWND_MESSAGE, nullptr, module, nullptr));
			check(m_handle != nullptr, "message window creation failed");
			window = std::make_unique<c_window>(false, GetCurrentProcessId(), module, m_handle.get());
		}

		~c_fixture() {
			if (render)
				render->abandon_frame();
			render.reset();
			window.reset();
		}

	private:
		std::unique_ptr<std::remove_pointer_t<HWND>, decltype(&DestroyWindow)> m_handle{ nullptr, DestroyWindow };
	};

	struct s_row {
		uint32_t m_block = 0;
		const char* m_phase = "warmup";
		uint32_t m_scene = 0;
		int m_label = -1;
		bool m_on = false;
		int64_t m_begin = 0;
		int64_t m_recording = 0;
		int64_t m_recorded = 0;
		int64_t m_end = 0;
		uint64_t m_allocs = 0;
		uint64_t m_bytes = 0;
		uint64_t m_capacity = 0;
		uint64_t m_stats_id = 0;
	};

	void verify(const s_draw_list& list, const s_draw_list& reference) {
		if (!list.instances.empty())
			check(std::memcmp(list.instances.data(), reference.instances.data(), list.instances.size() * sizeof(s_shape_instance)) == 0,
				"instance stream changed");
		for (size_t i = 0; i < list.cmds.size(); ++i) {
			const auto& a = list.cmds[i];
			const auto& b = reference.cmds[i];
			check(a.texture == b.texture && a.scissor == b.scissor && a.first_instance == b.first_instance &&
				a.instance_count == b.instance_count, "command stream changed");
		}
	}

	void run(const s_options& options, std::string_view mode, std::string_view order) {
		const auto* workload = find_workload(options.m_workload);
		check(workload != nullptr, "missing workload");
		const uint32_t commands = options.m_workload == "quads_large" ? 1 : options.m_count;
		c_fixture fixture;
		auto backend = std::make_unique<c_sink>(options.m_count, commands);
		auto& sink = *backend;
		render = std::make_unique<c_renderer>(std::move(backend));
		render->initialize();
		workload->m_setup(options);

		LARGE_INTEGER frequency{};
		check(QueryPerformanceFrequency(&frequency) && frequency.QuadPart > 0, "no QPC frequency");
		std::vector<s_row> rows(warmup + order.size() * (settle + options.m_frames));
		s_draw_list reference;
		const auto loop_start = ticks();
		for (size_t i = 0; i < rows.size(); ++i) {
			auto& row = rows[i];
			if (i < warmup) {
				row.m_on = i < warmup / 2;
				row.m_scene = static_cast<uint32_t>(i);
			} else {
				const uint32_t index = static_cast<uint32_t>(i - warmup);
				row.m_block = 1 + index / (settle + options.m_frames);
				row.m_scene = index % (settle + options.m_frames);
				row.m_phase = row.m_scene < settle ? "settle" : "measure";
				row.m_label = order[row.m_block - 1] - '0';
				row.m_on = mode == "aa_on" || (mode == "ab" && row.m_label == 1);
			}
			if (!row.m_scene || i == warmup / 2)
				render->set_frame_stats(row.m_on);
			const auto before = alloc_counters();
			row.m_begin = ticks();
			render->begin_frame();
			row.m_recording = ticks();
			workload->m_draw(row.m_scene);
			row.m_recorded = ticks();
			render->end_frame();
			row.m_end = ticks();
			const auto after = alloc_counters();

			row.m_allocs = after.m_count - before.m_count;
			row.m_bytes = after.m_bytes - before.m_bytes;
			check(!i || (!row.m_allocs && !row.m_bytes), "allocation after first warmup");
			const auto& list = sink.take();
			row.m_capacity = sink.capacity();
			if (!i) {
				reference = list;
				check(!options.m_count || (row.m_allocs && row.m_bytes), "allocation counter inactive");
			} else {
				check(row.m_capacity == rows.front().m_capacity, "draw capacity changed");
				verify(list, reference);
			}
			s_frame_stats stats{};
			check(render->get_frame_stats(stats) == row.m_on, "wrong statistics state");
			if (row.m_on) {
				check(stats.m_frame_id == i + 1 && stats.m_submitted && !stats.m_abandoned && !stats.m_skipped &&
					!stats.m_presented && !stats.m_present_ns && !stats.m_gpu_valid && !stats.m_gpu_wait_ns &&
					!stats.m_dropped_instances && !stats.m_draw_calls && !stats.m_drawn_instances && !stats.m_upload_bytes &&
					stats.m_instances == list.instances.size() && stats.m_commands == list.cmds.size() &&
					stats.m_draw_list_capacity_bytes == row.m_capacity, "wrong sink statistics");
				row.m_stats_id = stats.m_frame_id;
			}
		}
		const auto elapsed = ticks() - loop_start;
		const auto hash = stream_hash(reference);
		std::cout << "workload,seed,mode,order,begin_index,block,phase,scene_frame,label,stats_on,stats_id,instances,commands,"
			"stream_hash,capacity_bytes,allocs,alloc_bytes,qpc_hz,loop_start,loop_ticks,t_begin,t_recording,t_recorded,t_end,"
			"begin_ticks,record_ticks,end_sink_ticks,elapsed_ticks\n";
		size_t index = 0;
		for (const auto& row : rows) {
			std::cout << options.m_workload << ',' << options.m_seed << ',' << mode << ',' << order << ',' << ++index << ','
				<< row.m_block << ',' << row.m_phase << ',' << row.m_scene << ',' << row.m_label << ',' << row.m_on << ','
				<< row.m_stats_id << ',' << reference.instances.size() << ',' << reference.cmds.size() << ',' << hash << ','
				<< row.m_capacity << ',' << row.m_allocs << ',' << row.m_bytes << ',' << frequency.QuadPart << ',' << loop_start
				<< ',' << elapsed << ',' << row.m_begin << ',' << row.m_recording << ',' << row.m_recorded << ',' << row.m_end
				<< ',' << row.m_recording - row.m_begin << ',' << row.m_recorded - row.m_recording << ','
				<< row.m_end - row.m_recorded << ',' << row.m_end - row.m_begin << '\n';
		}
		check(std::cout.flush().good(), "CSV export failed");
	}
}

int main(int argc, char** argv) {
	try {
		check(argc == 7, "usage: recording workload count seed mode order frames");
		s_options options;
		options.m_workload = argv[1];
		const auto count = number(argv[2]);
		options.m_seed = number(argv[3]);
		const std::string_view mode = argv[4], order = argv[5];
		const auto frames = number(argv[6]);
		check((options.m_workload == "empty" && count == 0) ||
			((options.m_workload == "quads_large" || options.m_workload == "alt_clips") && count >= 2 && count <= 100000),
			"invalid workload or count");
		check(mode == "ab" || mode == "aa_off" || mode == "aa_on", "invalid mode");
		check(order == "0110" || order == "1001", "invalid order");
		check(frames && frames <= 10000, "invalid frames");
		options.m_count = static_cast<uint32_t>(count);
		options.m_frames = static_cast<uint32_t>(frames);
		run(options, mode, order);
		return 0;
	} catch (const std::exception& error) {
		std::fprintf(stderr, "recording: %s\n", error.what());
		return 1;
	}
}
