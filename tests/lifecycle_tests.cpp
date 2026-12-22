#include "gpu_fixture.h"
#include "gpu_watchdog.h"
#include "test.h"
#include <flashgui_dx11.h>
#include <flashgui_dx12.h>
#include "../flashgui/backend.h"
#include "../flashgui/resources.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>

namespace {
	using namespace fgui;
	using namespace fgui::tests;

	constexpr rgba red{ 255, 0, 0, 255 };
	constexpr rgba blue{ 0, 0, 255, 255 };
	constexpr rgba host{ 0, 81, 0, 156 };

	enum class fault { none, setup, record, close, signal, wait, resize, after_issue };
	struct s_setup_failure {};
	struct s_after_issue {};
	struct s_destroy_failure {};

	struct s_trace {
		fault m_fault = fault::none;
		std::string m_calls;
		s_draw_list m_last;
		uint64_t m_record_ns = 0;
		bool m_throw_on_second = false;
		int m_shutdowns = 0;
		int m_destructors = 0;

		void expect(const char* calls) {
			std::printf("simulated:%s\n", m_calls.c_str());
			if (m_calls != calls)
				std::printf("expected:%s\n", calls);
			FGUI_CHECK(m_calls == calls);
			m_calls.clear();
		}
	};

	// one slot unless the drain test needs a second release to fail
	class c_scripted_backend final : public c_backend {
	public:
		explicit c_scripted_backend(s_trace& trace) : m_trace(trace) {}
		~c_scripted_backend() override { ++m_trace.m_destructors; }
		void shutdown() override { ++m_trace.m_shutdowns; }

		void begin_frame() override {
			m_frame_result = {};
			m_recording = m_width && m_trace.m_fault != fault::record;
			m_trace.m_calls += m_recording ? " begin" : " no_recording";
		}
		void submit(const s_draw_list& list) override {
			// observe the renderer even when the backend would ignore the call
			m_trace.m_calls += " submit:" + std::to_string(list.instances.size());
			m_trace.m_last = list;
		}
		void end_frame() override {
			if (!m_recording)
				m_trace.m_calls += " skipped";
			else if (m_trace.m_fault == fault::close)
				m_trace.m_calls += " close_failed";
			else if (m_trace.m_fault == fault::after_issue) {
				m_recording = false;
				m_frame_result.m_recording = frame_recording::closed;
				m_frame_result.m_issued = true;
				m_trace.m_calls += " issued:throw";
				if (auto stats = frame_stats())
					m_trace.m_record_ns = stats->m_record_ns;
				throw s_after_issue{};
			} else if (m_trace.m_fault == fault::signal) {
				m_frame_result.m_recording = frame_recording::closed;
				m_frame_result.m_issued = true;
				m_frame_result.m_signal_error = static_cast<int32_t>(E_FAIL);
				if (auto stats = frame_stats()) {
					stats->m_submitted = true;
					++stats->m_gpu_missing;
				}
				m_trace.m_calls += " executed:signal_failed";
				m_unknown = true;
			} else {
				m_frame_result.m_recording = frame_recording::closed;
				m_frame_result.m_issued = true;
				m_trace.m_calls += " executed";
			}
			m_recording = false;
		}
		void abandon_frame() override {
			m_trace.m_calls += " abandon";
			m_recording = false;
		}
		void post_present() override { m_trace.m_calls += " present"; }

