#include "gpu_watchdog.h"
#include "pixel_scene.h"
#include "../flashgui/backend.h"
#include "../flashgui/resources.h"

namespace {
	using namespace fgui;
	using namespace fgui::tests;
	using namespace fgui::tests::pixel_scene;

	void untouched(c_gpu_fixture& gpu) {
		compare("host", gpu.readback(), pixels(96 * 64, host), 96, 64);
	}

	pixels scene(c_gpu_fixture& gpu) {
		const auto assets = load_scene();
		gpu.clear();
		render->begin_frame();
		draw_scene(assets);
		render->unload_image(assets.m_green);
		render->unload_image(assets.m_yellow);
		render->unload_font(assets.m_font);
		render->end_frame();
		auto frame = gpu.readback();
		check_scene(frame, host);
		gpu.present();
		return frame;
	}

	void descriptors(gpu_api api) {
		c_gpu_watchdog watchdog(api == gpu_api::dx11 ? "gpu_descriptors_dx11" : "gpu_descriptors_dx12");
		c_gpu_fixture gpu(api);
		gpu.attach();
		const uint8_t texels[] = {
			255, 0, 0, 255, 0, 0, 255, 255,
			255, 255, 255, 255, 0, 255, 0, 255
		};
		const auto image = render->load_image(texels, 2, 2);
		FGUI_CHECK(image);
		const auto red = s_color::from_rgba8(216, 0, 0, 85);
		const auto blue = s_color::from_rgba8(0, 0, 216, 85);
		gpu.clear();
		render->begin_frame();
		render->draw_quad_desc({ s_rectf::from_edges(-0.5f, 0.25f, 15.5f, 15.75f), red, 0, pixel_snap::nearest });
		render->draw_quad_desc({ s_rectf::from_edges(7.5f, 0.25f, 24.25f, 15.75f), blue, 0, pixel_snap::nearest });

		// half coverage at x=32, adjacent half-open scissors meet at x=44
		render->push_clip_rect_f(s_rectf::from_edges(30.5f, 4.5f, 44.5f, 12.5f));
		render->draw_quad_desc({ s_rectf::from_edges(32.5f, 2.25f, 52.75f, 22.75f), s_color::from_rgba8(216, 0, 0, 170) });
		render->pop_clip_rect();
		render->push_clip_rect_f(s_rectf::from_edges(44.5f, 4.5f, 51.75f, 11.75f));
		render->draw_quad_desc({ s_rectf::from_edges(40.25f, 2.25f, 56, 22.75f), blue });
		render->pop_clip_rect();
		render->draw_image_desc({ image, s_rectf::from_edges(65.5f, 4.25f, 63.75f, 5.5f),
			s_color::from_rgba8(216, 255, 180, 85), pixel_snap::nearest });

		// the center row avoids implementation-dependent curved and diagonal AA fringes
		render->draw_line_desc({ { 4.75f, 32.125f }, { 14.875f, 32.125f }, {}, 1, pixel_snap::nearest });
		render->push_clip_rect_f(s_rectf::from_edges(16.5f, 32.5f, 32.5f, 33.5f));
		render->draw_triangle_desc({ { 20, 24 }, { 40, 32 }, { 20, 40 } });
		render->pop_clip_rect();
		render->push_clip_rect_f(s_rectf::from_edges(32.5f, 32.5f, 80.5f, 33.5f));
		render->draw_circle_desc({ s_rectf::from_edges(36, 28, 45, 37) });
		s_outline_desc rim{};
		rim.m_width = 2;
		rim.m_bounds = s_rectf::from_edges(52, 28, 61, 37);
		render->draw_circle_outline_desc(rim);
		rim.m_bounds = s_rectf::from_edges(68, 28, 77, 37);
		render->draw_quad_outline_desc(rim);
		render->pop_clip_rect();
		render->unload_image(image);
		render->end_frame();

		pixels expected(96 * 64, host);
		constexpr rgba red_only{ 72, 54, 0, 189 }, blue_only{ 0, 54, 72, 189 };
		constexpr rgba stripes[]{ red_only, { 48, 36, 72, 211 }, blue_only };
		for (int y = 0; y < 16; ++y)
			for (int x = 0; x < 24; ++x)
				expected[y * 96 + x] = stripes[x / 8];
		for (int y = 4; y < 12; ++y) {
			expected[y * 96 + 32] = red_only;
			for (int x = 33; x < 44; ++x)
				expected[y * 96 + x] = { 144, 27, 0, 222 };
			for (int x = 44; x < 52; ++x)
				expected[y * 96 + x] = blue_only;
		}
		expected[4 * 96 + 64] = { 0, 54, 60, 189 };
		expected[4 * 96 + 65] = red_only;
		expected[5 * 96 + 64] = { 0, 139, 0, 189 };
		expected[5 * 96 + 65] = { 72, 139, 60, 189 };
		for (int x = 0; x < 96; ++x) {
			if ((x >= 4 && x < 15) || (x >= 20 && x < 32) || (x >= 36 && x < 45) ||
				(x >= 52 && x < 54) || (x >= 59 && x < 61) || (x >= 68 && x < 70) || (x >= 75 && x < 77))
				expected[32 * 96 + x] = white;
		}
		compare("descriptors", gpu.readback(), expected, 96, 64);
		gpu.present();
		gpu.finish();
	}

