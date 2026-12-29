#include "hosted_dx12_cases.h"
#include "../flashgui/shaders/dx11_shaders.h"
#include <d3dcompiler.h>
#include <flashgui/effects.h>
#include <array>
#include <cmath>
#include <cstring>
#include <functional>
#include <limits>
#include <string>

namespace {
	using namespace fgui;
	using namespace fgui::tests;
	using namespace fgui::tests::pixel_scene;

	constexpr int target_width = 96, target_height = 64;
	// a distance ramp is not the exact area under an arc
	constexpr double arc_tolerance = 0.07;

	using channels = std::array<double, 4>;

	channels premultiply(const s_color& color) {
		return { double(color.m_r) * color.m_a, double(color.m_g) * color.m_a, double(color.m_b) * color.m_a, color.m_a };
	}

	// target pixels, radii clockwise from the top left and already fitting
	struct s_reference {
		double m_left, m_top, m_right, m_bottom;
		std::array<double, 4> m_radii;
		double m_border = 0;

		bool contains(double x, double y, double inset) const {
			const double l = m_left + inset, t = m_top + inset, r = m_right - inset, b = m_bottom - inset;
			if (x < l || x >= r || y < t || y >= b)
				return false;

			const double dx[] = { x - l, r - x, r - x, x - l };
			const double dy[] = { y - t, y - t, b - y, b - y };
			for (int i = 0; i < 4; ++i) {
				const double radius = std::max(m_radii[i] - inset, 0.);
				if (dx[i] < radius && dy[i] < radius && std::hypot(radius - dx[i], radius - dy[i]) > radius)
					return false;
			}
			return true;
		}

		double area(int x, int y, double inset) const {
			constexpr int steps = 32;
			int hits = 0;
			for (int j = 0; j < steps; ++j)
				for (int i = 0; i < steps; ++i)
					hits += contains(x + (i + 0.5) / steps, y + (j + 0.5) / steps, inset);
			return double(hits) / (steps * steps);
		}

		bool curved(int x, int y) const {
			const double dx[] = { x - m_left, m_right - x - 1, m_right - x - 1, x - m_left };
			const double dy[] = { y - m_top, y - m_top, m_bottom - y - 1, m_bottom - y - 1 };
			for (int i = 0; i < 4; ++i)
				if (dx[i] < m_radii[i] && dy[i] < m_radii[i])
					return true;
			return false;
		}
	};

	rgba texel(const s_effect_image& image, uint32_t x, uint32_t y) {
		FGUI_CHECK(x < image.m_width && y < image.m_height);
		FGUI_CHECK(image.m_pixels.size() == size_t(image.m_width) * image.m_height * 4);
		const auto p = image.m_pixels.data() + (size_t(y) * image.m_width + x) * 4;
		return { p[0], p[1], p[2], p[3] };
	}

	FGUI_TEST(effect_gradients) {
		const std::vector<s_gradient_stop> stops{
			{ 0, { 1, 0, 0, .25f } }, { .5f, { 0, 0, 1, .75f } },
			{ .5f, { 0, 1, 0 } }, { 1, { 1, 0, 1, 0 } }
		};
		s_effect_image image;
		FGUI_CHECK(linear_gradient(5, 2, { .5f, .5f }, { 4.5f, .5f }, stops, image));
		FGUI_CHECK((texel(image, 0, 0) == rgba{ 255, 0, 0, 64 }));
		FGUI_CHECK((texel(image, 1, 1) == rgba{ 64, 0, 191, 128 }));
		FGUI_CHECK((texel(image, 2, 1) == rgba{ 0, 255, 0, 255 }));
		FGUI_CHECK((texel(image, 3, 0) == rgba{ 0, 255, 0, 128 }));
		FGUI_CHECK(texel(image, 4, 0) == transparent);
		FGUI_CHECK(linear_gradient(4, 4, { 2.5f, 2.5f }, { .5f, .5f }, stops, image));
		FGUI_CHECK((texel(image, 2, 1) == rgba{ 64, 0, 191, 128 }));
		FGUI_CHECK((texel(image, 3, 3) == rgba{ 255, 0, 0, 64 }));
		FGUI_CHECK(radial_gradient(9, 9, { 4.5f, 4.5f }, 4, stops, image));
		FGUI_CHECK((texel(image, 4, 4) == rgba{ 255, 0, 0, 64 }));
		FGUI_CHECK((texel(image, 4, 2) == rgba{ 0, 255, 0, 255 }));
		FGUI_CHECK((texel(image, 7, 4) == rgba{ 0, 255, 0, 128 }));
		FGUI_CHECK(texel(image, 0, 0) == transparent);
	}