		texture_handle create_texture(uint32_t width, uint32_t height, const uint8_t* data) override {
			FGUI_CHECK(width && height && data);
			if (width > 1 || height > 1)
				m_trace.m_calls += " atlas";
			if (m_occupied) {
				if (m_trace.m_throw_on_second && !m_second) {
					m_trace.m_calls += " create:3";
					m_second = true;
					return 3;
				}
				m_trace.m_calls += " full";
				return 0;
			}
			m_trace.m_calls += " create:2";
			m_occupied = true;
			return 2;
		}
		void destroy_texture(texture_handle texture) override {
			if (texture == 3) {
				FGUI_CHECK(m_second);
				if (m_trace.m_throw_on_second) {
					m_trace.m_throw_on_second = false;
					m_trace.m_calls += " destroy:3:throw";
					throw s_destroy_failure{};
				}
				m_trace.m_calls += " destroy:3 free:3";
				m_second = false;
				++m_frees;
				return;
			}
			FGUI_CHECK(texture == 2 && m_occupied && !m_pending_free);
			m_pending_free = true;
			m_trace.m_calls += " destroy:2";
			if (!m_unknown)
				retire();
		}
		uint32_t texture_free_count() const override { return m_frees; }
		void wait_for_gpu() override {
			if (m_trace.m_fault == fault::wait) {
				m_trace.m_calls += " wait_failed";
				return;
			}
			m_trace.m_calls += " completed";
			m_unknown = false;
			if (m_pending_free)
				retire();
		}

		void release_resources() override {
			m_trace.m_calls += " release";
			m_width = 0;
		}
		void resize(uint32_t width, uint32_t height) override {
			FGUI_CHECK(!width && !height);
			m_width = m_trace.m_fault == fault::resize ? 0u : 48u;
			m_trace.m_calls += m_width ? " ready" : " resize_failed";
		}
		uint32_t get_width() const override {
			if (m_trace.m_fault == fault::setup)
				throw s_setup_failure{};
			return m_width;
		}
		uint32_t get_height() const override { return m_width / 2; }
		bool is_device_lost() const override { return false; }
		void set_vsync(bool) override {}

	private:
		void retire() {
			m_trace.m_calls += " free:2";
			m_pending_free = m_occupied = false;
			++m_frees;
		}

		s_trace& m_trace;
		uint32_t m_width = 32;
		uint32_t m_frees = 0;
		bool m_recording = false;
		bool m_occupied = false;
		bool m_second = false;
		bool m_pending_free = false;
		bool m_unknown = false;
	};

	class c_scripted_host {
	public:
		s_trace m_trace;

		c_scripted_host() {
			FGUI_CHECK(!render && !window);
			const auto module = GetModuleHandleW(nullptr);
			m_hwnd.reset(CreateWindowExW(0, L"STATIC", nullptr, 0, 0, 0, 32, 16, HWND_MESSAGE, nullptr, module, nullptr));
			FGUI_CHECK(m_hwnd);
			window = std::make_unique<c_window>(false, GetCurrentProcessId(), module, m_hwnd.get());
		}
		~c_scripted_host() {
			render.reset();
			window.reset();
		}
		void attach() {
			auto renderer = std::make_unique<c_renderer>(std::make_unique<c_scripted_backend>(m_trace));
			renderer->initialize();
			render = std::move(renderer);
		}

	private:
		std::unique_ptr<HWND__, decltype(&DestroyWindow)> m_hwnd{ nullptr, DestroyWindow };
	};

	void queue_unload() {
		const auto image = render->load_image(red.data(), 1, 1);
		const auto& resources = s_backend_access::resources(*render);
		FGUI_CHECK(image && resources.resolve(image) == 2);
		render->begin_frame();
		render->draw_image(image, { 1, 2 }, { 3, 4 });
		render->unload_image(image);
		FGUI_CHECK(!resources.resolve(image));
		render->draw_image(image, { 4, 5 }, { 3, 4 });
		render->unload_image(image);
		const auto pending = render->get_resource_stats();
		FGUI_CHECK(!pending.m_live_images && pending.m_pending_releases == 1);
		const auto failed = render->load_image(blue.data(), 1, 1);
		FGUI_CHECK(!failed);
		render->draw_image(failed, { 7, 8 }, { 1, 1 });
		render->unload_image(failed);
	}
}

