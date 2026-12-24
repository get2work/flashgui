#include "gpu_fixture.h"
#include "gpu_watchdog.h"
#include "graphics_card.h"
#include "owned_process.h"
#include "test.h"
#include <flashgui_dx11.h>
#include <dxgi1_6.h>
#include "../flashgui/backend.h"
#include <array>
#include <chrono>
#include <cstdio>
#include <memory>
#include <thread>
#include <type_traits>

namespace {
	using namespace fgui;
	using namespace fgui::tests;

	static_assert(std::is_trivial_v<s_frame_stats> && std::is_standard_layout_v<s_frame_stats>);

	class c_stats_backend final : public c_backend {
	public:
		bool active() { return frame_stats() != nullptr; }
		uint64_t m_begin_id = 0;
		uint64_t m_release_id = 0;
		bool m_skip = false;

		void begin_frame() override {
			const auto stats = frame_stats();
			m_begin_id = stats ? stats->m_frame_id : 0;
		}
		void submit(const s_draw_list& list) override {
			if (auto stats = frame_stats()) {
				if (m_skip)
					stats->m_dropped_instances = list.instances.size();
				else
					stats->m_draw_calls = list.cmds.size();
			}
		}
		void end_frame() override {
			if (auto stats = frame_stats(); stats && !m_skip) {
				stats->m_submitted = true;
				stats->m_presented = true;
				++stats->m_gpu_missing;
			}
		}
		void abandon_frame() override {}
		void post_present() override {}
		texture_handle create_texture(uint32_t, uint32_t, const uint8_t*) override { return 2; }
		void destroy_texture(texture_handle) override {
			const auto stats = frame_stats();
			m_release_id = stats ? stats->m_frame_id : 0;
			wait_for_gpu();
		}
		uint32_t texture_free_count() const override { return 0; }
		void release_resources() override {}
		void resize(uint32_t, uint32_t) override {}
		void wait_for_gpu() override {
			auto stats = frame_stats();
			c_stats_timer timer(stats ? &stats->m_gpu_wait_ns : nullptr);
			// cross at least one clock tick, without assuming any specific duration
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		void shutdown() override {}
		uint32_t get_width() const override { return 96; }
		uint32_t get_height() const override { return 64; }
		bool is_device_lost() const override { return false; }
		void set_vsync(bool) override {}
	};

	class c_stats_window {
	public:
		c_stats_window() {
			FGUI_CHECK(!window && !render);
			const auto module = GetModuleHandleW(nullptr);
			m_hwnd.reset(CreateWindowExW(0, L"STATIC", nullptr, 0, 0, 0, 96, 64, HWND_MESSAGE, nullptr, module, nullptr));
			FGUI_CHECK(m_hwnd);
			window = std::make_unique<c_window>(false, GetCurrentProcessId(), module, m_hwnd.get());
		}
		~c_stats_window() { window.reset(); }

	private:
		std::unique_ptr<HWND__, decltype(&DestroyWindow)> m_hwnd{ nullptr, DestroyWindow };
	};

