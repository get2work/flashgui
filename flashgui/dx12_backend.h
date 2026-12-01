#pragma once
#include <d3d12.h>
#include <dxgi1_6.h>
#include <dcomp.h>
#include <vector>
#include <Windows.h>
#include <wrl.h>
#include <d3dcommon.h>
#include <wrl/client.h>
#include <DirectXMath.h>

#include "backend.h"
#include "dx12_shader_loader.h"
#include "dx12_root_sig_builder.h"
#include "dx12_pso_builder.h"
#include "dx12_frame_resource.h"

using Microsoft::WRL::ComPtr;

namespace fgui {

	// Vertex structure: float2 position
	static const float quad_vertices[4][2] = {
		{ 0.0f, 0.0f }, // bottom-left
		{ 1.0f, 0.0f }, // bottom-right
		{ 1.0f, 1.0f }, // top-right
		{ 0.0f, 1.0f }  // top-left
	};

	static const uint16_t quad_indices[6] = {
		0, 1, 2, // first triangle
		0, 2, 3  // second triangle
	};

	// what the backend's own swapchain presents to, not used with an external swapchain
	struct s_backend_desc {
		HWND hwnd = nullptr; // a window the user owns, nullptr = the library's own window
		bool per_pixel_alpha = false; // composition swapchain with premultiplied alpha, bound to hwnd through directcomposition
	};

	class c_dx12_backend : public c_backend {
	public:
		// Core DXGI components
		ComPtr<IDXGIFactory7> dxgi_factory;
		ComPtr<IDXGIAdapter1> adapter;
		ComPtr<ID3D12Device> device;
		ComPtr<ID3D12CommandQueue> cmd_queue;
		ComPtr<IDXGISwapChain3> own_swapchain; // standalone and the user's window

		s_backend_desc backend_desc;
		bool m_host_window_dead = false;
		uint32_t m_resize_width = 0;
		uint32_t m_resize_height = 0;
		DWORD m_resize_delay = 0;
		ULONGLONG m_resize_retry_at = 0;

		// per_pixel_alpha only, the swapchain is the visual's content
		ComPtr<IDCompositionDevice> dcomp_device;
		ComPtr<IDCompositionTarget> dcomp_target;
		ComPtr<IDCompositionVisual> dcomp_visual;

		// the swapchain rendered into. an external one is not referenced: holding it or its buffers between frames
		// stops the host from recreating a swapchain on the same window
		IDXGISwapChain3* swapchain = nullptr;

		D3D12_VIEWPORT viewport = {}; // viewport for rendering
		D3D12_RECT scissor_rect = {}; // scissor rectangle for rendering
		DirectX::XMFLOAT4X4 projection = {}; // pixels to clip space, root constants at b0

		// back buffer size from the swapchain description, 0 until the targets exist
		uint32_t width = 0;
		uint32_t height = 0;

		uint32_t frame_index = 0; // current frame index

		std::vector<s_frame_resource> frame_resources; // one per back buffer, indexed by the back buffer index
		static constexpr size_t initial_upload_size = 1024 * 1024; // instance heap per frame, grows on demand

		// pipeline + geometry components
		ComPtr<ID3D12RootSignature> root_sig; // root signature for the pipeline
		ComPtr<ID3D12PipelineState> pso_triangle; // pipeline state object for triangles

		std::unique_ptr<c_shader_loader> shaders; // shader loader

		ComPtr<ID3D12DescriptorHeap> rtv_heap; // render target view heap

		uint32_t rtv_descriptor_size = 0; // size of render target view descriptor

		std::vector<ComPtr<ID3D12Resource>> back_buffers; // own swapchain only, an external one's are acquired per frame
		ComPtr<ID3D12Resource> frame_target; // the open frame's back buffer, released once its commands are submitted
		uint32_t buffer_count = 4; // swapchain buffer count, taken from the description once the swapchain exists

		DXGI_SWAP_CHAIN_DESC1 target_desc{}; // what the targets were built from, an external swapchain is compared to it every frame
		bool targets_ready = false; // false between release_resources and a successful resize

		// textures, indexed by texture_handle. slot 0 is the white texture bound for untextured draws, slot 1 a transparent
		// one bound for destroyed handles
		static constexpr texture_handle white_texture = 0;
		static constexpr texture_handle transparent_texture = 1;
		static constexpr texture_handle first_texture_slot = 2;
		static constexpr uint32_t max_textures = first_texture_slot + texture_capacity;
		std::vector<ComPtr<ID3D12Resource>> textures;
		uint32_t freed_textures = 0;
		ComPtr<ID3D12DescriptorHeap> srv_heap; // shader visible, one srv per texture slot
		uint32_t srv_descriptor_size = 0;

