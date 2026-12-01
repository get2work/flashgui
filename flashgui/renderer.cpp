#include "pch.h"
#include "include/flashgui.h"
#include "backend.h"
#include "fonts.h"

#define STB_IMAGE_IMPLEMENTATION
#include "images/stb_image.h"

using namespace fgui;

LRESULT CALLBACK hk::window_procedure(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
	if (window) {
		if (window->window_proc(hwnd, msg, wparam, lparam))
			return true;
	}
	return DefWindowProcW(hwnd, msg, wparam, lparam);
}

namespace {
	void log_error(const std::string& what) {
		const std::string msg = "[flashgui] " + what + "\n";
		OutputDebugStringA(msg.c_str());
		std::cerr << msg;
	}

	// the sdf shapes measure inside a positive box, a negative size spans pos + size..pos instead
	void normalise_box(vec2i& pos, vec2i& size) {
		if (size.x < 0) {
			pos.x += size.x;
			size.x = -size.x;
		}
		if (size.y < 0) {
			pos.y += size.y;
			size.y = -size.y;
		}
	}

	const char* image_error() {
		const char* reason = stbi_failure_reason();
		return reason ? reason : "unknown reason";
	}

	// malformed sequences come back as U+FFFD, which draws as the fallback glyph
	uint32_t decode_utf8(std::string_view text, size_t& i) {
		const uint8_t lead = static_cast<uint8_t>(text[i++]);
		if (lead < 0x80)
			return lead;

		const int extra = lead >= 0xF0 ? 3 : lead >= 0xE0 ? 2 : lead >= 0xC0 ? 1 : 0;
		if (extra == 0 || lead >= 0xF8)
			return 0xFFFD;

		uint32_t cp = lead & (0x3F >> extra);
		for (int k = 0; k < extra; ++k) {
			if (i >= text.size() || (static_cast<uint8_t>(text[i]) & 0xC0) != 0x80)
				return 0xFFFD;
			cp = (cp << 6) | (static_cast<uint8_t>(text[i++]) & 0x3F);
		}
		return cp;
	}

	// the one layout pass behind draw_text and measure_text. emit(glyph, pen_x, line_top) per drawn codepoint, relative to the text's pos
	template <typename fn>
	vec2f layout_text(const s_font_atlas& atlas, std::string_view text, fn&& emit) {
		const float tab = 4.f * atlas.glyph(' ').advance;

		float pen_x = 0.f;
		float width = 0.f;
		int line_top = 0;

		for (size_t i = 0; i < text.size();) {
			const uint32_t cp = decode_utf8(text, i);

			if (cp == '\n') {
				width = (std::max)(width, pen_x);
				pen_x = 0.f;
				line_top += atlas.line_height;
			}
			else if (cp == '\t') {
				if (tab > 0.f)
					pen_x = (std::floor(pen_x / tab) + 1.f) * tab;
			}
			else if (cp != '\r') {
				const s_font_glyph_info& glyph = atlas.glyph(cp);
				emit(glyph, pen_x, line_top);
				pen_x += glyph.advance;
			}
		}

		return { (std::max)(width, pen_x), static_cast<float>(line_top + atlas.line_height) };
	}
}

c_renderer::c_renderer(std::unique_ptr<c_backend> backend) : m_backend(std::move(backend)) {}

c_renderer::~c_renderer() {
	if (m_backend)
		m_backend->shutdown();
}

// throws, fgui::initialize reports it
void c_renderer::initialize() {
	m_fonts = std::make_unique<c_fonts>();
	m_fonts->initialize(m_backend.get());

	update_target_rect();
}

void c_renderer::update_target_rect() {
	const auto width = m_backend->get_width();
	const auto height = m_backend->get_height();
	m_target_rect = { 0, 0, static_cast<int32_t>(width), static_cast<int32_t>(height) };

	// attached windows don't receive WM_SIZE here
	if (window && !window->m_owns_window && width && height && (window->width != width || window->height != height))
		window->set_size(width, height);
}

void c_renderer::release_resources() {
	m_backend->release_resources();
}

