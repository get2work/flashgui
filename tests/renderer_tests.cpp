#include "test.h"
#include <flashgui.h>
#include <flashgui_dx11.h>
#include "../flashgui/backend.h"
#include "../flashgui/image_decoder.h"
#include "../flashgui/resources.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <vector>

namespace {
	using namespace fgui;

	struct s_upload {
		uint32_t m_calls = 0;
		uint32_t m_width = 0;
		uint32_t m_height = 0;
		std::vector<uint8_t> m_pixels;
		std::vector<texture_handle> m_destroyed;
		bool m_refuse = false;
		bool m_stop = false; // the upload itself stops the context
	};

	class c_recording_backend : public c_backend {
	public:
		c_recording_backend(std::vector<s_draw_list>& frames, s_upload& upload) : m_frames(frames), m_upload(upload) {}

		void begin_frame() override {}
		void submit(const s_draw_list& list) override {
			// end_frame clears the renderer's list as soon as submission returns
			m_frames.push_back(list);
		}
		void end_frame() override {}
		void abandon_frame() override {}
		void stop(bool stopped) { m_stopped = m_uploads_stopped = stopped; }
		void post_present() override {}

		texture_handle create_texture(uint32_t width, uint32_t height, const uint8_t* pixels) override {
			++m_upload.m_calls;
			m_upload.m_width = width;
			m_upload.m_height = height;
			m_upload.m_pixels.clear();
			if (!pixels || !width || !height)
				return 0;
			m_upload.m_pixels.assign(pixels, pixels + std::size_t(width) * height * 4);
			if (m_upload.m_stop) {
				stop(true);
				return 0;
			}
			return m_upload.m_refuse ? 0 : m_next_texture++;
		}
		void destroy_texture(texture_handle slot) override { m_upload.m_destroyed.push_back(slot); }
		uint32_t texture_free_count() const override { return static_cast<uint32_t>(m_upload.m_destroyed.size()); }

		void release_resources() override {}
		void resize(uint32_t, uint32_t) override {}
		void wait_for_gpu() override {}
		void shutdown() override {}
		uint32_t get_width() const override { return 160; }
		uint32_t get_height() const override { return 100; }
		bool is_device_lost() const override { return false; }
		void set_vsync(bool) override {}

	protected:
		texture_handle m_next_texture = 2;

	private:
		std::vector<s_draw_list>& m_frames;
		s_upload& m_upload;
	};

	class c_test_window {
	public:
		c_test_window() {
			FGUI_CHECK(!window && !render);
			const auto module = GetModuleHandleW(nullptr);
			FGUI_CHECK(module != nullptr);
			m_handle.reset(CreateWindowExW(0, L"STATIC", nullptr, 0, 0, 0, 160, 100, HWND_MESSAGE, nullptr, module, nullptr));
			if (!m_handle)
				throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "CreateWindowExW");

			// the backend-only constructor binds the default window
			window = std::make_unique<c_window>(false, GetCurrentProcessId(), module, m_handle.get());
		}

		~c_test_window() { window.reset(); }

	private:
		std::unique_ptr<std::remove_pointer_t<HWND>, decltype(&DestroyWindow)> m_handle{ nullptr, DestroyWindow };
	};

	class c_renderer_fixture {
		c_test_window m_window;

	public:
		std::vector<s_draw_list> m_frames;
		s_upload m_upload;
		c_renderer m_renderer{ std::make_unique<c_recording_backend>(m_frames, m_upload) };

		c_renderer_fixture() { m_renderer.initialize(); }
		~c_renderer_fixture() { m_renderer.abandon_frame(); }
	};

	constexpr std::array<uint8_t, 24> straight_rgba{
		241, 92, 3, 128, 5, 251, 77, 64, 149, 35, 66, 255,
		4, 5, 6, 0, 11, 128, 250, 1, 190, 42, 214, 221
	};

	// same 3x2 pixels, including nonzero rgb under zero alpha
	constexpr std::array<uint8_t, 92> encoded_png{
		0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d,
		0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0x02,
		0x08, 0x06, 0x00, 0x00, 0x00, 0x9d, 0x74, 0x66, 0x1a, 0x00, 0x00, 0x00,
		0x23, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9c, 0x63, 0xf8, 0x18, 0xc3, 0xdc,
		0xc0, 0xfa, 0xdb, 0xd7, 0x61, 0xaa, 0xb2, 0xd3, 0x7f, 0x06, 0x16, 0x56,
		0x36, 0x06, 0xee, 0x86, 0x5f, 0x8c, 0xfb, 0xb4, 0xae, 0xdd, 0x05, 0x00,
		0x78, 0x04, 0x09, 0x87, 0x08, 0xd4, 0xf3, 0xf9, 0x00, 0x00, 0x00, 0x00,
		0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82
	};
	constexpr int png_size = static_cast<int>(encoded_png.size());

	class c_image_file {
	public:
		c_image_file() {
			wchar_t exe[32768];
			const DWORD length = GetModuleFileNameW(nullptr, exe, 32768);
			FGUI_CHECK(length && length < 32768);
			m_dir = std::filesystem::path(exe).parent_path() / ("images-" + std::to_string(GetCurrentProcessId()));
			m_path = m_dir / "test.png";
			FGUI_CHECK(std::filesystem::create_directory(m_dir));
		}

		c_image_file(const c_image_file&) = delete;
		c_image_file& operator=(const c_image_file&) = delete;

		~c_image_file() {
			std::error_code error;
			std::filesystem::remove(m_path, error);
			std::filesystem::remove(m_dir, error);
		}

		void write(int size = png_size) const {
			std::ofstream stream(m_path, std::ios::binary);
			stream.write(reinterpret_cast<const char*>(encoded_png.data()), size);
			stream.close();
			FGUI_CHECK(stream.good());
		}

		std::string path() const { return m_path.string(); }

	private:
		std::filesystem::path m_dir;
		std::filesystem::path m_path;
	};

	class c_error_log {
	public:
		~c_error_log() { std::cerr.rdbuf(m_previous); }
		std::string text() const { return m_stream.str(); }

	private:
		std::ostringstream m_stream;
		std::streambuf* m_previous = std::cerr.rdbuf(m_stream.rdbuf());
	};

	bool matches(const s_draw_list& list, std::size_t index, texture_handle texture, s_rect clip, uint32_t first, uint32_t count) {
		const auto& cmd = list.cmds.at(index);
		return cmd.texture == texture && cmd.first_instance == first && cmd.instance_count == count &&
			static_cast<uint64_t>(cmd.first_instance) + cmd.instance_count <= list.instances.size() &&
			cmd.scissor.left == clip.left && cmd.scissor.top == clip.top &&
			cmd.scissor.right == clip.right && cmd.scissor.bottom == clip.bottom;
	}

	// distinct x positions identify individual draws, including repeated uses of one image
	bool is_draw(const s_draw_list& list, std::size_t index, float x, uint32_t shape_type) {
		const auto& instance = list.instances.at(index);
		return instance.pos.x == x && instance.shape_type == shape_type;
	}

	bool has_bounds(const s_shape_instance& shape, uint32_t type, float x, float y, float width, float height) {
		return shape.shape_type == type && shape.pos.x == x && shape.pos.y == y &&
			shape.size.x == width && shape.size.y == height;
	}

	constexpr uint32_t quad = 0;
	constexpr uint32_t image_quad = 7;
	const DirectX::XMFLOAT4 tint{ 1.f, 1.f, 1.f, 0.5f };

	bool same_glyph(const s_shape_instance& a, const s_shape_instance& b) {
		constexpr uint32_t text_quad = 5;
		return a.shape_type == text_quad && b.shape_type == text_quad &&
			a.pos.x == b.pos.x && a.pos.y == b.pos.y && a.size.x == b.size.x && a.size.y == b.size.y &&
			a.uv.x == b.uv.x && a.uv.y == b.uv.y && a.uv.z == b.uv.z && a.uv.w == b.uv.w;
	}

	class c_text_fixture : public c_renderer_fixture {
		static constexpr auto family = L"Verdana";
		static constexpr int size_px = 16;

	public:
		const font_handle m_font = m_renderer.get_font(family, size_px);

		c_text_fixture() { FGUI_CHECK(m_font != 0); }

		bool equivalent(std::string_view bytes, std::string_view expected) {
			const auto extent = m_renderer.measure_text(expected, m_font);
			const auto by_handle = m_renderer.measure_text(bytes, m_font);
			const auto by_family = m_renderer.measure_text(bytes, family, size_px);
			m_frames.clear();
			m_renderer.begin_frame();
			m_renderer.draw_text(expected, { 5, 7 }, m_font, tint);
			m_renderer.end_frame();
			m_renderer.begin_frame();
			m_renderer.draw_text(bytes, { 5, 7 }, m_font, tint);
			m_renderer.end_frame();
			m_renderer.begin_frame();
			m_renderer.draw_text(bytes, { 5, 7 }, family, size_px, tint);
			m_renderer.end_frame();

			FGUI_CHECK(m_frames.size() == 3);
			const auto& reference = m_frames[0].instances;
			for (std::size_t i = 1; i < m_frames.size(); ++i) {
				const auto& actual = m_frames[i].instances;
				if (!std::equal(reference.begin(), reference.end(), actual.begin(), actual.end(), same_glyph))
					return false;
			}
			return extent.x == by_handle.x && extent.y == by_handle.y && extent.x == by_family.x && extent.y == by_family.y;
		}
	};
}

