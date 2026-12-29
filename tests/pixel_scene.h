#pragma once
#include "gpu_fixture.h"
#include "test.h"
#include <flashgui.h>
#include <flashgui/path.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string_view>

namespace fgui::tests::pixel_scene {
	inline constexpr rgba host{ 0, 81, 0, 156 };
	inline constexpr rgba white{ 255, 255, 255, 255 };
	inline const DirectX::XMFLOAT4 opaque{ 1, 1, 1, 1 };

	inline void compare(const char* label, const pixels& actual, const pixels& expected, UINT width, UINT height) {
		FGUI_CHECK(actual.size() == size_t(width) * height && actual.size() == expected.size());
		size_t changed = 0, channels = 0;
		int maximum = 0;
		for (size_t i = 0; i < actual.size(); ++i) {
			const auto& a = actual[i];
			const auto& b = expected[i];
			if (a == b)
				continue;
			if (!changed)
				std::printf("%s (%zu,%zu): got [%d,%d,%d,%d] expected [%d,%d,%d,%d]\n", label,
					i % width, i / width, a[0], a[1], a[2], a[3], b[0], b[1], b[2], b[3]);
			++changed;
			for (size_t c = 0; c < a.size(); ++c) {
				channels += a[c] != b[c];
				maximum = std::max(maximum, std::abs(a[c] - b[c]));
			}
		}
		if (changed || std::string_view(label) == "parity")
			std::printf("%s %ux%u: changed pixels=%zu channels=%zu max_error=%d\n", label, width, height, changed, channels, maximum);
		FGUI_CHECK(changed == 0);
	}

	inline constexpr rgba transparent{};
	inline constexpr rgba black{ 0, 0, 0, 255 };

	inline void check_scene(const pixels& frame, const rgba& background) {
		FGUI_CHECK(frame.size() == 96 * 64);
		FGUI_CHECK(background == host || background == transparent || background == black);
		// each successive 16px draw overlaps the preceding one by 8px
		constexpr rgba external[] = {
			{ 72, 54, 0, 189 }, { 48, 108, 0, 211 }, { 0, 84, 72, 211 },
			{ 255, 255, 0, 255 }, { 170, 242, 0, 255 }, { 0, 126, 0, 189 }
		};
		constexpr rgba cleared[] = {
			{ 72, 0, 0, 85 }, { 48, 72, 0, 142 }, { 0, 48, 72, 142 },
			{ 255, 255, 0, 255 }, { 170, 242, 0, 255 }, { 0, 72, 0, 85 }
		};
		constexpr rgba backed[] = {
			{ 72, 0, 0, 255 }, { 48, 72, 0, 255 }, { 0, 48, 72, 255 },
			{ 255, 255, 0, 255 }, { 170, 242, 0, 255 }, { 0, 72, 0, 255 }
		};
		const auto& stripes = background == host ? external : background == transparent ? cleared : backed;
		pixels expected(96 * 64, background);
		for (int y = 0; y < 16; ++y)
			for (int x = 0; x < 48; ++x)
				expected[y * 96 + x] = stripes[x / 8];
		for (int y = 4; y < 20; ++y) {
			for (int x = 56; x < 60; ++x)
				expected[y * 96 + x] = white;
			if (y < 16)
				for (int x = 60; x < 80; ++x)
					expected[y * 96 + x] = { 0, 255, 255, 255 };
		}

		// DirectWrite coverage can depend on the installed font version
		int solid = 0, fractional = 0, blank = 0;
		for (int y = 28; y < 60; ++y) {
			for (int x = 4; x < 36; ++x) {
				const auto& pixel = frame[y * 96 + x];
				if (pixel == background) {
					++blank;
					continue;
				}
				const int coverage = pixel[0];
				FGUI_CHECK(coverage > 0 && pixel[2] == coverage);
				if (background == host) {
					FGUI_CHECK(std::abs(pixel[1] - (coverage + (255 - coverage) * 81 / 255)) <= 1);
					FGUI_CHECK(std::abs(pixel[3] - (coverage + (255 - coverage) * 156 / 255)) <= 1);
				} else {
					FGUI_CHECK(pixel[1] == coverage && pixel[3] == (background == black ? 255 : coverage));
				}
				solid += pixel == white;
				fractional += coverage < 255;
				expected[y * 96 + x] = pixel;
			}
		}
		std::printf("Verdana H: solid=%d fractional=%d blank=%d\n", solid, fractional, blank);
		FGUI_CHECK(solid >= 16 && fractional > 0 && blank >= 600);
		compare("partial", frame, expected, 96, 64);
	}

