#include "hosted_dx12_cases.h"
#include <flashgui_dx11.h>
#include <flashgui/path.h>
#include "../flashgui/backend.h"
#include "../flashgui/resources.h"
#include "unpaced.h"
#include <crtdbg.h>
#include <cmath>
#include <cstring>
#include <limits>
#include <new>
#include <random>

// layers, text weight and metrics, target size and window cursor. the recorded cases run on a cpu backend, the pixel cases on
// hosted warp contexts of both apis
namespace {
	using namespace fgui;
	using namespace fgui::tests;

	constexpr s_rect whole{ 0, 0, 160, 100 };
	constexpr uint32_t text_quad = 5, image_quad = 7, linear_image_quad = 10, nearest_image_quad = 11;

	class c_recorder final : public c_backend {
	public:
		explicit c_recorder(std::vector<s_draw_list>& frames) : m_frames(frames) {}

		void begin_frame() override {
			m_frame_result.m_recording = mode() == render_mode::hosted ? frame_recording::recording : frame_recording::skipped;
		}
		void submit(const s_draw_list& list) override { m_frames.push_back(list); }
		void end_frame() override {}
		void abandon_frame() override {}
		void post_present() override {}
		texture_handle create_texture(uint32_t, uint32_t, const uint8_t*) override {
			++m_uploads;
			return m_next_texture++;
		}
		void destroy_texture(texture_handle) override {}
		uint32_t texture_free_count() const override { return 0; }
		void release_resources() override {}
		void resize(uint32_t, uint32_t) override {}
		void wait_for_gpu() override {}
		void shutdown() override {}
		uint32_t get_width() const override { return m_empty ? 0 : 160; }
		uint32_t get_height() const override { return m_empty ? 0 : 100; }
		bool is_device_lost() const override { return m_lost; }
		void set_vsync(bool) override {}

		void stop(bool stopped) { m_stopped = m_uploads_stopped = stopped; }

		uint32_t m_uploads = 0;
		bool m_empty = false;
		bool m_lost = false;

	private:
		std::vector<s_draw_list>& m_frames;
		texture_handle m_next_texture = 2;
	};

	// one instance as a backend draws it
	struct s_drawn {
		int m_tag = 0;
		texture_handle m_texture = 0; // only if it samples
		s_rect m_scissor;

		bool operator==(const s_drawn& o) const { return m_tag == o.m_tag && m_texture == o.m_texture && m_scissor == o.m_scissor; }
	};
	using sequence = std::vector<s_drawn>;

	sequence replay(const s_draw_list& list) {
		sequence out;
		for (const auto& cmd : list.cmds) {
			for (uint32_t i = 0; i < cmd.instance_count; ++i) {
				const auto& instance = list.instances.at(size_t(cmd.first_instance) + i);
				const auto type = instance.shape_type;
				const bool samples = type == text_quad || type == image_quad || type == linear_image_quad || type == nearest_image_quad;
				out.push_back({ static_cast<int>(instance.pos.x), samples ? cmd.texture : texture_handle(0), cmd.scissor });
			}
		}
		return out;
	}

	std::vector<int> tags(const s_draw_list& list) {
		std::vector<int> out;
		for (const auto& drawn : replay(list))
			out.push_back(drawn.m_tag);
		return out;
	}

	bool same_commands(const s_draw_list& a, const s_draw_list& b) {
		return std::equal(a.cmds.begin(), a.cmds.end(), b.cmds.begin(), b.cmds.end(), [](const s_draw_cmd& x, const s_draw_cmd& y) {
			return x.texture == y.texture && x.scissor == y.scissor && x.first_instance == y.first_instance && x.instance_count == y.instance_count &&
				x.first_index == y.first_index && x.index_count == y.index_count;
		});
	}

	class c_layer_fixture {
	public:
		std::vector<s_draw_list> m_frames;
		c_input m_input;
		c_renderer m_renderer;
		image_handle m_images[2];
		texture_handle m_textures[2];

		c_layer_fixture() : m_renderer(std::make_unique<c_recorder>(m_frames)) {
			m_renderer.initialize();
			for (int i = 0; i < 2; ++i) {
				const uint8_t pixel[] = { 255, 255, 255, 255 };
				m_images[i] = m_renderer.load_image(pixel, 1, 1);
				m_textures[i] = s_backend_access::resources(m_renderer).resolve(m_images[i]);
				FGUI_CHECK(m_textures[i]);
			}
		}
		~c_layer_fixture() { m_renderer.abandon_frame(); }

		c_recorder& backend() { return dynamic_cast<c_recorder&>(*s_backend_access::get(&m_renderer)); }

		// 0 is a plain quad
		void draw(int tag, uint32_t texture = 0) {
			if (texture)
				m_renderer.draw_image(m_images[texture - 1], { tag, 0 }, { 4, 4 });
			else
				m_renderer.draw_quad({ tag, 0 }, { 4, 4 }, opaque);
		}

		const s_draw_list& end() {
			m_renderer.end_frame();
			return m_frames.back();
		}
	};
}

FGUI_TEST(layer_order) {
	c_layer_fixture fixture;
	auto& renderer = fixture.m_renderer;
	renderer.begin_frame();
	fixture.draw(1);
	renderer.begin_layer(2);
	fixture.draw(2);
	renderer.begin_layer(100); // a popup in the middle of its window
	fixture.draw(3);
	renderer.end_layer();
	fixture.draw(4);
	renderer.end_layer();
	fixture.draw(5); // order 0
	renderer.begin_layer(1);
	fixture.draw(6, 1);
	renderer.end_layer();
	renderer.begin_layer(2); // equal orders keep their call order
	fixture.draw(7);
	renderer.end_layer();
	renderer.begin_layer(UINT32_MAX);
	renderer.begin_layer(0); // below the one that encloses it
	fixture.draw(8);
	renderer.end_layer();
	fixture.draw(9);
	renderer.end_layer();
	renderer.end_layer(); // one too many
	fixture.draw(10);
	const auto& list = fixture.end();
	FGUI_CHECK(tags(list) == std::vector<int>({ 1, 5, 8, 10, 6, 2, 4, 7, 3, 9 }));
	// instances stay where they were recorded
	for (int i = 0; i < 10; ++i)
		FGUI_CHECK(list.instances.at(i).pos.x == static_cast<float>(i + 1));

	// a frame that nobody closed properly
	renderer.begin_frame();
	renderer.begin_layer(3);
	fixture.draw(1);
	renderer.begin_layer(2);
	fixture.draw(2);
	FGUI_CHECK(tags(fixture.end()) == std::vector<int>({ 2, 1 }));
	renderer.begin_frame();
	fixture.draw(3);
	const auto& next = fixture.end();
	FGUI_CHECK(tags(next) == std::vector<int>({ 3 }) && next.cmds.size() == 1 && next.cmds[0].scissor == whole);
}

FGUI_TEST(layer_clip) {
	c_layer_fixture fixture;
	auto& renderer = fixture.m_renderer;
	const s_rect outer{ 10, 10, 60, 60 }, inner{ 20, 20, 40, 40 }, popup{ 50, 50, 90, 90 };
	renderer.begin_frame();
	renderer.push_clip_rect({ 10, 10 }, { 50, 50 });
	renderer.push_clip_rect({ 20, 20 }, { 20, 20 });
	fixture.draw(1);
	renderer.begin_layer(1);
	fixture.draw(2);
	renderer.pop_clip_rect(); // the clips of before are out of reach
	renderer.pop_clip_rect();
	fixture.draw(3);
	renderer.push_clip_rect({ 50, 50 }, { 40, 40 });
	fixture.draw(4);
	renderer.begin_layer(2);
	fixture.draw(5);
	renderer.push_clip_rect_f(s_rectf::from_edges(20, 20, 40, 40));
	renderer.push_clip_rect({ 0, 0 }, { 1, 1 }); // left open
	renderer.end_layer();
	fixture.draw(6);
	renderer.end_layer();
	fixture.draw(7);
	renderer.pop_clip_rect();
	fixture.draw(8);
	renderer.pop_clip_rect();
	fixture.draw(9);
	renderer.pop_clip_rect();
	fixture.draw(10);

	// an empty clip hides the window, not its popup
	renderer.push_clip_rect({ 0, 0 }, { 0, 0 });
	fixture.draw(11);
	renderer.begin_layer(3);
	fixture.draw(12);
	renderer.draw_text_desc("H", { L"Verdana", 16, { 70, 0 } });
	renderer.end_layer();
	fixture.draw(13);
	renderer.draw_text_desc("H", { L"Verdana", 16, { 80, 0 } });
	const auto drawn = replay(fixture.end());
	const auto text = drawn.back();
	const sequence expected{ { 1, 0, inner }, { 7, 0, inner }, { 8, 0, outer }, { 9, 0, whole }, { 10, 0, whole },
		{ 2, 0, whole }, { 3, 0, whole }, { 4, 0, popup }, { 6, 0, popup }, { 5, 0, whole }, { 12, 0, whole }, text };
	FGUI_CHECK(drawn == expected && text.m_texture && text.m_tag >= 70 && text.m_tag < 80 && text.m_scissor == whole);
}

