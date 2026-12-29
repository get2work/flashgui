#include "hosted_dx12_cases.h"
#include <flashgui_dx11.h>
#include <cstdlib>

// batches and parts of an image as pixels, on hosted warp contexts of both apis. the recorded cases are in draw_batch_tests.cpp
namespace {
	using namespace fgui;
	using namespace fgui::tests;

	// between two icons of a sheet. 0 once the shader keeps the sample inside of the part, then every size has to be like a separate image
	constexpr int gap = 1;
	constexpr int edge = 8, columns = 3;
	constexpr rgba icon_color{ 255, 0, 0, 255 }, neighbour_color{ 0, 255, 0, 255 };

	struct s_assets {
		image_handle m_sheet; // green, red, green
		image_handle m_icon;  // the red one alone
	};

	s_assets load_assets(c_renderer& renderer, bool with_icon = true) {
		constexpr int width = columns * edge + (columns - 1) * gap;
		std::vector<rgba> sheet(size_t(width) * edge), icon(size_t(edge) * edge);
		for (int y = 0; y < edge; ++y) {
			for (int x = 0; x < width; ++x) {
				const int column = x / (edge + gap), inside = x % (edge + gap);
				if (inside < edge)
					sheet[size_t(y) * width + x] = column == 1 ? icon_color : neighbour_color;
			}
			for (int x = 0; x < edge; ++x) {
				// a corner of its own, so that a mirrored one looks different
				const rgba color = x < 3 && y < 3 ? rgba{ 0, 0, 255, 255 } : icon_color;
				icon[size_t(y) * edge + x] = sheet[size_t(y) * width + edge + gap + x] = color;
			}
		}
		s_assets assets{ renderer.load_image(sheet[0].data(), width, edge), {} };
		FGUI_CHECK(assets.m_sheet);
		if (with_icon) {
			assets.m_icon = renderer.load_image(icon[0].data(), edge, edge);
			FGUI_CHECK(assets.m_icon);
		}
		return assets;
	}

	template <typename t_target>
	void paint_every_kind(t_target& target, const s_assets& assets, s_pointf at) {
		const auto bounds = [&](float x, float y, float w, float h) { return s_rectf::from_extent({ at.m_x + x, at.m_y + y }, { w, h }); };
		constexpr auto snap = pixel_snap::nearest;
		s_rounded_quad_desc plate;
		plate.m_bounds = bounds(0, 0, 64, 40);
		plate.m_radii = 6.f;
		plate.m_color = { 0.2f, 0.3f, 0.5f, 0.8f };
		plate.m_bottom_color = s_color{ 0.1f, 0.1f, 0.2f, 0.8f };
		plate.m_border_width = 2.f;
		plate.m_border_color = { 1.f, 1.f, 1.f, 0.6f };
		plate.m_snap = snap;
		s_outline_desc rim;
		rim.m_bounds = bounds(4, 4, 20, 12);
		rim.m_color = { 1.f, 1.f, 0.f, 0.7f };
		rim.m_width = 2.f;
		rim.m_snap = snap;
		auto ring = rim;
		ring.m_bounds = bounds(28, 4, 16, 12);
		s_image_desc icon{ assets.m_sheet, bounds(46, 4, edge, edge), {}, snap };
		icon.m_source = s_rectf::from_extent({ edge + gap, 0 }, { edge, edge });
		const s_fill_desc bar{ bounds(4, 20, 18, 6), { 1.f, 0.f, 1.f, 0.5f }, 0.4f, snap }, dot{ bounds(26, 18, 12, 12), { 0.f, 1.f, 1.f, 0.5f }, 0.f, snap };
		const s_line_desc stroke{ { at.m_x + 4, at.m_y + 36 }, { at.m_x + 60, at.m_y + 30 }, { 1.f, 1.f, 1.f, 0.9f }, 2.f, snap };
		const s_triangle_desc wedge{ { at.m_x + 44, at.m_y + 16 }, { at.m_x + 60, at.m_y + 18 }, { at.m_x + 50, at.m_y + 30 }, { 1.f, 0.5f, 0.f, 0.8f }, snap };
		const s_text_desc text{ L"Verdana", 12.f, { at.m_x + 8, at.m_y + 14 } };
		if constexpr (std::is_same_v<t_target, c_draw_batch>) {
			target.add_rounded_quad(plate);
			target.push_clip(bounds(2, 2, 58, 34));
			target.add_quad_outline(rim);
			target.add_circle_outline(ring);
			target.add_image(icon);
			target.add_quad(bar);
			target.add_circle(dot);
			target.add_line(stroke);
			target.add_triangle(wedge);
			target.add_text("Batch", text);
			target.pop_clip();
		} else {
			target.draw_rounded_quad_desc(plate);
			target.push_clip_rect_f(bounds(2, 2, 58, 34));
			target.draw_quad_outline_desc(rim);
			target.draw_circle_outline_desc(ring);
			target.draw_image_desc(icon);
			target.draw_quad_desc(bar);
			target.draw_circle_desc(dot);
			target.draw_line_desc(stroke);
			target.draw_triangle_desc(wedge);
			target.draw_text_desc("Batch", text);
			target.pop_clip_rect();
		}
	}