	struct s_assets {
		image_handle m_green;
		image_handle m_yellow;
		font_handle m_font;
	};

	inline s_assets load_scene(c_renderer& renderer = *render) {
		const uint8_t green[] = { 0, 216, 0, 85 };
		const uint8_t yellow[] = { 255, 255, 0, 255 };
		const auto a = renderer.load_image(green, 1, 1);
		const auto b = renderer.load_image(yellow, 1, 1);
		const auto font = renderer.get_font(L"Verdana", 24);
		FGUI_CHECK(a && b && a != b && font);
		return { a, b, font };
	}

	inline void draw_scene(const s_assets& assets, c_renderer& renderer = *render) {
		const auto [a, b, font] = assets;
		renderer.draw_quad({ 0, 0 }, { 16, 16 }, { 216.f / 255, 0, 0, 1.f / 3 });
		renderer.draw_image(a, { 8, 0 }, { 16, 16 });
		renderer.draw_quad({ 16, 0 }, { 16, 16 }, { 0, 0, 216.f / 255, 1.f / 3 });
		renderer.draw_image(b, { 24, 0 }, { 16, 16 });
		renderer.draw_image(a, { 32, 0 }, { 16, 16 });
		renderer.push_clip_rect({ 56, 4 }, { 24, 16 });
		renderer.push_clip_rect({ 60, 0 }, { 24, 16 });
		renderer.draw_quad({ 0, 0 }, { 96, 64 }, { 0, 1, 1, 1 });
		renderer.pop_clip_rect();
		renderer.draw_quad({ 50, 0 }, { 10, 32 }, opaque);
		renderer.pop_clip_rect();
		renderer.draw_text("H", { 4, 28 }, font, opaque);
	}

