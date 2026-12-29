#include "test.h"
#include <flashgui/path.h>
#include <algorithm>
#include <cmath>
#include <limits>

namespace {
	using namespace fgui;
	constexpr double turn = 6.283185307179586;

	struct s_sample {
		double m_x, m_y;
	};

	bool same(s_pointf a, s_pointf b) {
		return a.m_x == b.m_x && a.m_y == b.m_y;
	}

	double distance_to_segment(s_sample p, s_pointf a, s_pointf b) {
		const double x = p.m_x - a.m_x, y = p.m_y - a.m_y;
		const double dx = double(b.m_x) - a.m_x, dy = double(b.m_y) - a.m_y;
		if (x * dx + y * dy <= 0.) return std::hypot(x, y);
		if ((x - dx) * dx + (y - dy) * dy >= 0.) return std::hypot(x - dx, y - dy);
		return std::abs(x * dy - y * dx) / std::hypot(dx, dy);
	}

	template<class F>
	bool follows(const std::vector<s_pointf>& points, F reference) {
		if (points.empty()) return false;
		for (size_t i = 0; i < points.size(); ++i) {
			if (!std::isfinite(points[i].m_x) || !std::isfinite(points[i].m_y)) return false;
			if (i && same(points[i - 1], points[i])) return false;
		}
		for (int i = 0; i <= 4096; ++i) {
			const auto p = reference(i / 4096.);
			double distance = std::hypot(p.m_x - points.front().m_x, p.m_y - points.front().m_y);
			for (size_t j = 1; j < points.size() && distance > 0.25; ++j)
				distance = std::min(distance, distance_to_segment(p, points[j - 1], points[j]));
			if (!(distance <= 0.25)) return false;
		}
		return true;
	}

	FGUI_TEST(curve_reference) {
		c_curve_builder builder;
		std::vector<s_pointf> points;
		size_t previous = 0;
		for (float zoom : { 1.f, 16.f, 64.f }) {
			points.clear();
			FGUI_CHECK(builder.quadratic(points, {}, { 40 * zoom, 32 * zoom }, { 48 * zoom, 0 }));
			FGUI_CHECK(points.size() > previous);
			previous = points.size();
			FGUI_CHECK(follows(points, [zoom](double t) {
				return s_sample{ zoom * (80 * t * (1 - t) + 48 * t * t), zoom * 64 * t * (1 - t) };
			}));
		}

		// the midpoint of this S lies on the chord
		const auto reference = [](double t) {
			const double y = 3 * t * (1 - t) * (1 - 2 * t) * 192;
			return s_sample{ 96 * t + 0.75 * y, y };
		};
		points.clear();
		FGUI_CHECK(builder.cubic(points, {}, { 176, 192 }, { -80, -192 }, { 96, 0 }));
		FGUI_CHECK(follows(points, reference));
		FGUI_CHECK(!follows({ points.front(), points.back() }, reference));
		const auto count = points.size();
		FGUI_CHECK(builder.quadratic(points, points.back(), { 97, 0 }, { 103, 0 }));
		FGUI_CHECK(points.size() == count + 1 && same(points.back(), { 103, 0 }));
	}

	FGUI_TEST(curve_arcs) {
		c_curve_builder builder;
		std::vector<s_pointf> points;
		for (const auto& arc : {
			s_device_arc{ { 4, 9 }, { 440, 280 }, { 396, 262 }, 0.37, -5.2 },
			s_device_arc{ { 12, 7 }, { 24, 0 }, { 0, -72 }, -1., 2 * turn },
			s_device_arc{ {}, {}, { 55, 67 }, 0., turn },
			s_device_arc{ { 524288, 524288 }, { 524288, 524288 }, { 524288, 523000 }, 0.7, 0.01 }
		}) {
			points.clear();
			FGUI_CHECK(builder.arc(points, arc));
			const auto reference = [&](double t) {
				const double a = arc.m_start + arc.m_sweep * t;
				return s_sample{ arc.m_center.m_x + arc.m_cos_axis.m_x * std::cos(a) + arc.m_sin_axis.m_x * std::sin(a),
					arc.m_center.m_y + arc.m_cos_axis.m_y * std::cos(a) + arc.m_sin_axis.m_y * std::sin(a) };
			};
			FGUI_CHECK(follows(points, reference));
			FGUI_CHECK(distance_to_segment(reference(0), points.front(), points.front()) < 0.1);
			FGUI_CHECK(distance_to_segment(reference(1), points.back(), points.back()) < 0.1);
			if (arc.m_sweep >= turn) FGUI_CHECK(same(points.front(), points.back()));
		}
		points.clear();
		FGUI_CHECK(builder.arc(points, { {}, { 100, 0 }, { 0, 50 }, 0., -turn }));
		FGUI_CHECK(points.size() > 2 && points[1].m_y < 0 && same(points.front(), points.back()));
		const auto count = points.size();
		FGUI_CHECK(builder.arc(points, { {}, { 100, 0 }, { 0, 50 }, 0., 0. }));
		FGUI_CHECK(builder.arc(points, { { 100, 0 }, {}, {}, 1., turn }));
		FGUI_CHECK(points.size() == count);
		points.clear();
		FGUI_CHECK(builder.arc(points, { {}, { 1, 0 }, { 0, 1 }, 0., 11 * turn }));
		FGUI_CHECK(points.size() > 2 && same(points.front(), points.back()));
	}

