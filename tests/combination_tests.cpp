#include "hosted_fixture.h"
#include "import_hook.h"
#include "owned_process.h"
#include "pixel_scene.h"
#include <flashgui_dx12.h>
#include <flashgui/preview.h>
#include "../flashgui/dx12_backend.h"
#include "../flashgui/resources.h"
#include "unpaced.h"
#include <imm.h>
#include <algorithm>
#include <functional>
#include <iostream>
#include <limits>
#include <optional>
#include <sstream>

#pragma comment(lib, "imm32.lib")

extern "C" {
	extern void* __imp_D3D11CreateDevice;
	extern void* __imp_GetModuleHandleExW;
	extern void* __imp_FreeLibrary;
}

// contexts of different kinds in one process. each kind alone is tested in context_tests and hosted_dx11_tests
namespace {
	using namespace fgui;
	using namespace fgui::tests;
	using pixel_scene::check_scene, pixel_scene::compare, pixel_scene::draw_scene, pixel_scene::load_scene, pixel_scene::opaque;
	using action = std::function<void()>;

	constexpr uint8_t red_pixel[] = { 255, 0, 0, 255 };
	constexpr uint8_t blue_pixel[] = { 0, 0, 255, 255 };
	constexpr rgba background = pixel_scene::host;
	constexpr rgba red{ 255, 0, 0, 255 };
	constexpr rgba blue{ 0, 0, 255, 255 };
	constexpr UINT queue_signal = 14, enum_adapter_by_preference = 29;

