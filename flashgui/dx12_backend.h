#pragma once
#include <d3d12.h>
#include <dxgi1_6.h>
#include <dcomp.h>
#include <array>
#include <vector>
#include <Windows.h>
#include <wrl.h>
#include <d3dcommon.h>
#include <wrl/client.h>
#include <DirectXMath.h>

#include "backend.h"
#include "dx12_pipeline.h"
#include "dx12_root_sig_builder.h"
#include "dx12_frame_resource.h"
#include "dx12_custody.h"

using Microsoft::WRL::ComPtr;

namespace fgui {

	class c_window;

	// what the backend's own swapchain presents to, not used with an external swapchain
	struct s_backend_desc {
		HWND hwnd = nullptr; // a window the user owns, nullptr = the library's own window
		bool per_pixel_alpha = false; // composition swapchain with premultiplied alpha, bound to hwnd through directcomposition
	};

	// why a contained context stopped. everything above recording_failed leaves gpu work uncertain or moot
	struct s_context_failure {
		context_failure m_failure = context_failure::none;
		HRESULT m_error = S_OK; // a win32 code for event_unknown after a failed wait
		const char* m_stage = "";
		UINT64 m_target = 0;
		UINT64 m_observed = 0;
		uint32_t m_slot = UINT32_MAX; // the frame slot, none for uploads and flushes
	};

	class c_dx12_backend : public c_backend, public s_dx12_inventory {
	public:
		// Core DXGI components
		ComPtr<IDXGIFactory7> dxgi_factory;
		ComPtr<IDXGIAdapter1> adapter;

		s_backend_desc backend_desc;
		bool m_host_window_dead = false;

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

		static constexpr size_t initial_upload_size = 1024 * 1024; // instance heap per frame, grows on demand

		std::unique_ptr<c_shader_loader> shaders; // shader loader

		uint32_t rtv_descriptor_size = 0; // size of render target view descriptor

		uint32_t buffer_count = 4; // swapchain buffer count, taken from the description once the swapchain exists

		DXGI_SWAP_CHAIN_DESC1 target_desc{}; // what the targets were built from, an external swapchain is compared to it every frame
		bool targets_ready = false; // false between release_resources and a successful resize

		// textures, indexed by texture_handle. slot 0 is the white texture bound for untextured draws, slot 1 a transparent
		// one bound for destroyed handles
		static constexpr texture_handle white_texture = 0;
		static constexpr texture_handle transparent_texture = 1;
		static constexpr texture_handle first_texture_slot = 2;
		static constexpr uint32_t max_textures = first_texture_slot + texture_capacity;
		uint32_t freed_textures = 0;
		uint32_t srv_descriptor_size = 0;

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
		uint32_t texture_free_count() const override { return freed_textures + retries(); }
		void release_resources() override;
		void resize(uint32_t width, uint32_t height) override;
		c_wait_budget share_waits() noexcept override {
			return m_custody ? c_wait_budget(m_custody->m_budget, m_config.m_wait_timeout_ms) : c_wait_budget();
		}
		void wait_for_gpu() override;
		void shutdown() override;
		uint32_t get_width() const override { return width; }
		uint32_t get_height() const override { return height; }
		bool is_device_lost() const override { return device_lost; }
		bool recover() noexcept override;
		s_context_status status() const noexcept override;
		void set_vsync(bool enabled) override { sync_interval = enabled ? 1 : 0; }
		bool process_exiting() const noexcept override { return m_custody && m_custody->exiting(); }
		bool window_gone() const noexcept override { return m_custody && !m_custody->m_record.m_window; }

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

		texture_handle add_texture(uint32_t width, uint32_t height, const uint8_t* rgba_pixels);
		bool upload_texture(texture_handle slot, uint32_t width, uint32_t height, const uint8_t* rgba_pixels);

		// a fresh signal after everything queued so far (the last Present included), then waits for it
		bool flush_queue();

		// logs a failed frame call, marks the device lost (and abandons the open frame) when it was removed. true when hr failed.
		// a contained context asks the device what the failure means and may stop
		bool frame_failed(HRESULT hr, const char* what, bool repeated = false); // repeated: not on std::cerr again

		// contained contexts only: what stopped it, and the first thing that went wrong, which later failures never replace
		context_failure failure() const noexcept { return m_failure; }
		const s_context_failure& first_failure() const noexcept { return m_first_failure; }

		D3D12_CPU_DESCRIPTOR_HANDLE get_rtv_handle(uint32_t index) const {
			if (!rtv_heap || index >= buffer_count)
				return {};

			D3D12_CPU_DESCRIPTOR_HANDLE handle = rtv_heap->GetCPUDescriptorHandleForHeapStart();
			handle.ptr += static_cast<SIZE_T>(index) * rtv_descriptor_size;

			return handle;
		}

		c_dx12_backend(c_window& target, D3D_FEATURE_LEVEL feature_lvl, UINT buffer_count, const s_context_config& config, const s_backend_desc& desc = {})
			: backend_desc(desc), buffer_count(buffer_count), feature_level(feature_lvl), m_window(target), m_config(config) {}

		~c_dx12_backend() override {
			shutdown();
			// the device goes before the factory and adapter below
			release_all();
		}

		D3D12_VERTEX_BUFFER_VIEW quad_vbv{};
		D3D12_INDEX_BUFFER_VIEW quad_ibv{};