	FGUI_TEST(effect_blur) {
		s_effect_image image{ 3, 1, { 255, 0, 0, 255, 0, 255, 0, 0, 0, 0, 255, 128 }, 3, -2 };
		const auto before = image.m_pixels.data();
		FGUI_CHECK(blur_image(image, 0, image));
		FGUI_CHECK(before == image.m_pixels.data() && (texel(image, 1, 0) == rgba{ 0, 255, 0, 0 }));
		FGUI_CHECK(blur_image(image, 1, image));
		FGUI_CHECK(image.m_width == 5 && image.m_height == 3 && image.m_origin_x == 2 && image.m_origin_y == -3);
		FGUI_CHECK((texel(image, 0, 0) == rgba{ 255, 0, 0, 16 }));
		FGUI_CHECK((texel(image, 1, 1) == rgba{ 255, 0, 0, 64 }));
		FGUI_CHECK((texel(image, 2, 1) == rgba{ 170, 0, 85, 48 }));
		FGUI_CHECK((texel(image, 4, 2) == rgba{ 0, 0, 255, 8 }));

		// equal weights, with an exact half-step in both color and alpha
		image = { 1, 3, { 255, 0, 0, 254, 0, 255, 0, 0, 0, 0, 255, 254 } };
		FGUI_CHECK(blur_image(image, 1, image));
		FGUI_CHECK((texel(image, 1, 2) == rgba{ 128, 0, 128, 64 }));
		FGUI_CHECK((texel(image, 1, 4) == rgba{ 0, 0, 255, 32 }));

		constexpr auto r = s_effect_image::max_radius, side = 2 * r + 1;
		image = { side, side, std::vector<uint8_t>(side * side * 4, 255) };
		FGUI_CHECK(blur_image(image, r, image));
		FGUI_CHECK(texel(image, 2 * r, 2 * r) == fgui::tests::pixel_scene::white && texel(image, 0, 0) == transparent);
	}

	FGUI_TEST(effect_shadow) {
		const s_effect_image source{ 1, 1, { 255, 0, 0, 128 }, 5, -7 };
		s_effect_image image;
		FGUI_CHECK(drop_shadow(source, 1, -2, 2, { 0, 1, 0, .5f }, image));
		FGUI_CHECK(image.m_width == 4 && image.m_height == 4 && image.m_origin_x == 2 && image.m_origin_y == -7);
		FGUI_CHECK((texel(image, 3, 0) == rgba{ 255, 0, 0, 128 }));
		FGUI_CHECK((texel(image, 1, 2) == rgba{ 0, 255, 0, 16 }));
		FGUI_CHECK((texel(image, 0, 3) == rgba{ 0, 255, 0, 4 }));
		FGUI_CHECK(texel(image, 3, 3) == transparent);
		FGUI_CHECK(drop_shadow(source, 0, 0, 0, { 0, 0, 1 }, image));
		FGUI_CHECK((texel(image, 0, 0) == rgba{ 170, 0, 85, 192 }));
		FGUI_CHECK(drop_shadow(source, 8, 9, -4, { 0, 1, 1, 0 }, image));
		FGUI_CHECK(image.m_pixels == source.m_pixels && image.m_origin_x == 5 && image.m_origin_y == -7);
	}

	FGUI_TEST(effect_masks) {
		s_effect_image image{ 2, 2, { 1, 2, 3, 255, 4, 5, 6, 255, 7, 8, 9, 255, 10, 11, 12, 200 }, -1, 4 };
		s_effect_image mask{ 1, 2, { 255, 255, 255, 128, 0, 0, 0, 255 }, 0, 5 };
		FGUI_CHECK(mask_image(image, mask, image));
		FGUI_CHECK(image.m_origin_x == -1 && image.m_origin_y == 4);
		FGUI_CHECK(texel(image, 0, 0)[3] == 0 && texel(image, 1, 0)[3] == 0 && texel(image, 0, 1)[3] == 0);
		FGUI_CHECK((texel(image, 1, 1) == rgba{ 10, 11, 12, 100 }));
		FGUI_CHECK(mask_image(image, mask, mask));
		FGUI_CHECK((texel(mask, 1, 1) == rgba{ 10, 11, 12, 50 }));
		FGUI_CHECK(mask_image(mask, mask, mask));
		FGUI_CHECK((texel(mask, 1, 1) == rgba{ 10, 11, 12, 10 }));
	}

