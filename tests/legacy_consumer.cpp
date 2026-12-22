#include <flashgui.h>
#include <flashgui_dx11.h>
#include <flashgui_dx12.h>
#include <type_traits>
#include <utility>

#include "test.h"

namespace {
	using namespace fgui;

	static_assert(std::is_same_v<decltype(render), std::unique_ptr<c_renderer>>);
	static_assert(std::is_same_v<decltype(window), std::unique_ptr<c_window>>);
	static_assert(std::is_same_v<decltype(input), c_input>);
	static_assert(!std::is_copy_constructible_v<c_context> && !std::is_copy_assignable_v<c_context>);
	static_assert(!std::is_move_constructible_v<c_context> && !std::is_move_assignable_v<c_context>);
	static_assert(!std::is_convertible_v<s_context_config, c_context>);
	static_assert(std::is_same_v<decltype(&c_context::get_input), c_input& (c_context::*)() noexcept>);
	static_assert(std::is_same_v<decltype(&c_context::get_window), c_window* (c_context::*)() const noexcept>);
	static_assert(std::is_same_v<decltype(&c_context::get_renderer), c_renderer* (c_context::*)() const noexcept>);
	static_assert(std::is_same_v<decltype(&c_context::shutdown), void (c_context::*)() noexcept>);
	static_assert(std::is_same_v<decltype(&c_renderer::get_resource_stats), s_resource_stats (c_renderer::*)() const noexcept>);
	static_assert(std::is_same_v<texture_handle, uint16_t> && texture_capacity == 254);
	static_assert(s_context_config{}.m_resource_capacity == texture_capacity);
	static_assert(!std::is_constructible_v<image_handle, font_handle> && !std::is_constructible_v<font_handle, image_handle>);
	static_assert(!std::is_invocable_v<decltype(&c_renderer::unload_image), c_renderer&, font_handle>);
	static_assert(!std::is_invocable_v<decltype(&c_renderer::unload_font), c_renderer&, image_handle>);

	// a cast would hide competing overloads from these checks
	static_assert(std::is_same_v<decltype(&c_renderer::draw_quad), void (c_renderer::*)(vec2i, vec2i, DirectX::XMFLOAT4, float)>);
	static_assert(std::is_same_v<decltype(&c_renderer::draw_quad_outline), void (c_renderer::*)(vec2i, vec2i, DirectX::XMFLOAT4, float, float)>);
	static_assert(std::is_same_v<decltype(&c_renderer::draw_line), void (c_renderer::*)(vec2i, vec2i, DirectX::XMFLOAT4, float)>);
	static_assert(std::is_same_v<decltype(&c_renderer::draw_circle), void (c_renderer::*)(vec2i, vec2i, DirectX::XMFLOAT4, float)>);
	static_assert(std::is_same_v<decltype(&c_renderer::draw_circle_outline), void (c_renderer::*)(vec2i, vec2i, DirectX::XMFLOAT4, float, float)>);
	static_assert(std::is_same_v<decltype(&c_renderer::draw_triangle), void (c_renderer::*)(vec2i, vec2i, vec2i, DirectX::XMFLOAT4)>);
	static_assert(std::is_same_v<decltype(&c_renderer::draw_image), void (c_renderer::*)(image_handle, vec2i, vec2i, DirectX::XMFLOAT4)>);
	static_assert(std::is_same_v<decltype(&c_renderer::push_clip_rect), void (c_renderer::*)(vec2i, vec2i)>);
	static_assert(std::is_same_v<decltype(&c_renderer::pop_clip_rect), void (c_renderer::*)()>);

	template <typename t_handle>
	void check_handle() {
		static_assert(std::is_trivially_copyable_v<t_handle>);
		static_assert(!std::is_constructible_v<t_handle, texture_handle> && !std::is_constructible_v<t_handle, int>);
		static_assert(!std::is_convertible_v<t_handle, texture_handle> && !std::is_convertible_v<t_handle, bool>);
		const t_handle empty{};
		static_assert(noexcept(std::declval<const c_renderer&>().is_valid(empty)));
		static_assert(std::is_same_v<decltype(std::declval<const c_renderer&>().is_valid(empty)), bool>);
		t_handle token = 0;
		FGUI_CHECK(!empty && token == empty && 0 == token && token == 0);
		token = 0;
		FGUI_CHECK(!(token != 0) && !(0 != token));
	}

	// keep the references through release dead-code elimination without starting a device
	template <typename t_function>
	void link_only(t_function* function) {
		auto volatile entry = function;
		(void)entry;
	}