FGUI_TEST(layer_single) {
	c_layer_fixture fixture;
	auto& renderer = fixture.m_renderer;
	const auto draw = [&](int begin, int end) {
		renderer.begin_frame();
		for (int i = 0; i < 12; ++i) {
			if (i == begin)
				renderer.begin_layer(1);
			if (i == end)
				renderer.end_layer();
			if (i % 5 == 3)
				renderer.push_clip_rect({ 5, 5 }, { 50, 50 });
			fixture.draw(i + 1, i % 3 == 1 ? i % 2 + 1 : 0);
			if (i % 5 == 3)
				renderer.pop_clip_rect();
		}
		if (end >= 12)
			renderer.end_layer();
		renderer.end_frame();
	};
	renderer.set_frame_stats(true);
	draw(-1, -1);
	const auto plain = fixture.m_frames.at(0);
	for (int begin = 0; begin < 12; ++begin) {
		draw(begin, 12);
		const auto& layered = fixture.m_frames.back();
		s_frame_stats stats{};
		FGUI_CHECK(replay(layered) == replay(plain) && layered.cmds.size() == plain.cmds.size());
		FGUI_CHECK(renderer.get_frame_stats(stats) && stats.m_commands == plain.cmds.size() && stats.m_instances == 12);
	}

	// empty layers change nothing at all
	renderer.begin_frame();
	renderer.begin_layer(4);
	renderer.begin_layer(5);
	renderer.end_layer();
	renderer.end_layer();
	renderer.end_frame();
	FGUI_CHECK(fixture.m_frames.back().cmds.empty() && fixture.m_frames.back().instances.empty());
	renderer.begin_frame();
	renderer.merge_layers(); // nothing to do
	fixture.draw(1);
	renderer.merge_layers();
	fixture.draw(2);
	renderer.end_layer();
	const auto& untouched = fixture.end();
	FGUI_CHECK(untouched.cmds.size() == 1 && untouched.cmds[0].instance_count == 2);
}

// enough runs that sorting has to move equal orders past each other
FGUI_TEST(layer_many_runs) {
	c_layer_fixture fixture;
	auto& renderer = fixture.m_renderer;
	std::vector<int> expected, layered[3];
	renderer.begin_frame();
	for (int i = 0; i < 400; ++i) {
		const uint32_t order = i * 7 % 3;
		renderer.begin_layer(order);
		fixture.draw(2 * i);
		renderer.end_layer();
		fixture.draw(2 * i + 1); // order 0
		layered[order].push_back(2 * i);
		layered[0].push_back(2 * i + 1);
	}
	for (const auto& each : layered)
		expected.insert(expected.end(), each.begin(), each.end());
	FGUI_CHECK(tags(fixture.end()) == expected);
}

// what the backend gets to draw, not the empty command that later draws may join
FGUI_TEST(layer_commands) {
	c_layer_fixture fixture;
	auto& renderer = fixture.m_renderer;
	const auto draw_window = [&](int tag, bool popup) {
		renderer.begin_layer(1);
		fixture.draw(tag);
		if (popup) {
			renderer.begin_layer(9);
			fixture.draw(tag + 1);
			renderer.end_layer();
		}
		renderer.end_layer();
	};
	renderer.set_frame_stats(true);
	renderer.begin_frame();
	draw_window(1, true);
	draw_window(3, false);
	const auto& list = fixture.end();
	s_frame_stats stats{};
	FGUI_CHECK(tags(list) == std::vector<int>({ 1, 3, 2 }) && list.cmds.size() == 4 && !list.cmds.back().instance_count);
	FGUI_CHECK(renderer.get_frame_stats(stats) && stats.m_commands == 3 && stats.m_instances == 3);
}

FGUI_TEST(layer_after_merge) {
	c_layer_fixture fixture;
	auto& renderer = fixture.m_renderer;
	renderer.begin_frame();
	renderer.begin_layer(2);
	fixture.draw(1);
	renderer.end_layer();
	renderer.begin_layer(1);
	fixture.draw(2);
	renderer.end_layer();
	renderer.merge_layers();
	// the last command is not where the stream ends, this may not join it
	fixture.draw(3);
	renderer.begin_layer(1);
	fixture.draw(4);
	renderer.end_layer();
	fixture.draw(5);
	const auto first = tags(fixture.end());
	FGUI_CHECK(first == std::vector<int>({ 2, 1, 3, 5, 4 }));

	// merged inside of a layer, which goes on above everything drawn so far
	renderer.begin_frame();
	renderer.push_clip_rect({ 10, 10 }, { 50, 50 });
	renderer.begin_layer(5);
	fixture.draw(1);
	renderer.begin_layer(3);
	fixture.draw(2);
	renderer.merge_layers();
	fixture.draw(3);
	renderer.end_layer();
	fixture.draw(4);
	renderer.end_layer();
	fixture.draw(5);
	const auto drawn = replay(fixture.end());
	const sequence expected{ { 2, 0, whole }, { 1, 0, whole }, { 5, 0, { 10, 10, 60, 60 } }, { 3, 0, whole }, { 4, 0, whole } };
	FGUI_CHECK(drawn == expected);
}

FGUI_TEST(layer_abandon) {
	c_layer_fixture fixture;
	auto& renderer = fixture.m_renderer;
	const auto open = [&] {
		renderer.begin_frame();
		renderer.push_clip_rect({ 10, 10 }, { 20, 20 });
		renderer.begin_layer(2);
		fixture.draw(1);
		renderer.begin_layer(1);
		fixture.draw(2);
	};
	const auto check_clean = [&] {
		renderer.pop_clip_rect();
		renderer.end_layer();
		fixture.draw(3);
		fixture.draw(4);
		const auto& list = fixture.end();
		FGUI_CHECK(tags(list) == std::vector<int>({ 3, 4 }) && list.instances.size() == 2);
		FGUI_CHECK(list.cmds.size() == 1 && list.cmds[0].scissor == whole);
	};
	open();
	renderer.abandon_frame();
	FGUI_CHECK(fixture.m_frames.empty());

	// between frames nothing is recorded
	renderer.begin_layer(7);
	fixture.draw(5);
	renderer.merge_layers();
	renderer.end_layer();
	renderer.begin_frame();
	check_clean();
	open();
	renderer.begin_frame(); // forgets the open one
	check_clean();
	FGUI_CHECK(fixture.m_frames.size() == 2);
}

FGUI_TEST(layer_skipped) {
	c_layer_fixture fixture;
	auto& renderer = fixture.m_renderer;
	auto& backend = fixture.backend();
	const s_text_desc cached{ L"Verdana", 16 }, fresh{ L"Verdana", 20 };
	s_text_metrics metrics;
	FGUI_CHECK(renderer.get_text_metrics(cached, metrics));
	const auto uploads = backend.m_uploads;
	const auto& draws = s_backend_access::draws(renderer);
	const auto record = [&] {
		renderer.begin_layer(2);
		fixture.draw(1);
		renderer.begin_layer(1);
		fixture.draw(2);
		renderer.end_layer();
		renderer.merge_layers();
		renderer.end_layer();
		renderer.end_layer();
	};

	// stopped at begin: the frame is open, but nothing is drawn
	backend.stop(true);
	renderer.begin_frame();
	record();
	FGUI_CHECK(draws.instances.empty() && draws.cmds.empty());
	const auto size = renderer.target_size();
	FGUI_CHECK(size.m_x == 160 && size.m_y == 100);
	s_text_metrics same, unchanged{ 1, 2, 3 };
	FGUI_CHECK(renderer.get_text_metrics(cached, same) && same.m_ascent == metrics.m_ascent && same.m_cap_height == metrics.m_cap_height);
	FGUI_CHECK(!renderer.get_text_metrics(fresh, unchanged) && unchanged.m_ascent == 1 && unchanged.m_cap_height == 2 && unchanged.m_line_height == 3);
	renderer.end_frame();
	FGUI_CHECK(fixture.m_frames.empty() && backend.m_uploads == uploads);

	// stopped in the middle
	backend.stop(false);
	renderer.begin_frame();
	renderer.begin_layer(1);
	fixture.draw(1);
	backend.stop(true);
	fixture.draw(2);
	renderer.end_frame();
	FGUI_CHECK(fixture.m_frames.empty());

	backend.stop(false);
	renderer.begin_frame();
	FGUI_CHECK(renderer.get_text_metrics(fresh, unchanged) && backend.m_uploads == uploads + 1);
	record();
	FGUI_CHECK(tags(fixture.end()) == std::vector<int>({ 2, 1 }));
}