	FGUI_TEST(effect_bounds) {
		const auto nan = std::numeric_limits<float>::quiet_NaN();
		const s_effect_image source{ 1, 1, { 1, 2, 3, 4 }, 5, -7 };
		auto out = source;
		const std::vector<s_gradient_stop> stops{ { 0, {} }, { 1, {} } };
		FGUI_CHECK(!linear_gradient(0, 1, {}, { 1, 0 }, stops, out));
		FGUI_CHECK(!linear_gradient(1, 1, {}, {}, stops, out));
		FGUI_CHECK(!linear_gradient(1, 1, {}, { nan, 1 }, stops, out));
		FGUI_CHECK(!radial_gradient(1, 1, {}, 0, stops, out));
		FGUI_CHECK(!radial_gradient(1, 1, {}, 1, {}, out));
		FGUI_CHECK(!radial_gradient(UINT32_MAX, UINT32_MAX, {}, 1, stops, out));
		FGUI_CHECK(!radial_gradient(1, 1, {}, 1, { stops[1], stops[0] }, out));
		FGUI_CHECK(!radial_gradient(1, 1, {}, 1, { stops[0], { nan, {} } }, out));
		FGUI_CHECK(!radial_gradient(1, 1, {}, 1, { stops[0], { 1, { 0, 2, 1 } } }, out));
		FGUI_CHECK(!radial_gradient(1, 1, {}, 1, std::vector<s_gradient_stop>(257), out));
		FGUI_CHECK(!radial_gradient(4096, 1025, {}, 1, stops, out));
		FGUI_CHECK(!blur_image(source, 129, out));
		FGUI_CHECK(!drop_shadow(source, 1, INT32_MIN, INT32_MAX, {}, out));
		FGUI_CHECK(!drop_shadow(source, 0, 2048, -2048, {}, out));
		FGUI_CHECK(!drop_shadow(source, 1, 0, 0, { 0, 0, 0, nan }, out));
		auto bad = source;
		bad.m_origin_x = INT32_MIN;
		FGUI_CHECK(!blur_image(bad, 1, out));
		bad.m_origin_x = INT32_MAX;
		FGUI_CHECK(!mask_image(source, bad, out));
		bad = source;
		bad.m_pixels.pop_back();
		FGUI_CHECK(!mask_image(source, bad, out) && !blur_image(bad, 0, out));
		FGUI_CHECK(out.m_pixels == source.m_pixels && out.m_width == 1 && out.m_height == 1);
		FGUI_CHECK(out.m_origin_x == 5 && out.m_origin_y == -7);
	}

	// draws into a texture of the application, so these cases need neither a window nor Present
	class c_stage {
	public:
		virtual ~c_stage() = default;
		virtual c_renderer& renderer() const = 0;
		virtual void finish() = 0;

		pixels draw(const std::function<void()>& record, uint64_t instances = 1) {
			auto frame = show(record);
			FGUI_CHECK(renderer().get_frame_stats(m_stats) && m_stats.m_instances == instances);
			m_frames.push_back(frame);
			return frame;
		}

		pixels draw(const s_rounded_quad_desc& desc) {
			return draw([&] { renderer().draw_rounded_quad_desc(desc); });
		}

		// straight parts have to be exact up to rounding, only arcs get a tolerance
		pixels verify(const char* label, const s_rounded_quad_desc& desc, const s_reference& shape) {
			const auto frame = draw(desc);
			const auto top = premultiply(desc.m_color), bottom = premultiply(desc.m_bottom_color.value_or(desc.m_color));
			const auto rim = premultiply(desc.m_border_color);
			double straight = 0, arc = 0;
			for (int y = 0; y < target_height; ++y) {
				const double t = std::clamp((y + 0.5 - shape.m_top) / (shape.m_bottom - shape.m_top), 0., 1.);
				for (int x = 0; x < target_width; ++x) {
					const bool near_box = x + 1 > shape.m_left && x < shape.m_right && y + 1 > shape.m_top && y < shape.m_bottom;
					const double outer = near_box ? shape.area(x, y, 0) : 0;
					const double inner = near_box ? shape.area(x, y, shape.m_border) : 0;
					channels color{};
					for (int c = 0; c < 4; ++c)
						color[c] = (top[c] + (bottom[c] - top[c]) * t) * inner + rim[c] * (outer - inner);
					double error = 0;
					for (int c = 0; c < 4; ++c)
						error = std::max(error, std::abs(frame[y * target_width + x][c] - 255 * color[c] - host[c] * (1 - color[3])));
					double& worst = near_box && shape.curved(x, y) ? arc : straight;
					if (error > worst)
						worst = error;
				}
			}
			std::printf("%s: worst error straight=%.2f arc=%.2f of 255\n", label, straight, arc);
			FGUI_CHECK(straight <= 1 && arc <= arc_tolerance * 255);
			return frame;
		}

		s_frame_stats m_stats;
		std::vector<pixels> m_frames;

	protected:
		virtual pixels show(const std::function<void()>& record) = 0;
	};

	class c_dx11_stage : public c_stage {
	public:
		c_dx11_stage() : m_target(m_host.make_target(target_width, target_height)) {
			FGUI_CHECK(initialize_hosted(m_context, m_host.config()));
			renderer().set_frame_stats(true);
		}

		c_renderer& renderer() const override { return *m_context.get_renderer(); }

		void finish() override {
			FGUI_CHECK(shutdown_hosted(m_context));
			m_host.finish();
		}

	private:
		pixels show(const std::function<void()>& record) override {
			m_host.clear(m_target, host);
			FGUI_CHECK(begin_frame_hosted(m_context, m_target.frame()));
			record();
			FGUI_CHECK(end_frame_hosted(m_context));
			m_host.check_messages();
			return m_host.read(m_target);
		}

		c_dx11_host m_host;
		s_host_target m_target;
		c_context m_context;
	};

	class c_dx12_stage : public c_stage {
	public:
		c_dx12_stage() : m_target(m_host.make_target(target_width, target_height)), m_ui(m_host) {
			m_ui.start();
			m_ui.loose();
			renderer().set_frame_stats(true);
		}