	inline void draw_mode(c_renderer& renderer, const s_assets& assets, bool mixed) {
		const float scale = mixed ? 2.f : 1.f;
		FGUI_CHECK(renderer.dpi_scale() == scale);
		FGUI_CHECK(renderer.set_dpi_scale(mixed ? 1.f : 2.f)); // next frame only
		const s_pointf offset = mixed ? s_pointf{ 4, 2 } : s_pointf{};
		const auto point = [&](float x, float y) { return s_pointf{ x / scale - offset.m_x, y / scale - offset.m_y }; };
		const auto box = [&](float x, float y, float w, float h) { return s_rectf::from_extent(point(x, y), { w / scale, h / scale }); };
		s_image_desc tile{ assets.m_yellow, box(70, 38, 10, 4) };
		tile.m_rotation_radians = 0.6435011f; // cos = 4/5, sin = 3/5; no edge through a pixel centre

		// keep the centre rows of the circles and stop short of the triangle's diagonal edges
		const auto row = box(40, 32, 32, 1), ring_row = box(40, 52, 16, 1), band = box(72, 48, 24, 8);
		const s_fill_desc dot{ box(44, 28, 9, 9) };
		const s_triangle_desc wedge{ point(60, 24), point(80, 32), point(60, 40) };
		const s_line_desc line{ point(76.5f, 32.5f), point(87.5f, 32.5f), {}, 1 / scale };
		s_outline_desc ring;
		ring.m_bounds = box(44, 48, 9, 9);
		ring.m_width = 2 / scale;
		auto rim = ring;
		rim.m_bounds = box(60, 48, 9, 9);
		s_rounded_quad_desc plate;
		plate.m_bounds = box(74, 44, 18, 16);
		plate.m_radii = 4 / scale;
		plate.m_color = { 1, 0, 0 };
		plate.m_border_width = 2 / scale;
		plate.m_border_color = { 0, 0, 1 };

		s_path_mesh mesh;
		if (!mixed) {
			draw_scene(assets, renderer);
			FGUI_CHECK(fill_path({ { { 8, 20 }, { 24, 20 }, { 24, 24 }, { 8, 24 } } }, fill_rule::nonzero, mesh));
			FGUI_CHECK(renderer.draw_path(mesh, { 1, 0, 1 }));
			renderer.push_clip_rect_f(row);
			renderer.draw_circle_desc(dot);
			renderer.draw_triangle_desc(wedge);
			renderer.pop_clip_rect();
			renderer.draw_line_desc(line);
			renderer.push_clip_rect_f(ring_row);
			renderer.draw_circle_outline_desc(ring);
			renderer.pop_clip_rect();
			renderer.draw_quad_outline_desc(rim);
			renderer.push_clip_rect_f(band);
			renderer.draw_rounded_quad_desc(plate);
			renderer.pop_clip_rect();

			// four disjoint strips around the hole, already clipped in device pixels
			const DirectX::XMFLOAT4 red{ 216.f / 255, 0, 0, 1.f / 3 };
			renderer.draw_image(assets.m_green, { 44, 36 }, { 4, 8 });
			renderer.draw_quad({ 44, 36 }, { 20, 2 }, red);
			renderer.draw_quad({ 44, 38 }, { 4, 4 }, red);
			renderer.draw_quad({ 56, 38 }, { 8, 4 }, red);
			renderer.draw_quad({ 44, 42 }, { 20, 2 }, red);
			renderer.draw_image(assets.m_green, { 56, 36 }, { 4, 8 });
			renderer.draw_quad({ 62, 36 }, { 10, 8 }, { 0, 0, 216.f / 255, 1.f / 3 });
			renderer.draw_image_desc(tile);
			return;
		}

		// blue must land over the first green image even though its layer is issued first
		c_draw_batch batch;
		batch.add_quad({ box(16, 0, 16, 16), s_color::from_rgba8(0, 0, 216, 85) });
		batch.add_image({ assets.m_yellow, box(24, 0, 16, 16) });
		batch.add_image({ assets.m_green, box(32, 0, 16, 16) });
		batch.add_text("H", { L"Verdana", 24 / scale, point(4, 28) });
		batch.add_quad({ box(8, 20, 16, 4), { 1, 0, 1 } });
		batch.add_image(tile);
		batch.push_clip(row);
		batch.add_circle(dot);
		batch.add_triangle(wedge);
		batch.pop_clip();
		batch.add_line(line);
		batch.push_clip(ring_row);
		batch.add_circle_outline(ring);
		batch.pop_clip();
		batch.add_quad_outline(rim);
		batch.push_clip(band);
		batch.add_rounded_quad(plate);
		batch.pop_clip();
		renderer.begin_layer(2);
		FGUI_CHECK(fill_path({ { { 0, 0 }, { 4, 0 }, { 4, 5 }, { 0, 5 } } }, fill_rule::nonzero, mesh));
		FGUI_CHECK(renderer.push_local_transform(s_affine2d::translation(31, 18)));
		FGUI_CHECK(renderer.push_local_transform({ 0, 1, 0, 1, 0, 0 }));
		FGUI_CHECK(renderer.draw_local_path(mesh, s_color::from_rgba8(0, 0, 216, 85)));
		renderer.pop_local_transform();
		renderer.pop_local_transform();
		renderer.draw_batch(batch, offset);
		renderer.end_layer();
		FGUI_CHECK(batch.missing_items() == 0);

		renderer.begin_layer(1);
		renderer.draw_quad({ 0, 0 }, { 16, 16 }, { 216.f / 255, 0, 0, 1.f / 3 });
		renderer.draw_image(assets.m_green, { 8, 0 }, { 16, 16 });
		renderer.push_clip_rect({ 56, 4 }, { 24, 16 });
		renderer.push_clip_rect({ 60, 0 }, { 24, 16 });
		renderer.draw_quad({ 0, 0 }, { 96, 64 }, { 0, 1, 1, 1 });
		renderer.pop_clip_rect();
		renderer.draw_quad({ 50, 0 }, { 10, 32 }, opaque);
		renderer.pop_clip_rect();

		FGUI_CHECK(fill_path({
			{ { 42, 34 }, { 66, 34 }, { 66, 46 }, { 42, 46 } },
			{ { 48, 38 }, { 56, 38 }, { 56, 42 }, { 48, 42 } }
		}, fill_rule::even_odd, mesh));
		renderer.push_clip_rect({ 44, 34 }, { 24, 10 });
		renderer.push_clip_rect({ 40, 36 }, { 24, 10 });
		renderer.draw_image(assets.m_green, { 44, 36 }, { 4, 8 });
		FGUI_CHECK(renderer.push_local_transform(s_affine2d::translation(3, 2)));
		FGUI_CHECK(renderer.draw_path(mesh, s_color::from_rgba8(216, 0, 0, 85)));
		renderer.pop_local_transform();
		renderer.draw_image(assets.m_green, { 56, 36 }, { 4, 8 });
		renderer.pop_clip_rect();
		renderer.pop_clip_rect();
		renderer.end_layer();
	}