	void dpi(gpu_api api) {
		c_gpu_watchdog watchdog(api == gpu_api::dx11 ? "gpu_dpi_dx11" : "gpu_dpi_dx12");
		c_gpu_fixture gpu(api);
		gpu.attach();
		const auto frame = [&](float scale, int size_px, vec2i origin, s_rect box) {
			// use this machine's Verdana ink at a known physical size and position
			const auto font = render->get_font(L"Verdana", size_px);
			FGUI_CHECK(font);
			gpu.clear();
			render->begin_frame();
			FGUI_CHECK(render->dpi_scale() == 1 && render->set_dpi_scale(scale));
			render->draw_text("H", origin, font, opaque);
			render->end_frame();
			auto expected = gpu.readback();
			int ink = 0;
			for (int y = 0; y < 64; ++y) {
				for (int x = 0; x < 96; ++x) {
					if (expected[y * 96 + x] == host)
						continue;
					FGUI_CHECK(x >= origin.x && x < origin.x + size_px && y >= origin.y && y < origin.y + size_px * 2);
					++ink;
				}
			}
			FGUI_CHECK(ink >= 12);
			gpu.present();

			gpu.clear();
			render->begin_frame();
			FGUI_CHECK(render->dpi_scale() == scale && render->set_dpi_scale(1));
			render->push_clip_rect_f(s_rectf::from_edges(2, 4, 14, 12));
			render->draw_quad_desc({ s_rectf::from_edges(0, 5.25f, 12.5f, 16),
				s_color::from_rgba8(216, 0, 0, 85), 0, pixel_snap::nearest });
			render->pop_clip_rect();
			render->draw_text_desc("H", { L"Verdana", 14, { 28.5f, 9.25f } });
			render->draw_quad({ 95, 63 }, { 1, 1 }, opaque);
			render->end_frame();
			for (int y = box.top; y < box.bottom; ++y)
				for (int x = box.left; x < box.right; ++x)
					expected[y * 96 + x] = { 72, 54, 0, 189 };
			expected.back() = white;
			compare("dpi", gpu.readback(), expected, 96, 64);
			gpu.present();
		};
		frame(1, 14, { 29, 9 }, { 2, 5, 13, 12 });
		frame(1.25f, 18, { 36, 12 }, { 2, 7, 16, 15 });
		frame(1.5f, 21, { 43, 14 }, { 3, 8, 19, 18 });
		frame(2, 28, { 57, 19 }, { 4, 11, 25, 24 });
		gpu.finish();
	}

	void growth(c_gpu_fixture& gpu) {
		pixels expected(129 * 129, host);
		gpu.clear();
		render->begin_frame();
		for (int y = 0; y < 128; ++y) {
			for (int x = 0; x < 128; ++x) {
				const bool red = (x + y) % 2 == 0;
				render->draw_quad({ x, y }, { 1, 1 }, red ? DirectX::XMFLOAT4{ 1, 0, 0, 1 } : opaque);
				expected[y * 129 + x] = red ? rgba{ 255, 0, 0, 255 } : white;
			}
		}
		render->draw_quad({ 128, 128 }, { 1, 1 }, { 0, 0, 1, 1 });
		expected.back() = { 0, 0, 255, 255 };
		render->end_frame();
		compare("instance growth", gpu.readback(), expected, 129, 129);
		gpu.present();
	}

