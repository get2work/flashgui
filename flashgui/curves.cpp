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
			if (!m_points.empty() && equal(m_points.back(), vertex)) return true;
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

namespace {
	constexpr double mesh_limit = 2097152.;
	using t_contour = std::vector<s_pointf>;

	s_point operator+(s_point a, s_point b) noexcept { return { a.m_x + b.m_x, a.m_y + b.m_y }; }
	s_point operator-(s_point a, s_point b) noexcept { return { a.m_x - b.m_x, a.m_y - b.m_y }; }
	s_point operator*(s_point p, double k) noexcept { return { p.m_x * k, p.m_y * k }; }
	double dot(s_point a, s_point b) noexcept { return a.m_x * b.m_x + a.m_y * b.m_y; }
	double cross(s_point a, s_point b) noexcept { return a.m_x * b.m_y - a.m_y * b.m_x; }
	s_point normal(s_point p) noexcept { return { -p.m_y, p.m_x }; }

	struct s_edge {
		s_pointf m_a, m_b;

		s_point direction() const noexcept { return s_point(m_b) - m_a; }

		int side(s_pointf p) const noexcept {
			const auto a = direction(), b = s_point(p) - m_a;
			// count uncertain orientations as contact, not proof of separation
			const double tolerance = 1.e-15 * (std::abs(a.m_x * b.m_y) + std::abs(a.m_y * b.m_x));
			const double d = cross(a, b);
			return (d > tolerance) - (d < -tolerance);
		}

		float x_at(float y) const noexcept {
			if (y == m_a.m_y) return m_a.m_x;
			if (y == m_b.m_y) return m_b.m_x;
			const auto d = direction();
			const auto p = std::abs(double(y) - m_a.m_y) < std::abs(double(y) - m_b.m_y) ? m_a : m_b;
			return static_cast<float>(p.m_x + d.m_x * ((double(y) - p.m_y) / d.m_y));
		}
	};

	bool apart(float a, float b, float c, float d) noexcept {
		return (std::max)(a, b) < (std::min)(c, d) || (std::max)(c, d) < (std::min)(a, b);
	}

	bool intersects(const s_edge& a, const s_edge& b) noexcept {
		if (apart(a.m_a.m_x, a.m_b.m_x, b.m_a.m_x, b.m_b.m_x) || apart(a.m_a.m_y, a.m_b.m_y, b.m_a.m_y, b.m_b.m_y)) return false;
		return a.side(b.m_a) * a.side(b.m_b) <= 0 && b.side(a.m_a) * b.side(a.m_b) <= 0;
	}

	bool add_edges(const t_contour& points, bool closed, std::vector<s_edge>& edges) {
		if (points.empty() || points.size() > c_curve_builder::max_points) return false;
		const auto first = edges.size();
		auto last = points.front();
		for (auto p : points) {
			if (!(std::abs(p.m_x) <= mesh_limit && std::abs(p.m_y) <= mesh_limit)) return false;
			if (!equal(last, p)) edges.push_back({ last, p });
			last = p;
		}
		if (closed && !equal(last, points.front())) edges.push_back({ last, points.front() });
		if (edges.size() - first < (closed ? 3u : 1u)) return false;

		for (size_t i = first; i < edges.size(); ++i) {
			const auto& e = edges[i];
			for (size_t j = 0; j < i; ++j) {
				const auto& other = edges[j];
				if ((i > first && j == i - 1) || (closed && i + 1 == edges.size() && j == first)) {
					const auto opposite = j == i - 1 ? other.m_a : other.m_b;
					if (!e.side(opposite) && dot(other.direction(), e.direction()) <= 0.) return false;
				} else if (intersects(e, other)) return false;
			}
		}
		return true;
	}

	struct s_crossing {
		float m_top, m_bottom;
		int m_delta;
		bool m_top_vertex, m_bottom_vertex;
	};

