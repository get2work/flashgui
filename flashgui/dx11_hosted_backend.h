#pragma once
#include <array>
#include <d3d11_1.h>

#include "dx11_pipeline.h"
#include "hosted_backend.h"
#include "include/flashgui_dx11.h"

namespace fgui {

	// everything a frame changes on the host's context. raw references in fixed arrays, valid from capture to restore only
	class c_dx11_saved_state {
	public:
		/*
		* @param ranged - the same context if its driver supports constant buffer ranges, otherwise nullptr.
		* @param target - the host's view.
		* @param uav_slots - 8, or 64 from feature level 11.1 on.
		* @param multiple_targets - also capture possible conflicts with a producer even if the host's view is already bound.
		*/
		void capture(ID3D11DeviceContext* context, ID3D11DeviceContext1* ranged, ID3D11RenderTargetView* target, UINT uav_slots, bool multiple_targets) noexcept;

		// d3d11 would null the conflicting views itself, but with debug layer warnings in every frame of the host
		void unbind_views(ID3D11DeviceContext* context) const noexcept;

		// binds everything again and drops the references
		void restore(ID3D11DeviceContext* context, ID3D11DeviceContext1* ranged) noexcept;

	private:
		template <typename t_shader>
		struct s_stage {
			t_shader* m_shader;
			ID3D11ClassInstance* m_instances[256];
			UINT m_count;
		};

		static constexpr UINT target_slots = D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT;
		static constexpr UINT max_uav_slots = D3D11_1_UAV_SLOT_COUNT;
		static constexpr UINT resource_slots = D3D11_COMMONSHADER_INPUT_RESOURCE_SLOT_COUNT;
		static constexpr UINT viewport_slots = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
		enum : size_t { vs, hs, ds, gs, ps, cs, stage_count };

		ID3D11RenderTargetView* m_targets[target_slots];
		ID3D11DepthStencilView* m_depth;
		ID3D11UnorderedAccessView* m_output_uavs[max_uav_slots];
		ID3D11BlendState* m_blend;
		float m_blend_factor[4];
		UINT m_sample_mask;
		ID3D11DepthStencilState* m_depth_stencil;
		UINT m_stencil_reference;

		ID3D11RasterizerState* m_rasterizer;
		D3D11_VIEWPORT m_viewports[viewport_slots];
		UINT m_viewport_count;
		D3D11_RECT m_scissors[viewport_slots];
		UINT m_scissor_count;

		ID3D11InputLayout* m_input_layout;
		D3D11_PRIMITIVE_TOPOLOGY m_topology;
		ID3D11Buffer* m_indices;
		DXGI_FORMAT m_index_format;
		UINT m_index_offset;
		ID3D11Buffer* m_vertices[2];
		UINT m_strides[2];
		UINT m_offsets[2];

		s_stage<ID3D11VertexShader> m_vs;
		s_stage<ID3D11HullShader> m_hs;
		s_stage<ID3D11DomainShader> m_ds;
		s_stage<ID3D11GeometryShader> m_gs;
		s_stage<ID3D11PixelShader> m_ps;
		ID3D11Buffer* m_constants;
		UINT m_first_constant;
		UINT m_constant_count;
		ID3D11SamplerState* m_samplers[2];

		ID3D11Predicate* m_predicate;
		BOOL m_predicate_value;

		bool m_multiple_targets;
		bool m_scanned; // captured every view that could conflict with an output
		// slots up to the last bound one, 0 for a stage that was not captured
		ID3D11ShaderResourceView* m_resources[stage_count][resource_slots];
		UINT m_resource_counts[stage_count];
		ID3D11UnorderedAccessView* m_compute_uavs[max_uav_slots];
		UINT m_output_uav_count;
		UINT m_compute_uav_count;
	};

	// draws on the host's immediate context during end_frame_hosted and leaves its state as it was. d3d11 keeps released
	// objects alive for queued work by itself, so nothing here waits, flushes or tracks frames
	class c_dx11_hosted_backend : public c_hosted_backend, private c_dx11_pipeline {
	public:
		c_dx11_hosted_backend() = default;
		c_dx11_hosted_backend(const c_dx11_hosted_backend&) = delete;
		c_dx11_hosted_backend& operator=(const c_dx11_hosted_backend&) = delete;
		~c_dx11_hosted_backend() override { shutdown(); }

		/*
		* @brief Retains both objects and creates the pipeline. Throws if a creation fails.
		* @return ok, or why they cannot be used. Nothing is retained then.
		*/
		s_hosted_result initialize(const s_hosted_dx11_config& config);

		/*
		* @param frame - its view is borrowed until the frame ends.
		* @brief Checks everything but the zero size. If ok, the next begin_frame opens this frame.
		*/
		s_hosted_result arm(const s_hosted_dx11_frame& frame) noexcept;

		// without arm the frame is skipped
		void begin_frame() override;
		void submit(const s_draw_list& list) override;
		texture_handle create_target(uint32_t width, uint32_t height) override;
		bool accepts_target() const noexcept override { return m_recording && !is_device_lost(); }
		void submit_target(texture_handle target, const s_draw_list& producer, const s_draw_list& root) override;
		void end_frame() override;
		void abandon_frame() override;
		texture_handle create_texture(uint32_t width, uint32_t height, const uint8_t* rgba_pixels) override;
		void destroy_texture(texture_handle texture) override;
		uint32_t texture_free_count() const override { return m_freed_textures; }
		void shutdown() override;

	private:
		enum class support : uint8_t { unknown, yes, no };

		struct s_managed_target {
			ComPtr<ID3D11RenderTargetView> m_view;
			UINT m_width = 0;
			UINT m_height = 0;
		};

		int32_t removed_reason() const noexcept override { return m_device->GetDeviceRemovedReason(); }
		bool failed(HRESULT hr, const char* what) noexcept;
		void fail_frame(HRESULT hr) noexcept;
		bool upload(s_pass_buffers& pass, const s_draw_list& list, UINT width, UINT height, uint64_t frame_count, s_frame_stats* stats) noexcept;
		void submit_passes(const s_draw_list& root, const s_draw_list* producer, texture_handle target);
		bool supports(DXGI_FORMAT format, UINT samples) noexcept;

		ComPtr<ID3D11DeviceContext> m_immediate;
		ComPtr<ID3D11DeviceContext1> m_ranged; // only if the driver supports constant buffer ranges
		ID3D11RenderTargetView* m_target = nullptr;
		UINT m_target_width = 0; // frozen from begin to end, unlike the reported size
		UINT m_target_height = 0;
		std::array<std::array<support, 4>, 3> m_support{}; // per format and sample count
		uint32_t m_freed_textures = 0;
		std::array<s_managed_target, first_texture_slot + texture_capacity> m_managed;
		s_pass_buffers m_producer;
		c_dx11_saved_state m_saved;
	};
}
