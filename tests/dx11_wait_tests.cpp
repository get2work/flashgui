#include "gpu_watchdog.h"
#include "pixel_scene.h"
#include <flashgui_dx11.h>
#include "../flashgui/resources.h"
#include <algorithm>
#include <cstring>
#include <memory>
#include <vector>

namespace {
	using namespace fgui;
	using namespace fgui::tests;

	struct s_session {
		~s_session() {
			if (render)
				render->abandon_frame();
			render.reset();
			window.reset();
		}
	};

	void wait_twice() {
		render->wait_for_gpu();
		render->wait_for_gpu();
		FGUI_CHECK(is_window_alive() && !is_device_lost());
	}

	void check_pair(c_gpu_fixture& gpu, rgba left, rgba right, bool profile, bool unloaded) {
		FGUI_CHECK(!is_device_lost());
		s_frame_stats stats{};
		FGUI_CHECK(render->get_frame_stats(stats) == profile);
		if (profile) {
			FGUI_CHECK(stats.m_submitted && !stats.m_presented && !stats.m_skipped && !stats.m_abandoned);
			FGUI_CHECK(stats.m_draw_calls == 2 && stats.m_drawn_instances == 2 && !stats.m_dropped_instances);
			FGUI_CHECK((stats.m_gpu_wait_ns != 0) == unloaded);
		}
		pixels expected(96 * 64, right);
		for (int y = 0; y < 64; ++y)
			std::fill_n(expected.begin() + y * 96, 48, left);
		pixel_scene::compare(unloaded ? "unloaded" : "reused", gpu.readback(), expected, 96, 64);
		gpu.present();
	}
}

FGUI_TEST(gpu_wait_host_dx11) {
	c_gpu_watchdog watchdog("gpu_wait_host_dx11");
	FGUI_CHECK(!window && !render);
	const std::unique_ptr<HWND__, decltype(&DestroyWindow)> hwnd(CreateWindowExW(WS_EX_NOACTIVATE,
		L"STATIC", nullptr, WS_POPUP, 0, 0, 96, 64, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr), DestroyWindow);
	FGUI_CHECK(hwnd && !IsWindowVisible(hwnd.get()));

	DXGI_SWAP_CHAIN_DESC desc{};
	desc.BufferDesc.Width = 96;
	desc.BufferDesc.Height = 64;
	desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	desc.SampleDesc.Count = 1;
	desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
	desc.BufferCount = 2;
	desc.OutputWindow = hwnd.get();
	desc.Windowed = TRUE;
	desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
	ComPtr<ID3D11Device> device;
	ComPtr<ID3D11DeviceContext> context;
	ComPtr<IDXGISwapChain> chain;
	const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
	const auto hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
		&level, 1, D3D11_SDK_VERSION, &desc, &chain, &device, nullptr, &context);
	if (hr == DXGI_ERROR_UNSUPPORTED)
		FGUI_SKIP("DX11 hardware device or flip swapchain unavailable");
	FGUI_CHECK(hr == S_OK);

	D3D11_BUFFER_DESC buffer{};
	buffer.ByteWidth = 64 * 1024;
	ComPtr<ID3D11Buffer> source, staging;
	FGUI_CHECK(device->CreateBuffer(&buffer, nullptr, &source) == S_OK);
	buffer.Usage = D3D11_USAGE_STAGING;
	buffer.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	FGUI_CHECK(device->CreateBuffer(&buffer, nullptr, &staging) == S_OK);

	for (bool profile : { false, true }) {
		s_session session;
		FGUI_CHECK(initialize_dx11(2, chain.Get(), hwnd.get()));
		render->set_frame_stats(profile);
		wait_twice();
		render->begin_frame();
		render->draw_quad({ 0, 0 }, { 96, 64 }, { 1, 0, 0, 1 });
		render->end_frame();
		wait_twice();
		s_frame_stats stats{};
		FGUI_CHECK(render->get_frame_stats(stats) == profile);
		if (profile)
			FGUI_CHECK(stats.m_submitted && !stats.m_presented && stats.m_drawn_instances == 1);

		// only the host has queued work since the last drain. no fixture flush or map retry.
		const std::vector<uint8_t> data(buffer.ByteWidth, profile ? 0x35 : 0xca);
		context->UpdateSubresource(source.Get(), 0, nullptr, data.data(), 0, 0);
		context->CopyResource(staging.Get(), source.Get());
		render->wait_for_gpu();
		D3D11_MAPPED_SUBRESOURCE mapped{};
		FGUI_CHECK(context->Map(staging.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped) == S_OK);
		const bool equal = std::memcmp(mapped.pData, data.data(), data.size()) == 0;
		context->Unmap(staging.Get(), 0);
		FGUI_CHECK(equal && !is_device_lost());
	}
	UINT presents = 0;
	FGUI_CHECK(chain->GetLastPresentCount(&presents) == S_OK && !presents);
	FGUI_CHECK(device->GetDeviceRemovedReason() == S_OK && IsWindow(hwnd.get()) && !IsWindowVisible(hwnd.get()));
}

FGUI_TEST(gpu_wait_unload_dx11) {
	c_gpu_watchdog watchdog("gpu_wait_unload_dx11");
	c_gpu_fixture gpu(gpu_api::dx11);
	constexpr rgba red{ 255, 0, 0, 255 }, blue{ 0, 0, 255, 255 };
	for (bool profile : { false, true }) {
		gpu.attach();
		render->set_frame_stats(profile);
		wait_twice();
		gpu.clear();
		render->begin_frame();
		const auto a = render->load_image(red.data(), 1, 1);
		const auto& resources = s_backend_access::resources(*render);
		const auto first = resources.resolve(a);
		FGUI_CHECK(a && first == 2);
		render->draw_image(a, { 0, 0 }, { 48, 64 });
		render->unload_image(a);
		const auto b = render->load_image(blue.data(), 1, 1);
		const auto second = resources.resolve(b);
		FGUI_CHECK(b && b != a && second == 3 && !resources.resolve(a));
		render->draw_image(b, { 48, 0 }, { 48, 64 });
		render->unload_image(b);
		render->end_frame();

		// both slots must be reusable before any host readback can force completion.
		const auto c = render->load_image(blue.data(), 1, 1);
		const auto d = render->load_image(red.data(), 1, 1);
		FGUI_CHECK(c && d && c != a && d != b && c != d);
		FGUI_CHECK(!resources.resolve(a) && !resources.resolve(b));
		FGUI_CHECK(resources.resolve(c) == first && resources.resolve(d) == second);
		wait_twice();
		check_pair(gpu, red, blue, profile, true);
		gpu.clear();
		render->begin_frame();
		render->draw_image(c, { 0, 0 }, { 48, 64 });
		render->draw_image(d, { 48, 0 }, { 48, 64 });
		render->end_frame();
		wait_twice();
		check_pair(gpu, blue, red, profile, false);
		gpu.detach();
	}
	gpu.finish();
}