	// every combination macro case runs in a child on a private desktop
#define FGUI_COMBINATION_TEST(name) \
	static void name##_worker(); \
	FGUI_TEST(name) { if (owned_worker(#name)) name##_worker(); } \
	static void name##_worker()

	bool returns(const s_hosted_result& result, hosted_status status) {
		if (result.m_status != status)
			std::printf("status %d instead of %d, error 0x%08x\n", int(result.m_status), int(status), unsigned(result.m_error));
		return result.m_status == status && !result.m_dropped_instances;
	}

#define FGUI_RESULT(call, status) FGUI_CHECK(returns((call), hosted_status::status))

	void* native_create = nullptr;
	HRESULT WINAPI create_warp(IDXGIAdapter* adapter, D3D_DRIVER_TYPE driver, HMODULE module, UINT flags, const D3D_FEATURE_LEVEL* levels, UINT count,
		UINT sdk, ID3D11Device** device, D3D_FEATURE_LEVEL* level, ID3D11DeviceContext** context) {
		return reinterpret_cast<PFN_D3D11_CREATE_DEVICE>(native_create)(adapter, driver == D3D_DRIVER_TYPE_HARDWARE ? D3D_DRIVER_TYPE_WARP : driver,
			module, flags, levels, count, sdk, device, level, context);
	}

	// the library asks for the fastest adapter, here it gets warp
	class c_warp_only {
	public:
		c_warp_only() {
			native_create = m_create.original();
			for (const UINT flags : { 0u, UINT(DXGI_CREATE_FACTORY_DEBUG) }) {
				ComPtr<IDXGIFactory6> factory;
				if (FAILED(CreateDXGIFactory2(flags, IID_PPV_ARGS(&factory)))) {
					FGUI_CHECK(flags);
					continue;
				}
				m_enumerate[flags != 0].emplace(factory.Get(), std::vector<UINT>{ enum_adapter_by_preference }, [](const std::function<HRESULT()>&, void* const* a) {
					return static_cast<IDXGIFactory6*>(a[0])->EnumWarpAdapter(*static_cast<const IID*>(a[3]), static_cast<void**>(a[4]));
				});
			}
		}
		~c_warp_only() {
			m_enumerate[1].reset();
			m_enumerate[0].reset();
		}

	private:
		c_import_hook m_create{ __imp_D3D11CreateDevice, reinterpret_cast<void*>(&create_warp) };
		std::optional<c_dx11_hook> m_enumerate[2];
	};

	// the library reports refused calls, which the isolated runner would take for an unexpected error
	class c_quiet {
	public:
		~c_quiet() {
			std::cerr.rdbuf(m_narrow);
			std::wcerr.rdbuf(m_wide);
		}

	private:
		std::stringbuf m_text;
		std::wstringbuf m_wide_text;
		std::streambuf* m_narrow = std::cerr.rdbuf(&m_text);
		std::wstreambuf* m_wide = std::wcerr.rdbuf(&m_wide_text);
	};

	// windows waits 2 s for its text service, which a private desktop lacks, on nearly every activation. call before any window
	void disable_text_service() { FGUI_CHECK(ImmDisableIME(0)); }

	auto hidden_window() {
		std::unique_ptr<HWND__, decltype(&DestroyWindow)> host(CreateWindowExW(WS_EX_NOACTIVATE, L"STATIC", nullptr,
			WS_POPUP, 0, 0, 160, 120, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr), DestroyWindow);
		FGUI_CHECK(host && !IsWindowVisible(host.get()));
		return host;
	}

	void check_custody(uint32_t entries, uint32_t retained) {
		const auto stats = get_retention_stats();
		if (stats.m_entries != entries || stats.m_retained_entries != retained)
			std::printf("custody %u entries, %u retained instead of %u and %u\n", stats.m_entries, stats.m_retained_entries, entries, retained);
		FGUI_CHECK(stats.m_entries == entries && stats.m_retained_entries == retained);
	}

	c_dx12_backend& get_dx12(const c_context& context) {
		const auto backend = dynamic_cast<c_dx12_backend*>(s_backend_access::get(context.get_renderer()));
		FGUI_CHECK(backend);
		return *backend;
	}

	// a context of its own window, on warp
	c_renderer& start_window(c_context& context) {
		FGUI_CHECK(initialize_unpaced(context, 2));
		DXGI_ADAPTER_DESC1 desc{};
		FGUI_CHECK(get_dx12(context).adapter->GetDesc1(&desc) == S_OK && (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE));
		context.get_renderer()->set_frame_stats(true);
		return *context.get_renderer();
	}

	void draw_quad(c_renderer& renderer) {
		renderer.begin_frame();
		renderer.draw_quad({ 0, 0 }, { 8, 8 }, opaque);
		renderer.end_frame();
	}

	// with an image and a font that are new in this frame
	void check_window(c_context& context, int size) {
		auto& renderer = *context.get_renderer();
		renderer.begin_frame();
		const auto image = renderer.load_image(red_pixel, 1, 1);
		const auto font = renderer.get_font(L"Verdana", size);
		FGUI_CHECK(renderer.is_valid(image) && renderer.is_valid(font) && renderer.measure_text("H", font).x > 0);
		renderer.draw_image(image, { 0, 0 }, { 8, 8 });
		renderer.draw_text("H", { 8, 0 }, font, opaque);
		renderer.unload_image(image);
		renderer.unload_font(font);
		renderer.end_frame();
		s_frame_stats stats{};
		FGUI_CHECK(renderer.get_frame_stats(stats) && stats.m_submitted && stats.m_drawn_instances == 2 && !stats.m_dropped_instances);
		FGUI_CHECK(is_window_alive(context) && !is_device_lost(context));
	}

	// the queue takes one frame and refuses to signal its fence, so nothing proves any more that the gpu is done with it
	struct s_failing_queue {
		UINT m_calls = 0;
		c_dx11_hook m_hook;

		explicit s_failing_queue(const c_context& context)
			: m_hook(get_dx12(context).cmd_queue.Get(), { queue_signal }, c_dx11_hook::refuse(1, E_FAIL, m_calls, true)) {}
	};

	void check_latched(const c_context& context) {
		const auto& backend = get_dx12(context);
		FGUI_CHECK(backend.failure() == context_failure::signal_failed && backend.stopped() && !backend.accepts_uploads() && !is_device_lost(context));
	}

	// an application that has bound everything there is, and expects to find it again after every frame
	struct s_app {
		c_dx11_host m_host;
		s_host_target m_scene = m_host.make_target(96, 64);
		s_host_target m_text = m_host.make_target(96, 64);
		std::optional<c_dx11_state> m_expected;
		std::vector<ULONG> m_counts;
		int m_size = 20;

		s_app() {
			m_host.bind_everything(m_scene, target_use::output);
			m_host.release_predicate(); // it would hide a wrong draw
			m_expected.emplace(m_host.context());
			m_counts = m_host.references();
		}

		c_renderer& start(c_context& context) const {
			FGUI_RESULT(initialize_hosted(context, m_host.config()), ok);
			FGUI_CHECK(context.get_renderer() && !context.get_window() && !is_window_alive(context));
			return *context.get_renderer();
		}

		void check_state(const char* label) const {
			FGUI_CHECK(c_dx11_state(m_host.context()).matches(*m_expected, label));
			FGUI_CHECK(m_host.references() == m_counts);
		}

		// two frames with images, a font and glyphs that are new in them. others may act while they are open
		void draw(c_context& context, const action& between = [] {}) {
			auto& renderer = *context.get_renderer();
			m_host.clear(m_scene, background);
			FGUI_RESULT(begin_frame_hosted(context, m_scene.frame()), ok);
			between();
			const auto assets = load_scene(renderer);
			draw_scene(assets, renderer);
			between();
			renderer.unload_image(assets.m_green);
			renderer.unload_image(assets.m_yellow);
			renderer.unload_font(assets.m_font);
			FGUI_RESULT(end_frame_hosted(context), ok);
			check_state("scene");
			check_scene(m_host.read(m_scene), background);

			m_host.clear(m_text, background);
			FGUI_RESULT(begin_frame_hosted(context, m_text.frame()), ok);
			const auto font = renderer.get_font(L"Verdana", ++m_size); // a size nobody has asked for yet
			FGUI_CHECK(renderer.is_valid(font) && renderer.measure_text("H", font).x > 0);
			between();
			renderer.draw_text("H", { 4, 4 }, font, opaque);
			renderer.unload_font(font);
			FGUI_RESULT(end_frame_hosted(context), ok);
			check_state("text");
			const auto text = m_host.read(m_text);
			FGUI_CHECK(std::count(text.begin(), text.end(), pixel_scene::white) >= 16 && text.front() == background && text.back() == background);
			FGUI_CHECK(!is_device_lost(context));
		}
	};
}

// one context can no longer prove its work. the hosted one next to it may not notice, whether its own frame is open or not
FGUI_COMBINATION_TEST(combined_latch_dx12) {
	request_dx12_debug();
	disable_text_service();
	const c_warp_only warp;
	uint32_t retained = 0;
	for (const bool during : { false, true }) {
		s_app app;
		c_context hosted, latched;
		auto& ui = app.start(hosted);
		auto& renderer = start_window(latched);
		const auto& backend = get_dx12(latched);
		const auto kept = ui.load_image(blue_pixel, 1, 1);
		const auto draw_latched = [&] { draw_quad(renderer); };
		app.draw(hosted, draw_latched);
		check_window(latched, 16);
		FGUI_CHECK(backend.failure() == context_failure::none);

		{
			const s_failing_queue queue(latched);
			if (!during) {
				draw_latched();
				check_latched(latched);
			}
			app.draw(hosted, draw_latched);
			check_latched(latched);
			const auto issues = backend.m_last_issue;
			for (int i = 0; i < 3; ++i) {
				app.draw(hosted, [&] {
					draw_latched();
					FGUI_CHECK(!renderer.load_image(red_pixel, 1, 1) && !renderer.get_font(L"Verdana", 40 + i));
				});
				FGUI_CHECK(ui.is_valid(ui.get_font(L"Verdana", 40 + i)));
			}
			FGUI_CHECK(queue.m_calls == 1 && backend.m_last_issue == issues);

			FGUI_RESULT(initialize_hosted(latched, app.m_host.config()), already_initialized);
			FGUI_RESULT(begin_frame_hosted(latched, app.m_scene.frame()), wrong_mode);
			FGUI_RESULT(shutdown_hosted(latched), wrong_mode);
			FGUI_CHECK(latched.get_renderer() == &renderer);
			app.draw(hosted, [&] { latched.shutdown(); });
			check_custody(retained + 1, retained + 1);
			FGUI_CHECK(queue.m_calls == 1);
		}
		++retained;

		// what was there before the failure still draws
		app.m_host.clear(app.m_text, background);
		FGUI_RESULT(begin_frame_hosted(hosted, app.m_text.frame()), ok);
		ui.draw_image(kept, { 0, 0 }, { 96, 64 });
		FGUI_RESULT(end_frame_hosted(hosted), ok);
		compare("older image", app.m_host.read(app.m_text), pixels(96 * 64, blue), 96, 64);
		app.check_state("older image");
		FGUI_RESULT(shutdown_hosted(hosted), ok);
		app.check_state("shutdown");
		app.m_host.check_counters();
		app.m_host.finish();
	}
}

// one context object through every kind of lifetime
FGUI_COMBINATION_TEST(combined_reuse_dx12) {
	request_dx12_debug();
	disable_text_service();
	const c_warp_only warp;
	s_app app;
	app.m_host.make_swapchain(96, 64);
	auto host_window = hidden_window();
	c_context context, sibling;
	app.start(sibling);

	auto& renderer = start_window(context);
	const auto hwnd = context.get_window()->handle;
	{
		const s_failing_queue queue(context);
		draw_quad(renderer);
		check_latched(context);
		context.shutdown();
		check_custody(1, 1);
	}
	const auto& entry = *custody_entry(1);
	const auto device = entry.m_inventory->device.Get();

	// hosted takes no entry, and leaves the retained one alone
	const auto check_hosted = [&] {
		app.start(context);
		check_custody(1, 1);
		app.draw(context, [&] { FGUI_RESULT(initialize_hosted(context, app.m_host.config()), already_initialized); });
		app.draw(sibling);
		FGUI_RESULT(shutdown_hosted(context), ok);
		FGUI_CHECK(!context.get_renderer() && !context.get_window());
		check_custody(1, 1);
		FGUI_CHECK(device && entry.m_inventory->device.Get() == device && IsWindow(hwnd) && !IsWindowVisible(hwnd));
	};
	check_hosted();

	start_window(context);
	check_custody(2, 1);
	const auto check_refused = [&] {
		FGUI_RESULT(begin_frame_hosted(context, app.m_scene.frame()), wrong_mode);
		FGUI_RESULT(shutdown_hosted(context), wrong_mode);
	};
	check_window(context, 17);
	check_refused();
	app.draw(sibling, [&] { check_window(context, 18); });
	context.shutdown();
	check_hosted();

	FGUI_CHECK(initialize(context, host_window.get(), 2) && context.get_window()->handle == host_window.get());
	context.get_renderer()->set_frame_stats(true);
	check_custody(1, 1); // the window is not ours
	check_window(context, 17);
	check_refused();
	app.draw(sibling, [&] { check_window(context, 18); });
	context.shutdown();
	check_hosted();

	FGUI_CHECK(initialize_unpaced_dx11(context, 2) && context.get_window());
	context.get_renderer()->set_frame_stats(true);
	check_window(context, 17);
	check_refused();
	app.draw(sibling, [&] { check_window(context, 18); });
	context.shutdown();
	check_hosted();

	// on the hosted context's own device
	FGUI_CHECK(initialize_dx11(context, 2, app.m_host.swapchain()));
	context.get_renderer()->set_frame_stats(true);
	{
		const auto buffer = app.m_host.back_buffer();
		app.draw(sibling, [&] { check_window(context, 17); });
		app.m_host.clear(buffer, background);
		context.get_renderer()->begin_frame();
		draw_scene(load_scene(*context.get_renderer()), *context.get_renderer());
		context.get_renderer()->end_frame();
		check_scene(app.m_host.read(buffer), background);
		app.check_state("external frame");
	}
	check_refused();
	context.shutdown();
	check_hosted();

	FGUI_CHECK(IsWindow(host_window.get()));
	FGUI_RESULT(shutdown_hosted(sibling), ok);
	app.check_state("shutdown");
	app.m_host.finish();
}

// a lost device ends the contexts on it and no other. the d3d11 loss is what the device claims, the d3d12 one is real
FGUI_COMBINATION_TEST(combined_loss_dx12) {
	request_dx12_debug();
	disable_text_service();
	const c_warp_only warp;
	s_app app;
	c_context hosted, other;
	auto& ui = app.start(hosted);
	auto& renderer = start_window(other);
	app.draw(hosted, [&] { check_window(other, 17); });

	app.m_host.clear(app.m_scene, background);
	FGUI_RESULT(begin_frame_hosted(hosted, app.m_scene.frame()), ok);
	ui.draw_quad({ 0, 0 }, { 96, 64 }, opaque);
	{
		UINT calls = 0;
		const c_quiet quiet;
		c_dx11_hook removed(app.m_host.device(), { get_device_removed_reason }, c_dx11_hook::refuse(1, DXGI_ERROR_DEVICE_HUNG, calls, true));
		check_window(other, 18);
		const auto ended = end_frame_hosted(hosted);
		FGUI_CHECK(returns(ended, hosted_status::device_lost) && ended.m_error == DXGI_ERROR_DEVICE_HUNG && calls);
	}
	app.check_state("lost frame");
	compare("lost frame", app.m_host.read(app.m_scene), pixels(96 * 64, background), 96, 64);
	const auto issues = get_dx12(other).m_last_issue;
	for (int i = 0; i < 3; ++i) {
		FGUI_CHECK(is_device_lost(hosted) && !is_device_lost(other));
		FGUI_RESULT(begin_frame_hosted(hosted, app.m_scene.frame()), device_lost);
		draw_quad(ui);
		FGUI_CHECK(!recreate_swapchain_buffers(hosted));
		check_window(other, 19 + i);
	}
	FGUI_CHECK(get_dx12(other).m_last_issue > issues && get_dx12(other).failure() == context_failure::none);
	app.check_state("lost context");
	FGUI_RESULT(shutdown_hosted(hosted), ok);
	check_window(other, 22);

	app.start(hosted);
	const auto kept = hosted.get_renderer()->load_image(blue_pixel, 1, 1);
	app.draw(hosted, [&] { check_window(other, 23); });

	bool gone = false;
	app.draw(hosted, [&] {
		if (!gone) {
			renderer.wait_for_gpu();
			ComPtr<ID3D12Device5> device;
			FGUI_CHECK(get_dx12(other).device.As(&device) == S_OK);
			device->RemoveDevice();
			gone = true;
		}
		draw_quad(renderer);
		FGUI_CHECK(!renderer.load_image(red_pixel, 1, 1) && !is_device_lost(hosted));
	});
	FGUI_CHECK(is_device_lost(other) && get_dx12(other).failure() == context_failure::device_lost);
	FGUI_CHECK(!is_device_lost(hosted) && hosted.get_renderer()->is_valid(kept));
	other.shutdown();
	check_custody(0, 0);
	start_window(other);
	app.draw(hosted, [&] { check_window(other, 16); });
	other.shutdown();
	check_custody(0, 0);
	FGUI_RESULT(shutdown_hosted(hosted), ok);
	app.check_state("shutdown");
	app.m_host.finish();
}

namespace {
	void* native_module = nullptr;
	void* native_free = nullptr;
	int module_references = 0;
	int module_releases = 0;

	// custody asks for the module by the address of its first entry
	BOOL WINAPI count_module(DWORD flags, LPCWSTR address, HMODULE* module) {
		if ((flags & GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS) && address == reinterpret_cast<LPCWSTR>(custody_entry(1)))
			++module_references;
		return reinterpret_cast<decltype(&GetModuleHandleExW)>(native_module)(flags, address, module);
	}

	BOOL WINAPI count_free(HMODULE module) {
		module_releases += module == GetModuleHandleW(nullptr);
		return reinterpret_cast<decltype(&FreeLibrary)>(native_free)(module);
	}
}

// 11: the older entry points find a hosted context, refuse it and change nothing
FGUI_COMBINATION_TEST(combined_refusal_dx12) {
	request_dx12_debug();
	disable_text_service();
	const c_warp_only warp;
	const c_import_hook modules(__imp_GetModuleHandleExW, reinterpret_cast<void*>(&count_module));
	native_module = modules.original();
	const c_import_hook releases(__imp_FreeLibrary, reinterpret_cast<void*>(&count_free));
	native_free = releases.original();

	s_app app;
	app.m_host.make_swapchain(96, 64);
	auto host_window = hidden_window();
	c_context hosted, other;
	auto& ui = app.start(hosted);
	check_custody(0, 0);
	FGUI_CHECK(!module_references);

	// control: an accepted one takes an entry and a reference
	start_window(other);
	check_custody(1, 0);
	FGUI_CHECK(module_references == 1 && !module_releases);
	ComPtr<IDXGISwapChain3> chain;
	FGUI_CHECK(get_dx12(other).own_swapchain.As(&chain) == S_OK);
	const auto queue = get_dx12(other).cmd_queue;

	const std::pair<const char*, std::function<bool()>> refused[] = {
		{ "own window", [&] { return initialize_unpaced(hosted, 2); } },
		{ "caller window", [&] { return initialize(hosted, host_window.get(), 2); } },
		{ "composition", [&] { return initialize(hosted, host_window.get(), 2, true); } },
		{ "external", [&] { return initialize(hosted, 2, chain.Get(), queue.Get()); } },
		{ "external on a window", [&] { return initialize(hosted, 2, chain.Get(), queue.Get(), host_window.get()); } },
		{ "external without a queue", [&] { return initialize(hosted, 2, chain.Get(), nullptr); } },
		{ "external without a swapchain", [&] { return initialize(hosted, 2, nullptr, nullptr); } },
		{ "dx11 own window", [&] { return initialize_unpaced_dx11(hosted, 2); } },
		{ "dx11 caller window", [&] { return initialize_dx11(hosted, host_window.get(), 2); } },
		{ "dx11 composition", [&] { return initialize_dx11(hosted, host_window.get(), 2, true); } },
		{ "dx11 external", [&] { return initialize_dx11(hosted, 2, app.m_host.swapchain()); } },
		{ "recreate", [&] { return recreate_swapchain_buffers(hosted); } },
		{ "release", [&] { release_swapchain_buffers(hosted); return false; } },
		{ "presentation", [&] {
			set_vsync(hosted, false);
			ui.post_present();
			ui.wait_for_gpu();
			return false;
		} }
	};
	const auto kept = ui.load_image(blue_pixel, 1, 1);
	const auto check_ignored = [&] {
		const auto frames = hosted.get_input().get_frame();
		const auto references = module_references;
		for (const auto& [name, call] : refused) {
			bool accepted = false;
			{
				const c_quiet quiet;
				accepted = call();
			}
			if (accepted || module_references != references)
				std::printf("%s: accepted %d, module references %d\n", name, accepted, module_references - references);
			FGUI_CHECK(!accepted && module_references == references && !module_releases);
			FGUI_CHECK(hosted.get_renderer() == &ui && !hosted.get_window() && ui.is_valid(kept) && !is_device_lost(hosted));
			FGUI_CHECK(hosted.get_input().get_frame() == frames && !render && !window);
			check_custody(1, 0);
			app.check_state(name);
		}
	};
	check_ignored();
	app.draw(hosted, check_ignored);
	check_ignored();
	check_window(other, 17);

	// an empty context is refused as well when the queue is missing, and stays usable
	FGUI_RESULT(shutdown_hosted(hosted), ok);
	{
		const c_quiet quiet;
		FGUI_CHECK(!initialize(hosted, 2, chain.Get(), nullptr) && !hosted.get_renderer() && !hosted.get_window());
	}
	check_custody(1, 0);
	app.start(hosted);
	app.draw(hosted, [&] { check_window(other, 18); });
	FGUI_CHECK(module_references == 1 && !module_releases);
	chain.Reset();
	other.shutdown();
	check_custody(0, 0);
	FGUI_CHECK(module_references == 1 && module_releases == 1);
	FGUI_RESULT(shutdown_hosted(hosted), ok);
	app.check_state("shutdown");
	app.m_host.finish();
}

// every way to start a context, and nothing before, between and after. a refused or repeated start changes nothing
FGUI_COMBINATION_TEST(combined_render_mode_dx12) {
	request_dx12_debug();
	disable_text_service();
	const c_warp_only warp;
	s_app app;
	app.m_host.make_swapchain(96, 64);
	auto host_window = hidden_window(), chain_window = hidden_window();
	const HWND hwnd = host_window.get();

	ComPtr<IDXGIFactory4> factory;
	ComPtr<IDXGIAdapter1> adapter;
	ComPtr<ID3D12Device> device;
	ComPtr<ID3D12CommandQueue> queue;
	FGUI_CHECK(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)) == S_OK && factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter)) == S_OK);
	FGUI_CHECK(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)) == S_OK);
	const D3D12_COMMAND_QUEUE_DESC direct{ D3D12_COMMAND_LIST_TYPE_DIRECT };
	FGUI_CHECK(device->CreateCommandQueue(&direct, IID_PPV_ARGS(&queue)) == S_OK);
	DXGI_SWAP_CHAIN_DESC1 desc{ 96, 64, DXGI_FORMAT_R8G8B8A8_UNORM, FALSE, { 1, 0 }, DXGI_USAGE_RENDER_TARGET_OUTPUT, 2 };
	desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
	ComPtr<IDXGISwapChain1> created;
	ComPtr<IDXGISwapChain3> chain;
	FGUI_CHECK(factory->CreateSwapChainForHwnd(queue.Get(), chain_window.get(), &desc, nullptr, nullptr, &created) == S_OK);
	FGUI_CHECK(created.As(&chain) == S_OK);

	c_context context;
	static_assert(noexcept(get_render_mode()) && noexcept(get_render_mode(context)));
	const auto check_mode = [&](render_mode explicit_mode, render_mode legacy_mode) {
		if (get_render_mode(context) != explicit_mode || get_render_mode() != legacy_mode)
			std::printf("modes %d and %d instead of %d and %d\n", int(get_render_mode(context)), int(get_render_mode()), int(explicit_mode), int(legacy_mode));
		FGUI_CHECK(get_render_mode(context) == explicit_mode && get_render_mode() == legacy_mode);
	};
	const std::pair<render_mode, std::function<bool()>> starts[] = {
		{ render_mode::standalone, [&] { return initialize_unpaced(context, 2); } },
		{ render_mode::caller_window, [&] { return initialize(context, hwnd, 2); } },
		{ render_mode::caller_window, [&] { return initialize(context, hwnd, 2, true); } },
		{ render_mode::external, [&] { return initialize(context, 2, chain.Get(), queue.Get()); } },
		{ render_mode::standalone, [&] { return initialize_unpaced_dx11(context, 2); } },
		{ render_mode::caller_window, [&] { return initialize_dx11(context, hwnd, 2); } },
		{ render_mode::caller_window, [&] { return initialize_dx11(context, hwnd, 2, true); } },
		{ render_mode::external, [&] { return initialize_dx11(context, 2, app.m_host.swapchain()); } },
		{ render_mode::hosted, [&] { return static_cast<bool>(initialize_hosted(context, app.m_host.config())); } }
	};
	check_mode(render_mode::none, render_mode::none);
	for (const auto& [mode, start] : starts) {
		{
			const c_quiet quiet;
			FGUI_CHECK(!initialize(context, 2, chain.Get(), nullptr) && !initialize_dx11(context, static_cast<HWND>(nullptr)));
		}
		check_mode(render_mode::none, render_mode::none);
		FGUI_CHECK(start());
		check_mode(mode, render_mode::none);
		for (const auto& [ignored, again] : starts) {
			const c_quiet quiet;
			again();
			check_mode(mode, render_mode::none);
		}
		draw_quad(*context.get_renderer());
		check_mode(mode, render_mode::none);
		context.shutdown();
		check_mode(render_mode::none, render_mode::none);
	}

	// the globals next to a hosted context
	app.start(context);
	const std::pair<render_mode, std::function<bool()>> legacy[] = {
		{ render_mode::standalone, [] { return initialize_unpaced(2); } },
		{ render_mode::caller_window, [&] { return initialize(hwnd, 2); } },
		{ render_mode::external, [&] { return initialize(2, chain.Get(), queue.Get()); } },
		{ render_mode::standalone, [] { return initialize_unpaced_dx11(2); } },
		{ render_mode::caller_window, [&] { return initialize_dx11(hwnd, 2); } },
		{ render_mode::external, [&] { return initialize_dx11(2, app.m_host.swapchain()); } }
	};
	for (const auto& [mode, start] : legacy) {
		FGUI_CHECK(start());
		check_mode(render_mode::hosted, mode);
		render.reset();
		check_mode(render_mode::hosted, render_mode::none);
		window.reset();
	}

	// neither a lost device nor a stopped context is another mode
	{
		UINT calls = 0;
		const c_quiet quiet;
		c_dx11_hook removed(app.m_host.device(), { get_device_removed_reason }, c_dx11_hook::refuse(1, DXGI_ERROR_DEVICE_HUNG, calls, true));
		FGUI_RESULT(begin_frame_hosted(context, app.m_scene.frame()), device_lost);
	}
	FGUI_CHECK(is_device_lost(context));
	check_mode(render_mode::hosted, render_mode::none);
	FGUI_RESULT(shutdown_hosted(context), ok);
	check_mode(render_mode::none, render_mode::none);
	start_window(context);
	{
		const s_failing_queue refusing(context);
		draw_quad(*context.get_renderer());
		check_latched(context);
		check_mode(render_mode::standalone, render_mode::none);
		context.shutdown();
	}
	check_mode(render_mode::none, render_mode::none);
	check_custody(1, 1);
	app.m_host.finish();
}

