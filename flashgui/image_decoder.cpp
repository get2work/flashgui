#include "pch.h"
#include "image_decoder.h"

#define STB_IMAGE_IMPLEMENTATION
#include "images/stb_image.h"

namespace {
	void log_error(const std::string& what) {
		const std::string msg = "[flashgui] " + what + "\n";
		OutputDebugStringA(msg.c_str());
		std::cerr << msg;
	}

	const char* image_error() {
		const char* reason = stbi_failure_reason();
		return reason ? reason : "unknown reason";
	}
}

namespace fgui::detail {
	void s_image_deleter::operator()(uint8_t* pixels) const noexcept {
		stbi_image_free(pixels);
	}

	s_decoded_image decode_image_file(const std::string& path) {
		s_decoded_image image;
		int w, h, ch;
		image.m_pixels.reset(stbi_load(path.c_str(), &w, &h, &ch, 4));
		if (!image.m_pixels || w <= 0 || h <= 0) {
			log_error("Failed to load image " + path + ": " + image_error());
			return {};
		}

		image.m_width = static_cast<uint32_t>(w);
		image.m_height = static_cast<uint32_t>(h);
		return image;
	}

	s_decoded_image decode_image_memory(const unsigned char* img_data, int img_size) {
		if (!img_data || img_size <= 0) {
			log_error("load_image_from_memory: no data");
			return {};
		}

		s_decoded_image image;
		int w, h, ch;
		image.m_pixels.reset(stbi_load_from_memory(img_data, img_size, &w, &h, &ch, 4));
		if (!image.m_pixels || w <= 0 || h <= 0) {
			log_error(std::string("Failed to decode an image from memory: ") + image_error());
			return {};
		}

		image.m_width = static_cast<uint32_t>(w);
		image.m_height = static_cast<uint32_t>(h);
		return image;
	}
}
