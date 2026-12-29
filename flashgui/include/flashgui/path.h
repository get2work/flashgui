#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

#include "drawing.h"

namespace fgui {
	/*
	* @brief Center + cos(angle) * cos_axis + sin(angle) * sin_axis in device pixels.
	* Start and signed sweep in radians, at most 1024 and 16 turns in magnitude respectively.
	*/
	struct s_device_arc {
		s_pointf m_center, m_cos_axis, m_sin_axis;
		double m_start = 0., m_sweep = 0.;
	};

	/*
	* @brief Append in device pixels, x right and y down. Each input component is limited to +/-524288.
	* An empty contour gets the start; otherwise its last point must match exactly. No consecutive duplicates added.
	* False leaves the contour unchanged, including on allocation failure or exceeding 12 levels of subdivision.
	*/
	class c_curve_builder {
	public:
		static constexpr std::size_t max_points = 4096; // includes the existing contour
		static constexpr double tolerance = 0.25;

		bool quadratic(std::vector<s_pointf>& contour, s_pointf start, s_pointf control, s_pointf end) noexcept;
		bool cubic(std::vector<s_pointf>& contour, s_pointf start, s_pointf first, s_pointf second, s_pointf end) noexcept;
		bool arc(std::vector<s_pointf>& contour, const s_device_arc& arc) noexcept;

	private:
		std::vector<s_pointf> m_pending;
	};

	enum class fill_rule : std::uint8_t { even_odd, nonzero };
	enum class line_cap : std::uint8_t { butt, square, round };
	enum class line_join : std::uint8_t { miter, bevel, round };

	struct s_stroke_style {
		float m_width = 1.f;
		float m_miter_limit = 4.f; // at least 1; bevel beyond this multiple of the half width
		line_cap m_cap = line_cap::butt;
		line_join m_join = line_join::miter;
		bool m_closed = false;
	};

	/*
	* @brief CPU triangle list, clockwise on screen. Device pixels, no snapping or antialiasing.
	* Both builders replace out on success and leave it unchanged on failure. At most 4096 input points
	* in total, including consecutive duplicates (ignored). Coordinates limited to +/-2097152 pixels.
	*/
	struct s_path_mesh {
		static constexpr std::size_t max_vertices = 65536;
		static constexpr std::size_t max_indices = 98304;

		std::vector<s_pointf> m_vertices;
		std::vector<std::uint16_t> m_indices;
		s_rectf m_bounds;
	};

	/*
	* @brief Implicitly close each simple contour. Nesting is allowed, touching or crossing edges are not.
	* Empty or degenerate contours, precision loss collapsing a span, and budget overruns fail.
	*/
	bool fill_path(const std::vector<std::vector<s_pointf>>& contours, fill_rule rule, s_path_mesh& out) noexcept;

	/*
	* @brief Center a stroke (width in (0, 2097152] pixels) on one simple contour. Closed strokes ignore caps.
	* The offset outlines must fit the same fill limits; reversals, crossings and collapsed offsets fail.
	*/
	bool stroke_path(const std::vector<s_pointf>& contour, const s_stroke_style& style, s_path_mesh& out) noexcept;
}