FGUI_TEST(draw_order) {
	c_renderer_fixture fixture;
	auto& renderer = fixture.m_renderer;
	const uint8_t red[] = { 255, 0, 0, 255 };
	const uint8_t blue[] = { 0, 0, 255, 255 };
	const auto a = renderer.load_image(red, 1, 1);
	const auto b = renderer.load_image(blue, 1, 1);
	FGUI_CHECK(a != 0 && b != 0 && a != b);
	const auto& resources = s_backend_access::resources(renderer);
	const auto first = resources.resolve(a);
	const auto second = resources.resolve(b);
	FGUI_CHECK(first == 2 && second == 3);

	renderer.begin_frame();
	renderer.push_clip_rect({ 12, 12 }, { 90, 80 });
	renderer.draw_quad({ 13, 15 }, { 64, 48 }, tint);
	renderer.draw_image(a, { 14, 15 }, { 64, 48 }, tint);
	renderer.draw_quad({ 15, 15 }, { 64, 48 }, tint);
	renderer.draw_image(b, { 16, 15 }, { 64, 48 }, tint);
	renderer.draw_image(a, { 17, 15 }, { 64, 48 }, tint);
	renderer.push_clip_rect({ 20, 20 }, { 30, 40 });
	renderer.draw_image(a, { 18, 15 }, { 64, 48 }, tint);
	renderer.pop_clip_rect();
	renderer.pop_clip_rect();
	renderer.end_frame();
	renderer.unload_image(a);
	renderer.unload_image(b);

	FGUI_CHECK(fixture.m_frames.size() == 1);
	const auto& list = fixture.m_frames.at(0);
	FGUI_CHECK(list.instances.size() == 6);
	FGUI_CHECK(is_draw(list, 0, 13.f, quad));
	FGUI_CHECK(is_draw(list, 1, 14.f, image_quad));
	FGUI_CHECK(is_draw(list, 2, 15.f, quad));
	FGUI_CHECK(is_draw(list, 3, 16.f, image_quad));
	FGUI_CHECK(is_draw(list, 4, 17.f, image_quad));
	FGUI_CHECK(is_draw(list, 5, 18.f, image_quad));

	const fgui::s_rect clip{ 12, 12, 102, 92 };
	FGUI_CHECK(list.cmds.size() == 4);
	FGUI_CHECK(matches(list, 0, first, clip, 0, 3));
	FGUI_CHECK(matches(list, 1, second, clip, 3, 1));
	FGUI_CHECK(matches(list, 2, first, clip, 4, 1));
	FGUI_CHECK(matches(list, 3, first, { 20, 20, 50, 60 }, 5, 1));
}

FGUI_TEST(resource_validation) {
	c_renderer_fixture fixture;
	auto& renderer = fixture.m_renderer;
	const auto& resources = s_backend_access::resources(renderer);
	FGUI_CHECK(!renderer.load_image(nullptr, 1, 1));
	FGUI_CHECK(!renderer.load_image(straight_rgba.data(), 0, 1));
	FGUI_CHECK(!renderer.load_image(straight_rgba.data(), 1, 0));
	const auto image = renderer.load_image(straight_rgba.data(), 3, 2);
	const auto font = renderer.get_font(L"Verdana", 16);
	FGUI_CHECK(resources.resolve(image) == 2 && resources.resolve(font) == 3);

	// corrupt only one field of an otherwise live token; no raw-handle API
	struct s_fields {
		uint64_t m_owner;
		uint32_t m_generation;
		uint16_t m_index;
		resource_kind m_kind;
	};
	const auto corrupt = [](auto token, auto change) {
		static_assert(std::is_trivially_copyable_v<decltype(token)> && sizeof(token) == sizeof(s_fields));
		s_fields fields{};
		std::memcpy(&fields, &token, sizeof(fields));
		change(fields);
		std::memcpy(&token, &fields, sizeof(token));
		return token;
	};
	const auto reject = [&](image_handle img, font_handle fh) {
		FGUI_CHECK(!resources.resolve(img) && !resources.resolve(fh));
		const auto extent = renderer.measure_text("H", fh);
		FGUI_CHECK(!extent.x && !extent.y);
		renderer.draw_image(img, { 0, 0 }, { 8, 8 });
		renderer.draw_text("H", { 0, 0 }, fh, tint);
		renderer.unload_image(img);
		renderer.unload_font(fh);
	};
	renderer.begin_frame();
	reject({}, {});
	reject(corrupt(image, [](auto& f) { f.m_kind = resource_kind::font; }),
		corrupt(font, [](auto& f) { f.m_kind = resource_kind::image; }));
	reject(corrupt(image, [](auto& f) { f.m_index = 2; }), corrupt(font, [](auto& f) { f.m_index = 1; }));
	for (uint16_t index : { uint16_t(0), uint16_t(255), uint16_t(UINT16_MAX) }) {
		const auto replace = [index](auto& f) { f.m_index = index; };
		reject(corrupt(image, replace), corrupt(font, replace));
	}
	FGUI_CHECK(!renderer.get_resource_stats().m_pending_releases);
	FGUI_CHECK(resources.resolve(image) == 2 && renderer.get_font(L"Verdana", 16) == font);
	renderer.draw_image(image, { 10, 0 }, { 8, 8 });
	renderer.draw_text("H", { 20, 0 }, font, tint);
	renderer.end_frame();
	const auto& list = fixture.m_frames.at(0);
	FGUI_CHECK(list.instances.size() == 2 && list.cmds.size() == 2);
	FGUI_CHECK(list.cmds[0].texture == 2 && list.cmds[1].texture == 3);
	FGUI_CHECK(fixture.m_upload.m_destroyed.empty());

	// a closed frame must not retain slots released before the next begin
	renderer.draw_image(image, { 0, 0 }, { 8, 8 });
	renderer.draw_text("H", { 0, 0 }, font, tint);
	renderer.unload_image(image);
	renderer.unload_font(font);
	renderer.begin_frame();
	reject(image, font);
	renderer.end_frame();
	FGUI_CHECK(fixture.m_frames.at(1).instances.empty() && fixture.m_frames.at(1).cmds.empty());
	FGUI_CHECK(fixture.m_upload.m_destroyed == std::vector<texture_handle>({ 2, 3 }));
}

FGUI_TEST(resource_capacity) {
	c_renderer_fixture fixture;
	auto& renderer = fixture.m_renderer;
	const auto& resources = s_backend_access::resources(renderer);
	const auto& upload = fixture.m_upload;
	const auto font = renderer.get_font(L"Verdana", 16);
	FGUI_CHECK(font && resources.resolve(font) == 2);
	std::array<image_handle, texture_capacity - 1> images{};
	for (size_t i = 0; i < images.size(); ++i) {
		images[i] = renderer.load_image(straight_rgba.data(), 3, 2);
		FGUI_CHECK(images[i] && resources.resolve(images[i]) == i + 3);
	}
	const auto full = renderer.get_resource_stats();
	FGUI_CHECK(full.m_capacity == 254 && full.m_live_images == 253 && full.m_live_fonts == 1);
	FGUI_CHECK(!full.m_pending_releases && !full.m_exhausted_slots);
	FGUI_CHECK(renderer.get_font(L"Verdana", 16) == font);
	FGUI_CHECK(!renderer.get_font(L"Verdana", 24));
	FGUI_CHECK(!renderer.load_image_from_memory(encoded_png.data(), png_size));
	FGUI_CHECK(!renderer.load_image(straight_rgba.data(), 3, 2));
	FGUI_CHECK(upload.m_calls == texture_capacity);

	std::vector<texture_handle> order;
	renderer.begin_frame();
	for (auto it = images.rbegin(); it != images.rend(); ++it) {
		order.push_back(resources.resolve(*it));
		renderer.draw_image(*it, { 0, 0 }, { 8, 8 });
		renderer.unload_image(*it);
		renderer.unload_image(*it);
		renderer.draw_image(*it, { 0, 0 }, { 8, 8 });
	}
	order.push_back(resources.resolve(font));
	renderer.draw_text("H", { 0, 0 }, font, tint);
	renderer.unload_font(font);
	renderer.unload_font(font);
	const auto pending = renderer.get_resource_stats();
	FGUI_CHECK(!pending.m_live_images && !pending.m_live_fonts && pending.m_pending_releases == 254);
	FGUI_CHECK(upload.m_destroyed.empty());
	renderer.end_frame();
	FGUI_CHECK(upload.m_destroyed == order && !renderer.get_resource_stats().m_pending_releases);
	const auto& list = fixture.m_frames.at(0);
	FGUI_CHECK(list.instances.size() == 254 && list.cmds.size() == 254);
	for (uint32_t i = 0; i < texture_capacity; ++i)
		FGUI_CHECK(matches(list, i, order[i], { 0, 0, 160, 100 }, i, 1));
}

FGUI_TEST(renderer_clips) {
	c_renderer_fixture fixture;
	auto& renderer = fixture.m_renderer;
	const auto draw = [&](int x) { renderer.draw_quad({ x, 12 }, { 138, 88 }, tint); };

	renderer.begin_frame();
	renderer.push_clip_rect({ -10, 10 }, { 120, 100 });
	draw(1);
	renderer.push_clip_rect({ 20, -4 }, { 120, 60 });
	draw(2);
	renderer.push_clip_rect({ 110, 20 }, { 12, 18 }); // touching the right edge
	draw(3);
	renderer.pop_clip_rect();
	draw(4);
	renderer.push_clip_rect({ 25, 70 }, { 12, 18 }); // disjoint but inside the outer clip
	draw(5);
	renderer.pop_clip_rect();
	draw(6);
	renderer.push_clip_rect({ 35, 25 }, { 20, 0 });
	draw(7);
	renderer.push_clip_rect({ 10, 10 }, { 80, 60 }); // an empty parent stays empty
	draw(8);
	renderer.pop_clip_rect();
	renderer.pop_clip_rect();
	draw(9);
	renderer.pop_clip_rect();
	draw(10);
	renderer.pop_clip_rect();
	draw(11);
	renderer.push_clip_rect({ 40, 30 }, { 20, 10 }); // deliberately unbalanced
	draw(12);
	renderer.end_frame();

	renderer.begin_frame();
	draw(13);
	renderer.end_frame();

	FGUI_CHECK(fixture.m_frames.size() == 2);
	const auto& list = fixture.m_frames.at(0);
	FGUI_CHECK(list.instances.size() == 8);
	FGUI_CHECK(is_draw(list, 0, 1.f, quad));
	FGUI_CHECK(is_draw(list, 1, 2.f, quad));
	FGUI_CHECK(is_draw(list, 2, 4.f, quad));
	FGUI_CHECK(is_draw(list, 3, 6.f, quad));
	FGUI_CHECK(is_draw(list, 4, 9.f, quad));
	FGUI_CHECK(is_draw(list, 5, 10.f, quad));
	FGUI_CHECK(is_draw(list, 6, 11.f, quad));
	FGUI_CHECK(is_draw(list, 7, 12.f, quad));

	const fgui::s_rect target{ 0, 0, 160, 100 };
	const fgui::s_rect parent{ 0, 10, 110, 100 };
	FGUI_CHECK(list.cmds.size() == 5);
	FGUI_CHECK(matches(list, 0, 0, parent, 0, 1));
	FGUI_CHECK(matches(list, 1, 0, { 20, 10, 110, 56 }, 1, 4));
	FGUI_CHECK(matches(list, 2, 0, parent, 5, 1));
	FGUI_CHECK(matches(list, 3, 0, target, 6, 1));
	FGUI_CHECK(matches(list, 4, 0, { 40, 30, 60, 40 }, 7, 1));

	const auto& next = fixture.m_frames.at(1);
	FGUI_CHECK(next.instances.size() == 1);
	FGUI_CHECK(is_draw(next, 0, 13.f, quad));
	FGUI_CHECK(next.cmds.size() == 1);
	FGUI_CHECK(matches(next, 0, 0, target, 0, 1));
}

