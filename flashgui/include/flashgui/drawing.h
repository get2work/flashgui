#pragma once
#include <cstdint>
#include <optional>

#include "handles.h"

namespace fgui {
	struct s_pointf {
		float m_x = 0.f, m_y = 0.f;

		constexpr s_pointf() noexcept = default;
		constexpr s_pointf(float x, float y) noexcept : m_x(x), m_y(y) {}
	};

	/*
	* @brief Logical coordinates, identity by default. Each row multiplies (x, y, 1).
	* The factories build coefficients. The checked calls reject nonfinite or nearly singular transforms
	* (absolute determinant <= 1e-6 after dividing the linear part by its largest magnitude) and overflow.
	* They return false without changing out, which may also be an input.
	*/
	struct s_affine2d {
		double m_xx = 1., m_xy = 0., m_tx = 0.;
		double m_yx = 0., m_yy = 1., m_ty = 0.;

		static constexpr s_affine2d translation(double x, double y) noexcept { return { 1., 0., x, 0., 1., y }; }
		static constexpr s_affine2d scale(double x, double y) noexcept { return { x, 0., 0., 0., y, 0. }; }

		/*
		* @param radians - clockwise on screen, y down.
		* @param pivot - fixed point, the origin by default.
		*/
		static s_affine2d rotation(double radians, s_pointf pivot = {}) noexcept;

		/*
		* @brief Apply child first, then this transform.
		*/
		bool compose(const s_affine2d& child, s_affine2d& out) const noexcept;
		bool map(s_pointf point, s_pointf& out) const noexcept;
		bool inverse(s_affine2d& out) const noexcept;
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

	/*
	* @brief Logical units, corners as seen before rotation. Radii that do not fit are all reduced by the same factor.
	*/
	struct s_corner_radii {
		float m_top_left = 0.f, m_top_right = 0.f, m_bottom_right = 0.f, m_bottom_left = 0.f;

		constexpr s_corner_radii() noexcept = default;
		constexpr s_corner_radii(float all) noexcept : s_corner_radii(all, all, all, all) {}
		constexpr s_corner_radii(float top_left, float top_right, float bottom_right, float bottom_left) noexcept
			: m_top_left(top_left), m_top_right(top_right), m_bottom_right(bottom_right), m_bottom_left(bottom_left) {}
	};

	struct s_rounded_quad_desc {
		s_rectf m_bounds{};
		s_corner_radii m_radii{};
		s_color m_color{};
		std::optional<s_color> m_bottom_color{}; // the fill fades from m_color at the top edge to this at the bottom edge
		float m_border_width = 0.f; // inside the bounds, 0 for no border
		s_color m_border_color{}; // replaces the fill, which does not show through
		float m_rotation_radians = 0.f;
		pixel_snap m_snap = pixel_snap::none; // nearest also rounds the border width, to at least one pixel

		// too many fields to tell apart by position
		s_rounded_quad_desc() noexcept {}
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
		uint16_t m_weight = 400; // 1 through 999, 600 is semibold. the family's nearest face
	};

	/*
	* @brief Logical units. The baseline is m_ascent below the top of a line, capitals reach m_cap_height above it.
	*/
	struct s_text_metrics {
		float m_ascent = 0.f;
		float m_cap_height = 0.f;
		float m_line_height = 0.f;
	};

	enum class image_sampling : uint8_t { legacy_linear, linear, nearest };

	struct s_image_desc {
		image_handle m_image{};
		s_rectf m_bounds{};
		s_color m_tint{};
		pixel_snap m_snap = pixel_snap::none;

		// a part of the image in its own pixels, from its top left. empty: all of it. a reversed axis mirrors as in m_bounds, both
		// together do not. legacy_linear can mix neighbouring pixels when scaled or unsnapped. linear and nearest clamp
		// to the centres of the texels touched by the part.
		// the draw is ignored if the part reaches out of the image or has no area
		std::optional<s_rectf> m_source{};
		float m_rotation_radians = 0.f; // clockwise about the snapped destination centre
		image_sampling m_sampling = image_sampling::legacy_linear;
	};

	/*
	* @brief Margins from the source edges before mirroring, in image pixels. Nonnegative, leaving a positive centre.
	* Each pixel of a margin takes one logical unit. Opposite margins shrink together to fit each axis before snapping.
	* Source, tint and mirroring as for s_image_desc. Sampling applies separately to each cell.
	*/
	struct s_nine_slice_desc {
		image_handle m_image{};
		s_rectf m_bounds{};
		float m_left = 0.f, m_top = 0.f, m_right = 0.f, m_bottom = 0.f;
		s_color m_tint{};
		pixel_snap m_snap = pixel_snap::none;
		std::optional<s_rectf> m_source{};
		image_sampling m_sampling = image_sampling::legacy_linear;
	};
}