FGUI_TEST(lifecycle_setup_resize) {
	c_scripted_host fixture;
	auto& trace = fixture.m_trace;
	trace.m_fault = fault::setup;
	try {
		fixture.attach();
		FGUI_CHECK(false);
	} catch (const s_setup_failure&) {
		FGUI_CHECK(trace.m_shutdowns == 1 && trace.m_destructors == 1);
	}
	trace.m_fault = fault::none;
	fixture.attach();
	FGUI_CHECK(window->width == 32 && window->height == 16);
	release_swapchain_buffers();
	trace.m_fault = fault::resize;
	FGUI_CHECK(!recreate_swapchain_buffers() && !is_device_lost());
	queue_unload();
	render->end_frame();
	trace.expect(" release resize_failed create:2 no_recording full submit:0 skipped destroy:2 free:2");
	FGUI_CHECK(trace.m_last.cmds.empty() && window->width == 32 && window->height == 16);
	trace.m_fault = fault::none;
	FGUI_CHECK(recreate_swapchain_buffers());
	FGUI_CHECK(window->width == 48 && window->height == 24);
	queue_unload();
	render->end_frame();
	trace.expect(" ready create:2 begin full submit:1 executed destroy:2 free:2");
	const auto& cmd = trace.m_last.cmds.at(0);
	FGUI_CHECK(cmd.texture == 2 && cmd.scissor.right == 48 && cmd.scissor.bottom == 24);
	render.reset();
	FGUI_CHECK(trace.m_shutdowns == 2 && trace.m_destructors == 2);
}

FGUI_TEST(lifecycle_record_submit) {
	c_scripted_host fixture;
	fixture.attach();
	auto& trace = fixture.m_trace;
	const auto start = input.get_frame();
	trace.m_fault = fault::record;
	queue_unload();
	render->end_frame();
	trace.expect(" create:2 no_recording full submit:1 skipped destroy:2 free:2");
	trace.m_fault = fault::close;
	queue_unload();
	render->end_frame();
	render->abandon_frame();
	trace.expect(" create:2 begin full submit:1 close_failed destroy:2 free:2");
	trace.m_fault = fault::none;
	queue_unload();
	render->abandon_frame();
	render->abandon_frame();
	trace.expect(" create:2 begin full abandon destroy:2 free:2");
	queue_unload();
	render->begin_frame();
	render->end_frame();
	trace.expect(" create:2 begin full destroy:2 free:2 begin submit:0 executed");
	FGUI_CHECK(input.get_frame() == start + 5 && trace.m_last.cmds.empty());
}

namespace {
	enum class cleanup { retry_end, abandon, forgotten };

	void issued_then_throw(cleanup action) {
		for (bool profile : { false, true }) {
			c_scripted_host fixture;
			fixture.attach();
			auto& trace = fixture.m_trace;
			trace.m_fault = fault::after_issue;
			render->set_frame_stats(profile);
			const auto start = input.get_frame();
			input.add_text(L'Q');
			queue_unload();
			try {
				render->end_frame();
				FGUI_CHECK(false);
			} catch (const s_after_issue&) {}
			trace.expect(" create:2 begin full submit:1 issued:throw");
			FGUI_CHECK(input.get_frame() == start && input.state().text_input == L"Q");
			FGUI_CHECK(render->get_resource_stats().m_pending_releases == 1);

			trace.m_fault = fault::none;
			if (action == cleanup::forgotten)
				render->begin_frame();
			else if (action == cleanup::retry_end)
				render->end_frame();
			else
				render->abandon_frame();
			trace.expect(action == cleanup::forgotten ? " destroy:2 free:2 begin" : " destroy:2 free:2");
			FGUI_CHECK(input.get_frame() == start + 1 && input.state().text_input.empty());
			FGUI_CHECK(!render->get_resource_stats().m_pending_releases);
			s_frame_stats stats{};
			FGUI_CHECK(render->get_frame_stats(stats) == profile);
			if (profile) {
				FGUI_CHECK(stats.m_frame_id == 1 && stats.m_instances == 1 && stats.m_commands == 1);
				FGUI_CHECK(stats.m_submitted && !stats.m_abandoned && !stats.m_skipped && !stats.m_presented);
				FGUI_CHECK(stats.m_record_ns == trace.m_record_ns);
			}

			if (action != cleanup::forgotten) {
				render->abandon_frame();
				render->end_frame();
				render->begin_frame();
			}
			render->end_frame();
			trace.expect(action == cleanup::forgotten ? " submit:0 executed" : " begin submit:0 executed");
			FGUI_CHECK(input.get_frame() == start + 2);
		}
	}
}