FGUI_TEST(outline_arguments) {
	c_renderer_fixture fixture;
	auto& renderer = fixture.m_renderer;

	// the fourth argument is width for quads but angle for circles
	renderer.begin_frame();
	renderer.draw_quad_outline({ 10, 10 }, { 32, 20 }, tint);
	renderer.draw_quad_outline({ 50, 10 }, { 32, 20 }, tint, 2.5f);
	renderer.draw_quad_outline({ 90, 10 }, { 32, 20 }, tint, 3.f, 0.25f);
	renderer.draw_circle_outline({ 10, 50 }, { 32, 20 }, tint);
	renderer.draw_circle_outline({ 50, 50 }, { 32, 20 }, tint, -0.5f);
	renderer.draw_circle_outline({ 90, 50 }, { 32, 20 }, tint, 0.75f, 1.5f);
	renderer.end_frame();

	FGUI_CHECK(fixture.m_frames.size() == 1);
	const auto& instances = fixture.m_frames.at(0).instances;
	FGUI_CHECK(instances.size() == 6);
	const auto outline = [&](std::size_t index, uint32_t type, float rotation, float width) {
		const auto& shape = instances.at(index);
		return shape.shape_type == type && shape.rotation == rotation && shape.stroke_width == width;
	};
	constexpr uint32_t quad_outline = 1;
	constexpr uint32_t circle_outline = 3;
	FGUI_CHECK(outline(0, quad_outline, 0.f, 1.f));
	FGUI_CHECK(outline(1, quad_outline, 0.f, 2.5f));
	FGUI_CHECK(outline(2, quad_outline, 0.25f, 3.f));
	FGUI_CHECK(outline(3, circle_outline, 0.f, 1.f));
	FGUI_CHECK(outline(4, circle_outline, -0.5f, 1.f));
	FGUI_CHECK(outline(5, circle_outline, 0.75f, 1.5f));
}

FGUI_TEST(dpi_requests) {
	c_renderer_fixture fixture;
	auto& renderer = fixture.m_renderer;
	const auto draw = [&] { renderer.draw_quad_desc({ s_rectf::from_edges(2, 4, 10, 16) }); };
	FGUI_CHECK(renderer.dpi_scale() == 1);
	renderer.begin_frame();
	draw();
	FGUI_CHECK(renderer.set_dpi_scale(1.25f));
	const float infinite = std::numeric_limits<float>::infinity();
	for (float invalid : { -1.f, 0.f, 0.249f, 8.001f, infinite, -infinite, std::numeric_limits<float>::quiet_NaN() })
		FGUI_CHECK(!renderer.set_dpi_scale(invalid));
	draw();
	renderer.end_frame();
	FGUI_CHECK(renderer.dpi_scale() == 1);
	renderer.begin_frame();
	FGUI_CHECK(renderer.dpi_scale() == 1.25f);
	renderer.use_window_dpi();
	FGUI_CHECK(!renderer.set_dpi_scale(0));
	draw();
	renderer.end_frame();
	FGUI_CHECK(renderer.dpi_scale() == 1.25f);
	const auto& first = fixture.m_frames.at(0).instances;
	FGUI_CHECK(first.size() == 2 && has_bounds(first[0], quad, 2, 4, 8, 12) && has_bounds(first[1], quad, 2, 4, 8, 12));
	FGUI_CHECK(has_bounds(fixture.m_frames.at(1).instances.at(0), quad, 2.5f, 5, 10, 15));
	for (int i = 0; i < 2; ++i) {
		renderer.begin_frame();
		const auto dpi = GetDpiForWindow(window->handle);
		const float scale = dpi ? dpi / 96.f : 1.f;
		FGUI_CHECK(renderer.dpi_scale() == scale);
		draw();
		renderer.end_frame();
		FGUI_CHECK(has_bounds(fixture.m_frames.back().instances.at(0), quad, 2 * scale, 4 * scale, 8 * scale, 12 * scale));
	}
	FGUI_CHECK(renderer.set_dpi_scale(0.25f));
	renderer.begin_frame();
	FGUI_CHECK(renderer.dpi_scale() == 0.25f && renderer.set_dpi_scale(8));
	renderer.abandon_frame();
	FGUI_CHECK(renderer.dpi_scale() == 0.25f);
	renderer.begin_frame();
	FGUI_CHECK(renderer.dpi_scale() == 8);
	renderer.end_frame();
}

FGUI_TEST(dpi_input) {
	FGUI_CHECK(!window);
	std::vector<s_draw_list> frames;
	s_upload upload;
	{
		c_renderer headless(std::make_unique<c_recording_backend>(frames, upload));
		headless.initialize();
		FGUI_CHECK(headless.set_dpi_scale(2));
		headless.begin_frame();
		FGUI_CHECK(headless.dpi_scale() == 2);
		const auto fallback = headless.client_to_logical({ 13, 25 });
		FGUI_CHECK(fallback.m_x == 6.5f && fallback.m_y == 12.5f);
		headless.use_window_dpi();
		headless.end_frame();
		headless.begin_frame();
		FGUI_CHECK(headless.dpi_scale() == 1);
		headless.end_frame();
	}

	// the client's aspect ratio differs from the 160x100 recording target
	const auto module = GetModuleHandleW(nullptr);
	std::unique_ptr<HWND__, decltype(&DestroyWindow)> host(CreateWindowExW(WS_EX_NOACTIVATE, L"STATIC", nullptr,
		WS_POPUP, 0, 0, 320, 100, nullptr, nullptr, module, nullptr), DestroyWindow);
	FGUI_CHECK(host && !IsWindowVisible(host.get()));
	c_input source;
	c_window target(false, GetCurrentProcessId(), module, host.get(), source);
	c_renderer renderer(std::make_unique<c_recording_backend>(frames, upload), target, source);
	renderer.initialize();
	source.set_mouse_position({ 33, 18 });
	FGUI_CHECK(renderer.set_dpi_scale(1.5f));
	renderer.begin_frame();
	FGUI_CHECK(renderer.set_dpi_scale(2));
	source.set_mouse_position({ 10, 11 });
	const auto mouse = renderer.logical_mouse_position();
	FGUI_CHECK(mouse.m_x == 11 && mouse.m_y == 12);
	FGUI_CHECK(source.state().mouse_pos.x == 33 && source.state().mouse_pos.y == 18);
	const auto invalid = renderer.client_to_logical({ 10, std::numeric_limits<float>::infinity() });
	FGUI_CHECK(invalid.m_x == 0 && invalid.m_y == 0);
	const auto point = renderer.client_to_logical({ -3.75f, 9.75f });
	FGUI_CHECK(point.m_x == -1.25f && point.m_y == 6.5f);
	const auto box = s_rectf::from_edges(11, 12, 15, 18);
	FGUI_CHECK(box.contains(mouse) && !box.contains(renderer.client_to_logical({ 45, 18 })));
	renderer.draw_quad_desc({ box });
	renderer.end_frame();
	FGUI_CHECK(has_bounds(frames.back().instances.at(0), quad, 16.5f, 18, 6, 9));
	FGUI_CHECK(SetWindowPos(host.get(), nullptr, 0, 0, 80, 200, SWP_NOMOVE | SWP_NOACTIVATE | SWP_NOZORDER));
	renderer.begin_frame();
	const auto resized = renderer.logical_mouse_position();
	FGUI_CHECK(resized.m_x == 10 && resized.m_y == 2.75f);
	renderer.end_frame();
}

FGUI_TEST(dpi_geometry) {
	c_renderer_fixture fixture;
	auto& renderer = fixture.m_renderer;
	const auto image = renderer.load_image(straight_rgba.data(), 3, 2);
	const auto texture = s_backend_access::resources(renderer).resolve(image);
	FGUI_CHECK(texture && renderer.set_dpi_scale(1.5f));
	const auto bounds = s_rectf::from_edges(10.25f, 9, 1.25f, 3.5f);
	s_outline_desc rim{};
	rim.m_bounds = bounds;
	rim.m_width = 1.25f;
	rim.m_rotation_radians = -0.25f;
	rim.m_snap = pixel_snap::nearest;
	renderer.begin_frame();
	renderer.push_clip_rect_f(s_rectf::from_edges(3, 3.75f, 17, 15.5f));
	renderer.draw_quad_desc({ bounds, {}, 0.5f });
	renderer.draw_quad_outline_desc(rim);
	renderer.draw_circle_desc({ bounds });
	renderer.draw_circle_outline_desc(rim);
	renderer.draw_image_desc({ image, bounds, {}, pixel_snap::nearest });
	renderer.draw_line_desc({ { 2, 3.25f }, { 8.25f, 9.5f }, {}, 2, pixel_snap::nearest });
	renderer.draw_line_desc({ { 2, 3.25f }, { 8.25f, 9.5f }, {}, 1, pixel_snap::nearest });
	renderer.draw_triangle_desc({ { -1, 3 }, { 10, 2.5f }, { 4, 10 }, {}, pixel_snap::nearest });
	// device coordinates and widths exceed the limit only after scaling
	renderer.draw_quad_desc({ s_rectf::from_edges(1, 2, 700000, 10) });
	rim.m_width = 700000;
	renderer.draw_circle_outline_desc(rim);
	renderer.push_clip_rect({ 2, 8 }, { 20, 40 });
	renderer.draw_quad_outline({ 3, 4 }, { 12, 6 }, tint, 1.25f, -0.25f);
	renderer.pop_clip_rect();
	renderer.pop_clip_rect();
	renderer.end_frame();
	renderer.unload_image(image);

	const auto& list = fixture.m_frames.at(0);
	const auto& shapes = list.instances;
	FGUI_CHECK(shapes.size() == 9 && list.cmds.size() == 2);
	FGUI_CHECK(matches(list, 0, texture, { 4, 6, 25, 23 }, 0, 8));
	FGUI_CHECK(matches(list, 1, 0, { 4, 8, 22, 23 }, 8, 1));
	FGUI_CHECK(has_bounds(shapes[0], quad, 1.875f, 5.25f, 13.5f, 8.25f) && shapes[0].rotation == 0.5f);
	FGUI_CHECK(has_bounds(shapes[2], 2, 1.875f, 5.25f, 13.5f, 8.25f));
	for (uint32_t type : { 1u, 3u }) {
		FGUI_CHECK(has_bounds(shapes[type], type, 2, 5, 13, 9));
		FGUI_CHECK(shapes[type].stroke_width == 1.875f && shapes[type].rotation == -0.25f);
	}
	FGUI_CHECK(has_bounds(shapes[4], image_quad, 15, 14, -13, -9));
	FGUI_CHECK(shapes[4].uv.z == 1 && shapes[4].uv.w == 1);
	const auto& odd = shapes[5].params;
	FGUI_CHECK(has_bounds(shapes[5], 4, 1, 2, 14, 15) && shapes[5].stroke_width == 3);
	FGUI_CHECK(odd.x == 3.5f && odd.y == 4.5f && odd.z == 12.5f && odd.w == 14.5f);
	const auto& even = shapes[6].params;
	FGUI_CHECK(has_bounds(shapes[6], 4, 1, 3, 13, 13) && shapes[6].stroke_width == 1.5f);
	FGUI_CHECK(even.x == 3 && even.y == 5 && even.z == 12 && even.w == 14);
	const auto& tri = shapes[7];
	FGUI_CHECK(has_bounds(tri, 6, -2, 3, 18, 13));
	FGUI_CHECK(tri.uv.x == -1 && tri.uv.y == 5 && tri.uv.z == 15 && tri.uv.w == 4 && tri.params.x == 6 && tri.params.y == 15);
	FGUI_CHECK(has_bounds(shapes[8], 1, 3, 4, 12, 6) && shapes[8].stroke_width == 1.25f && shapes[8].rotation == -0.25f);
}

