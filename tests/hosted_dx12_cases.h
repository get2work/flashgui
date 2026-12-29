#pragma once
#include "hosted_dx12_fixture.h"
#include "hosted_fixture.h"
#include "owned_process.h"
#include "pixel_scene.h"
#include "../flashgui/dx12_custody.h"
#include <imm.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>

#pragma comment(lib, "imm32.lib")

namespace fgui::tests {
	// the only cases that may skip, by name: a real driver needs the owner's word, refused allocations need the debug heap
	inline bool may_skip(std::string_view name) {
#ifndef _DEBUG
		if (name == "hosted_out_of_memory_dx12")
			return true;
#endif
		for (const std::string_view each : { "hosted_hardware_null_descriptor_dx12", "hosted_hardware_rgba8_dx12", "hosted_hardware_bgra8_dx12", "hosted_hardware_rgb10_dx12" })
			if (name == each)
				return true;
		return false;
	}

	// from any other case a skip is a failure, or a missing capability would look like an ordinary run
	inline void run_dx12_case(const char* name, void (*worker)()) {
		if (!may_skip(name))
			forbid_skips();
		if (owned_worker(name))
			worker();
	}
}

// shared by the hosted d3d12 cases. every case runs in a process of its own
#define FGUI_DX12_TEST(name) \
	static void name##_worker(); \
	FGUI_TEST(name) { ::fgui::tests::run_dx12_case(#name, name##_worker); } \
	static void name##_worker()

#define FGUI_RESULT(call, status) FGUI_CHECK(returns((call), hosted_status::status))

namespace fgui::tests {
	using pixel_scene::check_scene, pixel_scene::compare, pixel_scene::draw_scene, pixel_scene::load_scene, pixel_scene::opaque;
	using painting = std::function<void(c_renderer&)>;

	inline constexpr rgba background = pixel_scene::host;
	inline constexpr rgba white = pixel_scene::white;
	inline constexpr rgba red{ 255, 0, 0, 255 };
	inline constexpr rgba green{ 0, 255, 0, 255 };
	inline constexpr rgba blue{ 0, 0, 255, 255 };
	inline constexpr rgba yellow{ 255, 255, 0, 255 };

	inline void check_custody(uint32_t entries, uint32_t retained) {
		const auto stats = get_retention_stats();
		if (stats.m_entries != entries || stats.m_retained_entries != retained)
			std::printf("custody %u entries, %u retained instead of %u and %u\n", stats.m_entries, stats.m_retained_entries, entries, retained);
		FGUI_CHECK(stats.m_entries == entries && stats.m_retained_entries == retained);
	}

	inline UINT64 submit_checked(c_dx12_host& host, const s_recording& recording) {
		try {
			const auto value = host.submit(recording);
			FGUI_CHECK(value && value != UINT64_MAX);
			host.wait(value);
			const c_host_scope scope;
			FGUI_CHECK(host.fence()->GetCompletedValue() == value && host.device()->GetDeviceRemovedReason() == S_OK);
			return value;
		} catch (...) {
			// the recording must outlive unproven work
			std::fprintf(stderr, "hosted DX12 submission completion unproven\n");
			std::fflush(stderr);
			std::_Exit(1);
		}
	}

	// a whole frame: background, ui, a copy of the target, submission and report. returns what the gpu made of it
	inline s_recording show(c_dx12_host& host, c_dx12_ui& ui, const s_dx12_target& target, const std::function<void()>& draw) {
		auto recording = host.record();
		host.clear(recording, target, background);
		ui.begin(recording, target);
		draw();
		ui.end();
		host.capture(recording, target);
		const auto value = host.submit(recording);
		host.open();
		host.wait(value);
		ui.submitted(ui.frame(), value);
		return recording;
	}

	inline void shared_scene(c_renderer& renderer) {
		const auto assets = load_scene(renderer);
		draw_scene(assets, renderer);
		// the frame still draws them
		renderer.unload_image(assets.m_green);
		renderer.unload_image(assets.m_yellow);
		renderer.unload_font(assets.m_font);
	}

	// the shared scene with exact interiors. the ui is loose afterwards
	inline void check_shared_scene(c_dx12_host& host, c_dx12_ui& ui, const s_dx12_target& target) {
		ui.loose();
		check_scene(host.read(show(host, ui, target, [&] { shared_scene(ui.renderer()); })), background);
		host.check();
	}

	// everything of the library is gone, then everything of the host
	inline void finish(c_dx12_host& host) {
		auto& watch = c_dx12_watch::get();
		if (watch.live_total())
			std::printf("%u objects are left\n", watch.live_total());
		FGUI_CHECK(!watch.live_total());
		check_custody(0, 0);
		host.finish();
	}

	// only for healthy hosts with every submission already drained by submit_checked
	inline void finish_checked(c_dx12_host& host) {
		const c_host_scope scope;
		const ComPtr<ID3D12Device> device(host.device());
		const ComPtr<ID3D12Fence> fence(host.fence());
		try {
			FGUI_CHECK(device && fence && host.queue() && device->GetDeviceRemovedReason() == S_OK);
			const auto last = fence->GetCompletedValue();
			FGUI_CHECK(last && last < UINT64_MAX - 1);
			finish(host);
			FGUI_CHECK(fence->GetCompletedValue() == last + 1 && device->GetDeviceRemovedReason() == S_OK);
		} catch (...) {
			std::fprintf(stderr, "hosted DX12 final completion unproven\n");
			std::fflush(stderr);
			std::_Exit(1);
		}
	}

	// the d3d11 side of a case is the application's as well
	inline std::unique_ptr<c_dx11_host> make_dx11_host(bool swapchain = false) {
		const c_host_scope scope;
		auto host = std::make_unique<c_dx11_host>();
		if (swapchain)
			host->make_swapchain(96, 64);
		return host;
	}

	// the library's own windows on this thread
	inline UINT count_windows() {
		const c_host_scope scope;
		UINT count = 0;
		EnumThreadWindows(GetCurrentThreadId(), [](HWND each, LPARAM total) -> BOOL {
			wchar_t name[64]{};
			GetClassNameW(each, name, 64);
			*reinterpret_cast<UINT*>(total) += wcsncmp(name, L"FlashGUIWindowClass", 19) == 0;
			return TRUE;
		}, reinterpret_cast<LPARAM>(&count));
		return count;
	}

	inline void finish(c_dx11_host& host) {
		const c_host_scope scope;
		host.finish();
	}

	// the standalone mode asks for the fastest adapter, here it gets warp. its windows wait for a text service otherwise
	class c_warp_windows {
	public:
		c_warp_windows() {
			const c_host_scope host;
			FGUI_CHECK(dx12_layer());
			ImmDisableIME(0);
			for (const UINT flags : { 0u, UINT(DXGI_CREATE_FACTORY_DEBUG) }) {
				ComPtr<IDXGIFactory6> factory;
				if (FAILED(CreateDXGIFactory2(flags, IID_PPV_ARGS(&factory))))
					continue;
				m_hooks.push_back(std::make_unique<c_dx11_hook>(factory.Get(), std::vector<UINT>{ 29 }, [](const std::function<HRESULT()>&, void* const* a) {
					return static_cast<IDXGIFactory6*>(a[0])->EnumWarpAdapter(*static_cast<const IID*>(a[3]), static_cast<void**>(a[4]));
				}));
				// before the library asks
				ComPtr<IDXGIAdapter1> adapter;
				DXGI_ADAPTER_DESC1 desc{};
				FGUI_CHECK(factory->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter)) == S_OK);
				FGUI_CHECK(adapter->GetDesc1(&desc) == S_OK && (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE));
			}
		}
		~c_warp_windows() {
			while (!m_hooks.empty())
				m_hooks.pop_back();
		}

	private:
		std::vector<std::unique_ptr<c_dx11_hook>> m_hooks;
	};
}