	void check_cpu(const s_frame_stats& stats) {
		FGUI_CHECK(stats.m_record_ns + stats.m_submit_ns + stats.m_end_ns <= stats.m_cpu_ns);
		FGUI_CHECK(stats.m_gpu_wait_ns + stats.m_present_ns <= stats.m_cpu_ns);
		FGUI_CHECK(stats.m_draw_list_capacity_bytes >= stats.m_instances * sizeof(s_shape_instance) + stats.m_commands * sizeof(s_draw_cmd));
	}
}

FGUI_TEST(frame_stats_samples) {
	s_frame_stats stats{};
	stats.m_frame_id = 9;
	FGUI_CHECK(!resolve_gpu_sample(stats, 1, 7, 6, 3));
	// without the order check, the wrapped delta still fits in nanoseconds
	FGUI_CHECK(!resolve_gpu_sample(stats, 1, 7, 6, 1000000000));
	FGUI_CHECK(!resolve_gpu_sample(stats, 2, 7, 8, 0));
	FGUI_CHECK(!resolve_gpu_sample(stats, 3, 7, 8, 3, true));
	FGUI_CHECK(!resolve_gpu_sample(stats, 4, 0, UINT64_MAX, 1));
	FGUI_CHECK(!resolve_gpu_sample(stats, 0, 0, 1, 1));
	FGUI_CHECK(!resolve_gpu_sample(stats, 9, 0, 1, 1));
	FGUI_CHECK(!resolve_gpu_sample(stats, 10, 0, 1, 1));
	FGUI_CHECK(stats.m_gpu_missing == 8 && !stats.m_gpu_valid && !stats.m_gpu_ns && !stats.m_gpu_frame_id);
	FGUI_CHECK(resolve_gpu_sample(stats, 5, 7, 11, 3));
	FGUI_CHECK(stats.m_gpu_valid && stats.m_gpu_frame_id == 5 && stats.m_gpu_ns == 1333333333);
	FGUI_CHECK(resolve_gpu_sample(stats, 6, 0, UINT64_MAX, 1000000000));
	FGUI_CHECK(stats.m_gpu_ns == UINT64_MAX && stats.m_gpu_missing == 8);
	FGUI_CHECK(!resolve_gpu_sample(stats, 7, 0, UINT64_MAX, 999999999));
	FGUI_CHECK(stats.m_gpu_valid && stats.m_gpu_frame_id == 6 && stats.m_gpu_ns == UINT64_MAX && stats.m_gpu_missing == 9);
	FGUI_CHECK(resolve_gpu_sample(stats, 8, 3, 3, 1000));
	FGUI_CHECK(stats.m_gpu_valid && stats.m_gpu_frame_id == 8 && !stats.m_gpu_ns);
}

FGUI_TEST(frame_stats_lifecycle) {
	c_stats_window host;
	auto backend = std::make_unique<c_stats_backend>();
	auto& probe = *backend;
	c_renderer renderer(std::move(backend));
	renderer.initialize();
	const auto draw = [&] { renderer.draw_quad({ 0, 0 }, { 8, 8 }, { 1, 1, 1, 1 }); };
	const auto start = input.get_frame();
	s_frame_stats stats{};
	stats.m_frame_id = 42;
	FGUI_CHECK(!renderer.get_frame_stats(stats) && stats.m_frame_id == 42);
	renderer.begin_frame();
	renderer.set_frame_stats(true);
	FGUI_CHECK(!probe.active());
	renderer.wait_for_gpu();
	renderer.end_frame();
	FGUI_CHECK(!renderer.get_frame_stats(stats));

	constexpr rgba red{ 255, 0, 0, 255 };
	const auto image = renderer.load_image(red.data(), 1, 1);
	renderer.begin_frame();
	FGUI_CHECK(probe.m_begin_id == 2 && !renderer.get_frame_stats(stats));
	renderer.set_frame_stats(false);
	draw();
	renderer.draw_image(image, { 0, 0 }, { 8, 8 });
	renderer.push_clip_rect({ 0, 0 }, { 0, 0 });
	draw();
	renderer.wait_for_gpu();
	renderer.unload_image(image);
	renderer.end_frame();
	FGUI_CHECK(!probe.active() && probe.m_release_id == 2);
	FGUI_CHECK(renderer.get_frame_stats(stats) && stats.m_frame_id == 2);
	FGUI_CHECK(stats.m_instances == 2 && stats.m_commands == 1 && stats.m_draw_calls == 1);
	FGUI_CHECK(stats.m_submitted && stats.m_presented && !stats.m_abandoned && !stats.m_skipped);
	FGUI_CHECK(stats.m_record_ns && stats.m_end_ns && stats.m_gpu_wait_ns && stats.m_gpu_missing == 1);
	check_cpu(stats);
	const auto capacity = stats.m_draw_list_capacity_bytes;

	renderer.begin_frame();
	FGUI_CHECK(!probe.active() && !renderer.get_frame_stats(stats));
	renderer.set_frame_stats(true);
	renderer.end_frame();
	FGUI_CHECK(!renderer.get_frame_stats(stats));
	probe.m_skip = true;
	renderer.begin_frame();
	draw();
	renderer.end_frame();
	FGUI_CHECK(renderer.get_frame_stats(stats) && stats.m_frame_id == 4 && stats.m_gpu_missing == 1);
	FGUI_CHECK(!stats.m_submitted && !stats.m_presented && !stats.m_abandoned && stats.m_skipped);
	FGUI_CHECK(stats.m_instances == 1 && stats.m_dropped_instances == 1 && !stats.m_draw_calls);
	FGUI_CHECK(!stats.m_gpu_wait_ns && stats.m_draw_list_capacity_bytes == capacity);

	probe.m_skip = false;
	renderer.begin_frame();
	FGUI_CHECK(renderer.get_frame_stats(stats) && stats.m_frame_id == 4);
	draw();
	renderer.unload_image(renderer.load_image(red.data(), 1, 1));
	renderer.abandon_frame();
	renderer.abandon_frame();
	FGUI_CHECK(renderer.get_frame_stats(stats) && stats.m_frame_id == 5 && probe.m_release_id == 5);
	FGUI_CHECK(stats.m_abandoned && !stats.m_submitted && !stats.m_skipped && !stats.m_dropped_instances);
	FGUI_CHECK(stats.m_instances == 1 && !stats.m_draw_calls && !stats.m_submit_ns && stats.m_gpu_wait_ns);
	check_cpu(stats);

	renderer.begin_frame();
	draw();
	window->window_proc(window->handle, WM_SIZE, SIZE_RESTORED, MAKELPARAM(80, 40));
	renderer.begin_frame();
	FGUI_CHECK(renderer.get_frame_stats(stats) && stats.m_frame_id == 6 && stats.m_abandoned && stats.m_instances == 1);
	draw();
	renderer.end_frame();
	FGUI_CHECK(renderer.get_frame_stats(stats) && stats.m_frame_id == 7 && stats.m_skipped && !stats.m_abandoned);
	FGUI_CHECK(!stats.m_instances && !stats.m_commands && !stats.m_submit_ns && !probe.active());
	FGUI_CHECK(input.get_frame() == start + 7);
}

namespace {
	void check_sample(const s_frame_stats& stats, uint64_t expected, uint64_t missing) {
		if (stats.m_gpu_frame_id != expected || stats.m_gpu_missing != missing)
			std::printf("frame=%llu sample=%llu expected=%llu missing=%llu expected=%llu\n",
				stats.m_frame_id, stats.m_gpu_frame_id, expected, stats.m_gpu_missing, missing);
		FGUI_CHECK(stats.m_gpu_missing == missing && stats.m_gpu_valid == (expected != 0));
		FGUI_CHECK(stats.m_gpu_frame_id == expected && expected < stats.m_frame_id);
		FGUI_CHECK(expected || !stats.m_gpu_ns);
	}