// two interfaces on one device and one immediate context, in every order that a host can end them
FGUI_COMBINATION_TEST(combined_interleaved_dx11) {
	s_app app;
	const auto right = app.m_host.make_target(96, 64), untouched = app.m_host.make_target(96, 64);
	app.m_counts = app.m_host.references();
	c_context first, second;
	auto& a = app.start(first);
	auto& b = app.start(second);
	const auto check_right = [&](const rgba& left_half, const rgba& right_half) {
		pixels expected(96 * 64, right_half);
		for (int y = 0; y < 64; ++y)
			std::fill_n(expected.begin() + y * 96, 48, left_half);
		compare("second context", app.m_host.read(right), expected, 96, 64);
	};
	app.m_host.clear(untouched, red);

	for (int i = 0; i < 8; ++i) {
		app.m_host.clear(app.m_scene, background);
		app.m_host.clear(right, background);
		const bool first_begins = i & 1, first_ends = i & 2;
		if (first_begins)
			FGUI_RESULT(begin_frame_hosted(first, app.m_scene.frame()), ok);
		FGUI_RESULT(begin_frame_hosted(second, right.frame()), ok);
		if (!first_begins)
			FGUI_RESULT(begin_frame_hosted(first, app.m_scene.frame()), ok);

		const auto assets = load_scene(a);
		const auto image = b.load_image(i & 4 ? red_pixel : blue_pixel, 1, 1);
		FGUI_CHECK(image && !a.is_valid(image) && !b.is_valid(assets.m_green) && !b.is_valid(assets.m_font));
		b.push_clip_rect({ 0, 0 }, { 48, 64 }); // the other one draws beyond it
		draw_scene(assets, a);
		b.draw_image(image, { 0, 0 }, { 96, 64 });
		b.draw_image(assets.m_yellow, { 0, 0 }, { 96, 64 }); // not its own
		b.pop_clip_rect();
		a.unload_image(assets.m_green);
		a.unload_image(assets.m_yellow);
		a.unload_font(assets.m_font);
		b.unload_image(image);

		for (auto* context : { first_ends ? &first : &second, first_ends ? &second : &first }) {
			FGUI_RESULT(end_frame_hosted(*context), ok);
			app.check_state(context == &first ? "first" : "second");
			compare("host", app.m_host.read(untouched), pixels(96 * 64, red), 96, 64);
		}
		check_scene(app.m_host.read(app.m_scene), background);
		check_right(i & 4 ? red : blue, background);
	}

	// whole frames of one inside an open frame of the other
	const auto draw_right = [&] {
		app.m_host.clear(right, background);
		FGUI_RESULT(begin_frame_hosted(second, right.frame()), ok);
		b.draw_quad({ 48, 0 }, { 48, 64 }, { 1, 0, 0, 1 });
		FGUI_RESULT(end_frame_hosted(second), ok);
		app.check_state("nested");
		check_right(background, red);
	};
	app.draw(first, draw_right);

	// both in one target, in the order of their ends
	for (const bool swapped : { false, true }) {
		FGUI_RESULT(begin_frame_hosted(first, right.frame()), ok);
		FGUI_RESULT(begin_frame_hosted(second, right.frame()), ok);
		b.draw_quad({ 0, 0 }, { 96, 64 }, { 0, 0, 1, 1 });
		a.draw_quad({ 0, 0 }, { 48, 64 }, { 1, 0, 0, 1 });
		FGUI_RESULT(end_frame_hosted(swapped ? first : second), ok);
		FGUI_RESULT(end_frame_hosted(swapped ? second : first), ok);
		check_right(swapped ? blue : red, blue);
	}

	// one goes in the middle of the other's frame
	app.draw(second, [&] { first.shutdown(); });
	app.start(first);
	app.draw(first, draw_right);
	FGUI_RESULT(shutdown_hosted(first), ok);
	app.draw(second);
	FGUI_RESULT(shutdown_hosted(second), ok);
	app.check_state("shutdown");
	app.m_host.check_counters();
	app.m_host.finish();
}