void c_renderer::create_resources() {
	m_backend->resize(window->width, window->height);
}

int c_renderer::get_fps() const {
	return m_fps;
}

void c_renderer::wait_for_gpu() {
	m_backend->wait_for_gpu();
}

void c_renderer::begin_frame() {
	// the last frame never reached end_frame (an exception in between): nothing of it is drawn, the backend closes its list
	if (m_frame_open) {
		m_draw_list.clear();
		destroy_released_textures();
		input.end_frame(); // its edges must not last into this frame too
	}

	// this frame's input, whatever the sources pushed since the last frame
	input.begin_frame();

	auto now = std::chrono::steady_clock::now();

	++m_frame_count;

	if (now - m_last_fps_update >= std::chrono::seconds(1)) {
		m_fps = static_cast<int>(m_frame_count);
		m_frame_count = 0;
		m_last_fps_update = now;
	}

	// latch WM_SIZE before begin_frame so a later message cannot change which frame is skipped
	m_skip_frame = window->needs_resize();

	m_backend->begin_frame();

	// a size change after this point is handled next frame
	if (m_skip_frame) {
		m_backend->abandon_frame();
		window->resize_complete();
	}

	update_target_rect();
	m_clip_stack.clear();
	m_frame_open = true;
}

//TODO: optimize by multithreading upload and draw calls, optimize draws as well
void c_renderer::end_frame() {
	if (!m_skip_frame) {
		m_backend->submit(m_draw_list);
		m_backend->end_frame();
	}

	m_draw_list.clear();
	m_frame_open = false;
	destroy_released_textures();

	input.end_frame();
}

void c_renderer::abandon_frame() {
	if (!m_frame_open)
		return;

	m_backend->abandon_frame();
	m_draw_list.clear();
	m_frame_open = false;
	destroy_released_textures();

	input.end_frame();
}

void c_renderer::release_texture(texture_handle texture) {
	if (!texture)
		return;

	// this frame's draw list may still reference it, and a mid-frame load must not get its slot
	if (m_frame_open)
		m_released_textures.push_back(texture);
	else
		m_backend->destroy_texture(texture);
}

void c_renderer::destroy_released_textures() {
	for (texture_handle texture : m_released_textures)
		m_backend->destroy_texture(texture);

	m_released_textures.clear();
}

void c_renderer::post_present() {
	m_backend->post_present();
}

void c_renderer::push_instance(const s_shape_instance& instance, texture_handle texture) {
	const s_rect& scissor = m_clip_stack.empty() ? m_target_rect : m_clip_stack.back();

	// fully clipped, it would only add a draw with an empty scissor
	if (scissor.empty())
		return;

	m_draw_list.push(instance, texture, scissor);
}

font_handle c_renderer::get_font(std::wstring_view family, int size_px, DWRITE_FONT_WEIGHT weight, DWRITE_FONT_STYLE style) {
	return m_fonts->get_or_create_font(family, weight, style, size_px);
}

void c_renderer::unload_font(font_handle font) {
	release_texture(m_fonts->unload_font(font));
}

void c_renderer::push_clip_rect(vec2i pos, vec2i size) {
	const s_rect rect{ pos.x, pos.y, pos.x + size.x, pos.y + size.y };
	const s_rect& parent = m_clip_stack.empty() ? m_target_rect : m_clip_stack.back();

	m_clip_stack.push_back(rect.intersect(parent));
}

void c_renderer::pop_clip_rect() {
	if (!m_clip_stack.empty())
		m_clip_stack.pop_back();
}

std::vector<std::wstring> c_renderer::get_font_families() const {
	return m_fonts->enumerate_families();
}

void c_renderer::draw_quad(vec2i pos, vec2i size, DirectX::XMFLOAT4 clr, float rotation) {
	if (m_skip_frame)
		return;
	normalise_box(pos, size);
	push_instance(s_shape_instance(pos, size, clr, rotation, 0.f, shape_type::quad));
}

