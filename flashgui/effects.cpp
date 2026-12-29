#include "pch.h"
#include "include/flashgui/effects.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <new>
#include <utility>

using namespace fgui;

namespace {
	bool fits(int64_t width, int64_t height, int64_t x, int64_t y) noexcept {
		return width > 0 && width <= s_effect_image::max_side && height > 0 && height <= s_effect_image::max_side
			&& width * height <= int64_t(s_effect_image::max_pixels)
			&& x >= INT32_MIN && x + width <= INT32_MAX && y >= INT32_MIN && y + height <= INT32_MAX;
	}

	bool valid(const s_effect_image& image) noexcept {
		return fits(image.m_width, image.m_height, image.m_origin_x, image.m_origin_y)
			&& image.m_pixels.size() == size_t(image.m_width) * image.m_height * 4;
	}

	bool valid(s_color c) noexcept {
		return c.m_r >= 0 && c.m_r <= 1 && c.m_g >= 0 && c.m_g <= 1
			&& c.m_b >= 0 && c.m_b <= 1 && c.m_a >= 0 && c.m_a <= 1;
	}

	bool valid(s_pointf p) noexcept {
		return std::isfinite(p.m_x) && std::isfinite(p.m_y);
	}

	template<class F>
	bool render(int64_t width, int64_t height, int64_t x, int64_t y, s_effect_image& out, F paint) noexcept {
		if (!fits(width, height, x, y)) return false;
		try {
			s_effect_image image{ uint32_t(width), uint32_t(height), {}, int32_t(x), int32_t(y) };
			image.m_pixels.resize(size_t(width * height * 4));
			paint(image);
			out = std::move(image);
			return true;
		} catch (const std::bad_alloc&) {
			return false;
		}
	}

	bool identity(const s_effect_image& source, s_effect_image& out) noexcept {
		if (&source == &out) return true;
		try {
			out = s_effect_image(source);
			return true;
		} catch (const std::bad_alloc&) {
			return false;
		}
	}

	// keep premultiplied values until the last conversion back to load_image's straight bytes
	void store(uint8_t* p, double r, double g, double b, double a) noexcept {
		p[3] = uint8_t(a * 255 + .5);
		const double scale = p[3] ? 255 / a : 0;
		p[0] = uint8_t(r * scale + .5);
		p[1] = uint8_t(g * scale + .5);
		p[2] = uint8_t(b * scale + .5);
	}

	template<class F>
	bool gradient(uint32_t width, uint32_t height, const std::vector<s_gradient_stop>& stops, s_effect_image& out, F position) noexcept {
		if (stops.size() < 2 || stops.size() > 256) return false;
		float previous = 0;
		for (const auto& stop : stops) {
			if (!(stop.m_position >= previous && stop.m_position <= 1) || !valid(stop.m_color)) return false;
			previous = stop.m_position;
		}

		return render(width, height, 0, 0, out, [&](s_effect_image& image) {
			auto p = image.m_pixels.data();
			const auto first = stops.data(), last = first + stops.size();
			for (uint32_t y = 0; y < height; ++y) {
				for (uint32_t x = 0; x < width; ++x, p += 4) {
					const double t = position(x + .5, y + .5);
					const auto upper = std::upper_bound(first, last, t, [](double u, const s_gradient_stop& s) { return u < s.m_position; });
					const auto left = upper == first ? first : upper - 1;
					const auto right = upper == last ? left : upper;
					const double f = left == right ? 0 : (t - left->m_position) / (double(right->m_position) - left->m_position);
					const auto& a = left->m_color;
					const auto& b = right->m_color;
					const double u = (1 - f) * a.m_a, v = f * b.m_a;
					store(p, u * a.m_r + v * b.m_r, u * a.m_g + v * b.m_g, u * a.m_b + v * b.m_b, u + v);
				}
			}
		});
	}

	// a tent is two boxes of length k. its second difference only needs three samples.
	// the largest 2D sum is 255 * 255 * 129^4. keep exact sums even across long flat spans.
	template<size_t N>
	struct s_tent {
		using sample = std::array<int64_t, N>;
		sample m_sum{}, m_slope{};

		void advance(const sample& head, const sample& middle, const sample& tail) noexcept {
			for (size_t i = 0; i < N; ++i) {
				m_slope[i] += head[i] - 2 * middle[i] + tail[i];
				m_sum[i] += m_slope[i];
			}
		}
	};

	template<size_t N, class F>
	void filter(const s_effect_image& source, uint32_t radius, uint8_t* dst, uint32_t stride, F emit) {
		using sample = typename s_tent<N>::sample;
		static_assert(sizeof(s_tent<N>) * s_effect_image::max_side <= 256 * 1024);
		const int width = int(source.m_width), height = int(source.m_height), k = int(radius) + 1;
		const double divisor = double(k) * k * k * k;
		std::vector<s_tent<N>> columns(source.m_width);
		const sample zero{};
		const auto column = [&](int x) -> const sample& {
			return x >= 0 && x < width ? columns[x].m_sum : zero;
		};
		const auto read = [&](int x, int y) -> sample {
			if (y < 0 || y >= height) return {};
			const auto p = source.m_pixels.data() + (y * width + x) * 4;
			const int a = p[3];
			if constexpr (N == 1) return { a };
			else return { p[0] * a, p[1] * a, p[2] * a, a };
		};

		for (int y = 0; y < height + 2 * int(radius); ++y) {
			s_tent<N> row;
			auto p = dst + y * stride;
			for (int x = 0; x < width + 2 * int(radius); ++x, p += 4) {
				if (x < width) columns[x].advance(read(x, y), read(x, y - k), read(x, y - 2 * k));
				row.advance(column(x), column(x - k), column(x - 2 * k));
				emit(p, row.m_sum, divisor);
			}
		}
	}
}