FGUI_TEST(dpi_text) {
	c_renderer_fixture fixture;
	auto& renderer = fixture.m_renderer;
	constexpr std::string_view text = "H\tI\nA";
	const auto verify = [&](float scale, float size, int pixels, vec2i origin, uint32_t uploads) {
		FGUI_CHECK(renderer.set_dpi_scale(scale));
		renderer.begin_frame();
		const s_text_desc desc{ L"Verdana", size, { -1, 5 }, { 0.25f, 0.5f, 1, 0.75f } };
		const auto logical = renderer.measure_text_desc(text, desc);
		FGUI_CHECK(logical.m_x > 0 && logical.m_y > 0 && fixture.m_upload.m_calls == uploads);
		// a pending change must not separate the measured atlas from the recorded glyphs
		FGUI_CHECK(renderer.set_dpi_scale(3));
		renderer.draw_text_desc(text, desc);
		const auto font = renderer.get_font(desc.m_family, pixels);
		const auto physical = renderer.measure_text(text, font);
		FGUI_CHECK(logical.m_x == physical.x / scale && logical.m_y == physical.y / scale);
		renderer.draw_text(text, origin, font, tint);
		renderer.end_frame();

		const auto& list = fixture.m_frames.back();
		const auto texture = s_backend_access::resources(renderer).resolve(font);
		FGUI_CHECK(texture && fixture.m_upload.m_calls == uploads);
		FGUI_CHECK(list.instances.size() == 6 && list.cmds.size() == 1);
		FGUI_CHECK(matches(list, 0, texture, { 0, 0, 160, 100 }, 0, 6));
		for (int i = 0; i < 3; ++i) {
			FGUI_CHECK(same_glyph(list.instances[i], list.instances[i + 3]));
			const auto& color = list.instances[i].clr;
			FGUI_CHECK(color.x == 0.25f && color.y == 0.5f && color.z == 1 && color.w == 0.75f);
		}
	};
	verify(1, 14, 14, { -1, 5 }, 1);
	verify(1.25f, 14, 18, { -1, 6 }, 2);
	verify(1.5f, 14, 21, { -1, 8 }, 3);
	verify(2, 14, 28, { -2, 10 }, 4);
	verify(2, 9, 18, { -2, 10 }, 4);
	const auto old = renderer.get_font(L"Verdana", 18);
	renderer.unload_font(old);
	verify(1.25f, 14, 18, { -1, 6 }, 5);
	FGUI_CHECK(!renderer.is_valid(old) && renderer.get_resource_stats().m_live_fonts == 4);

	// the binary32 scale puts both 15 * scale and 5 * scale just below a half-pixel tie
	verify(1.3f, 15.f, 19, { -1, 6 }, 6);
	renderer.unload_font(renderer.get_font(L"Verdana", 19));
	FGUI_CHECK(fixture.m_upload.m_calls == 6 && renderer.get_resource_stats().m_live_fonts == 4);
}

// a font asked for while the backend is stopped is neither rasterized nor remembered as one that cannot be built
FGUI_TEST(font_uploads_stopped) {
	c_renderer_fixture fixture;
	auto& renderer = fixture.m_renderer;
	auto& upload = fixture.m_upload;
	auto& backend = dynamic_cast<c_recording_backend&>(*s_backend_access::get(&renderer));
	const auto cached = renderer.get_font(L"Verdana", 16);
	FGUI_CHECK(cached && upload.m_calls == 1);

	upload.m_stop = true;
	FGUI_CHECK(!renderer.get_font(L"Verdana", 20) && upload.m_calls == 2 && backend.stopped());
	FGUI_CHECK(!renderer.get_font(L"Verdana", 20) && !renderer.get_font(L"Verdana", 24) && upload.m_calls == 2);
	FGUI_CHECK(renderer.measure_text("H", L"Verdana", 24).x == 0 && renderer.measure_text("H", L"Verdana", 16).x > 0);

	renderer.begin_frame();
	renderer.draw_quad({ 0, 0 }, { 8, 8 }, tint);
	renderer.end_frame();
	FGUI_CHECK(fixture.m_frames.empty());
	renderer.begin_frame();
	renderer.draw_quad({ 0, 0 }, { 8, 8 }, tint);
	backend.stop(false);
	renderer.end_frame();
	FGUI_CHECK(fixture.m_frames.empty()); // skipped at begin

	upload.m_stop = false;
	FGUI_CHECK(renderer.get_font(L"Verdana", 20) && renderer.get_font(L"Verdana", 24) && upload.m_calls == 4);
	renderer.begin_frame();
	renderer.draw_quad({ 0, 0 }, { 8, 8 }, tint);
	backend.stop(true); // an upload inside the frame
	renderer.end_frame();
	FGUI_CHECK(fixture.m_frames.empty());
}

FGUI_TEST(dpi_text_invalid) {
	c_renderer_fixture fixture;
	auto& renderer = fixture.m_renderer;
	const float invalid = std::numeric_limits<float>::quiet_NaN();
	const float large = (std::numeric_limits<float>::max)();
	const auto reject = [&](const s_text_desc& desc) {
		const auto extent = renderer.measure_text_desc("H", desc);
		FGUI_CHECK(extent.m_x == 0 && extent.m_y == 0);
		renderer.draw_text_desc("H", desc);
	};
	FGUI_CHECK(renderer.set_dpi_scale(2));
	renderer.draw_text_desc("H", { L"Verdana" });
	renderer.begin_frame();
	reject({});
	reject({ L"" });
	for (float size : { -1.f, 0.f, 0.24f, 256.25f, invalid, std::numeric_limits<float>::infinity(), large })
		reject({ L"Verdana", size });
	reject({ L"Verdana", 16, { invalid, 0 } });
	reject({ L"Verdana", 16, { 0, large } });
	reject({ L"Verdana", 16, {}, { 1, 0, 0, 1.25f } });
	renderer.end_frame();
	FGUI_CHECK(fixture.m_frames.at(0).instances.empty() && fixture.m_frames.at(0).cmds.empty());
	FGUI_CHECK(!fixture.m_upload.m_calls && !renderer.get_resource_stats().m_live_fonts);
}

FGUI_TEST(descriptor_values) {
	const auto bounds = s_rectf::from_extent({ -1.5f, 2.25f }, { 8.25f, 5.25f });
	FGUI_CHECK(bounds.m_right == 6.75f && bounds.m_bottom == 7.5f);
	FGUI_CHECK(bounds.width() == 8.25f && bounds.height() == 5.25f && !bounds.empty());
	FGUI_CHECK(bounds.contains({ -1.5f, 2.25f }) && bounds.contains({ 6.5f, 7.25f }));
	FGUI_CHECK(!bounds.contains({ 6.75f, 3 }) && !bounds.contains({ 0, 7.5f }));
	FGUI_CHECK(!bounds.contains({ -1.75f, 3 }) && !bounds.contains({ 0, 2 }));
	const auto reversed = s_rectf::from_edges(10, 9, 4, 2);
	FGUI_CHECK(reversed.width() == -6.f && reversed.height() == -7.f);
	FGUI_CHECK(reversed.empty() && !reversed.contains({ 5, 5 }));
	FGUI_CHECK(s_rectf::from_edges(1, 2, 1, 5).empty());
	const float large = (std::numeric_limits<float>::max)();
	const auto wide = s_rectf::from_edges(-large, -large, large, large);
	FGUI_CHECK(wide.width() == 2. * large && wide.height() == 2. * large);
	const auto overflow = s_rectf::from_extent({ large, 0 }, { large, 1 });
	FGUI_CHECK(overflow.empty() && std::isfinite(overflow.m_right));
	const float infinite = std::numeric_limits<float>::infinity();
	FGUI_CHECK(s_rectf::from_extent({ 0, 0 }, { 1, infinite }).empty());
	const auto invalid = s_rectf::from_edges(0, 0, infinite, 5);
	FGUI_CHECK(invalid.empty() && !invalid.contains({ 1, 1 }));

	constexpr auto color = s_color::from_rgba8(17, 128, 255, 64);
	FGUI_CHECK(color.m_r == 17.f / 255 && color.m_g == 128.f / 255);
	FGUI_CHECK(color.m_b == 1.f && color.m_a == 64.f / 255);
	FGUI_CHECK(s_color::from_rgba8(0, 0, 0).m_a == 1.f);
}

