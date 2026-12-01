#pragma once
#include <array>
#include <Windows.h>
#include <d3d11.h>
#include <dxgi1_6.h>
#include <dcomp.h>
#include <wrl/client.h>

#include "backend.h"

namespace fgui {

	class c_dx11_backend : public c_backend {
	public:
		c_dx11_backend() = default;
		c_dx11_backend(const c_dx11_backend&) = delete;
		c_dx11_backend& operator=(const c_dx11_backend&) = delete;
		~c_dx11_backend() override { shutdown(); }

		/*
		* @param hwnd - window to follow for size and availability.
		* @param buffer_count - number of buffers for an owned swapchain.
		* @param per_pixel_alpha - use a premultiplied DirectComposition swapchain when owned.
		* @param external - caller-owned swapchain, must outlive this backend and is never presented here.
		* @brief Initializes an SM5 renderer. Throws if initialization fails. Serialize calls with the caller's immediate context use.
		*/
		void initialize(HWND hwnd, UINT buffer_count, bool per_pixel_alpha, IDXGISwapChain* external = nullptr);

		void begin_frame() override;
		void submit(const s_draw_list& list) override;
		void end_frame() override;
		void abandon_frame() override;
		void post_present() override;
		texture_handle create_texture(uint32_t width, uint32_t height, const uint8_t* rgba_pixels) override;
		void destroy_texture(texture_handle texture) override;
		uint32_t texture_free_count() const override { return m_freed_textures; }
		void release_resources() override;
		void resize(uint32_t width, uint32_t height) override;
		void wait_for_gpu() override;
		void shutdown() override;
		uint32_t get_width() const override { return m_width; }
		uint32_t get_height() const override { return m_height; }
		bool is_device_lost() const override { return m_device_lost; }
		void set_vsync(bool enabled) override { m_sync_interval = enabled ? 1 : 0; }

	private:
		template <typename t>
		using ComPtr = Microsoft::WRL::ComPtr<t>;

		struct s_target_size {
			UINT width = 0;
			UINT height = 0;

			bool empty() const { return width == 0 || height == 0; }
			bool operator==(const s_target_size& other) const { return width == other.width && height == other.height; }
		};

		void create_owned_swapchain(UINT buffer_count, bool per_pixel_alpha);
		void create_pipeline();
		HRESULT make_target(ComPtr<ID3D11RenderTargetView>& target, s_target_size& size) const;
		HRESULT upload_texture(texture_handle slot, UINT width, UINT height, const uint8_t* rgba_pixels);
		HRESULT upload_buffer(ID3D11Buffer* buffer, const void* data, size_t bytes);
		bool prepare_instances(size_t bytes);
		s_target_size get_client_size() const;
		bool resize_owned(s_target_size size);
		void set_target_size(s_target_size size);
		bool frame_failed(HRESULT hr, const char* what);
		bool flush_queue();

		HWND m_hwnd = nullptr;
		ComPtr<IDXGISwapChain1> m_owned_swapchain;
		IDXGISwapChain* m_swapchain = nullptr;
		ComPtr<IDCompositionDevice> m_dcomp_device;
		ComPtr<IDCompositionTarget> m_dcomp_target;
		ComPtr<IDCompositionVisual> m_dcomp_visual;
		UINT m_swapchain_flags = 0;
		UINT m_sync_interval = 1;
		s_target_size m_buffer_size;
		s_target_size m_failed_size;
		ULONGLONG m_resize_retry = 0;
		uint32_t m_width = 0;
		uint32_t m_height = 0;
		bool m_targets_released = false;
		bool m_recording = false;
		bool m_device_lost = false;
		bool m_submitted = false;

		ComPtr<ID3D11Device> m_device;
		ComPtr<ID3D11DeviceContext> m_immediate;
		ComPtr<ID3D11DeviceContext> m_deferred;
		ComPtr<ID3D11Query> m_completion_query;
		ComPtr<ID3D11VertexShader> m_vertex_shader;
		ComPtr<ID3D11PixelShader> m_pixel_shader;
		ComPtr<ID3D11InputLayout> m_input_layout;
		ComPtr<ID3D11BlendState> m_blend;
		ComPtr<ID3D11RasterizerState> m_rasterizer;
		ComPtr<ID3D11DepthStencilState> m_depth_stencil;
		ComPtr<ID3D11SamplerState> m_point_sampler;
		ComPtr<ID3D11SamplerState> m_linear_sampler;
		ComPtr<ID3D11Buffer> m_quad_vertices;
		ComPtr<ID3D11Buffer> m_quad_indices;
		ComPtr<ID3D11Buffer> m_projection;
		ComPtr<ID3D11Buffer> m_instances;
		UINT m_instance_bytes = 0;

		static constexpr texture_handle white_texture = 0;
		static constexpr texture_handle transparent_texture = 1;
		static constexpr texture_handle first_texture_slot = 2;
		std::array<ComPtr<ID3D11ShaderResourceView>, first_texture_slot + texture_capacity> m_textures;
		uint32_t m_freed_textures = 0;
	};
}