bool fgui::linear_gradient(uint32_t width, uint32_t height, s_pointf start, s_pointf end,
	const std::vector<s_gradient_stop>& stops, s_effect_image& out) noexcept {
	if (!valid(start) || !valid(end)) return false;
	const double dx = double(end.m_x) - start.m_x, dy = double(end.m_y) - start.m_y;
	const double length_squared = dx * dx + dy * dy;
	if (!length_squared) return false;
	return gradient(width, height, stops, out, [&](double x, double y) {
		return ((x - start.m_x) * dx + (y - start.m_y) * dy) / length_squared;
	});
}

bool fgui::radial_gradient(uint32_t width, uint32_t height, s_pointf center, float radius,
	const std::vector<s_gradient_stop>& stops, s_effect_image& out) noexcept {
	if (!valid(center) || !std::isfinite(radius) || radius <= 0) return false;
	return gradient(width, height, stops, out, [&](double x, double y) {
		const double dx = x - center.m_x, dy = y - center.m_y;
		return std::sqrt(dx * dx + dy * dy) / radius;
	});
}

bool fgui::blur_image(const s_effect_image& source, uint32_t radius, s_effect_image& out) noexcept {
	if (!valid(source) || radius > s_effect_image::max_radius) return false;
	if (!radius) return identity(source, out);
	return render(source.m_width + 2 * radius, source.m_height + 2 * radius,
		int64_t(source.m_origin_x) - radius, int64_t(source.m_origin_y) - radius, out, [&](s_effect_image& image) {
			filter<4>(source, radius, image.m_pixels.data(), image.m_width * 4, [](uint8_t* p, const auto& sum, double divisor) {
				const double alpha = double(sum[3]);
				p[3] = uint8_t(alpha / divisor + .5);
				if (p[3]) {
					for (size_t i = 0; i < 3; ++i) p[i] = uint8_t(sum[i] / alpha + .5);
				}
			});
		});
}

bool fgui::drop_shadow(const s_effect_image& source, uint32_t radius, int32_t offset_x, int32_t offset_y,
	s_color tint, s_effect_image& out) noexcept {
	if (!valid(source) || radius > s_effect_image::max_radius || !valid(tint)) return false;
	if (tint.m_a == 0) return identity(source, out);
	const int64_t sx = int64_t(offset_x) - radius, sy = int64_t(offset_y) - radius;
	const auto left = (std::min<int64_t>)(0, sx), top = (std::min<int64_t>)(0, sy);
	const auto width = source.m_width - left + (std::max<int64_t>)(0, sx + 2 * radius);
	const auto height = source.m_height - top + (std::max<int64_t>)(0, sy + 2 * radius);
	return render(width, height, source.m_origin_x + left, source.m_origin_y + top, out, [&](s_effect_image& image) {
		auto dst = image.m_pixels.data();
		const uint32_t stride = image.m_width * 4, bytes = source.m_width * 4;
		for (uint32_t y = 0; y < source.m_height; ++y)
			std::copy_n(source.m_pixels.data() + y * bytes, bytes, dst + (y - top) * stride - left * 4);

		filter<1>(source, radius, dst + (sy - top) * stride + (sx - left) * 4, stride, [&](uint8_t* p, const auto& sum, double divisor) {
			if (!sum[0] || p[3] == 255) return;
			const double a = p[3] / 255., b = (1 - a) * (sum[0] / (255 * divisor)) * tint.m_a;
			store(p, p[0] * (a / 255) + tint.m_r * b, p[1] * (a / 255) + tint.m_g * b, p[2] * (a / 255) + tint.m_b * b, a + b);
		});
	});
}

bool fgui::mask_image(const s_effect_image& source, const s_effect_image& mask, s_effect_image& out) noexcept {
	if (!valid(source) || !valid(mask)) return false;
	const int64_t dx = int64_t(source.m_origin_x) - mask.m_origin_x, dy = int64_t(source.m_origin_y) - mask.m_origin_y;
	return render(source.m_width, source.m_height, source.m_origin_x, source.m_origin_y, out, [&](s_effect_image& image) {
		const auto src = source.m_pixels.data();
		auto p = image.m_pixels.data();
		for (uint32_t y = 0; y < source.m_height; ++y) {
			const auto my = dy + y;
			if (my < 0 || my >= mask.m_height) continue;
			for (uint32_t x = 0; x < source.m_width; ++x) {
				const auto mx = dx + x;
				if (mx < 0 || mx >= mask.m_width) continue;
				const auto coverage = mask.m_pixels[size_t(my * mask.m_width + mx) * 4 + 3];
				const size_t index = (y * source.m_width + x) * 4;
				std::copy_n(src + index, 3, p + index);
				p[index + 3] = uint8_t((src[index + 3] * coverage + 127) / 255);
			}
		}
	});
}
