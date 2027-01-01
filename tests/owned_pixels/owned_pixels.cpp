#include "readback.h"
#include "../owned_process.h"
#include "../pixel_scene.h"
#include "../unpaced.h"
#include "../window_backend.h"
#include <flashgui_dx11.h>
#include <cstdlib>

namespace {
	using namespace fgui;
	using namespace fgui::tests;
	using namespace fgui::tests::pixel_scene;

	enum class owned_mode { standalone, transparent, hosted, composition };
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
		const bool submit = expected != capture.samples();
		render->end_frame();
		const auto& result = s_backend_access::get(render.get())->frame_result();
		if (result.m_signal_error) {
			// no proof for the issued work, not even the readback fence
			std::fprintf(stderr, "DX12 frame signal failed before Present: 0x%08x\n", unsigned(result.m_signal_error));
			std::fflush(stderr);
			std::_Exit(1);
		}
		if (submit) {
			// the readback precedes Present, which can report occlusion on the private desktop
			const bool presented = result.m_issued && ((result.m_present == frame_present::presented && result.m_present_hr == S_OK) ||
				(result.m_present == frame_present::other_status && result.m_present_hr == DXGI_STATUS_OCCLUDED));
			if (!presented)
				std::printf("Present status=%d hr=0x%08x issued=%d lost=%d\n", int(result.m_present), unsigned(result.m_present_hr),
					int(result.m_issued), int(is_device_lost()));
			FGUI_CHECK(presented);
		} else {
			FGUI_CHECK(!result.m_issued && result.m_present == frame_present::not_attempted);
		}
		pump();
		FGUI_CHECK(!is_device_lost() && get_context_status().m_state == context_state::healthy);
		FGUI_CHECK(capture.samples() == expected && is_window_alive());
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
		FGUI_CHECK(!is_device_lost());
		FGUI_CHECK(capture.samples() == before);
		render->begin_frame();
		render->push_clip_rect({ 0, 0 }, { 16, 16 });
		render->draw_quad({ 0, 0 }, window->get_size(), opaque);
		// the next begin drops the unended frame; only the empty one can submit
		check_blank(capture);
		FGUI_CHECK(capture.samples() == before + 1);
	}

	pixels check_target(const pixels& frame, const rgba& margin, const rgba& marker, const pixels& prior) {
		const auto width = window->width, height = window->height;
		FGUI_CHECK(width > 96 && height > 64 && frame.size() == size_t(width) * height);
		pixels region(96 * 64);
		for (size_t y = 0; y < 64; ++y)
			std::copy_n(frame.data() + width * y, 96, region.data() + 96 * y);

		const auto& sample = prior.empty() ? region : prior;
		pixels expected(frame.size(), margin);
		for (size_t y = 0; y < 64; ++y)
			std::copy_n(sample.data() + 96 * y, 96, expected.data() + width * y);
		expected.back() = marker;
		compare(prior.empty() ? "target" : "parity", frame, expected, width, height);
		return region;
	}

	void check_output(const pixels& frame, const rgba& marker, scene_background background, s_reference& reference) {
		const bool backed = background != scene_background::none;
		// only the first DX11 scene for each background supplies the glyph reference
		auto& prior = backed ? reference.m_black : reference.m_transparent;
		const auto region = check_target(frame, background == scene_background::full ? black : transparent, marker, prior);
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

	pixels mode_frame(const c_readback& capture, const s_assets& assets, bool mixed) {
		const auto before = capture.samples();
		render->begin_frame();
		pixel_scene::draw_mode(*render, assets, mixed);
		end(capture, before + 1);
		return check_target(capture.frame(), transparent, transparent, {});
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
		const auto expected = count + (standalone ? 8u : 6u);
		c_readback capture(api, count, composition);
		HWND hwnd = nullptr;
		{
			c_session session;
			if (standalone && composition) {
				s_window_desc desc;
				desc.m_size = { 320.f, 200.f };
				desc.m_scale_with_dpi = false;
				desc.m_activate = false;
				desc.m_transparent = true;
				FGUI_CHECK(api == gpu_api::dx11 ? initialize_dx11(desc, count) : initialize(desc, count));
				FGUI_CHECK(unpace(render.get()));
			} else if (api == gpu_api::dx11) {
				FGUI_CHECK(caller ? initialize_dx11(caller, count, composition) : initialize_unpaced_dx11(count));
			} else {
				FGUI_CHECK(caller ? initialize(caller, count, composition) : initialize_unpaced(count));
			}
			pump();
			FGUI_CHECK(is_window_alive() && !is_device_lost());
			const auto mode = get_render_mode();
			FGUI_CHECK(mode == (standalone ? render_mode::standalone : render_mode::caller_window));
			hwnd = window->handle;
			FGUI_CHECK(GetWindowThreadProcessId(hwnd, nullptr) == GetCurrentThreadId());
			if (caller)
				FGUI_CHECK(hwnd == caller && !IsWindowVisible(caller));
			else {
				FGUI_CHECK(window->desc().m_transparent == composition);
				window->set_window_input(false);
			}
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
			const auto immediate = mode_frame(capture, assets, false);
			const auto mixed = mode_frame(capture, assets, true);
			pixel_scene::check_mode_pair(immediate, mixed, transparent);
			minimize_restore(capture, standalone);
			scene(capture, assets, scene_background::full, reference);
			FGUI_CHECK(capture.samples() == expected && get_render_mode() == mode);
			std::printf("resized/restored=%ux%u samples=%u mode=%s composition=%d pair=immediate+mixed\n",
				window->width, window->height, capture.samples(), mode == render_mode::standalone ? "standalone" : "caller_window", int(composition));
		}
		pump();
		FGUI_CHECK(!render && !window && get_render_mode() == render_mode::none && capture.samples() == expected);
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
		const bool composition = mode == owned_mode::composition || mode == owned_mode::transparent;
		std::unique_ptr<HWND__, decltype(&DestroyWindow)> caller(nullptr, DestroyWindow);
		if (mode == owned_mode::hosted || mode == owned_mode::composition) {
			const DWORD style = WS_EX_NOACTIVATE | (composition ? WS_EX_NOREDIRECTIONBITMAP : 0);
			caller.reset(CreateWindowExW(style, L"STATIC", nullptr, WS_POPUP, 0, 0, 128, 81,
				nullptr, nullptr, GetModuleHandleW(nullptr), nullptr));
			FGUI_CHECK(caller && !IsWindowVisible(caller.get()));
		} else {
			disable_text_service();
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

FGUI_TEST(pixels_import_dx11) {
	if (!owned_worker("pixels_import_dx11"))
		return;
	disable_text_service();
	c_readback capture(gpu_api::dx11, 2, false);
	{
		c_session session;
		FGUI_CHECK(initialize_unpaced_dx11(2));
		pump();
		auto* device = dx11_device(*render);
		FGUI_CHECK(device && !import_dx11_image(*render, nullptr));
		ComPtr<ID3D11DeviceContext> immediate;
		device->GetImmediateContext(&immediate);
		D3D11_TEXTURE2D_DESC desc{};
		desc.Width = 8;
		desc.Height = 4;
		desc.MipLevels = desc.ArraySize = 1;
		desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		desc.SampleDesc.Count = 4;
		desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
		ComPtr<ID3D11Texture2D> target, resolved;
		ComPtr<ID3D11RenderTargetView> output;
		ComPtr<ID3D11ShaderResourceView> view;
		FGUI_CHECK(SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &target)));
		FGUI_CHECK(SUCCEEDED(device->CreateRenderTargetView(target.Get(), nullptr, &output)));
		FGUI_CHECK(SUCCEEDED(device->CreateShaderResourceView(target.Get(), nullptr, &view)));
		FGUI_CHECK(!import_dx11_image(*render, view.Get()));
		desc.SampleDesc.Count = 1;
		desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		desc.Format = DXGI_FORMAT_R8G8B8A8_TYPELESS;
		FGUI_CHECK(SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &resolved)));
		D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
		srv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
		srv.Texture2D.MipLevels = 1;
		srv.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
		FGUI_CHECK(SUCCEEDED(device->CreateShaderResourceView(resolved.Get(), &srv, &view)));
		FGUI_CHECK(!import_dx11_image(*render, view.Get()));
		srv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		FGUI_CHECK(SUCCEEDED(device->CreateShaderResourceView(resolved.Get(), &srv, &view)));
		const auto image = import_dx11_image(*render, view.Get());
		const auto size = render->image_size(image);
		FGUI_CHECK(render->is_valid(image) && size.m_x == 8 && size.m_y == 4);
		FGUI_CHECK(render->get_resource_stats().m_live_images == 1);

		// the import is live, not a snapshot of the texture at registration
		const float color[] = { 64.f / 255.f, 0.f, 32.f / 255.f, 128.f / 255.f };
		immediate->ClearRenderTargetView(output.Get(), color);
		immediate->ResolveSubresource(resolved.Get(), 0, target.Get(), 0, srv.Format);
		render->begin_frame();
		FGUI_CHECK(!dx11_device(*render) && !import_dx11_image(*render, view.Get()));
		view.Reset();
		resolved.Reset();
		render->draw_image(image, { 0, 0 }, { 8, 4 });
		render->unload_image(image);
		FGUI_CHECK(!render->is_valid(image) && render->get_resource_stats().m_pending_releases == 1);
		end(capture, 1);
		pixels expected(capture.frame().size(), transparent);
		for (size_t row = 0; row < 4; ++row)
			std::fill_n(expected.data() + row * window->width, 8, rgba{ 64, 0, 32, 128 });
		compare("import", capture.frame(), expected, window->width, window->height);
		FGUI_CHECK(!render->get_resource_stats().m_pending_releases);
		const auto replacement = render->load_image(white.data(), 1, 1);
		FGUI_CHECK(replacement && replacement != image && !render->is_valid(image));
	}
	capture.check_messages();
}

FGUI_TEST(pixels_standalone) {
	run("pixels_standalone", owned_mode::standalone);
}

FGUI_TEST(pixels_transparent) {
	run("pixels_transparent", owned_mode::transparent);
}

FGUI_TEST(pixels_hosted) {
	run("pixels_hosted", owned_mode::hosted);
}

FGUI_TEST(pixels_composition) {
	run("pixels_composition", owned_mode::composition);
}
