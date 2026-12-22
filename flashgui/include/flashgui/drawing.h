#pragma once
#include <cstdint>

#include "handles.h"

namespace fgui {
	struct s_pointf {
		float m_x = 0.f, m_y = 0.f;

		constexpr s_pointf() noexcept = default;
		constexpr s_pointf(float x, float y) noexcept : m_x(x), m_y(y) {}
	};

	struct s_rectf {
		float m_left = 0.f, m_top = 0.f, m_right = 0.f, m_bottom = 0.f;

		s_rectf() noexcept {}

		/*
		* @param origin - first corner in logical units.
		* @param extent - signed width and height.
		* @return Directed edges, or an empty rectangle for nonfinite inputs or overflow.
		*/
		static s_rectf from_extent(s_pointf origin, s_pointf extent) noexcept;

		/*
		* @brief Keeps the two corners in the supplied order, including reversed axes.
		*/
		static s_rectf from_edges(float left, float top, float right, float bottom) noexcept {
			s_rectf bounds;
			bounds.m_left = left;
			bounds.m_top = top;
			bounds.m_right = right;
			bounds.m_bottom = bottom;
			return bounds;
		}

		// directed spans can exceed float range even with finite edges
		double width() const noexcept { return static_cast<double>(m_right) - m_left; }
		double height() const noexcept { return static_cast<double>(m_bottom) - m_top; }
		bool empty() const noexcept;

		/*
		* @param point - in the same coordinates as the rectangle, before any draw-time snapping.
		* @brief Only positive, finite rectangles contain points. Right and bottom edges are excluded.
		*/
		bool contains(s_pointf point) const noexcept {
			return !empty() && point.m_x >= m_left && point.m_x < m_right && point.m_y >= m_top && point.m_y < m_bottom;
		}
	};

	/*
	* @brief Straight RGBA in [0,1], opaque white by default. No transfer conversion.
	*/
	struct s_color {
		float m_r = 1.f, m_g = 1.f, m_b = 1.f, m_a = 1.f;

		constexpr s_color() noexcept = default;
		constexpr s_color(float r, float g, float b, float a = 1.f) noexcept : m_r(r), m_g(g), m_b(b), m_a(a) {}

		static constexpr s_color from_rgba8(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) noexcept {
			return { r / 255.f, g / 255.f, b / 255.f, a / 255.f };
		}
	};

	/*
	* @brief Nearest rounds device edges and vertices toward positive infinity on ties, before rotation.
	* Lines use pixel centres instead of edges when the nearest integer width is odd.
	*/
	enum class pixel_snap : uint8_t { none, nearest };

	struct s_fill_desc {
		s_rectf m_bounds{};
		s_color m_color{};
		float m_rotation_radians = 0.f;
		pixel_snap m_snap = pixel_snap::none;
	};

	struct s_outline_desc {
		s_rectf m_bounds{};
		s_color m_color{};
		float m_width = 1.f;
		float m_rotation_radians = 0.f;
		pixel_snap m_snap = pixel_snap::none;

		// require named width and rotation even in c++17
		s_outline_desc() noexcept {}
	};

	struct s_line_desc {
		s_pointf m_start{}, m_end{};
		s_color m_color{};
		float m_width = 1.f;
		pixel_snap m_snap = pixel_snap::none;
	};

	struct s_triangle_desc {
		s_pointf m_p1{}, m_p2{}, m_p3{};
		s_color m_color{};
		pixel_snap m_snap = pixel_snap::none;
	};

	struct s_text_desc {
		const wchar_t* m_family = nullptr; // borrowed for the call
		float m_size = 16.f;
		s_pointf m_pos{};
		s_color m_color{};
	};

	struct s_image_desc {
		image_handle m_image{};
		s_rectf m_bounds{};
		s_color m_tint{};
		pixel_snap m_snap = pixel_snap::none;
	};
}
