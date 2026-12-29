#pragma once
#include <array>
#include <type_traits>
#include <vector>

#include "dx12_custody.h"
#include "hosted_uploads.h"

namespace fgui {

	// every object a host's lists may still use for one context. the fences are the host's, and nothing here submits, signals
	// or waits. move-only, nothing the gpu reads depends on its address
	struct s_hosted_inventory : s_byte_account {
		ComPtr<ID3D12Device> m_device; // the host's

		ComPtr<ID3D12RootSignature> m_root_signature;
		std::array<std::array<ComPtr<ID3D12PipelineState>, 4>, 3> m_pipelines; // per format and sample count, kept until shutdown
		ComPtr<ID3D12Resource> m_quad; // vertices, then indices. an upload heap, so that setup has nothing to copy

		// shader visible, c_hosted_uploads::capacity entries per region. region 0 is for resident textures by texture_handle,
		// region n + 1 for the own copies of the frame in slot n, written only while that one is recording
		ComPtr<ID3D12DescriptorHeap> m_descriptors;

		struct s_texture {
			ComPtr<ID3D12Resource> m_resource; // the resident one, before that the destination for the first copy
			ComPtr<ID3D12Resource> m_staging;
			D3D12_PLACED_SUBRESOURCE_FOOTPRINT m_layout{};

			// managed targets only, released with the resident slot
			ComPtr<ID3D12DescriptorHeap> m_rtv;
			UINT64 m_target_bytes = 0;
			UINT m_width = 0;
			UINT m_height = 0;
		};
		std::vector<s_texture> m_textures;

		struct s_slot {
			s_instance_heap m_instances;
			std::vector<ComPtr<ID3D12Resource>> m_copies; // by texture_handle, its own destinations
			ComPtr<ID3D12Fence> m_fence; // with a point only
			UINT64 m_value = 0;
		};
		std::vector<s_slot> m_slots;

		s_hosted_inventory() = default;
		s_hosted_inventory(s_hosted_inventory&&) = default;
		s_hosted_inventory& operator=(s_hosted_inventory&&) = default;

		uint32_t m_listed = 0; // slots that a host list refers to and nothing has resolved

		// drops the slots whose point has passed. true once none is left. one without a point stays, nobody can report it any more
		bool settle() noexcept;

		uint32_t resource_count() const noexcept; // buffers and textures

		void release_all() noexcept;
	};

	static_assert(!std::is_copy_constructible_v<s_hosted_inventory> && std::is_nothrow_move_assignable_v<s_hosted_inventory>);
}