FGUI_TEST(lifecycle_issued_retry) {
	issued_then_throw(cleanup::retry_end);
}

FGUI_TEST(lifecycle_issued_abandon) {
	issued_then_throw(cleanup::abandon);
}

FGUI_TEST(lifecycle_issued_forgotten) {
	issued_then_throw(cleanup::forgotten);
}

namespace {
	void interrupted_drain(cleanup action, cleanup retry = cleanup::abandon) {
		for (bool profile : { false, true }) {
			c_scripted_host fixture;
			fixture.attach();
			auto& trace = fixture.m_trace;
			trace.m_throw_on_second = true;
			render->set_frame_stats(profile);
			const auto start = input.get_frame();
			const auto first = render->load_image(red.data(), 1, 1);
			const auto second = render->load_image(blue.data(), 1, 1);
			FGUI_CHECK(first && second);
			input.add_text(L'D');
			render->begin_frame();
			render->draw_image(first, { 0, 0 }, { 4, 4 });
			render->unload_image(first);
			render->unload_image(second);
			trace.expect(" create:2 create:3 begin");
			try {
				if (action == cleanup::forgotten)
					render->begin_frame();
				else if (action == cleanup::abandon)
					render->abandon_frame();
				else
					render->end_frame();
				FGUI_CHECK(false);
			} catch (const s_destroy_failure&) {}
			if (action == cleanup::forgotten)
				trace.expect(" destroy:2 free:2 destroy:3:throw");
			else if (action == cleanup::abandon)
				trace.expect(" abandon destroy:2 free:2 destroy:3:throw");
			else
				trace.expect(" submit:1 executed destroy:2 free:2 destroy:3:throw");
			FGUI_CHECK(input.get_frame() == start && input.state().text_input == L"D");
			const auto pending = render->get_resource_stats().m_pending_releases;

			// the retired prefix can already belong to a replacement generation
			const auto replacement = render->load_image(red.data(), 1, 1);
			FGUI_CHECK(replacement && replacement != first && !render->is_valid(first) && !render->is_valid(second));
			render->unload_image(first);
			render->draw_text("X", { 0, 0 }, L"Verdana", 16, { 1, 1, 1, 1 });
			if (retry == cleanup::retry_end)
				render->end_frame();
			else if (retry == cleanup::forgotten)
				render->begin_frame();
			else
				render->abandon_frame();
			if (retry == cleanup::forgotten)
				trace.expect(" create:2 destroy:3 free:3 begin");
			else
				trace.expect(action == cleanup::forgotten ? " create:2 abandon destroy:3 free:3" : " create:2 destroy:3 free:3");
			FGUI_CHECK(pending == 1 && !render->get_resource_stats().m_pending_releases);
			FGUI_CHECK(input.get_frame() == start + 1 && input.state().text_input.empty());
			s_frame_stats stats{};
			FGUI_CHECK(render->get_frame_stats(stats) == profile);
			if (profile) {
				FGUI_CHECK(stats.m_frame_id == 1 && stats.m_instances == 1 && stats.m_commands == 1);
				FGUI_CHECK(stats.m_submitted == (action == cleanup::retry_end));
				FGUI_CHECK(stats.m_abandoned == !stats.m_submitted && !stats.m_skipped);
			}
			if (retry != cleanup::forgotten) {
				render->abandon_frame();
				render->end_frame();
				render->begin_frame();
				trace.expect(" begin");
			}
			render->draw_image(replacement, { 0, 0 }, { 4, 4 });
			render->unload_image(replacement);
			render->end_frame();
			trace.expect(" submit:1 executed destroy:2 free:2");
			FGUI_CHECK(input.get_frame() == start + 2);
		}
	}
}