	FGUI_TEST(curve_reversal) {
		c_curve_builder builder;
		std::vector<s_pointf> points;
		FGUI_CHECK(builder.quadratic(points, {}, {}, {}));
		FGUI_CHECK(builder.cubic(points, {}, {}, {}, {}));
		FGUI_CHECK(points.size() == 1 && same(points.front(), {}));
		FGUI_CHECK(builder.quadratic(points, {}, { 100, 0 }, { 1, 0 }));
		FGUI_CHECK(follows(points, [](double t) { return s_sample{ 200 * t * (1 - t) + t * t, 0 }; }));
		points.clear();
		FGUI_CHECK(builder.cubic(points, {}, { 120, 0 }, { -120, 0 }, {}));
		FGUI_CHECK(follows(points, [](double t) { return s_sample{ 360 * t * (1 - t) * (1 - 2 * t), 0 }; }));
		FGUI_CHECK(points[1].m_x > 0 && points[points.size() - 2].m_x < 0);

		// cusp at t = 1/2
		points.clear();
		FGUI_CHECK(builder.cubic(points, { 60, -60 }, { -20, 60 }, { -20, -60 }, { 60, 60 }));
		FGUI_CHECK(follows(points, [](double t) {
			const double u = 2 * t - 1;
			return s_sample{ 60 * u * u, 60 * u * u * u };
		}));
	}

	FGUI_TEST(curve_limits) {
		c_curve_builder builder;
		std::vector<s_pointf> points{ { -1, 0 }, {} };
		const auto data = points.data();
		const auto nan = std::numeric_limits<float>::quiet_NaN();
		const auto inf = std::numeric_limits<float>::infinity();
		const auto huge = std::numeric_limits<float>::max();
		FGUI_CHECK(!builder.quadratic(points, {}, { nan, 1 }, {}));
		FGUI_CHECK(!builder.cubic(points, {}, {}, { 0, inf }, {}));
		FGUI_CHECK(!builder.cubic(points, {}, {}, {}, { huge, 1 }));
		FGUI_CHECK(!builder.quadratic(points, { 1, 0 }, {}, {}));
		FGUI_CHECK(!builder.arc(points, { {}, {}, { huge, 0 }, 0., 1. }));
		FGUI_CHECK(!builder.arc(points, { {}, {}, {}, nan, 0. }));
		FGUI_CHECK(!builder.arc(points, { {}, {}, {}, 0., -inf }));
		FGUI_CHECK(!builder.arc(points, { {}, {}, {}, 0., 17 * turn }));
		// only the bends near the two reversals need more than twelve splits
		const s_pointf axis{ 524288, 524288 };
		FGUI_CHECK(!builder.arc(points, { { -524288, -524288 }, axis, axis, 0., 4.75 }));
		FGUI_CHECK(points.data() == data && points.size() == 2 && same(points.front(), { -1, 0 }) && same(points.back(), {}));

		for (size_t i = points.size(); i < c_curve_builder::max_points - 1; ++i) {
			const auto last = points.back();
			FGUI_CHECK(builder.quadratic(points, last, last, { last.m_x + 1, 0 }));
		}
		const auto before = points;
		const auto a = points.back();
		FGUI_CHECK(!builder.cubic(points, a, { 10, 120 }, { 20, 140 }, {}));
		FGUI_CHECK(!builder.arc(points, { a, {}, { 20, 42 }, 0., turn }));
		FGUI_CHECK(std::equal(points.begin(), points.end(), before.begin(), before.end(), same));
		FGUI_CHECK(builder.quadratic(points, a, a, {}));
		FGUI_CHECK(!builder.quadratic(points, {}, {}, a));
		FGUI_CHECK(points.size() == c_curve_builder::max_points && same(points.back(), {}));
	}