		// texture and geometry uploads, never the frame's list, so they are safe between begin_frame and end_frame
		ComPtr<ID3D12CommandAllocator> upload_allocator;
		ComPtr<ID3D12GraphicsCommandList> upload_list;
		ComPtr<ID3D12Fence> upload_fence; // also the queue flush fence
		UINT64 upload_fence_value = 0;
		HANDLE upload_event = nullptr;

		DXGI_FORMAT dxgiformat = DXGI_FORMAT_R8G8B8A8_UNORM; // back buffer and pso rtv format, the host's on an external swapchain
		UINT sample_count = 1; // desired multi-sampling level (e.g., 2, 4, 8)
		UINT num_quality_levels = 0;
		D3D_FEATURE_LEVEL feature_level = D3D_FEATURE_LEVEL_12_1; // default feature level

		UINT sync_interval = 1; // only used when the backend presents
		UINT swapchain_flags = 0; // creation flags, ResizeBuffers has to repeat them
		bool tearing_supported = false;

		bool hooked = false;
		bool device_lost = false;
		s_frame_resource* recording = nullptr; // the frame resource whose list is open between begin_frame and end_frame
		bool upload_overflow_logged = false;
		bool shut_down = false;

		// c_backend
		void begin_frame() override;
		void submit(const s_draw_list& list) override;
		void end_frame() override;
		void abandon_frame() override;
		void post_present() override;
		texture_handle create_texture(uint32_t width, uint32_t height, const uint8_t* rgba_pixels) override;
		void destroy_texture(texture_handle texture) override;
		uint32_t texture_free_count() const override { return freed_textures; }
		void release_resources() override;
		void resize(uint32_t width, uint32_t height) override;
		void wait_for_gpu() override;
		void shutdown() override;
		uint32_t get_width() const override { return width; }
		uint32_t get_height() const override { return height; }
		bool is_device_lost() const override { return device_lost; }
		void set_vsync(bool enabled) override { sync_interval = enabled ? 1 : 0; }

		bool host_window_alive();
		void create_device_and_swapchain();
		void create_composition_target(HWND hwnd);
		void create_rtv_heap();
		void create_quad_geometry();
		void create_targets();

		void create_pipeline();
		void create_texture_heap();
		void create_upload_objects();

		/*
		* @param swapchain - external swapchain, nullptr to create the window's own device and swapchain.
		* @param cmd_queue - the queue the external swapchain was created with, required with a swapchain.
		* @param sync_interval - Present sync interval when the backend presents.
		*/
		void initialize(IDXGISwapChain3* swapchain = nullptr, ID3D12CommandQueue* cmd_queue = nullptr, UINT sync_interval = 1);

		// upload list helpers, end_upload blocks until the copy executed so the caller's upload buffer can go
		ID3D12GraphicsCommandList* begin_upload();
		bool end_upload();
		bool wait_for_upload();

		bool upload_texture(texture_handle slot, uint32_t width, uint32_t height, const uint8_t* rgba_pixels);
		D3D12_GPU_DESCRIPTOR_HANDLE get_texture_srv(texture_handle texture) const;

		// a fresh signal after everything queued so far (the last Present included), then waits for it
		bool flush_queue();

		// logs a failed frame call, marks the device lost (and abandons the open frame) when it was removed. true when hr failed
		bool frame_failed(HRESULT hr, const char* what);

		D3D12_CPU_DESCRIPTOR_HANDLE get_rtv_handle(uint32_t index) const {
			if (!rtv_heap || index >= buffer_count)
				return {};

			D3D12_CPU_DESCRIPTOR_HANDLE handle = rtv_heap->GetCPUDescriptorHandleForHeapStart();
			handle.ptr += static_cast<SIZE_T>(index) * rtv_descriptor_size;

			return handle;
		}

		c_dx12_backend(D3D_FEATURE_LEVEL feature_lvl, UINT buffer_count, const s_backend_desc& desc = {})
			: backend_desc(desc), buffer_count(buffer_count), feature_level(feature_lvl) {}

		~c_dx12_backend() override {
			shutdown();
		}

		// Persistent quad geometry (uploaded once at init, never changes)
		ComPtr<ID3D12Resource> quad_vb;
		ComPtr<ID3D12Resource> quad_ib;
		D3D12_VERTEX_BUFFER_VIEW quad_vbv{};
		D3D12_INDEX_BUFFER_VIEW quad_ibv{};
	};
}