	using shooter = std::function<pixels(const painting&)>;

	void check_batches(c_renderer& renderer, const shooter& shot) {
		const auto assets = load_assets(renderer);
		c_draw_batch batch;
		paint_every_kind(batch, assets, {});
		for (const s_pointf at : { s_pointf(0, 0), s_pointf(23, 17), s_pointf(-12, 30) }) {
			const auto expected = shot([&](c_renderer& r) { paint_every_kind(r, assets, at); });
			compare("batch", shot([&](c_renderer& r) { r.draw_batch(batch, at); }), expected, 96, 64);
		}
		FGUI_CHECK(!batch.missing_items());
		// nothing shows through, and at half opacity something does
		FGUI_CHECK(shot([&](c_renderer& r) { r.draw_batch(batch, {}, 0.5f); }) != shot([&](c_renderer& r) { r.draw_batch(batch); }));
		renderer.unload_image(assets.m_sheet);
		renderer.unload_image(assets.m_icon);
	}

	void check_parts(c_renderer& renderer, const shooter& shot) {
		const auto assets = load_assets(renderer);
		const auto black = [](c_renderer& r) { r.draw_quad({ 0, 0 }, { 96, 64 }, { 0, 0, 0, 1 }); };
		for (const bool mirrored : { false, true }) {
			for (const float size : { 1.f, 1.5f, 3.3f, 0.4f }) {
				for (const float shift : { 0.f, 0.3f, 0.5f }) {
					auto where = s_rectf::from_extent({ 10 + shift, 10 + shift }, { edge * size, edge * size });
					if (mirrored)
						std::swap(where.m_left, where.m_right);
					s_image_desc part{ assets.m_sheet, where }, alone{ assets.m_icon, where };
					part.m_source = s_rectf::from_extent({ edge + gap, 0 }, { edge, edge });
					const auto got = shot([&](c_renderer& r) {
						black(r);
						r.draw_image_desc(part);
					});
					for (const auto& pixel : got)
						FGUI_CHECK(!pixel[1]); // nothing of the green neighbours
					FGUI_CHECK(got[size_t(12) * 96 + 12] != rgba({ 0, 0, 0, 255 }));
					if (gap && (size != 1.f || shift != 0.f))
						continue; // its edges mix with the gap
					const auto expected = shot([&](c_renderer& r) {
						black(r);
						r.draw_image_desc(alone);
					});
					int worst = 0;
					for (size_t i = 0; i < got.size(); ++i)
						for (size_t c = 0; c < 4; ++c)
							worst = (std::max)(worst, std::abs(got[i][c] - expected[i][c]));
					std::printf("size %g, shift %g: at most %d beside a separate image\n", size, shift, worst);
					FGUI_CHECK(worst <= 1);
				}
			}
		}
		renderer.unload_image(assets.m_sheet);
		renderer.unload_image(assets.m_icon);
	}