namespace {
	s_preview_mesh preview_square() {
		return {
			{ { -1, -1, 0, 0, 1 }, { 1, -1, 0, 1, 1 }, { 1, 1, 0, 1, 0 }, { -1, 1, 0, 0, 0 } },
			{ 0, 1, 2, 0, 2, 3 }, 2, 2,
			{ 255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 128 }
		};
	}
}

FGUI_TEST(preview_camera) {
	const auto mesh = preview_square();
	c_model_preview front, other;
	s_preview_camera camera;
	camera.m_cull_back_faces = true;
	FGUI_CHECK(front.render(mesh, camera, 100, 100));
	FGUI_CHECK(front.rgba().size() == 40000 && front.rgba()[3] == 0);
	const auto texel = [&](int x, int y) { return front.rgba().data() + 4 * (y * 100 + x); };
	const auto* tl = texel(30, 30);
	FGUI_CHECK(tl[0] > 128 && tl[0] < 255 && !tl[1] && !tl[2] && tl[3] == 255);
	FGUI_CHECK(texel(70, 30)[1] == tl[0] && texel(30, 70)[2] == tl[0] && texel(70, 70)[3] == 255);
	FGUI_CHECK(front.pick(30, 30) == 1u && front.pick(70, 70) == 0u && !front.pick(1, 1));
	FGUI_CHECK(front.pick(30, 30, { 30, 30, 31, 31 }) == 1u);
	FGUI_CHECK(!front.pick(30, 30, { 0, 0, 30, 80 }) && !front.pick(30, 30, { 0, 0, 80, 30 }));
	FGUI_CHECK(!front.pick(-1, 20) && !front.pick(100, 20) && !front.pick(70, 100));
	for (int x = 22; x < 78; ++x)
		FGUI_CHECK(front.pick(x, 99 - x)); // no cracks along the diagonal

	camera.m_yaw = 3.14159265f;
	FGUI_CHECK(other.render(mesh, camera, 100, 100) && !other.pick(70, 30));
	camera.m_cull_back_faces = false;
	FGUI_CHECK(other.render(mesh, camera, 100, 100) && other.pick(70, 30) == 1u);
	camera = {};
	camera.m_pitch = 1.57079633f;
	FGUI_CHECK(other.render(mesh, camera, 100, 100) && !other.pick(70, 30));
	camera = {};
	camera.m_zoom = 0.5f;
	camera.m_pan_x = 50;
	camera.m_pan_y = 20;
	FGUI_CHECK(other.render(mesh, camera, 120, 100) && !other.pick(60, 50) && other.pick(119, 80) == 0u);
	FGUI_CHECK(!other.pick(90, 70) && !other.pick(120, 80));
	other.clear();
	FGUI_CHECK(!other.pick(119, 80) && other.rgba().empty() && !other.width() && !other.height());
	FGUI_CHECK(front.pick(70, 70) == 0u && texel(30, 30) == tl);
}