		c_renderer& renderer() const override { return m_ui.renderer(); }

		void finish() override {
			m_ui.shutdown();
			fgui::tests::finish(m_host);
		}

	private:
		pixels show(const std::function<void()>& record) override { return m_host.read(fgui::tests::show(m_host, m_ui, m_target, record)); }

		c_dx12_host m_host;
		s_dx12_target m_target;
		c_dx12_ui m_ui;
	};

	const s_color red = s_color::from_rgba8(216, 24, 48);
	const s_color blue = s_color::from_rgba8(16, 40, 232);
	const s_color clear{ 0, 0, 0, 0 };

	s_rounded_quad_desc box(float left, float top, float right, float bottom, s_corner_radii radii, s_color color = {}) {
		s_rounded_quad_desc desc;
		desc.m_bounds = s_rectf::from_edges(left, top, right, bottom);
		desc.m_radii = radii;
		desc.m_color = color;
		return desc;
	}

	s_rounded_quad_desc bordered(s_rounded_quad_desc desc, float width, s_color color) {
		desc.m_border_width = width;
		desc.m_border_color = color;
		return desc;
	}

	rgba at(const pixels& frame, int x, int y) {
		return frame.at(size_t(y) * target_width + x);
	}

	int difference(const pixels& a, const pixels& b) {
		FGUI_CHECK(a.size() == b.size());
		int worst = 0;
		for (size_t i = 0; i < a.size(); ++i)
			for (int c = 0; c < 4; ++c)
				worst = std::max(worst, std::abs(a[i][c] - b[i][c]));
		return worst;
	}

	void corners(c_stage& stage) {
		const auto even = stage.verify("even corners", bordered(box(8, 8, 48, 32, 7, red), 2, blue), { 8, 8, 48, 32, { 7, 7, 7, 7 }, 2 });
		for (int y = 0; y < 24; ++y)
			for (int x = 0; x < 40; ++x)
				FGUI_CHECK(at(even, 8 + x, 8 + y) == at(even, 47 - x, 8 + y) && at(even, 8 + x, 8 + y) == at(even, 8 + x, 31 - y));

		stage.verify("small radius", box(8, 8, 24, 24, 3), { 8, 8, 24, 24, { 3, 3, 3, 3 } });
		stage.verify("mixed radii", bordered(box(8, 8, 60, 44, { 3, 9, 0, 14 }, red), 1, blue), { 8, 8, 60, 44, { 3, 9, 0, 14 }, 1 });
		// arcs past the middle, alone and overlapping the opposite one
		stage.verify("one long arc", box(8, 8, 38, 28, { 20, 0, 0, 0 }), { 8, 8, 38, 28, { 20, 0, 0, 0 } });
		stage.verify("leaf", bordered(box(8, 8, 38, 28, { 0, 20, 0, 20 }, red), 2, blue), { 8, 8, 38, 28, { 0, 20, 0, 20 }, 2 });

		// a quarter turn moves every corner to the next one
		auto turned = box(20, 8, 44, 48, { 3, 9, 0, 11 }, red);
		turned.m_rotation_radians = 1.5707963f;
		stage.verify("quarter turn", turned, { 12, 16, 52, 40, { 11, 3, 9, 0 } });
	}

	void fits(c_stage& stage) {
		const auto capsule = stage.verify("capsule", bordered(box(8, 8, 60, 28, 1000, red), 1, blue), { 8, 8, 60, 28, { 10, 10, 10, 10 }, 1 });
		FGUI_CHECK(difference(capsule, stage.draw(bordered(box(8, 8, 60, 28, 10, red), 1, blue))) == 0);
		// the top is 40 wide and wants 50 + 30, so every radius halves
		stage.verify("reduced together", box(8, 8, 48, 48, { 50, 30, 10, 20 }), { 8, 8, 48, 48, { 25, 15, 5, 10 } });
		stage.verify("reversed edges", box(48, 48, 8, 8, { 25, 15, 5, 10 }), { 8, 8, 48, 48, { 25, 15, 5, 10 } });

		const auto circle = stage.verify("circle", box(8, 8, 41, 41, (std::numeric_limits<float>::max)()), { 8, 8, 41, 41, { 16.5, 16.5, 16.5, 16.5 } });
		const auto old = stage.draw([&] { stage.renderer().draw_circle_desc({ s_rectf::from_edges(8, 8, 41, 41) }); });
		FGUI_CHECK(difference(circle, old) <= 1);
	}