	void in_flight(gpu_api api) {
		c_gpu_watchdog watchdog(api == gpu_api::dx11 ? "gpu_in_flight_dx11" : "gpu_in_flight_dx12");
		c_gpu_fixture gpu(api);
		gpu.resize(96, 64, 3, DXGI_FORMAT_R8G8B8A8_UNORM);
		gpu.attach();
		constexpr rgba green{ 0, 216, 0, 255 };
		const auto image = render->load_image(green.data(), 1, 1);
		FGUI_CHECK(image);
		// opaque coverage avoids host clear submissions and their allocator waits
		constexpr int frames = 10;
		for (int i = 0; i < frames; ++i) {
			gpu.prepare_frame(false);
			render->begin_frame();
			for (int j = 0; j < 64; ++j)
				render->draw_image(image, { 0, 0 }, { 96, 64 });
			render->draw_quad({ i, 63 }, { 1, 1 }, opaque);
			render->end_frame();
			if (i + 1 < frames)
				gpu.present();
		}
		pixels expected(96 * 64, green);
		expected[63 * 96 + frames - 1] = white;
		compare("in-flight ring", gpu.readback(), expected, 96, 64);
		gpu.present();
		render->unload_image(image);
		gpu.finish();
	}

	void external(gpu_api api) {
		c_gpu_watchdog watchdog(api == gpu_api::dx11 ? "gpu_external_dx11" : "gpu_external_dx12");
		c_gpu_fixture gpu(api);
		gpu.attach();
		gpu.clear();
		render->begin_frame();
		render->end_frame();
		untouched(gpu);
		gpu.present();
		scene(gpu);
		release_swapchain_buffers();
		gpu.blocked_resize();
		gpu.clear();
		render->begin_frame();
		render->draw_quad({ 0, 0 }, { 96, 64 }, opaque);
		render->abandon_frame();
		untouched(gpu);
		gpu.clear();
		render->begin_frame();
		render->draw_quad({ 0, 0 }, { 96, 64 }, opaque);
		render->end_frame();
		untouched(gpu);
		gpu.resize(129, 129, 3, DXGI_FORMAT_B8G8R8A8_UNORM);
		FGUI_CHECK(recreate_swapchain_buffers());
		FGUI_CHECK(window->width == 129 && window->height == 129);
		for (int i = 0; i < 4; ++i)
			growth(gpu);
		gpu.detach();
		gpu.resize(96, 64, 2, DXGI_FORMAT_R8G8B8A8_UNORM);
		gpu.attach();
		scene(gpu);
		gpu.finish();
	}

