// One process per case. Each runs the current DX12 backend through the public API and records what it does natively.
#include "trace.h"
#include "test.h"
#include "dx12_backend.h"
#include "resources.h"
#include <flashgui_dx12.h>
#include <dxgi1_6.h>
#include <iostream>
#include <streambuf>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace fgui::tests::dx12 {
	enum class mode { standalone, window, composition, external };

#if __has_include(<flashgui/frame_pacing.h>)
	// every window on the private desktop counts as covered, and nothing here is about pacing
	static bool unpaced(c_renderer* renderer) { return renderer && renderer->set_frame_pacing(s_frame_pacing::off()); }
#else
	static bool unpaced(c_renderer*) { return true; }
#endif

	static void log_result(const c_backend& backend) {
		const auto& r = backend.frame_result();
		const auto& f = backend.last_finish_failure();
		note("test: result recording=%d present=%d issued=%d finish=0x%08x signal=0x%08x reset=0x%08x present_hr=0x%08x attempt=%llu slot=%d quarantined=%d "
			"last_failure=%d:0x%08x size=%ux%u lost=%d stopped=%d uploads=%d freed=%u", int(r.m_recording), int(r.m_present), r.m_issued, r.m_finish_error,
			r.m_signal_error, r.m_reset_error, r.m_present_hr, r.m_attempt, int(r.m_slot), r.m_quarantined, int(f.m_recording), f.m_finish_error,
			backend.get_width(), backend.get_height(), backend.is_device_lost(), backend.stopped(), backend.accepts_uploads(), backend.texture_free_count());
		const auto& inventory = static_cast<const c_dx12_backend&>(backend);
		note("test: inventory bytes=%llu peak=%llu descriptors=%llu targets=%llu", inventory.m_bytes, inventory.m_peak_bytes, inventory.m_descriptor_bytes,
			inventory.m_target_bytes);
	}

	static void log_stats(const c_renderer& renderer) {
		s_frame_stats v{};
		if (!renderer.get_frame_stats(v))
			return;
		note("test: stats id=%llu instances=%llu commands=%llu draws=%llu drawn=%llu textures=%llu scissors=%llu pipelines=%llu upload=%llu growths=%llu "
			"dropped=%llu gpu=%d:%llu missing=%llu submitted=%d presented=%d abandoned=%d skipped=%d capacity=%llu", v.m_frame_id, v.m_instances,
			v.m_commands, v.m_draw_calls, v.m_drawn_instances, v.m_texture_binds, v.m_scissor_sets, v.m_pipeline_binds, v.m_upload_bytes,
			v.m_buffer_growths, v.m_dropped_instances, v.m_gpu_valid, v.m_gpu_valid ? v.m_gpu_frame_id : 0, v.m_gpu_missing, v.m_submitted, v.m_presented, v.m_abandoned, v.m_skipped, v.m_draw_list_capacity_bytes);
	}

	// the library reports failures on this stream too
	class c_error_log : public std::streambuf {
	public:
		c_error_log() : m_previous(std::cerr.rdbuf(this)) {}
		~c_error_log() override { std::cerr.rdbuf(m_previous); }
	protected:
		int overflow(int c) override {
			if (c == '\n')
				note("stderr: %s", std::exchange(m_line, {}).c_str());
			else if (c != EOF)
				m_line += char(c);
			return 0;
		}
	private:
		std::streambuf* m_previous;
		std::string m_line;
	};

	struct s_assets {
		image_handle m_green, m_yellow;
		font_handle m_font;
	};

	// an application's window, device, queue and swapchain. the library's own ones appear in the modes that create them
	class c_host {
	public:
		explicit c_host(mode type, const char* suffix = "") : m_mode(type), m_suffix(suffix) {
			if (type == mode::standalone)
				return;
			m_hwnd = CreateWindowExW(WS_EX_NOACTIVATE, L"STATIC", nullptr, WS_POPUP, 0, 0, 96, 64, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
			require(m_hwnd && !IsWindowVisible(m_hwnd), "host window");
			name_host(label("window"), m_hwnd);
			if (type == mode::external)
				create_external(nullptr);
		}

		// a second swapchain on another host's device and queue
		c_host(c_host& other, const char* suffix) : c_host(mode::window, suffix) {
			m_mode = mode::external;
			create_external(&other);
		}

		~c_host() {
			require(!m_context.get_renderer(), "host outlived by the library");
			if (m_mode == mode::external) {
				drain(m_queue.Get());
				forget_host(m_chain.Get());
				m_chain.Reset();
				messages(m_device.Get());
				if (!m_shared) {
					forget_host(m_queue.Get());
					forget_host(m_device.Get());
				}
			}
			if (m_hwnd)
				DestroyWindow(m_hwnd);
		}

		c_context& context() { return m_context; }
		c_renderer& renderer() { return *m_context.get_renderer(); }
		c_backend& backend() { return *s_backend_access::get(m_context.get_renderer()); }
		HWND hwnd() const { return m_mode == mode::standalone ? m_context.get_window()->handle : m_hwnd; }
		bool owned() const { return m_mode != mode::external; }
		bool ready() const { return m_context.get_renderer() != nullptr; }

		bool try_init() {
			bool ok;
			{
				c_scope scope("initialize");
				switch (m_mode) {
				case mode::standalone: ok = initialize(m_context, 3) && unpaced(m_context.get_renderer()); break;
				case mode::external: ok = initialize(m_context, 2, m_chain.Get(), m_queue.Get()); break;
				default: ok = initialize(m_context, m_hwnd, 3, m_mode == mode::composition); break;
				}
			}
			note("test: initialized=%d", ok);
			require(ok == ready(), "initialization result");
			return ok;
		}

		void init() {
			require(try_init(), "initialization");
			log_result(backend());
		}

		void shutdown(bool retained = false) {
			{
				c_scope scope("shutdown");
				m_context.shutdown();
			}
			const auto custody = get_retention_stats();
			note("test: custody entries=%u retained=%u bytes=%llu references=%d", custody.m_entries, custody.m_retained_entries, custody.m_retained_bytes, held());
			require(retained || (!held() && !custody.m_entries), "references after shutdown");
		}

		s_assets load() {
			c_scope scope("load");
			const uint8_t green[] = { 0, 216, 0, 85, 0, 216, 0, 85 };
			const uint8_t yellow[] = { 255, 255, 0, 255 };
			return { renderer().load_image(green, 2, 1), renderer().load_image(yellow, 1, 1), renderer().get_font(L"Verdana", 24) };
		}

		void begin() {
			if (m_mode == mode::external)
				prepare();
			c_scope scope("begin_frame");
			renderer().begin_frame();
		}

		void end() {
			{
				c_scope scope("end_frame");
				renderer().end_frame();
			}
			leave();
		}

		void leave() {
			log_result(backend());
			log_stats(renderer());
			if (m_mode == mode::external) {
				{
					ComPtr<ID3D12Resource> buffer;
					checked(m_chain->GetBuffer(m_chain->GetCurrentBackBufferIndex(), IID_PPV_ARGS(&buffer)), "host buffer");
					m_colors = pixels(m_queue.Get(), buffer.Get());
				}
				const auto hr = m_chain->Present(0, 0);
				require(hr == S_OK || hr == DXGI_STATUS_OCCLUDED, "host Present");
				drain(m_queue.Get());
				c_scope scope("post_present");
				renderer().post_present();
			} else {
				m_colors = last_colors();
			}
		}

		template <typename fn>
		void frame(fn draw) {
			begin();
			{
				c_scope scope("draw");
				draw(renderer());
			}
			end();
		}

		size_t colors() const { return m_colors; }

		void resize(int width, int height) {
			if (owned()) {
				RECT rect{ 0, 0, width, height };
				AdjustWindowRectEx(&rect, DWORD(GetWindowLongPtrW(hwnd(), GWL_STYLE)), FALSE, 0);
				require(SetWindowPos(hwnd(), nullptr, 0, 0, rect.right - rect.left, rect.bottom - rect.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE),
					"SetWindowPos");
				return;
			}
			resize_chain(width, height, 0, DXGI_FORMAT_UNKNOWN);
		}

		void release_targets() {
			c_scope scope("release_swapchain_buffers");
			release_swapchain_buffers(m_context);
		}

		void recreate_targets() {
			bool ok;
			{
				c_scope scope("recreate_swapchain_buffers");
				ok = recreate_swapchain_buffers(m_context);
			}
			note("test: recreated=%d", ok);
		}

		void resize_buffers(int width, int height, UINT count, DXGI_FORMAT format) {
			drain(m_queue.Get());
			checked(m_chain->ResizeBuffers(count, width, height, format, 0), "host ResizeBuffers");
		}

		void resize_chain(int width, int height, UINT count, DXGI_FORMAT format, bool draw_between = false) {
			release_targets();
			log_result(backend());
			if (draw_between) {
				begin();
				end();
			}
			resize_buffers(width, height, count, format);
			recreate_targets();
			log_result(backend());
		}

	private:
		const char* label(const char* name) {
			m_label = std::string(name) + m_suffix;
			return m_label.c_str();
		}

		void create_external(c_host* other) {
			m_shared = other != nullptr;
			ComPtr<IDXGIFactory4> factory;
			checked(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)), "host factory");
			if (other) {
				m_device = other->m_device;
				m_queue = other->m_queue;
			} else {
				ComPtr<IDXGIAdapter> warp;
				checked(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp)), "WARP adapter");
				checked(D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&m_device)), "host device");
				const D3D12_COMMAND_QUEUE_DESC queue{ D3D12_COMMAND_LIST_TYPE_DIRECT };
				checked(m_device->CreateCommandQueue(&queue, IID_PPV_ARGS(&m_queue)), "host queue");
				name_host(label("device"), m_device.Get());
				name_host(label("queue"), m_queue.Get());
			}
			DXGI_SWAP_CHAIN_DESC1 desc{};
			desc.Width = 96;
			desc.Height = 64;
			desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
			desc.SampleDesc.Count = 1;
			desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
			desc.BufferCount = 2;
			desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
			ComPtr<IDXGISwapChain1> chain;
			checked(factory->CreateSwapChainForHwnd(m_queue.Get(), m_hwnd, &desc, nullptr, nullptr, &chain), "host swapchain");
			checked(chain.As(&m_chain), "host IDXGISwapChain3");
			name_host(label("chain"), m_chain.Get());
		}

		// the host's own drawing, which the library has to leave under its own
		void prepare() {
			ComPtr<ID3D12Resource> buffer;
			ComPtr<ID3D12DescriptorHeap> heap;
			ComPtr<ID3D12CommandAllocator> allocator;
			ComPtr<ID3D12GraphicsCommandList> list;
			checked(m_chain->GetBuffer(m_chain->GetCurrentBackBufferIndex(), IID_PPV_ARGS(&buffer)), "host buffer");
			const D3D12_DESCRIPTOR_HEAP_DESC targets{ D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1 };
			checked(m_device->CreateDescriptorHeap(&targets, IID_PPV_ARGS(&heap)), "host heap");
			checked(m_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)), "host allocator");
			checked(m_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&list)), "host list");
			const auto target = heap->GetCPUDescriptorHandleForHeapStart();
			m_device->CreateRenderTargetView(buffer.Get(), nullptr, target);
			D3D12_RESOURCE_BARRIER barrier{ D3D12_RESOURCE_BARRIER_TYPE_TRANSITION };
			barrier.Transition = { buffer.Get(), 0, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET };
			list->ResourceBarrier(1, &barrier);
			const float background[] = { 0, 81.f / 255, 0, 156.f / 255 };
			list->ClearRenderTargetView(target, background, 0, nullptr);
			std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
			list->ResourceBarrier(1, &barrier);
			checked(list->Close(), "host Close");
			ID3D12CommandList* const lists[] = { list.Get() };
			m_queue->ExecuteCommandLists(1, lists);
			drain(m_queue.Get());
		}

		mode m_mode;
		bool m_shared = false; // another host's device
		std::string m_suffix, m_label;
		HWND m_hwnd = nullptr;
		size_t m_colors = 0;
		ComPtr<ID3D12Device> m_device;
		ComPtr<ID3D12CommandQueue> m_queue;
		ComPtr<IDXGISwapChain3> m_chain;
		c_context m_context; // last, so it goes before what it uses
	};

	static constexpr DirectX::XMFLOAT4 white{ 1, 1, 1, 1 };

	static void draw_scene(c_renderer& r, const s_assets& assets) {
		r.draw_quad({ 0, 0 }, { 16, 16 }, { 216.f / 255, 0, 0, 1.f / 3 });
		r.draw_image(assets.m_green, { 8, 0 }, { 16, 16 });
		r.draw_quad({ 16, 0 }, { 16, 16 }, { 0, 0, 216.f / 255, 1.f / 3 });
		r.draw_image(assets.m_yellow, { 24, 0 }, { 16, 16 });
		r.draw_image(assets.m_green, { 48, 0 }, { -16, 16 });
		r.push_clip_rect({ 56, 4 }, { 24, 16 });
		r.push_clip_rect({ 60, 0 }, { 24, 16 });
		r.draw_quad({ 0, 0 }, { 96, 64 }, { 0, 1, 1, 1 });
		r.pop_clip_rect();
		r.draw_quad({ 50, 0 }, { 10, 32 }, white);
		r.draw_circle({ 58, 8 }, { 14, 9 }, { 1, 0, 1, .5f }, .3f);
		r.pop_clip_rect();
		r.push_clip_rect({ 200, 200 }, { 0, 0 });
		r.draw_quad({ 0, 0 }, { 96, 64 }, white);
		r.pop_clip_rect();
		r.draw_quad_outline({ 40, 24 }, { 20, 12 }, { 1, .5f, 0, 1 }, 2.f, .2f);
		r.draw_line({ 40, 40 }, { 90, 60 }, { .2f, .4f, 1, 1 }, 3.f);
		r.draw_circle_outline({ 66, 24 }, { 20, 20 }, white, 0.f, 1.f);
		r.draw_triangle({ 70, 50 }, { 90, 50 }, { 80, 62 }, { 1, 0, 0, .7f });
		r.draw_text("Hg", { 4, 28 }, assets.m_font, white);
		r.draw_image(assets.m_yellow, { 90, 58 }, { 20, 20 }, { .5f, 1, 1, .5f }); // over the edge
	}

	static void draw_nothing(c_renderer&) {}

	// healthy frames, images, text, clips, unloads inside and outside of a frame, then a second lifetime
	static void frames(mode type) {
		c_host host(type);
		for (int life = 0; life < 2; ++life) {
			host.init();
			auto assets = host.load();
			for (int i = 0; i < 2; ++i) {
				host.frame([&](c_renderer& r) { draw_scene(r, assets); });
				require(host.colors() > 8, "scene is not visible");
			}
			host.frame(draw_nothing);
			require(host.colors() == 1, "empty frame is not empty");

			host.frame([&](c_renderer& r) {
				const uint8_t blue[] = { 0, 0, 255, 255 };
				const auto image = r.load_image(blue, 1, 1);
				r.draw_image(image, { 2, 2 }, { 30, 30 });
				r.unload_image(image);
				r.draw_image(image, { 40, 2 }, { 30, 30 });
				r.draw_text("new", { 4, 40 }, L"Verdana", 13, white);
				r.unload_image(assets.m_green);
				r.draw_image(assets.m_yellow, { 50, 10 }, { 20, 20 });
			});
			{
				c_scope scope("unload");
				host.renderer().unload_image(assets.m_yellow);
				host.renderer().unload_font(assets.m_font);
			}
			log_result(host.backend());
			assets = host.load();
			host.frame([&](c_renderer& r) { draw_scene(r, assets); });
			{
				c_scope scope("wait_for_gpu");
				hold_fences(1);
				host.renderer().wait_for_gpu();
			}
			host.shutdown();
			{
				c_scope scope("shutdown again");
				host.context().shutdown();
			}
		}
	}

	// off, on through the whole ring, a slot that is still busy, off, on again, abandoned, without vsync
	static void stats(mode type) {
		c_host host(type);
		host.init();
		const auto assets = host.load();
		const auto draw = [&](c_renderer& r) { draw_scene(r, assets); };
		host.frame(draw);
		host.renderer().set_frame_stats(true);
		for (int i = 0; i < 7; ++i)
			host.frame(draw);
		hold_fences(1);
		host.frame(draw);
		// a second read behind would be an unproven wait for the library's own window, which stops it
		hold_fences(type == mode::standalone ? 1 : 2);
		host.frame(draw);
		hold_fences(0);
		host.renderer().set_frame_stats(false);
		host.frame(draw);
		{
			c_scope scope("set_vsync");
			set_vsync(host.context(), false);
		}
		host.renderer().set_frame_stats(true);
		host.frame(draw);
		host.frame(draw_nothing);
		host.begin();
		{
			c_scope scope("abandon_frame");
			draw(host.renderer());
			host.renderer().abandon_frame();
		}
		host.leave();
		for (int i = 0; i < 4; ++i)
			host.frame([&](c_renderer& r) {
				draw(r);
				if (i == 1)
					r.unload_image(assets.m_green);
			});
		host.shutdown();
	}

	// the instance buffer below, at and beyond its size, with and without statistics
	static void growth(mode type) {
		c_host host(type);
		host.init();
		bool profiled = false;
		// 1 MiB holds 13,797 instances
		for (const int count : { 1, 13796, 13797, 13798, 100, 13797, 13798, 27700, 1, 60000, 100, 60000 }) {
			host.renderer().set_frame_stats(std::exchange(profiled, !profiled));
			host.frame([&](c_renderer& r) {
				for (int i = 0; i < count; ++i)
					r.draw_quad({ i % 90, i / 90 % 60 }, { 3, 2 }, { float(i % 7) / 7, float(i % 5) / 5, 1, .5f });
			});
			require(host.colors() > 1, "quads are not visible");
		}
		host.shutdown();
	}

	static void resize(mode type) {
		c_host host(type);
		host.init();
		const auto assets = host.load();
		const auto draw = [&](c_renderer& r) { draw_scene(r, assets); };
		host.frame(draw);
		host.resize(200, 120);
		host.frame(draw);
		host.frame(draw);
		host.begin();
		host.resize(150, 130); // with an open frame
		host.end();
		host.frame(draw);
		host.frame(draw);
		if (host.owned()) {
			// the frame that was open ends in a window without a client area
			host.begin();
			ShowWindow(host.hwnd(), SW_SHOWMINNOACTIVE);
			host.end();
			host.frame(draw);
			host.recreate_targets();
			ShowWindow(host.hwnd(), SW_SHOWNOACTIVATE);
			host.frame(draw);
			host.release_targets();
			host.frame(draw);
			host.recreate_targets();
			host.frame(draw);
			// the backend waits a moment before it asks again
			host.resize(100, 100);
			arm("ResizeBuffers", 1, E_FAIL);
			host.frame(draw);
			require(fired(), "resize fault");
			host.frame(draw);
			advance_clock(300);
			host.resize(120, 90);
		} else {
			host.resize_chain(64, 96, 3, DXGI_FORMAT_B8G8R8A8_UNORM, true);
			for (int i = 0; i < 4; ++i)
				host.frame(draw);
			// changed by the host without a word
			host.resize_buffers(70, 90, 2, DXGI_FORMAT_R8G8B8A8_UNORM);
			host.frame(draw);
			arm("GetDesc1", 1, E_FAIL);
			host.resize_chain(80, 80, 0, DXGI_FORMAT_UNKNOWN);
			require(fired(), "target fault");
			host.frame(draw);
			host.recreate_targets();
			ShowWindow(host.hwnd(), SW_SHOWMINNOACTIVE);
			host.frame(draw);
			ShowWindow(host.hwnd(), SW_SHOWNOACTIVATE);
		}
		host.frame(draw);
		host.frame(draw);
		require(host.colors() > 8, "scene is not visible");
		host.shutdown();
	}

	static void abandon(mode type) {
		c_host host(type);
		host.init();
		const auto assets = host.load();
		const auto draw = [&](c_renderer& r) { draw_scene(r, assets); };
		host.begin();
		{
			c_scope scope("abandon_frame");
			draw(host.renderer());
			host.renderer().unload_image(assets.m_yellow);
			host.renderer().abandon_frame();
			host.renderer().abandon_frame();
		}
		host.leave();
		host.begin();
		draw(host.renderer());
		host.begin(); // forgot to end the previous one
		host.end();
		require(host.colors() == 1, "abandoned draws are visible");
		host.frame(draw);
		host.begin();
		draw(host.renderer());
		host.shutdown();

		// a frame the backend itself still has open
		host.init();
		{
			c_scope scope("begin_frame");
			host.backend().begin_frame();
		}
		host.shutdown();
	}

	// commands the renderer never records, straight to the backend
	static void replay(mode type) {
		c_host host(type);
		host.init();
		const auto assets = host.load();
		auto& backend = host.backend();
		s_draw_list list;
		for (int i = 0; i < 6; ++i)
			list.instances.emplace_back(vec2i{ i * 12, i * 6 }, vec2i{ 20, 20 }, DirectX::XMFLOAT4{ 1, float(i) / 6, .5f, .75f }, 0.f, 0.f, i % 2 ? 7u : 0u);
		const s_rect full{ 0, 0, 96, 64 };
		list.cmds = {
			{ 0, full, 0, 1 }, { 0, full, 1, 1 }, // nothing to rebind
			{ 2, full, 1, 1 }, { 2, { 10, 10, 50, 40 }, 1, 2 }, { 0, { 10, 10, 50, 40 }, 0, 6 },
			{ 200, full, 1, 1 }, { 255, full, 1, 1 }, { 60000, full, 1, 1 }, { 1, full, 1, 1 }, // empty slots, no slot, transparent
			{ 3, { -50, -50, 30, 30 }, 1, 1 }, { 3, { 40, 20, 5000, 5000 }, 3, 1 }, // cut to the target
			{ 3, { 20, 20, 20, 40 }, 0, 6 }, { 3, { 200, 0, 300, 64 }, 0, 6 }, // empty, outside
			{ 2, full, 0, 0 }, { 2, full, 6, 1 }, { 2, full, UINT32_MAX, 1 }, { 4, full, 4, 100 }, { 4, full, 5, UINT32_MAX } // no such instances
		};
		const auto run = [&](const s_draw_list& frame, int times) {
			host.begin();
			{
				c_scope scope("submit");
				for (int i = 0; i < times; ++i)
					backend.submit(frame);
				backend.end_frame();
			}
			host.leave();
			{
				c_scope scope("end_frame");
				host.renderer().abandon_frame();
			}
		};
		{
			c_scope scope("submit without a frame");
			backend.submit(list);
			backend.end_frame();
		}
		run(list, 1);
		require(host.colors() > 4, "commands are not visible");
		run(list, 2);
		s_draw_list part = list;
		part.cmds.clear();
		run(part, 1);
		run({}, 1);
		// the second one no longer fits behind the first, whose heap stays in use
		s_draw_list many;
		for (int i = 0; i < 10000; ++i)
			many.instances.emplace_back(vec2i{ i % 90, i / 90 % 60 }, vec2i{ 3, 2 }, DirectX::XMFLOAT4{ 1, float(i % 5) / 5, .5f, .5f }, 0.f, 0.f, 0u);
		many.cmds = { { 0, full, 0, 4000 }, { 3, full, 4000, 6000 } };
		run(many, 2);
		run(many, 2);
		host.shutdown();
		static_cast<void>(assets);
	}

	static void textures(mode type) {
		c_host host(type);
		host.init();
		auto& backend = host.backend();
		const std::vector<uint8_t> data(64 * 4 * 3, 90);
		{
			c_scope scope("create_texture");
			const auto a = backend.create_texture(0, 1, data.data()), b = backend.create_texture(1, 0, data.data());
			const auto c = backend.create_texture(1, 1, nullptr), d = backend.create_texture(16385, 1, data.data());
			const auto e = backend.create_texture(1, 16385, data.data()), f = backend.create_texture(64, 3, data.data());
			const auto g = backend.create_texture(3, 64, data.data());
			note("test: textures %u %u %u %u %u %u %u", a, b, c, d, e, f, g);
		}
		{
			c_scope scope("destroy_texture");
			for (const texture_handle t : { 0, 1, 3, 3, 2, 4, 255, 256, 65535 })
				backend.destroy_texture(t);
		}
		log_result(backend);
		{
			c_scope scope("fill");
			texture_handle last = 0;
			while (const auto next = backend.create_texture(1, 1, data.data()))
				last = next;
			backend.destroy_texture(100);
			note("test: last=%u reused=%u full=%u", last, backend.create_texture(2, 2, data.data()), backend.create_texture(2, 2, data.data()));
		}
		host.shutdown();
	}

	// every native call of a setup fails once. whatever was made before it must be released, or kept if it is unproven
	static void fault_init(mode type, UINT first = 1, UINT last = UINT_MAX) {
		c_host host(type);
		for (UINT nth = first; nth <= last; ++nth) {
			require(nth < 300, "endless setup");
			arm(nullptr, nth, nth % 2 ? E_FAIL : E_OUTOFMEMORY, type == mode::standalone ? "CreateDXGIFactory2" : nullptr);
			const bool ok = host.try_init();
			const bool injected = fired();
			if (ok || type == mode::standalone)
				host.shutdown(true);
			else
				require(!held(), "references after a failed setup");
			if (!injected) {
				require(ok, "setup after the last fault");
				return;
			}
		}
	}

	enum class action { draw, load, unload, abandon, release, recreate };

	struct s_site {
		const char* m_method;
		UINT m_nth;
		action m_action = action::draw;
		UINT m_instances = 0; // 0 for the scene
		bool m_stats = false;
		UINT m_held = 0; // fence reads that still see the previous value, only on a slot that was used before
		bool m_owned = false, m_external = false, m_standalone = false; // the only modes that make this call
	};

	static constexpr s_site frame_sites[] = {
		{ "GetDesc1", 1, action::draw, 0, false, 0, false, true }, { "GetBuffer", 1, action::draw, 0, false, 0, false, true },
		{ "SetEventOnCompletion", 1, action::draw, 0, false, 1 }, { "WaitForSingleObject", 1, action::draw, 0, true, 1 },
		{ "GetDeviceRemovedReason", 1, action::draw, 0, false, 1, false, false, true }, { "Reset", 1 }, { "Reset", 1, action::draw, 0, true },
		{ "Reset", 2 }, { "Close", 1 }, { "Close", 1, action::draw, 0, true }, { "Signal", 1 }, { "Signal", 1, action::draw, 0, true }
	};
	static constexpr s_site draw_sites[] = {
		{ "CreateCommittedResource", 1, action::draw, 14000 }, { "CreateCommittedResource", 2, action::draw, 14000, true },
		{ "Map", 1, action::draw, 14000 }, { "Map", 2, action::draw, 14000, true }, { "GetTimestampFrequency", 1, action::draw, 0, true },
		{ "CreateQueryHeap", 1, action::draw, 0, true }, { "CreateCommittedResource", 1, action::draw, 0, true }, { "Map", 1, action::draw, 0, true },
		{ "Present", 1, action::draw, 0, false, 0, true }, { "Present", 1, action::draw, 0, true, 0, true }
	};
	static constexpr s_site upload_sites[] = {
		{ "CreateCommittedResource", 1, action::load }, { "CreateCommittedResource", 2, action::load }, { "Reset", 1, action::load },
		{ "Reset", 2, action::load }, { "Map", 1, action::load }, { "Close", 1, action::load }, { "Signal", 1, action::load },
		{ "Signal", 2, action::load }, { "SetEventOnCompletion", 1, action::load, 0, false, 1 }, { "WaitForSingleObject", 1, action::load, 0, false, 1 }
	};
	static constexpr s_site flush_sites[] = {
		{ "Signal", 1, action::unload }, { "SetEventOnCompletion", 1, action::unload, 0, false, 1 }, { "Close", 1, action::abandon },
		{ "Signal", 1, action::release }, { "SetEventOnCompletion", 1, action::release, 0, false, 1 }, { "Signal", 1, action::recreate },
		{ "GetDesc1", 1, action::recreate }, { "ResizeBuffers", 1, action::recreate, 0, false, 0, true }, { "GetBuffer", 2, action::recreate, 0, false, 0, true }
	};

	static void draw_site(c_host& host, UINT instances, const s_assets& assets) {
		host.frame([&](c_renderer& r) {
			for (UINT i = 0; i < instances; ++i)
				r.draw_quad({ int(i % 90), int(i / 90 % 60) }, { 3, 2 }, { 1, 0, 0, .5f });
			if (!instances)
				draw_scene(r, assets);
		});
	}

	// each native call fails once, then the next frames must draw again or stay away, as before the change that is compared
	template <size_t count>
	static void fault(mode type, const s_site (&sites)[count], HRESULT hr, size_t first = 0, size_t step = 1) {
		for (size_t index = first; index < count; index += step) {
			const auto& site = sites[index];
			if ((site.m_owned && type == mode::external) || (site.m_external && type != mode::external) || (site.m_standalone && type != mode::standalone))
				continue;
			note("test: %s %u action=%d instances=%u stats=%d held=%u", site.m_method, site.m_nth, int(site.m_action), site.m_instances, site.m_stats, site.m_held);
			c_host host(type);
			host.init();
			const auto assets = host.load();
			host.renderer().set_frame_stats(site.m_stats);
			for (UINT i = 0; i < (site.m_held ? 3u : 1u); ++i)
				draw_site(host, 0, assets);
			if (site.m_action == action::abandon)
				host.begin();
			hold_fences(site.m_held);
			arm(site.m_method, site.m_nth, hr);
			switch (site.m_action) {
			case action::draw: draw_site(host, site.m_instances, assets); break;
			case action::load: {
				const auto loaded = host.load();
				note("test: loaded %d %d %d", bool(loaded.m_green), bool(loaded.m_yellow), bool(loaded.m_font));
				break;
			}
			case action::unload: {
				c_scope scope("unload");
				host.renderer().unload_image(assets.m_green);
				break;
			}
			case action::abandon: {
				c_scope scope("abandon_frame");
				host.renderer().abandon_frame();
				break;
			}
			case action::release: host.release_targets(); break;
			case action::recreate: host.recreate_targets(); break;
			}
			require(fired(), "fault not reached");
			hold_fences(0);
			log_result(host.backend());
			draw_site(host, site.m_instances, assets);
			host.recreate_targets();
			const auto loaded = host.load();
			note("test: loaded %d %d %d", bool(loaded.m_green), bool(loaded.m_yellow), bool(loaded.m_font));
			draw_site(host, 0, assets);
			host.shutdown(type == mode::standalone);
		}
	}

	static void run_contexts() {
		c_host first(mode::external), second(first, ".b"), third(mode::window, ".c"), fourth(mode::standalone); // the owner of the shared device goes last
		c_host* hosts[] = { &first, &second, &third, &fourth };
		s_assets assets[4];
		for (auto* host : hosts)
			host->init();
		for (int i = 0; i < 4; ++i)
			assets[i] = hosts[i]->load();
		const auto round = [&](int skipped) {
			for (int i = 0; i < 4; ++i)
				if (hosts[i]->ready() && i != skipped)
					hosts[i]->frame([&](c_renderer& r) { draw_scene(r, assets[i]); });
		};
		round(-1);
		round(-1);
		for (const int leaving : { 0, 3, 2 }) {
			{
				c_scope scope("shutdown");
				hosts[leaving]->context().shutdown();
			}
			round(-1);
		}
		second.shutdown();
	}