FGUI_TEST(preview_depth) {
	s_preview_mesh mesh;
	mesh.m_vertices = {
		{ -1, -1, -1 }, { 1, -1, 1 }, { 0, 1, 0 },
		{ -1, -1, 0, 1 }, { 1, -1, 0, 1 }, { 0, 1, 0, 1 }
	};
	mesh.m_indices = { 0, 1, 2, 3, 4, 5, 2, 0, 1 };
	mesh.m_texture_width = 2;
	mesh.m_texture_height = 1;
	mesh.m_rgba = { 255, 0, 0, 255, 0, 0, 255, 255 };
	c_model_preview view;
	for (bool ortho : { false, true }) {
		s_preview_camera camera;
		camera.m_orthographic = ortho;
		FGUI_CHECK(view.render(mesh, camera, 100, 100));
		FGUI_CHECK(view.pick(40, 58) == 1u && view.pick(60, 58) == 0u);
		FGUI_CHECK(view.rgba()[4 * 5840 + 2] && view.rgba()[4 * 5860]);
		FGUI_CHECK(bool(view.pick(78, 78)) == !ortho);
	}
	s_preview_camera edge_on;
	edge_on.m_yaw = .78539816f;
	FGUI_CHECK(view.render(mesh, edge_on, 100, 100) && view.pick(58, 58) == 1u);
	mesh.m_rgba[3] = 127;
	FGUI_CHECK(view.render(mesh, {}, 100, 100) && view.pick(60, 58) == 1u && !view.pick(78, 78));
	FGUI_CHECK(!view.rgba()[4 * 5860] && view.rgba()[4 * 5860 + 2]);
	mesh.m_rgba[3] = 255;
	mesh.m_indices = { 3, 4, 5, 0, 1, 2 };
	FGUI_CHECK(view.render(mesh, {}, 100, 100) && view.pick(60, 58) == 1u && view.pick(40, 58) == 0u);

	// at positive x the tilted face samples the right texel; affine UVs would still sample the left
	mesh.m_vertices[1].m_u = 1;
	mesh.m_vertices[2].m_u = .5f;
	FGUI_CHECK(view.render(mesh, {}, 100, 100) && view.pick(51, 58) == 1u);
	FGUI_CHECK(!view.rgba()[4 * 5851] && view.rgba()[4 * 5851 + 2]);
}