	private:
		c_window& m_window; // borrowed in all modes, not to be touched once window_gone(); backend_desc.hwnd selects host window polling
		const s_context_config m_config;

		enum class upload_failure { none, allocator_reset, list_reset, normal_close, cleanup_close };
		upload_failure m_upload_failure = upload_failure::none;
		HRESULT m_upload_hr = S_OK;

		void quarantine_upload(upload_failure failure, HRESULT hr, const char* what) noexcept;

		// the standalone window's context: uncertain work outlives the backend in its custody entry
		bool m_contained = false;
		s_custody_entry* m_custody = nullptr; // until shutdown
		void shutdown_contained() noexcept;

		// one attempt. resize remembers whether it has to be tried again
		void resize_targets(uint32_t new_width, uint32_t new_height);

		// minimized or without a client area. only while it is not closed
		bool window_empty() const noexcept;

		// the user closed the window or it is gone, it is only kept for what was already queued
		bool window_closed() const noexcept { return m_custody && (m_custody->m_record.m_closed || window_gone()); }

		context_failure m_failure = context_failure::none;
		HRESULT m_error = S_OK; // of m_failure. outside contained contexts only for a lost device
		s_context_failure m_first_failure;
		uint32_t m_attempts_left = m_config.m_recovery_attempts; // for this stop
		bool m_thread_reported = false;

		// what a stop tells the caller to do while there is no context to call anything on: until initialize succeeded and
		// from shutdown on
		const char* m_advice = "This setup failed, initialize again";

		// gpu work may never be proven complete, or its device is gone. nothing is issued, waited for or released until recover
		// has proof
		bool uncertain() const noexcept { return m_failure > context_failure::recording_failed; }

		// no later proof could bring the context back
		static bool is_final(context_failure failure) noexcept { return failure >= context_failure::recovery_exhausted; }
		bool recoverable() const noexcept { return uncertain() && !is_final(m_failure); }

		// the steps of recover once everything that was issued is proven and every event is settled
		void discharge() noexcept;
		void restore_targets() noexcept;
		void reopen_latch() noexcept;

		// stops the context and keeps its inventory. the device's removal reason, read here, outranks what the caller saw
		void close_latch(s_context_failure failure) noexcept;

		// closes the latch when a call reports removal or the device does. S_OK only asks the device
		bool latch_removal(HRESULT hr, const char* what) noexcept;

		// throws when hr failed. a contained context asks latch_removal first, or unwinding would drain a queue it may not trust
		void latch_and_throw(HRESULT hr, const char* what);

		// one wait for what is left of the call's budget
		DWORD wait_once(const s_fence_event& event, HRESULT& error) noexcept;

		/*
		* @param failure - the stage and the point for the diagnostic.
		* @brief For a registered event whose point is proven: its wait ran out just before. Consumes the wake that is still
		* owed, within the budget.
		* @return The wait's result. After WAIT_TIMEOUT the wake is still owed and the latch untouched, any failure closes it.
		*/
		DWORD await_wake(s_fence_event& event, s_context_failure failure) noexcept;
		bool await_wakes() noexcept; // of every event, before a healthy context goes

		/*
		* @param value - a point whose Signal returned S_OK.
		* @param slot - the frame slot, for the diagnostic.
		* @brief Waits for this point at most once, and only when completion could still be ahead. A wait that runs out proves
		* nothing. Without proof the latch closes.
		*/
		bool prove(ID3D12Fence* fence, UINT64 value, s_fence_event& event, const char* what, uint32_t slot = UINT32_MAX) noexcept;

		// whether the gpu is done with a frame slot. one that was never issued is
		bool prove_slot(s_frame_resource& fr) noexcept;

		// before an issue: UINT64_MAX means removal and a wrapped counter would prove work that is still queued.
		// issues are those still to be counted before next_value is offered to Signal
		bool counters_left(UINT64 next_value, const char* what, UINT64 issues = 0) noexcept;

		void count_issue() noexcept;
		UINT64 next_upload_value() const noexcept { return (std::max)(upload_fence_value, m_upload_reserved) + 1; }
		bool signal_upload(const char* what, HRESULT* error = nullptr); // error: why it failed, also if the latch keeps an earlier one

		bool resource_failed(HRESULT hr, const char* what);

		// contained contexts only, once nothing reads the texture any more
		void release_texture(size_t slot) noexcept;

		// executes the recorded copy and waits for it. an issued copy that fails keeps its pair pinned in a contained context
		bool submit_copy(const ComPtr<ID3D12Resource>& destination, const ComPtr<ID3D12Resource>& staging);

		// 0 when nothing is accounted
		UINT64 resource_size(const D3D12_RESOURCE_DESC& desc) const;
		UINT64 swapchain_size(UINT buffer_width, UINT buffer_height) const;
		void charge_descriptors(D3D12_DESCRIPTOR_HEAP_TYPE type, UINT count);

		// setup only: throws if a limit refuses what it creates next
		void require_room(UINT64 bytes);

		s_gpu_sample* m_recording_sample = nullptr;

		void begin_gpu_sample(s_frame_resource& fr, s_frame_stats& stats) noexcept;
		void discard_gpu_samples(s_frame_stats& stats) noexcept;
		void release_gpu_samples() noexcept;
	};
}