#define FGUI_CASE(name, call, ...) \
	static const s_registration name##_case{ #name, [] { start(#name); { c_error_log errors; call; } finish(__VA_ARGS__); } }
#define FGUI_MODES(name) \
	FGUI_CASE(name##_window, name(mode::window)); \
	FGUI_CASE(name##_composition, name(mode::composition)); \
	FGUI_CASE(name##_external, name(mode::external))
// at most eight stopped contexts with their own window fit into one process
#define FGUI_FAULTS(name, sites, hr) \
	FGUI_CASE(name##_standalone_1, fault(mode::standalone, sites, hr, 0, 2), true); \
	FGUI_CASE(name##_standalone_2, fault(mode::standalone, sites, hr, 1, 2), true); \
	FGUI_CASE(name##_window, fault(mode::window, sites, hr)); \
	FGUI_CASE(name##_external, fault(mode::external, sites, hr))

	FGUI_MODES(frames);
	FGUI_CASE(frames_standalone, frames(mode::standalone));
	FGUI_MODES(stats);
	FGUI_CASE(stats_standalone, stats(mode::standalone));
	FGUI_MODES(growth);
	FGUI_CASE(growth_standalone, growth(mode::standalone));
	FGUI_MODES(resize);
	FGUI_CASE(resize_standalone, resize(mode::standalone));
	FGUI_MODES(abandon);
	FGUI_CASE(abandon_standalone, abandon(mode::standalone));
	FGUI_MODES(replay);
	FGUI_CASE(replay_standalone, replay(mode::standalone));
	FGUI_MODES(textures);
	FGUI_CASE(textures_standalone, textures(mode::standalone));
	FGUI_MODES(fault_init);
	FGUI_CASE(fault_init_standalone_1, fault_init(mode::standalone, 1, 60), true);
	FGUI_CASE(fault_init_standalone_2, fault_init(mode::standalone, 61), true);
	FGUI_FAULTS(fault_frame, frame_sites, E_FAIL);
	FGUI_FAULTS(fault_draw, draw_sites, E_OUTOFMEMORY);
	FGUI_FAULTS(fault_upload, upload_sites, E_FAIL);
	FGUI_FAULTS(fault_flush, flush_sites, E_FAIL);
	FGUI_FAULTS(lost_frame, frame_sites, DXGI_ERROR_DEVICE_REMOVED);
	FGUI_FAULTS(lost_draw, draw_sites, DXGI_ERROR_DEVICE_HUNG);
	FGUI_FAULTS(lost_upload, upload_sites, DXGI_ERROR_DEVICE_RESET);
	FGUI_FAULTS(lost_flush, flush_sites, DXGI_ERROR_DEVICE_REMOVED);
	FGUI_CASE(contexts, run_contexts());
}