FGUI_TEST(descriptor_rejection) {
	c_renderer_fixture fixture;
	auto& renderer = fixture.m_renderer;
	const auto image = renderer.load_image(straight_rgba.data(), 3, 2);
	FGUI_CHECK(image);
	const auto bounds = s_rectf::from_edges(1, 2, 8, 9);
	const float invalid = std::numeric_limits<float>::quiet_NaN();
	const float infinite = std::numeric_limits<float>::infinity();
	const float large = (std::numeric_limits<float>::max)();
	const float tiny = 1.f / 131072;
	const auto collapsed = s_rectf::from_edges(1.125f, 1, 1.375f, 3);
	renderer.draw_quad_desc({ bounds });
	renderer.begin_frame();
	auto bad = bounds;
	bad.m_bottom = invalid;
	renderer.draw_quad_desc({ bad });
	renderer.draw_quad_desc({ bounds, {}, infinite });
	renderer.draw_quad_desc({ bounds, {}, 0, static_cast<pixel_snap>(255) });
	renderer.draw_quad_desc({ bounds, { 0, -0.25f, 1 } });
	renderer.draw_circle_desc({ bounds, { 0, 1, invalid } });
	renderer.draw_quad_desc({ s_rectf::from_edges(0, 1, 1048577, 4) });
	renderer.draw_quad_desc({ s_rectf::from_edges(0, 1, 8, 1) });
	renderer.draw_quad_desc({ collapsed, {}, 0, pixel_snap::nearest });
	renderer.draw_circle_desc({ s_rectf::from_edges(0, 1, tiny, 4) });
	s_outline_desc rim{};
	rim.m_bounds = bounds;
	for (float width : { 0.f, -1.f, invalid, infinite, 1048577.f }) {
		rim.m_width = width;
		renderer.draw_quad_outline_desc(rim);
		renderer.draw_circle_outline_desc(rim);
		renderer.draw_line_desc({ { 1, 2 }, { 3, 4 }, {}, width });
	}
	renderer.draw_line_desc({ { 1, infinite }, { 3, 4 } });
	renderer.draw_line_desc({ { -large, 0 }, { large, 1 } });
	// valid endpoints, but the outward AA bounds exceed the device limit
	renderer.draw_line_desc({ { 1, 1 }, { 1048575, 2 } });
	renderer.draw_triangle_desc({ { 0, 0 }, { 1, 2 }, { 1048576, 3 } });
	renderer.draw_triangle_desc({ { 0, 0 }, { 1, 2 }, { invalid, 3 } });
	renderer.draw_triangle_desc({ { 0, 0 }, { tiny, 0 }, { 1, 2 } });
	renderer.draw_triangle_desc({ { 0, 0 }, { 1, 2 }, { 2, 4 } });
	renderer.draw_triangle_desc({ { 0, 0 }, { 1, 2 }, { 2, 4.25f }, {}, pixel_snap::nearest });
	renderer.draw_image_desc({ {}, bounds });
	renderer.draw_image_desc({ image, bounds, { invalid, 1, 1 } });
	renderer.draw_image_desc({ image, bounds, { 1, 1, 1, 1.25f } });
	renderer.draw_image_desc({ image, collapsed, {}, pixel_snap::nearest });
	renderer.unload_image(image);
	renderer.draw_image_desc({ image, bounds });
	// a huge finite rotation is reduced, not discarded with the invalid draws
	renderer.draw_circle_desc({ bounds, {}, large });
	renderer.end_frame();

	const auto& list = fixture.m_frames.at(0);
	FGUI_CHECK(list.instances.size() == 1 && list.cmds.size() == 1);
	FGUI_CHECK(matches(list, 0, 0, { 0, 0, 160, 100 }, 0, 1));
	FGUI_CHECK(has_bounds(list.instances[0], 2, 1, 2, 7, 7));
	FGUI_CHECK(std::abs(list.instances[0].rotation) <= 6.283186f);
}

FGUI_TEST(descriptor_large_rotation) {
	c_renderer_fixture fixture;
	auto& renderer = fixture.m_renderer;
	const auto bounds = s_rectf::from_extent({ 20, 30 }, { 32, 7 });
	const float large = (std::numeric_limits<float>::max)();
	renderer.begin_frame();
	for (float angle : { 1e20f, -1e20f, large, -large })
		renderer.draw_quad_desc({ bounds, {}, angle });
	renderer.end_frame();

	const auto& shapes = fixture.m_frames.at(0).instances;
	FGUI_CHECK(shapes.size() == 4);
	// principal remainders of the exact binary32 inputs using 80 decimal places of 2*pi
	constexpr float expected[] = { 0.7162711f, -0.7162711f, -0.54904933f, 0.54904933f };
	for (int i = 0; i < 4; ++i) {
		FGUI_CHECK(has_bounds(shapes[i], quad, 20, 30, 32, 7));
		FGUI_CHECK(std::abs(shapes[i].rotation - expected[i]) < 1e-6f);
	}
}

FGUI_TEST(descriptor_boxes) {
	c_renderer_fixture fixture;
	auto& renderer = fixture.m_renderer;
	const auto image = renderer.load_image(straight_rgba.data(), 3, 2);
	const auto texture = s_backend_access::resources(renderer).resolve(image);
	FGUI_CHECK(texture != 0);
	const auto bounds = s_rectf::from_extent({ 8.25f, 11.5f }, { -9.75f, -9.75f });
	const auto color = s_color::from_rgba8(17, 128, 255, 64);
	s_outline_desc rim{};
	rim.m_bounds = bounds;
	rim.m_width = 1.25f;
	rim.m_rotation_radians = -0.375f;
	rim.m_snap = pixel_snap::nearest;
	renderer.begin_frame();
	renderer.draw_quad_desc({ bounds, color, 0.25f });
	renderer.draw_quad_outline_desc(rim);
	renderer.draw_circle_desc({ bounds, color });
	renderer.draw_circle_outline_desc(rim);
	renderer.draw_image_desc({ image, bounds, color });
	renderer.draw_image_desc({ image, s_rectf::from_edges(8.25f, 1.75f, -1.5f, 11.5f), {}, pixel_snap::nearest });
	renderer.unload_image(image);
	renderer.end_frame();

	const auto& list = fixture.m_frames.at(0);
	const auto& shapes = list.instances;
	FGUI_CHECK(shapes.size() == 6 && list.cmds.size() == 1);
	FGUI_CHECK(matches(list, 0, texture, { 0, 0, 160, 100 }, 0, 6));
	FGUI_CHECK(has_bounds(shapes[0], quad, -1.5f, 1.75f, 9.75f, 9.75f) && shapes[0].rotation == 0.25f);
	FGUI_CHECK(has_bounds(shapes[2], 2, -1.5f, 1.75f, 9.75f, 9.75f));
	// snapping the width instead of both edges would produce 10, not 9
	for (uint32_t type : { 1u, 3u }) {
		FGUI_CHECK(has_bounds(shapes[type], type, -1, 2, 9, 10));
		FGUI_CHECK(shapes[type].stroke_width == 1.25f && shapes[type].rotation == -0.375f);
	}
	FGUI_CHECK(has_bounds(shapes[4], image_quad, 8.25f, 11.5f, -9.75f, -9.75f));
	FGUI_CHECK(has_bounds(shapes[5], image_quad, 8, 2, -9, 10));
	for (int i : { 4, 5 }) {
		const auto& uv = shapes[i].uv;
		FGUI_CHECK(uv.x == 0 && uv.y == 0 && uv.z == 1 && uv.w == 1);
	}
	for (int i : { 0, 2, 4 }) {
		const auto& clr = shapes[i].clr;
		FGUI_CHECK(clr.x == color.m_r && clr.y == color.m_g && clr.z == color.m_b && clr.w == color.m_a);
	}
}

FGUI_TEST(descriptor_geometry) {
	c_renderer_fixture fixture;
	auto& renderer = fixture.m_renderer;
	const s_pointf a{ -1.5f, 4.25f }, b{ 9.5f, -0.5f }, c{ 2.25f, 10.5f };
	renderer.begin_frame();
	renderer.draw_line_desc({ { 2.25f, 8.75f }, { 9.75f, -1.25f }, {}, 0.25f });
	renderer.draw_line_desc({ { -2, 7.75f }, { 8.875f, 1 }, {}, 2.5f, pixel_snap::nearest });
	renderer.draw_line_desc({ { 3.5f, 6.5f }, { 3.5f, 6.5f }, {}, 1.5f, pixel_snap::nearest });
	renderer.draw_triangle_desc({ a, b, c });
	renderer.draw_triangle_desc({ a, b, c, {}, pixel_snap::nearest });
	renderer.end_frame();

	const auto& shapes = fixture.m_frames.at(0).instances;
	FGUI_CHECK(shapes.size() == 5);
	const auto line = [&](int i, float width, float x1, float y1, float x2, float y2) {
		const auto& p = shapes[i].params;
		return shapes[i].stroke_width == width && p.x == x1 && p.y == y1 && p.z == x2 && p.w == y2;
	};
	FGUI_CHECK(has_bounds(shapes[0], 4, 0, -3, 12, 14));
	FGUI_CHECK(line(0, 0.25f, 2.25f, 8.75f, 9.75f, -1.25f));
	FGUI_CHECK(has_bounds(shapes[1], 4, -4, -1, 15, 11));
	FGUI_CHECK(line(1, 2.5f, -1.5f, 7.5f, 8.5f, 1.5f));
	FGUI_CHECK(has_bounds(shapes[2], 4, 2, 5, 4, 4));
	FGUI_CHECK(line(2, 1.5f, 4, 7, 4, 7));
	const auto triangle = [&](int i, float x1, float y1, float x2, float y2, float x3, float y3) {
		const auto& uv = shapes[i].uv;
		const auto& p = shapes[i].params;
		return uv.x == x1 && uv.y == y1 && uv.z == x2 && uv.w == y2 &&
			p.x == x3 && p.y == y3 && p.z == 0 && p.w == 0;
	};
	FGUI_CHECK(has_bounds(shapes[3], 6, -3, -2, 14, 14));
	FGUI_CHECK(triangle(3, -1.5f, 4.25f, 9.5f, -0.5f, 2.25f, 10.5f));
	FGUI_CHECK(has_bounds(shapes[4], 6, -2, -1, 13, 13));
	FGUI_CHECK(triangle(4, -1, 4, 10, 0, 2, 11));
}

