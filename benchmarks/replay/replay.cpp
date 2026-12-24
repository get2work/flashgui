#include "../bench.h"
#include "../../flashgui/backend.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

// what recording costs with draw calls and with a c_draw_batch, for a backend that only copies the stream. no window, no device,
// so it measures the cpu work of the renderer and nothing of an upload or a draw. see README.md
namespace {
	using namespace fgui;
	using namespace fgui::bench;
	using clock_type = std::chrono::steady_clock;

	constexpr int warmup = 60, frames_per_block = 50, blocks = 24;

	double nanoseconds(clock_type::duration duration) { return std::chrono::duration<double, std::nano>(duration).count(); }

	class c_sink final : public c_backend {
	public:
		void begin_frame() override {}
		void submit(const s_draw_list& list) override {
			m_target.resize((std::max)(m_target.size(), list.instances.size()));
			const auto start = clock_type::now();
			std::memcpy(static_cast<void*>(m_target.data()), list.instances.data(), list.instances.size() * sizeof(s_shape_instance));
			m_copy_ns += nanoseconds(clock_type::now() - start);
			m_instances = list.instances.size();
			m_commands = static_cast<size_t>(std::count_if(list.cmds.begin(), list.cmds.end(), [](const s_draw_cmd& cmd) { return cmd.instance_count != 0; }));
		}
		void end_frame() override {}
		void abandon_frame() override {}
		void post_present() override {}
		texture_handle create_texture(uint32_t, uint32_t, const uint8_t*) override { return m_next_texture++; }
		void destroy_texture(texture_handle) override {}
		uint32_t texture_free_count() const override { return 0; }
		void release_resources() override {}
		void resize(uint32_t, uint32_t) override {}
		void wait_for_gpu() override {}
		void shutdown() override {}
		uint32_t get_width() const override { return 800; }
		uint32_t get_height() const override { return 600; }
		bool is_device_lost() const override { return false; }
		void set_vsync(bool) override {}

		std::vector<s_shape_instance> m_target;
		double m_copy_ns = 0.;
		size_t m_instances = 0, m_commands = 0;

	private:
		texture_handle m_next_texture = 2;
	};

	c_sink* sink = nullptr;

