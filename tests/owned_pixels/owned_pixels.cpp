#include "readback.h"
#include "../owned_process.h"
#include "../pixel_scene.h"
#include "../unpaced.h"
#include <flashgui_dx11.h>

namespace {
	using namespace fgui;
	using namespace fgui::tests;
	using namespace fgui::tests::pixel_scene;

	enum class owned_mode { standalone, hosted, composition };
	enum class scene_background { full, region, none };

	struct s_reference {
		pixels m_black;
		pixels m_transparent;
	};

	class c_session {
	public:
		c_session() { FGUI_CHECK(!render && !window); }
		c_session(const c_session&) = delete;
		c_session& operator=(const c_session&) = delete;
		~c_session() {
			if (render)
				render->abandon_frame();
			render.reset();
			window.reset();
		}
	};

	void pump() {
		MSG msg{};
		while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
			FGUI_CHECK(msg.message != WM_QUIT);
			TranslateMessage(&msg);
			DispatchMessageW(&msg);
		}
	}

	void end(const c_readback& capture, UINT expected) {
		render->end_frame();
		pump();
		FGUI_CHECK(capture.samples() == expected && is_window_alive() && !is_device_lost());
	}

	void check_blank(const c_readback& capture) {
		const auto before = capture.samples();
		render->begin_frame();
		FGUI_CHECK(capture.samples() == before);
		end(capture, before + 1);
		compare("clear", capture.frame(), pixels(size_t(window->width) * window->height, transparent), window->width, window->height);
	}

	void abandon(const c_readback& capture) {
		const auto before = capture.samples();
		render->begin_frame();
		render->draw_quad({ 0, 0 }, window->get_size(), opaque);
		render->abandon_frame();
		FGUI_CHECK(capture.samples() == before);
		render->begin_frame();
		render->push_clip_rect({ 0, 0 }, { 16, 16 });
		render->draw_quad({ 0, 0 }, window->get_size(), opaque);
		// the next begin drops the unended frame; only the empty one can submit
		check_blank(capture);
		FGUI_CHECK(capture.samples() == before + 1);
	}

	void check_output(const pixels& frame, const rgba& marker, scene_background background, s_reference& reference) {
		const auto width = window->width, height = window->height;
		FGUI_CHECK(width > 96 && height > 64 && frame.size() == size_t(width) * height);
		pixels region(96 * 64);
		for (size_t y = 0; y < 64; ++y)
			std::copy_n(frame.data() + width * y, 96, region.data() + 96 * y);

		const bool backed = background != scene_background::none;
		auto& prior = backed ? reference.m_black : reference.m_transparent;
		// only the first DX11 scene for each background supplies the glyph reference
		const auto& sample = prior.empty() ? region : prior;
		pixels expected(frame.size(), background == scene_background::full ? black : transparent);
		for (size_t y = 0; y < 64; ++y)
			std::copy_n(sample.data() + 96 * y, 96, expected.data() + width * y);
		expected.back() = marker;
		compare(prior.empty() ? "target" : "parity", frame, expected, width, height);
		check_scene(region, backed ? black : transparent);
		if (prior.empty())
			prior = region;
	}

	void scene(const c_readback& capture, const s_assets& assets, scene_background background, s_reference& reference) {
		const auto before = capture.samples();
		render->begin_frame();
		if (background != scene_background::none)
			render->draw_quad({ 0, 0 }, background == scene_background::full ? window->get_size() : vec2i{ 96, 64 }, { 0, 0, 0, 1 });
		draw_scene(assets);
		const auto red = static_cast<uint8_t>(before * 17 + 1);
		render->draw_quad(window->get_size() - 1, { 1, 1 }, { red / 255.f, 0, 1, 1 });
		end(capture, before + 1);
		check_output(capture.frame(), { red, 0, 255, 255 }, background, reference);
	}

	void skip(const c_readback& capture) {
		const auto before = capture.samples();
		render->begin_frame();
		render->draw_quad({ 0, 0 }, window->get_size(), opaque);
		end(capture, before);
	}

	void resize(const c_readback& capture, vec2i size, bool standalone) {
		const auto hwnd = window->handle;
		RECT outer{}, client{};
		FGUI_CHECK(GetWindowRect(hwnd, &outer) && GetClientRect(hwnd, &client));
		FGUI_CHECK(client.right != size.x && client.bottom != size.y);
		FGUI_CHECK(SetWindowPos(hwnd, nullptr, 0, 0, outer.right - outer.left + size.x - client.right,
			outer.bottom - outer.top + size.y - client.bottom, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE));
		pump();
		FGUI_CHECK(GetClientRect(hwnd, &client) && client.right == size.x && client.bottom == size.y);
		FGUI_CHECK(window->needs_resize() == standalone);
		if (standalone)
			skip(capture);
		FGUI_CHECK(!window->needs_resize());
	}

	void minimize_restore(const c_readback& capture, bool standalone) {
		const auto hwnd = window->handle;
		ShowWindow(hwnd, SW_SHOWMINNOACTIVE);
		if (!standalone)
			ShowWindow(hwnd, SW_HIDE);
		pump();
		FGUI_CHECK(IsIconic(hwnd) && window->minimized());
		skip(capture);
		ShowWindow(hwnd, SW_SHOWNOACTIVATE);
		if (!standalone)
			ShowWindow(hwnd, SW_HIDE);
		pump();
		FGUI_CHECK(!IsIconic(hwnd) && !window->minimized() && !window->needs_resize());
		RECT client{};
		FGUI_CHECK(GetClientRect(hwnd, &client) && UINT(client.right) == window->width && UINT(client.bottom) == window->height);
	}

	void exercise(gpu_api api, HWND caller, bool composition, UINT count, s_reference& reference, bool debug) {
		const bool standalone = !caller;
		const auto expected = count + (standalone ? 6u : 4u);
		c_readback capture(api, count, composition);
		HWND hwnd = nullptr;
		{
			c_session session;
			if (api == gpu_api::dx11)
				FGUI_CHECK(caller ? initialize_dx11(caller, count, composition) : initialize_unpaced_dx11(count));
			else
				FGUI_CHECK(caller ? initialize(caller, count, composition) : initialize_unpaced(count));
			pump();
			FGUI_CHECK(is_window_alive() && !is_device_lost());
			hwnd = window->handle;
			FGUI_CHECK(GetWindowThreadProcessId(hwnd, nullptr) == GetCurrentThreadId());
			if (caller)
				FGUI_CHECK(hwnd == caller && !IsWindowVisible(caller));
			else
				window->set_window_input(false);
			set_vsync(false);
			const auto assets = load_scene();
			const auto partial = [&] {
				if (standalone)
					scene(capture, assets, scene_background::region, reference);
				scene(capture, assets, scene_background::none, reference);
			};
			// prepaint without assuming rotation or retention after present
			for (UINT i = 0; i < count; ++i)
				scene(capture, assets, scene_background::full, reference);
			abandon(capture);
			partial();
			resize(capture, count == 2 ? vec2i{ 331, 193 } : vec2i{ 419, 237 }, standalone);
			partial();
			minimize_restore(capture, standalone);
			scene(capture, assets, scene_background::full, reference);
			FGUI_CHECK(capture.samples() == expected);
			std::printf("resized/restored=%ux%u samples=%u\n", window->width, window->height, capture.samples());
		}
		pump();
		FGUI_CHECK(!render && !window && capture.samples() == expected);
		FGUI_CHECK(standalone ? !IsWindow(hwnd) : IsWindow(caller) && !IsWindowVisible(caller));
		if (api == gpu_api::dx12 && debug)
			FGUI_CHECK(capture.has_dx12_layer());
		capture.check_messages();
	}

	void run(const char* name, owned_mode mode) {
		if (!owned_worker(name)) {
			FGUI_CHECK(!render && !window);
			return;
		}
		const bool debug = request_dx12_debug();
		const bool composition = mode == owned_mode::composition;
		std::unique_ptr<HWND__, decltype(&DestroyWindow)> caller(nullptr, DestroyWindow);
		if (mode != owned_mode::standalone) {
			const DWORD style = WS_EX_NOACTIVATE | (composition ? WS_EX_NOREDIRECTIONBITMAP : 0);
			caller.reset(CreateWindowExW(style, L"STATIC", nullptr, WS_POPUP, 0, 0, 128, 81,
				nullptr, nullptr, GetModuleHandleW(nullptr), nullptr));
			FGUI_CHECK(caller && !IsWindowVisible(caller.get()));
		}
		s_reference reference;
		for (auto api : { gpu_api::dx11, gpu_api::dx12 }) {
			if (caller && api == gpu_api::dx12) {
				FGUI_CHECK(SetWindowPos(caller.get(), nullptr, 0, 0, 128, 81, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE));
				pump();
			}
			for (UINT count : { 2u, 3u })
				exercise(api, caller.get(), composition, count, reference, debug);
		}
	}
}

FGUI_TEST(pixels_standalone) {
	run("pixels_standalone", owned_mode::standalone);
}

FGUI_TEST(pixels_hosted) {
	run("pixels_hosted", owned_mode::hosted);
}

FGUI_TEST(pixels_composition) {
	run("pixels_composition", owned_mode::composition);
}