	void borders(c_stage& stage) {
		const auto to_rgba = [](const s_color& c) {
			return rgba{ uint8_t(c.m_r * 255 + 0.5f), uint8_t(c.m_g * 255 + 0.5f), uint8_t(c.m_b * 255 + 0.5f), 255 };
		};
		for (int width : { 1, 2 }) {
			const auto frame = stage.verify(width == 1 ? "1 px border" : "2 px border",
				bordered(box(8, 8, 48, 32, 4, red), float(width), blue), { 8, 8, 48, 32, { 4, 4, 4, 4 }, double(width) });
			for (int i = 0; i < 4; ++i) {
				const auto expected = to_rgba(i < width ? blue : red);
				FGUI_CHECK(at(frame, 28, 8 + i) == expected && at(frame, 28, 31 - i) == expected);
				FGUI_CHECK(at(frame, 8 + i, 20) == expected && at(frame, 47 - i, 20) == expected);
			}
			FGUI_CHECK(at(frame, 28, 7) == host && at(frame, 28, 32) == host && at(frame, 7, 20) == host && at(frame, 48, 20) == host);
		}

		const auto ring = stage.verify("border only", bordered(box(8, 8, 48, 32, 6, clear), 2, blue), { 8, 8, 48, 32, { 6, 6, 6, 6 }, 2 });
		FGUI_CHECK(at(ring, 28, 20) == host && at(ring, 28, 9) == to_rgba(blue));
		stage.verify("wider than its radius", bordered(box(8, 8, 48, 32, 3, red), 5, blue), { 8, 8, 48, 32, { 3, 3, 3, 3 }, 5 });
		// 9 px wide, nothing of the fill is left
		const auto full = stage.verify("covered", bordered(box(8, 8, 17, 32, 4, red), 4.5f, blue), { 8, 8, 17, 32, { 4, 4, 4, 4 }, 4.5 });
		FGUI_CHECK(at(full, 12, 20) == to_rgba(blue));

		// a border of the fill's color must not show, at any coverage
		const s_color glass = s_color::from_rgba8(216, 120, 48, 85);
		const auto plain = stage.draw(box(8.25f, 8.5f, 47.5f, 31.75f, 6, glass));
		FGUI_CHECK(difference(plain, stage.draw(bordered(box(8.25f, 8.5f, 47.5f, 31.75f, 6, glass), 1.25f, glass))) <= 1);
	}

	void colors(c_stage& stage) {
		const auto glass = bordered(box(8, 8, 48, 32, 6, s_color::from_rgba8(216, 0, 0, 85)), 2, s_color::from_rgba8(0, 0, 216, 85));
		const auto frame = stage.verify("translucent", glass, { 8, 8, 48, 32, { 6, 6, 6, 6 }, 2 });
		// one blend each: the background keeps two thirds, no red below the border
		FGUI_CHECK((at(frame, 28, 20) == rgba{ 72, 54, 0, 189 } && at(frame, 28, 8) == rgba{ 0, 54, 72, 189 }));

		auto fade = box(8, 8, 48, 40, 5, red);
		fade.m_bottom_color = blue;
		const auto faded = stage.verify("fade", bordered(fade, 1, s_color::from_rgba8(250, 250, 250, 170)), { 8, 8, 48, 40, { 5, 5, 5, 5 }, 1 });
		FGUI_CHECK(at(faded, 28, 9)[0] > 200 && at(faded, 28, 38)[2] > 215);

		// a quarter turn makes it a sideways fade, the top color ends up on the right
		auto upright = bordered(box(20.25f, 7.75f, 60.25f, 47.75f, 0, red), 1, s_color::from_rgba8(250, 250, 250));
		upright.m_bottom_color = blue;
		upright.m_snap = pixel_snap::nearest;
		for (float radius : { 0.f, 5.f }) {
			upright.m_radii = radius;
			auto sideways = upright;
			sideways.m_rotation_radians = 1.5707963f;
			const auto before = stage.verify("upright", upright, { 20, 8, 60, 48, { radius, radius, radius, radius }, 1 });
			const auto after = stage.draw(sideways);
			pixels expected(before.size(), host);
			for (int y = 0; y < 40; ++y)
				for (int x = 0; x < 40; ++x)
					expected[size_t(8 + x) * target_width + 59 - y] = at(before, 20 + x, 8 + y);
			FGUI_CHECK(difference(after, expected) <= 1);
			FGUI_CHECK(at(after, 58, 28)[0] > 205 && at(after, 21, 28)[2] > 220);
			for (const auto& edge : { at(after, 20, 28), at(after, 59, 28), at(after, 40, 8), at(after, 40, 47) })
				FGUI_CHECK((edge == rgba{ 250, 250, 250, 255 }));
			FGUI_CHECK(at(after, 19, 28) == host && at(after, 60, 28) == host && at(after, 40, 7) == host && at(after, 40, 48) == host);
		}
		// without a border the fade itself has to be solid up to every edge
		upright.m_border_width = 0;
		upright.m_radii = 0.f;
		upright.m_rotation_radians = 1.5707963f;
		const auto bare = stage.draw(upright);
		for (int y = 0; y < target_height; ++y)
			for (int x = 0; x < target_width; ++x)
				FGUI_CHECK((at(bare, x, y)[3] == 255) == (x >= 20 && x < 60 && y >= 8 && y < 48));

		// two rows sit a quarter from either end
		auto rows = box(8, 8, 48, 10, 0, { 1, 1, 1 });
		rows.m_bottom_color = s_color{ 0, 0, 0 };
		const auto ends = stage.verify("fade ends", rows, { 8, 8, 48, 10, {} });
		FGUI_CHECK(std::abs(at(ends, 20, 8)[0] - 191) <= 1 && std::abs(at(ends, 20, 9)[0] - 64) <= 1);

		// black under zero alpha must not darken the middle
		auto vanish = box(8, 8, 48, 40, 5);
		vanish.m_bottom_color = clear;
		stage.verify("fade to nothing", vanish, { 8, 8, 48, 40, { 5, 5, 5, 5 } });
		vanish.m_bottom_color = s_color{ 1, 1, 1, 0 };
		const auto white_end = stage.draw(vanish);
		FGUI_CHECK(difference(white_end, stage.m_frames[stage.m_frames.size() - 2]) == 0);

		// packed 8-bit channels come out as they went in. one float step between the ends, equal ones would not be packed
		for (int i = 0; i < 256; i += 5) {
			const auto color = s_color::from_rgba8(uint8_t(i), uint8_t(255 - i), uint8_t(i * 7), uint8_t(255 - i / 2));
			auto packed = box(8, 8, 48, 32, 0, color);
			packed.m_bottom_color = color;
			packed.m_color.m_r = std::nextafter(color.m_r, 0.5f);
			const auto old = stage.draw([&] { stage.renderer().draw_quad_desc({ packed.m_bounds, color }); });
			FGUI_CHECK(difference(old, stage.draw(packed)) <= 1);
			FGUI_CHECK(difference(old, stage.draw(bordered(packed, 100, color))) <= 1);
			if (color.m_a == 1.f)
				FGUI_CHECK((at(old, 20, 20) == rgba{ uint8_t(i), uint8_t(255 - i), uint8_t(i * 7), 255 } && old == stage.m_frames.back()));
		}
		// no fade, so not even a color between two levels may change from row to row
		const auto flat = stage.draw(box(8, 8, 48, 56, 0, { 0.30098f, 0.50001f, 0.69998f, 0.4999f }));
		for (int y = 8; y < 56; ++y)
			FGUI_CHECK(at(flat, 20, y) == at(flat, 20, 8));
		// red lies at 236.47 of 255 here, its packed copy at 236.53
		auto even = box(8, 8, 48, 56, 0, { 0.957f, 0, 0, 0.969f });
		even.m_bottom_color = even.m_color;
		const auto level = stage.draw(even);
		for (int y = 8; y < 56; ++y)
			FGUI_CHECK(at(level, 20, y) == at(level, 20, 8));
	}

