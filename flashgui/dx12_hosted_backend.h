#pragma once
#include <optional>

#include "dx12_hosted_inventory.h"
#include "dx12_shader_loader.h"
#include "hosted_backend.h"
#include "include/flashgui_dx12.h"

namespace fgui {
	struct s_dx12_draw_upload;

	// records into the host's lists and submits, signals, waits for and closes nothing. what a list refers to stays until the
	// host's report or its fence says that the list is done, also past this object: see s_custody_entry
	class c_dx12_hosted_backend : public c_hosted_backend, private s_hosted_inventory {
	public:
		explicit c_dx12_hosted_backend(const s_context_config& config = {}) noexcept : m_config(config) {}
		c_dx12_hosted_backend(const c_dx12_hosted_backend&) = delete;
		c_dx12_hosted_backend& operator=(const c_dx12_hosted_backend&) = delete;
		~c_dx12_hosted_backend() override { shutdown(); }

		/*
		* @brief Retains the device and creates everything that ordinary frames need. Throws if a creation fails.
		* @return ok, or why the device or the configuration cannot be used. Destroy the object then.
		*/
		s_hosted_result initialize(const s_hosted_dx12_config& config);

		/*
		* @param frame - its list is borrowed until the frame ends.
		* @brief Checks everything but the zero size and takes a frame slot. If ok, the next begin_frame opens this frame.
		* Throws if the pipeline of a new format cannot be created, call disarm then.
		*/
		s_hosted_result arm(const s_hosted_dx12_frame& frame);

		// begin failed before it reached the backend, no report is owed
		void disarm() noexcept;

		// frees every slot whose fence point has passed. never waits
		void collect() noexcept;

		/*
		* @param producer - null unless this frame has begun a managed target.
		* @brief Copies what this frame needs so far. A required managed input failure holds until end or abandonment.
		*/
		s_hosted_result record_uploads(ID3D12GraphicsCommandList* list, const s_draw_list& root, const s_draw_list* producer) noexcept;

		s_hosted_result report_submitted(c_hosted_ticket ticket, ID3D12Fence* fence, UINT64 value) noexcept;
		s_hosted_result report_completed(c_hosted_ticket ticket) noexcept override;
		s_hosted_result report_discarded(c_hosted_ticket ticket) noexcept override;
		s_hosted_result report_idle() noexcept override;
		s_hosted_result check_shutdown() noexcept override;

		s_hosted_info info() const noexcept override;
		s_context_status status() const noexcept override;
		bool upload_pending(texture_handle texture) const noexcept override { return m_uploads.pending(texture); }

		// without arm the frame is skipped
		void begin_frame() override;
		void submit(const s_draw_list& list) override;
		texture_handle create_target(uint32_t width, uint32_t height) override;
		bool accepts_target() const noexcept override { return m_recording && !m_native_pass && !m_produced && !is_device_lost(); }
		void submit_target(texture_handle target, const s_draw_list& producer, const s_draw_list& root) override;
		void end_frame() override;
		void abandon_frame() override;
		texture_handle create_texture(uint32_t width, uint32_t height, const uint8_t* rgba_pixels) override;
		void destroy_texture(texture_handle texture) override;
		uint32_t texture_free_count() const override { return m_freed_textures + retries(); }
		void shutdown() override;
		bool process_exiting() const noexcept override { return m_custody && m_custody->exiting(); }

	private:
		enum class support : uint8_t { unknown, yes, no };
		static constexpr uint32_t region_size = c_hosted_uploads::capacity;
		static constexpr UINT transparent_texture = 1;

		struct s_pass {
			ID3D12PipelineState* m_pipeline = nullptr;
			D3D12_CPU_DESCRIPTOR_HANDLE m_target{};
			UINT m_width = 0;
			UINT m_height = 0;
		};

		// textures that the open frame copies next, their destinations exist
		struct s_copies {
			UINT m_count = 0;
			texture_handle m_textures[texture_capacity];
		};

		int32_t removed_reason() const noexcept override { return m_device->GetDeviceRemovedReason(); }
		bool failed(HRESULT hr, const char* what) noexcept;
		void fail_frame(HRESULT hr) noexcept;
		void close_frame() noexcept;

		// the table's cell for a format and sample count that the device can render to, nullptr otherwise
		ComPtr<ID3D12PipelineState>* find_pipeline(DXGI_FORMAT format, UINT samples) noexcept;
		void create_pipeline(ComPtr<ID3D12PipelineState>& pipeline, DXGI_FORMAT format, UINT samples);

		// setup only: throws s_dx12_refusal if a limit refuses what it creates next
		void require_room(UINT64 bytes);

		UINT64 resource_size(const D3D12_RESOURCE_DESC& desc) const noexcept;
		HRESULT create_resource(D3D12_HEAP_TYPE type, const D3D12_RESOURCE_DESC& desc, D3D12_RESOURCE_STATES state, ComPtr<ID3D12Resource>& resource) noexcept;
		void release_resource(ComPtr<ID3D12Resource>& resource) noexcept;
		HRESULT create_instances(s_instance_heap& heap, size_t size) noexcept;
		void describe(UINT index, ID3D12Resource* resource) noexcept; // nullptr samples as transparent black

		hosted_status check_list(ID3D12GraphicsCommandList* list) const noexcept;
		hosted_status check_report(c_hosted_ticket ticket) noexcept;
		s_hosted_result apply(const c_hosted_frames::s_change& change) noexcept;
		void resolve(uint32_t slot) noexcept;
		uint32_t free_texture() noexcept;
		texture_handle add_texture(uint32_t width, uint32_t height, const uint8_t* rgba_pixels);
		void release_texture(uint32_t texture, uint32_t slot, const c_hosted_uploads::s_released& released) noexcept;
		void log_unreported() noexcept;

		HRESULT reserve_instances(size_t bytes, s_frame_stats* stats) noexcept;
		HRESULT prepare_copies(const s_draw_list& draws, s_copies& copies, const s_draw_list* producer = nullptr) noexcept;
		void cancel_copies(const s_copies& copies) noexcept;
		void record_copies(ID3D12GraphicsCommandList* list, const s_copies& copies) noexcept;
		void record_draws(const s_pass& pass, const s_dx12_draw_upload& upload, s_frame_stats* stats) noexcept;

		const s_context_config m_config;
		s_custody_entry* m_custody = nullptr; // from the end of initialize until shutdown
		std::optional<c_hosted_frames> m_frames;
		c_hosted_uploads m_uploads;
		c_shader_loader m_shaders;
		std::array<std::array<support, 4>, 3> m_support{}; // as m_pipelines
		DXGI_FORMAT m_format = DXGI_FORMAT_UNKNOWN; // of the config
		UINT m_sample_count = 1;
		UINT m_descriptor_size = 0;
		UINT m_rtv_size = 0;
		UINT64 m_rtv_bytes = 0;
		uint32_t m_freed_textures = 0;
		bool m_unreported_logged = false;

		// the armed or open frame
		uint32_t m_slot = 0;
		c_hosted_ticket m_ticket;
		ID3D12GraphicsCommandList* m_list = nullptr;
		s_pass m_root; // frozen from begin to end, unlike the reported size
		bool m_native_pass = false;
		texture_handle m_produced = 0;
	};
}
