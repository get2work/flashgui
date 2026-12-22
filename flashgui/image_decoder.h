#pragma once
#include <cstdint>
#include <memory>
#include <string>

namespace fgui::detail {
	struct s_image_deleter {
		void operator()(uint8_t* pixels) const noexcept;
	};

	struct s_decoded_image {
		std::unique_ptr<uint8_t[], s_image_deleter> m_pixels;
		uint32_t m_width = 0;
		uint32_t m_height = 0;
	};

	s_decoded_image decode_image_file(const std::string& path);
	s_decoded_image decode_image_memory(const unsigned char* img_data, int img_size);
}