FGUI_TEST(lifecycle_drain_forgotten) {
	interrupted_drain(cleanup::forgotten);
}

FGUI_TEST(lifecycle_drain_abandon) {
	interrupted_drain(cleanup::abandon);
}

FGUI_TEST(lifecycle_drain_issued) {
	for (auto retry : { cleanup::abandon, cleanup::retry_end, cleanup::forgotten })
		interrupted_drain(cleanup::retry_end, retry);
}

FGUI_TEST(lifecycle_unknown_completion) {
	c_scripted_host fixture;
	fixture.attach();
	auto& trace = fixture.m_trace;
	trace.m_fault = fault::signal;
	render->set_frame_stats(true);
	queue_unload();
	render->end_frame();
	render->abandon_frame();
	trace.expect(" create:2 begin full submit:1 executed:signal_failed destroy:2");
	FGUI_CHECK(trace.m_last.cmds.size() == 1 && trace.m_last.cmds.front().texture == 2);

	const auto& result = s_backend_access::get(render.get())->frame_result();
	FGUI_CHECK(result.m_recording == frame_recording::closed && result.m_issued);
	FGUI_CHECK(result.m_signal_error == E_FAIL && result.m_present == frame_present::not_attempted);
	s_frame_stats stats{};
	FGUI_CHECK(render->get_frame_stats(stats) && stats.m_frame_id == 1 && stats.m_gpu_missing == 1);
	FGUI_CHECK(stats.m_submitted && !stats.m_skipped && !stats.m_abandoned && !stats.m_presented);

	// the real font cache may retry only after a free, not a destroy request or a wait attempt
	const auto lookup = [] { return render->get_font(L"Verdana", 24); };
	FGUI_CHECK(!lookup());
	trace.m_fault = fault::wait;
	render->wait_for_gpu();
	FGUI_CHECK(!is_device_lost() && !lookup());
	trace.expect(" atlas full wait_failed");
	trace.m_fault = fault::none;
	render->wait_for_gpu();
	const auto font = lookup();
	const auto& resources = s_backend_access::resources(*render);
	FGUI_CHECK(font && lookup() == font && resources.resolve(font) == 2);
	trace.expect(" completed free:2 atlas create:2");
	render->begin_frame();
	render->draw_text("H", { 0, 0 }, font, { 1, 1, 1, 1 });
	render->unload_font(font);
	FGUI_CHECK(!resources.resolve(font));
	render->unload_font(font);
	render->draw_text("H", { 9, 0 }, font, { 1, 1, 1, 1 });
	render->end_frame();
	trace.expect(" begin submit:1 executed destroy:2 free:2");
	FGUI_CHECK(trace.m_last.cmds.size() == 1 && trace.m_last.cmds.front().texture == 2);
	const auto replacement = render->load_image(blue.data(), 1, 1);
	FGUI_CHECK(replacement && resources.resolve(replacement) == 2);
	render->unload_font(font);
	render->unload_image(replacement);
	trace.expect(" create:2 destroy:2 free:2");
}

namespace {
	template <typename t_expected>
	void check_frame(c_gpu_fixture& gpu, const char* label, int width, int height, t_expected expected) {
		const auto frame = gpu.readback();
		FGUI_CHECK(frame.size() == size_t(width) * height);
		size_t changed = 0, channels = 0;
		int maximum = 0;
		for (int y = 0; y < height; ++y) {
			for (int x = 0; x < width; ++x) {
				const auto& a = frame[y * width + x];
				const auto b = expected(x, y);
				if (a == b)
					continue;
				if (!changed)
					std::printf("%s (%d,%d): got [%d,%d,%d,%d] expected [%d,%d,%d,%d]\n", label,
						x, y, a[0], a[1], a[2], a[3], b[0], b[1], b[2], b[3]);
				++changed;
				for (size_t c = 0; c < a.size(); ++c) {
					channels += a[c] != b[c];
					maximum = std::max(maximum, std::abs(a[c] - b[c]));
				}
			}
		}
		std::printf("%s %dx%d: changed pixels=%zu channels=%zu max_error=%d\n", label, width, height, changed, channels, maximum);
		FGUI_CHECK(changed == 0);
		gpu.present();
	}

