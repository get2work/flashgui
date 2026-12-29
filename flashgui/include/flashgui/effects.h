#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

#include "drawing.h"

namespace fgui {
	/*
	* @brief Static assets, tightly packed straight RGBA8 for load_image. Add the origin to the draw position.
	* Each side is 1..4096; all edges must fit int32. Calls replace out only on success, even if also an input.
	* At most 16 MiB of new pixels and 256 KiB of filter scratch per call. No transfer conversion.
	*/
	struct s_effect_image {
		static constexpr std::uint32_t max_side = 4096;
		static constexpr std::size_t max_pixels = 4194304;
		static constexpr std::uint32_t max_radius = 128;

		std::uint32_t m_width = 0, m_height = 0;
		std::vector<std::uint8_t> m_pixels;
		std::int32_t m_origin_x = 0, m_origin_y = 0;
	};

	struct s_gradient_stop {
		float m_position = 0.f;
		s_color m_color{};
	};

	/*
	* @brief Pixel centres (first at 0.5, 0.5), origin zero. Distinct endpoints or positive radius.
	* 2..256 nondecreasing stops in [0,1]. Extend end colors, interpolate premultiplied; last wins at a tie.
	*/
	bool linear_gradient(std::uint32_t width, std::uint32_t height, s_pointf start, s_pointf end,
		const std::vector<s_gradient_stop>& stops, s_effect_image& out) noexcept;
	bool radial_gradient(std::uint32_t width, std::uint32_t height, s_pointf center, float radius,
		const std::vector<s_gradient_stop>& stops, s_effect_image& out) noexcept;

	/*
	* @brief Separable tent, transparent exterior, padded by radius pixels. Radius zero copies exactly.
	*/
	bool blur_image(const s_effect_image& source, std::uint32_t radius, s_effect_image& out) noexcept;

	/*
	* @brief Source over its shifted, tent-filtered and tinted alpha. Pad to fit both. Transparent tint copies exactly.
	*/
	bool drop_shadow(const s_effect_image& source, std::uint32_t radius, std::int32_t offset_x, std::int32_t offset_y,
		s_color tint, s_effect_image& out) noexcept;

	/*
	* @brief Multiply source alpha by mask alpha, aligning origins. Zero outside mask. Repeat to nest.
	*/
	bool mask_image(const s_effect_image& source, const s_effect_image& mask, s_effect_image& out) noexcept;
}