void c_renderer::draw_line(vec2i start, vec2i end, DirectX::XMFLOAT4 clr, float width) {
	if (m_skip_frame || width <= 0.f)
		return;

	const float centre = (std::lround(width) & 1) ? 0.5f : 0.f;
	const DirectX::XMFLOAT4 endpoints(start.x + centre, start.y + centre, end.x + centre, end.y + centre);

	// the segment's box grown by the cap radius and a pixel for anti-aliasing, the pixel shader measures against the endpoints
	const float reach = 0.5f * (std::max)(width, 1.f) + 1.f;
	const vec2i min_corner(static_cast<int>(std::floor((std::min)(endpoints.x, endpoints.z) - reach)),
		static_cast<int>(std::floor((std::min)(endpoints.y, endpoints.w) - reach)));
	const vec2i max_corner(static_cast<int>(std::ceil((std::max)(endpoints.x, endpoints.z) + reach)),
		static_cast<int>(std::ceil((std::max)(endpoints.y, endpoints.w) + reach)));

	push_instance(s_shape_instance(min_corner, max_corner - min_corner, clr, 0.f, width, shape_type::line, { 0.f, 0.f, 1.f, 1.f }, endpoints));
}

void c_renderer::draw_quad_outline(vec2i pos, vec2i size, DirectX::XMFLOAT4 clr, float width, float rotation) {
	if (m_skip_frame || width <= 0.f)
		return;
	normalise_box(pos, size);
	push_instance(s_shape_instance(pos, size, clr, rotation, width, shape_type::quad_outline));
}

void c_renderer::draw_circle(vec2i pos, vec2i size, DirectX::XMFLOAT4 clr, float angle) {
	if (m_skip_frame)
		return;
	normalise_box(pos, size);
	push_instance(s_shape_instance(pos, size, clr, angle, 0.f, shape_type::circle));
}

void c_renderer::draw_circle_outline(vec2i pos, vec2i size, DirectX::XMFLOAT4 clr, float angle, float width) {
	if (m_skip_frame || width <= 0.f)
		return;
	normalise_box(pos, size);
	push_instance(s_shape_instance(pos, size, clr, angle, width, shape_type::circle_outline));
}

void c_renderer::draw_text(std::string_view text, vec2i pos, const wchar_t* font_family, int px_size, DirectX::XMFLOAT4 clr, DWRITE_FONT_WEIGHT weight, DWRITE_FONT_STYLE style) {
	if (m_skip_frame || !font_family)
		return;
	draw_text(text, pos, get_font(font_family, px_size, weight, style), clr);
}

void c_renderer::draw_text(std::string_view text, vec2i pos, font_handle font, DirectX::XMFLOAT4 clr) {
	if (m_skip_frame)
		return;

	// unknown or failed font
	const s_font_atlas* atlas = m_fonts->find_atlas(font);
	if (!atlas)
		return;

	const int baseline = pos.y + atlas->ascent;

	layout_text(*atlas, text, [&](const s_font_glyph_info& glyph, float pen_x, int line_top) {
		if (glyph.w == 0)
			return;

		// whole pixels, so the point sampled atlas maps texel to pixel
		const vec2i ink(pos.x + static_cast<int>(std::lround(pen_x)) + glyph.bearing_x, baseline + line_top + glyph.bearing_y);

		push_instance(s_shape_instance(ink, vec2i(glyph.w, glyph.h), clr, 0.f, 0.f, shape_type::text_quad,
			DirectX::XMFLOAT4(glyph.u0, glyph.v0, glyph.u1, glyph.v1)), atlas->texture);
	});
}