	void check_nine(c_renderer& renderer, const shooter& shot) {
		constexpr rgba tiles[3][3]{
			{ red, green, blue }, { yellow, white, { 0, 255, 255, 255 } }, { { 255, 0, 255, 255 }, { 0, 0, 0, 255 }, { 128, 64, 32, 255 } }
		};
		pixels sheet(32 * 32);
		for (int y = 0; y < 20; ++y)
			for (int x = 0; x < 24; ++x)
				sheet[size_t(y + 6) * 32 + x + 4] = tiles[y < 4 ? 0 : y < 14 ? 1 : 2][x < 6 ? 0 : x < 16 ? 1 : 2];
		const auto image = renderer.load_image(sheet[0].data(), 32, 32);
		FGUI_CHECK(image);
		s_nine_slice_desc plain{ image, s_rectf::from_edges(2, 2, 26, 22), 6, 4, 8, 6 };
		plain.m_source = s_rectf::from_edges(4, 6, 28, 26);
		plain.m_snap = pixel_snap::nearest;
		auto large = plain, tiny = plain;
		large.m_source = s_rectf::from_edges(28, 6, 4, 26);
		large.m_bounds = s_rectf::from_edges(34, 32, 68, 2);
		tiny.m_bounds = s_rectf::from_edges(12, 40, 5, 35);
		const auto clip = s_rectf::from_edges(36, 0, 68, 31);
		const auto immediate = shot([&](c_renderer& r) {
			r.draw_nine_slice(plain);
			r.push_clip_rect_f(clip);
			r.draw_nine_slice(large);
			r.pop_clip_rect();
			r.draw_nine_slice(tiny);
		});
		FGUI_CHECK(immediate.size() == 96 * 64);
		for (int y = 0; y < 64; ++y) {
			for (int x = 0; x < 96; ++x) {
				rgba expected = background;
				if (x >= 2 && x < 26 && y >= 2 && y < 22) {
					expected = tiles[y < 6 ? 0 : y < 16 ? 1 : 2][x < 8 ? 0 : x < 18 ? 1 : 2];
				} else if (x >= 36 && x < 68 && y >= 2 && y < 31) {
					// the doubled centre samples its neighbours at its first and last pixel
					if (x == 42 || x == 61 || y == 8 || y == 27)
						continue;
					expected = tiles[y < 8 ? 2 : y < 28 ? 1 : 0][x < 42 ? 2 : x < 62 ? 1 : 0];
				} else if (x >= 5 && x < 12 && y >= 35 && y < 40) {
					expected = tiles[y < 38 ? 2 : 0][x < 9 ? 2 : 0];
				}
				const auto& got = immediate[size_t(y) * 96 + x];
				if (got != expected)
					std::printf("nine-slice (%d,%d): got [%d,%d,%d,%d], expected [%d,%d,%d,%d]\n", x, y,
						got[0], got[1], got[2], got[3], expected[0], expected[1], expected[2], expected[3]);
				FGUI_CHECK(got == expected);
			}
		}
		c_draw_batch batch;
		batch.add_nine_slice(plain);
		batch.push_clip(clip);
		batch.add_nine_slice(large);
		batch.pop_clip();
		batch.add_nine_slice(tiny);
		compare("nine-slice", shot([&](c_renderer& r) { r.draw_batch(batch); }), immediate, 96, 64);
		FGUI_CHECK(!batch.missing_items());
		renderer.unload_image(image);
	}

	template <typename t_shot>
	void check_hosted_mode(c_context& context, const t_shot& shot) {
		FGUI_CHECK(get_render_mode(context) == render_mode::hosted && get_render_mode() == render_mode::none);
		FGUI_CHECK(context.get_renderer() && !context.get_window());
		auto& renderer = *context.get_renderer();
		const auto assets = pixel_scene::load_scene(renderer);
		const auto immediate = shot(assets, false);
		const auto mixed = shot(assets, true);
		pixel_scene::check_mode_pair(immediate, mixed, pixel_scene::host);
		renderer.unload_image(assets.m_green);
		renderer.unload_image(assets.m_yellow);
		renderer.unload_font(assets.m_font);
	}