FGUI_TEST(descriptor_equal_fade) {
	c_renderer_fixture fixture;
	auto& renderer = fixture.m_renderer;
	s_rounded_quad_desc desc;
	desc.m_bounds = s_rectf::from_edges(8, 8, 48, 32);
	desc.m_color = { 0.957f, 0.3f, 0.7f, 0.969f };
	renderer.begin_frame();
	renderer.draw_rounded_quad_desc(desc);
	desc.m_bottom_color = desc.m_color;
	renderer.draw_rounded_quad_desc(desc);
	for (auto channel : { &s_color::m_r, &s_color::m_g, &s_color::m_b, &s_color::m_a }) {
		desc.m_bottom_color = desc.m_color;
		(*desc.m_bottom_color).*channel = 0.5f;
		renderer.draw_rounded_quad_desc(desc);
	}
	renderer.end_frame();

	const auto& shapes = fixture.m_frames.at(0).instances;
	FGUI_CHECK(shapes.size() == 6 && shapes[0].uv.x < 0);
	FGUI_CHECK(std::memcmp(&shapes[0], &shapes[1], sizeof(s_shape_instance)) == 0);
	for (int i = 2; i < 6; ++i)
		FGUI_CHECK(shapes[i].uv.x >= 0);
}

FGUI_TEST(descriptor_clips) {
	c_renderer_fixture fixture;
	auto& renderer = fixture.m_renderer;
	const auto draw = [&](float x) { renderer.draw_quad_desc({ s_rectf::from_edges(x, 0, 150, 100) }); };
	const float large = (std::numeric_limits<float>::max)();
	renderer.begin_frame();
	renderer.push_clip_rect_f(s_rectf::from_edges(-large, -large, 149.75f, large));
	draw(1);
	renderer.push_clip_rect({ 10, 4 }, { 100, 86 });
	draw(2);
	renderer.push_clip_rect_f(s_rectf::from_edges(8.75f, 7.5f, 42.5f, 96.75f));
	draw(3);
	renderer.push_clip_rect({ 12, 2 }, { 75, 30 });
	draw(4);
	renderer.pop_clip_rect();
	auto invalid = s_rectf::from_edges(12, 10, 22, 16);
	invalid.m_left = std::numeric_limits<float>::quiet_NaN();
	for (const auto& empty : { invalid, s_rectf::from_edges(22, 10, 12, 16), s_rectf::from_edges(12, 10, 22, 10),
		s_rectf::from_edges(12.6f, 10, 13.4f, 16), s_rectf::from_edges(42.5f, 10, 50, 16) }) {
		renderer.push_clip_rect_f(empty);
		draw(0);
		renderer.push_clip_rect({ 0, 0 }, { 160, 100 });
		draw(0);
		renderer.pop_clip_rect();
		renderer.pop_clip_rect();
		draw(5);
	}
	renderer.pop_clip_rect();
	renderer.push_clip_rect_f(s_rectf::from_edges(42.5f, 7.75f, 50.75f, 20.5f));
	draw(6);
	renderer.pop_clip_rect();
	draw(7);
	renderer.pop_clip_rect();
	draw(8);
	renderer.push_clip_rect_f({});
	renderer.end_frame();
	renderer.begin_frame();
	draw(9);
	renderer.end_frame();

	const s_rect outer{ 0, 0, 150, 100 }, parent{ 10, 4, 110, 90 }, child{ 10, 7, 42, 90 };
	const auto& list = fixture.m_frames.at(0);
	FGUI_CHECK(list.instances.size() == 12 && list.cmds.size() == 8);
	FGUI_CHECK(matches(list, 0, 0, outer, 0, 1));
	FGUI_CHECK(matches(list, 1, 0, parent, 1, 1));
	FGUI_CHECK(matches(list, 2, 0, child, 2, 1));
	FGUI_CHECK(matches(list, 3, 0, { 12, 7, 42, 32 }, 3, 1));
	FGUI_CHECK(matches(list, 4, 0, child, 4, 5));
	for (int i = 4; i < 9; ++i)
		FGUI_CHECK(is_draw(list, i, 5.f, quad));
	FGUI_CHECK(matches(list, 5, 0, { 42, 8, 51, 20 }, 9, 1));
	FGUI_CHECK(matches(list, 6, 0, parent, 10, 1));
	FGUI_CHECK(matches(list, 7, 0, outer, 11, 1));
	const auto& next = fixture.m_frames.at(1);
	FGUI_CHECK(next.instances.size() == 1 && next.cmds.size() == 1);
	FGUI_CHECK(matches(next, 0, 0, { 0, 0, 160, 100 }, 0, 1) && is_draw(next, 0, 9.f, quad));
}

FGUI_TEST(utf8_overlong) {
	c_text_fixture text;
	FGUI_CHECK(text.equivalent("A\xC0\x8A" "B", "A\uFFFD\uFFFDB"));
	FGUI_CHECK(text.equivalent("\xC1\x81", "\uFFFD\uFFFD"));
	FGUI_CHECK(text.equivalent("\xE0\x80\x8D", "\uFFFD\uFFFD\uFFFD"));
	FGUI_CHECK(text.equivalent("\xE0\x9F\xBF", "\uFFFD\uFFFD\uFFFD"));
	FGUI_CHECK(text.equivalent("\xF0\x80\x80\x89", "\uFFFD\uFFFD\uFFFD\uFFFD"));
	FGUI_CHECK(text.equivalent("\xF0\x8F\xBF\xBF", "\uFFFD\uFFFD\uFFFD\uFFFD"));
}

FGUI_TEST(utf8_invalid_scalars) {
	c_text_fixture text;
	FGUI_CHECK(text.equivalent("\xED\xA0\x80", "\uFFFD\uFFFD\uFFFD"));
	FGUI_CHECK(text.equivalent("\xED\xBF\xBF", "\uFFFD\uFFFD\uFFFD"));
	FGUI_CHECK(text.equivalent("\xF4\x90\x80\x80", "\uFFFD\uFFFD\uFFFD\uFFFD"));
	FGUI_CHECK(text.equivalent("\xF5\x80\x80\x80", "\uFFFD\uFFFD\uFFFD\uFFFD"));
	FGUI_CHECK(text.equivalent("\xF7\xBF\xBF\xBF", "\uFFFD\uFFFD\uFFFD\uFFFD"));
	FGUI_CHECK(text.equivalent("\x80\xBF\xF8\xFF", "\uFFFD\uFFFD\uFFFD\uFFFD"));
}

FGUI_TEST(utf8_recovery) {
	c_text_fixture text;
	FGUI_CHECK(text.equivalent("\xC2", "\uFFFD"));
	FGUI_CHECK(text.equivalent("\xE0\xA0", "\uFFFD"));
	FGUI_CHECK(text.equivalent("\xF4\x8F\xBF", "\uFFFD"));
	FGUI_CHECK(text.equivalent("\xE1\x80Z\x80", "\uFFFDZ\uFFFD"));
	FGUI_CHECK(text.equivalent("\xC2\r\xE2\x82\n\xF0\x90\x80\tZ", "\uFFFD\uFFFD\n\uFFFD\tZ"));
	FGUI_CHECK(text.equivalent("\xE1\x80\xC3\xA9\xF4\x90Z", "\uFFFD\u00E9\uFFFD\uFFFDZ"));
	FGUI_CHECK(text.equivalent("\xED\xA0", "\uFFFD\uFFFD"));
}

FGUI_TEST(utf8_valid) {
	c_text_fixture text;
	FGUI_CHECK(text.equivalent("\uFFFD", "?"));
	FGUI_CHECK(text.m_frames[0].instances.size() == 1);
	const auto glyph = text.m_renderer.measure_text("?", text.m_font);
	FGUI_CHECK(glyph.x > 0.f && glyph.y > 0.f);
	FGUI_CHECK(text.equivalent({}, ""));
	FGUI_CHECK(text.m_frames[0].instances.empty());
	const auto empty = text.m_renderer.measure_text({}, text.m_font);
	FGUI_CHECK(empty.x == 0.f && empty.y == glyph.y);
	FGUI_CHECK(text.equivalent(std::string_view("A\0Z", 3), "A?Z"));
	FGUI_CHECK(text.equivalent("\tA\r\nA", "    A\nA"));
	const auto& lines = text.m_frames[1].instances;
	FGUI_CHECK(lines.size() == 2 && lines[0].pos.x > lines[1].pos.x && lines[1].pos.y - lines[0].pos.y == glyph.y);
	FGUI_CHECK(text.equivalent("\xC3\xA9\xC3\xBF", "\u00E9\u00FF"));
	FGUI_CHECK(text.m_frames[1].instances.size() == 2);
	FGUI_CHECK(!text.equivalent("\xC3\xA9\xC3\xBF", "??"));
	FGUI_CHECK(text.equivalent("\x7F\xC2\x80\xDF\xBF", "???"));
	FGUI_CHECK(text.equivalent("\xE0\xA0\x80\xED\x9F\xBF\xEE\x80\x80\xEF\xBF\xBF", "????"));
	FGUI_CHECK(text.equivalent("\xF0\x90\x80\x80\xF4\x8F\xBF\xBF", "??"));
}

FGUI_TEST(image_decoder) {
	c_image_file file;
	file.write();
	const auto check = [](const detail::s_decoded_image& image) {
		FGUI_CHECK(image.m_pixels && image.m_width == 3 && image.m_height == 2);
		FGUI_CHECK(std::equal(straight_rgba.begin(), straight_rgba.end(), image.m_pixels.get()));
	};
	check(detail::decode_image_memory(encoded_png.data(), png_size));
	check(detail::decode_image_file(file.path()));
}

FGUI_TEST(image_upload) {
	c_renderer_fixture fixture;
	auto& renderer = fixture.m_renderer;
	const auto& upload = fixture.m_upload;
	auto pixels = straight_rgba;
	const auto raw = renderer.load_image(pixels.data(), 3, 2);
	FGUI_CHECK(raw && upload.m_calls == 1 && upload.m_width == 3 && upload.m_height == 2);
	FGUI_CHECK(pixels == straight_rgba);
	const std::vector<uint8_t> expected{
		121, 46, 2, 128, 1, 63, 19, 64, 149, 35, 66, 255,
		0, 0, 0, 0, 0, 1, 1, 1, 165, 36, 185, 221
	};
	FGUI_CHECK(upload.m_pixels == expected);

	auto encoded = encoded_png;
	const auto memory = renderer.load_image_from_memory(encoded.data(), png_size);
	FGUI_CHECK(memory && upload.m_calls == 2 && upload.m_width == 3 && upload.m_height == 2);
	FGUI_CHECK(upload.m_pixels == expected);
	FGUI_CHECK(encoded == encoded_png);

	c_image_file file;
	file.write();
	const auto disk = renderer.load_image(file.path());
	FGUI_CHECK(disk && upload.m_calls == 3 && upload.m_width == 3 && upload.m_height == 2);
	FGUI_CHECK(upload.m_pixels == expected);
	renderer.unload_image(raw);
	renderer.unload_image(memory);
	renderer.unload_image(disk);
}