	void abandon(gpu_api api) {
		c_gpu_watchdog watchdog(api == gpu_api::dx11 ? "gpu_abandon_dx11" : "gpu_abandon_dx12");
		c_gpu_fixture gpu(api);
		gpu.attach();
		const auto start = input.get_frame();
		render->abandon_frame();
		FGUI_CHECK(input.get_frame() == start);
		const auto& state = input.state();
		const uint8_t red[] = { 255, 0, 0, 255 };
		const auto a = render->load_image(red, 1, 1);
		const auto& resources = s_backend_access::resources(*render);
		const auto slot = resources.resolve(a);
		FGUI_CHECK(a && slot == 2);
		gpu.clear();
		input.set_key('K', true);
		render->begin_frame();
		input.set_key('K', false);
		FGUI_CHECK(state.key_pressed['K'] && state.key_down['K']);
		render->draw_image(a, { 0, 0 }, { 8, 8 });
		render->unload_image(a);
		const auto b = render->load_image(red, 1, 1);
		FGUI_CHECK(b && b != a && resources.resolve(b) == 3 && !resources.resolve(a));
		render->abandon_frame();
		FGUI_CHECK(!state.key_pressed['K'] && state.key_down['K']);
		const auto replacement = render->load_image(red, 1, 1);
		FGUI_CHECK(replacement && replacement != a && resources.resolve(replacement) == slot);
		FGUI_CHECK(!resources.resolve(a) && resources.resolve(b) == 3);
		render->abandon_frame();
		FGUI_CHECK(input.get_frame() == start + 1);
		untouched(gpu);

		for (int i = 0; i < 8; ++i) {
			gpu.clear();
			render->begin_frame();
			if (!i)
				FGUI_CHECK(state.key_released['K'] && !state.key_down['K']);
			for (int j = 0; j < 2000; ++j)
				render->draw_quad({ j % 96, j % 64 }, { 4, 4 }, opaque);
			render->abandon_frame();
			untouched(gpu);
		}
		FGUI_CHECK(input.get_frame() == start + 9);
		gpu.clear();
		render->begin_frame();
		render->end_frame();
		untouched(gpu);
		gpu.present();

		gpu.clear();
		input.set_key('L', true);
		render->begin_frame();
		FGUI_CHECK(state.key_pressed['L']);
		render->draw_quad({ 0, 0 }, { 96, 64 }, opaque);
		render->push_clip_rect({ 0, 0 }, { 8, 8 });
		render->begin_frame();
		input.set_key('L', false);
		FGUI_CHECK(input.get_frame() == start + 11 && !state.key_pressed['L'] && state.key_down['L']);
		render->draw_quad({ 95, 63 }, { 1, 1 }, opaque);
		render->end_frame();
		pixels expected(96 * 64, host);
		expected.back() = white;
		compare("lost end_frame", gpu.readback(), expected, 96, 64);
		gpu.present();

		// rotate the host index while a renderer frame is still open
		gpu.clear();
		render->begin_frame();
		render->draw_quad({ 0, 0 }, { 96, 64 }, opaque);
		untouched(gpu);
		gpu.present();
		for (int i = 0; i < 6; ++i) {
			gpu.clear();
			render->begin_frame();
			render->draw_quad({ 95, 63 }, { 1, 1 }, opaque);
			render->end_frame();
			compare("recovery", gpu.readback(), expected, 96, 64);
			gpu.present();
		}
		FGUI_CHECK(input.get_frame() == start + 19);
		gpu.clear();
		render->begin_frame();
		render->draw_quad({ 0, 0 }, { 96, 64 }, opaque);
		render->abandon_frame();
		untouched(gpu);
		// no release helper here: abandonment itself must drop the target
		gpu.resize(129, 129, 3, DXGI_FORMAT_R8G8B8A8_UNORM);
		growth(gpu);
		FGUI_CHECK(window->width == 129 && window->height == 129);
		gpu.finish();
	}

	struct s_capture {
		pixels m_frame;
		bool m_layers;
	};

	s_capture capture(gpu_api api) {
		c_gpu_watchdog watchdog(api == gpu_api::dx11 ? "gpu_external_parity DX11" : "gpu_external_parity DX12");
		c_gpu_fixture gpu(api);
		gpu.attach();
		return { scene(gpu), gpu.finish_capture() };
	}

	struct s_mode_capture {
		pixels m_immediate, m_mixed;
		bool m_layers;
	};