	double middle(std::vector<double>& values) {
		std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(values.size() / 2), values.end());
		return values[values.size() / 2];
	}

	struct s_result {
		std::vector<double> m_record, m_copy; // mean of each block, finer than a tick of the clock
		std::vector<double> m_single;         // each frame
		uint64_t m_allocations = 0;
		size_t m_instances = 0, m_commands = 0;
	};

	template <typename fn>
	void run_blocks(s_result& result, int count, fn&& draw) {
		uint64_t frame = 0;
		const auto one = [&] {
			render->begin_frame();
			const auto before = alloc_counters().m_count;
			const auto start = clock_type::now();
			draw(frame++);
			const double ns = nanoseconds(clock_type::now() - start);
			result.m_allocations = alloc_counters().m_count - before;
			render->end_frame();
			return ns;
		};
		for (int i = 0; i < warmup; ++i)
			one();
		uint64_t allocations = 0;
		for (int block = 0; block < count; ++block) {
			double total = 0.;
			sink->m_copy_ns = 0.;
			for (int i = 0; i < frames_per_block; ++i) {
				const double ns = one();
				total += ns;
				allocations += result.m_allocations;
				result.m_single.push_back(ns);
			}
			result.m_record.push_back(total / frames_per_block);
			result.m_copy.push_back(sink->m_copy_ns / frames_per_block);
		}
		result.m_allocations = allocations;
		result.m_instances = sink->m_instances;
		result.m_commands = sink->m_commands;
	}

	void print(const std::string& name, s_result& result) {
		std::sort(result.m_single.begin(), result.m_single.end());
		std::printf("%-34s %9zu %6zu %10.2f %10.2f %8.2f %7llu\n", name.c_str(), result.m_instances, result.m_commands, middle(result.m_record) / 1000.,
			result.m_single[result.m_single.size() * 95 / 100] / 1000., middle(result.m_copy) / 1000., static_cast<unsigned long long>(result.m_allocations));
	}

	// a b b a, so that a drift of the machine does not read as a difference
	template <typename fn>
	void compare(const std::string& name, const std::string& other, fn&& run) {
		s_result results[2];
		for (const int which : { 0, 1, 1, 0 })
			run(which, results[which]);
		if (results[0].m_instances != results[1].m_instances || results[0].m_commands != results[1].m_commands)
			throw std::runtime_error(name + ": not the same work");
		print(name, results[0]);
		print(other, results[1]);
	}

	void compare_workloads(const char* single, const char* batch, uint32_t rows) {
		compare(single, batch, [&](int which, s_result& result) {
			const auto* workload = find_workload(which ? batch : single);
			s_options options;
			options.m_count = rows;
			workload->m_setup(options);
			run_blocks(result, blocks / 2, workload->m_draw);
		});
	}

	float top(size_t i) { return static_cast<float>(i % 24 * 24); }

	void compare_quads(size_t count) {
		std::vector<s_fill_desc> quads;
		c_draw_batch batch;
		for (size_t i = 0; i < count; ++i) {
			quads.push_back({ s_rectf::from_extent({ static_cast<float>(i % 700), top(i) }, { 20.f, 20.f }), { 0.2f, 0.3f, 0.4f, 1.f }, 0.f, pixel_snap::nearest });
			batch.add_quad(quads.back());
		}
		compare("quads alone, single", "quads alone, batch", [&](int which, s_result& result) {
			run_blocks(result, blocks / 2, [&](uint64_t) {
				if (which)
					return render->draw_batch(batch);
				for (const auto& quad : quads)
					render->draw_quad_desc(quad);
			});
		});
	}

	// texts of 14 glyphs, a share of them changes in every frame. full: the batch is filled anew
	void compare_texts(size_t count, size_t changed, bool full = false) {
		std::vector<std::string> names[2];
		for (size_t i = 0; i < count; ++i) {
			names[0].push_back("Row number " + std::to_string(10000 + i));
			names[1].push_back("Row number " + std::to_string(20000 + i));
		}
		const auto describe = [](size_t i) { return s_text_desc{ L"Verdana", 14.f, { 40.f, top(i) } }; };
		c_draw_batch batch;
		std::vector<c_batch_item> items;
		std::vector<uint8_t> shown(count);
		for (size_t i = 0; i < count; ++i)
			items.push_back(batch.add_text(names[0][i], describe(i)));
		const std::string label = full ? "filled anew" : std::to_string(changed) + " changed";
		compare("texts, " + label + ", single", "texts, " + label + ", batch", [&](int which, s_result& result) {
			run_blocks(result, blocks / 2, [&](uint64_t frame) {
				if (full && which) {
					batch.clear();
					for (size_t i = 0; i < count; ++i)
						batch.add_text(names[frame % 2][i], describe(i));
					return render->draw_batch(batch);
				}
				for (size_t k = 0; k < changed; ++k) {
					const size_t i = (static_cast<size_t>(frame) * changed + k) % count;
					shown[i] ^= 1;
					if (which)
						batch.set_text(items[i], names[shown[i]][i]);
				}
				if (which)
					return render->draw_batch(batch);
				for (size_t i = 0; i < count; ++i)
					render->draw_text_desc(names[full ? frame % 2 : shown[i]][i], describe(i));
			});
		});
	}

	// what is outside of the view costs its area test only
	void measure_culled() {
		c_draw_batch batch;
		for (int i = 0; i < 100000; ++i)
			batch.add_quad({ s_rectf::from_extent({ 0.f, static_cast<float>(i) * 20.f }, { 100.f, 20.f }), {}, 0.f, pixel_snap::nearest });
		s_result result;
		// scale 0.25 keeps the far end within the limit of coordinates
		render->set_dpi_scale(0.25f);
		run_blocks(result, blocks, [&](uint64_t) { render->draw_batch(batch, { 0.f, -800000.f }); });
		render->set_dpi_scale(1.f);
		print("100,000 quads, most out of view", result);
	}
}

int main() {
	try {
		auto backend = std::make_unique<c_sink>();
		sink = backend.get();
		render = std::make_unique<c_renderer>(std::move(backend));
		render->initialize();
		std::printf("us per frame: record = median of blocks of %d frames, p95 = of single frames, copy = memcpy of the stream to ordinary memory\n", frames_per_block);
		std::printf("%-34s %9s %6s %10s %10s %8s %7s\n", "scene", "instances", "draws", "record", "p95", "copy", "allocs");
		for (const uint32_t rows : { 40u, 200u, 952u }) {
			compare_workloads("rows_single", "rows_batch", rows);
			compare_workloads("rows_single_change", "rows_batch_change", rows);
		}
		for (const size_t count : { size_t(840), size_t(4200), size_t(20000) })
			compare_quads(count);
		compare_texts(300, 0);
		compare_texts(300, 3);
		compare_texts(300, 30);
		compare_texts(300, 150);
		compare_texts(300, 300);
		compare_texts(300, 0, true);
		measure_culled();
		render.reset();
		return 0;
	} catch (const s_skip& skip) {
		std::printf("SKIP %s\n", skip.m_reason.c_str());
		return exit_skipped;
	} catch (const std::exception& error) {
		std::printf("FAIL %s\n", error.what());
		return exit_failed;
	}
}