FGUI_TEST(image_decode_failure) {
	c_renderer_fixture fixture;
	auto& renderer = fixture.m_renderer;
	auto& upload = fixture.m_upload;
	c_image_file file;
	c_error_log errors;
	FGUI_CHECK(!renderer.load_image(file.path()));
	file.write(8);
	FGUI_CHECK(!renderer.load_image(file.path()));
	FGUI_CHECK(!renderer.load_image_from_memory(nullptr, png_size));
	FGUI_CHECK(!renderer.load_image_from_memory(encoded_png.data(), 0));
	FGUI_CHECK(!renderer.load_image_from_memory(encoded_png.data(), -1));
	FGUI_CHECK(!renderer.load_image_from_memory(encoded_png.data(), 8));
	FGUI_CHECK(upload.m_calls == 0);
	const auto file_error = "[flashgui] Failed to load image " + file.path() + ": ";
	FGUI_CHECK(errors.text() == file_error + "can't fopen\n" + file_error + "first not IHDR\n"
		"[flashgui] load_image_from_memory: no data\n"
		"[flashgui] load_image_from_memory: no data\n"
		"[flashgui] load_image_from_memory: no data\n"
		"[flashgui] Failed to decode an image from memory: first not IHDR\n");

	file.write();
	upload.m_refuse = true;
	FGUI_CHECK(!renderer.load_image(file.path()) && upload.m_calls == 1);
	FGUI_CHECK(!renderer.load_image_from_memory(encoded_png.data(), png_size) && upload.m_calls == 2);
	upload.m_refuse = false;
	const auto disk = renderer.load_image(file.path());
	FGUI_CHECK(disk && upload.m_calls == 3);
	const auto memory = renderer.load_image_from_memory(encoded_png.data(), png_size);
	FGUI_CHECK(memory && upload.m_calls == 4);
	renderer.unload_image(disk);
	renderer.unload_image(memory);
}

namespace {
	class c_target_recorder final : public c_recording_backend {
	public:
		using c_recording_backend::c_recording_backend;

		texture_handle create_target(uint32_t width, uint32_t height) override {
			++m_creations;
			m_desc = { width, height };
			return m_refuse ? 0 : m_next_texture++;
		}
		bool accepts_target() const noexcept override { return m_accept && m_frame_result.m_recording == frame_recording::recording; }
		void begin_frame() override {
			++m_begins;
			m_frame_result = {};
			m_frame_result.m_recording = frame_recording::recording;
		}
		void submit_target(texture_handle target, const s_draw_list& producer, const s_draw_list& root) override {
			if (m_refuse)
				throw std::runtime_error("target submission refused");
			++m_pairs;
			m_texture = target;
			m_producer = producer;
			c_recording_backend::submit(root);
		}
		void end_frame() override {
			++m_ends;
			m_frees_at_end = texture_free_count();
			m_frame_result.m_issued = true;
			m_frame_result.m_recording = frame_recording::closed;
		}
		void abandon_frame() override {
			++m_abandons;
			m_frame_result.m_recording = frame_recording::discarded;
		}

		s_target_desc m_desc{};
		s_draw_list m_producer;
		texture_handle m_texture = 0;
		uint32_t m_creations = 0, m_begins = 0, m_pairs = 0, m_ends = 0, m_abandons = 0, m_frees_at_end = 0;
		bool m_accept = true, m_refuse = false;
	};

	class c_target_fixture {
	public:
		std::vector<s_draw_list> m_frames;
		s_upload m_upload;
		c_input m_input;
		std::unique_ptr<c_renderer> m_renderer;

		explicit c_target_fixture(uint32_t capacity = texture_capacity) {
			auto backend = std::make_unique<c_target_recorder>(m_frames, m_upload);
			backend->set_mode(render_mode::hosted);
			m_renderer = s_backend_access::make_renderer(std::move(backend), m_input, { capacity });
			m_renderer->initialize();
			m_renderer->set_frame_stats(true);
		}
		~c_target_fixture() { m_renderer->abandon_frame(); }
		c_target_recorder& backend() { return dynamic_cast<c_target_recorder&>(*s_backend_access::get(m_renderer.get())); }
	};
}

FGUI_TEST(renderer_target_dx11_import_rejected) {
	static_assert(std::is_same_v<decltype(&dx11_device), ID3D11Device* (*)(c_renderer&) noexcept>);
	static_assert(std::is_same_v<decltype(&import_dx11_image), image_handle (*)(c_renderer&, ID3D11ShaderResourceView*)>);
	c_target_fixture fixture(1);
	auto& renderer = *fixture.m_renderer;
	FGUI_CHECK(!dx11_device(renderer) && !import_dx11_image(renderer, nullptr));
	fixture.backend().set_mode(render_mode::standalone);
	FGUI_CHECK(!dx11_device(renderer) && !import_dx11_image(renderer, nullptr));
	FGUI_CHECK(!renderer.get_resource_stats().m_live_images && !fixture.m_upload.m_calls);
}

FGUI_TEST(renderer_target_handles) {
	static_assert(!std::is_same_v<target_handle, image_handle> && !std::is_same_v<target_handle, font_handle>);
	c_target_fixture fixture(1), other(1);
	auto& r = *fixture.m_renderer;
	auto& backend = fixture.backend();
	const auto bounds = s_rectf::from_edges(1, 2, 9, 6);
	const s_target_desc desc{ 8, 4 };
	{
		c_input source;
		auto ordinary = std::make_unique<c_recording_backend>(fixture.m_frames, fixture.m_upload);
		FGUI_CHECK(!ordinary->accepts_target());
		auto renderer = s_backend_access::make_renderer(std::move(ordinary), source, {});
		renderer->initialize();
		FGUI_CHECK(!renderer->create_target(desc));
	}
	FGUI_CHECK(!r.create_target({}) && !r.create_target({ 1, 0 }) && !r.create_target({ 0, 1 }));
	FGUI_CHECK(!r.create_target({ 16385, 1 }) && !r.create_target({ 1, 16385 }) && !r.create_target({ UINT32_MAX, UINT32_MAX }));
	backend.stop(true);
	FGUI_CHECK(!r.create_target(desc));
	backend.stop(false);
	FGUI_CHECK(!backend.m_creations && !fixture.m_upload.m_calls);
	backend.m_refuse = true;
	FGUI_CHECK(!r.create_target(desc) && backend.m_creations == 1 && !r.get_resource_stats().m_live_targets);
	backend.m_refuse = false;
	const auto first = r.create_target({ 16384, 1 });
	const auto foreign = other.m_renderer->create_target(desc);
	FGUI_CHECK(first && foreign && first != foreign && r.is_valid(first) && !r.is_valid(foreign));
	FGUI_CHECK(backend.m_desc.m_width == 16384 && backend.m_desc.m_height == 1);
	FGUI_CHECK(!r.create_target(desc) && !r.load_image(straight_rgba.data(), 3, 2));
	FGUI_CHECK(backend.m_creations == 2 && !fixture.m_upload.m_calls && !r.destroy_target(foreign));
	r.begin_frame();
	FGUI_CHECK(!r.begin_target(foreign) && r.begin_target(first) && r.end_target());
	FGUI_CHECK(!r.draw_target(foreign, bounds));
	r.abandon_frame();
	FGUI_CHECK(r.destroy_target(first) && !r.destroy_target(first));
	const auto next = r.create_target({ 1, 16384 });
	FGUI_CHECK(next && next != first && r.is_valid(next) && !r.is_valid(first));
	FGUI_CHECK(!r.destroy_target(first) && !r.destroy_target({}) && !r.is_valid(target_handle{}));
	r.begin_frame();
	FGUI_CHECK(!r.begin_target({}) && !r.begin_target(first) && r.begin_target(next) && r.end_target());
	FGUI_CHECK(!r.draw_target(first, bounds) && r.draw_target(next, bounds));
	r.end_frame();
	FGUI_CHECK(backend.m_texture == 3 && fixture.m_frames.at(0).instances.size() == 1);
	FGUI_CHECK(r.destroy_target(next) && other.m_renderer->destroy_target(foreign));
	FGUI_CHECK(fixture.m_upload.m_destroyed == std::vector<texture_handle>({ 2, 3 }));
}

FGUI_TEST(renderer_target_order) {
	c_target_fixture fixture;
	auto& r = *fixture.m_renderer;
	auto& backend = fixture.backend();
	const auto a = r.create_target({ 1, 1 }), b = r.create_target({ 12, 8 });
	const auto bounds = s_rectf::from_edges(0, 0, 12, 8);
	FGUI_CHECK(a && b && !r.begin_target(a) && !r.end_target() && !r.draw_target(a, bounds));
	r.begin_frame();
	FGUI_CHECK(!r.create_target({ 1, 1 }) && backend.m_creations == 2);
	backend.m_accept = false;
	FGUI_CHECK(!r.begin_target(b));
	backend.m_accept = true;
	FGUI_CHECK(!r.end_target() && !r.draw_target(b, bounds) && r.begin_target(b));
	FGUI_CHECK(!r.begin_target(a) && !r.begin_target(b) && !r.draw_target(b, bounds) && !r.draw_target(a, bounds));
	FGUI_CHECK(r.end_target() && !r.end_target() && !r.begin_target(a) && !r.begin_target(b));
	FGUI_CHECK(!r.draw_target(a, bounds) && !r.draw_target(b, {}));
	FGUI_CHECK(!r.draw_target(b, bounds, { 1, 1, 1, std::numeric_limits<float>::quiet_NaN() }));
	r.push_clip_rect({ 0, 0 }, { 0, 0 });
	FGUI_CHECK(!r.draw_target(b, bounds));
	r.pop_clip_rect();
	FGUI_CHECK(r.draw_target(b, bounds) && r.draw_target(b, s_rectf::from_edges(12, 0, 0, 8)));
	r.end_frame();
	FGUI_CHECK(backend.m_pairs == 1 && backend.m_texture == 3 && backend.m_producer.instances.empty());
	const auto& list = fixture.m_frames.at(0);
	FGUI_CHECK(list.instances.size() == 2 && matches(list, 0, 3, { 0, 0, 160, 100 }, 0, 2));
	FGUI_CHECK(has_bounds(list.instances.at(1), image_quad, 12, 0, -12, 8));
	r.begin_frame();
	FGUI_CHECK(!r.draw_target(b, bounds));
	r.draw_quad({ 7, 0 }, { 4, 4 }, tint);
	FGUI_CHECK(!r.begin_target(a));
	r.end_frame();
	FGUI_CHECK(fixture.m_frames.at(1).instances.size() == 1 && is_draw(fixture.m_frames.at(1), 0, 7, quad));

	r.begin_frame();
	r.push_clip_rect({ 3, 4 }, { 8, 6 });
	FGUI_CHECK(!r.begin_target(a));
	r.draw_quad({ 5, 4 }, { 2, 2 }, tint);
	r.pop_clip_rect();
	r.end_frame();
	FGUI_CHECK(matches(fixture.m_frames.at(2), 0, 0, { 3, 4, 11, 10 }, 0, 1));
	r.begin_frame();
	r.begin_layer(1);
	FGUI_CHECK(!r.begin_target(a));
	r.end_layer();
	FGUI_CHECK(!r.begin_target(a));
	r.abandon_frame();
	r.begin_frame();
	FGUI_CHECK(r.push_local_transform(s_affine2d::translation(1, 2)) && !r.begin_target(a));
	r.pop_local_transform();
	FGUI_CHECK(!r.begin_target(a));
	r.abandon_frame();
	r.begin_frame();
	r.push_clip_rect_f(bounds);
	r.pop_clip_rect();
	FGUI_CHECK(!r.begin_target(a));
	r.abandon_frame();
	FGUI_CHECK(backend.m_pairs == 1 && fixture.m_frames.size() == 3);
	FGUI_CHECK(r.destroy_target(a) && r.destroy_target(b));
}