void c_renderer::draw_triangle(vec2i p1, vec2i p2, vec2i p3, DirectX::XMFLOAT4 clr) {
	if (m_skip_frame)
		return;

	// bounding box plus a pixel for anti-aliasing, the pixel shader tests against the vertices
	const vec2i min_corner(std::min({ p1.x, p2.x, p3.x }) - 1, std::min({ p1.y, p2.y, p3.y }) - 1);
	const vec2i max_corner(std::max({ p1.x, p2.x, p3.x }) + 1, std::max({ p1.y, p2.y, p3.y }) + 1);

	push_instance(s_shape_instance(
		min_corner, max_corner - min_corner, clr,
		0.f, 0.f,
		shape_type::triangle,
		DirectX::XMFLOAT4(
			static_cast<float>(p1.x), static_cast<float>(p1.y),
			static_cast<float>(p2.x), static_cast<float>(p2.y)
		),
		DirectX::XMFLOAT4(static_cast<float>(p3.x), static_cast<float>(p3.y), 0.f, 0.f)
	));
}

image_handle c_renderer::upload_image(uint8_t* rgba_pixels, uint32_t width, uint32_t height) {
	// callers and stb hand straight alpha, the blend state is premultiplied (and linear filtering wants it too)
	const size_t bytes = size_t(width) * size_t(height) * 4ull;
	for (size_t i = 0; i < bytes; i += 4) {
		const uint32_t a = rgba_pixels[i + 3];
		for (size_t c = 0; c < 3; ++c)
			rgba_pixels[i + c] = static_cast<uint8_t>((rgba_pixels[i + c] * a + 127) / 255);
	}

	return m_backend->create_texture(width, height, rgba_pixels);
}

image_handle c_renderer::load_image(const uint8_t* rgba_pixels, uint32_t width, uint32_t height) {
	// the backend reports the bad arguments
	if (!rgba_pixels || width == 0 || height == 0)
		return m_backend->create_texture(width, height, rgba_pixels);

	std::vector<uint8_t> pixels(rgba_pixels, rgba_pixels + size_t(width) * size_t(height) * 4ull);
	return upload_image(pixels.data(), width, height);
}

void c_renderer::unload_image(image_handle img) {
	release_texture(img);
}

void c_renderer::draw_image(image_handle img, vec2i pos, vec2i size, DirectX::XMFLOAT4 tint) {
	if (m_skip_frame)
		return;

	// 0 is a failed load, drawing it would bind the white texture
	if (!img)
		return;

	// Full UV rect [0,0]->[1,1] covers the entire image texture
	push_instance(s_shape_instance(
		pos, size, tint,
		0.f, 0.f,
		shape_type::image_quad,
		DirectX::XMFLOAT4(0.f, 0.f, 1.f, 1.f)
	), img);
}

vec2f c_renderer::measure_text(std::string_view text, font_handle font) const {
	const s_font_atlas* atlas = m_fonts->find_atlas(font);
	if (!atlas)
		return {};

	return layout_text(*atlas, text, [](const s_font_glyph_info&, float, int) {});
}

vec2f c_renderer::measure_text(std::string_view text, const wchar_t* font_family, int px_size, DWRITE_FONT_WEIGHT weight, DWRITE_FONT_STYLE style) const {
	if (!font_family)
		return {};
	return measure_text(text, m_fonts->get_or_create_font(font_family, weight, style, px_size));
}

image_handle c_renderer::load_image(const std::string& path)
{
	int w, h, ch;
	uint8_t* data = stbi_load(path.c_str(), &w, &h, &ch, 4); // always rgba, whatever the file has

	if (!data) {
		log_error("Failed to load image " + path + ": " + image_error());
		return 0;
	}

	image_handle handle = upload_image(data, static_cast<uint32_t>(w), static_cast<uint32_t>(h));

	stbi_image_free(data);

	return handle;
}

image_handle c_renderer::load_image_from_memory(const unsigned char* img_data, int img_size)
{
	if (!img_data || img_size <= 0) {
		log_error("load_image_from_memory: no data");
		return 0;
	}

	int w, h, ch;
	uint8_t* data = stbi_load_from_memory(
		img_data, img_size,
		&w, &h, &ch, 4); // force RGBA

	if (!data) {
		log_error(std::string("Failed to decode an image from memory: ") + image_error());
		return 0;
	}

	image_handle handle = upload_image(data, static_cast<uint32_t>(w), static_cast<uint32_t>(h));
	stbi_image_free(data);

	return handle;
}