	void draw_legacy_frame() {
		const DirectX::XMFLOAT4 white{ 1.f, 1.f, 1.f, 1.f };
		const uint8_t pixel[]{ 255, 128, 0, 255 };
		const fgui::image_handle image = fgui::render->load_image(pixel, 1, 1);
		const fgui::font_handle font = fgui::render->get_font(L"Segoe UI", 16);

		const vec2i origin{ 12, 12 };
		const vec2f extent{ 80.5f, 40.5f };
		(void)s_shape_instance{ {}, { 80, 40 }, white };
		(void)s_shape_instance{ origin, extent, { 1.f, 0.f, 0.f, 0.5f } };

		fgui::render->begin_frame();
		fgui::render->push_clip_rect({}, extent);
		fgui::render->draw_quad({}, {}, {});
		fgui::render->draw_quad({ 12.5f, 12.5f }, extent, white, 0.3f);
		fgui::render->draw_circle(origin, { 80.5f, 40.5f }, white);
		fgui::render->draw_circle({}, extent, { 0.f, 1.f, 0.f, 0.5f }, 0.3f);
		fgui::render->draw_triangle({}, origin, extent, { 1.f, 0.f, 0.f, 1.f });
		fgui::render->draw_line({ 12.5f, 54.5f }, extent, white, 3.f);
		if (image)
			fgui::render->draw_image(image, origin, extent, { 1.f, 0.5f, 0.f, 0.5f });
		fgui::render->pop_clip_rect();

		fgui::render->draw_quad({ 0, 0 }, fgui::window->get_size(), { 0.f, 0.f, 0.f, 1.f });
		fgui::render->push_clip_rect({ 8, 8 }, { 240, 80 });
		// the first optional float is width for quads but angle for circles
		fgui::render->draw_quad_outline({}, extent, white);
		fgui::render->draw_quad_outline(origin, { 80.5f, 40.5f }, white, 2.f);
		fgui::render->draw_quad_outline({ 12, 12 }, { 80, 40 }, white, 2.f, 0.3f);
		fgui::render->draw_circle_outline({}, extent, white);
		fgui::render->draw_circle_outline(origin, { 80.5f, 40.5f }, white, 0.3f);
		fgui::render->draw_circle_outline({ 108, 12 }, { 80, 40 }, white, 0.3f, 2.f);
		fgui::render->draw_line({ 12, 54 }, { 188, 54 }, white);
		if (image)
			fgui::render->draw_image(image, { 196, 12 }, { 40, 40 });
		if (font) {
			const fgui::vec2i size = fgui::render->measure_text("legacy", font);
			fgui::render->draw_text("legacy", { 12, 60 }, font, white);
			fgui::render->draw_text("consumer", { 16 + size.x, 60 }, L"Segoe UI", 16, white);
		}
		fgui::render->pop_clip_rect();
		fgui::render->end_frame();
		if (font)
			fgui::render->unload_font(font);
		if (image)
			fgui::render->unload_image(image);
	}
}

FGUI_TEST(legacy_consumer) {
	check_handle<fgui::image_handle>();
	check_handle<fgui::font_handle>();
	link_only(draw_legacy_frame);
	link_only<bool(UINT)>(fgui::initialize);
	link_only<bool(HWND, UINT, bool)>(fgui::initialize);
	link_only<bool(UINT, IDXGISwapChain3*, ID3D12CommandQueue*, HWND)>(fgui::initialize);
	link_only<bool(UINT)>(fgui::initialize_dx11);
	link_only<bool(HWND, UINT, bool)>(fgui::initialize_dx11);
	link_only<bool(UINT, IDXGISwapChain*, HWND)>(fgui::initialize_dx11);

	link_only<bool(fgui::c_context&, UINT)>(fgui::initialize);
	link_only<bool(fgui::c_context&, HWND, UINT, bool)>(fgui::initialize);
	link_only<bool(fgui::c_context&, UINT, IDXGISwapChain3*, ID3D12CommandQueue*, HWND)>(fgui::initialize);
	link_only<bool(fgui::c_context&, UINT)>(fgui::initialize_dx11);
	link_only<bool(fgui::c_context&, HWND, UINT, bool)>(fgui::initialize_dx11);
	link_only<bool(fgui::c_context&, UINT, IDXGISwapChain*, HWND)>(fgui::initialize_dx11);
	link_only<bool(const fgui::c_context&)>(fgui::is_window_alive);
	link_only<bool(const fgui::c_context&)>(fgui::is_device_lost);

	fgui::c_context context;
	FGUI_CHECK(!context.get_renderer() && !context.get_window() && &context.get_input() != &fgui::input);
	fgui::set_vsync(context, false);
	fgui::release_swapchain_buffers(context);
	FGUI_CHECK(!fgui::recreate_swapchain_buffers(context));
	FGUI_CHECK(!fgui::is_window_alive(context) && !fgui::is_device_lost(context));
	context.shutdown();
	context.shutdown();

	FGUI_CHECK(!fgui::render && !fgui::window);
	fgui::set_vsync(false);
	fgui::release_swapchain_buffers();
	FGUI_CHECK(!fgui::recreate_swapchain_buffers());
	FGUI_CHECK(!fgui::is_window_alive());
	FGUI_CHECK(!fgui::is_device_lost());

	const fgui::vec2i truncated{ -1.75f, 1.5f };
	const fgui::vec2i snapped = fgui::vec2f{ -1.75f, 1.5f };
	FGUI_CHECK(truncated.x == -1 && truncated.y == 1);
	FGUI_CHECK(snapped.x == -2 && snapped.y == 2);
}