// the check of the design's layer_proof.cpp through the renderer: random streams against a model of the documented order
FGUI_TEST(layer_streams) {
	size_t switches = 0, merges = 0, longest = 0;
	c_layer_fixture fixture;
	auto& renderer = fixture.m_renderer;
	for (unsigned seed = 1; seed <= 20000; ++seed) {
		std::mt19937 random(seed);
		const auto pick = [&](uint32_t n) { return static_cast<uint32_t>(random() % n); };

		struct s_open {
			uint32_t m_order;
			std::vector<s_rect> m_clips;
		};
		std::vector<s_open> layers{ { 0, {} } };
		sequence expected;
		std::vector<std::pair<uint32_t, s_drawn>> waiting; // since the first layer
		bool layered = false;
		const auto merge = [&] {
			std::stable_sort(waiting.begin(), waiting.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
			for (const auto& each : waiting)
				expected.push_back(each.second);
			waiting.clear();
			layered = layers.size() > 1;
		};

		fixture.m_frames.clear();
		renderer.begin_frame();
		int tag = 0;
		for (uint32_t steps = 5 + pick(60); steps; --steps) {
			auto& clips = layers.back().m_clips;
			const auto action = pick(16);
			if (action < 8) {
				const auto texture = pick(3);
				const s_drawn drawn{ ++tag, texture ? fixture.m_textures[texture - 1] : texture_handle(0), clips.empty() ? whole : clips.back() };
				fixture.draw(tag, texture);
				if (layered)
					waiting.push_back({ layers.back().m_order, drawn });
				else
					expected.push_back(drawn);
			} else if (action < 10) {
				const int left = static_cast<int>(pick(2)) * 10;
				renderer.push_clip_rect({ left, 0 }, { 100, 100 });
				clips.push_back(s_rect{ left, 0, left + 100, 100 }.intersect(clips.empty() ? whole : clips.back()));
			} else if (action < 12) {
				renderer.pop_clip_rect();
				if (!clips.empty())
					clips.pop_back();
			} else if (action < 14) {
				const auto order = pick(4);
				renderer.begin_layer(order);
				layers.push_back({ order, {} });
				layered = true;
				++switches;
			} else if (action < 15) {
				renderer.end_layer();
				if (layers.size() > 1)
					layers.pop_back();
			} else if (!pick(4)) {
				renderer.merge_layers();
				merge();
				++merges;
			}
		}
		merge();
		const auto& list = fixture.end();
		if (replay(list) != expected)
			std::printf("seed %u\n", seed);
		FGUI_CHECK(replay(list) == expected && list.instances.size() == size_t(tag));
		longest = (std::max)(longest, list.cmds.size());
	}
	std::printf("20000 streams, %zu layers, %zu merges, at most %zu commands\n", switches, merges, longest);
}

#ifdef _DEBUG
namespace {
	long countdown = 0;

	struct s_refusal {
		explicit s_refusal(long nth) {
			countdown = nth;
			_CrtSetAllocHook([](int operation, void*, size_t, int type, long, const unsigned char*, int) -> int {
				return operation != _HOOK_ALLOC || type == _CRT_BLOCK || --countdown != 0;
			});
		}
		~s_refusal() { _CrtSetAllocHook(nullptr); }
	};

	bool refused(long nth, const std::function<void()>& call) {
		const s_refusal refusal(nth);
		try {
			call();
			return false;
		} catch (const std::bad_alloc&) {
			return true;
		}
	}
}
#endif

FGUI_TEST(layer_out_of_memory) {
#ifdef _DEBUG
	enum class at { begin, end, merge, end_frame, count };
	for (int i = 0; i < int(at::count); ++i) {
		const auto where = at(i);
		int failures = 0;
		// more and more commands before the call, so that each list gets full once
		for (int fill = 0; fill < 24; ++fill) {
			for (long nth = 1;; ++nth) {
				FGUI_CHECK(nth < 10);
				bool failed = false;
				sequence results[3];
				// never refused, refused and tried again, refused and left out
				for (int run = 0; run < 3; ++run) {
					c_layer_fixture fixture;
					auto& renderer = fixture.m_renderer;
					bool skipped = false;
					const auto call = [&](at what, const std::function<void()>& action) {
						if (!run || what != where || !refused(nth, action)) {
							if (!run || what != where)
								action();
							return;
						}
						failed = true;
						if (run == 1)
							action();
						else
							skipped = true;
					};
					renderer.begin_frame();
					renderer.push_clip_rect({ 0, 0 }, { 150, 100 });
					for (int k = 0; k < fill; ++k) {
						if (k % 2)
							renderer.end_layer();
						else
							renderer.begin_layer(9);
						fixture.draw(k + 1);
					}
					renderer.begin_layer(8);
					fixture.draw(100);
					call(at::begin, [&] { renderer.begin_layer(3); });
					const bool inside = !skipped;
					fixture.draw(101);
					if (inside)
						call(at::end, [&] { renderer.end_layer(); });
					fixture.draw(102);
					renderer.end_layer();
					if (where == at::merge)
						call(at::merge, [&] { renderer.merge_layers(); });
					fixture.draw(103);
					if (run == 2 && where == at::end_frame) {
						call(at::end_frame, [&] { renderer.end_frame(); });
						if (skipped) {
							FGUI_CHECK(fixture.m_frames.empty());
							renderer.abandon_frame();
							renderer.begin_frame();
							fixture.draw(1);
							FGUI_CHECK(tags(fixture.end()) == std::vector<int>({ 1 }));
						}
						continue;
					}
					call(at::end_frame, [&] { renderer.end_frame(); });
					results[run] = replay(fixture.m_frames.at(0));
				}
				if (!failed)
					break;
				++failures;
				FGUI_CHECK(results[1] == results[0]);
				const auto order = [&](int tag) {
					return std::find_if(results[2].begin(), results[2].end(), [&](const s_drawn& drawn) { return drawn.m_tag == tag; }) - results[2].begin();
				};
				if (where == at::begin) // stayed in order 8
					FGUI_CHECK(results[2].size() == results[0].size() && order(101) == order(100) + 1 && order(102) == order(101) + 1);
				if (where == at::end) // stayed in order 3, the next end_layer only went back to order 8
					FGUI_CHECK(results[2].size() == results[0].size() && order(102) == order(101) + 1 && order(103) == order(100) + 1);
			}
		}
		std::printf("call %d: %d refusals\n", i, failures);
		FGUI_CHECK(failures);
	}
#else
	FGUI_SKIP("refused allocations need the debug heap");
#endif
}

namespace {
	s_path_mesh path_triangle() {
		return { { { 1, 2 }, { 5, 2 }, { 1, 7 } }, { 0, 1, 2 }, s_rectf::from_edges(1, 2, 5, 7) };
	}
}

FGUI_TEST(layer_path_order) {
	static_assert(sizeof(s_shape_instance) == 76);
	c_layer_fixture fixture;
	auto& r = fixture.m_renderer;
	auto mesh = path_triangle();
	const s_color tint{ 1, .25f, .5f, .5f };
	r.set_frame_stats(true);
	r.begin_frame();
	fixture.draw(1, 1);
	FGUI_CHECK(r.draw_path(mesh, tint));
	mesh.m_vertices[1].m_x = mesh.m_bounds.m_right = 6;
	FGUI_CHECK(r.draw_path(mesh, tint));
	FGUI_CHECK(r.draw_path(mesh, { 1, .25f, .5f, .25f }));
	fixture.draw(2);
	fixture.draw(3, 2);
	FGUI_CHECK(r.draw_path(mesh, tint));
	r.push_clip_rect({ 1, 1 }, { 3, 3 });
	FGUI_CHECK(r.draw_path(mesh, tint));
	r.push_clip_rect_f({});
	FGUI_CHECK(!r.draw_path(mesh, tint) && !r.draw_local_path(mesh, tint));
	r.pop_clip_rect();
	r.pop_clip_rect();
	fixture.draw(4, 1);
	const auto& list = fixture.end();
	const auto& cmds = list.cmds;
	const s_rect clip{ 1, 1, 4, 4 };
	FGUI_CHECK(cmds.size() == 7 && list.instances.size() == 8 && list.vertices.size() == 15 && list.indices.size() == 15);
	FGUI_CHECK(cmds[0].texture == fixture.m_textures[0] && !cmds[0].index_count && cmds[0].instance_count == 1);
	FGUI_CHECK(cmds[1].first_index == 0 && cmds[1].index_count == 6 && cmds[1].first_instance == 1);
	FGUI_CHECK(cmds[2].first_index == 6 && cmds[2].index_count == 3 && list.instances.at(cmds[2].first_instance).clr.w == .25f);
	FGUI_CHECK(cmds[3].texture == fixture.m_textures[1] && !cmds[3].index_count && cmds[3].instance_count == 2);
	FGUI_CHECK(cmds[4].first_index == 9 && cmds[4].scissor == whole && cmds[5].first_index == 12 && cmds[5].scissor == clip);
	FGUI_CHECK(cmds[6].texture == fixture.m_textures[0] && cmds[6].first_instance == 7 && !cmds[6].index_count);
	for (const auto& cmd : cmds) {
		if (!cmd.index_count) continue;
		const auto& instance = list.instances.at(cmd.first_instance);
		FGUI_CHECK(cmd.instance_count == 1 && !cmd.texture && instance.shape_type == 9 && !instance.rotation);
		FGUI_CHECK(!instance.pos.x && !instance.pos.y && instance.size.x == 1 && instance.size.y == 1);
		FGUI_CHECK(instance.clr.x == 1 && instance.clr.y == .25f && instance.clr.z == .5f);
	}
	FGUI_CHECK(list.instances[1].clr.w == .5f && list.vertices[1].m_x == 5 && list.vertices[4].m_x == 6);
	for (size_t i = 0; i < list.indices.size(); ++i)
		FGUI_CHECK(list.indices[i] == i);
	FGUI_CHECK(list.vertex_offset() == 8 * 76 && list.index_offset() == 8 * 76 + 15 * 8 && list.upload_bytes() == 8 * 76 + 15 * 12);
	const auto& empty = s_backend_access::draws(r);
	s_frame_stats stats{};
	FGUI_CHECK(r.get_frame_stats(stats) && stats.m_commands == 7 && stats.m_instances == 8 && !empty.upload_bytes());
	FGUI_CHECK(stats.m_draw_list_capacity_bytes == empty.instances.capacity() * sizeof(s_shape_instance) + empty.cmds.capacity() * sizeof(s_draw_cmd) +
		empty.vertices.capacity() * sizeof(s_pointf) + empty.indices.capacity() * sizeof(uint32_t));
}

FGUI_TEST(layer_path_merge) {
	c_layer_fixture fixture;
	auto& r = fixture.m_renderer;
	const auto mesh = path_triangle();
	r.begin_frame();
	FGUI_CHECK(r.draw_path(mesh, {}));
	r.begin_layer(2);
	FGUI_CHECK(r.draw_path(mesh, {}));
	r.begin_layer(2);
	FGUI_CHECK(r.draw_path(mesh, {}));
	r.end_layer();
	fixture.draw(12, 1);
	r.end_layer();
	r.begin_layer(1);
	FGUI_CHECK(r.draw_path(mesh, {}));
	r.end_layer();
	r.merge_layers();
	FGUI_CHECK(r.draw_path(mesh, {}));
	fixture.draw(13);
	const auto& list = fixture.end();
	FGUI_CHECK(list.instances.size() == 6 && list.cmds.size() == 6);
	const auto& cmds = list.cmds;
	FGUI_CHECK(cmds[0].first_index == 0 && cmds[0].index_count == 3 && cmds[0].first_instance == 0);
	FGUI_CHECK(cmds[1].first_index == 9 && cmds[1].index_count == 3 && cmds[1].first_instance == 3);
	FGUI_CHECK(cmds[2].first_index == 3 && cmds[2].index_count == 6 && cmds[2].first_instance == 1);
	FGUI_CHECK(cmds[3].first_instance == 2 && cmds[3].texture == fixture.m_textures[0]);
	FGUI_CHECK(cmds[4].first_index == 12 && cmds[4].first_instance == 4 && cmds[4].index_count == 3);
	FGUI_CHECK(tags(list) == std::vector<int>({ 0, 0, 0, 12, 0, 13 }));

	r.begin_frame();
	FGUI_CHECK(r.draw_path(mesh, {}));
	r.begin_layer(3);
	FGUI_CHECK(r.draw_path(mesh, {}));
	r.merge_layers();
	FGUI_CHECK(r.draw_path(mesh, {}));
	r.end_layer();
	fixture.draw(8);
	const auto& next = fixture.end();
	FGUI_CHECK(next.cmds.size() == 4 && next.cmds[0].index_count == 6 && next.cmds[2].first_index == 6);
	FGUI_CHECK(tags(next) == std::vector<int>({ 0, 8, 0 }));
}

FGUI_TEST(layer_path_local) {
	c_layer_fixture fixture;
	auto& r = fixture.m_renderer;
	const auto mesh = path_triangle();
	FGUI_CHECK(!r.draw_path(mesh, {}) && !r.draw_local_path(mesh, {}));
	FGUI_CHECK(r.set_dpi_scale(2));
	r.begin_frame();
	FGUI_CHECK(r.set_dpi_scale(3));
	FGUI_CHECK(r.push_local_transform(s_affine2d::translation(20, 10)));
	FGUI_CHECK(r.push_local_transform(s_affine2d::scale(-2, 1)));
	FGUI_CHECK(r.draw_path(mesh, {}) && r.draw_local_path(mesh, {}));
	r.begin_layer(1);
	FGUI_CHECK(r.draw_local_path(mesh, {}));
	r.end_layer();
	FGUI_CHECK(r.push_local_transform(s_affine2d::rotation(1.5707963267948966)));
	FGUI_CHECK(r.draw_local_path(mesh, {}));
	const auto& list = fixture.end();
	const auto& v = list.vertices;
	FGUI_CHECK(v.size() == 12 && v[0].m_x == 1 && v[0].m_y == 2);
	FGUI_CHECK(v[3].m_x == 36 && v[3].m_y == 24 && v[4].m_x == 20 && v[5].m_y == 34);
	FGUI_CHECK(v[6].m_x == 2 && v[6].m_y == 4 && v[9].m_x == 48 && v[9].m_y == 22);
	FGUI_CHECK(list.indices == std::vector<uint32_t>({ 0, 1, 2, 3, 5, 4, 6, 7, 8, 9, 11, 10 }));
	FGUI_CHECK(list.cmds[0].index_count == 6 && list.cmds.at(1).first_index == 9 && list.cmds.at(2).first_index == 6);
	for (int forgotten = 0; forgotten < 2; ++forgotten) {
		r.begin_frame();
		r.begin_layer(4);
		FGUI_CHECK(r.draw_local_path(mesh, {}));
		if (!forgotten) r.abandon_frame();
		r.begin_frame();
		fixture.draw(2);
		const auto& clean = fixture.end();
		FGUI_CHECK(clean.vertices.empty() && clean.indices.empty() && clean.upload_bytes() == sizeof(s_shape_instance));
	}
	s_path_mesh taper;
	FGUI_CHECK(fill_path({ { { 16, 0 }, { 32, 0 }, { 0x1p-60f, 16 }, { 0, 16 } } }, fill_rule::nonzero, taper));
	FGUI_CHECK(taper.m_indices.size() == 6);
	r.begin_frame();
	FGUI_CHECK(r.draw_path(taper, {}));
	FGUI_CHECK(r.push_local_transform(s_affine2d::scale(-1, 1)) && r.draw_local_path(taper, {}));
	std::swap(taper.m_indices[4], taper.m_indices[5]);
	FGUI_CHECK(!r.draw_path(taper, {}) && !r.draw_local_path(taper, {}));
	const auto& tapered = fixture.end();
	FGUI_CHECK(tapered.indices == std::vector<uint32_t>({ 0, 1, 2, 0, 2, 3, 4, 6, 5, 4, 7, 6 }));

	s_path_mesh slant{ { { 1, 1 }, { 0, 0 }, { 0x1p-60f, 0x1p-61f } }, { 0, 1, 2 }, s_rectf::from_edges(0, 0, 1, 1) };
	r.begin_frame();
	FGUI_CHECK(r.draw_path(slant, {}));
	std::swap(slant.m_indices[1], slant.m_indices[2]);
	FGUI_CHECK(!r.draw_path(slant, {}));
	slant.m_vertices.back().m_y = 0x1p-60f;
	FGUI_CHECK(!r.draw_path(slant, {}));
	FGUI_CHECK(fixture.end().indices.size() == 3);

	auto& backend = fixture.backend();
	backend.set_mode(render_mode::external);
	r.begin_frame();
	FGUI_CHECK(backend.get_width() && backend.get_height() && backend.frame_result().m_recording == frame_recording::skipped);
	FGUI_CHECK(!r.draw_path(mesh, {}) && !r.draw_local_path(mesh, {}));
	FGUI_CHECK(!s_backend_access::draws(r).upload_bytes());
	r.end_frame();
	backend.set_mode(render_mode::hosted);
	r.begin_frame();
	FGUI_CHECK(r.draw_path(mesh, {}));
	const auto bytes = s_backend_access::draws(r).upload_bytes();
	backend.m_lost = true;
	FGUI_CHECK(!r.draw_path(mesh, {}) && !r.draw_local_path(mesh, {}));
	FGUI_CHECK(s_backend_access::draws(r).upload_bytes() == bytes);
	r.abandon_frame();
	backend.m_lost = false;
	backend.set_mode(render_mode::none);
	backend.stop(true);
	r.begin_frame();
	FGUI_CHECK(!r.draw_path(mesh, {}) && !r.draw_local_path(mesh, {}));
	r.end_frame();
}

FGUI_TEST(layer_path_invalid) {
	c_layer_fixture fixture;
	auto& r = fixture.m_renderer;
	s_path_mesh mesh;
	FGUI_CHECK(fill_path({ { { 0, 0 }, { 5, 0 }, { 5, 4 }, { 0, 4 } } }, fill_rule::nonzero, mesh));
	r.begin_frame();
	FGUI_CHECK(r.draw_path(mesh, {}));
	const auto& list = s_backend_access::draws(r);
	const auto before = list;
	const auto reject = [&](const s_path_mesh& bad) {
		FGUI_CHECK(!r.draw_path(bad, {}) && !r.draw_local_path(bad, {}));
	};
	reject({});
	auto bad = mesh;
	bad.m_indices.pop_back();
	reject(bad);
	bad = mesh;
	bad.m_indices.back() = 4;
	reject(bad);
	bad.m_indices.back() = 0;
	reject(bad);
	bad = mesh;
	std::swap(bad.m_indices[4], bad.m_indices[5]);
	reject(bad);
	bad = mesh;
	bad.m_vertices.back().m_y = std::numeric_limits<float>::infinity();
	reject(bad);
	bad = mesh;
	bad.m_bounds.m_left = -1;
	reject(bad);
	bad = mesh;
	bad.m_vertices.push_back({ std::numeric_limits<float>::quiet_NaN(), 0 });
	reject(bad);
	bad = path_triangle();
	bad.m_vertices[1].m_x = bad.m_bounds.m_right = 2097153;
	reject(bad);
	bad = mesh;
	bad.m_vertices.resize(s_path_mesh::max_vertices + 1);
	reject(bad);
	bad = mesh;
	bad.m_indices.resize(s_path_mesh::max_indices + 3);
	reject(bad);
	FGUI_CHECK(!r.draw_path(mesh, { 1, 0, 0, 2 }) && !r.draw_local_path(mesh, { 0, std::numeric_limits<float>::quiet_NaN(), 1 }));
	FGUI_CHECK(r.push_local_transform(s_affine2d::translation(2097152, 0)) && !r.draw_local_path(mesh, {}));
	r.pop_local_transform();
	FGUI_CHECK(r.push_local_transform(s_affine2d::translation(1000000, 0)));
	bad = mesh;
	bad.m_vertices.back().m_x = 4.999f;
	FGUI_CHECK(!r.draw_local_path(bad, {}));
	const s_path_mesh thin{ { { 0, 0 }, { .03f, 1 }, { .035f, 2 } }, { 0, 1, 2 }, s_rectf::from_edges(0, 0, .035f, 2) };
	FGUI_CHECK(!r.draw_local_path(thin, {})); // packing would reverse the winding
	FGUI_CHECK(same_commands(before, list) && list.indices == before.indices && list.instances.size() == 1 && list.vertices.size() == 4);
	FGUI_CHECK(r.draw_path(mesh, {}));
	FGUI_CHECK(fixture.end().cmds.at(0).index_count == 12);
}

FGUI_TEST(layer_path_ranges) {
	c_layer_fixture fixture;
	auto& r = fixture.m_renderer;
	r.begin_frame();
	fixture.draw(1);
	FGUI_CHECK(r.draw_path(path_triangle(), {}) && r.draw_path(path_triangle(), { 1, 0, 0 }));
	auto list = fixture.end();
	for (const auto& cmd : list.cmds)
		FGUI_CHECK(list.valid_indices(cmd));
	auto plain = list.cmds.at(0);
	plain.first_index = 1;
	FGUI_CHECK(!list.valid_indices(plain));
	const auto path = list.cmds.at(2);
	auto bad = path;
	bad.first_instance = UINT32_MAX;
	FGUI_CHECK(!list.valid_indices(bad));
	bad = path;
	bad.instance_count = 2;
	FGUI_CHECK(!list.valid_indices(bad));
	bad = path;
	bad.texture = fixture.m_textures[1];
	FGUI_CHECK(!list.valid_indices(bad));
	bad = path;
	bad.first_instance = 0;
	FGUI_CHECK(!list.valid_indices(bad));
	bad = path;
	for (auto count : { 0u, 1u, 2u, 6u, UINT32_MAX }) {
		bad.index_count = count;
		FGUI_CHECK(!list.valid_indices(bad));
	}
	bad = path;
	for (auto first : { 1u, 6u, UINT32_MAX }) {
		bad.first_index = first;
		FGUI_CHECK(!list.valid_indices(bad));
	}
	auto& paint = list.instances.at(path.first_instance);
	paint.rotation = .25f;
	FGUI_CHECK(!list.valid_indices(path));
	paint.rotation = 0.f;
	paint.size.x = 2.f;
	FGUI_CHECK(!list.valid_indices(path));
	paint.size.x = 1.f;
	list.indices.back() = UINT32_MAX;
	FGUI_CHECK(!list.valid_indices(path) && list.valid_indices(list.cmds.at(1)));
	list.indices.back() = 5;
	list.vertices.pop_back();
	FGUI_CHECK(!list.valid_indices(path));
}

FGUI_TEST(layer_path_limits) {
	c_layer_fixture fixture;
	auto& r = fixture.m_renderer;
	auto mesh = path_triangle();
	mesh.m_vertices.resize(s_path_mesh::max_vertices, mesh.m_vertices.back());
	mesh.m_indices.resize(s_path_mesh::max_indices);
	for (size_t i = 0; i < mesh.m_indices.size(); i += 3) {
		mesh.m_indices[i + 1] = 1;
		mesh.m_indices[i + 2] = UINT16_MAX;
	}
	r.begin_frame();
	FGUI_CHECK(r.draw_path(mesh, {}) && r.draw_path(mesh, {}));
	const auto& list = fixture.end();
	FGUI_CHECK(list.cmds.size() == 1 && list.cmds[0].index_count == 2 * s_path_mesh::max_indices && list.instances.size() == 1);
	FGUI_CHECK(list.vertices.size() == 131072 && list.indices.back() == 131071);
#ifdef _DEBUG
	for (long n = 1; n <= 4; ++n) {
		c_layer_fixture fresh;
		auto& renderer = fresh.m_renderer;
		renderer.begin_frame();
		bool accepted;
		{
			const s_refusal refusal(n);
			accepted = renderer.draw_path(mesh, {});
		}
		const auto& open = s_backend_access::draws(renderer);
		FGUI_CHECK(!accepted && !open.upload_bytes() && open.cmds.empty());
		FGUI_CHECK(renderer.draw_path(mesh, {}) && fresh.end().indices.size() == mesh.m_indices.size());
	}
#endif
}

FGUI_TEST(layer_affine_math) {
	const auto move = s_affine2d::translation(20, 8);
	const auto mirror = s_affine2d::scale(-2, 1);
	s_affine2d transform, inverse;
	s_pointf p{ 2, 3 };
	FGUI_CHECK(transform.map(p, p) && p.m_x == 2 && p.m_y == 3);
	FGUI_CHECK(move.compose(mirror, transform) && transform.map(p, p) && p.m_x == 16 && p.m_y == 11);
	FGUI_CHECK(transform.inverse(inverse) && inverse.map(p, p) && p.m_x == 2 && p.m_y == 3);
	FGUI_CHECK(mirror.compose(move, transform) && transform.map(p, p) && p.m_x == -44 && p.m_y == 11);

	const auto turn = s_affine2d::rotation(1.5707963267948966, { 7, 4 });
	FGUI_CHECK(turn.map({ 10, 4 }, p) && p.m_x == 7 && p.m_y == 7);
	FGUI_CHECK(turn.map({ 7, 4 }, p) && p.m_x == 7 && p.m_y == 4);
	s_affine2d shear;
	shear.m_xy = 2;
	shear.m_yx = .25;
	FGUI_CHECK(shear.compose(turn, shear) && shear.map({ 10, 4 }, p) && p.m_x == 21 && p.m_y == 8.75f);
	FGUI_CHECK(shear.inverse(shear) && shear.map(p, p) && p.m_x == 10 && p.m_y == 4);

	const auto huge = (std::numeric_limits<double>::max)();
	const auto inf = std::numeric_limits<double>::infinity();
	const auto nan = std::numeric_limits<float>::quiet_NaN();
	for (const auto& bad : { s_affine2d::scale(0, 1), s_affine2d::scale(1, 1e-6), s_affine2d::scale(1e9, -999),
		s_affine2d::translation(inf, 0), s_affine2d::rotation(nan), s_affine2d::rotation(1, { 0, nan }) }) {
		inverse = move;
		FGUI_CHECK(!bad.map({ 1, 2 }, p) && !bad.inverse(inverse) && !move.compose(bad, inverse));
		FGUI_CHECK(inverse.map({}, p) && p.m_x == 20 && p.m_y == 8);
	}
	FGUI_CHECK(s_affine2d::scale(1e9, -1001).inverse(inverse));
	for (const double scale : { 1e200, 1e-200 }) {
		FGUI_CHECK(s_affine2d::scale(scale, -scale).inverse(inverse));
		FGUI_CHECK(std::abs(inverse.m_xx * scale - 1) < 1e-12 && std::abs(inverse.m_yy * scale + 1) < 1e-12);
	}
	inverse = move;
	FGUI_CHECK(!s_affine2d::scale(1e-310, 1e-310).inverse(inverse));
	FGUI_CHECK(!s_affine2d::scale(huge, huge).compose(mirror, inverse));
	FGUI_CHECK(inverse.m_tx == 20 && inverse.m_ty == 8);
	FGUI_CHECK(!move.map({ nan, 0 }, p) && !s_affine2d::translation(1e40, 0).map({}, p));
	FGUI_CHECK(p.m_x == 20 && p.m_y == 8);
}

FGUI_TEST(layer_affine_draw) {
	c_layer_fixture fixture;
	auto& r = fixture.m_renderer;
	const s_triangle_desc tri{ { 2, 3 }, { 6, 3 }, { 2, 8 }, { 1, 0, 0, .5f } };
	for (const float scale : { 1.f, 1.25f, 1.5f, 2.f }) {
		FGUI_CHECK(r.set_dpi_scale(scale));
		r.begin_frame();
		FGUI_CHECK(r.set_dpi_scale(3));
		r.draw_local_triangle_desc(tri);
		FGUI_CHECK(r.push_local_transform(s_affine2d::translation(20, 8)));
		FGUI_CHECK(r.push_local_transform(s_affine2d::scale(-2, 1)));
		FGUI_CHECK(!r.push_local_transform(s_affine2d::scale(0, 1)));
		r.draw_local_triangle_desc(tri);
		r.draw_triangle_desc(tri);
		s_pointf p;
		FGUI_CHECK(r.client_to_local({ 16 * scale, 11 * scale }, p) && p.m_x == 2 && p.m_y == 3);
		r.pop_local_transform();
		r.draw_local_triangle_desc(tri);
		r.pop_local_transform();
		r.pop_local_transform();
		r.draw_local_triangle_desc(tri);
		const auto& list = fixture.end();
		const auto& items = list.instances;
		FGUI_CHECK(list.cmds.size() == 1 && list.cmds[0].instance_count == 5 && items.size() == 5);
		FGUI_CHECK(!std::memcmp(&items[0], &items[2], sizeof(s_shape_instance)) && !std::memcmp(&items[4], &items[2], sizeof(s_shape_instance)));
		FGUI_CHECK(items[2].uv.x == 2 * scale && items[3].uv.x == 22 * scale);
		const auto& t = items[1];
		FGUI_CHECK(t.shape_type == 6 && t.clr.x == 1 && t.clr.w == .5f && t.rotation == 0);
		FGUI_CHECK(t.uv.x == 16 * scale && t.uv.y == 11 * scale && t.uv.z == 8 * scale && t.uv.w == 11 * scale);
		FGUI_CHECK(t.params.x == 16 * scale && t.params.y == 16 * scale);
		FGUI_CHECK(t.pos.x == 8 * scale - 1 && t.pos.y == std::floor(11 * scale) - 1);
		FGUI_CHECK(t.pos.x + t.size.x == 16 * scale + 1 && t.pos.y + t.size.y == 16 * scale + 1);
	}
	r.begin_frame(); // last request: 3
	s_affine2d shear;
	shear.m_xy = .5;
	shear.m_tx = -5;
	FGUI_CHECK(r.push_local_transform(shear));
	auto snapped = tri;
	snapped.m_snap = pixel_snap::nearest;
	r.draw_local_triangle_desc(snapped);
	r.pop_local_transform();
	FGUI_CHECK(r.push_local_transform(s_affine2d::translation(.5 - 1e-9, 0)));
	r.draw_local_triangle_desc(snapped); // narrowing before snap would give 8, not 7
	r.pop_local_transform();
	FGUI_CHECK(r.push_local_transform(s_affine2d::translation(200000, 0)));
	r.draw_local_triangle_desc({ { 0, 0 }, { .001f, 0 }, { 0, 1 } }); // collapses when packed
	r.draw_local_triangle_desc(snapped);
	FGUI_CHECK(r.push_local_transform(s_affine2d::translation(200000, 0)));
	r.draw_local_triangle_desc(tri); // beyond the device limit
	const auto& items = fixture.end().instances;
	FGUI_CHECK(items.size() == 3 && items[1].uv.x == 7);
	FGUI_CHECK(items[0].uv.x == -4 && items[0].uv.y == 9 && items[0].uv.z == 8 && items[0].uv.w == 9);
	FGUI_CHECK(items[0].params.x == 3 && items[0].params.y == 24);

	c_draw_batch batch;
	FGUI_CHECK(batch.add_triangle(tri));
	r.begin_frame();
	FGUI_CHECK(r.push_local_transform(s_affine2d::rotation(1.5707963267948966, { 7, 4 })));
	r.draw_local_triangle_desc(tri);
	r.draw_batch(batch);
	fixture.draw(7);
	const auto& mixed = fixture.end().instances;
	FGUI_CHECK(mixed.size() == 3 && mixed[0].uv.x == 24 && mixed[0].uv.y == -3);
	FGUI_CHECK(mixed[1].uv.x == 6 && mixed[1].uv.y == 9 && mixed[2].pos.x == 7);
}

namespace {
	// example from public_api.md
	void handle(c_renderer& r, bool& captured) {
		const auto& mouse = r.input().state();
		if (mouse.mouse_released[0])
			captured = false;
		if (!r.push_local_transform(s_affine2d::translation(20, 8)))
			return;
		if (r.push_local_transform(s_affine2d::scale(-2, 1))) {
			s_pointf p;
			const s_pointf client{ float(mouse.mouse_pos.x), float(mouse.mouse_pos.y) };
			if (mouse.mouse_pressed[0] && mouse.mouse_down[0] && r.client_to_local(client, p) &&
				p.m_x >= 0 && p.m_y >= 0 && p.m_x + p.m_y < 8)
				captured = true;
			r.draw_local_triangle_desc({ { 0, 0 }, { 8, 0 }, { 0, 8 } });
			r.pop_local_transform();
		}
		r.pop_local_transform();
	}
}

FGUI_TEST(layer_affine_input) {
	c_layer_fixture fixture;
	auto& r = fixture.m_renderer;
	FGUI_CHECK(r.set_dpi_scale(1.5f));
	bool captured = false;
	r.input().set_mouse_position({ 24, 18 });
	r.input().set_mouse_button(0, true);
	r.begin_frame();
	r.push_clip_rect({ 22, 14 }, { 20, 6 });
	handle(r, captured);
	FGUI_CHECK(captured);
	FGUI_CHECK(r.push_local_transform(s_affine2d::translation(20, 8)));
	r.push_clip_rect_f(s_rectf::from_edges(15, 8, 20, 15)); // [22,30) x [12,22), in root space
	s_pointf p;
	FGUI_CHECK(r.client_to_local({ 22, 15 }, p) && std::abs(p.m_x + 16.f / 3) < 1e-6f && p.m_y == 2);
	FGUI_CHECK(r.client_to_local({ 24, 16.5f }, p) && p.m_x == -4 && p.m_y == 3);
	const auto nan = std::numeric_limits<float>::quiet_NaN();
	for (s_pointf client : { s_pointf{ 21.9f, 15 }, { 22, 13.99f }, { 30, 15 }, { 24, 20 }, { nan, 15 } })
		FGUI_CHECK(!r.client_to_local(client, p) && p.m_x == -4 && p.m_y == 3);
	FGUI_CHECK(r.logical_mouse_position().m_x == 16 && r.client_to_logical({ nan, 15 }).m_y == 0);
	r.draw_local_triangle_desc({ { 0, 0 }, { 1, 0 }, { 0, 1 } });
	r.push_clip_rect_f({});
	FGUI_CHECK(!r.client_to_local({ 24, 18 }, p));
	r.pop_clip_rect();
	FGUI_CHECK(r.push_local_transform(s_affine2d::scale(1e-40, 1e-40)));
	FGUI_CHECK(!r.client_to_local({ 24, 18 }, p) && p.m_x == -4 && p.m_y == 3);
	const auto& list = fixture.end();
	const s_rect clip{ 22, 14, 30, 20 };
	FGUI_CHECK(list.cmds.size() == 2 && list.cmds[1].scissor == clip && list.instances.at(0).uv.z == 6);

	r.input().set_mouse_position({ 160, 0 });
	r.input().set_mouse_button(0, false);
	r.begin_frame();
	FGUI_CHECK(!r.client_to_local({ 160, 0 }, p) && !r.client_to_local({ 0, 100 }, p) && r.client_to_local({}, p));
	handle(r, captured);
	FGUI_CHECK(!captured);
	r.end_frame();
}

FGUI_TEST(layer_affine_stack) {
	c_layer_fixture a, b;
	auto& r = a.m_renderer;
	const auto move = s_affine2d::translation(10, 0);
	const s_triangle_desc tri{ { 1, 2 }, { 4, 2 }, { 1, 7 } };
	s_pointf p{ 11, 12 };
	const auto blocked = [&] {
		FGUI_CHECK(!r.push_local_transform(move) && !r.client_to_local({}, p) && p.m_x == 11);
		r.pop_local_transform();
		r.draw_local_triangle_desc(tri);
	};
	blocked();
	r.begin_frame();
#ifdef _DEBUG
	FGUI_CHECK(refused(1, [&] { r.push_local_transform(move); }));
#endif
	FGUI_CHECK(r.push_local_transform(move));
	b.m_renderer.begin_frame();
	b.m_renderer.draw_local_triangle_desc(tri);
	FGUI_CHECK(tags(b.end()) == std::vector<int>({ 0 }));
	r.begin_layer(2);
	r.pop_local_transform();
	s_pointf local;
	FGUI_CHECK(r.client_to_local(p, local) && local.m_x == 11);
	r.draw_local_triangle_desc(tri);
	FGUI_CHECK(r.push_local_transform(s_affine2d::translation(30, 0)));
	r.begin_layer(1);
	FGUI_CHECK(r.push_local_transform(s_affine2d::translation(50, 0)));
	r.draw_local_triangle_desc(tri);
	r.merge_layers();
	FGUI_CHECK(r.client_to_local(p, local) && local.m_x == -39);
	r.draw_local_triangle_desc(tri);
	r.end_layer();
	FGUI_CHECK(r.client_to_local(p, local) && local.m_x == -19);
	r.draw_local_triangle_desc(tri);
	r.end_layer();
	FGUI_CHECK(r.client_to_local(p, local) && local.m_x == 1);
	r.draw_local_triangle_desc(tri);
	FGUI_CHECK(tags(a.end()) == std::vector<int>({ 50, 0, 10, 50, 30 }));
	blocked();
	a.backend().m_empty = true;
	r.begin_frame();
	blocked();
	FGUI_CHECK(a.end().instances.empty());
	a.backend().m_empty = false;
	a.backend().stop(true);
	r.begin_frame();
	blocked();
	r.end_frame();
	a.backend().stop(false);
	for (int how = 0; how < 3; ++how) {
		r.begin_frame();
		FGUI_CHECK(r.push_local_transform(s_affine2d::scale(.001, 1)));
		FGUI_CHECK(!r.push_local_transform(s_affine2d::scale(.0005, 1))); // only the product fails
		r.pop_local_transform();
		r.draw_local_triangle_desc(tri);
		FGUI_CHECK(r.push_local_transform(move));
		r.begin_layer(1);
		FGUI_CHECK(r.push_local_transform(move));
		r.draw_local_triangle_desc(tri);
		if (how == 0)
			r.abandon_frame();
		else if (how == 1)
			FGUI_CHECK(tags(a.end()) == std::vector<int>({ 0, 10 }));
		r.begin_frame(); // last time forgets the open frame
		r.draw_local_triangle_desc(tri);
		FGUI_CHECK(tags(a.end()) == std::vector<int>({ 0 }));
	}
	FGUI_CHECK(a.m_frames.size() == 6);
}

FGUI_TEST(text_weight) {
	c_layer_fixture fixture;
	auto& renderer = fixture.m_renderer;
	auto& backend = fixture.backend();
	const auto& resources = s_backend_access::resources(renderer);
	const auto family = L"Segoe UI";

	const s_text_desc normal{ family, 14, { 4, 4 }, { 1, 1, 1, 1 } };
	auto semibold = normal, bold = normal;
	FGUI_CHECK(normal.m_weight == 400);
	semibold.m_weight = 600;
	bold.m_weight = 700;
	const auto regular_font = renderer.get_font(family, 14);
	const auto uploads = backend.m_uploads;
	const auto width = renderer.measure_text_desc("Hamburg", normal).m_x;
	FGUI_CHECK(regular_font && backend.m_uploads == uploads && width == renderer.measure_text("Hamburg", regular_font).x);

	// three faces of one family, each with its own atlas
	const auto semibold_width = renderer.measure_text_desc("Hamburg", semibold).m_x;
	const auto bold_width = renderer.measure_text_desc("Hamburg", bold).m_x;
	FGUI_CHECK(backend.m_uploads == uploads + 2 && width < semibold_width && semibold_width < bold_width);
	const auto semibold_font = renderer.get_font(family, 14, DWRITE_FONT_WEIGHT_SEMI_BOLD);
	FGUI_CHECK(semibold_font && semibold_font != regular_font && backend.m_uploads == uploads + 2);
	FGUI_CHECK(semibold_width == renderer.measure_text("Hamburg", semibold_font).x);

	renderer.begin_frame();
	renderer.draw_text_desc("H", normal);
	renderer.draw_text_desc("H", semibold);
	for (const uint16_t weight : { uint16_t(0), uint16_t(1000), uint16_t(UINT16_MAX) }) {
		auto invalid = normal;
		invalid.m_weight = weight;
		s_text_metrics metrics{ 1, 2, 3 };
		const auto extent = renderer.measure_text_desc("H", invalid);
		FGUI_CHECK(!extent.m_x && !extent.m_y && !renderer.get_text_metrics(invalid, metrics) && metrics.m_ascent == 1);
		renderer.draw_text_desc("H", invalid);
	}
	FGUI_CHECK(backend.m_uploads == uploads + 2);
	const auto drawn = replay(fixture.end());
	FGUI_CHECK(drawn.size() == 2 && drawn[0].m_texture == resources.resolve(regular_font) && drawn[1].m_texture == resources.resolve(semibold_font));

	// the ends of the range are valid, whatever face the family has for them
	auto thin = normal, black = normal;
	thin.m_weight = 1;
	black.m_weight = 999;
	FGUI_CHECK(renderer.measure_text_desc("H", thin).m_x > 0 && renderer.measure_text_desc("H", black).m_x > 0);
	renderer.unload_font(semibold_font);
	FGUI_CHECK(renderer.is_valid(regular_font) && !renderer.is_valid(semibold_font));
}

FGUI_TEST(text_metrics) {
	c_layer_fixture fixture;
	auto& renderer = fixture.m_renderer;
	for (const float scale : { 1.f, 1.25f, 1.5f, 2.f }) {
		FGUI_CHECK(renderer.set_dpi_scale(scale));
		renderer.begin_frame();
		const auto size = renderer.target_size();
		FGUI_CHECK(size.m_x == 160 / scale && size.m_y == 100 / scale);
		FGUI_CHECK(renderer.set_dpi_scale(3) && renderer.target_size().m_x == size.m_x); // frozen
		for (const auto family : { L"Segoe UI", L"Verdana" }) {
			for (const uint16_t weight : { uint16_t(400), uint16_t(600) }) {
				s_text_desc desc{ family, 14, { 0, 0 } };
				desc.m_weight = weight;
				s_text_metrics metrics;
				FGUI_CHECK(renderer.get_text_metrics(desc, metrics));
				FGUI_CHECK(metrics.m_line_height == renderer.measure_text_desc("H", desc).m_y);
				FGUI_CHECK(metrics.m_cap_height > 0 && metrics.m_cap_height < metrics.m_ascent && metrics.m_ascent < metrics.m_line_height);

				// H stands on the baseline and is as high as the capitals, but for the rasterizer's rounding
				renderer.draw_text_desc("H", desc);
				const auto& ink = s_backend_access::draws(renderer).instances.back();
				const float baseline = ink.pos.y + ink.size.y;
				if (std::abs(ink.size.y - metrics.m_cap_height * scale) > 1)
					std::printf("%ls %u at %.2f: capitals %.2f, ink %.0f\n", family, weight, scale, metrics.m_cap_height * scale, ink.size.y);
				FGUI_CHECK(baseline == metrics.m_ascent * scale && std::abs(ink.size.y - metrics.m_cap_height * scale) <= 1);
			}
		}
		renderer.end_frame();
	}

	// nothing to ask
	s_text_metrics metrics{ 1, 2, 3 };
	for (const auto& desc : { s_text_desc{}, s_text_desc{ L"" }, s_text_desc{ L"No such family" }, s_text_desc{ L"Verdana", 0 },
		s_text_desc{ L"Verdana", 16, { std::numeric_limits<float>::quiet_NaN(), 0 } }, s_text_desc{ L"Verdana", 16, {}, { 2, 0, 0 } } })
		FGUI_CHECK(!renderer.get_text_metrics(desc, metrics) && metrics.m_ascent == 1 && metrics.m_cap_height == 2 && metrics.m_line_height == 3);

	fixture.backend().m_empty = true;
	renderer.begin_frame();
	FGUI_CHECK(renderer.target_size().m_x == 0 && renderer.target_size().m_y == 0);
	renderer.begin_layer(1);
	fixture.draw(1);
	FGUI_CHECK(fixture.end().instances.empty());
}

namespace {
	struct s_scene {
		image_handle m_red;
		image_handle m_glass;
		font_handle m_font;
	};

	s_scene load_layers(c_renderer& renderer) {
		const uint8_t red_pixel[] = { 255, 0, 0, 255 }, glass_pixel[] = { 0, 216, 0, 85 };
		const s_scene scene{ renderer.load_image(red_pixel, 1, 1), renderer.load_image(glass_pixel, 1, 1), renderer.get_font(L"Verdana", 13) };
		FGUI_CHECK(scene.m_red && scene.m_glass && scene.m_font);
		return scene;
	}

	void unload(c_renderer& renderer, const s_scene& scene) {
		renderer.unload_image(scene.m_red);
		renderer.unload_image(scene.m_glass);
		renderer.unload_font(scene.m_font);
	}

	void draw_app(c_renderer& r, const s_scene& scene) {
		r.draw_quad({ 0, 0 }, { 96, 10 }, { 0, 0, 1, 1 });
		r.draw_image(scene.m_red, { 0, 10 }, { 8, 54 });
	}
	void draw_app_late(c_renderer& r, const s_scene& scene) {
		r.draw_quad({ 0, 30 }, { 96, 6 }, { 1, 0, 1, 1 });
		r.draw_text("app", { 70, 40 }, scene.m_font, opaque);
	}
	// the clip of a window belongs to its caller
	void draw_back(c_renderer& r, const s_scene& scene) {
		r.draw_quad({ 10, 6 }, { 40, 40 }, { .2f, .2f, .2f, 1 });
		r.draw_circle({ 14, 20 }, { 40, 18 }, { 1, 1, 0, .5f });
		r.draw_text("back", { 12, 26 }, scene.m_font, opaque);
	}
	void draw_popup(c_renderer& r, const s_scene& scene) {
		r.draw_quad({ 30, 24 }, { 40, 34 }, { 0, 1, 0, 1 });
		r.draw_quad({ 34, 28 }, { 50, 8 }, { 1, 1, 1, .4f }, .2f);
		r.push_clip_rect({ 40, 40 }, { 20, 24 });
		r.draw_image(scene.m_red, { 0, 0 }, { 96, 64 }, { 1, 1, 1, 1 });
		r.pop_clip_rect();
		r.draw_text("pop", { 32, 26 }, scene.m_font, { 0, 0, 0, 1 });
	}
	void draw_back_rest(c_renderer& r, const s_scene& scene) {
		r.draw_image(scene.m_glass, { 10, 40 }, { 60, 16 });
	}
	void draw_front(c_renderer& r, const s_scene& scene) {
		r.draw_quad({ 38, 2 }, { 30, 40 }, { 1, 1, 1, 1 });
		r.draw_image(scene.m_glass, { 30, 12 }, { 44, 8 });
		r.draw_text("front", { 40, 4 }, scene.m_font, { 0, 0, 0, 1 });
	}

	void push_back_clip(c_renderer& r) { r.push_clip_rect({ 10, 6 }, { 40, 40 }); }

	// how it should look, painted from back to front
	void paint_in_order(c_renderer& r, const s_scene& scene) {
		draw_app(r, scene);
		draw_app_late(r, scene);
		push_back_clip(r);
		draw_back(r, scene);
		draw_back_rest(r, scene);
		r.pop_clip_rect();
		draw_front(r, scene);
		draw_popup(r, scene);
	}

	// as an application calls it: the front window first, the popup inside of its window and its clip
	void paint_in_layers(c_renderer& r, const s_scene& scene, bool layers = true, const std::function<void()>& between = {}) {
		const auto begin = [&](uint32_t order) { if (layers) r.begin_layer(order); };
		const auto end = [&] { if (layers) r.end_layer(); };
		draw_app(r, scene);
		begin(2);
		draw_front(r, scene);
		end();
		begin(1);
		push_back_clip(r);
		draw_back(r, scene);
		begin(100);
		draw_popup(r, scene);
		if (between)
			between();
		end();
		draw_back_rest(r, scene);
		r.pop_clip_rect();
		end();
		draw_app_late(r, scene);
	}

	void check_planes(const pixels& frame) {
		FGUI_CHECK(frame.size() == 96 * 64);
		const auto at = [&](int x, int y) { return frame[size_t(y) * 96 + x]; };
		const auto expect = [&](const char* what, int x, int y, const rgba& color) {
			const auto& got = at(x, y);
			if (got != color)
				std::printf("%s (%d,%d): got [%d,%d,%d,%d]\n", what, x, y, got[0], got[1], got[2], got[3]);
			FGUI_CHECK(got == color);
		};
		expect("app", 90, 5, blue);
		expect("app image", 2, 50, red);
		expect("order 0 after the layers", 90, 32, { 255, 0, 255, 255 });
		expect("front window over the back one", 48, 23, white);
		expect("back window over order 0", 12, 24, { 51, 51, 51, 255 });
		expect("popup over the front window", 66, 38, green);
		expect("popup outside its window", 64, 56, green);
		expect("clip in the popup", 50, 50, red);
		expect("nothing", 88, 60, background);
	}

	void differs(const pixels& a, const pixels& b) { FGUI_CHECK(a.size() == b.size() && a != b); }
}

FGUI_TEST(layer_pixels_dx11) {
	if (!owned_worker("layer_pixels_dx11"))
		return;
	c_dx11_host host;
	const auto target = host.make_target(96, 64);
	c_context context;
	FGUI_CHECK(initialize_hosted(context, host.config()));
	auto& renderer = *context.get_renderer();
	const auto scene = load_layers(renderer);
	const auto shot = [&](const painting& paint) {
		host.clear(target, background);
		FGUI_CHECK(begin_frame_hosted(context, target.frame()));
		paint(renderer);
		FGUI_CHECK(end_frame_hosted(context));
		host.check_messages();
		return host.read(target);
	};
	const auto expected = shot([&](c_renderer& r) { paint_in_order(r, scene); });
	check_planes(expected);
	compare("layers", shot([&](c_renderer& r) { paint_in_layers(r, scene); }), expected, 96, 64);
	differs(shot([&](c_renderer& r) { paint_in_layers(r, scene, false); }), expected);
	unload(renderer, scene);
	FGUI_CHECK(shutdown_hosted(context));
	host.finish();
}

FGUI_DX12_TEST(layer_pixels_dx12) {
	c_dx12_host host;
	const auto target = host.make_target();
	c_dx12_ui ui(host);
	ui.start();
	ui.loose();
	auto& renderer = ui.renderer();
	const auto scene = load_layers(renderer);
	const auto shot = [&](const painting& paint) { return host.read(show(host, ui, target, [&] { paint(renderer); })); };
	const auto expected = shot([&](c_renderer& r) { paint_in_order(r, scene); });
	check_planes(expected);
	compare("layers", shot([&](c_renderer& r) { paint_in_layers(r, scene); }), expected, 96, 64);
	differs(shot([&](c_renderer& r) { paint_in_layers(r, scene, false); }), expected);

	// d3d11 may round a blended channel differently
	{
		const auto eleven = make_dx11_host();
		const c_host_scope scope;
		const auto far_target = eleven->make_target(96, 64);
		c_context context;
		FGUI_CHECK(initialize_hosted(context, eleven->config()));
		const auto far_scene = load_layers(*context.get_renderer());
		eleven->clear(far_target, background);
		FGUI_CHECK(begin_frame_hosted(context, far_target.frame()));
		paint_in_layers(*context.get_renderer(), far_scene);
		FGUI_CHECK(end_frame_hosted(context));
		const auto other = eleven->read(far_target);
		int largest = 0;
		for (size_t i = 0; i < expected.size(); ++i)
			for (size_t c = 0; c < 4; ++c)
				largest = (std::max)(largest, std::abs(other.at(i)[c] - expected[i][c]));
		std::printf("dx11 against dx12: at most %d\n", largest);
		FGUI_CHECK(largest <= 1);
		FGUI_CHECK(shutdown_hosted(context));
		eleven->finish();
	}
	unload(renderer, scene);
	ui.shutdown();
	finish(host);
}

// record_uploads_hosted in the middle of a popup, while commands are still in call order
FGUI_DX12_TEST(layer_uploads_dx12) {
	c_dx12_host host;
	const auto target = host.make_target();
	c_dx12_ui ui(host);
	ui.start();
	ui.loose();
	auto& renderer = ui.renderer();
	pixels expected;
	for (const bool layered : { false, true }) {
		// new textures each time, so each frame has to bring them over
		const auto scene = load_layers(renderer);
		auto recording = host.record();
		host.clear(recording, target, background);
		ui.begin(recording, target, hosted_pass::native);
		if (layered) {
			UINT first = 0;
			paint_in_layers(renderer, scene, true, [&] { first = ui.uploads(recording).m_uploads; });
			FGUI_CHECK(first == 3 && ui.uploads(recording).m_uploads == first);
		} else {
			paint_in_order(renderer, scene);
			FGUI_CHECK(ui.uploads(recording).m_uploads == 3);
		}
		host.begin_pass(recording, target);
		FGUI_CHECK(!ui.end().m_missing_draws);
		host.end_pass(recording);
		host.capture(recording, target);
		const auto value = host.submit(recording);
		host.wait(value);
		ui.submitted(ui.frame(), value);
		const auto got = host.read(recording);
		if (layered)
			compare("uploads", got, expected, 96, 64);
		else
			expected = got;
		unload(renderer, scene);
	}
	check_planes(expected);
	ui.shutdown();
	finish(host);
}

FGUI_TEST(renderer_input_dx11) {
	if (!owned_worker("renderer_input_dx11"))
		return;
	std::vector<s_draw_list> frames;
	const c_renderer global(std::make_unique<c_recorder>(frames));
	FGUI_CHECK(&global.input() == &fgui::input);

	c_dx11_host host;
	const auto target = host.make_target(96, 64);
	{
		c_context first, second;
		FGUI_CHECK(!first.get_renderer() && !second.get_renderer());
		auto& source = first.get_input();
		source.add_text(L'A'); // waits for the renderer
		for (int round = 0; round < 2; ++round) {
			FGUI_CHECK(initialize_hosted(first, host.config()) && initialize_hosted(second, host.config()));
			auto& a = *first.get_renderer();
			auto& b = *second.get_renderer();
			FGUI_CHECK(&a.input() == &source && &b.input() == &second.get_input() && &a.input() != &b.input());
			FGUI_CHECK(&a.input() != &fgui::input && &b.input() != &fgui::input);
			FGUI_CHECK(begin_frame_hosted(first, target.frame()));
			FGUI_CHECK(a.input().state().text_input == L"A" && b.input().state().text_input.empty());
			b.input().add_text(L'B');
			FGUI_CHECK(end_frame_hosted(first) && begin_frame_hosted(second, target.frame()));
			FGUI_CHECK(b.input().state().text_input == L"B" && a.input().state().text_input.empty());
			FGUI_CHECK(end_frame_hosted(second));
			a.input().add_text(L'A'); // survives the shutdown with its context
			FGUI_CHECK(shutdown_hosted(first) && shutdown_hosted(second));
		}
	}
	host.finish();
}

namespace {
	void check_cursor(c_window& target) {
		const auto hwnd = target.handle;
		const auto ask = [&](WPARAM over, UINT place) {
			SetCursor(LoadCursorW(nullptr, IDC_WAIT)); // what the last window left
			return SendMessageW(hwnd, WM_SETCURSOR, over, MAKELPARAM(place, WM_MOUSEMOVE));
		};
		const auto shows = [](LPCWSTR id) { return GetCursor() == LoadCursorW(nullptr, id); };
		const auto self = reinterpret_cast<WPARAM>(hwnd);
		ask(self, HTCLIENT);
		FGUI_CHECK(shows(IDC_ARROW));

		// a held button captures the mouse, then only movements arrive. without set_cursor nothing changes
		const auto move = [&](int x) {
			SetCursor(LoadCursorW(nullptr, IDC_WAIT));
			SendMessageW(hwnd, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(x, 5));
		};
		const auto press = [&] {
			SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(5, 5));
			FGUI_CHECK(GetCapture() == hwnd);
		};
		const auto release = [&] {
			SendMessageW(hwnd, WM_LBUTTONUP, 0, MAKELPARAM(5, 5));
			FGUI_CHECK(!GetCapture());
		};
		press();
		move(6);
		FGUI_CHECK(shows(IDC_WAIT));
		target.set_cursor(IDC_SIZEALL);
		move(7);
		FGUI_CHECK(shows(IDC_SIZEALL));
		move(-50);
		FGUI_CHECK(shows(IDC_SIZEALL));
		target.set_cursor(nullptr);
		move(8);
		FGUI_CHECK(shows(IDC_ARROW));
		target.set_cursor(IDC_SIZEALL);
		release();
		move(9); // not captured, WM_SETCURSOR decides
		FGUI_CHECK(shows(IDC_WAIT));
		target.set_cursor(IDC_IBEAM);
		FGUI_CHECK(shows(IDC_WAIT)); // not before the next message
		FGUI_CHECK(ask(self, HTCLIENT) == TRUE && shows(IDC_IBEAM));
		std::thread([&] { target.set_cursor(IDC_SIZEWE); }).join();
		FGUI_CHECK(ask(self, HTCLIENT) == TRUE && shows(IDC_SIZEWE));

		// the frame and a child keep their own
		ask(self, HTCAPTION);
		FGUI_CHECK(shows(IDC_ARROW));
		ask(self, HTRIGHT);
		FGUI_CHECK(shows(IDC_SIZEWE));
		target.set_cursor(IDC_IBEAM);
		ask(self, HTRIGHT);
		FGUI_CHECK(shows(IDC_SIZEWE));
		const std::unique_ptr<HWND__, decltype(&DestroyWindow)> child(CreateWindowExW(0, L"STATIC", nullptr, WS_CHILD, 0, 0, 8, 8, hwnd, nullptr, nullptr, nullptr), DestroyWindow);
		FGUI_CHECK(child);
		ask(reinterpret_cast<WPARAM>(child.get()), HTCLIENT);
		FGUI_CHECK(!shows(IDC_IBEAM));

		// back to the default: null, a name, a number that is no cursor
		for (const auto id : { LPCWSTR(nullptr), L"arrow", LPCWSTR(MAKEINTRESOURCEW(1)) }) {
			target.set_cursor(IDC_IBEAM);
			target.set_cursor(id);
			ask(self, HTCLIENT);
			FGUI_CHECK(shows(IDC_ARROW));
		}
	}
}

