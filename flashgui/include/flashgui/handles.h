#pragma once
#include <cstdint>

namespace fgui {
	// 0 is the failure value for every handle. untextured draws use texture 0, the backend binds a 1x1 white texture for it
	// and a transparent one for a destroyed texture
	using texture_handle = uint16_t;
	using font_handle = uint16_t;

	// textures that can exist at once, images and font atlases share them. the white and transparent ones are not counted
	constexpr uint32_t texture_capacity = 254;

	// images are plain backend textures
	using image_handle = texture_handle;
}