	double area(const s_path_mesh& mesh) {
		const auto& v = mesh.m_vertices;
		const auto& indices = mesh.m_indices;
		FGUI_CHECK(!indices.empty() && indices.size() % 3 == 0 && indices.size() <= s_path_mesh::max_indices);
		FGUI_CHECK(!v.empty() && v.size() <= s_path_mesh::max_vertices);
		const auto& bounds = mesh.m_bounds;
		for (auto p : v) {
			FGUI_CHECK(std::isfinite(p.m_x) && std::isfinite(p.m_y));
			FGUI_CHECK(p.m_x >= bounds.m_left && p.m_x <= bounds.m_right && p.m_y >= bounds.m_top && p.m_y <= bounds.m_bottom);
		}
		double result = 0.;
		for (size_t i = 0; i < indices.size(); i += 3) {
			const auto a = v.at(indices[i]), b = v.at(indices[i + 1]), c = v.at(indices[i + 2]);
			const double twice = (double(b.m_x) - a.m_x) * (double(c.m_y) - a.m_y) - (double(b.m_y) - a.m_y) * (double(c.m_x) - a.m_x);
			FGUI_CHECK(twice > 0.);
			result += 0.5 * twice;
		}
		return result;
	}

	bool same_mesh(const s_path_mesh& a, const s_path_mesh& b) {
		return a.m_indices == b.m_indices && std::equal(a.m_vertices.begin(), a.m_vertices.end(), b.m_vertices.begin(), b.m_vertices.end(), same) &&
			a.m_bounds.m_left == b.m_bounds.m_left && a.m_bounds.m_right == b.m_bounds.m_right &&
			a.m_bounds.m_top == b.m_bounds.m_top && a.m_bounds.m_bottom == b.m_bounds.m_bottom;
	}

	FGUI_TEST(curve_fill) {
		s_path_mesh mesh;
		std::vector<s_pointf> elbow{ {}, { 6, 0 }, { 6, 2 }, { 2, 2 }, { 2, 2 }, { 2, 6 }, { 0, 6 }, {} };
		for (auto& p : elbow) p.m_x -= 0.25f;
		FGUI_CHECK(fill_path({ elbow }, fill_rule::even_odd, mesh));
		FGUI_CHECK(area(mesh) == 20. && mesh.m_bounds.m_left == -0.25f && mesh.m_bounds.m_right == 5.75f);
		std::reverse(elbow.begin(), elbow.end());
		FGUI_CHECK(fill_path({ elbow }, fill_rule::nonzero, mesh));
		FGUI_CHECK(area(mesh) == 20.);

		c_curve_builder builder;
		std::vector<s_pointf> ellipse;
		FGUI_CHECK(builder.arc(ellipse, { { 50, 50 }, { 30, 0 }, { 0, 20 }, 0., -turn }));
		FGUI_CHECK(fill_path({ ellipse }, fill_rule::nonzero, mesh));
		FGUI_CHECK(std::abs(area(mesh) - 300 * turn) < 15.);
	}

	FGUI_TEST(curve_winding) {
		const std::vector<s_pointf> outer{ {}, { 10, 0 }, { 10, 10 }, { 0, 10 } };
		std::vector<s_pointf> inner{ { 2, 2 }, { 8, 2 }, { 8, 8 }, { 2, 8 } };
		s_path_mesh mesh;
		FGUI_CHECK(fill_path({ inner, outer }, fill_rule::even_odd, mesh));
		FGUI_CHECK(area(mesh) == 64.);
		FGUI_CHECK(fill_path({ inner, outer }, fill_rule::nonzero, mesh));
		FGUI_CHECK(area(mesh) == 100.);
		std::reverse(inner.begin(), inner.end());
		for (auto rule : { fill_rule::nonzero, fill_rule::even_odd }) {
			FGUI_CHECK(fill_path({ outer, inner }, rule, mesh));
			FGUI_CHECK(area(mesh) == 64.);
			FGUI_CHECK(fill_path({ inner, { { 4, 4 }, { 6, 4 }, { 6, 6 }, { 4, 6 } }, outer, { { -2, 0 }, { -1, 0 }, { -1, 2 } } }, rule, mesh));
			FGUI_CHECK(area(mesh) == 69.);
		}
	}