	void external_stats(gpu_api api) {
		c_gpu_watchdog watchdog(api == gpu_api::dx11 ? "frame_stats_dx11" : "frame_stats_dx12");
		c_gpu_fixture gpu(api);
		gpu.attach();
		constexpr rgba red{ 255, 0, 0, 255 };
		constexpr rgba blue{ 0, 0, 255, 255 };
		const auto a = render->load_image(red.data(), 1, 1);
		const auto b = render->load_image(blue.data(), 1, 1);
		FGUI_CHECK(a && b && a != b);

		s_frame_stats stats{};
		render->set_frame_stats(true);
		gpu.clear();
		render->begin_frame();
		render->draw_image(a, { 0, 0 }, { 96, 64 });
		render->abandon_frame();
		FGUI_CHECK(render->get_frame_stats(stats) && stats.m_frame_id == 1 && stats.m_abandoned);
		FGUI_CHECK(!stats.m_submitted && !stats.m_gpu_valid && !stats.m_draw_calls && !stats.m_upload_bytes);
		FGUI_CHECK(gpu.readback().at(0) == (rgba{ 0, 81, 0, 156 }));

		check_sample(stats, 0, 0);
		uint64_t missing = 0;
		std::array<uint64_t, 3> slots{};
		const auto check_submission = [&](size_t slot) {
			if (api == gpu_api::dx11) {
				check_sample(stats, 0, ++missing);
			} else {
				check_sample(stats, slots[slot], 0);
				slots[slot] = stats.m_frame_id;
			}
		};
		constexpr uint64_t frames = 20;
		for (uint64_t id = 2; id <= frames; ++id) {
			// toggle with outstanding work; only the final frame needs host readback
			const bool enabled = id != 3 && id != 17;
			render->set_frame_stats(enabled);
			gpu.prepare_frame(false);
			render->begin_frame();
			const int extra = id == 2 ? 14000 : 0; // exceed both initial upload capacities
			for (int i = 0; i < extra; ++i)
				render->draw_image(a, { i % 96, i % 64 }, { 1, 1 });
			render->draw_image(a, { 0, 0 }, { 96, 64 });
			render->draw_image(a, { 0, 0 }, { 1, 1 });
			render->draw_image(b, { 1, 0 }, { 1, 1 });
			render->push_clip_rect({ 2, 0 }, { 1, 1 });
			render->draw_image(b, { 0, 0 }, { 96, 64 });
			render->pop_clip_rect();
			render->end_frame();
			if (!enabled) {
				FGUI_CHECK(!render->get_frame_stats(stats));
				gpu.present();
				continue;
			}

			FGUI_CHECK(render->get_frame_stats(stats) && stats.m_frame_id == id);
			check_cpu(stats);
			FGUI_CHECK(stats.m_submitted && !stats.m_skipped && !stats.m_abandoned && !stats.m_presented && !stats.m_present_ns);
			FGUI_CHECK(stats.m_instances == uint64_t(extra) + 4 && stats.m_drawn_instances == stats.m_instances);
			FGUI_CHECK(stats.m_draw_calls == 3 && stats.m_commands == 3 && !stats.m_dropped_instances);
			FGUI_CHECK(stats.m_texture_binds == 2 && stats.m_pipeline_binds == 1);
			// DX12 also sets the target scissor in begin_frame
			FGUI_CHECK(stats.m_scissor_sets == (api == gpu_api::dx11 ? 2u : 3u));
			FGUI_CHECK(stats.m_upload_bytes == stats.m_instances * 76 && stats.m_buffer_growths == (extra ? 1u : 0u));
			// disabled frames advance the swapchain without replacing their slot's tag
			check_submission((id - 2) % 2);
			if (id == frames) {
				pixels expected(96 * 64, red);
				expected[1] = expected[2] = blue;
				FGUI_CHECK(gpu.readback() == expected);
			}
			gpu.present();
		}
		render->unload_image(a);
		render->unload_image(b);

		// ResizeBuffers restarts at slot zero; slot two's tag must survive the two-buffer interval
		uint64_t id = frames;
		for (UINT count : { 3u, 2u, 3u }) {
			release_swapchain_buffers();
			++id;
			render->begin_frame();
			render->end_frame();
			FGUI_CHECK(render->get_frame_stats(stats) && stats.m_skipped && !stats.m_submitted && !stats.m_draw_calls);
			FGUI_CHECK(stats.m_frame_id == id && !stats.m_instances && !stats.m_upload_bytes);
			check_sample(stats, 0, missing);

			gpu.resize(80, 40, count, DXGI_FORMAT_R8G8B8A8_UNORM);
			FGUI_CHECK(recreate_swapchain_buffers());
			for (UINT slot = 0; slot < count; ++slot) {
				++id;
				gpu.clear();
				render->begin_frame();
				render->end_frame();
				FGUI_CHECK(render->get_frame_stats(stats) && stats.m_frame_id == id);
				FGUI_CHECK(stats.m_submitted && !stats.m_skipped && !stats.m_instances && !stats.m_presented && !stats.m_present_ns);
				check_submission(slot);
				gpu.present();
			}
		}
		gpu.finish();
	}
}

FGUI_TEST(frame_stats_dx11) {
	external_stats(gpu_api::dx11);
}

FGUI_TEST(frame_stats_dx12) {
	external_stats(gpu_api::dx12);
}

namespace {
	// probe only after renderer teardown: an inactive desktop may return DXGI_STATUS_OCCLUDED
	bool reference_present(gpu_api api, HWND hwnd, bool initialized) {
		ComPtr<IDXGIFactory2> factory;
		ComPtr<IUnknown> owner;
		if (api == gpu_api::dx11) {
			ComPtr<ID3D11Device> device;
			const auto create = [&](D3D_DRIVER_TYPE driver) {
				const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
				return D3D11CreateDevice(nullptr, driver, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
					&level, 1, D3D11_SDK_VERSION, &device, nullptr, nullptr);
			};
			const auto hardware = create(D3D_DRIVER_TYPE_HARDWARE);
			if (FAILED(hardware)) {
				const auto warp = create(D3D_DRIVER_TYPE_WARP);
				if (!initialized && hardware == DXGI_ERROR_UNSUPPORTED && warp == DXGI_ERROR_UNSUPPORTED)
					FGUI_SKIP("no hardware or WARP DX11 device with BGRA support");
				FGUI_CHECK(SUCCEEDED(warp));
			}
			ComPtr<IDXGIDevice> dxgi;
			ComPtr<IDXGIAdapter> adapter;
			FGUI_CHECK(SUCCEEDED(device.As(&dxgi)) && SUCCEEDED(dxgi->GetAdapter(&adapter)));
			FGUI_CHECK(SUCCEEDED(adapter->GetParent(IID_PPV_ARGS(&factory))));
			owner = device;
		} else {
			ComPtr<IDXGIFactory7> dxgi;
			const auto hr = CreateDXGIFactory2(0, IID_PPV_ARGS(&dxgi));
			if (!initialized && hr == E_NOINTERFACE)
				FGUI_SKIP("IDXGIFactory7 unavailable");
			FGUI_CHECK(SUCCEEDED(hr));
			ComPtr<IDXGIAdapter1> adapter;
			const auto found = dxgi->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter));
			if (!initialized && found == DXGI_ERROR_NOT_FOUND)
				FGUI_SKIP("no DX12 adapter");
			FGUI_CHECK(SUCCEEDED(found));
			ComPtr<ID3D12Device> device;
			const auto created = D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device));
			if (!initialized && created == DXGI_ERROR_UNSUPPORTED)
				FGUI_SKIP("selected adapter lacks DX12 feature level 11_0");
			FGUI_CHECK(SUCCEEDED(created));
			ComPtr<ID3D12CommandQueue> queue;
			D3D12_COMMAND_QUEUE_DESC desc{};
			FGUI_CHECK(SUCCEEDED(device->CreateCommandQueue(&desc, IID_PPV_ARGS(&queue))));
			factory = dxgi;
			owner = queue;
		}
		FGUI_CHECK(initialized);
		DXGI_SWAP_CHAIN_DESC1 desc{};
		desc.Width = 96;
		desc.Height = 64;
		desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		desc.SampleDesc.Count = 1;
		desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
		desc.BufferCount = 3;
		desc.SwapEffect = api == gpu_api::dx11 ? DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL : DXGI_SWAP_EFFECT_FLIP_DISCARD;
		ComPtr<IDXGISwapChain1> chain;
		FGUI_CHECK(SUCCEEDED(factory->CreateSwapChainForHwnd(owner.Get(), hwnd, &desc, nullptr, nullptr, &chain)));
		// check status only; don't queue work on the reference device
		const auto result = chain->Present(0, DXGI_PRESENT_TEST);
		std::printf("reference Present(TEST)=0x%08lx\n", static_cast<unsigned long>(result));
		FGUI_CHECK(result == S_OK || result == DXGI_STATUS_OCCLUDED);
		return result == S_OK;
	}

	// process usage is observable without creating a second device or reaching into the backend
	void report_adapters() {
		if (!card::state.m_allowed)
			return; // it is about the card's memory
		ComPtr<IDXGIFactory1> factory;
		FGUI_CHECK(SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))));
		for (UINT index = 0; ; ++index) {
			ComPtr<IDXGIAdapter1> adapter;
			const auto hr = factory->EnumAdapters1(index, &adapter);
			if (hr == DXGI_ERROR_NOT_FOUND)
				break;
			FGUI_CHECK(SUCCEEDED(hr));
			DXGI_ADAPTER_DESC1 desc{};
			FGUI_CHECK(SUCCEEDED(adapter->GetDesc1(&desc)));
			if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)
				continue;
			ComPtr<IDXGIAdapter3> memory;
			DXGI_QUERY_VIDEO_MEMORY_INFO info{};
			auto result = adapter.As(&memory);
			if (SUCCEEDED(result))
				result = memory->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info);
			if (SUCCEEDED(result))
				std::printf("%ls worker local bytes=%llu\n", desc.Description, info.CurrentUsage);
			else
				std::printf("%ls worker local usage unavailable: 0x%08lx\n", desc.Description, static_cast<unsigned long>(result));
		}
	}

	bool exercise_owned(gpu_api api) {
		bool presented = false;
		constexpr uint64_t frames = 24;
		std::array<uint64_t, frames> present_ns{};
		uint64_t samples = 0;
		s_frame_stats stats{};
		set_vsync(false);
		render->set_frame_stats(true);
		for (uint64_t id = 1; id <= frames; ++id) {
			MSG msg{};
			while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
				FGUI_CHECK(msg.message != WM_QUIT);
				TranslateMessage(&msg);
				DispatchMessageW(&msg);
			}
			render->begin_frame();
			render->draw_quad({ 0, 0 }, { 96, 64 }, { 1, 0, 0, 1 });
			render->end_frame();
			FGUI_CHECK(is_window_alive() && !is_device_lost());
			FGUI_CHECK(render->get_frame_stats(stats) && stats.m_frame_id == id);
			check_cpu(stats);
			FGUI_CHECK(stats.m_submitted && !stats.m_skipped && !stats.m_abandoned);
			FGUI_CHECK(stats.m_present_ns && stats.m_present_ns <= stats.m_end_ns);
			present_ns[id - 1] = stats.m_present_ns;
			if (id == 1)
				presented = stats.m_presented;
			FGUI_CHECK(stats.m_presented == presented);
			FGUI_CHECK(stats.m_instances == 1 && stats.m_commands == 1 && stats.m_draw_calls == 1);
			FGUI_CHECK(stats.m_drawn_instances == 1 && !stats.m_dropped_instances && stats.m_upload_bytes == 76);
			FGUI_CHECK(stats.m_buffer_growths == (api == gpu_api::dx11 && id == 1 ? 1u : 0u));
			if (api == gpu_api::dx12) {
				check_sample(stats, id > 3 ? id - 3 : 0, 0);
			} else {
				check_sample(stats, stats.m_gpu_valid ? samples + 1 : 0, 0);
				// bound the backlog below the eight-entry ring without assuming immediate readiness
				if (id % 4 == 0)
					render->wait_for_gpu();
			}
			samples += stats.m_gpu_valid;
		}
		if (api == gpu_api::dx11) {
			// poll the remaining FIFO without submitting more samples
			for (uint64_t i = 1; i <= 4; ++i) {
				render->begin_frame();
				render->abandon_frame();
				FGUI_CHECK(render->get_frame_stats(stats) && stats.m_frame_id == frames + i);
				FGUI_CHECK(stats.m_abandoned && !stats.m_submitted && !stats.m_presented && !stats.m_present_ns);
				check_sample(stats, samples < frames ? samples + 1 : 0, 0);
				samples += stats.m_gpu_valid;
			}
			FGUI_CHECK(samples == frames);
		}
		FGUI_CHECK(!is_device_lost());
		std::printf("owned attempts=%llu presented=%llu last present ns=%llu samples=%llu missing=%llu\n",
			frames, presented ? frames : 0, present_ns.back(), samples, stats.m_gpu_missing);

		uint64_t peak = 0, long_calls = 0, pressure = 0;
		for (uint64_t i = 0; i < frames; ++i) {
			if (present_ns[i] > present_ns[peak])
				peak = i;
			if (present_ns[i] >= 100'000'000)
				++long_calls;
			else if (present_ns[i] >= 500'000)
				++pressure;
		}
		std::printf("Present owned %s: >=100ms=%llu (S_OK=%llu) peak_ns=%llu phase=owned begin_index=%llu "
			"peak_S_OK=%d [0.5,100)ms/<100ms=%llu/%llu\n", api == gpu_api::dx11 ? "dx11" : "dx12", long_calls,
			presented ? long_calls : 0, present_ns[peak], peak + 1, presented, pressure, frames - long_calls);
		return presented;
	}

	void owned_stats(gpu_api api) {
		const auto before = input.get_frame();
		if (!owned_worker(api == gpu_api::dx11 ? "frame_stats_owned_dx11" : "frame_stats_owned_dx12")) {
			FGUI_CHECK(!render && !window && input.get_frame() == before);
			return;
		}

		if (api == gpu_api::dx12)
			request_dx12_debug();
		std::unique_ptr<HWND__, decltype(&DestroyWindow)> host(CreateWindowExW(WS_EX_NOACTIVATE, L"STATIC", nullptr,
			WS_POPUP, 0, 0, 96, 64, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr), DestroyWindow);
		FGUI_CHECK(host && !IsWindowVisible(host.get()) && !render && !window);
		bool initialized = false, presented = false;
		{
			struct s_session {
				~s_session() {
					if (render)
						render->abandon_frame();
					render.reset();
					window.reset();
				}
			} session;
			initialized = api == gpu_api::dx11 ? initialize_dx11(host.get(), 3) : initialize(host.get(), 3);
			if (initialized) {
				FGUI_CHECK(render && window && window->handle == host.get());
				presented = exercise_owned(api);
				report_adapters();
			} else {
				FGUI_CHECK(!render && !window);
			}
		}
		FGUI_CHECK(IsWindow(host.get()) && !IsWindowVisible(host.get()));
		FGUI_CHECK(reference_present(api, host.get(), initialized) == presented);
	}
}

FGUI_TEST(frame_stats_owned_dx11) {
	owned_stats(gpu_api::dx11);
}

FGUI_TEST(frame_stats_owned_dx12) {
	owned_stats(gpu_api::dx12);
}