	bool trapezoid(s_path_mesh& mesh, float top, float bottom, s_crossing left, s_crossing right) {
		const bool upper = left.m_top < right.m_top, lower = left.m_bottom < right.m_bottom;
		const size_t count = upper && lower ? 4 : 3;
		auto& v = mesh.m_vertices;
		auto& indices = mesh.m_indices;
		if ((!upper && !lower) || v.size() > s_path_mesh::max_vertices - count ||
			indices.size() > s_path_mesh::max_indices - 3 * (count - 2)) return false;
		const auto first = v.size();
		v.emplace_back(left.m_top, top);
		if (upper) v.emplace_back(right.m_top, top);
		v.emplace_back(right.m_bottom, bottom);
		if (lower) v.emplace_back(left.m_bottom, bottom);
		for (size_t i = 2; i < count; ++i) {
			indices.push_back(static_cast<uint16_t>(first));
			indices.push_back(static_cast<uint16_t>(first + i - 1));
			indices.push_back(static_cast<uint16_t>(first + i));
		}
		return true;
	}

	bool tessellate(const std::vector<s_edge>& edges, fill_rule rule, s_path_mesh& mesh) {
		std::vector<float> levels;
		levels.reserve(edges.size());
		for (const auto& e : edges) levels.push_back(e.m_a.m_y);
		std::sort(levels.begin(), levels.end());
		levels.erase(std::unique(levels.begin(), levels.end()), levels.end());

		// between consecutive vertex levels the edge order is fixed, even for nested contours
		std::vector<s_crossing> row;
		for (size_t i = 1; i < levels.size(); ++i) {
			const float top = levels[i - 1], bottom = levels[i];
			row.clear();
			for (const auto& e : edges) {
				if ((e.m_a.m_y <= top) == (e.m_b.m_y <= top)) continue;
				row.push_back({ e.x_at(top), e.x_at(bottom), e.m_a.m_y < e.m_b.m_y ? 1 : -1,
					e.m_a.m_y == top || e.m_b.m_y == top, e.m_a.m_y == bottom || e.m_b.m_y == bottom });
			}
			std::sort(row.begin(), row.end(), [](s_crossing a, s_crossing b) {
				return a.m_top == b.m_top ? a.m_bottom < b.m_bottom : a.m_top < b.m_top;
			});
			int winding = 0;
			s_crossing left{};
			for (size_t j = 0; j < row.size(); ++j) {
				const auto right = row[j];
				if (j) {
					const auto prev = row[j - 1];
					// only a shared vertex may collapse a span or gap to a point
					if (right.m_bottom < prev.m_bottom ||
						(right.m_top == prev.m_top && !(right.m_top_vertex && prev.m_top_vertex)) ||
						(right.m_bottom == prev.m_bottom && !(right.m_bottom_vertex && prev.m_bottom_vertex))) return false;
				}
				if (!winding) left = right;
				winding = rule == fill_rule::even_odd ? 1 - winding : winding + right.m_delta;
				if (!winding && !trapezoid(mesh, top, bottom, left, right)) return false;
			}
			if (winding) return false;
		}
		return !mesh.m_indices.empty();
	}
}

bool fgui::fill_path(const std::vector<std::vector<s_pointf>>& contours, fill_rule rule, s_path_mesh& out) noexcept {
	if (rule != fill_rule::even_odd && rule != fill_rule::nonzero) return false;
	try {
		size_t remaining = c_curve_builder::max_points;
		std::vector<s_edge> edges;
		for (const auto& points : contours) {
			if (points.size() > remaining || !add_edges(points, true, edges)) return false;
			remaining -= points.size();
		}
		s_path_mesh mesh;
		if (!tessellate(edges, rule, mesh)) return false;
		const auto a = mesh.m_vertices.front();
		auto& bounds = mesh.m_bounds;
		bounds = s_rectf::from_edges(a.m_x, a.m_y, a.m_x, a.m_y);
		for (auto p : mesh.m_vertices) {
			bounds.m_left = (std::min)(bounds.m_left, p.m_x);
			bounds.m_top = (std::min)(bounds.m_top, p.m_y);
			bounds.m_right = (std::max)(bounds.m_right, p.m_x);
			bounds.m_bottom = (std::max)(bounds.m_bottom, p.m_y);
		}
		out = std::move(mesh);
		return true;
	} catch (const std::bad_alloc&) {
		return false;
	}
}