	void edges(c_stage& stage) {
		// without radii it is the plain quad
		const auto square = stage.verify("no radius", box(8, 8, 48, 32, 0, red), { 8, 8, 48, 32, {} });
		FGUI_CHECK(difference(square, stage.draw([&] { stage.renderer().draw_quad_desc({ s_rectf::from_edges(8, 8, 48, 32), red }); })) == 0);
		stage.verify("no radius, fractional", bordered(box(8.25f, 8.5f, 47.625f, 31.75f, 0, red), 1, blue), { 8.25, 8.5, 47.625, 31.75, {}, 1 });
		stage.verify("half a pixel", box(8.25f, 8, 8.75f, 32, 0), { 8.25, 8, 8.75, 32, {} });
		stage.verify("half a pixel across two", box(8.75f, 8.5f, 9.25f, 32, 0), { 8.75, 8.5, 9.25, 32, {} });
		stage.verify("half a pixel of border", bordered(box(8, 8, 48, 32, 0, clear), 0.5f, blue), { 8, 8, 48, 32, {}, 0.5 });

		auto moved = bordered(box(8.25f, 8.5f, 47.625f, 31.75f, 6, red), 1, blue);
		stage.verify("fractional", moved, { 8.25, 8.5, 47.625, 31.75, { 6, 6, 6, 6 }, 1 });
		moved.m_snap = pixel_snap::nearest;
		stage.verify("snapped", moved, { 8, 9, 48, 32, { 6, 6, 6, 6 }, 1 });

		const auto scaled = [&](const char* label, float scale, const s_rounded_quad_desc& desc, const s_reference& shape) {
			FGUI_CHECK(stage.renderer().set_dpi_scale(scale));
			stage.verify(label, desc, shape);
			FGUI_CHECK(stage.renderer().set_dpi_scale(1));
		};
		const auto button = bordered(box(5, 5, 45, 25, 4, red), 1, blue);
		auto snapped = button;
		snapped.m_snap = pixel_snap::nearest;
		scaled("125%", 1.25f, button, { 6.25, 6.25, 56.25, 31.25, { 5, 5, 5, 5 }, 1.25 });
		scaled("125% snapped", 1.25f, snapped, { 6, 6, 56, 31, { 5, 5, 5, 5 }, 1 });
		scaled("150% snapped", 1.5f, snapped, { 8, 8, 68, 38, { 6, 6, 6, 6 }, 2 });
		snapped.m_border_width = 0.25f;
		scaled("hairline snapped", 1, snapped, { 5, 5, 45, 25, { 4, 4, 4, 4 }, 1 });
	}

