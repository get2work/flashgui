#include "gpu_fixture.h"
#include "owned_process.h"
#include <flashgui_dx11.h>
#include "../flashgui/resources.h"
#include "unpaced.h"
#include <dcomp.h>
#include <dxgi1_6.h>
#include <cstdio>
#include <string>
#include <vector>

namespace {
	using namespace fgui;
	using namespace fgui::tests;

	enum class owned_mode { standalone, hosted, composition };
	constexpr uint8_t green[] = { 0, 216, 0, 85 };
	const DirectX::XMFLOAT4 white{ 1, 1, 1, 1 };

	bool pump() {
		MSG msg{};
		bool quit = false;
		while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
			if (msg.message == WM_QUIT) {
				FGUI_CHECK(!quit && msg.wParam == 0);
				quit = true;
				continue;
			}
			TranslateMessage(&msg);
			DispatchMessageW(&msg);
		}
		return quit;
	}

	void check_active() {
		FGUI_CHECK(!pump());
		FGUI_CHECK(render && window && is_window_alive() && !is_device_lost());
	}

	void check_idle() {
		FGUI_CHECK(!pump());
		FGUI_CHECK(!render && !window && !is_window_alive() && !is_device_lost());
	}

	class c_session {
	public:
		c_session() { check_idle(); }
		c_session(const c_session&) = delete;
		c_session& operator=(const c_session&) = delete;
		~c_session() {
			std::puts(" teardown");
			if (render)
				render->abandon_frame();
			render.reset();
			window.reset();
		}
	};

	// only classify a missing capability after a failed first initialization
	void check_support(gpu_api api, bool composition) {
		if (api == gpu_api::dx12) {
			ComPtr<IDXGIFactory7> factory;
			const auto hr = CreateDXGIFactory2(0, IID_PPV_ARGS(&factory));
			if (hr == E_NOINTERFACE)
				FGUI_SKIP("IDXGIFactory7 unavailable");
			FGUI_CHECK(SUCCEEDED(hr));
			ComPtr<IDXGIAdapter1> adapter;
			const auto found = factory->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter));
			if (found == DXGI_ERROR_NOT_FOUND)
				FGUI_SKIP("no DX12 adapter");
			FGUI_CHECK(SUCCEEDED(found));
			if (D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), nullptr) == DXGI_ERROR_UNSUPPORTED)
				FGUI_SKIP("selected adapter lacks DX12 feature level 11_0");
		} else {
			const auto probe = [](D3D_DRIVER_TYPE driver) {
				D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
				return D3D11CreateDevice(nullptr, driver, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
					&level, 1, D3D11_SDK_VERSION, nullptr, nullptr, nullptr);
			};
			if (probe(D3D_DRIVER_TYPE_HARDWARE) == DXGI_ERROR_UNSUPPORTED && probe(D3D_DRIVER_TYPE_WARP) == DXGI_ERROR_UNSUPPORTED)
				FGUI_SKIP("no hardware or WARP DX11 device with BGRA support");
		}
		if (composition) {
			ComPtr<IDCompositionDevice> device;
			const auto hr = DCompositionCreateDevice(nullptr, IID_PPV_ARGS(&device));
			if (hr == DWM_E_COMPOSITIONDISABLED || hr == E_NOTIMPL || hr == DXGI_ERROR_UNSUPPORTED)
				FGUI_SKIP("DirectComposition unavailable on private desktop");
		}
	}

	void check_messages(IDXGIInfoQueue* queue) {
		if (!queue) {
			std::printf("DXGI info queue unavailable\n");
			return;
		}
		const auto count = queue->GetNumStoredMessages(DXGI_DEBUG_ALL);
		for (UINT64 i = 0; i < count; ++i) {
			SIZE_T size = 0;
			FGUI_CHECK(SUCCEEDED(queue->GetMessage(DXGI_DEBUG_ALL, i, nullptr, &size)));
			std::vector<BYTE> bytes(size);
			auto message = reinterpret_cast<DXGI_INFO_QUEUE_MESSAGE*>(bytes.data());
			FGUI_CHECK(SUCCEEDED(queue->GetMessage(DXGI_DEBUG_ALL, i, message, &size)));
			if (message->Severity <= DXGI_INFO_QUEUE_MESSAGE_SEVERITY_WARNING) {
				std::printf("DXGI #%d: %s\n", message->ID, message->pDescription);
				FGUI_CHECK(false);
			}
		}
		FGUI_CHECK(queue->GetNumMessagesDiscardedByMessageCountLimit(DXGI_DEBUG_ALL) == 0);
		std::printf("DXGI info queue checked\n");
	}

	void check_composition(HWND host, bool occupied) {
		std::printf(occupied ? " composition-bound" : "composition-released\n");
		// a window has only one topmost DirectComposition target
		ComPtr<IDCompositionDevice> device;
		ComPtr<IDCompositionTarget> target;
		FGUI_CHECK(SUCCEEDED(DCompositionCreateDevice(nullptr, IID_PPV_ARGS(&device))));
		const auto hr = device->CreateTargetForHwnd(host, TRUE, &target);
		if (occupied)
			FGUI_CHECK(hr == DCOMPOSITION_ERROR_WINDOW_ALREADY_COMPOSED && !target);
		else
			FGUI_CHECK(hr == S_OK && target);
	}

	bool initialize_owned(gpu_api api, HWND host, UINT count, bool composition) {
		if (api == gpu_api::dx11)
			return host ? initialize_dx11(host, count, composition) : initialize_unpaced_dx11(count);
		return host ? initialize(host, count, composition) : initialize_unpaced(count);
	}

	void check_binding(gpu_api api, HWND host, bool composition) {
		const auto renderer = render.get();
		const auto binding = window.get();
		const auto hwnd = window->handle;
		FGUI_CHECK(GetWindowThreadProcessId(hwnd, nullptr) == GetCurrentThreadId());
		FGUI_CHECK(IsWindowUnicode(hwnd));
		if (host)
			FGUI_CHECK(hwnd == host && !IsWindowVisible(host));
		else
			window->set_window_input(false);

		// same API accepts but must not rebind; a different API must reject
		FGUI_CHECK(initialize_owned(api, nullptr, 4, false));
		const auto other = api == gpu_api::dx11 ? gpu_api::dx12 : gpu_api::dx11;
		FGUI_CHECK(!initialize_owned(other, host, 4, composition));
		FGUI_CHECK(render.get() == renderer && window.get() == binding && window->handle == hwnd);
		check_active();
	}

	vec2i client_size() {
		RECT client{};
		FGUI_CHECK(GetClientRect(window->handle, &client));
		return { static_cast<int>(client.right), static_cast<int>(client.bottom) };
	}

	void check_size(vec2i expected) {
		FGUI_CHECK(window->get_size().x == expected.x && window->get_size().y == expected.y);
	}

	void begin() {
		check_active();
		render->begin_frame();
		FGUI_CHECK(!is_device_lost() && !window->needs_resize());
	}

	void end() {
		const auto before = input.get_frame();
		render->end_frame();
		FGUI_CHECK(input.get_frame() == before + 1);
		check_active();
	}

	void resize(vec2i size, bool hosted) {
		std::printf(" resize=%dx%d", size.x, size.y);
		const auto old = client_size();
		const auto cached = window->get_size();
		FGUI_CHECK(size.x != old.x && size.y != old.y);
		RECT outer{};
		const auto hwnd = window->handle;
		FGUI_CHECK(GetWindowRect(hwnd, &outer));
		FGUI_CHECK(SetWindowPos(hwnd, nullptr, 0, 0, outer.right - outer.left + size.x - old.x,
			outer.bottom - outer.top + size.y - old.y, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE));
		check_active();
		FGUI_CHECK(!window->minimized() && client_size().x == size.x && client_size().y == size.y);
		FGUI_CHECK(window->needs_resize() == !hosted);
		check_size(hosted ? cached : size);
		// standalone consumes WM_SIZE; hosted polls, retaining the last nonempty dimensions
		begin();
		check_size(size.x ? size : cached);
		end();
	}

	void minimize_restore(bool hosted) {
		const auto size = client_size();
		const auto hwnd = window->handle;
		std::printf(" minimize");
		ShowWindow(hwnd, SW_SHOWMINNOACTIVE);
		if (hosted)
			ShowWindow(hwnd, SW_HIDE);
		check_active();
		FGUI_CHECK(IsIconic(hwnd) && window->minimized());
		FGUI_CHECK(!hosted || !IsWindowVisible(hwnd));
		begin();
		render->draw_quad({ 0, 0 }, size, white);
		end();
		check_size(size);
		std::printf(" restore");
		ShowWindow(hwnd, SW_SHOWNOACTIVATE);
		if (hosted)
			ShowWindow(hwnd, SW_HIDE);
		check_active();
		FGUI_CHECK(!IsIconic(hwnd) && !window->minimized());
		FGUI_CHECK(!hosted || !IsWindowVisible(hwnd));
		FGUI_CHECK(client_size().x == size.x && client_size().y == size.y);
		begin();
		check_size(size);
		end();
	}

	void abandon() {
		std::printf(" explicit-abandon");
		const auto start = input.get_frame();
		const auto image = render->load_image(green, 1, 1);
		const auto& resources = s_backend_access::resources(*render);
		const auto slot = resources.resolve(image);
		FGUI_CHECK(image && slot == 4);
		begin();
		render->draw_image(image, { 8, 0 }, { 16, 16 });
		render->unload_image(image);
		const auto held = render->load_image(green, 1, 1);
		FGUI_CHECK(held && held != image && resources.resolve(held) == 5);
		FGUI_CHECK(!resources.resolve(image));
		render->abandon_frame();
		render->abandon_frame();
		FGUI_CHECK(input.get_frame() == start + 1 && !is_device_lost());
		const auto replacement = render->load_image(green, 1, 1);
		FGUI_CHECK(replacement && replacement != image && resources.resolve(replacement) == slot);

		// give each DX11 completion query real work instead of polling consecutive idle markers
		std::printf(" reuse");
		begin();
		render->draw_image(held, { 8, 0 }, { 16, 16 });
		end();
		std::printf(" implicit-abandon");
		begin();
		render->push_clip_rect({ 0, 0 }, { 16, 16 });
		render->draw_image(replacement, { 0, 0 }, { 16, 16 });
		render->unload_image(replacement);
		begin();
		FGUI_CHECK(input.get_frame() == start + 3);
		const auto next = render->load_image(green, 1, 1);
		FGUI_CHECK(next && next != replacement && next != image && resources.resolve(next) == slot);
		FGUI_CHECK(!resources.resolve(replacement) && !resources.resolve(image) && resources.resolve(held) == 5);
		render->draw_image(next, { 32, 0 }, { 16, 16 });
		render->unload_image(next);
		end();
		FGUI_CHECK(input.get_frame() == start + 4);
		std::printf(" retire-held");
		begin();
		render->draw_image(held, { 32, 0 }, { 16, 16 });
		render->unload_image(held);
		end();
		FGUI_CHECK(input.get_frame() == start + 5);
	}

	void scene(image_handle image, font_handle font, bool full) {
		std::printf(full ? " opaque" : " partial");
		begin();
		const auto size = client_size();
		check_size(size);
		if (full)
			render->draw_quad({ 0, 0 }, size, { 0, 0, 0, 1 });
		render->draw_quad({ 0, 0 }, { 16, 16 }, { 216.f / 255, 0, 0, 1.f / 3 });
		render->draw_image(image, { 8, 0 }, { 16, 16 });
		render->draw_quad({ 16, 0 }, { 16, 16 }, { 0, 0, 216.f / 255, 1.f / 3 });
		render->draw_quad({ 24, 0 }, { 16, 16 }, { 1, 1, 0, 1 });
		render->draw_image(image, { 32, 0 }, { 16, 16 });
		render->draw_text("H", { 4, 28 }, font, white);
		render->draw_quad(size - 1, { 1, 1 }, white);
		end();
	}

	void exercise(bool hosted, UINT count) {
		const auto initial = client_size();
		FGUI_CHECK(initial.x >= 96 && initial.y >= 64 && !window->minimized());
		check_size(initial);
		std::printf("assets");
		const auto font = render->get_font(L"Verdana", 24);
		const auto image = render->load_image(green, 1, 1);
		FGUI_CHECK(font && image);
		const auto extent = render->measure_text("H", font);
		FGUI_CHECK(extent.x > 0 && extent.y > 0);
		const auto start = input.get_frame();
		set_vsync(false);
		std::printf(" empty");
		begin();
		end();
		scene(image, font, false);
		scene(image, font, true);
		abandon();
		resize({ 332, 192 }, hosted);
		scene(image, font, false);
		minimize_restore(hosted);
		scene(image, font, true);
		if (hosted)
			resize({ 0, 0 }, true);
		resize({ 419, 237 }, hosted);
		for (UINT i = 0; i <= count; ++i)
			scene(image, font, i % 2 == 0);
		FGUI_CHECK(render->get_font(L"Verdana", 24) == font);
		const auto after = render->measure_text("H", font);
		FGUI_CHECK(extent.x == after.x && extent.y == after.y);
		std::printf(" unload-image");
		render->unload_image(image);
		begin();
		render->draw_text("H", { 4, 28 }, font, white);
		end();
		std::printf(" unload-font");
		render->unload_font(font);
		FGUI_CHECK(!is_device_lost());
		begin();
		render->draw_quad(client_size() - 1, { 1, 1 }, white);
		end();
		std::printf(" wait-for-gpu");
		render->wait_for_gpu();
		check_active();
		FGUI_CHECK(input.get_frame() == start + 17 + count + hosted);
		const auto dpi = GetDpiForWindow(window->handle);
		FGUI_CHECK(dpi);
		std::printf("\nowned buffers=%u dpi=%u client=%dx%d -> 332x192%s -> 419x237 ended=%llu\n",
			count, dpi, initial.x, initial.y, hosted ? " -> 0x0" : "", input.get_frame() - start);
	}

	void check_font() {
		ComPtr<IDWriteFactory> factory;
		ComPtr<IDWriteFontCollection> families;
		FGUI_CHECK(SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), &factory)));
		FGUI_CHECK(SUCCEEDED(factory->GetSystemFontCollection(&families)));
		UINT32 index = 0;
		BOOL found = FALSE;
		FGUI_CHECK(SUCCEEDED(families->FindFamilyName(L"Verdana", &index, &found)));
		if (!found)
			FGUI_SKIP("Verdana not installed");
	}

	void run_owned(gpu_api api, owned_mode mode) {
		const bool hosted = mode != owned_mode::standalone;
		const bool composition = mode == owned_mode::composition;
		const std::string name = !hosted ? "gpu_standalone" : composition ? "gpu_composition" : "gpu_hosted";
		const auto before = input.get_frame();
		if (!owned_worker(name + (api == gpu_api::dx11 ? "_dx11" : "_dx12"))) {
			FGUI_CHECK(!render && !window && input.get_frame() == before);
			return;
		}

		if (api == gpu_api::dx12)
			request_dx12_debug();
		std::puts("owned setup");
		check_font();
		ComPtr<IDXGIInfoQueue> queue;
		const auto hr = DXGIGetDebugInterface1(0, IID_PPV_ARGS(&queue));
		FGUI_CHECK(SUCCEEDED(hr) || hr == DXGI_ERROR_SDK_COMPONENT_MISSING || hr == E_NOINTERFACE ||
			hr == HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND));
		std::unique_ptr<HWND__, decltype(&DestroyWindow)> host(nullptr, DestroyWindow);
		if (hosted) {
			const DWORD style = WS_EX_NOACTIVATE | (composition ? WS_EX_NOREDIRECTIONBITMAP : 0);
			host.reset(CreateWindowExW(style, L"STATIC", nullptr, WS_POPUP, 0, 0, 96, 64,
				nullptr, nullptr, GetModuleHandleW(nullptr), nullptr));
			FGUI_CHECK(host && !IsWindowVisible(host.get()));
		}
		const auto style = hosted ? GetWindowLongPtrW(host.get(), GWL_STYLE) : 0;
		const auto ex_style = hosted ? GetWindowLongPtrW(host.get(), GWL_EXSTYLE) : 0;
		for (UINT count : { 2u, 3u }) {
			HWND hwnd = nullptr;
			{
				std::printf("owned buffers=%u initialize\n", count);
				c_session session;
				const bool initialized = initialize_owned(api, host.get(), count, composition);
				if (!initialized && count == 2) {
					FGUI_CHECK(!render && !window);
					check_support(api, composition);
				}
				FGUI_CHECK(initialized);
				check_active();
				hwnd = window->handle;
				check_binding(api, host.get(), composition);
				exercise(hosted, count);
				if (composition)
					check_composition(hwnd, true);
				if (!hosted && count == 2) {
					std::printf(" close");
					FGUI_CHECK(PostMessageW(hwnd, WM_CLOSE, 0, 0));
					FGUI_CHECK(pump() && !is_window_alive() && !is_device_lost());
				}
			}
			check_idle();
			if (hosted) {
				FGUI_CHECK(IsWindow(hwnd) && !IsWindowVisible(hwnd));
				FGUI_CHECK(GetWindowLongPtrW(hwnd, GWL_STYLE) == style);
				FGUI_CHECK(GetWindowLongPtrW(hwnd, GWL_EXSTYLE) == ex_style);
				if (composition)
					check_composition(hwnd, false);
			} else {
				FGUI_CHECK(!IsWindow(hwnd));
			}
		}
		if (host) {
			FGUI_CHECK(DestroyWindow(host.get()));
			host.release();
			check_idle();
		}
		std::printf("owned diagnostics: ");
		check_messages(queue.Get());
	}
}

FGUI_TEST(gpu_standalone_dx11) {
	run_owned(gpu_api::dx11, owned_mode::standalone);
}

FGUI_TEST(gpu_standalone_dx12) {
	run_owned(gpu_api::dx12, owned_mode::standalone);
}

FGUI_TEST(gpu_hosted_dx11) {
	run_owned(gpu_api::dx11, owned_mode::hosted);
}

FGUI_TEST(gpu_hosted_dx12) {
	run_owned(gpu_api::dx12, owned_mode::hosted);
}

FGUI_TEST(gpu_composition_dx11) {
	run_owned(gpu_api::dx11, owned_mode::composition);
}

FGUI_TEST(gpu_composition_dx12) {
	run_owned(gpu_api::dx12, owned_mode::composition);
}