namespace {
	s_point tangent(const s_edge& edge) noexcept {
		const auto d = edge.direction();
		return d * (1. / std::sqrt(squared(d)));
	}

	// endpoints belong to the adjacent offsets; include the extreme point of a semicircle exactly
	bool round_corner(s_output& out, s_point center, s_point axis, double radius, double sweep) {
		const auto steps = 2 * static_cast<int>(std::ceil(sweep * std::sqrt(radius / (8. * flatness)) * 0.5));
		for (int i = 1; i < steps; ++i) {
			const double angle = sweep * i / steps;
			const auto offset = sweep == turn * 0.5 && i == steps / 2 ? normal(axis) * -1. :
				axis * std::cos(angle) - normal(axis) * std::sin(angle);
			if (!out.add(center + offset * radius)) return false;
		}
		return true;
	}

	bool join(s_output& out, const s_edge& incoming, const s_edge& outgoing, const s_stroke_style& style) {
		const auto a = tangent(incoming), b = tangent(outgoing);
		const double cosine = dot(a, b), sine = cross(a, b), radius = style.m_width * 0.5;
		if (1. + cosine <= 1.e-12) return false;
		const double scale = 1. / (1. + cosine);
		const s_point center = outgoing.m_a;
		if (sine >= 0. || (style.m_join == line_join::miter && 2. * scale <= double(style.m_miter_limit) * style.m_miter_limit)) {
			return out.add(center + normal(a + b) * (radius * scale));
		}
		if (!out.add(center + normal(a) * radius)) return false;
		if (style.m_join == line_join::round && !round_corner(out, center, normal(a), radius, std::atan2(-sine, cosine))) return false;
		return out.add(center + normal(b) * radius);
	}

	bool offset_side(t_contour& points, const std::vector<s_edge>& edges, const s_stroke_style& style) {
		const double radius = style.m_width * 0.5;
		const double extension = style.m_cap == line_cap::square ? radius : 0.;
		s_output out{ points, c_curve_builder::max_points };
		const auto first = points.size();
		if (!style.m_closed) {
			const auto t = tangent(edges.front());
			const auto center = s_point(edges.front().m_a) - t * extension;
			const auto offset = normal(t) * radius;
			if (equal((center + offset).vertex(), (center - offset).vertex()) || !out.add(center + offset)) return false;
		} else if (!join(out, edges.back(), edges.front(), style)) return false;

		for (size_t i = 0; i < edges.size(); ++i) {
			const auto from = points.back();
			const auto next = points.size();
			if (i + 1 < edges.size()) {
				if (!join(out, edges[i], edges[i + 1], style)) return false;
			} else if (!style.m_closed) {
				const auto t = tangent(edges[i]);
				if (!out.add(s_point(edges[i].m_b) + t * extension + normal(t) * radius)) return false;
			}
			// check the actual offset span: inner joins shorten it, square caps extend it
			const auto to = style.m_closed && i + 1 == edges.size() ? first : next;
			if (to >= points.size() || dot(s_point(points[to]) - from, edges[i].direction()) <= 0.) return false;
		}
		return style.m_closed || style.m_cap != line_cap::round ||
			round_corner(out, edges.back().m_b, normal(tangent(edges.back())), radius, turn * 0.5);
	}
}

bool fgui::stroke_path(const std::vector<s_pointf>& contour, const s_stroke_style& style, s_path_mesh& out) noexcept {
	if (!(style.m_width > 0.f && style.m_width <= mesh_limit) || !(style.m_miter_limit >= 1.f) || !std::isfinite(style.m_miter_limit) ||
		style.m_cap > line_cap::round || style.m_join > line_join::round) return false;
	try {
		std::vector<s_edge> edges;
		if (!add_edges(contour, style.m_closed, edges)) return false;
		std::vector<t_contour> outlines(style.m_closed ? 2 : 1);
		if (!offset_side(outlines.front(), edges, style)) return false;
		std::reverse(edges.begin(), edges.end());
		for (auto& e : edges) std::swap(e.m_a, e.m_b);
		if (!offset_side(outlines.back(), edges, style)) return false;
		return fill_path(outlines, fill_rule::even_odd, out);
	} catch (const std::bad_alloc&) {
		return false;
	}
}
