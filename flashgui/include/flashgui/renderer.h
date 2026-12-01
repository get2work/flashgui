#pragma once
#include <Windows.h>
#include <dwrite.h>
#include <DirectXMath.h>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "draw_list.h"
#include "handles.h"
#include "vec2.h"

namespace fgui {
	class c_backend;
	class c_fonts;

	class c_renderer {
	public:
		/*
		* @param backend - an initialized backend, owned by the renderer from here on.
		*/
		explicit c_renderer(std::unique_ptr<c_backend> backend);

		~c_renderer();

		void initialize();

		void begin_frame();
		void end_frame();
		void post_present();

		// drops an open frame without drawing it, for an exception between begin_frame and end_frame, an external swapchain can
		// be resized right after. no gpu wait, unless an image or font was unloaded in that frame: its texture is freed here,
		// which waits for the queue
		void abandon_frame();

		void wait_for_gpu();

		// around a resize of a swapchain the caller owns: release before ResizeBuffers, create after it
		void release_resources();
		void create_resources();

		// draw functions, none of them throws. colours are straight alpha, filled shapes cover their pixels exactly at integer
		// positions. a negative size spans pos + size..pos (an image is mirrored along that axis), a stroke width <= 0 draws nothing
		void draw_quad(vec2i pos, vec2i size, DirectX::XMFLOAT4 clr, float rotation = 0.f);
		// the stroke lies inside pos..pos+size
		void draw_quad_outline(vec2i pos, vec2i size, DirectX::XMFLOAT4 clr, float width = 1.f, float rotation = 0.f);
		// round caps. odd widths run through the endpoint pixels' centres (both drawn), even widths along the grid lines
		void draw_line(vec2i start, vec2i end, DirectX::XMFLOAT4 clr, float width = 1.f);
		// the ellipse inscribed in pos..pos+size, angle rotates it about the centre
		void draw_circle(vec2i pos, vec2i size, DirectX::XMFLOAT4 clr, float angle = 0.f);
		void draw_circle_outline(vec2i pos, vec2i size, DirectX::XMFLOAT4 clr, float angle = 0.f, float width = 1.f);

		/*
		* @param text - utf-8, '\n' starts a new line and '\t' goes to the next stop of four spaces.
		* @param pos - top-left of the first line box, the baseline sits the font's ascent below it.
		* @brief Codepoints outside U+0020..U+00FF or missing from the font draw as '?'.
		*/
		void draw_text(std::string_view text, vec2i pos, const wchar_t* font_family, int px_size, DirectX::XMFLOAT4 clr, DWRITE_FONT_WEIGHT = DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE = DWRITE_FONT_STYLE_NORMAL);
		void draw_text(std::string_view text, vec2i pos, font_handle font, DirectX::XMFLOAT4 clr);
		void draw_triangle(vec2i p1, vec2i p2, vec2i p3, DirectX::XMFLOAT4 clr);
		void draw_image(image_handle img, vec2i pos, vec2i size, DirectX::XMFLOAT4 tint = { 1.f, 1.f, 1.f, 1.f });

		// size of the box draw_text fills from pos: widest line's pen advance by line count * line height
		vec2f measure_text(std::string_view text, font_handle font) const;
		vec2f measure_text(std::string_view text, const wchar_t* font_family, int px_size, DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE style = DWRITE_FONT_STYLE_NORMAL) const;
		
		// Clip rect stack for scrollable panels, nested clips intersect with their parent
		void push_clip_rect(vec2i pos, vec2i size);
		void pop_clip_rect();

		// Load a straight alpha RGBA image (4 bytes per pixel) and return a handle for drawing, 0 on failure
		image_handle load_image(const uint8_t* rgba_pixels, uint32_t width, uint32_t height);

		// decodes to RGBA, 0 (logged) when the file cannot be read or decoded
		image_handle load_image(const std::string& path);

		// an encoded image (png, jpg, ...) in memory, 0 (logged) when it cannot be decoded
		image_handle load_image_from_memory(const unsigned char* img_data, int img_size);

		// between begin_frame and end_frame the image still draws this frame and is freed after its submit, otherwise it is
		// freed once the gpu stops reading it; the handle may be handed out again
		void unload_image(image_handle img);
		
		// 0 when the family is missing, size_px <= 0, the glyphs do not fit a 4096x4096 atlas, or no texture is free (fonts
		// and images share fgui::texture_capacity, 254). a font that cannot be built is remembered and not retried; one that
		// found no free texture is retried once an image or font is unloaded (from the frame after the unload)
		font_handle get_font(std::wstring_view family,
			int size_px,
			DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL,
			DWRITE_FONT_STYLE style = DWRITE_FONT_STYLE_NORMAL);

		// frees the atlas like unload_image, text drawn with it earlier in the same frame still shows. fonts that
		// found no free texture build again from the next frame
		void unload_font(font_handle font);

		std::vector<std::wstring> get_font_families() const;

		int get_fps() const;
	private:

		enum shape_type : int {
			quad				= 0,
			quad_outline		= 1,
			circle				= 2,
			circle_outline		= 3,
			line				= 4,
			text_quad			= 5,
			triangle			= 6,
			image_quad			= 7
		};

		void update_target_rect();
		void push_instance(const s_shape_instance& instance, texture_handle texture = 0);

		// destroys the texture now, or after this frame's submit while a frame is open
		void release_texture(texture_handle texture);
		void destroy_released_textures();

		// premultiplies in place, then uploads
		image_handle upload_image(uint8_t* rgba_pixels, uint32_t width, uint32_t height);

		// immediate mode, rebuilt every frame and handed to the backend in end_frame
		s_draw_list m_draw_list;

		// skips drawing and submission on a standalone resize frame
		bool m_skip_frame = false;

		bool m_frame_open = false; // between begin_frame and end_frame
		std::vector<texture_handle> m_released_textures; // unloaded while a frame was open, destroyed after its submit

		s_rect m_target_rect; // whole render target, the scissor while no clip is pushed
		std::vector<s_rect> m_clip_stack; // each entry is already intersected with the one below it

		uint32_t m_frame_count = 0; // Total frame count this second
		int m_fps = 0; // FPS value
		std::chrono::steady_clock::time_point m_last_fps_update; // Last time FPS was updated

		friend struct s_backend_access;
		std::unique_ptr<c_backend> m_backend;
		std::unique_ptr<c_fonts> m_fonts; // declared after m_backend so it goes first, it keeps a pointer to the backend
	};
}
