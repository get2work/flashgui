#pragma once
#include <cstddef>
#include <vector>

#include "include/flashgui/drawing.h"

namespace fgui {
	struct s_device_arc {
		s_pointf m_center, m_cos_axis, m_sin_axis; // center + cos(angle) * cos_axis + sin(angle) * sin_axis
		double m_start = 0., m_sweep = 0.; // radians, signed sweep
	};

	// device pixels only. an empty contour gets the start, otherwise its last point must match exactly.
	// no consecutive duplicates. false leaves the contour unchanged, including on allocation failure
	class c_curve_builder {
	public:
		static constexpr size_t max_points = 4096; // includes the existing contour
		static constexpr double tolerance = 0.25;

		bool quadratic(std::vector<s_pointf>& contour, s_pointf start, s_pointf control, s_pointf end) noexcept;
		bool cubic(std::vector<s_pointf>& contour, s_pointf start, s_pointf first, s_pointf second, s_pointf end) noexcept;
		bool arc(std::vector<s_pointf>& contour, const s_device_arc& arc) noexcept;

	private:
		std::vector<s_pointf> m_pending;
	};
}
