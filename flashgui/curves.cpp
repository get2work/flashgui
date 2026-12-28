#include "pch.h"
#include "curves.h"
#include <cmath>
#include <new>

using namespace fgui;

namespace {
	constexpr unsigned max_depth = 12;
	constexpr double turn = 6.283185307179586;
	// even center + both axes stays below 2^21 per component. rounding a vertex to float costs at most sqrt(2)/16 pixels
	constexpr double input_limit = 524288.;
	constexpr double flatness = c_curve_builder::tolerance - 0.1;

	bool valid(s_pointf p) noexcept {
		return std::abs(p.m_x) <= input_limit && std::abs(p.m_y) <= input_limit;
	}

	struct s_point {
		double m_x, m_y;

		s_point(double x, double y) noexcept : m_x(x), m_y(y) {}
		s_point(s_pointf p) noexcept : m_x(p.m_x), m_y(p.m_y) {}

		s_pointf vertex() const noexcept { return { static_cast<float>(m_x), static_cast<float>(m_y) }; }
	};

	s_point middle(s_point a, s_point b) noexcept {
		return { (a.m_x + b.m_x) * 0.5, (a.m_y + b.m_y) * 0.5 };
	}

	bool equal(s_pointf a, s_pointf b) noexcept {
		return a.m_x == b.m_x && a.m_y == b.m_y;
	}

	struct s_output {
		std::vector<s_pointf>& m_points;
		size_t m_limit;

		bool add(s_point p) {
			const auto vertex = p.vertex();
			if (equal(m_points.back(), vertex)) return true;
			if (m_points.size() >= m_limit) return false;
			m_points.push_back(vertex);
			return true;
		}
	};

	template<class F>
	bool append(std::vector<s_pointf>& contour, std::vector<s_pointf>& pending, s_pointf start, F flatten) noexcept {
		const size_t skip = contour.empty() ? 0 : 1;
		if (contour.size() > c_curve_builder::max_points || (skip && !equal(contour.back(), start))) return false;
		try {
			pending.clear();
			pending.push_back(start);
			s_output out{ pending, c_curve_builder::max_points - contour.size() + skip };
			if (!flatten(out)) return false;
			contour.insert(contour.end(), pending.begin() + skip, pending.end());
			return true;
		} catch (const std::bad_alloc&) {
			return false;
		}
	}

	// the convex hull must fit around the finite segment, not the line: a collinear curve can double back
	bool near_chord(s_point a, s_point b, s_point p) noexcept {
		const double dx = b.m_x - a.m_x, dy = b.m_y - a.m_y;
		const double x = p.m_x - a.m_x, y = p.m_y - a.m_y;
		const double length_squared = dx * dx + dy * dy;
		const double t = length_squared == 0. ? 0. : std::clamp((x * dx + y * dy) / length_squared, 0., 1.);
		const double ex = x - t * dx, ey = y - t * dy;
		return ex * ex + ey * ey <= flatness * flatness;
	}

	bool split_quadratic(s_output& out, s_point a, s_point b, s_point c, unsigned depth) {
		if (near_chord(a, c, b)) return out.add(c);
		if (!depth) return false;
		const auto ab = middle(a, b), bc = middle(b, c), mid = middle(ab, bc);
		return split_quadratic(out, a, ab, mid, depth - 1) && split_quadratic(out, mid, bc, c, depth - 1);
	}

	bool split_cubic(s_output& out, s_point a, s_point b, s_point c, s_point d, unsigned depth) {
		if (near_chord(a, d, b) && near_chord(a, d, c)) return out.add(d);
		if (!depth) return false;
		const auto ab = middle(a, b), bc = middle(b, c), cd = middle(c, d);
		const auto abc = middle(ab, bc), bcd = middle(bc, cd), mid = middle(abc, bcd);
		return split_cubic(out, a, ab, abc, mid, depth - 1) && split_cubic(out, mid, bcd, cd, d, depth - 1);
	}

	s_point evaluate(const s_device_arc& arc, double angle) noexcept {
		const double c = std::cos(angle), s = std::sin(angle);
		return { arc.m_center.m_x + c * arc.m_cos_axis.m_x + s * arc.m_sin_axis.m_x,
			arc.m_center.m_y + c * arc.m_cos_axis.m_y + s * arc.m_sin_axis.m_y };
	}

	double squared(s_point p) noexcept {
		return p.m_x * p.m_x + p.m_y * p.m_y;
	}

	bool split_arc(s_output& out, const s_device_arc& arc, double radius, double start, double sweep, s_point end, unsigned depth) {
		const double half = sweep * 0.5;
		const auto mid = evaluate(arc, start + half);
		// linear interpolation error <= sweep^2/8 * max |p''|. p'' = center - p. the axes' Frobenius norm
		// bounds both |p''| and |p'|, so |p''(mid)| + radius * half length also bounds |p''|, even under shear
		const double local = std::sqrt(squared({ mid.m_x - arc.m_center.m_x, mid.m_y - arc.m_center.m_y })) + radius * std::abs(half);
		if (half * half * 0.5 * (std::min)(radius, local) <= flatness) return out.add(end);
		if (!depth) return false;
		return split_arc(out, arc, radius, start, half, mid, depth - 1) && split_arc(out, arc, radius, start + half, half, end, depth - 1);
	}
}

bool c_curve_builder::quadratic(std::vector<s_pointf>& contour, s_pointf start, s_pointf control, s_pointf end) noexcept {
	if (!valid(start) || !valid(control) || !valid(end)) return false;
	return append(contour, m_pending, start, [&](s_output& out) {
		return split_quadratic(out, start, control, end, max_depth);
	});
}

bool c_curve_builder::cubic(std::vector<s_pointf>& contour, s_pointf start, s_pointf first, s_pointf second, s_pointf end) noexcept {
	if (!valid(start) || !valid(first) || !valid(second) || !valid(end)) return false;
	return append(contour, m_pending, start, [&](s_output& out) {
		return split_cubic(out, start, first, second, end, max_depth);
	});
}

bool c_curve_builder::arc(std::vector<s_pointf>& contour, const s_device_arc& arc) noexcept {
	if (!valid(arc.m_center) || !valid(arc.m_cos_axis) || !valid(arc.m_sin_axis) ||
		!(std::abs(arc.m_start) <= 1024 * turn) || !(std::abs(arc.m_sweep) <= 16 * turn)) return false;
	const auto start = evaluate(arc, arc.m_start);
	// compare against the rounded product: even 11 * turn has a nonzero remainder
	const bool closed = arc.m_sweep == std::round(arc.m_sweep / turn) * turn;
	const auto end = closed ? start : evaluate(arc, arc.m_start + arc.m_sweep);
	const double radius = std::sqrt(squared(arc.m_cos_axis) + squared(arc.m_sin_axis));
	return append(contour, m_pending, start.vertex(), [&](s_output& out) {
		return split_arc(out, arc, radius, arc.m_start, arc.m_sweep, end, max_depth);
	});
}