FGUI_TEST(preview_limits) {
	c_model_preview view;
	auto mesh = preview_square();
	FGUI_CHECK(view.render(mesh, {}, 64, 64) && view.pick(32, 32));
	FGUI_CHECK(!view.render(mesh, {}, 0, 64) && !view.pick(32, 32) && view.rgba().empty());
	FGUI_CHECK(!view.render(mesh, {}, 1025, 1) && !view.render(mesh, {}, 1, UINT32_MAX));
	s_preview_camera camera;
	camera.m_zoom = 0;
	FGUI_CHECK(!view.render(mesh, camera, 64, 64));
	camera.m_zoom = 16;
	camera.m_pan_x = 16384;
	FGUI_CHECK(view.render(mesh, camera, 64, 64) && !view.pick(30, 30));
	camera.m_pitch = std::numeric_limits<float>::infinity();
	FGUI_CHECK(!view.render(mesh, camera, 64, 64));
	mesh.m_vertices[1].m_v = std::numeric_limits<float>::infinity();
	FGUI_CHECK(!view.render(mesh, {}, 64, 64));
	mesh.m_vertices[1].m_v = 1;
	mesh.m_texture_width = UINT32_MAX;
	FGUI_CHECK(!view.render(mesh, {}, 64, 64));
	mesh.m_texture_width = 2;
	mesh.m_rgba.pop_back();
	FGUI_CHECK(!view.render(mesh, {}, 64, 64));
	mesh = preview_square();
	mesh.m_indices.back() = 4;
	FGUI_CHECK(!view.render(mesh, {}, 64, 64));
	mesh.m_indices.pop_back();
	FGUI_CHECK(!view.render(mesh, {}, 64, 64));
	mesh = preview_square();
	mesh.m_vertices.back().m_y = 1000001.f;
	FGUI_CHECK(!view.render(mesh, {}, 64, 64));
	mesh.m_vertices.back().m_y = std::numeric_limits<float>::quiet_NaN();
	FGUI_CHECK(!view.render(mesh, {}, 64, 64));
	mesh = preview_square();
	mesh.m_vertices.resize(s_preview_mesh::max_vertices + 1);
	FGUI_CHECK(!view.render(mesh, {}, 64, 64));
	mesh = preview_square();
	mesh.m_indices.resize(3 * (s_preview_mesh::max_faces + 1));
	FGUI_CHECK(!view.render(mesh, {}, 64, 64));
	mesh.m_indices.clear();
	for (int i = 0; i < 65; ++i)
		mesh.m_indices.insert(mesh.m_indices.end(), { 0, 1, 2 });
	FGUI_CHECK(!view.render(mesh, {}, 1024, 1024) && !view.width() && view.rgba().capacity() < 1024 * 1024);
	FGUI_CHECK(view.render(mesh, {}, 64, 64) && view.pick(40, 40) == 0u);
}

