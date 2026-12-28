#include "test.h"
#include "../flashgui/curves.h"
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
}
