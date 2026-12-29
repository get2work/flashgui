#include "hosted_fixture.h"
#include "owned_process.h"
#include "pixel_scene.h"
#include <flashgui_dx12.h>
#include "../flashgui/hosted_frames.h"
#include "unpaced.h"
#include <crtdbg.h>
#include <d3d10.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <iostream>
#include <sstream>
#include <thread>

// the d3d11 half of docs/hosted_rendering_design.md, 13. what flashgui may call natively is checked in native_hosted
namespace {
	using namespace fgui;
	using namespace fgui::tests;
	using pixel_scene::check_scene, pixel_scene::compare, pixel_scene::draw_scene, pixel_scene::load_scene, pixel_scene::opaque, pixel_scene::white;
	using draw_calls = std::function<void(c_renderer&)>;

	constexpr uint8_t red_pixel[] = { 255, 0, 0, 255 };
	constexpr uint8_t blue_pixel[] = { 0, 0, 255, 255 };
	constexpr rgba background = pixel_scene::host;
	constexpr rgba red{ 255, 0, 0, 255 };
	constexpr rgba blue{ 0, 0, 255, 255 };

	// d3d11 has no reports and no pending uploads, so these fields are the same after every call. only a failed growth drops instances
	bool returns(const s_hosted_result& result, hosted_status status, uint64_t dropped = 0) {
		if (result.m_status != status)
			std::printf("status %d instead of %d, error 0x%08x\n", int(result.m_status), int(status), unsigned(result.m_error));
		if (result.m_dropped_instances != dropped)
			std::printf("dropped %llu instead of %llu\n", static_cast<unsigned long long>(result.m_dropped_instances), static_cast<unsigned long long>(dropped));
		return result.m_status == status && bool(result) == (status == hosted_status::ok) && (!result || !result.m_error) &&
			!result.m_ticket && !result.m_uploads && !result.m_missing_draws && result.m_dropped_instances == dropped;
	}

#define FGUI_RESULT(call, status) FGUI_CHECK(returns((call), hosted_status::status))

// every case runs in a child on a private desktop, which is stopped after 60 seconds. a crash there fails only that case
#define FGUI_HOSTED_TEST(name) \
	static void name##_worker(); \
	FGUI_TEST(name) { if (owned_worker(#name)) name##_worker(); } \
	static void name##_worker()

	// what the library says about a call that the test refuses. anywhere else its messages fail the case
	class c_refusal_log {
	public:
		~c_refusal_log() {
			std::cerr.rdbuf(m_narrow);
			std::wcerr.rdbuf(m_wide);
		}

	private:
		std::stringbuf m_text;
		std::wstringbuf m_wide_text;
		std::streambuf* m_narrow = std::cerr.rdbuf(&m_text);
		std::wstreambuf* m_wide = std::wcerr.rdbuf(&m_wide_text);
	};

	// a report of another context. d3d11 never hands one out
	c_hosted_ticket foreign_ticket() {
		c_hosted_frames frames(7, 1);
		uint32_t slot = 0;
		c_hosted_ticket ticket;
		FGUI_CHECK(frames.begin(slot, ticket) == hosted_status::ok && ticket);
		return ticket;
	}

	void check_no_info(const c_context& context, image_handle image = {}, font_handle font = {}) {
		const auto info = get_hosted_info(context);
		FGUI_CHECK(!info.m_frame_slots && !info.m_unreported && !info.m_in_flight && !info.m_unknown && !info.m_pending_uploads && !info.m_retiring_textures);
		FGUI_CHECK(!is_upload_pending(context, image) && !is_upload_pending(context, font));
	}

	void check_idle(c_context& context) {
		FGUI_CHECK(!context.get_renderer() && !context.get_window());
		FGUI_CHECK(!is_window_alive(context) && !is_device_lost(context) && !render && !window);
		check_no_info(context);
	}

	c_renderer& start(c_context& context, const c_dx11_host& host) {
		FGUI_RESULT(initialize_hosted(context, host.config()), ok);
		FGUI_CHECK(context.get_renderer());
		return *context.get_renderer();
	}

	s_hosted_result draw_frame(c_context& context, const s_host_target& target, const draw_calls& draw) {
		FGUI_RESULT(begin_frame_hosted(context, target.frame()), ok);
		draw(*context.get_renderer());
		return end_frame_hosted(context);
	}

	void shared_scene(c_renderer& renderer) {
		const auto assets = load_scene(renderer);
		draw_scene(assets, renderer);
		// the frame still draws them
		renderer.unload_image(assets.m_green);
		renderer.unload_image(assets.m_yellow);
		renderer.unload_font(assets.m_font);
	}

	void check_shared_scene(c_context& context, c_dx11_host& host, const s_host_target& target) {
		host.clear(target, background);
		FGUI_RESULT(draw_frame(context, target, shared_scene), ok);
		check_scene(host.read(target), background);
	}

	void check_color(c_dx11_host& host, const s_host_target& target, const rgba& color, const char* label) {
		compare(label, host.read(target), pixels(size_t(target.m_width) * target.m_height, color), target.m_width, target.m_height);
	}

	void fill(c_renderer& renderer, const rgba& color) {
		renderer.draw_quad({ 0, 0 }, { 16384, 16384 }, { color[0] / 255.f, color[1] / 255.f, color[2] / 255.f, color[3] / 255.f });
	}

	// every public drawing call, with alpha, overlaps, rotation, fractions and clips
	void draw_calls_of(c_renderer& r, bool text) {
		const uint8_t texels[] = { 255, 0, 0, 255, 0, 0, 255, 128, 255, 255, 255, 64, 0, 255, 0, 255 };
		const auto image = r.load_image(texels, 2, 2);
		const auto font = text ? r.get_font(L"Verdana", 13) : font_handle{};
		FGUI_CHECK(image && bool(font) == text);
		r.draw_quad({ 0, 0 }, { 60, 40 }, { .1f, .12f, .15f, .9f });
		r.draw_quad({ 30, 10 }, { 30, 14 }, { 1, .5f, 0, .5f }, .4f);
		r.draw_quad({ 60, 60 }, { -20, -12 }, { 0, .8f, 1, .3f });
		r.draw_quad_outline({ 4, 4 }, { 40, 30 }, { 1, 1, 0, .8f }, 2.f, .1f);
		r.draw_line({ 2, 60 }, { 90, 20 }, { .2f, .4f, 1, 1 }, 1.f);
		r.draw_line({ 10, 10 }, { 80, 50 }, { 1, 0, .4f, .6f }, 4.f);
		r.draw_circle({ 50, 20 }, { 30, 22 }, { 0, 1, 0, .4f }, .3f);
		r.draw_circle_outline({ 44, 8 }, { 26, 26 }, { 1, 1, 1, .7f }, 0.f, 3.f);
		r.draw_triangle({ 70, 40 }, { 92, 44 }, { 78, 62 }, { 1, 0, 0, .7f });
		r.draw_image(image, { 62, 2 }, { 24, 18 }, { 1, .8f, 1, .75f });
		r.draw_image(image, { 40, 44 }, { -18, 16 });
		r.push_clip_rect({ 6, 6 }, { 60, 40 });
		if (text)
			r.draw_text("Hg\n\tay", { 8, 8 }, font, { 1, 1, 1, .9f });
		r.push_clip_rect_f(s_rectf::from_edges(10.4f, 9.6f, 33.3f, 25.5f));
		r.draw_quad({ 0, 0 }, { 96, 64 }, { 0, 1, 1, .25f });
		r.push_clip_rect({ 200, 200 }, { 10, 10 });
		r.draw_quad({ 0, 0 }, { 300, 300 }, opaque);
		r.pop_clip_rect();
		r.pop_clip_rect();
		if (text)
			r.draw_text("over", { 20, 20 }, L"Verdana", 16, { 1, .3f, .3f, 1 });
		r.pop_clip_rect();

		// logical units, so these follow the scale
		r.draw_quad_desc({ s_rectf::from_edges(3.25f, 30.5f, 21.75f, 44.125f), { .3f, .9f, .4f, .5f }, .2f });
		r.draw_quad_desc({ s_rectf::from_edges(3.25f, 45.5f, 21.75f, 52.125f), { .9f, .2f, .4f, .5f }, 0, pixel_snap::nearest });
		r.draw_circle_desc({ s_rectf::from_edges(24.3f, 30.1f, 40.9f, 41.7f), { 1, 1, 1, .5f } });
		s_outline_desc rim{};
		rim.m_bounds = s_rectf::from_edges(42.6f, 28.4f, 58.2f, 39.9f);
		rim.m_width = 1.5f;
		r.draw_quad_outline_desc(rim);
		r.draw_circle_outline_desc(rim);
		r.draw_line_desc({ { 1.5f, 1.25f }, { 47.75f, 31.5f }, { 1, 1, 0, .5f }, 1.75f });
		r.draw_triangle_desc({ { 30.5f, 3.25f }, { 44.25f, 8.75f }, { 33.1f, 15.6f }, { 0, 0, 1, .5f } });
		r.draw_image_desc({ image, s_rectf::from_edges(47.3f, 20.2f, 31.6f, 27.9f), { 1, 1, 1, .8f } });
		if (text)
			r.draw_text_desc("Fj 12", { L"Verdana", 11.5f, { 24.4f, 14.6f }, { .8f, 1, .8f, 1 } });
		r.unload_image(image);
	}

	void draw_everything(c_renderer& r) { draw_calls_of(r, true); }
	void draw_shapes(c_renderer& r) { draw_calls_of(r, false); } // the same without glyphs

	struct s_shot {
		pixels m_pixels;
		s_frame_stats m_stats{};
	};

	// the existing external mode on the swapchain's buffer
	s_shot draw_external(c_context& reference, c_dx11_host& host, const draw_calls& draw, float scale) {
		s_shot shot;
		auto& renderer = *reference.get_renderer();
		renderer.set_frame_stats(true);
		FGUI_CHECK(renderer.set_dpi_scale(scale));
		const auto buffer = host.back_buffer();
		host.clear(buffer, background);
		renderer.begin_frame();
		draw(renderer);
		renderer.end_frame();
		FGUI_CHECK(renderer.get_frame_stats(shot.m_stats) && shot.m_stats.m_submitted);
		shot.m_pixels = host.read(buffer);
		return shot;
	}

	s_shot draw_external(c_dx11_host& host, const draw_calls& draw, float scale) {
		c_context reference;
		FGUI_CHECK(initialize_dx11(reference, 2, host.swapchain()));
		return draw_external(reference, host, draw, scale);
	}

	s_shot draw_hosted(c_context& context, c_dx11_host& host, const s_host_target& target, const draw_calls& draw, float scale) {
		s_shot shot;
		auto& renderer = *context.get_renderer();
		renderer.set_frame_stats(true);
		FGUI_CHECK(renderer.set_dpi_scale(scale));
		host.clear(target, background);
		FGUI_RESULT(draw_frame(context, target, draw), ok);
		FGUI_CHECK(renderer.get_frame_stats(shot.m_stats));
		shot.m_pixels = host.read(target);
		return shot;
	}

	size_t count_changed(const pixels& image) {
		return size_t(std::count_if(image.begin(), image.end(), [](const rgba& pixel) { return pixel != background; }));
	}

	// a whole set of bindings, which also decides the feature level and which interfaces work while it is active
	ComPtr<ID3DDeviceContextState> make_context_state(const c_dx11_host& host, D3D_FEATURE_LEVEL level, const IID& emulated) {
		ComPtr<ID3D11Device1> device;
		ComPtr<ID3DDeviceContextState> state;
		FGUI_CHECK(host.device()->QueryInterface(IID_PPV_ARGS(&device)) == S_OK);
		FGUI_CHECK(device->CreateDeviceContextState(0, &level, 1, D3D11_SDK_VERSION, emulated, nullptr, &state) == S_OK);
		return state;
	}

	// returns the one that was active
	ComPtr<ID3DDeviceContextState> swap_context_state(const c_dx11_host& host, const ComPtr<ID3DDeviceContextState>& state) {
		ComPtr<ID3D11DeviceContext1> context;
		ComPtr<ID3DDeviceContextState> previous;
		FGUI_CHECK(host.context()->QueryInterface(IID_PPV_ARGS(&context)) == S_OK);
		context->SwapDeviceContextState(state.Get(), &previous);
		return previous;
	}

	// draws the shared scene in the middle of a host that has bound everything there is
	void keep_state(target_use use, D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_1, D3D_DRIVER_TYPE driver = D3D_DRIVER_TYPE_WARP) {
		c_dx11_host host(level, driver);
		D3D11_FEATURE_DATA_D3D11_OPTIONS options{};
		FGUI_CHECK(host.device()->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS, &options, sizeof(options)) == S_OK);
		const auto target = host.make_target(96, 64);
		host.clear(target, background);
		host.bind_everything(target, use, options.ConstantBufferOffsetting != FALSE);
		const c_dx11_state expected(host.context());
		const auto keeps = [&](const char* label) { return c_dx11_state(host.context()).matches(expected, label); };

		c_context context;
		auto& renderer = start(context, host);
		const auto counts = host.references();
		FGUI_CHECK(keeps("initialization"));
		FGUI_RESULT(begin_frame_hosted(context, target.frame()), ok);
		FGUI_CHECK(keeps("begin"));
		shared_scene(renderer);
		FGUI_CHECK(keeps("drawing"));
		FGUI_RESULT(end_frame_hosted(context), ok);
		FGUI_CHECK(keeps("end"));
		host.check_messages(); // d3d11 warns about a target that is still bound as an input, in every frame of the host

		FGUI_RESULT(begin_frame_hosted(context, target.frame()), ok);
		fill(renderer, red);
		renderer.abandon_frame();
		FGUI_CHECK(keeps("abandonment"));
		FGUI_RESULT(draw_frame(context, target, [](c_renderer&) {}), ok);
		FGUI_CHECK(keeps("an empty frame"));
		FGUI_CHECK(host.references() == counts);
		FGUI_RESULT(shutdown_hosted(context), ok);
		FGUI_CHECK(keeps("shutdown") && host.references() == counts);

		host.release_predicate();
		host.check_counters();
		check_scene(host.read(target), background);
		host.finish();
	}
}

FGUI_HOSTED_TEST(hosted_initialize_dx11) {
	c_dx11_host other;
	c_dx11_host host;
	const auto target = host.make_target(96, 64);
	const auto counts = host.references();
	const auto count = [](IUnknown* object) {
		object->AddRef();
		return object->Release();
	};
	const auto device_count = count(host.device()), context_count = count(host.context());
	const auto live = host.live_objects();
	const auto check_released = [&](c_context& context) {
		check_idle(context);
		FGUI_CHECK(host.references() == counts && count(host.context()) == context_count);
		const auto left = host.live_objects();
		for (const auto& object : left) {
			if (!std::count(live.begin(), live.end(), object))
				std::printf("left behind: %s\n", object.c_str());
		}
		FGUI_CHECK(left == live && count(host.device()) == device_count);
	};

	c_context context;
	check_released(context);
	FGUI_RESULT(shutdown_hosted(context), ok);
	auto config = host.config();
	config.m_device = nullptr;
	FGUI_RESULT(initialize_hosted(context, config), invalid_argument);
	config = host.config();
	config.m_context = nullptr;
	FGUI_RESULT(initialize_hosted(context, config), invalid_argument);
	FGUI_RESULT(initialize_hosted(context, s_hosted_dx11_config{}), invalid_argument);
	{
		ComPtr<ID3D11DeviceContext> deferred;
		FGUI_CHECK(host.device()->CreateDeferredContext(0, &deferred) == S_OK);
		config.m_context = deferred.Get();
		FGUI_RESULT(initialize_hosted(context, config), invalid_argument);
	}
	config.m_context = other.context();
	FGUI_RESULT(initialize_hosted(context, config), device_mismatch);
	for (const uint32_t capacity : { 0u, texture_capacity + 1 }) {
		c_context invalid(s_context_config{ capacity });
		FGUI_RESULT(initialize_hosted(invalid, host.config()), invalid_argument);
		check_idle(invalid);
	}
	check_released(context);

	image_handle old_image;
	font_handle old_font;
	for (int life = 0; life < 8; ++life) {
		auto& renderer = start(context, host);
		FGUI_CHECK(!context.get_window() && !is_window_alive(context) && !is_device_lost(context) && !render && !window);
		FGUI_CHECK(count(host.device()) > device_count && count(host.context()) > context_count);
		FGUI_CHECK(!renderer.is_valid(old_image) && !renderer.is_valid(old_font));
		const auto image = renderer.load_image(red_pixel, 1, 1);
		const auto font = renderer.get_font(L"Verdana", 16);
		FGUI_CHECK(image && font && image != old_image && font != old_font);
		check_no_info(context, image, font);

		// a second setup neither rebinds nor counts as success
		FGUI_RESULT(initialize_hosted(context, host.config()), already_initialized);
		FGUI_RESULT(initialize_hosted(context, other.config()), already_initialized);
		FGUI_CHECK(context.get_renderer() == &renderer && renderer.is_valid(image) && renderer.is_valid(font));
		check_shared_scene(context, host, target);
		old_image = image;
		old_font = font;
		if (life % 2)
			context.shutdown();
		else
			FGUI_RESULT(shutdown_hosted(context), ok);
		check_released(context);
		FGUI_RESULT(shutdown_hosted(context), ok);
	}
	{
		c_context scoped(s_context_config{ 1 });
		auto& renderer = start(scoped, host);
		FGUI_CHECK(renderer.load_image(red_pixel, 1, 1) && !renderer.load_image(red_pixel, 1, 1));
	}
	check_released(context);
	other.finish();
	host.finish();
}

FGUI_HOSTED_TEST(hosted_feature_level_dx11) {
	c_dx11_host host(D3D_FEATURE_LEVEL_10_1);
	c_context context;
	FGUI_RESULT(initialize_hosted(context, host.config()), unsupported_device);
	check_idle(context);
	host.finish();
}

// each native object of a setup and of a load is refused once
FGUI_HOSTED_TEST(hosted_setup_faults_dx11) {
	c_dx11_host host;
	const auto target = host.make_target(96, 64);
	const auto live = host.live_objects();
	const auto slots = creation_slots();
	c_context context;
	UINT refused = 0;
	for (UINT nth = 1;; ++nth) {
		FGUI_CHECK(nth < 200);
		UINT calls = 0;
		s_hosted_result result;
		{
			const c_refusal_log log;
			c_dx11_hook hook(host.device(), slots, c_dx11_hook::refuse(nth, E_OUTOFMEMORY, calls));
			result = initialize_hosted(context, host.config());
		}
		if (calls < nth) {
			FGUI_CHECK(returns(result, hosted_status::ok));
			break;
		}
		++refused;
		FGUI_CHECK(returns(result, hosted_status::failed) && result.m_error == E_OUTOFMEMORY);
		check_idle(context);
		FGUI_CHECK(host.live_objects() == live);
	}
	std::printf("refused %u creations of the setup\n", refused);
	FGUI_CHECK(refused >= 10); // shaders, layout, states, samplers and buffers

	auto& renderer = *context.get_renderer();
	for (const bool font : { false, true }) {
		for (UINT nth = 1;; ++nth) {
			UINT calls = 0;
			bool loaded = false;
			{
				const c_refusal_log log;
				c_dx11_hook hook(host.device(), slots, c_dx11_hook::refuse(nth, E_OUTOFMEMORY, calls));
				loaded = font ? bool(renderer.get_font(L"Verdana", 20)) : bool(renderer.load_image(red_pixel, 1, 1));
			}
			FGUI_CHECK(loaded == (calls < nth));
			if (loaded)
				break;
			// a failed font is retried once a texture was freed
			renderer.unload_image(renderer.load_image(blue_pixel, 1, 1));
		}
	}
	check_shared_scene(context, host, target);
	FGUI_RESULT(shutdown_hosted(context), ok);
	FGUI_CHECK(host.live_objects() == live);
	host.finish();
}

// needs the debug heap, which can refuse a single allocation
FGUI_HOSTED_TEST(hosted_out_of_memory_dx11) {
#ifdef _DEBUG
	static long countdown = 0;
	static DWORD thread = 0;
	struct s_refusal {
		explicit s_refusal(long nth) {
			countdown = nth;
			thread = GetCurrentThreadId();
			_CrtSetAllocHook([](int operation, void*, size_t, int type, long, const unsigned char*, int) -> int {
				return operation != _HOOK_ALLOC || type == _CRT_BLOCK || GetCurrentThreadId() != thread || --countdown != 0;
			});
		}
		~s_refusal() { _CrtSetAllocHook(nullptr); }
	};

	c_dx11_host host;
	const auto target = host.make_target(96, 64);
	c_context context;
	auto& renderer = start(context, host);
	auto& source = context.get_input();
	const auto counts = host.references();
	UINT refused = 0;
	size_t length = 64;
	for (long nth = 1;; ++nth) {
		FGUI_CHECK(nth < 100);
		// more text than ever before, so publishing it has to allocate
		source.add_text(std::wstring(length *= 2, L'x'));
		const auto frames = source.get_frame();
		s_hosted_result result;
		{
			const c_refusal_log log;
			s_refusal refusal(nth);
			result = begin_frame_hosted(context, target.frame());
		}
		if (countdown > 0) {
			FGUI_CHECK(returns(result, hosted_status::ok) && source.state().text_input.size() >= length);
			FGUI_RESULT(end_frame_hosted(context), ok);
			break;
		}
		++refused;
		FGUI_CHECK(returns(result, hosted_status::failed) && source.get_frame() == frames);
		FGUI_RESULT(end_frame_hosted(context), no_frame);

		// the target of the failed frame is not waiting for the next one
		host.clear(target, background);
		renderer.begin_frame();
		fill(renderer, red);
		renderer.end_frame();
		check_color(host, target, background, "after a failed begin");
	}
	FGUI_CHECK(refused);

	for (long nth = 1;; ++nth) {
		FGUI_CHECK(nth < 100);
		host.clear(target, background);
		FGUI_RESULT(begin_frame_hosted(context, target.frame()), ok);
		shared_scene(renderer);
		s_hosted_result result;
		{
			const c_refusal_log log;
			s_refusal refusal(nth);
			result = end_frame_hosted(context);
		}
		FGUI_RESULT(end_frame_hosted(context), no_frame);
		if (countdown > 0) {
			FGUI_CHECK(returns(result, hosted_status::ok));
			check_scene(host.read(target), background);
			break;
		}
		FGUI_CHECK(returns(result, hosted_status::failed));
	}
	FGUI_CHECK(host.references() == counts);
	FGUI_RESULT(shutdown_hosted(context), ok);
	host.finish();
#else
	FGUI_SKIP("allocation failures need the debug heap");
#endif
}

FGUI_HOSTED_TEST(hosted_contexts_dx11) {
	c_dx11_host host, other;
	host.make_swapchain(96, 64);
	const auto left = host.make_target(96, 64), right = host.make_target(96, 64), far_target = other.make_target(96, 64);
	c_context first, second, third, external;
	auto& a = start(first, host);
	auto& b = start(second, host);
	auto& c = start(third, other);
	FGUI_CHECK(initialize_dx11(external, 2, host.swapchain()));
	auto& e = *external.get_renderer();
	const auto image_a = a.load_image(red_pixel, 1, 1), image_b = b.load_image(blue_pixel, 1, 1);
	const auto image_c = c.load_image(blue_pixel, 1, 1), image_e = e.load_image(red_pixel, 1, 1);
	FGUI_CHECK(image_a && image_b && image_c && image_e && image_a != image_b && image_a != image_c && image_a != image_e);
	FGUI_CHECK(!b.is_valid(image_a) && !a.is_valid(image_b) && !c.is_valid(image_a) && !e.is_valid(image_a) && !a.is_valid(image_e));

	// all frames are open at once, nobody has touched the shared immediate context yet
	const auto buffer = host.back_buffer();
	for (const auto& target : { left, right, buffer })
		host.clear(target, background);
	other.clear(far_target, background);
	FGUI_RESULT(begin_frame_hosted(first, left.frame()), ok);
	FGUI_RESULT(begin_frame_hosted(second, right.frame()), ok);
	FGUI_RESULT(begin_frame_hosted(third, far_target.frame()), ok);
	e.begin_frame();
	for (auto* renderer : { &a, &b, &c, &e }) {
		renderer->draw_image(image_a, { 0, 0 }, { 48, 64 });
		renderer->draw_image(image_b, { 0, 0 }, { 48, 64 });
		renderer->draw_image(image_c, { 0, 0 }, { 48, 64 });
		renderer->draw_image(image_e, { 0, 0 }, { 48, 64 });
	}
	first.get_input().add_text(L'a');
	FGUI_RESULT(end_frame_hosted(second), ok);
	e.end_frame();
	FGUI_RESULT(end_frame_hosted(third), ok);
	FGUI_RESULT(end_frame_hosted(first), ok);
	const auto check_half = [](c_dx11_host& owner, const s_host_target& target, const rgba& color) {
		pixels expected(96 * 64, background);
		for (int y = 0; y < 64; ++y)
			std::fill_n(expected.begin() + y * 96, 48, color);
		compare("contexts", owner.read(target), expected, 96, 64);
	};
	check_half(host, left, red);
	check_half(host, right, blue);
	check_half(other, far_target, blue);
	check_half(host, buffer, red);

	// two interfaces in one target, then one goes and the others stay
	host.clear(left, background);
	FGUI_RESULT(draw_frame(first, left, [](c_renderer& r) { r.draw_quad({ 0, 0 }, { 96, 64 }, { 1, 0, 0, 1 }); }), ok);
	FGUI_CHECK(second.get_input().state().text_input.empty() && first.get_input().get_frame() == 2);
	FGUI_RESULT(draw_frame(second, left, [](c_renderer& r) { r.draw_quad({ 0, 0 }, { 96, 64 }, { 0, 0, 1, 1 }); }), ok);
	check_color(host, left, blue, "order of contexts");
	FGUI_RESULT(begin_frame_hosted(second, right.frame()), ok);
	FGUI_RESULT(shutdown_hosted(first), ok);
	check_idle(first);
	fill(b, blue);
	FGUI_RESULT(end_frame_hosted(second), ok);
	check_color(host, right, blue, "remaining context");
	check_shared_scene(third, other, far_target);

	// a context may move to another thread
	host.clear(right, background);
	s_hosted_result begun, ended;
	std::thread([&] {
		begun = begin_frame_hosted(second, right.frame());
		fill(b, red);
		ended = end_frame_hosted(second);
	}).join();
	FGUI_CHECK(returns(begun, hosted_status::ok) && returns(ended, hosted_status::ok));
	check_color(host, right, red, "other thread");
	FGUI_RESULT(shutdown_hosted(second), ok);
	FGUI_RESULT(shutdown_hosted(third), ok);
	host.clear(buffer, background);
	e.begin_frame();
	e.draw_image(image_e, { 0, 0 }, { 48, 64 });
	e.end_frame();
	check_half(host, buffer, red);
	external.shutdown();
	host.finish();
	other.finish();
}

FGUI_HOSTED_TEST(hosted_standalone_dx11) {
	c_dx11_host host;
	const auto target = host.make_target(96, 64);
	FGUI_CHECK(initialize_unpaced_dx11(2));
	auto* const original = render.get();
	const std::unique_ptr<HWND__, decltype(&DestroyWindow)> hwnd(CreateWindowExW(WS_EX_NOACTIVATE, L"STATIC", nullptr, WS_POPUP, 0, 0, 80, 60,
		nullptr, nullptr, GetModuleHandleW(nullptr), nullptr), DestroyWindow);
	FGUI_CHECK(hwnd);
	c_context context, standalone, caller;
	auto& renderer = start(context, host);
	FGUI_CHECK(initialize_unpaced_dx11(standalone, 2) && initialize_dx11(caller, hwnd.get(), 2));
	FGUI_CHECK(render.get() == original && window && context.get_window() == nullptr);

	for (auto* busy : { &standalone, &caller }) {
		auto* const before = busy->get_renderer();
		FGUI_RESULT(initialize_hosted(*busy, host.config()), already_initialized);
		FGUI_RESULT(begin_frame_hosted(*busy, target.frame()), wrong_mode);
		FGUI_RESULT(end_frame_hosted(*busy), wrong_mode);
		FGUI_RESULT(report_idle(*busy), wrong_mode);
		FGUI_RESULT(shutdown_hosted(*busy), wrong_mode);
		FGUI_CHECK(busy->get_renderer() == before && busy->get_window());
	}

	const auto own = render->load_image(red_pixel, 1, 1);
	FGUI_CHECK(own && !renderer.is_valid(own));
	for (int i = 0; i < 3; ++i) {
		render->begin_frame();
		standalone.get_renderer()->begin_frame();
		check_shared_scene(context, host, target);
		render->draw_image(own, { 0, 0 }, { 20, 20 });
		render->end_frame();
		standalone.get_renderer()->end_frame();
		caller.get_renderer()->begin_frame();
		caller.get_renderer()->end_frame();
	}
	FGUI_CHECK(input.get_frame() == 3 && context.get_input().get_frame() == 3 && standalone.get_input().get_frame() == 3);
	standalone.shutdown();
	caller.shutdown();
	render.reset();
	window.reset();
	check_shared_scene(context, host, target);
	FGUI_RESULT(shutdown_hosted(context), ok);
	check_idle(context);
	host.finish();
}

// one device that has no deferred contexts to offer
FGUI_HOSTED_TEST(hosted_single_threaded_dx11) {
	c_dx11_host host(D3D_FEATURE_LEVEL_11_0, D3D_DRIVER_TYPE_WARP, D3D11_CREATE_DEVICE_SINGLETHREADED);
	const auto target = host.make_target(96, 64);
	c_context context;
	start(context, host);
	check_shared_scene(context, host, target);
	FGUI_RESULT(shutdown_hosted(context), ok);
	host.finish();
}

FGUI_HOSTED_TEST(hosted_scene_dx11) {
	c_dx11_host host;
	c_context context;
	start(context, host);
	for (int i = 0; i < 3; ++i)
		check_shared_scene(context, host, host.make_target(96, 64));
	FGUI_CHECK(context.get_renderer()->get_resource_stats().m_live_images == 0);
	FGUI_RESULT(shutdown_hosted(context), ok);
	host.finish();
}

FGUI_HOSTED_TEST(hosted_parity_dx11) {
	c_dx11_host host;
	host.make_swapchain(96, 64);
	const std::pair<UINT, UINT> sizes[] = { { 96, 64 }, { 1, 1 }, { 129, 129 }, { 33, 200 } };
	const float scales[] = { 1.f, 1.25f, 1.5f, 2.f };

	// external mode before the first hosted frame of this process. first keeps its glyphs and shapes have none, so a later
	// difference in either cannot come from the font
	c_context first;
	FGUI_CHECK(initialize_dx11(first, 2, host.swapchain()));
	const auto resize = [&](UINT width, UINT height) {
		release_swapchain_buffers(first);
		host.resize_swapchain(width, height, DXGI_FORMAT_UNKNOWN);
		FGUI_CHECK(recreate_swapchain_buffers(first));
	};
	std::vector<std::pair<pixels, pixels>> before;
	for (const auto& [width, height] : sizes) {
		resize(width, height);
		for (const float scale : scales) {
			before.emplace_back(draw_external(first, host, draw_everything, scale).m_pixels, draw_external(host, draw_shapes, scale).m_pixels);
			FGUI_CHECK(count_changed(before.back().first) > size_t(width) * height / 5);
		}
	}

	size_t next = 0;
	int restarts = 0;
	for (const auto& [width, height] : sizes) {
		resize(width, height);
		c_context context; // keeps its glyphs, so every scale is drawn close to its external picture
		start(context, host);
		int changes = 0;
		for (size_t i = 0; i < std::size(scales);) {
			const float scale = scales[i];
			std::printf("%ux%u at %.2f\n", width, height, scale);
			const auto expected = draw_external(host, draw_everything, scale);
			FGUI_CHECK(count_changed(expected.m_pixels) > size_t(width) * height / 5);
			const auto same = draw_hosted(context, host, host.back_buffer(), draw_everything, scale);
			const auto actual = draw_hosted(context, host, host.make_target(width, height), draw_everything, scale);

			// a hosted frame changes nothing that external mode draws afterwards, in an old context or in a new one
			const auto& [everything, shapes] = before[next];
			compare("external after hosted", draw_external(first, host, draw_everything, scale).m_pixels, everything, width, height);
			compare("new external after hosted", draw_external(host, draw_shapes, scale).m_pixels, shapes, width, height);

			// directwrite changes some coverage values while windows fills its font cache, after a restart for example. then
			// new glyphs of external mode do not even match each other, and both start again
			if (draw_external(host, draw_everything, scale).m_pixels != expected.m_pixels) {
				std::printf("restart %d: new external glyphs changed\n", ++restarts);
				FGUI_CHECK(++changes < 5);
				FGUI_RESULT(shutdown_hosted(context), ok);
				start(context, host);
				continue;
			}
			compare("same target", same.m_pixels, expected.m_pixels, width, height);
			compare("offscreen", actual.m_pixels, expected.m_pixels, width, height);

			// the same commands, not just the same picture
			const auto& a = actual.m_stats;
			const auto& e = expected.m_stats;
			FGUI_CHECK(a.m_instances == e.m_instances && a.m_commands == e.m_commands && a.m_draw_calls == e.m_draw_calls);
			FGUI_CHECK(a.m_drawn_instances == e.m_drawn_instances && a.m_texture_binds == e.m_texture_binds && a.m_scissor_sets == e.m_scissor_sets);
			FGUI_CHECK(a.m_pipeline_binds == e.m_pipeline_binds && a.m_upload_bytes == e.m_upload_bytes && !a.m_dropped_instances);
			++i;
			++next;
		}
		FGUI_RESULT(shutdown_hosted(context), ok);
	}
	std::printf("parity: %zu pictures, %d restarts\n", next, restarts);
	first.shutdown();
	host.finish();
}

FGUI_HOSTED_TEST(hosted_stats_dx11) {
	c_dx11_host host;
	const auto target = host.make_target(96, 64);
	c_context context;
	auto& renderer = start(context, host);
	s_frame_stats stats{};
	FGUI_CHECK(!renderer.get_frame_stats(stats));
	renderer.set_frame_stats(true);
	for (uint64_t i = 1; i <= 3; ++i) {
		FGUI_RESULT(draw_frame(context, target, shared_scene), ok);
		FGUI_CHECK(renderer.get_frame_stats(stats) && stats.m_frame_id == i && stats.m_submitted && !stats.m_presented && !stats.m_skipped);
		FGUI_CHECK(!stats.m_gpu_valid && stats.m_gpu_missing == i && !stats.m_gpu_wait_ns && !stats.m_present_ns && !stats.m_dropped_instances);
	}
	FGUI_RESULT(begin_frame_hosted(context, target.frame()), ok);
	fill(renderer, red);
	renderer.abandon_frame();
	FGUI_CHECK(renderer.get_frame_stats(stats) && stats.m_frame_id == 4 && stats.m_abandoned && !stats.m_submitted && !stats.m_draw_calls);
	FGUI_RESULT(draw_frame(context, target, [](c_renderer&) {}), ok);
	FGUI_CHECK(renderer.get_frame_stats(stats) && stats.m_frame_id == 5 && stats.m_submitted && !stats.m_skipped && !stats.m_draw_calls); // empty
	FGUI_RESULT(shutdown_hosted(context), ok);
	host.finish();
}

// more than one megabyte of instances, twice, then a small frame again
FGUI_HOSTED_TEST(hosted_growth_dx11) {
	c_dx11_host host;
	const auto target = host.make_target(129, 129);
	c_context context;
	start(context, host);
	pixels expected(129 * 129, background);
	for (int i = 0; i < 128 * 128; ++i)
		expected[size_t(i) / 128 * 129 + i % 128] = (i / 128 + i) % 2 ? white : red;
	expected.back() = blue;
	for (int round = 0; round < 2; ++round) {
		host.clear(target, background);
		FGUI_RESULT(draw_frame(context, target, [](c_renderer& r) {
			for (int i = 0; i < 128 * 128; ++i)
				r.draw_quad({ i % 128, i / 128 }, { 1, 1 }, (i / 128 + i) % 2 ? opaque : DirectX::XMFLOAT4{ 1, 0, 0, 1 });
			r.draw_quad({ 128, 128 }, { 1, 1 }, { 0, 0, 1, 1 });
		}), ok);
		compare("growth", host.read(target), expected, 129, 129);
	}
	check_shared_scene(context, host, host.make_target(96, 64));

	// a warmed frame creates nothing on the host's device
	const auto small_target = host.make_target(96, 64);
	const auto warmed = [](c_renderer& r) {
		r.draw_quad({ 0, 0 }, { 40, 40 }, opaque);
		r.draw_text("warm", { 4, 4 }, L"Verdana", 14, { 1, 0, 0, 1 });
	};
	FGUI_RESULT(draw_frame(context, small_target, warmed), ok);
	UINT created = 0;
	{
		c_dx11_hook hook(host.device(), creation_slots(), c_dx11_hook::refuse(0, S_OK, created));
		for (int i = 0; i < 5; ++i)
			FGUI_RESULT(draw_frame(context, small_target, warmed), ok);
	}
	FGUI_CHECK(!created);
	FGUI_RESULT(shutdown_hosted(context), ok);
	host.finish();
}

// the host draws, the ui draws, and the host goes on without binding anything again
FGUI_HOSTED_TEST(hosted_host_draws_dx11) {
	c_dx11_host host;
	const auto target = host.make_target(96, 64);
	const auto draw_ui = [](c_renderer& r) {
		r.draw_quad({ 16, 16 }, { 32, 24 }, opaque);
		r.draw_quad({ 0, 0 }, { 4, 4 }, { 1, 0, 0, 1 }); // outside of the host's viewport and scissor
		r.draw_quad({ 88, 60 }, { 8, 4 }, { 1, 0, 0, 1 });
	};
	const auto under_foreground = [](pixels& image) {
		const auto set = [&](int left, int top, int right, int bottom, const rgba& color) {
			for (int y = top; y < bottom; ++y)
				std::fill(image.begin() + y * 96 + left, image.begin() + y * 96 + right, color);
		};
		set(16, 16, 48, 40, white);
		set(0, 0, 4, 4, red);
		set(88, 60, 96, 64, red);
	};

	c_context context;
	for (int i = 0; i < 2; ++i) {
		start(context, host);
		host.draw_background(target);
		compare("background", host.read(target), c_dx11_host::scene(false), 96, 64);
		FGUI_RESULT(draw_frame(context, target, draw_ui), ok);
		compare("ui over background", host.read(target), c_dx11_host::scene(false, under_foreground), 96, 64);
		host.draw_foreground();
		compare("foreground over ui", host.read(target), c_dx11_host::scene(true, under_foreground), 96, 64);

		// also around an empty ui, and with none left
		host.draw_background(target);
		FGUI_RESULT(draw_frame(context, target, [](c_renderer&) {}), ok);
		host.draw_foreground();
		compare("empty ui", host.read(target), c_dx11_host::scene(true), 96, 64);
		host.draw_background(target);
		FGUI_RESULT(shutdown_hosted(context), ok);
		host.draw_foreground();
		compare("after shutdown", host.read(target), c_dx11_host::scene(true), 96, 64);
		host.draw_background(target);
		host.draw_foreground();
		compare("host alone", host.read(target), c_dx11_host::scene(true), 96, 64);
	}
	host.finish();
}

FGUI_HOSTED_TEST(hosted_empty_dx11) {
	c_dx11_host host;
	const auto target = host.make_target(96, 64);
	host.clear(target, background);
	host.bind_everything(target, target_use::output);
	host.release_predicate(); // it would hide a wrong draw
	const c_dx11_state expected(host.context());
	const auto counts = host.references();
	c_context context;
	start(context, host);
	for (int i = 0; i < 3; ++i) {
		FGUI_RESULT(draw_frame(context, target, [i](c_renderer& r) {
			if (i != 1)
				return;
			// recorded, but nothing of it can be visible
			r.push_clip_rect({ 10, 10 }, { 0, 0 });
			r.draw_quad({ 0, 0 }, { 96, 64 }, opaque);
			r.pop_clip_rect();
			r.draw_line({ 0, 0 }, { 9, 9 }, opaque, 0.f);
		}), ok);
		FGUI_CHECK(c_dx11_state(host.context()).matches(expected, "empty frame") && host.references() == counts);
	}
	check_color(host, target, background, "empty frame");
	FGUI_RESULT(shutdown_hosted(context), ok);
	host.finish();
}

// 8.2 with the target already bound for output, where nothing has to be scanned
FGUI_HOSTED_TEST(hosted_state_dx11) {
	keep_state(target_use::output);
}

// 8.3, binding the target removes these bindings
FGUI_HOSTED_TEST(hosted_state_input_dx11) {
	keep_state(target_use::input);
}

FGUI_HOSTED_TEST(hosted_state_written_dx11) {
	keep_state(target_use::written);
}

// eight unordered access view slots instead of 64
FGUI_HOSTED_TEST(hosted_state_level_11_0_dx11) {
	for (const auto use : { target_use::output, target_use::input, target_use::written })
		keep_state(use, D3D_FEATURE_LEVEL_11_0);
}

// a driver without constant buffer ranges, for which the runtime drops ranged calls
FGUI_HOSTED_TEST(hosted_state_no_ranges_dx11) {
	c_dx11_host host;
	const auto target = host.make_target(96, 64);
	UINT asked = 0, dropped = 0;
	c_dx11_hook support(host.device(), { check_feature_support }, [&](const std::function<HRESULT()>& native, void* const* arguments) {
		const auto hr = native();
		if (static_cast<UINT>(reinterpret_cast<uintptr_t>(arguments[1])) == D3D11_FEATURE_D3D11_OPTIONS && SUCCEEDED(hr)) {
			static_cast<D3D11_FEATURE_DATA_D3D11_OPTIONS*>(arguments[2])->ConstantBufferOffsetting = FALSE;
			++asked;
		}
		return hr;
	});
	host.clear(target, background);
	host.bind_everything(target, target_use::output, false);
	const c_dx11_state expected(host.context());
	c_context context;
	start(context, host);
	FGUI_CHECK(asked);
	{
		c_dx11_hook drop(host.context(), { vs_set_constant_buffers1 }, [&](const std::function<HRESULT()>&, void* const*) {
			++dropped;
			return S_OK;
		});
		FGUI_RESULT(draw_frame(context, target, shared_scene), ok);
	}
	if (dropped)
		std::printf("%u ranged calls although the driver has no ranges\n", dropped);
	FGUI_CHECK(c_dx11_state(host.context()).matches(expected, "end without ranges"));
	host.release_predicate();
	check_scene(host.read(target), background);
	FGUI_RESULT(shutdown_hosted(context), ok);
	host.finish();
}

// the number of unordered access view slots changes with the context state, long after initialization
FGUI_HOSTED_TEST(hosted_state_swapped_dx11) {
	for (const bool lower_first : { true, false }) {
		for (const auto use : { target_use::output, target_use::input }) {
			c_dx11_host host;
			const auto target = host.make_target(96, 64);
			host.clear(target, background);
			auto other = make_context_state(host, D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D11Device1));
			if (lower_first)
				other = swap_context_state(host, other);
			c_context context;
			start(context, host);
			other = swap_context_state(host, other);
			FGUI_CHECK(host.device()->GetFeatureLevel() == (lower_first ? D3D_FEATURE_LEVEL_11_1 : D3D_FEATURE_LEVEL_11_0));
			host.bind_everything(target, use);
			const c_dx11_state expected(host.context());
			const auto counts = host.references();
			FGUI_RESULT(draw_frame(context, target, shared_scene), ok);
			FGUI_CHECK(c_dx11_state(host.context()).matches(expected, "end in another context state") && host.references() == counts);
			FGUI_RESULT(shutdown_hosted(context), ok);
			host.release_predicate();
			host.check_counters();
			check_scene(host.read(target), background);
			other.Reset();
			host.finish();
		}
	}
}

// in a context state for d3d10 some getters write nothing, so what an earlier frame has read must not pass for an answer
FGUI_HOSTED_TEST(hosted_state_emulated_dx11) {
	c_dx11_host host;
	host.allow_locked_out();
	const auto target = host.make_target(96, 64);
	host.bind_everything(target, target_use::output);
	c_context context;
	start(context, host);
	FGUI_RESULT(draw_frame(context, target, shared_scene), ok);
	std::array<ComPtr<ID3D11SamplerState>, D3D11_COMMONSHADER_SAMPLER_SLOT_COUNT> held; // so that one release too many is no crash yet
	host.context()->PSGetSamplers(0, UINT(held.size()), held.front().GetAddressOf());
	const c_dx11_state expected(host.context());
	const auto counts = host.references();
	auto other = swap_context_state(host, make_context_state(host, D3D_FEATURE_LEVEL_10_1, __uuidof(ID3D10Device)));
	for (int i = 0; i < 3; ++i)
		(void)draw_frame(context, target, shared_scene);
	other = swap_context_state(host, other);
	other.Reset();
	const bool balanced = host.references() == counts;
	if (!balanced) {
		for (auto& sampler : held)
			(void)sampler.Detach();
	}
	FGUI_CHECK(balanced);
	FGUI_CHECK(c_dx11_state(host.context()).matches(expected, "after a d3d10 context state"));
	FGUI_RESULT(shutdown_hosted(context), ok);
	host.finish();
}

// the append position of a stream cannot be read back, only continued
FGUI_HOSTED_TEST(hosted_stream_output_dx11) {
	c_dx11_host host;
	const auto target = host.make_target(96, 64);
	c_context context;
	start(context, host);
	host.clear(target, background);
	host.stream_vertex();
	FGUI_RESULT(draw_frame(context, target, shared_scene), ok);
	host.stream_vertex();
	FGUI_RESULT(draw_frame(context, target, [](c_renderer&) {}), ok);
	host.stream_vertex();
	host.check_stream();
	check_scene(host.read(target), background);
	FGUI_RESULT(shutdown_hosted(context), ok);
	host.finish();
}

FGUI_HOSTED_TEST(hosted_indexed_dx11) {
	c_dx11_host host;
	const auto target = host.make_target(96, 64);
	const auto band = [](float top, float bottom) {
		return s_path_mesh{ { { 0, top }, { 96, top }, { 96, bottom }, { 0, bottom } }, { 0, 1, 2, 0, 2, 3 }, s_rectf::from_edges(0, top, 96, bottom) };
	};
	const auto first = band(16, 52), last = band(32, 44);
	const auto draw = [&](c_renderer& r) {
		FGUI_CHECK(r.draw_path(first, s_color::from_rgba8(255, 3, 3)));
		r.draw_quad({ 0, 24 }, { 96, 24 }, { 1, 1, 1, 1.f / 3 });
		FGUI_CHECK(r.draw_path(last, s_color::from_rgba8(3, 3, 255, 85)));
	};
	// exact thirds, then odd channels so the host's half blend is exact too
	const auto painted = [](pixels& image) {
		std::fill(image.begin() + 16 * 96, image.begin() + 52 * 96, rgba{ 255, 3, 3, 255 });
		std::fill(image.begin() + 24 * 96, image.begin() + 48 * 96, rgba{ 255, 87, 87, 255 });
		std::fill(image.begin() + 32 * 96, image.begin() + 44 * 96, rgba{ 171, 59, 143, 255 });
	};

	c_context context;
	auto& renderer = start(context, host);
	renderer.set_frame_stats(true);
	const auto check_drawn = [&](uint64_t frame) {
		s_frame_stats stats{};
		FGUI_CHECK(renderer.get_frame_stats(stats) && stats.m_frame_id == frame && stats.m_instances == 3 && stats.m_commands == 3);
		FGUI_CHECK(stats.m_submitted && !stats.m_skipped && !stats.m_abandoned && !stats.m_presented);
		FGUI_CHECK(stats.m_draw_calls == 3 && stats.m_drawn_instances == 3 && !stats.m_dropped_instances);
		FGUI_CHECK(stats.m_upload_bytes == 3 * sizeof(s_shape_instance) + 8 * sizeof(s_pointf) + 12 * sizeof(uint32_t));
	};

	host.clear(target, background);
	host.bind_everything(target, target_use::input);
	const c_dx11_state aliased(host.context());
	const auto counts = host.references();
	FGUI_RESULT(draw_frame(context, target, draw), ok);
	FGUI_CHECK(c_dx11_state(host.context()).matches(aliased, "indexed input") && host.references() == counts);
	check_drawn(1);
	host.check_messages();
	host.release_predicate();
	host.check_counters();
	pixels expected(96 * 64, background);
	painted(expected);
	compare("indexed input", host.read(target), expected, 96, 64);

	host.context()->ClearState();
	host.draw_background(target);
	const c_dx11_state visible(host.context());
	const auto visible_counts = host.references();
	compare("host background", host.read(target), c_dx11_host::scene(false), 96, 64);
	FGUI_RESULT(begin_frame_hosted(context, target.frame()), ok);
	draw(renderer);
	UINT calls = 0;
	s_hosted_result result;
	{
		// projection first, then the packed instances, vertices and indices
		const c_refusal_log log;
		c_dx11_hook hook(host.context(), { map }, c_dx11_hook::refuse(2, E_OUTOFMEMORY, calls));
		result = end_frame_hosted(context);
	}
	FGUI_CHECK(calls == 2 && returns(result, hosted_status::failed) && result.m_error == E_OUTOFMEMORY && !is_device_lost(context));
	FGUI_CHECK(c_dx11_state(host.context()).matches(visible, "indexed upload failure") && host.references() == visible_counts);
	s_frame_stats stats{};
	FGUI_CHECK(renderer.get_frame_stats(stats) && stats.m_frame_id == 2 && stats.m_instances == 3 && stats.m_commands == 3);
	FGUI_CHECK(stats.m_skipped && !stats.m_submitted && !stats.m_abandoned && !stats.m_presented);
	FGUI_CHECK(stats.m_dropped_instances == 3 && !stats.m_draw_calls && !stats.m_drawn_instances && !stats.m_upload_bytes);
	FGUI_CHECK(!stats.m_pipeline_binds && !stats.m_scissor_sets && !stats.m_texture_binds);
	FGUI_RESULT(end_frame_hosted(context), no_frame);
	compare("failed indexed upload", host.read(target), c_dx11_host::scene(false), 96, 64);

	FGUI_RESULT(draw_frame(context, target, draw), ok);
	FGUI_CHECK(c_dx11_state(host.context()).matches(visible, "indexed retry") && host.references() == visible_counts);
	check_drawn(3);
	compare("indexed retry", host.read(target), c_dx11_host::scene(false, painted), 96, 64);
	host.draw_foreground();
	compare("foreground over indexed", host.read(target), c_dx11_host::scene(true, painted), 96, 64);

	host.draw_background(target);
	const c_dx11_state before_shutdown(host.context());
	const auto final_counts = host.references();
	FGUI_RESULT(shutdown_hosted(context), ok);
	FGUI_CHECK(c_dx11_state(host.context()).matches(before_shutdown, "indexed shutdown") && host.references() == final_counts);
	host.draw_foreground();
	compare("indexed shutdown", host.read(target), c_dx11_host::scene(true), 96, 64);
	host.finish();
	std::puts("indexed dx11 restore retry ok");
}

FGUI_HOSTED_TEST(hosted_target_dx11) {
	c_dx11_host host;
	const auto root = host.make_target(96, 64);
	c_context context;
	auto& r = start(context, host);
	r.set_frame_stats(true);
	{
		// refuse the shader view after creating both the texture and the render view
		const auto live = host.live_objects();
		UINT creations = 0;
		{
			const c_refusal_log log;
			c_dx11_hook hook(host.device(), creation_slots(), c_dx11_hook::refuse(3, E_OUTOFMEMORY, creations));
			FGUI_CHECK(!r.create_target({ 32, 16 }));
		}
		FGUI_CHECK(creations == 3 && !r.get_resource_stats().m_live_targets && host.live_objects() == live);
	}
	const auto target = r.create_target({ 32, 16 });
	FGUI_CHECK(target && r.is_valid(target));
	const auto strip = [](float left, float right) {
		return s_path_mesh{ { { left, 0 }, { right, 0 }, { right, 16 }, { left, 16 } }, { 0, 1, 2, 0, 2, 3 }, s_rectf::from_edges(left, 0, right, 16) };
	};
	const auto sample = s_rectf::from_edges(8, 8, 40, 24);
	const auto draw = [&] {
		FGUI_RESULT(begin_frame_hosted(context, root.frame()), ok);
		FGUI_CHECK(!r.draw_target(target, sample) && r.begin_target(target) && !r.draw_target(target, sample));
		FGUI_CHECK(r.draw_path(strip(0, 12), s_color::from_rgba8(255, 0, 0, 85)));
		r.draw_quad({ 12, 0 }, { 12, 16 }, opaque);
		FGUI_CHECK(r.end_target() && r.draw_target(target, sample));
		r.push_clip_rect({ 68, 24 }, { 20, 16 });
		FGUI_CHECK(r.draw_target(target, s_rectf::from_edges(56, 24, 88, 40), s_color::from_rgba8(0, 216, 0, 85)));
		r.pop_clip_rect();
		FGUI_CHECK(r.draw_path(strip(88, 96), { 0, 0, 1 }));
	};
	// a third of red over the host. premultiplying the sampled target again would turn 85 into 28
	pixels expected(96 * 64, background);
	for (int y = 0; y < 16; ++y) {
		const auto row = expected.begin() + y * 96;
		std::fill(row + 8 * 96 + 8, row + 8 * 96 + 20, rgba{ 85, 54, 0, 189 });
		std::fill(row + 8 * 96 + 20, row + 8 * 96 + 32, white);
		std::fill(row + 24 * 96 + 68, row + 24 * 96 + 80, rgba{ 0, 126, 0, 189 });
		std::fill(row + 88, row + 96, blue);
	}
	s_frame_stats stats{};
	const auto drawn = [&](uint64_t frame) {
		FGUI_CHECK(r.get_frame_stats(stats) && stats.m_frame_id == frame && stats.m_instances == 5 && stats.m_commands == 5);
		FGUI_CHECK(stats.m_submitted && !stats.m_skipped && !stats.m_abandoned && !stats.m_presented);
		FGUI_CHECK(stats.m_drawn_instances == 5 && stats.m_draw_calls == 5 && !stats.m_dropped_instances);
		FGUI_CHECK(stats.m_upload_bytes == 5 * sizeof(s_shape_instance) + 8 * sizeof(s_pointf) + 12 * sizeof(uint32_t));
		compare("target alpha", host.read(root), expected, 96, 64);
	};

	host.clear(root, background);
	host.bind_everything(root, target_use::input);
	const c_dx11_state aliased(host.context());
	const auto before = host.references();
	draw();
	FGUI_CHECK(c_dx11_state(host.context()).matches(aliased, "target recording"));
	FGUI_RESULT(end_frame_hosted(context), ok);
	FGUI_CHECK(c_dx11_state(host.context()).matches(aliased, "target replay") && host.references() == before);
	host.check_messages();
	host.release_predicate();
	host.check_counters();
	drawn(1);

	host.clear(root, background);
	const c_dx11_state state(host.context());
	const auto counts = host.references();
	const auto restored = [&](const char* label) {
		FGUI_CHECK(c_dx11_state(host.context()).matches(state, label) && host.references() == counts);
		host.check_messages();
	};
	// the previous producer had opaque white in the middle
	FGUI_RESULT(begin_frame_hosted(context, root.frame()), ok);
	FGUI_CHECK(r.begin_target(target) && r.end_target() && r.draw_target(target, sample));
	FGUI_RESULT(end_frame_hosted(context), ok);
	FGUI_CHECK(r.get_frame_stats(stats) && stats.m_frame_id == 2 && stats.m_instances == 1 && stats.m_drawn_instances == 1);
	restored("empty producer");
	check_color(host, root, background, "empty producer");

	FGUI_RESULT(begin_frame_hosted(context, root.frame()), ok);
	FGUI_CHECK(r.begin_target(target));
	fill(r, red);
	{
		const c_refusal_log log;
		FGUI_RESULT(end_frame_hosted(context), failed);
	}
	FGUI_RESULT(end_frame_hosted(context), no_frame);
	FGUI_CHECK(r.get_frame_stats(stats) && stats.m_frame_id == 3 && stats.m_abandoned && !stats.m_submitted);
	restored("unclosed target");
	check_color(host, root, background, "unclosed target");

	draw();
	UINT calls = 0;
	s_hosted_result result;
	{
		// projection and stream per pass. refuse the last upload before either pass can draw
		const c_refusal_log log;
		c_dx11_hook hook(host.context(), { map }, c_dx11_hook::refuse(4, E_OUTOFMEMORY, calls));
		result = end_frame_hosted(context);
	}
	FGUI_CHECK(calls == 4 && returns(result, hosted_status::failed) && result.m_error == E_OUTOFMEMORY && !is_device_lost(context));
	FGUI_RESULT(end_frame_hosted(context), no_frame);
	FGUI_CHECK(r.get_frame_stats(stats) && stats.m_frame_id == 4 && stats.m_instances == 5 && stats.m_dropped_instances == 5);
	FGUI_CHECK(stats.m_skipped && !stats.m_submitted && !stats.m_draw_calls && !stats.m_drawn_instances);
	FGUI_CHECK(!stats.m_pipeline_binds && !stats.m_scissor_sets && !stats.m_texture_binds);
	restored("target root upload failure");
	check_color(host, root, background, "target root upload failure");

	draw();
	FGUI_CHECK(r.destroy_target(target) && !r.is_valid(target) && !r.draw_target(target, sample));
	FGUI_CHECK(r.get_resource_stats().m_pending_releases == 1);
	FGUI_RESULT(end_frame_hosted(context), ok);
	FGUI_CHECK(!r.get_resource_stats().m_pending_releases && !r.destroy_target(target));
	restored("retired target");
	drawn(5);
	FGUI_RESULT(shutdown_hosted(context), ok);
	restored("target shutdown");
	host.finish();
}

// 8.1: the calls that can fail come before the first change
FGUI_HOSTED_TEST(hosted_state_faults_dx11) {
	const auto draw_many = [](c_renderer& r) {
		for (int i = 0; i < 20000; ++i)
			r.draw_quad({ i % 96, i / 96 % 64 }, { 4, 4 }, opaque);
	};
	for (const auto use : { target_use::output, target_use::input }) {
		for (const bool creation : { true, false }) {
			c_dx11_host host;
			const auto target = host.make_target(96, 64), scene = host.make_target(96, 64);
			host.clear(target, background);
			host.bind_everything(target, use);
			const c_dx11_state expected(host.context());
			const auto counts = host.references();
			c_context context;
			auto& renderer = start(context, host);
			renderer.set_frame_stats(true);
			UINT refused = 0;
			for (UINT nth = 1;; ++nth) {
				FGUI_CHECK(nth < 20);
				UINT calls = 0;
				FGUI_RESULT(begin_frame_hosted(context, target.frame()), ok);
				draw_many(renderer);
				s_hosted_result result;
				{
					const c_refusal_log log;
					c_dx11_hook hook(creation ? static_cast<IUnknown*>(host.device()) : host.context(), { creation ? UINT(create_buffer) : UINT(map) },
						c_dx11_hook::refuse(nth, E_OUTOFMEMORY, calls));
					result = end_frame_hosted(context);
				}
				FGUI_CHECK(c_dx11_state(host.context()).matches(expected, "end") && host.references() == counts);
				FGUI_RESULT(end_frame_hosted(context), no_frame);
				s_frame_stats stats{};
				FGUI_CHECK(renderer.get_frame_stats(stats) && stats.m_instances == 20000);
				if (calls < nth) {
					FGUI_CHECK(returns(result, hosted_status::ok));
					FGUI_CHECK(stats.m_submitted && stats.m_drawn_instances == 20000 && stats.m_dropped_instances == 0);
					break;
				}
				++refused;
				// the instance buffer is the only one that a frame can create
				FGUI_CHECK(returns(result, hosted_status::failed, creation ? 20000 : 0));
				FGUI_CHECK(result.m_error == E_OUTOFMEMORY && !is_device_lost(context));
				// 4.4: unlike the result, these count all that was not drawn, whatever the reason
				FGUI_CHECK(stats.m_dropped_instances == 20000);
				FGUI_CHECK(!stats.m_submitted && !stats.m_draw_calls && !stats.m_drawn_instances && !stats.m_upload_bytes);
				FGUI_CHECK(stats.m_skipped && !stats.m_abandoned);
				ComPtr<ID3D11Predicate> predicate;
				BOOL value = FALSE;
				host.context()->GetPredication(&predicate, &value);
				host.context()->SetPredication(nullptr, FALSE);
				check_color(host, target, background, "failed end");
				host.context()->SetPredication(predicate.Get(), value);
			}
			std::printf("refused %u %s\n", refused, creation ? "buffer creations" : "uploads");
			FGUI_CHECK(refused);

			// 11: an exception ends the frame. 8.1: no exit skips the restore, also not one between two draws
			FGUI_RESULT(begin_frame_hosted(context, target.frame()), ok);
			fill(renderer, red);
			s_hosted_result thrown;
			{
				const c_refusal_log log;
				c_dx11_hook hook(host.context(), { draw_indexed_instanced }, [](const std::function<HRESULT()>&, void* const*) -> HRESULT { throw std::bad_alloc(); });
				thrown = end_frame_hosted(context);
			}
			FGUI_CHECK(returns(thrown, hosted_status::failed));
			FGUI_CHECK(c_dx11_state(host.context()).matches(expected, "thrown end") && host.references() == counts);
			FGUI_RESULT(end_frame_hosted(context), no_frame);
			host.release_predicate();
			check_color(host, target, white, "after failures");
			check_shared_scene(context, host, scene);
			FGUI_RESULT(shutdown_hosted(context), ok);
			host.finish();
		}
	}
}

FGUI_HOSTED_TEST(hosted_lifecycle_dx11) {
	c_dx11_host host;
	host.make_swapchain(96, 64);
	const auto target = host.make_target(96, 64);
	const auto ticket = foreign_ticket();
	c_context context;
	const s_hosted_dx11_frame nothing{};

	const auto check_uninitialized = [&] {
		FGUI_RESULT(begin_frame_hosted(context, target.frame()), not_initialized);
		FGUI_RESULT(begin_frame_hosted(context, nothing), not_initialized);
		FGUI_RESULT(end_frame_hosted(context), not_initialized);
		FGUI_RESULT(report_idle(context), not_initialized);
		FGUI_RESULT(report_completed(context, ticket), not_initialized);
		FGUI_RESULT(report_discarded(context, ticket), not_initialized);
		FGUI_RESULT(report_completed(context, {}), ok);
		FGUI_RESULT(report_discarded(context, {}), ok);
		FGUI_RESULT(shutdown_hosted(context), ok);
		FGUI_RESULT(shutdown_hosted(context), ok);
		check_idle(context);
	};
	// neither of these changes anything, whether a frame is open or not
	const auto check_ignored = [&] {
		auto* const renderer = context.get_renderer();
		FGUI_RESULT(initialize_hosted(context, host.config()), already_initialized);
		FGUI_RESULT(initialize_hosted(context, s_hosted_dx11_config{}), already_initialized); // before its arguments
		FGUI_CHECK(!initialize(context, 2) && !initialize_dx11(context, 2) && !initialize_dx11(context, 2, host.swapchain()));
		DXGI_SWAP_CHAIN_DESC1 desc{};
		HWND hwnd = nullptr;
		FGUI_CHECK(host.swapchain()->GetDesc1(&desc) == S_OK && host.swapchain()->GetHwnd(&hwnd) == S_OK);
		FGUI_CHECK(!initialize(context, hwnd, 2) && !initialize_dx11(context, hwnd, 2) && !initialize(context, 2, host.swapchain(), nullptr));
		FGUI_RESULT(report_completed(context, ticket), invalid_ticket);
		FGUI_RESULT(report_discarded(context, ticket), invalid_ticket);
		FGUI_RESULT(report_completed(context, {}), ok);
		FGUI_RESULT(report_discarded(context, {}), ok);
		release_swapchain_buffers(context);
		FGUI_CHECK(!recreate_swapchain_buffers(context));
		set_vsync(context, false);
		renderer->post_present();
		renderer->wait_for_gpu();
		check_no_info(context);
		FGUI_CHECK(context.get_renderer() == renderer && !context.get_window() && !is_window_alive(context) && !is_device_lost(context));
	};
	const auto draw_corner = [](c_renderer& r) { r.draw_quad({ 0, 0 }, { 1, 1 }, { 1, 0, 0, 1 }); };

	check_uninitialized();
	auto& renderer = start(context, host);
	check_ignored();
	FGUI_RESULT(report_idle(context), ok);
	FGUI_RESULT(end_frame_hosted(context), no_frame);

	// draws outside a frame, and after a begin that failed
	host.clear(target, background);
	fill(renderer, red);
	FGUI_RESULT(begin_frame_hosted(context, nothing), skipped);
	fill(renderer, red);
	FGUI_RESULT(end_frame_hosted(context), no_frame);
	auto wrong = target.frame();
	wrong.m_target = nullptr;
	FGUI_RESULT(begin_frame_hosted(context, wrong), invalid_argument);
	fill(renderer, red);
	FGUI_RESULT(end_frame_hosted(context), no_frame);
	FGUI_RESULT(draw_frame(context, target, [](c_renderer&) {}), ok);
	check_color(host, target, background, "draws without a frame");

	// everything that must not disturb an open frame
	const auto frames = context.get_input().get_frame();
	FGUI_RESULT(begin_frame_hosted(context, target.frame()), ok);
	draw_corner(renderer);
	for (const auto& nested : { target.frame(), nothing, wrong })
		FGUI_RESULT(begin_frame_hosted(context, nested), frame_open);
	FGUI_RESULT(shutdown_hosted(context), frame_open);
	FGUI_RESULT(report_idle(context), frame_open);
	check_ignored();
	FGUI_CHECK(context.get_input().get_frame() == frames);
	renderer.draw_quad({ 95, 63 }, { 1, 1 }, { 0, 0, 1, 1 });
	FGUI_RESULT(end_frame_hosted(context), ok);
	FGUI_RESULT(end_frame_hosted(context), no_frame);
	FGUI_CHECK(context.get_input().get_frame() == frames + 1);
	pixels expected(96 * 64, background);
	expected.front() = red;
	expected.back() = blue;
	compare("undisturbed frame", host.read(target), expected, 96, 64);

	// the renderer's own begin has no target
	host.clear(target, background);
	context.get_input().set_key('K', true);
	renderer.begin_frame();
	FGUI_CHECK(context.get_input().state().key_pressed['K']);
	fill(renderer, red);
	renderer.end_frame();
	FGUI_CHECK(context.get_input().get_frame() == frames + 2);
	FGUI_RESULT(end_frame_hosted(context), no_frame);
	renderer.begin_frame();
	fill(renderer, red);
	FGUI_RESULT(end_frame_hosted(context), no_frame); // not the result of the last hosted one. closed all the same
	FGUI_RESULT(begin_frame_hosted(context, target.frame()), ok);
	fill(renderer, red);
	renderer.begin_frame(); // abandons the hosted one
	fill(renderer, red);
	renderer.end_frame();
	FGUI_RESULT(end_frame_hosted(context), no_frame);
	check_color(host, target, background, "renderer begin");

	// its own end is as good as end_frame_hosted
	FGUI_RESULT(begin_frame_hosted(context, target.frame()), ok);
	fill(renderer, blue);
	renderer.end_frame();
	FGUI_RESULT(end_frame_hosted(context), no_frame);
	check_color(host, target, blue, "renderer end");

	FGUI_RESULT(shutdown_hosted(context), ok);
	check_uninitialized();
	start(context, host);
	context.shutdown();
	check_uninitialized();
	start(context, host);
	check_shared_scene(context, host, target);
	FGUI_RESULT(shutdown_hosted(context), ok);
	host.finish();
}

FGUI_HOSTED_TEST(hosted_wrong_mode_dx11) {
	c_dx11_host host;
	host.make_swapchain(96, 64);
	const auto target = host.make_target(96, 64);
	const auto ticket = foreign_ticket();
	c_context context;
	FGUI_CHECK(initialize_dx11(context, 2, host.swapchain()));
	auto* const renderer = context.get_renderer();
	auto* const bound = context.get_window();
	host.clear(target, background);
	const auto buffer = host.back_buffer();
	host.clear(buffer, background);
	const auto check_refused = [&] {
		FGUI_RESULT(initialize_hosted(context, host.config()), already_initialized);
		FGUI_RESULT(begin_frame_hosted(context, target.frame()), wrong_mode);
		FGUI_RESULT(begin_frame_hosted(context, s_hosted_dx11_frame{}), wrong_mode);
		FGUI_RESULT(end_frame_hosted(context), wrong_mode);
		FGUI_RESULT(report_idle(context), wrong_mode);
		FGUI_RESULT(report_completed(context, ticket), wrong_mode);
		FGUI_RESULT(report_discarded(context, ticket), wrong_mode);
		FGUI_RESULT(report_completed(context, {}), ok);
		FGUI_RESULT(report_discarded(context, {}), ok);
		FGUI_RESULT(shutdown_hosted(context), wrong_mode);
		check_no_info(context);
		FGUI_CHECK(context.get_renderer() == renderer && context.get_window() == bound && is_window_alive(context));
	};
	check_refused();
	renderer->begin_frame();
	renderer->draw_quad({ 0, 0 }, { 40, 40 }, opaque);
	check_refused();
	renderer->draw_quad({ 40, 40 }, { 56, 24 }, opaque);
	renderer->end_frame();
	pixels expected(96 * 64, background);
	for (int y = 0; y < 64; ++y)
		std::fill_n(expected.begin() + y * 96 + (y < 40 ? 0 : 40), y < 40 ? 40 : 56, white);
	compare("external frame", host.read(buffer), expected, 96, 64);
	check_color(host, target, background, "refused target");
	context.shutdown();
	check_idle(context);
	start(context, host);
	check_shared_scene(context, host, target);
	FGUI_RESULT(shutdown_hosted(context), ok);
	host.finish();
}

FGUI_HOSTED_TEST(hosted_abandon_dx11) {
	c_dx11_host host;
	const auto target = host.make_target(96, 64);
	host.clear(target, background);
	host.bind_everything(target, target_use::output);
	host.release_predicate(); // it would hide a wrong draw
	const c_dx11_state expected(host.context());
	const auto counts = host.references();
	const auto live = host.live_objects();
	const auto check_untouched = [&] {
		FGUI_CHECK(c_dx11_state(host.context()).matches(expected, "abandoned frame") && host.references() == counts);
	};
	c_context context;
	for (int i = 0; i < 4; ++i) {
		auto& renderer = start(context, host);
		const auto image = renderer.load_image(red_pixel, 1, 1);
		FGUI_RESULT(begin_frame_hosted(context, target.frame()), ok);
		renderer.push_clip_rect({ 0, 0 }, { 9, 9 });
		renderer.draw_image(image, { 0, 0 }, { 96, 64 });
		renderer.unload_image(image);
		switch (i) {
		case 0: renderer.abandon_frame(); break;
		case 1: context.shutdown(); break; // with the frame open
		case 2: renderer.release_resources(); renderer.abandon_frame(); break;
		default: renderer.abandon_frame(); renderer.abandon_frame();
		}
		check_untouched();
		if (i == 1) {
			check_idle(context);
			FGUI_CHECK(host.live_objects() == live);
			continue;
		}
		FGUI_CHECK(!renderer.is_valid(image) && renderer.get_resource_stats().m_pending_releases == 0);
		FGUI_RESULT(end_frame_hosted(context), no_frame);

		// neither its draws nor its clip are left
		FGUI_RESULT(draw_frame(context, target, [](c_renderer& r) { r.draw_quad({ 95, 63 }, { 1, 1 }, { 0, 0, 1, 1 }); }), ok);
		check_untouched();
		FGUI_RESULT(shutdown_hosted(context), ok);
	}
	{
		c_context scoped;
		start(scoped, host);
		FGUI_RESULT(begin_frame_hosted(scoped, target.frame()), ok);
		fill(*scoped.get_renderer(), red);
	}
	check_untouched();
	FGUI_CHECK(host.live_objects() == live);
	pixels last(96 * 64, background);
	last.back() = blue;
	compare("abandoned frames", host.read(target), last, 96, 64);
	host.finish();
}

FGUI_HOSTED_TEST(hosted_targets_dx11) {
	c_dx11_host host, other;
	c_context context;
	auto& renderer = start(context, host);
	const auto frames = context.get_input().get_frame();

	// another target and size in every frame
	const std::pair<UINT, UINT> sizes[] = { { 96, 64 }, { 1, 1 }, { 129, 129 }, { 96, 64 }, { 7, 300 }, { 300, 7 }, { 16384, 1 }, { 1, 16384 } };
	for (const auto& [width, height] : sizes) {
		const auto target = host.make_target(width, height);
		const auto counts = host.references();
		host.clear(target, background);
		FGUI_RESULT(draw_frame(context, target, [w = int(width), h = int(height)](c_renderer& r) {
			r.draw_quad({ 0, 0 }, { 1, 1 }, { 0, 0, 1, 1 });
			r.draw_quad({ w - 1, h - 1 }, { 1, 1 }, { 1, 0, 0, 1 });
			r.draw_quad({ w, h }, { 50, 50 }, opaque);
		}), ok);
		pixels expected(size_t(width) * height, background);
		expected.front() = blue;
		expected.back() = red;
		compare("size", host.read(target), expected, width, height);
		FGUI_CHECK(host.references() == counts);
	}

	const auto target = host.make_target(96, 64), foreign = other.make_target(96, 64);
	host.clear(target, background);
	const auto counts = host.references();
	const auto refuse = [&](ID3D11RenderTargetView* view, uint32_t width, uint32_t height, hosted_status status) {
		s_hosted_dx11_frame request;
		request.m_target = view;
		request.m_width = width;
		request.m_height = height;
		FGUI_CHECK(returns(begin_frame_hosted(context, request), status));
		FGUI_RESULT(end_frame_hosted(context), no_frame);
		FGUI_CHECK(host.references() == counts);
	};
	for (auto* view : { target.m_view.Get(), foreign.m_view.Get(), static_cast<ID3D11RenderTargetView*>(nullptr) }) {
		refuse(view, 0, 0, hosted_status::skipped);
		refuse(view, 0, 64, hosted_status::skipped);
		refuse(view, 99999, 0, hosted_status::skipped);
	}
	refuse(nullptr, 96, 64, hosted_status::invalid_argument);
	for (const auto& [width, height] : { std::pair{ 97u, 64u }, { 96u, 65u }, { 16385u, 64u }, { 96u, 16385u }, { UINT32_MAX, UINT32_MAX }, { 0x80000000u, 1u } })
		refuse(target.m_view.Get(), width, height, hosted_status::invalid_argument);
	refuse(foreign.m_view.Get(), 96, 64, hosted_status::device_mismatch);
	check_color(host, target, background, "refused frames");
	FGUI_CHECK(context.get_input().get_frame() == frames + std::size(sizes));

	// a part of the target, seen by clips and drawing alike
	auto part = target;
	part.m_width = 40;
	part.m_height = 20;
	FGUI_RESULT(draw_frame(context, part, [](c_renderer& r) { fill(r, red); }), ok);
	pixels expected(96 * 64, background);
	for (int y = 0; y < 20; ++y)
		std::fill_n(expected.begin() + y * 96, 40, red);
	compare("part of a target", host.read(target), expected, 96, 64);

	// a slice and a smaller mip level
	D3D11_TEXTURE2D_DESC desc{};
	desc.Width = 192;
	desc.Height = 128;
	desc.MipLevels = desc.ArraySize = 3;
	desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	desc.SampleDesc.Count = 1;
	desc.BindFlags = D3D11_BIND_RENDER_TARGET;
	s_host_target slice;
	slice.m_texture = host.make_texture(desc);
	D3D11_RENDER_TARGET_VIEW_DESC view{};
	view.Format = desc.Format;
	view.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
	view.Texture2DArray = { 1, 2, 1 };
	slice.m_view = host.make_view(slice.m_texture.Get(), view);
	slice.m_width = 96;
	slice.m_height = 64;
	slice.m_subresource = D3D11CalcSubresource(1, 2, 3);
	check_shared_scene(context, host, slice);
	auto larger = slice.frame();
	larger.m_width = 97;
	FGUI_RESULT(begin_frame_hosted(context, larger), invalid_argument);

	// 9: more than one slice, and another dimension even with one, whatever the format. one pixel fits into all of them
	view.Texture2DArray = { 0, 0, 2 };
	const auto two_slices = host.make_view(slice.m_texture.Get(), view);
	D3D11_TEXTURE3D_DESC volume{ 96, 64, 2, 1, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0 };
	ComPtr<ID3D11Texture3D> texture;
	FGUI_CHECK(host.device()->CreateTexture3D(&volume, nullptr, &texture) == S_OK);
	view.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE3D;
	view.Texture3D = { 0, 0, 1 };
	const auto depth_slice = host.make_view(texture.Get(), view);
	view.Texture3D = { 0, 0, 2 };
	const auto whole_volume = host.make_view(texture.Get(), view);
	const D3D11_TEXTURE1D_DESC row{ 96, 1, 2, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0 };
	ComPtr<ID3D11Texture1D> rows;
	FGUI_CHECK(host.device()->CreateTexture1D(&row, nullptr, &rows) == S_OK);
	view.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE1D;
	view.Texture1D = { 0 };
	const auto line = host.make_view(rows.Get(), view);
	view.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE1DARRAY;
	view.Texture1DArray = { 0, 1, 1 };
	const auto line_slice = host.make_view(rows.Get(), view);
	const D3D11_BUFFER_DESC bytes{ 1024, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0, 0 };
	ComPtr<ID3D11Buffer> buffer;
	FGUI_CHECK(host.device()->CreateBuffer(&bytes, nullptr, &buffer) == S_OK);
	view.ViewDimension = D3D11_RTV_DIMENSION_BUFFER;
	view.Buffer.FirstElement = 0;
	view.Buffer.NumElements = 64;
	const auto elements = host.make_view(buffer.Get(), view);
	view.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
	const auto floats = host.make_view(buffer.Get(), view);
	for (auto* unusual : { two_slices.Get(), depth_slice.Get(), whole_volume.Get(), line.Get(), line_slice.Get(), elements.Get(), floats.Get() }) {
		s_hosted_dx11_frame request;
		request.m_target = unusual;
		request.m_width = request.m_height = 1;
		FGUI_RESULT(begin_frame_hosted(context, request), invalid_argument);
		FGUI_RESULT(end_frame_hosted(context), no_frame);
	}
	fill(renderer, red);
	check_shared_scene(context, host, target);
	FGUI_RESULT(shutdown_hosted(context), ok);
	host.finish();
	other.finish();
}

FGUI_HOSTED_TEST(hosted_formats_dx11) {
	c_dx11_host host;
	c_context context;
	start(context, host);
	for (const auto format : { DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_B8G8R8A8_UNORM })
		check_shared_scene(context, host, host.make_target(96, 64, format));

	// two translucent layers against the same arithmetic without rounding
	const auto deep = host.make_target(96, 64, DXGI_FORMAT_R10G10B10A2_UNORM);
	const double under[] = { 0, 81 / 255., 0, 156 / 255. };
	const double layers[][4] = { { .9, .35, .1, .4 }, { .2, .65, .8, .7 } };
	host.clear(deep, background);
	FGUI_RESULT(draw_frame(context, deep, [&](c_renderer& r) {
		for (int i = 0; i < 2; ++i)
			r.draw_quad({ i * 32, 0 }, { 64, 64 }, { float(layers[i][0]), float(layers[i][1]), float(layers[i][2]), float(layers[i][3]) });
	}), ok);
	const auto words = host.read_words(deep);
	for (int x = 0; x < 96; ++x) {
		double ideal[4];
		std::copy_n(under, 4, ideal);
		for (int i = 0; i < 2; ++i) {
			if (x < i * 32 || x >= i * 32 + 64)
				continue;
			const double alpha = layers[i][3];
			for (int c = 0; c < 4; ++c)
				ideal[c] = (c < 3 ? layers[i][c] * alpha : alpha) + ideal[c] * (1 - alpha);
		}
		for (int y = 0; y < 64; ++y) {
			const UINT word = words[size_t(y) * 96 + x];
			for (int c = 0; c < 4; ++c) {
				const double limit = c < 3 ? 1023 : 3, value = (word >> (c * 10)) & UINT(limit);
				if (std::abs(value - ideal[c] * limit) > 1)
					std::printf("(%d,%d) channel %d: %g instead of %g\n", x, y, c, value, ideal[c] * limit);
				FGUI_CHECK(std::abs(value - ideal[c] * limit) <= 1);
			}
		}
	}

	const auto refuse = [&](const s_host_target& target) {
		FGUI_RESULT(begin_frame_hosted(context, target.frame()), unsupported_format);
		FGUI_RESULT(end_frame_hosted(context), no_frame);
	};
	for (const auto format : { DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, DXGI_FORMAT_B8G8R8A8_UNORM_SRGB, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R8G8B8A8_UINT,
		DXGI_FORMAT_R8_UNORM, DXGI_FORMAT_B8G8R8X8_UNORM, DXGI_FORMAT_R11G11B10_FLOAT, DXGI_FORMAT_R16G16B16A16_UNORM })
		refuse(host.make_target(96, 64, format));

	// the view decides, not the resource: 9 tells hosts with an srgb target to do this
	D3D11_TEXTURE2D_DESC desc{};
	desc.Width = 96;
	desc.Height = 64;
	desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
	desc.Format = DXGI_FORMAT_R8G8B8A8_TYPELESS;
	desc.BindFlags = D3D11_BIND_RENDER_TARGET;
	s_host_target typeless;
	typeless.m_texture = host.make_texture(desc);
	typeless.m_width = 96;
	typeless.m_height = 64;
	D3D11_RENDER_TARGET_VIEW_DESC view{};
	view.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
	view.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
	typeless.m_view = host.make_view(typeless.m_texture.Get(), view);
	refuse(typeless);
	view.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	typeless.m_view = host.make_view(typeless.m_texture.Get(), view);
	check_shared_scene(context, host, typeless);
	FGUI_RESULT(shutdown_hosted(context), ok);
	host.finish();
}

FGUI_HOSTED_TEST(hosted_samples_dx11) {
	c_dx11_host host;
	c_context context;
	start(context, host);
	const auto single = host.make_target(96, 64);
	check_shared_scene(context, host, single);
	const auto expected = host.read(single);
	for (const auto format : { DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_FORMAT_R10G10B10A2_UNORM }) {
		for (const UINT samples : { 2u, 4u, 8u }) {
			UINT quality = 0;
			FGUI_CHECK(host.device()->CheckMultisampleQualityLevels(format, samples, &quality) == S_OK);
			std::printf("format %d with %u samples: %s\n", int(format), samples, quality ? "drawn" : "not supported here");
			FGUI_CHECK(quality || samples != 4); // required by every device of this level
			if (!quality)
				continue;
			const auto target = host.make_target(96, 64, format, samples);
			host.clear(target, background);
			FGUI_RESULT(draw_frame(context, target, shared_scene), ok);
			if (format != DXGI_FORMAT_R10G10B10A2_UNORM) {
				compare("samples", host.read(target), expected, 96, 64);
				continue;
			}
			// inside of the opaque yellow image and next to everything
			const auto words = host.read_words(target);
			FGUI_CHECK(words[8 * 96 + 28] == (3u << 30 | 1023u << 10 | 1023u));
			FGUI_CHECK(std::abs(int(words[60 * 96 + 90] >> 10 & 1023) - 325) <= 1);
		}
	}

	// another quality, which every device of this level has
	D3D11_TEXTURE2D_DESC desc{};
	desc.Width = 96;
	desc.Height = 64;
	desc.MipLevels = desc.ArraySize = 1;
	desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	desc.SampleDesc = { 4, UINT(D3D11_STANDARD_MULTISAMPLE_PATTERN) };
	desc.BindFlags = D3D11_BIND_RENDER_TARGET;
	s_host_target pattern;
	pattern.m_texture = host.make_texture(desc);
	pattern.m_width = 96;
	pattern.m_height = 64;
	D3D11_RENDER_TARGET_VIEW_DESC view{};
	view.Format = desc.Format;
	view.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DMS;
	pattern.m_view = host.make_view(pattern.m_texture.Get(), view);
	FGUI_RESULT(begin_frame_hosted(context, pattern.frame()), unsupported_format);

	// one slice of a multisampled array
	desc.SampleDesc.Quality = 0;
	desc.ArraySize = 2;
	pattern.m_texture = host.make_texture(desc);
	view.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DMSARRAY;
	view.Texture2DMSArray = { 1, 1 };
	pattern.m_view = host.make_view(pattern.m_texture.Get(), view);
	pattern.m_subresource = 1;
	check_shared_scene(context, host, pattern);
	check_shared_scene(context, host, single);
	FGUI_RESULT(shutdown_hosted(context), ok);
	host.finish();
}

// the host presents and resizes on its own, nothing of flashgui is in its way
FGUI_HOSTED_TEST(hosted_swapchain_dx11) {
	c_dx11_host host;
	host.make_swapchain(96, 64);
	c_context context;
	auto& renderer = start(context, host);
	const std::pair<UINT, DXGI_FORMAT> steps[] = { { 96, DXGI_FORMAT_R8G8B8A8_UNORM }, { 129, DXGI_FORMAT_B8G8R8A8_UNORM }, { 40, DXGI_FORMAT_R8G8B8A8_UNORM } };
	UINT presents = 0;
	for (const auto& [size, format] : steps) {
		host.resize_swapchain(size, size, format);
		for (int i = 0; i < 4; ++i) {
			const auto buffer = host.back_buffer();
			host.clear(buffer, background);
			FGUI_RESULT(draw_frame(context, buffer, [last = int(size) - 1](c_renderer& r) { r.draw_quad({ last, last }, { 1, 1 }, { 1, 0, 0, 1 }); }), ok);
			pixels expected(size_t(size) * size, background);
			expected.back() = red;
			compare("back buffer", host.read(buffer), expected, size, size);
			UINT count = 0;
			FGUI_CHECK(host.swapchain()->GetLastPresentCount(&count) == S_OK && count == presents);
			host.present();
			FGUI_CHECK(host.swapchain()->GetLastPresentCount(&presents) == S_OK);
		}
		{
			const auto buffer = host.back_buffer();
			FGUI_RESULT(begin_frame_hosted(context, buffer.frame()), ok);
			fill(renderer, red);
			renderer.abandon_frame();
		}
	}
	FGUI_RESULT(shutdown_hosted(context), ok);
	const auto buffer = host.back_buffer();
	host.clear(buffer, background);
	check_color(host, buffer, background, "after shutdown");
	host.present();
	FGUI_CHECK(host.swapchain()->GetLastPresentCount(&presents) == S_OK && presents == 13);
	host.finish();
}

FGUI_HOSTED_TEST(hosted_resources_dx11) {
	c_dx11_host host;
	const auto target = host.make_target(96, 64);
	c_context context(s_context_config{ 3 });
	auto& renderer = start(context, host);
	const auto count = [&](uint32_t images, uint32_t pending) {
		const auto stats = renderer.get_resource_stats();
		return stats.m_live_images == images && stats.m_pending_releases == pending;
	};
	auto image = renderer.load_image(red_pixel, 1, 1);
	for (int i = 0; i < 20; ++i) {
		image_handle next;
		FGUI_RESULT(draw_frame(context, target, [&](c_renderer& r) {
			r.draw_image(image, { 0, 0 }, { 48, 64 });
			r.unload_image(image);
			FGUI_CHECK(!r.is_valid(image) && count(0, 1));
			next = r.load_image(i % 2 ? red_pixel : blue_pixel, 1, 1);
			check_no_info(context, next);
			r.draw_image(image, { 48, 0 }, { 48, 64 }); // stale
			r.draw_image(next, { 48, 0 }, { 48, 64 });
		}), ok);
		FGUI_CHECK(next && next != image && count(1, 0));
		image = next;
		pixels expected(96 * 64, i % 2 ? red : blue);
		for (int y = 0; y < 64; ++y)
			std::fill_n(expected.begin() + y * 96, 48, i % 2 ? blue : red);
		compare("reload", host.read(target), expected, 96, 64);
	}

	// drawn a moment ago and gone at once, the picture stays
	FGUI_RESULT(draw_frame(context, target, [&](c_renderer& r) { r.draw_image(image, { 0, 0 }, { 96, 64 }); }), ok);
	renderer.unload_image(image);
	const auto other = renderer.load_image(blue_pixel, 1, 1);
	FGUI_CHECK(other && !renderer.is_valid(image) && count(1, 0));
	check_color(host, target, red, "unloaded after the frame");
	FGUI_RESULT(shutdown_hosted(context), ok);
	host.finish();
}

FGUI_HOSTED_TEST(hosted_input_dx11) {
	c_dx11_host host;
	const auto target = host.make_target(96, 64);
	c_context context;
	auto& source = context.get_input();
	auto& renderer = start(context, host);
	source.set_key('K', true);
	source.add_text(L'x');
	source.set_mouse_position({ 60, 30 });

	// refused and skipped begins publish nothing
	auto wrong = target.frame();
	wrong.m_width = 97;
	FGUI_RESULT(begin_frame_hosted(context, wrong), invalid_argument);
	FGUI_RESULT(begin_frame_hosted(context, s_hosted_dx11_frame{}), skipped);
	const auto& state = source.state();
	FGUI_CHECK(!state.key_down['K'] && !state.has_mouse && state.text_input.empty() && source.get_frame() == 0);

	FGUI_CHECK(renderer.set_dpi_scale(1.5f) && renderer.dpi_scale() == 1);
	FGUI_RESULT(begin_frame_hosted(context, target.frame()), ok);
	FGUI_CHECK(state.key_pressed['K'] && state.key_down['K'] && state.text_input == L"x" && renderer.dpi_scale() == 1.5f);
	auto at = renderer.logical_mouse_position();
	FGUI_CHECK(at.m_x == 40 && at.m_y == 20);
	source.set_key('K', false);
	FGUI_RESULT(begin_frame_hosted(context, target.frame()), frame_open);
	FGUI_CHECK(state.key_down['K'] && state.text_input == L"x");
	FGUI_RESULT(end_frame_hosted(context), ok);
	FGUI_CHECK(!state.key_pressed['K'] && state.text_input.empty() && source.get_frame() == 1);

	// target pixels map 1:1 whatever part is drawn, and without a window there is no dpi to follow
	renderer.use_window_dpi();
	auto part = target.frame();
	part.m_width = part.m_height = 32;
	FGUI_RESULT(begin_frame_hosted(context, part), ok);
	at = renderer.client_to_logical({ 90, 50 });
	FGUI_CHECK(renderer.dpi_scale() == 1 && at.m_x == 90 && at.m_y == 50 && state.key_released['K']);
	renderer.abandon_frame();
	FGUI_CHECK(source.get_frame() == 2 && input.get_frame() == 0);

	source.add_text(L'y');
	FGUI_RESULT(shutdown_hosted(context), ok);
	start(context, host);
	FGUI_RESULT(begin_frame_hosted(context, target.frame()), ok);
	FGUI_CHECK(state.text_input == L"y");
	FGUI_RESULT(end_frame_hosted(context), ok);
	FGUI_RESULT(shutdown_hosted(context), ok);
	host.finish();
}

// the device only claims to be removed. no real loss, but all that flashgui can see of one
FGUI_HOSTED_TEST(hosted_device_loss_dx11) {
	enum class noticed { begin, end, empty_end };
	for (const auto when : { noticed::begin, noticed::end, noticed::empty_end }) {
		const bool during = when != noticed::begin;
		c_dx11_host host;
		const auto target = host.make_target(96, 64);
		const auto live = host.live_objects();
		const auto ticket = foreign_ticket();
		host.clear(target, background);
		c_context context;
		{
			UINT calls = 0;
			const c_refusal_log log;
			c_dx11_hook removed(host.device(), { get_device_removed_reason }, c_dx11_hook::refuse(1, DXGI_ERROR_DEVICE_REMOVED, calls, true));
			const auto result = initialize_hosted(context, host.config());
			FGUI_CHECK(returns(result, hosted_status::device_lost) && result.m_error == DXGI_ERROR_DEVICE_REMOVED);
			check_idle(context);
		}
		FGUI_CHECK(host.live_objects() == live);
		auto& renderer = start(context, host);
		const auto image = renderer.load_image(red_pixel, 1, 1);
		const c_dx11_state expected(host.context());
		const auto check_lost = [&](const s_hosted_result& result) {
			return returns(result, hosted_status::device_lost) && result.m_error == DXGI_ERROR_DEVICE_REMOVED && is_device_lost(context);
		};
		{
			if (during)
				FGUI_RESULT(begin_frame_hosted(context, target.frame()), ok);
			if (when == noticed::end)
				fill(renderer, red);
			UINT calls = 0, maps = 0;
			const c_refusal_log log;
			c_dx11_hook removed(host.device(), { get_device_removed_reason }, c_dx11_hook::refuse(1, DXGI_ERROR_DEVICE_REMOVED, calls, true));
			c_dx11_hook failing(host.context(), { map }, c_dx11_hook::refuse(1, DXGI_ERROR_DEVICE_REMOVED, maps, true));
			if (during) // an open frame is judged before the loss
				FGUI_RESULT(report_idle(context), frame_open);
			FGUI_CHECK(check_lost(during ? end_frame_hosted(context) : begin_frame_hosted(context, target.frame())));
			FGUI_CHECK(calls);
		}

		// it stays that way, even if the device looks fine again
		FGUI_CHECK(check_lost(begin_frame_hosted(context, target.frame())));
		FGUI_CHECK(check_lost(begin_frame_hosted(context, s_hosted_dx11_frame{})));
		auto wrong = target.frame();
		wrong.m_target = nullptr;
		FGUI_CHECK(check_lost(begin_frame_hosted(context, wrong)));
		FGUI_CHECK(check_lost(report_idle(context)));
		// these are judged before the loss
		FGUI_RESULT(report_completed(context, ticket), invalid_ticket);
		FGUI_RESULT(report_discarded(context, ticket), invalid_ticket);
		FGUI_RESULT(report_completed(context, {}), ok);
		FGUI_RESULT(report_discarded(context, {}), ok);
		FGUI_RESULT(end_frame_hosted(context), no_frame);
		renderer.draw_image(image, { 0, 0 }, { 96, 64 });
		FGUI_CHECK(c_dx11_state(host.context()).matches(expected, "lost device"));
		check_color(host, target, background, "lost device");
		FGUI_RESULT(shutdown_hosted(context), ok);
		check_idle(context);
		FGUI_CHECK(host.live_objects() == live);
		start(context, host);
		check_shared_scene(context, host, target);
		FGUI_RESULT(shutdown_hosted(context), ok);
		host.finish();
	}
}

// removed after the frame's last check. d3d11 calls still succeed then, only the reason tells
FGUI_HOSTED_TEST(hosted_loss_during_end_dx11) {
	for (const UINT last : { UINT(map), UINT(draw_indexed_instanced) }) {
		c_dx11_host host;
		const auto target = host.make_target(96, 64);
		host.bind_everything(target, target_use::output);
		const c_dx11_state expected(host.context());
		const auto counts = host.references();
		c_context context;
		auto& renderer = start(context, host);
		renderer.set_frame_stats(true);
		FGUI_RESULT(begin_frame_hosted(context, target.frame()), ok);
		fill(renderer, red);
		s_hosted_result result;
		{
			bool gone = false;
			const c_refusal_log log;
			c_dx11_hook reason(host.device(), { get_device_removed_reason }, [&](const std::function<HRESULT()>& native, void* const*) {
				return gone ? DXGI_ERROR_DEVICE_REMOVED : native();
			});
			c_dx11_hook removal(host.context(), { last }, [&](const std::function<HRESULT()>& native, void* const*) {
				const auto hr = native();
				gone = true;
				return hr;
			});
			result = end_frame_hosted(context);
			FGUI_CHECK(gone);
		}
		FGUI_CHECK(c_dx11_state(host.context()).matches(expected, "lost during end") && host.references() == counts);
		FGUI_CHECK(returns(result, hosted_status::device_lost) && result.m_error == DXGI_ERROR_DEVICE_REMOVED && is_device_lost(context));
		s_frame_stats stats{};
		FGUI_CHECK(renderer.get_frame_stats(stats) && stats.m_skipped && !stats.m_submitted && !stats.m_abandoned);
		FGUI_RESULT(end_frame_hosted(context), no_frame);
		FGUI_CHECK(returns(begin_frame_hosted(context, target.frame()), hosted_status::device_lost));
		FGUI_RESULT(shutdown_hosted(context), ok);
		host.finish();
	}
}

// the only case on a real driver. everything else uses warp
FGUI_HOSTED_TEST(hosted_hardware_dx11) {
	keep_state(target_use::output, D3D_FEATURE_LEVEL_11_0, D3D_DRIVER_TYPE_HARDWARE);
	keep_state(target_use::input, D3D_FEATURE_LEVEL_11_0, D3D_DRIVER_TYPE_HARDWARE);
}