	FGUI_TEST(curve_topology) {
		const std::vector<s_pointf> box{ {}, { 4, 0 }, { 4, 4 }, { 0, 4 } };
		const std::vector<s_pointf> crossing{ {}, { 6, 4 }, { 0, 4 }, { 4, 0 } };
		s_path_mesh mesh;
		FGUI_CHECK(fill_path({ box }, fill_rule::nonzero, mesh));
		const auto before = mesh;
		for (auto rule : { fill_rule::nonzero, fill_rule::even_odd }) {
			FGUI_CHECK(!fill_path({ crossing }, rule, mesh));
			FGUI_CHECK(!fill_path({ box, box }, rule, mesh));
			FGUI_CHECK(!fill_path({ box, { { 2, 2 }, { 6, 2 }, { 6, 6 } } }, rule, mesh));
			FGUI_CHECK(!fill_path({ box, { { 1, 1 }, { 4, 2 }, { 1, 3 } } }, rule, mesh));
			FGUI_CHECK(!fill_path({ { {}, { 4, 0 }, { 2, 0 }, { 2, 3 } } }, rule, mesh));
			FGUI_CHECK(!fill_path({ { {}, {}, { 1, 1 } } }, rule, mesh));
		}
		FGUI_CHECK(!stroke_path(crossing, {}, mesh));
		FGUI_CHECK(!stroke_path({ {}, { 4, 0 }, { 1, 0 } }, {}, mesh));
		FGUI_CHECK(!stroke_path({ {}, { 4, 0 }, { 4, 0.5f }, { 0, 0.5f } }, {}, mesh));
		s_stroke_style thin;
		thin.m_width = 0.001f;
		FGUI_CHECK(!stroke_path({ {}, { 1000000, 1000000 } }, thin, mesh));
		FGUI_CHECK(same_mesh(before, mesh));
	}

	FGUI_TEST(curve_caps) {
		const std::vector<s_pointf> line{ { 10, 3 }, { 10, 3 }, { 20, 3 } };
		s_path_mesh mesh;
		s_stroke_style style;
		style.m_width = 4;
		FGUI_CHECK(stroke_path(line, style, mesh));
		FGUI_CHECK(area(mesh) == 40. && mesh.m_bounds.m_left == 10 && mesh.m_bounds.m_right == 20);
		style.m_cap = line_cap::square;
		FGUI_CHECK(stroke_path(line, style, mesh));
		FGUI_CHECK(area(mesh) == 56. && mesh.m_bounds.m_left == 8 && mesh.m_bounds.m_right == 22);
		style.m_cap = line_cap::round;
		FGUI_CHECK(stroke_path(line, style, mesh));
		FGUI_CHECK(std::abs(area(mesh) - (40 + 2 * turn)) < 1.5);
		FGUI_CHECK(mesh.m_bounds.m_left == 8 && mesh.m_bounds.m_right == 22 && mesh.m_bounds.m_top == 1 && mesh.m_bounds.m_bottom == 5);

		style.m_width = 2;
		for (float x : { 0.5f, 10.f }) {
			const float y = 10.5f - x;
			std::vector<s_pointf> elbow{ {}, { x, 0 }, { x, y } };
			style.m_cap = line_cap::square;
			FGUI_CHECK(stroke_path(elbow, style, mesh));
			FGUI_CHECK(area(mesh) == 25. && mesh.m_bounds.m_left == -1 && mesh.m_bounds.m_top == -1);
			FGUI_CHECK(mesh.m_bounds.m_right == x + 1 && mesh.m_bounds.m_bottom == y + 1);
			const auto forward = mesh;
			std::reverse(elbow.begin(), elbow.end());
			FGUI_CHECK(stroke_path(elbow, style, mesh) && same_mesh(forward, mesh));
			style.m_cap = line_cap::butt;
			FGUI_CHECK(!stroke_path(elbow, style, mesh) && same_mesh(forward, mesh));
		}
		style.m_cap = line_cap::square;
		FGUI_CHECK(!stroke_path({ {}, { 0.5f, 0 }, { -9.5f, 10 } }, style, mesh));
	}