FGUI_DX12_TEST(window_cursor_dx12) {
	const c_warp_windows warp;
	{
		c_input source;
		c_window legacy(true, GetCurrentProcessId(), GetModuleHandleW(nullptr), nullptr, source);
		check_cursor(legacy);

		// a borrowed window keeps what its owner answers
		c_window borrowed(false, GetCurrentProcessId(), GetModuleHandleW(nullptr), legacy.handle, source);
		borrowed.set_cursor(IDC_IBEAM);
		const auto over = reinterpret_cast<WPARAM>(legacy.handle);
		FGUI_CHECK(!borrowed.window_proc(legacy.handle, WM_SETCURSOR, over, MAKELPARAM(HTCLIENT, WM_MOUSEMOVE)));
		SetCapture(legacy.handle);
		SetCursor(LoadCursorW(nullptr, IDC_WAIT));
		borrowed.window_proc(legacy.handle, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(5, 5));
		FGUI_CHECK(GetCapture() == legacy.handle && GetCursor() == LoadCursorW(nullptr, IDC_WAIT));
		ReleaseCapture();
	}
	c_context context;
	FGUI_CHECK(initialize_unpaced(context, 2)); // its window has a procedure of its own
	check_cursor(*context.get_window());
	FGUI_CHECK(&context.get_renderer()->input() == &context.get_input());
	context.shutdown();
	MSG msg{};
	while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
		DispatchMessageW(&msg);
	check_custody(0, 0);
}