	s_mode_capture capture_mode(gpu_api api) {
		c_gpu_watchdog watchdog(api == gpu_api::dx11 ? "gpu_mode_parity DX11" : "gpu_mode_parity DX12");
		c_gpu_fixture gpu(api);
		gpu.attach();
		FGUI_CHECK(get_render_mode() == render_mode::external);
		s_path_mesh mesh;
		FGUI_CHECK(fill_path({ { { 8, 20 }, { 24, 20 }, { 24, 24 }, { 8, 24 } } }, fill_rule::nonzero, mesh));
		release_swapchain_buffers();
		gpu.resize(96, 64, 2, DXGI_FORMAT_R8G8B8A8_UNORM);
		if (api == gpu_api::dx11) {
			const auto set_client = [hwnd = window->handle](int width, int height) {
				FGUI_CHECK(SetWindowPos(hwnd, nullptr, 0, 0, width, height, SWP_NOMOVE | SWP_NOACTIVATE | SWP_NOZORDER));
				RECT rect{};
				FGUI_CHECK(GetClientRect(hwnd, &rect) && rect.right == width && rect.bottom == height);
				FGUI_CHECK(!IsWindowVisible(hwnd));
			};
			set_client(0, 0);
			FGUI_CHECK(!recreate_swapchain_buffers());
			set_client(96, 64);
			gpu.clear();
		}

		render->begin_frame();
		const auto backend = s_backend_access::get(render.get());
		if (api == gpu_api::dx11)
			FGUI_CHECK(backend->get_width() == 0 && backend->get_height() == 0);
		else
			FGUI_CHECK(backend->get_width() == 96 && backend->get_height() == 64);
		FGUI_CHECK(!is_device_lost() && backend->frame_result().m_recording == frame_recording::skipped);
		FGUI_CHECK(!render->draw_path(mesh, { 1, 0, 1 }));
		FGUI_CHECK(!render->draw_local_path(mesh, { 1, 0, 1 }));
		FGUI_CHECK(s_backend_access::draws(*render).upload_bytes() == 0);
		if (api == gpu_api::dx11)
			render->draw_quad({ 0, 0 }, { 96, 64 }, opaque);
		render->end_frame();
		const auto& skipped = backend->frame_result();
		FGUI_CHECK(skipped.m_recording == frame_recording::skipped);
		FGUI_CHECK(!skipped.m_issued && !skipped.m_signal_error && skipped.m_present == frame_present::not_attempted);
		if (api == gpu_api::dx11)
			untouched(gpu);
		FGUI_CHECK(recreate_swapchain_buffers());

		const auto assets = pixel_scene::load_scene(*render);
		const auto frame = [&](bool mixed) {
			gpu.clear();
			render->begin_frame();
			pixel_scene::draw_mode(*render, assets, mixed);
			render->end_frame();
			const auto& status = s_backend_access::get(render.get())->frame_result();
			if (!status.m_issued || status.m_present != frame_present::external || status.m_signal_error) {
				// the host readback fence must not mask a failed frame signal
				std::fprintf(stderr, "external frame issued=%d present=%d signal=0x%08x\n",
					int(status.m_issued), int(status.m_present), unsigned(status.m_signal_error));
				std::fflush(stderr);
				std::_Exit(1);
			}
			auto result = gpu.readback();
			gpu.present();
			return result;
		};
		s_mode_capture result{ frame(false), frame(true), false };
		pixel_scene::check_mode_pair(result.m_immediate, result.m_mixed, host);
		render->unload_image(assets.m_green);
		render->unload_image(assets.m_yellow);
		render->unload_font(assets.m_font);
		result.m_layers = gpu.finish_capture();
		FGUI_CHECK(get_render_mode() == render_mode::none);
		return result;
	}
}

FGUI_TEST(gpu_external_dx11) {
	external(gpu_api::dx11);
}

FGUI_TEST(gpu_external_dx12) {
	external(gpu_api::dx12);
}

FGUI_TEST(gpu_abandon_dx11) {
	abandon(gpu_api::dx11);
}

FGUI_TEST(gpu_abandon_dx12) {
	abandon(gpu_api::dx12);
}

FGUI_TEST(gpu_in_flight_dx11) {
	in_flight(gpu_api::dx11);
}

FGUI_TEST(gpu_in_flight_dx12) {
	in_flight(gpu_api::dx12);
}

FGUI_TEST(gpu_descriptors_dx11) {
	descriptors(gpu_api::dx11);
}

FGUI_TEST(gpu_descriptors_dx12) {
	descriptors(gpu_api::dx12);
}

FGUI_TEST(gpu_dpi_dx11) {
	dpi(gpu_api::dx11);
}

FGUI_TEST(gpu_dpi_dx12) {
	dpi(gpu_api::dx12);
}

FGUI_TEST(gpu_external_parity) {
	const auto reference = capture(gpu_api::dx11);
	const auto candidate = capture(gpu_api::dx12);
	compare("parity", candidate.m_frame, reference.m_frame, 96, 64);
	if (!reference.m_layers || !candidate.m_layers)
		FGUI_SKIP("compared both frames but missing D3D or DXGI debug layer (see layer flags)");
}

FGUI_TEST(gpu_mode_parity) {
	const auto reference = capture_mode(gpu_api::dx11);
	const auto candidate = capture_mode(gpu_api::dx12);
	compare("mode immediate", candidate.m_immediate, reference.m_immediate, 96, 64);
	compare("mode mixed", candidate.m_mixed, reference.m_mixed, 96, 64);
	if (!reference.m_layers || !candidate.m_layers)
		FGUI_SKIP("compared both pairs but missing D3D or DXGI debug layer (see layer flags)");
	std::puts("mode external dx11 ok");
	std::puts("mode external dx12 ok");
}