	FGUI_TEST(curve_joins) {
		s_path_mesh mesh;
		s_stroke_style style;
		style.m_width = 2;
		const std::vector<s_pointf> elbow{ {}, { 10, 0 }, { 10, 10 } };
		FGUI_CHECK(stroke_path(elbow, style, mesh));
		FGUI_CHECK(area(mesh) == 40.);
		style.m_join = line_join::round;
		FGUI_CHECK(stroke_path(elbow, style, mesh));
		FGUI_CHECK(area(mesh) > 39.5 && area(mesh) < 40.);
		style.m_join = line_join::bevel;
		FGUI_CHECK(stroke_path(elbow, style, mesh));
		FGUI_CHECK(area(mesh) == 39.5);

		const std::vector<s_pointf> acute{ {}, { 100, 0 }, { 20, 20 } };
		FGUI_CHECK(stroke_path(acute, style, mesh));
		const auto bevel = mesh;
		style.m_join = line_join::miter;
		FGUI_CHECK(stroke_path(acute, style, mesh));
		FGUI_CHECK(same_mesh(bevel, mesh) && mesh.m_bounds.m_right < 101);
		style.m_miter_limit = 10;
		FGUI_CHECK(stroke_path(acute, style, mesh));
		FGUI_CHECK(area(mesh) > area(bevel) && mesh.m_bounds.m_right > 108 && mesh.m_bounds.m_right < 109);
		style.m_closed = true;
		FGUI_CHECK(stroke_path({ {}, { 10, 0 }, { 10, 10 }, { 0, 10 }, {} }, style, mesh));
		FGUI_CHECK(area(mesh) == 80.);
	}

	FGUI_TEST(curve_mesh_limits) {
		const auto nan = std::numeric_limits<float>::quiet_NaN();
		const auto inf = std::numeric_limits<float>::infinity();
		const std::vector<s_pointf> line{ {}, { 4, 0 } };
		s_path_mesh mesh;
		FGUI_CHECK(stroke_path(line, {}, mesh));
		const auto before = mesh;
		for (float bad : { nan, inf, std::numeric_limits<float>::max() }) {
			FGUI_CHECK(!fill_path({ { {}, { 4, 1 }, { 2, bad } } }, fill_rule::nonzero, mesh));
			FGUI_CHECK(!stroke_path({ { bad, 0 }, { 4, 1 } }, {}, mesh));
		}
		for (float bad : { nan, inf, 0.f, -1.f }) {
			s_stroke_style style;
			style.m_width = bad;
			FGUI_CHECK(!stroke_path(line, style, mesh));
			style.m_width = 1;
			style.m_miter_limit = bad;
			FGUI_CHECK(!stroke_path(line, style, mesh));
		}
		FGUI_CHECK(!fill_path({ { {}, { 1, 0 }, { 0, 1 } } }, static_cast<fill_rule>(255), mesh));
		s_stroke_style style;
		style.m_cap = static_cast<line_cap>(255);
		FGUI_CHECK(!stroke_path(line, style, mesh));
		style.m_cap = line_cap::butt;
		style.m_join = static_cast<line_join>(255);
		FGUI_CHECK(!stroke_path(line, style, mesh));
		std::vector<s_pointf> many(c_curve_builder::max_points);
		many.insert(many.end(), { { 4, 0 }, { 4, 4 } });
		FGUI_CHECK(!fill_path({ many }, fill_rule::even_odd, mesh));
		FGUI_CHECK(!stroke_path(many, {}, mesh));
		std::vector<std::vector<s_pointf>> bars;
		// staggered endpoints give 1 + 2 + ... + 128 + ... + 2 + 1 trapezoids
		for (int i = 0; i < 128; ++i) {
			const float y = float(i), x = 2 * y;
			bars.push_back({ { x, y }, { x + 1, y }, { x + 1, y + 1024 }, { x, y + 1024 } });
		}
		FGUI_CHECK(same_mesh(before, mesh));
		FGUI_CHECK(fill_path(bars, fill_rule::even_odd, mesh));
		FGUI_CHECK(area(mesh) == 128. * 1024. && mesh.m_vertices.size() == s_path_mesh::max_vertices);
		FGUI_CHECK(mesh.m_indices.size() == s_path_mesh::max_indices && mesh.m_indices.back() == 65535);
		const auto full = mesh;
		bars.push_back({ { 256, 128 }, { 257, 128 }, { 257, 1152 }, { 256, 1152 } });
		FGUI_CHECK(!fill_path(bars, fill_rule::even_odd, mesh));
		FGUI_CHECK(same_mesh(full, mesh));
	}
}