	void resize(c_gpu_fixture& gpu, UINT width, UINT height) {
		release_swapchain_buffers();
		gpu.resize(width, height, 2, DXGI_FORMAT_R8G8B8A8_UNORM);
		FGUI_CHECK(recreate_swapchain_buffers());
		FGUI_CHECK(window->width == width && window->height == height);
	}

	void stress(gpu_api api) {
		c_gpu_watchdog watchdog;
		c_gpu_fixture gpu(api);
		gpu.attach();
		resize(gpu, 600, 500);
		gpu.clear();
		render->begin_frame();
		for (int i = 0; i < 300000; ++i) {
			const int x = i % 600, y = i / 600;
			render->draw_quad({ x, y }, { 1, 1 }, { float(x % 2), float(y % 2), 1, 1 });
		}
		render->end_frame();
		check_frame(gpu, "300k", 600, 500, [](int x, int y) {
			return rgba{ uint8_t((x & 1) * 255), uint8_t((y & 1) * 255), 255, 255 };
		});

		// rotate back through the grown slot before shrinking the swapchain
		for (int i = 0; i < 2; ++i) {
			gpu.clear();
			render->begin_frame();
			render->draw_quad({ 599, 499 }, { 1, 1 }, { 1, 0, 0, 1 });
			render->end_frame();
			check_frame(gpu, "reuse", 600, 500, [](int x, int y) { return x == 599 && y == 499 ? red : host; });
		}
		resize(gpu, 1, 1);
		gpu.clear();
		render->begin_frame();
		render->draw_quad({ 0, 0 }, { 1, 1 }, { 0, 0, 1, 1 });
		render->end_frame();
		check_frame(gpu, "tiny", 1, 1, [](int, int) { return blue; });
		gpu.finish();
	}

	void recycled_image(gpu_api api) {
		c_gpu_watchdog watchdog;
		c_gpu_fixture gpu(api);
		gpu.attach();
		const auto stale = render->load_image(red.data(), 1, 1);
		const auto& resources = s_backend_access::resources(*render);
		const auto slot = resources.resolve(stale);
		FGUI_CHECK(stale && slot == 2);
		render->unload_image(stale);
		const auto replacement = render->load_image(blue.data(), 1, 1);
		FGUI_CHECK(replacement && replacement != stale && resources.resolve(replacement) == slot);
		FGUI_CHECK(!resources.resolve(stale));
		gpu.clear();
		render->begin_frame();
		render->draw_image(stale, { 0, 0 }, { 8, 8 });
		render->draw_quad({ 8, 0 }, { 8, 8 }, { 1, 0, 0, 1 });
		render->draw_image(replacement, { 16, 0 }, { 8, 8 });
		render->end_frame();
		check_frame(gpu, "recycled", 96, 64, [](int x, int y) {
			return y >= 8 || x < 8 || x >= 24 ? host : x < 16 ? red : blue;
		});

		render->unload_image(stale);
		gpu.clear();
		render->begin_frame();
		render->draw_image(replacement, { 0, 0 }, { 8, 8 });
		render->end_frame();
		check_frame(gpu, "stale unload", 96, 64, [](int x, int y) {
			return x < 8 && y < 8 ? blue : host;
		});
		render->unload_image(replacement);
		gpu.finish();
	}