	void rejection(c_stage& stage) {
		const float invalid = std::numeric_limits<float>::quiet_NaN(), infinite = std::numeric_limits<float>::infinity();
		const auto good = bordered(box(8, 8, 48, 32, 6, red), 1, blue);
		stage.renderer().draw_rounded_quad_desc(good);
		const auto empty = stage.draw([&] {
			const auto reject = [&](auto change) {
				auto bad = good;
				change(bad);
				stage.renderer().draw_rounded_quad_desc(bad);
			};
			for (float value : { invalid, infinite, -infinite }) {
				reject([=](auto& d) { d.m_bounds.m_left = value; });
				reject([=](auto& d) { d.m_bounds.m_bottom = value; });
				reject([=](auto& d) { d.m_radii.m_top_left = value; });
				reject([=](auto& d) { d.m_radii.m_bottom_left = value; });
				reject([=](auto& d) { d.m_border_width = value; });
				reject([=](auto& d) { d.m_rotation_radians = value; });
				reject([=](auto& d) { d.m_color.m_a = value; });
				reject([=](auto& d) { d.m_bottom_color = s_color{ 0, value, 0 }; });
				reject([=](auto& d) { d.m_border_color.m_b = value; });
			}
			reject([](auto& d) { d.m_bounds.m_right = d.m_bounds.m_left; });
			reject([](auto& d) { d.m_bounds.m_right = 1048577; });
			reject([](auto& d) { d.m_bounds = s_rectf::from_edges(1.125f, 1, 1.375f, 3); d.m_snap = pixel_snap::nearest; });
			reject([](auto& d) { d.m_radii.m_top_right = -0.5f; });
			reject([](auto& d) { d.m_border_width = -1; });
			reject([](auto& d) { d.m_border_width = 1048577; });
			reject([](auto& d) { d.m_color.m_r = 1.25f; });
			reject([](auto& d) { d.m_bottom_color = s_color{ -0.25f, 0, 0 }; });
			reject([](auto& d) { d.m_border_color.m_a = 2; });
			reject([](auto& d) { d.m_snap = static_cast<pixel_snap>(255); });
			stage.renderer().push_clip_rect({ 0, 0 }, { 0, 0 });
			stage.renderer().draw_rounded_quad_desc(good);
			stage.renderer().pop_clip_rect();
		}, 0);
		compare("rejected", empty, pixels(target_width * target_height, host), target_width, target_height);

		// the border color of a box without a border is never read
		auto unused = good;
		unused.m_border_width = 0;
		unused.m_border_color.m_r = invalid;
		stage.verify("unused border color", [&] { auto d = unused; d.m_border_color = {}; return d; }(), { 8, 8, 48, 32, { 6, 6, 6, 6 } });
		FGUI_CHECK(difference(stage.m_frames.back(), stage.draw(unused)) == 0);
	}

	void order(c_stage& stage) {
		constexpr rgba leaf{ 0, 216, 0, 255 };
		const auto image = stage.renderer().load_image(leaf.data(), 1, 1);
		FGUI_CHECK(image);
		const auto frame = stage.draw([&] {
			stage.renderer().draw_image(image, { 8, 8 }, { 40, 24 });
			stage.renderer().draw_rounded_quad_desc(box(16, 8, 48, 32, 0, blue));
			stage.renderer().draw_image(image, { 32, 8 }, { 16, 24 });
			stage.renderer().push_clip_rect({ 36, 0 }, { 4, 64 });
			stage.renderer().draw_rounded_quad_desc(box(32, 8, 48, 32, 0, red));
			stage.renderer().pop_clip_rect();
		}, 4);
		FGUI_CHECK(stage.m_stats.m_draw_calls == 2 && stage.m_stats.m_texture_binds <= 2);
		FGUI_CHECK(at(frame, 12, 20) == leaf && at(frame, 34, 20) == leaf && at(frame, 44, 20) == leaf);
		FGUI_CHECK((at(frame, 24, 20) == rgba{ 16, 40, 232, 255 } && at(frame, 38, 20) == rgba{ 216, 24, 48, 255 }));
		stage.renderer().unload_image(image);
	}