	inline void check_mode(const pixels& frame, const rgba& background) {
		FGUI_CHECK(frame.size() == 96 * 64);
		FGUI_CHECK(background == transparent || background == host);
		pixels scene = frame;
		// remove only verified ink; check_scene still checks every gap and outline interior
		const auto span = [&](int y, int left, int right, const rgba& color) {
			for (int x = left; x < right; ++x) {
				auto& pixel = scene[y * 96 + x];
				if (pixel != color)
					std::printf("mode (%d,%d): got [%d,%d,%d,%d] expected [%d,%d,%d,%d]\n", x, y,
						pixel[0], pixel[1], pixel[2], pixel[3], color[0], color[1], color[2], color[3]);
				FGUI_CHECK(pixel == color);
				pixel = background;
			}
		};
		for (int y = 20; y < 24; ++y)
			span(y, 8, 24, { 255, 0, 255, 255 });

		const bool external = background == host;
		const rgba red = external ? rgba{ 72, 54, 0, 189 } : rgba{ 72, 0, 0, 85 };
		const rgba blue = external ? rgba{ 0, 54, 72, 189 } : rgba{ 0, 0, 72, 85 };
		constexpr int left[] = { 71, 71, 70, 71, 72, 74, 75, 76 };
		constexpr int right[] = { 74, 75, 76, 78, 79, 80, 79, 79 };
		for (int y = 36; y < 44; ++y) {
			span(y, 44, 48, external ? rgba{ 72, 84, 0, 211 } : rgba{ 72, 48, 0, 142 });
			span(y, 48, 56, y >= 38 && y < 42 ? background : red);
			span(y, 56, 60, external ? rgba{ 48, 108, 0, 211 } : rgba{ 48, 72, 0, 142 });
			span(y, 60, 62, red);
			span(y, 62, 64, external ? rgba{ 48, 36, 72, 211 } : rgba{ 48, 0, 72, 142 });
			span(y, 64, std::min(72, left[y - 36]), blue);
			span(y, left[y - 36], right[y - 36], { 255, 255, 0, 255 });
		}
		span(32, 44, 53, white);
		span(32, 60, 72, white);
		span(32, 76, 88, white);
		span(52, 44, 46, white);
		span(52, 51, 53, white);
		for (int y = 48; y < 57; ++y) {
			if (y < 50 || y >= 55) {
				span(y, 60, 69, white);
			} else {
				span(y, 60, 62, white);
				span(y, 67, 69, white);
			}
		}
		for (int y = 48; y < 56; ++y) {
			span(y, 74, 76, { 0, 0, 255, 255 });
			span(y, 76, 90, { 255, 0, 0, 255 });
			span(y, 90, 92, { 0, 0, 255, 255 });
		}
		check_scene(scene, background);
	}

	inline void check_mode_pair(const pixels& immediate, const pixels& mixed, const rgba& background) {
		check_mode(immediate, background);
		check_mode(mixed, background);
		compare("modes", mixed, immediate, 96, 64);
	}
}