	void image_lifetime(gpu_api api) {
		c_gpu_watchdog watchdog;
		c_gpu_fixture gpu(api);
		if (api == gpu_api::dx11)
			FGUI_CHECK(!initialize_dx11(2, nullptr));
		else
			FGUI_CHECK(!initialize(2, nullptr, nullptr));
		FGUI_CHECK(!render && !window);
		gpu.attach();
		const auto image = render->load_image(red.data(), 1, 1);
		const auto& resources = s_backend_access::resources(*render);
		const auto dead = resources.resolve(image);
		FGUI_CHECK(image && dead == 2);
		gpu.clear();
		render->begin_frame();
		render->draw_image(image, { 0, 0 }, { 8, 8 });
		render->unload_image(image);
		const auto other = render->load_image(blue.data(), 1, 1);
		const auto live = resources.resolve(other);
		FGUI_CHECK(other && other != image && live == 3 && !resources.resolve(image));
		render->draw_image(image, { 16, 0 }, { 8, 8 });
		render->unload_image(image);
		render->draw_image(other, { 8, 0 }, { 8, 8 });
		render->end_frame();
		check_frame(gpu, "deferred", 96, 64, [](int x, int y) {
			return y >= 8 || x >= 16 ? host : x < 8 ? red : blue;
		});

		// a dead (not recycled) slot must not hide adjacent untextured geometry
		gpu.clear();
		render->begin_frame();
		render->draw_image(image, { 0, 0 }, { 8, 8 });
		render->draw_quad({ 8, 0 }, { 8, 8 }, { 1, 0, 0, 1 });
		render->draw_image({}, { 16, 0 }, { 8, 8 });
		render->draw_image(other, { 24, 0 }, { 8, 8 });
		render->end_frame();
		const auto expected = [](int x, int y) {
			if (y < 8 && x >= 8 && x < 16)
				return red;
			return y < 8 && x >= 24 && x < 32 ? blue : host;
		};
		check_frame(gpu, "dead and empty handles", 96, 64, expected);

		// typed rejection must not mask the native transparent fallback or drop a batched quad
		constexpr s_rect clip{ 0, 0, 96, 64 };
		constexpr uint32_t image_quad = 7;
		s_draw_list raw;
		const auto push = [&](int x, texture_handle slot) {
			raw.push({ { x, 0 }, { 8, 8 }, { 1, 1, 1, 1 }, 0, 0, image_quad }, slot, clip);
		};
		push(0, dead);
		raw.push({ { 8, 0 }, { 8, 8 }, { 1, 0, 0, 1 } }, 0, clip);
		push(16, UINT16_MAX);
		push(24, live);
		FGUI_CHECK(raw.cmds.size() == 3 && raw.cmds[0].instance_count == 2 && raw.cmds[1].texture == UINT16_MAX);
		auto backend = s_backend_access::get(render.get());
		gpu.clear();
		backend->begin_frame();
		backend->submit(raw);
		backend->end_frame();
		check_frame(gpu, "dead and invalid slots", 96, 64, expected);
		render->unload_image(other);
		gpu.finish();
	}
}

FGUI_TEST(gpu_first_indexed_dx12) {
	c_gpu_watchdog watchdog;
	c_gpu_fixture gpu(gpu_api::dx12);
	gpu.attach();
	gpu.clear();
	render->begin_frame();
	render->draw_quad({ 11, 7 }, { 48, 48 }, { 216.f / 255, 0, 0, 1.f / 3 });
	render->end_frame();
	check_frame(gpu, "first indexed quad", 96, 64, [](int x, int y) {
		return x >= 11 && x < 59 && y >= 7 && y < 55 ? rgba{ 72, 54, 0, 189 } : host;
	});
	gpu.finish();
}

FGUI_TEST(gpu_stress_dx11) {
	stress(gpu_api::dx11);
}

FGUI_TEST(gpu_stress_dx12) {
	stress(gpu_api::dx12);
}

FGUI_TEST(gpu_recycled_image_dx11) {
	recycled_image(gpu_api::dx11);
}

FGUI_TEST(gpu_recycled_image_dx12) {
	recycled_image(gpu_api::dx12);
}

FGUI_TEST(gpu_image_lifetime_dx11) {
	image_lifetime(gpu_api::dx11);
}

FGUI_TEST(gpu_image_lifetime_dx12) {
	image_lifetime(gpu_api::dx12);
}