	// 2x2 texels on 8x8 pixels, clamped at the borders
	void scaled_image(c_stage& stage) {
		constexpr uint8_t texels[] = { 255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 216, 216, 0, 85 };
		constexpr double loaded[4][4] = { { 255, 0, 0, 255 }, { 0, 255, 0, 255 }, { 0, 0, 255, 255 }, { 72, 72, 0, 85 } };
		const auto image = stage.renderer().load_image(texels, 2, 2);
		FGUI_CHECK(image);
		const auto frame = stage.draw([&] { stage.renderer().draw_image(image, { 8, 8 }, { 8, 8 }); });
		stage.renderer().unload_image(image);
		double worst = 0;
		for (int y = 0; y < target_height; ++y)
			for (int x = 0; x < target_width; ++x) {
				if (x < 8 || x >= 16 || y < 8 || y >= 16) {
					FGUI_CHECK(at(frame, x, y) == host);
					continue;
				}
				const double u = std::clamp((x - 8 + 0.5) / 4 - 0.5, 0., 1.), v = std::clamp((y - 8 + 0.5) / 4 - 0.5, 0., 1.);
				channels color{};
				for (int c = 0; c < 4; ++c)
					color[c] = (loaded[0][c] * (1 - u) + loaded[1][c] * u) * (1 - v) + (loaded[2][c] * (1 - u) + loaded[3][c] * u) * v;
				for (int c = 0; c < 4; ++c)
					worst = std::max(worst, std::abs(at(frame, x, y)[c] - color[c] - host[c] * (1 - color[3] / 255)));
			}
		std::printf("scaled image: worst error %.2f of 255\n", worst);
		FGUI_CHECK(worst <= 1);
	}

	// half a pixel of line covers half of one row, or a quarter of two
	void thin_line(c_stage& stage) {
		const auto check = [&](float y, std::array<double, 3> rows) {
			const auto frame = stage.draw([&] { stage.renderer().draw_line_desc({ { 8, y }, { 48, y }, {}, 0.5f }); });
			for (int row = 0; row < 3; ++row)
				for (int x = 10; x < 46; ++x)
					for (int c = 0; c < 4; ++c)
						FGUI_CHECK(std::abs(at(frame, x, 19 + row)[c] - 255 * rows[row] - host[c] * (1 - rows[row])) <= 1);
		};
		check(20.5f, { 0, 0.5, 0 });
		check(20, { 0.25, 0.25, 0 });
	}

	template <typename t_stage>
	void run(void (*scene)(c_stage&)) {
		t_stage stage;
		scene(stage);
		stage.finish();
	}

	template <typename t_stage>
	std::vector<pixels> capture() {
		t_stage stage;
		for (const auto scene : { corners, fits, borders, colors, edges })
			scene(stage);
		stage.finish();
		return stage.m_frames;
	}
}

#define FGUI_DX11_SCENE(name, scene) FGUI_TEST(name) { if (owned_worker(#name)) run<c_dx11_stage>(scene); }
#define FGUI_DX12_SCENE(name, scene) FGUI_DX12_TEST(name) { run<c_dx12_stage>(scene); }

FGUI_DX11_SCENE(rounded_corners_dx11, corners)
FGUI_DX12_SCENE(rounded_corners_dx12, corners)
FGUI_DX11_SCENE(rounded_fit_dx11, fits)
FGUI_DX12_SCENE(rounded_fit_dx12, fits)
FGUI_DX11_SCENE(rounded_borders_dx11, borders)
FGUI_DX12_SCENE(rounded_borders_dx12, borders)
FGUI_DX11_SCENE(rounded_colors_dx11, colors)
FGUI_DX12_SCENE(rounded_colors_dx12, colors)
FGUI_DX11_SCENE(rounded_edges_dx11, edges)
FGUI_DX12_SCENE(rounded_edges_dx12, edges)
FGUI_DX11_SCENE(rounded_rejection_dx11, rejection)
FGUI_DX12_SCENE(rounded_rejection_dx12, rejection)
FGUI_DX11_SCENE(rounded_order_dx11, order)
FGUI_DX12_SCENE(rounded_order_dx12, order)

// types the rounded quads share a shader with
FGUI_DX11_SCENE(shape_image_dx11, scaled_image)
FGUI_DX12_SCENE(shape_image_dx12, scaled_image)
FGUI_DX11_SCENE(shape_line_dx11, thin_line)
FGUI_DX12_SCENE(shape_line_dx12, thin_line)

// warp draws the same picture without nointerpolation, a card may not. dx12 comes from the same source
FGUI_TEST(shape_flat_inputs) {
	ComPtr<ID3DBlob> text;
	FGUI_CHECK(D3DDisassemble(dx11_quad_ps, sizeof(dx11_quad_ps), 0, nullptr, &text) == S_OK);
	int colors_and_radii = 0;
	for (auto line = static_cast<const char*>(text->GetBufferPointer()); (line = std::strstr(line, "dcl_input_ps constant v")); ++line)
		colors_and_radii += std::string_view(line).substr(0, 29).find(".xyzw") != std::string_view::npos;
	FGUI_CHECK(colors_and_radii == 2);
}

FGUI_DX12_TEST(rounded_parity) {
	const auto candidate = capture<c_dx12_stage>();
	std::vector<pixels> reference;
	{
		const c_host_scope scope;
		reference = capture<c_dx11_stage>();
	}
	FGUI_CHECK(reference.size() == candidate.size());
	int worst = 0;
	for (size_t i = 0; i < reference.size(); ++i)
		worst = std::max(worst, difference(reference[i], candidate[i]));
	std::printf("%zu frames, worst difference between the backends %d of 255\n", reference.size(), worst);
	FGUI_CHECK(worst <= 1);
}