	void run_dx11(void (*check)(c_renderer&, const shooter&)) {
		c_dx11_host host;
		const auto target = host.make_target(96, 64);
		c_context context;
		FGUI_CHECK(initialize_hosted(context, host.config()));
		check(*context.get_renderer(), [&](const painting& paint) {
			host.clear(target, background);
			FGUI_CHECK(begin_frame_hosted(context, target.frame()));
			paint(*context.get_renderer());
			FGUI_CHECK(end_frame_hosted(context));
			host.check_messages();
			return host.read(target);
		});
		FGUI_CHECK(shutdown_hosted(context));
		host.finish();
	}

	void run_dx12(void (*check)(c_renderer&, const shooter&)) {
		c_dx12_host host;
		const auto target = host.make_target();
		c_dx12_ui ui(host);
		ui.start();
		ui.loose();
		check(ui.renderer(), [&](const painting& paint) { return host.read(show(host, ui, target, [&] { paint(ui.renderer()); })); });
		ui.shutdown();
		finish(host);
	}
}

FGUI_TEST(draw_batch_pixels_dx11) {
	if (owned_worker("draw_batch_pixels_dx11"))
		run_dx11(check_batches);
}
FGUI_DX12_TEST(draw_batch_pixels_dx12) { run_dx12(check_batches); }

FGUI_TEST(draw_batch_pixels_nine_dx11) {
	if (!owned_worker("draw_batch_pixels_nine_dx11"))
		return;
	run_dx11(check_nine);
	std::puts("nine-slice hosted dx11 ok");
}

FGUI_DX12_TEST(draw_batch_pixels_nine_dx12) {
	c_dx12_host host;
	const auto target = host.make_target();
	c_dx12_ui ui(host);
	ui.start();
	ui.loose();
	check_nine(ui.renderer(), [&](const painting& paint) {
		auto recording = host.record();
		host.clear(recording, target, background);
		FGUI_CHECK(ui.begin(recording, target));
		paint(ui.renderer());
		const auto result = ui.end();
		FGUI_CHECK(result && result.m_uploads == (ui.frame() ? 0u : 1u) && !result.m_missing_draws && !result.m_dropped_instances);
		host.capture(recording, target);
		UINT64 value = 0;
		try {
			value = host.submit(recording);
			FGUI_CHECK(value && value != UINT64_MAX && !host.lost());
			host.wait(value);
			const c_host_scope scope;
			FGUI_CHECK(host.fence()->GetCompletedValue() == value && host.device()->GetDeviceRemovedReason() == S_OK);
		} catch (...) {
			// the recording must outlive unproven work
			std::fprintf(stderr, "hosted DX12 submission completion unproven\n");
			std::fflush(stderr);
			std::_Exit(1);
		}
		FGUI_CHECK(ui.submitted(ui.frame(), value));
		host.check();
		return host.read(recording);
	});
	FGUI_CHECK(ui.shutdown());
	finish(host);
	std::puts("nine-slice hosted dx12 ok");
}

FGUI_TEST(image_part_pixels_dx11) {
	if (owned_worker("image_part_pixels_dx11"))
		run_dx11(check_parts);
}
FGUI_DX12_TEST(image_part_pixels_dx12) { run_dx12(check_parts); }

FGUI_TEST(hosted_mode_dx11) {
	if (!owned_worker("hosted_mode_dx11"))
		return;
	c_dx11_host host;
	const auto target = host.make_target(96, 64);
	c_context context;
	FGUI_CHECK(initialize_hosted(context, host.config()));
	check_hosted_mode(context, [&](const pixel_scene::s_assets& assets, bool mixed) {
		host.clear(target, pixel_scene::host);
		FGUI_CHECK(begin_frame_hosted(context, target.frame()));
		pixel_scene::draw_mode(*context.get_renderer(), assets, mixed);
		const auto result = end_frame_hosted(context);
		FGUI_CHECK(result && !result.m_ticket && !result.m_uploads && !result.m_missing_draws && !result.m_dropped_instances);
		host.check_messages();
		return host.read(target);
	});
	FGUI_CHECK(shutdown_hosted(context));
	FGUI_CHECK(get_render_mode(context) == render_mode::none);
	host.finish();
	std::puts("mode hosted dx11 ok");
}

