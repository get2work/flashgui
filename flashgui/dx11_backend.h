#pragma once
#include <array>
#include <Windows.h>
#include <d3d11.h>
#include <dxgi1_6.h>
#include <dcomp.h>
#include <wrl/client.h>

#include "backend.h"
#include "dx11_pipeline.h"

namespace fgui {

	class c_resources;

	class c_dx11_backend : public c_backend, private c_dx11_pipeline {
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

		ID3D11Device* standalone_device() noexcept;
		image_handle import_image(c_resources& resources, ID3D11ShaderResourceView* view);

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
		struct s_target_size {
			UINT width = 0;
			UINT height = 0;

			bool empty() const { return width == 0 || height == 0; }
			bool operator==(const s_target_size& other) const { return width == other.width && height == other.height; }
		};

		struct s_gpu_sample {
			ComPtr<ID3D11Query> m_disjoint;
			ComPtr<ID3D11Query> m_start;
			ComPtr<ID3D11Query> m_end;
			uint64_t m_frame_id = 0;
		};

		struct s_gpu_timing {
			std::array<s_gpu_sample, 8> m_samples;
			size_t m_first = 0;
			size_t m_pending = 0;
			bool m_failed = false;
		};

		void create_owned_swapchain(UINT buffer_count, bool per_pixel_alpha);
		HRESULT make_target(ComPtr<ID3D11RenderTargetView>& target, s_target_size& size) const;
		bool prepare_instances(size_t bytes);
		s_target_size get_client_size() const;
		bool resize_owned(s_target_size size);
		void set_target_size(s_target_size size);
		bool frame_failed(HRESULT hr, const char* what, bool tell = false); // on std::cerr too
		bool flush_queue();
		void poll_gpu_sample(s_frame_stats& stats);
		s_gpu_sample* begin_gpu_sample(s_frame_stats& stats);

		HWND m_hwnd = nullptr;
		ComPtr<IDXGISwapChain1> m_owned_swapchain;
		IDXGISwapChain* m_swapchain = nullptr;
		ComPtr<IDCompositionDevice> m_dcomp_device;
		ComPtr<IDCompositionTarget> m_dcomp_target;
		ComPtr<IDCompositionVisual> m_dcomp_visual;
		UINT m_swapchain_flags = 0;
		UINT m_sync_interval = 1;
		s_target_size m_buffer_size;
		uint32_t m_width = 0;
		uint32_t m_height = 0;
		bool m_targets_released = false;
		bool m_recording = false;
		bool m_device_lost = false;
		bool m_submitted = false;

		ComPtr<ID3D11DeviceContext> m_immediate;
		ComPtr<ID3D11DeviceContext> m_deferred;
		ComPtr<ID3D11Query> m_completion_query;
		s_gpu_timing m_gpu_timing;
		uint32_t m_freed_textures = 0;
	};
}