FGUI_TEST(preview_obj) {
	const std::string points = "# triangle\r\nv 99 -1 2e0\nv 101 -1 2\nv 100 1 2\nvt 0 .75\n";
	s_preview_mesh mesh;
	FGUI_CHECK(parse_preview_obj(points + "f 1/1 2/1 3/1 # face", mesh));
	FGUI_CHECK(mesh.m_vertices.size() == 3 && mesh.m_vertices[0].m_v == 0.25f);
	for (const char* bad : { "f 0 2 3", "f 1 2 4", "f 1 2 3 1", "f 1/1 2/2 3/1", "f 1//1 2 3", "f -1 2 3",
		"f 4294967297 2 3", "v 1 nan 0\nf 1 2 3", "f 1 2 3\nmtllib a", "f 1 2 3\n#\xff" })
		FGUI_CHECK(!parse_preview_obj(points + bad, mesh));
	FGUI_CHECK(!parse_preview_obj(std::string(4 * 1024 * 1024 + 1, ' '), mesh));
	c_model_preview view;
	FGUI_CHECK(view.render(mesh, {}, 64, 64) && view.pick(32, 32) == 0u);
	FGUI_CHECK(parse_preview_obj(points + "f 1 2 3", mesh) && mesh.m_vertices[0].m_v == 0.f);
}