FGUI_TEST(renderer_target_layers) {
	c_target_fixture fixture;
	auto& r = *fixture.m_renderer;
	const auto& backend = fixture.backend();
	const auto target = r.create_target({ 40, 24 });
	FGUI_CHECK(target && r.set_dpi_scale(2));
	r.begin_frame();
	FGUI_CHECK(r.begin_target(target));
	FGUI_CHECK(r.target_size().m_x == 20 && r.target_size().m_y == 12 && r.dpi_scale() == 2);
	FGUI_CHECK(r.set_dpi_scale(1));
	r.push_clip_rect_f(s_rectf::from_edges(2, 1, 30, 15));
	r.push_clip_rect({ 1, 3 }, { 39, 24 });
	r.begin_layer(2);
	r.draw_quad({ 1, 1 }, { 2, 2 }, tint);
	r.end_layer();
	r.draw_quad_desc({ s_rectf::from_edges(3, 2, 6, 5) });
	FGUI_CHECK(r.push_local_transform(s_affine2d::translation(10, 20)));
	FGUI_CHECK(r.end_target()); // producer clips and transform stop here
	s_pointf local;
	FGUI_CHECK(r.client_to_local({ 90, 60 }, local) && local.m_x == 45 && local.m_y == 30);
	FGUI_CHECK(r.target_size().m_x == 80 && r.target_size().m_y == 50 && r.dpi_scale() == 2);
	FGUI_CHECK(fixture.m_frames.empty() && !backend.m_pairs && !backend.m_ends);
	r.begin_layer(1);
	FGUI_CHECK(r.draw_target(target, s_rectf::from_edges(42, 25, 62, 37), { .25f, .5f, 1, .75f }));
	r.end_layer();
	r.push_clip_rect_f(s_rectf::from_edges(44, 27, 90, 60));
	r.draw_quad({ 90, 60 }, { 8, 8 }, tint);
	r.pop_clip_rect();
	r.end_frame();

	FGUI_CHECK(backend.m_begins == 1 && backend.m_pairs == 1 && backend.m_ends == 1 && fixture.m_frames.size() == 1);
	const auto& producer = backend.m_producer;
	FGUI_CHECK(producer.instances.size() == 2 && has_bounds(producer.instances.at(1), quad, 6, 4, 6, 6));
	FGUI_CHECK(matches(producer, 0, 0, { 4, 3, 40, 24 }, 1, 1) && matches(producer, 1, 0, { 0, 0, 40, 24 }, 0, 1));
	const auto& root = fixture.m_frames.at(0);
	FGUI_CHECK(root.instances.size() == 2 && is_draw(root, 1, 90, quad));
	FGUI_CHECK(matches(root, 0, 0, { 88, 54, 160, 100 }, 1, 1) && matches(root, 1, backend.m_texture, { 0, 0, 160, 100 }, 0, 1));
	const auto& sample = root.instances.at(0);
	FGUI_CHECK(backend.m_texture == 2 && sample.pos.x == 84 && sample.pos.y == 50 && sample.size.x == 40 && sample.size.y == 24);
	FGUI_CHECK(sample.clr.x == .25f && sample.clr.y == .5f && sample.clr.z == 1 && sample.clr.w == .75f);
	s_frame_stats stats{};
	FGUI_CHECK(r.get_frame_stats(stats) && stats.m_frame_id == 1 && stats.m_submitted && !stats.m_abandoned);
	FGUI_CHECK(stats.m_instances == 4 && stats.m_commands == 4);
	r.begin_frame();
	FGUI_CHECK(r.dpi_scale() == 1 && r.target_size().m_x == 160 && r.target_size().m_y == 100);
	FGUI_CHECK(r.begin_target(target) && r.end_target());
	r.end_frame();
	FGUI_CHECK(backend.m_pairs == 2 && backend.m_producer.instances.empty() && fixture.m_frames.at(1).instances.empty());
	FGUI_CHECK(r.get_frame_stats(stats) && stats.m_frame_id == 2 && !stats.m_instances && !stats.m_commands);
	FGUI_CHECK(r.destroy_target(target));
}

FGUI_TEST(renderer_target_abandon) {
	c_target_fixture fixture;
	auto& r = *fixture.m_renderer;
	const auto& backend = fixture.backend();
	const auto target = r.create_target({ 16, 8 });
	const auto bounds = s_rectf::from_edges(1, 2, 17, 10);
	const auto begin = [&] {
		r.begin_frame();
		FGUI_CHECK(!r.draw_target(target, bounds) && r.begin_target(target));
		r.draw_quad({ 4, 0 }, { 1, 1 }, tint);
	};
	begin();
	r.begin_layer(1);
	r.push_clip_rect({ 1, 1 }, { 2, 2 });
	FGUI_CHECK(r.push_local_transform(s_affine2d::translation(5, 0)));
	r.abandon_frame();
	FGUI_CHECK(!r.end_target() && backend.m_abandons == 1);
	FGUI_CHECK(r.target_size().m_x == 160 && r.target_size().m_y == 100);
	begin();
	FGUI_CHECK(r.end_target() && r.draw_target(target, bounds));
	r.abandon_frame();
	FGUI_CHECK(backend.m_abandons == 2);
	begin();
	begin(); // forgotten producer
	bool rejected = false;
	try {
		r.end_frame(); // unclosed producer
	} catch (const std::logic_error&) {
		rejected = true;
	}
	FGUI_CHECK(rejected);
	FGUI_CHECK(!r.end_target() && !s_backend_access::frame_open(r));
	FGUI_CHECK(!backend.m_ends && !backend.m_pairs && fixture.m_frames.empty());
	s_frame_stats stats{};
	FGUI_CHECK(r.get_frame_stats(stats) && stats.m_frame_id == 4 && stats.m_abandoned && !stats.m_submitted);
	begin();
	FGUI_CHECK(r.end_target() && r.draw_target(target, bounds));
	r.end_frame();
	FGUI_CHECK(backend.m_pairs == 1 && backend.m_ends == 1 && fixture.m_frames.size() == 1);
	FGUI_CHECK(backend.m_producer.instances.size() == 1 && matches(backend.m_producer, 0, 0, { 0, 0, 16, 8 }, 0, 1));
	FGUI_CHECK(fixture.m_frames.at(0).instances.size() == 1 && r.destroy_target(target));
}

FGUI_TEST(renderer_target_retire) {
	c_target_fixture fixture;
	auto& r = *fixture.m_renderer;
	const auto& backend = fixture.backend();
	const auto bounds = s_rectf::from_edges(0, 0, 8, 4);
	const auto record = [&] {
		const auto target = r.create_target({ 8, 4 });
		FGUI_CHECK(target && r.get_resource_stats().m_live_targets == 1);
		r.begin_frame();
		FGUI_CHECK(r.begin_target(target));
		r.draw_quad({ 0, 0 }, { 8, 4 }, tint);
		FGUI_CHECK(r.end_target() && r.draw_target(target, bounds));
		FGUI_CHECK(r.destroy_target(target) && !r.is_valid(target) && !r.destroy_target(target));
		FGUI_CHECK(!r.draw_target(target, bounds));
		const auto stats = r.get_resource_stats();
		FGUI_CHECK(!stats.m_live_targets && stats.m_pending_releases == 1);
	};
	record();
	FGUI_CHECK(fixture.m_upload.m_destroyed.empty());
	r.end_frame();
	FGUI_CHECK(backend.m_texture == 2 && !backend.m_frees_at_end && backend.m_producer.instances.size() == 1);
	FGUI_CHECK(matches(fixture.m_frames.at(0), 0, 2, { 0, 0, 160, 100 }, 0, 1));
	FGUI_CHECK(!r.get_resource_stats().m_pending_releases && fixture.m_upload.m_destroyed == std::vector<texture_handle>({ 2 }));
	record();
	fixture.backend().m_refuse = true;
	bool refused = false;
	try {
		r.end_frame();
	} catch (const std::runtime_error&) {
		refused = true;
	}
	FGUI_CHECK(refused && r.get_resource_stats().m_pending_releases == 1);
	r.abandon_frame();
	FGUI_CHECK(backend.m_pairs == 1 && backend.m_ends == 1 && fixture.m_frames.size() == 1);
	FGUI_CHECK(!r.get_resource_stats().m_pending_releases && fixture.m_upload.m_destroyed == std::vector<texture_handle>({ 2, 3 }));
	fixture.backend().m_refuse = false;
	const auto replacement = r.create_target({ 8, 4 });
	r.begin_frame();
	FGUI_CHECK(r.begin_target(replacement) && r.destroy_target(replacement));
	FGUI_CHECK(r.end_target() && !r.draw_target(replacement, bounds));
	r.end_frame();
	FGUI_CHECK(backend.m_pairs == 2 && backend.m_texture == 4 && backend.m_frees_at_end == 2);
	FGUI_CHECK(fixture.m_upload.m_destroyed == std::vector<texture_handle>({ 2, 3, 4 }));
}
