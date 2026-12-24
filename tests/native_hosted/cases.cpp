// One process per case. Each runs the current DX11 backend through the public API and records what it does natively.
#include "trace.h"
#include "test.h"
#include "backend.h"
#include "resources.h"
#include <flashgui_dx11.h>
#include <dxgi1_4.h>
#include <iostream>
#include <streambuf>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace fgui::tests::hosted {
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
		note("test: result recording=%d present=%d issued=%d finish=0x%08x present_hr=0x%08x attempt=%llu last_failure=%d:0x%08x size=%ux%u lost=%d freed=%u",
			int(r.m_recording), int(r.m_present), r.m_issued, r.m_finish_error, r.m_present_hr, r.m_attempt, int(f.m_recording), f.m_finish_error,
			backend.get_width(), backend.get_height(), backend.is_device_lost(), backend.texture_free_count());
	}

	static void log_stats(const c_renderer& renderer) {
		s_frame_stats v{};
		if (!renderer.get_frame_stats(v))
			return;
		note("test: stats id=%llu instances=%llu commands=%llu draws=%llu drawn=%llu textures=%llu scissors=%llu pipelines=%llu upload=%llu growths=%llu "
			"dropped=%llu gpu=%d:%llu:%llu missing=%llu submitted=%d presented=%d abandoned=%d skipped=%d capacity=%llu", v.m_frame_id, v.m_instances,
			v.m_commands, v.m_draw_calls, v.m_drawn_instances, v.m_texture_binds, v.m_scissor_sets, v.m_pipeline_binds, v.m_upload_bytes,
			v.m_buffer_growths, v.m_dropped_instances, v.m_gpu_valid, v.m_gpu_valid ? v.m_gpu_frame_id : 0, v.m_gpu_valid ? v.m_gpu_ns : 0,
			v.m_gpu_missing, v.m_submitted, v.m_presented, v.m_abandoned, v.m_skipped, v.m_draw_list_capacity_bytes);
	}

	// the library reports a failed initialization on this stream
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

	// an application's window, device and swapchain. the library's own ones appear in the modes that create them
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

		// a second swapchain on another host's device
		c_host(c_host& other, const char* suffix) : c_host(mode::window, suffix) {
			m_mode = mode::external;
			create_external(&other);
		}

		~c_host() {
			require(!m_context.get_renderer(), "host outlived by the library");
			if (m_mode == mode::external) {
				m_immediate->ClearState();
				drop_view();
				forget_host(m_chain.Get());
				m_chain.Reset();
				m_immediate->Flush();
				messages(m_device.Get());
				for (IUnknown* object : std::initializer_list<IUnknown*>{ m_blend.Get(), m_rasterizer.Get(), m_sampler.Get(), m_buffer.Get(),
					m_constants.Get() })
					forget_host(object);
				if (!m_shared) {
					forget_host(m_immediate.Get());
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
		IDXGISwapChain3* chain() const { return m_chain.Get(); }
		ID3D11DeviceContext* immediate() const { return m_immediate.Get(); }

		bool try_init(rules rule = rules::native) {
			c_error_log errors;
			bool ok;
			{
				c_scope scope("initialize_dx11", rule);
				switch (m_mode) {
				case mode::standalone: ok = initialize_dx11(m_context, 3) && unpaced(m_context.get_renderer()); break;
				case mode::external: ok = initialize_dx11(m_context, 2, m_chain.Get()); break;
				default: ok = initialize_dx11(m_context, m_hwnd, 3, m_mode == mode::composition); break;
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

		void shutdown() {
			{
				c_scope scope("shutdown");
				m_context.shutdown();
			}
			require(!held(), "references after shutdown");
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
				state(m_immediate.Get());
				ComPtr<ID3D11Texture2D> buffer;
				checked(m_chain->GetBuffer(0, IID_PPV_ARGS(&buffer)), "host buffer");
				m_colors = pixels(buffer.Get());
				m_immediate->ClearState();
				buffer.Reset();
				drop_view();
				const auto hr = m_chain->Present(0, 0);
				require(hr == S_OK || hr == DXGI_STATUS_OCCLUDED, "host Present");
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

		void resize_chain(int width, int height, UINT count, DXGI_FORMAT format, bool draw_between = false) {
			{
				c_scope scope("release_swapchain_buffers");
				release_swapchain_buffers(m_context);
			}
			log_result(backend());
			if (draw_between) {
				begin();
				end();
			}
			m_immediate->ClearState();
			drop_view();
			checked(m_chain->ResizeBuffers(count, width, height, format, 0), "host ResizeBuffers");
			bool ok;
			{
				c_scope scope("recreate_swapchain_buffers");
				ok = recreate_swapchain_buffers(m_context);
			}
			note("test: recreated=%d", ok);
			log_result(backend());
		}

	private:
		void drop_view() {
			forget_host(m_view.Get());
			m_view.Reset();
		}

		const char* label(const char* name) {
			m_label = std::string(name) + m_suffix;
			return m_label.c_str();
		}

		void create_external(c_host* other) {
			m_shared = other != nullptr;
			if (other) {
				m_device = other->m_device;
				m_immediate = other->m_immediate;
			} else {
				checked(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_DEBUG, nullptr, 0, D3D11_SDK_VERSION, &m_device,
					nullptr, &m_immediate), "host device");
				name_host(label("device"), m_device.Get());
				name_host(label("immediate"), m_immediate.Get());
				create_state();
			}
			ComPtr<IDXGIDevice> dxgi;
			ComPtr<IDXGIAdapter> adapter;
			ComPtr<IDXGIFactory2> factory;
			checked(m_device.As(&dxgi), "host IDXGIDevice");
			checked(dxgi->GetAdapter(&adapter), "host adapter");
			checked(adapter->GetParent(IID_PPV_ARGS(&factory)), "host factory");
			DXGI_SWAP_CHAIN_DESC1 desc{};
			desc.Width = 96;
			desc.Height = 64;
			desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
			desc.SampleDesc.Count = 1;
			desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT | DXGI_USAGE_SHADER_INPUT;
			desc.BufferCount = 2;
			desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
			ComPtr<IDXGISwapChain1> chain;
			checked(factory->CreateSwapChainForHwnd(m_device.Get(), m_hwnd, &desc, nullptr, nullptr, &chain), "host swapchain");
			checked(chain.As(&m_chain), "host IDXGISwapChain3");
			name_host(label("chain"), static_cast<IDXGISwapChain*>(m_chain.Get()));
		}

		void create_state() {
			D3D11_BLEND_DESC blend{};
			blend.RenderTarget[0] = { TRUE, D3D11_BLEND_ONE, D3D11_BLEND_ONE, D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE, D3D11_BLEND_ZERO, D3D11_BLEND_OP_ADD, 7 };
			checked(m_device->CreateBlendState(&blend, &m_blend), "host blend state");
			D3D11_RASTERIZER_DESC rasterizer{ D3D11_FILL_WIREFRAME, D3D11_CULL_FRONT, TRUE };
			checked(m_device->CreateRasterizerState(&rasterizer, &m_rasterizer), "host rasterizer state");
			D3D11_SAMPLER_DESC sampler{ D3D11_FILTER_ANISOTROPIC, D3D11_TEXTURE_ADDRESS_WRAP, D3D11_TEXTURE_ADDRESS_WRAP, D3D11_TEXTURE_ADDRESS_WRAP,
				0, 4, D3D11_COMPARISON_NEVER };
			checked(m_device->CreateSamplerState(&sampler, &m_sampler), "host sampler");
			D3D11_BUFFER_DESC buffer{ 256, D3D11_USAGE_DEFAULT, D3D11_BIND_VERTEX_BUFFER | D3D11_BIND_INDEX_BUFFER };
			checked(m_device->CreateBuffer(&buffer, nullptr, &m_buffer), "host buffer");
			buffer.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
			checked(m_device->CreateBuffer(&buffer, nullptr, &m_constants), "host constants");
			name_host(label("blend"), m_blend.Get());
			name_host(label("rasterizer"), m_rasterizer.Get());
			name_host(label("sampler"), m_sampler.Get());
			name_host(label("buffer"), m_buffer.Get());
			name_host(label("constants"), m_constants.Get());
		}

		// the back buffer stays bound as an input, which the library's target displaces
		void prepare() {
			ComPtr<ID3D11Texture2D> buffer;
			ComPtr<ID3D11RenderTargetView> target;
			checked(m_chain->GetBuffer(0, IID_PPV_ARGS(&buffer)), "host buffer");
			checked(m_device->CreateRenderTargetView(buffer.Get(), nullptr, &target), "host target");
			drop_view();
			checked(m_device->CreateShaderResourceView(buffer.Get(), nullptr, &m_view), "host view");
			name_host(label("view"), m_view.Get());
			const float background[] = { 0, 81.f / 255, 0, 156.f / 255 };
			const float factor[] = { .1f, .2f, .3f, .4f };
			const D3D11_VIEWPORT viewport{ 2, 7, 45, 12, .3f, .7f };
			const D3D11_RECT scissor{ 3, 5, 11, 13 };
			const UINT stride = 16, offset = 32;
			m_immediate->ClearRenderTargetView(target.Get(), background);
			m_immediate->OMSetBlendState(m_blend.Get(), factor, 0x5a5a);
			m_immediate->RSSetState(m_rasterizer.Get());
			m_immediate->RSSetViewports(1, &viewport);
			m_immediate->RSSetScissorRects(1, &scissor);
			m_immediate->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP);
			m_immediate->IASetVertexBuffers(1, 1, m_buffer.GetAddressOf(), &stride, &offset);
			m_immediate->IASetIndexBuffer(m_buffer.Get(), DXGI_FORMAT_R32_UINT, 64);
			m_immediate->VSSetConstantBuffers(0, 1, m_constants.GetAddressOf());
			m_immediate->PSSetSamplers(1, 1, m_sampler.GetAddressOf());
			m_immediate->VSSetShaderResources(6, 1, m_view.GetAddressOf());
			m_immediate->CSSetShaderResources(25, 1, m_view.GetAddressOf());
		}

		mode m_mode;
		bool m_shared = false; // another host's device
		std::string m_suffix, m_label;
		HWND m_hwnd = nullptr;
		size_t m_colors = 0;
		ComPtr<ID3D11Device> m_device;
		ComPtr<ID3D11DeviceContext> m_immediate;
		ComPtr<IDXGISwapChain3> m_chain;
		ComPtr<ID3D11BlendState> m_blend;
		ComPtr<ID3D11RasterizerState> m_rasterizer;
		ComPtr<ID3D11SamplerState> m_sampler;
		ComPtr<ID3D11Buffer> m_buffer, m_constants;
		ComPtr<ID3D11ShaderResourceView> m_view;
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
				hold_queries(2);
				host.renderer().wait_for_gpu();
			}
			host.shutdown();
			{
				c_scope scope("shutdown again");
				host.context().shutdown();
			}
		}
	}

	// off, on with late, full and arriving timestamps, off, on again, abandoned, without vsync
	static void stats(mode type) {
		c_host host(type);
		host.init();
		const auto assets = host.load();
		const auto draw = [&](c_renderer& r) { draw_scene(r, assets); };
		host.frame(draw);
		host.renderer().set_frame_stats(true);
		hold_queries(9);
		for (int i = 0; i < 12; ++i)
			host.frame(draw);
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
		host.frame([&](c_renderer& r) {
			draw(r);
			r.unload_image(assets.m_green);
		});
		host.shutdown();
	}

	// the instance buffer below, at and beyond its size, with and without statistics
	static void growth(mode type) {
		c_host host(type);
		host.init();
		bool profiled = false;
		for (const int count : { 1, 862, 863, 1724, 1725, 9000, 100, 9000 }) {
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
		if (host.owned()) {
			// the frame that was open ends in a window without a client area
			host.begin();
			ShowWindow(host.hwnd(), SW_SHOWMINNOACTIVE);
			host.end();
			host.frame(draw);
			{
				c_scope scope("recreate_swapchain_buffers");
				note("test: recreated=%d", recreate_swapchain_buffers(host.context()));
			}
			ShowWindow(host.hwnd(), SW_SHOWNOACTIVATE);
			host.frame(draw);
			{
				c_scope scope("release_swapchain_buffers");
				release_swapchain_buffers(host.context());
			}
			host.frame(draw);
			{
				c_scope scope("recreate_swapchain_buffers");
				note("test: recreated=%d", recreate_swapchain_buffers(host.context()));
			}
			// the backend waits a moment before it asks again
			host.resize(100, 100);
			arm("ResizeBuffers", 1, E_FAIL);
			host.frame(draw);
			require(fired(), "resize fault");
			host.frame(draw);
			advance_clock(300);
		} else {
			host.resize_chain(64, 96, 3, DXGI_FORMAT_B8G8R8A8_UNORM, true);
			host.frame(draw);
			arm("GetBuffer", 1, E_FAIL);
			host.resize_chain(70, 90, 2, DXGI_FORMAT_R8G8B8A8_UNORM);
			require(fired(), "target fault");
			ShowWindow(host.hwnd(), SW_SHOWMINNOACTIVE);
			host.frame(draw);
			ShowWindow(host.hwnd(), SW_SHOWNOACTIVATE);
			host.begin();
			ShowWindow(host.hwnd(), SW_SHOWMINNOACTIVE);
			host.end();
			ShowWindow(host.hwnd(), SW_SHOWNOACTIVATE);
		}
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
			{ 3, { 20, 20, 20, 40 }, 0, 6 }, { 3, { 200, 0, 300, 64 }, 0, 6 }, { 3, { 30, 30, 10, 10 }, 0, 6 }, // empty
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

	// every native call of a setup fails once. whatever was made before it must be released
	static void fault_init(mode type) {
		c_host host(type);
		for (UINT nth = 1;; ++nth) {
			require(nth < 200, "endless setup");
			arm(nullptr, nth, nth % 2 ? E_FAIL : E_OUTOFMEMORY);
			const bool ok = host.try_init();
			const bool injected = fired();
			if (ok)
				host.shutdown();
			else
				require(!held(), "references after a failed setup");
			if (!injected) {
				require(ok, "setup after the last fault");
				return;
			}
		}
	}

	struct s_site {
		const char* m_method;
		UINT m_nth;
		UINT m_instances; // 0 for the scene
		bool m_stats;
		bool m_owned; // only with a swapchain of the library
		bool m_external = false;
	};

	static constexpr s_site sites[] = {
		{ "GetDeviceRemovedReason", 1, 0, false, false }, { "GetBuffer", 1, 0, false, false }, { "CreateRenderTargetView", 1, 0, false, false },
		{ "Map", 1, 0, false, false }, { "Map", 1, 0, true, false }, { "Map", 2, 0, false, false }, { "Map", 2, 0, true, false },
		{ "CreateBuffer", 1, 5000, false, false }, { "CreateBuffer", 1, 5000, true, false }, { "Map", 2, 5000, true, false },
		{ "FinishCommandList", 1, 0, false, false }, { "FinishCommandList", 1, 0, true, false }, { "CreateQuery", 1, 0, true, true },
		{ "CreateQuery", 3, 0, true, true }, { "GetData", 1, 0, true, true }, { "GetData", 3, 0, true, true }, { "Present", 1, 0, true, true },
		{ "Present", 1, 0, false, true }, { "GetDeviceRemovedReason", 2, 0, true, false, true }
	};

	static void draw_site(c_host& host, const s_site& site, const s_assets& assets) {
		host.frame([&](c_renderer& r) {
			for (UINT i = 0; i < site.m_instances; ++i)
				r.draw_quad({ int(i % 90), int(i / 90 % 60) }, { 3, 2 }, { 1, 0, 0, .5f });
			if (!site.m_instances)
				draw_scene(r, assets);
		});
	}

	// each native call of a frame fails once, then the next frames must draw again or stay away if the device is gone
	static void fault_frame(mode type, HRESULT hr) {
		for (const auto& site : sites) {
			c_host host(type);
			if ((site.m_owned && !host.owned()) || (site.m_external && host.owned()))
				continue;
			host.init();
			const auto assets = host.load();
			host.renderer().set_frame_stats(site.m_stats);
			draw_site(host, { nullptr, 0, 0 }, assets);
			arm(site.m_method, site.m_nth, hr);
			draw_site(host, site, assets);
			require(fired(), "frame fault not reached");
			draw_site(host, site, assets);
			draw_site(host, { nullptr, 0, 0 }, assets);
			host.shutdown();
		}
	}

	// the recordings that are dropped, texture loads and the blocking wait
	static void fault_other(mode type, HRESULT hr) {
		const std::pair<const char*, UINT> calls[] = { { "FinishCommandList", 1 }, { "CreateTexture2D", 1 }, { "CreateShaderResourceView", 1 },
			{ "GetData", 1 }, { "GetDeviceRemovedReason", 1 }, { "GetDeviceRemovedReason", 2 }, { "CreateDeferredContext", 1 } };
		for (const auto& [method, nth] : calls) {
			c_host host(type);
			host.init();
			auto assets = host.load();
			const auto draw = [&](c_renderer& r) { draw_scene(r, assets); };
			host.frame(draw);
			const std::string_view name = method;
			if (name == "FinishCommandList") {
				host.begin();
				arm(method, nth, hr);
				{
					c_scope scope("abandon_frame");
					host.renderer().abandon_frame();
				}
				host.leave();
			} else if (name == "CreateDeferredContext") {
				// the context was dropped with a frame that failed, and there is no new one either
				arm("FinishCommandList", 1, E_FAIL);
				host.frame(draw);
				require(fired(), "finish fault");
				arm(method, nth, hr);
				host.frame(draw);
			} else if (name.starts_with("Create")) {
				arm(method, nth, hr);
				const auto failed = host.load();
				note("test: loaded %d %d %d", bool(failed.m_green), bool(failed.m_yellow), bool(failed.m_font));
			} else {
				arm(method, nth, hr);
				c_scope scope("unload");
				host.renderer().unload_image(assets.m_green);
			}
			require(fired(), "fault not reached");
			log_result(host.backend());
			host.frame(draw);
			host.frame(draw);
			host.shutdown();
		}
	}

	static void run_contexts() {
		c_host first(mode::external), second(first, ".b"), third(mode::window, ".c"); // the owner of the shared device goes last
		first.init();
		second.init();
		third.init();
		c_host* hosts[] = { &first, &second, &third };
		s_assets assets[3];
		for (int i = 0; i < 3; ++i)
			assets[i] = hosts[i]->load();
		for (int round = 0; round < 2; ++round)
			for (int i = 0; i < 3; ++i)
				hosts[i]->frame([&](c_renderer& r) { draw_scene(r, assets[i]); });
		{
			c_scope scope("shutdown");
			first.context().shutdown();
		}
		for (int i = 1; i < 3; ++i)
			hosts[i]->frame([&](c_renderer& r) { draw_scene(r, assets[i]); });
		{
			c_scope scope("shutdown");
			third.context().shutdown();
		}
		second.frame([&](c_renderer& r) { draw_scene(r, assets[1]); });
		second.shutdown();
	}

	// today's external mode may do what a hosted context may not. slice C has to pass where this one ends
	static void rules_external() {
		c_host host(mode::external);
		host.try_init(rules::hosted);
		stop("no violation found");
	}

	// the same after a permitted setup, so the frame itself is judged
	static void rules_frame() {
		c_host host(mode::external);
		host.init();
		c_scope scope("begin_frame", rules::hosted);
		host.renderer().begin_frame();
		stop("no violation found");
	}

#define FGUI_CASE(name, call) \
	static const s_registration name##_case{ #name, [] { start(#name); call; finish(); } }
#define FGUI_MODES(name) \
	FGUI_CASE(name##_standalone, name(mode::standalone)); \
	FGUI_CASE(name##_window, name(mode::window)); \
	FGUI_CASE(name##_composition, name(mode::composition)); \
	FGUI_CASE(name##_external, name(mode::external))

	FGUI_MODES(frames);
	FGUI_MODES(stats);
	FGUI_MODES(growth);
	FGUI_MODES(resize);
	FGUI_MODES(abandon);
	FGUI_MODES(fault_init);
	FGUI_CASE(replay_window, replay(mode::window));
	FGUI_CASE(replay_external, replay(mode::external));
	FGUI_CASE(textures_window, textures(mode::window));
	FGUI_CASE(textures_external, textures(mode::external));
	FGUI_CASE(fault_frame_window, fault_frame(mode::window, E_FAIL));
	FGUI_CASE(fault_frame_external, fault_frame(mode::external, E_OUTOFMEMORY));
	FGUI_CASE(fault_other_window, fault_other(mode::window, E_FAIL));
	FGUI_CASE(fault_other_external, fault_other(mode::external, E_OUTOFMEMORY));
	FGUI_CASE(lost_frame_window, fault_frame(mode::window, DXGI_ERROR_DEVICE_REMOVED));
	FGUI_CASE(lost_frame_external, fault_frame(mode::external, DXGI_ERROR_DEVICE_HUNG));
	FGUI_CASE(lost_other_window, fault_other(mode::window, DXGI_ERROR_DEVICE_RESET));
	FGUI_CASE(lost_other_external, fault_other(mode::external, DXGI_ERROR_DEVICE_REMOVED));
	FGUI_CASE(contexts, run_contexts());
	FGUI_CASE(rules_external, rules_external());
	FGUI_CASE(rules_frame, rules_frame());
}