FGUI_DX12_TEST(hosted_mode_dx12) {
	c_dx12_host host;
	const auto target = host.make_target();
	for (const auto pass : { hosted_pass::none, hosted_pass::native }) {
		// start cold for each pass so the native prepass has real uploads
		c_dx12_ui ui(host);
		ui.start();
		ui.loose();
		check_hosted_mode(ui.context(), [&](const pixel_scene::s_assets& assets, bool mixed) {
			auto recording = host.record();
			host.clear(recording, target, pixel_scene::host);
			FGUI_CHECK(ui.begin(recording, target, pass));
			pixel_scene::draw_mode(ui.renderer(), assets, mixed);
			const auto uploads = mixed ? 0u : 3u; // two images and the atlas
			if (pass == hosted_pass::native) {
				FGUI_CHECK(ui.uploads(recording).m_uploads == uploads);
				host.begin_pass(recording, target);
			}
			const auto result = ui.end();
			if (pass == hosted_pass::native)
				host.end_pass(recording);
			FGUI_CHECK(result && result.m_uploads == uploads && !result.m_missing_draws && !result.m_dropped_instances);
			host.capture(recording, target);
			UINT64 value = 0;
			try {
				value = host.submit(recording);
				FGUI_CHECK(value && value != UINT64_MAX);
				host.wait(value);
				const c_host_scope scope;
				const auto completed = host.fence()->GetCompletedValue();
				FGUI_CHECK(completed != UINT64_MAX && completed >= value);
				FGUI_CHECK(host.device()->GetDeviceRemovedReason() == S_OK);
			} catch (...) {
				// unwinding would release the recording without proof of completion
				std::fprintf(stderr, "hosted DX12 submission completion unproven\n");
				std::fflush(stderr);
				std::_Exit(1);
			}
			FGUI_CHECK(ui.submitted(ui.frame(), value));
			host.check();
			return host.read(recording);
		});
		FGUI_CHECK(ui.shutdown());
		FGUI_CHECK(get_render_mode(ui.context()) == render_mode::none);
	}
	finish(host);
	std::puts("mode hosted dx12 none ok");
	std::puts("mode hosted dx12 native ok");
}

// the first use of an image and a font is inside of a batch, and the host has them copied before its pass
FGUI_DX12_TEST(draw_batch_uploads_dx12) {
	c_dx12_host host;
	const auto target = host.make_target();
	c_dx12_ui ui(host);
	ui.start();
	ui.loose();
	auto& renderer = ui.renderer();
	const auto assets = load_assets(renderer, false); // even an undrawn icon would be uploaded
	c_draw_batch batch;
	paint_every_kind(batch, assets, {});
	auto recording = host.record();
	host.clear(recording, target, background);
	ui.begin(recording, target, hosted_pass::native);
	renderer.draw_batch(batch);
	const auto uploads = ui.uploads(recording).m_uploads;
	const auto missing_items = batch.missing_items();
	if (uploads != 2 || missing_items != 0)
		std::printf("uploads: %u, expected 2; missing items: %u, expected 0\n", uploads, missing_items);
	FGUI_CHECK(uploads == 2); // the sheet and the atlas
	FGUI_CHECK(missing_items == 0);
	host.begin_pass(recording, target);
	FGUI_CHECK(!ui.end().m_missing_draws);
	host.end_pass(recording);
	host.capture(recording, target);
	const auto value = host.submit(recording);
	host.wait(value);
	ui.submitted(ui.frame(), value);
	const auto got = host.read(recording);
	compare("uploads", got, host.read(show(host, ui, target, [&] { paint_every_kind(renderer, assets, {}); })), 96, 64);
	renderer.unload_image(assets.m_sheet);
	ui.shutdown();
	finish(host);
}
