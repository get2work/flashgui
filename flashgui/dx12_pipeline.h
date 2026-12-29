#pragma once
#include <d3d12.h>
#include <algorithm>
#include <cstdint>
#include <wrl/client.h>

#include "dx12_frame_resource.h"
#include "dx12_shader_loader.h"
#include "frame_stats.h"
#include "include/flashgui/draw_list.h"

using Microsoft::WRL::ComPtr;

// what drawing needs apart from who owns the target, the list and its submission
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

	struct s_quad_geometry {
		D3D12_VERTEX_BUFFER_VIEW m_vertices;
		D3D12_INDEX_BUFFER_VIEW m_indices;
		ID3D12DescriptorHeap* m_textures; // the caller has bound it
		UINT m_descriptor_size;
	};

	struct s_dx12_draw_upload {
		static constexpr size_t alignment = 16;
		const s_draw_list& m_draws;
		size_t m_count;
		size_t m_bytes;
		D3D12_VERTEX_BUFFER_VIEW m_instances{};
		D3D12_VERTEX_BUFFER_VIEW m_vertices{};
		D3D12_INDEX_BUFFER_VIEW m_indices{};

		explicit s_dx12_draw_upload(const s_draw_list& draws) noexcept
			: m_draws(draws), m_count(draws.instances.size()), m_bytes(draws.upload_bytes()) {
			if (m_bytes == SIZE_MAX)
				truncate(UINT32_MAX);
		}

		// only a plain instance stream has a drawable prefix
		void truncate(size_t capacity) noexcept {
			const bool plain = m_draws.vertices.empty() && m_draws.indices.empty();
			m_count = plain ? (std::min)(m_count, capacity / sizeof(s_shape_instance)) : 0;
			m_bytes = m_count * sizeof(s_shape_instance);
		}

		bool push(s_instance_heap& heap, s_frame_stats* stats) noexcept {
			if (!m_count)
				return false;

			const size_t bytes = m_count * sizeof(s_shape_instance);
			const auto base = heap.push_bytes(m_draws.instances.data(), bytes, alignment);
			if (!base)
				return false;
			m_instances = { base, static_cast<UINT>(bytes), sizeof(s_shape_instance) };

			if (m_bytes > bytes) {
				static_assert(sizeof(s_pointf) == sizeof(quad_vertices[0]));
				const size_t vertices = m_draws.vertices.size() * sizeof(s_pointf);
				const size_t indices = m_draws.indices.size() * sizeof(uint32_t);
				m_vertices = { base + m_draws.vertex_offset(), static_cast<UINT>(vertices), sizeof(s_pointf) };
				m_indices = { base + m_draws.index_offset(), static_cast<UINT>(indices), DXGI_FORMAT_R32_UINT };
				if (vertices && heap.push_bytes(m_draws.vertices.data(), vertices, 4) != m_vertices.BufferLocation)
					return false;
				if (indices && heap.push_bytes(m_draws.indices.data(), indices, 4) != m_indices.BufferLocation)
					return false;
			}
			if (stats)
				stats->m_upload_bytes += m_bytes;
			return true;
		}
	};

	// throws. the root signature is the one of c_root_sig_builder
	ComPtr<ID3D12PipelineState> create_quad_pipeline(ID3D12Device* device, ID3D12RootSignature* root_signature, const c_shader_loader& shaders,
		DXGI_FORMAT format, const DXGI_SAMPLE_DESC& samples);

	/*
	* @param upload - the uploaded ranges of this frame.
	* @param pick_texture - UINT(texture_handle), the descriptor to bind for a command's texture. Asked once per command that draws.
	* @param stats - optional.
	* @brief Replays the commands in order. The caller has bound target, pipeline, root signature, projection, heap and viewport.
	*/
	template <typename fn>
	void replay_draw_list(ID3D12GraphicsCommandList* list, const s_quad_geometry& geometry, const s_dx12_draw_upload& upload,
		fn&& pick_texture, s_frame_stats* stats) {
		list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

		bool first = true;
		bool bound_indexed = false;
		UINT bound_texture = 0;
		s_rect bound_scissor;

		const auto& draws = upload.m_draws;
		const size_t instance_count = upload.m_count;
		for (const s_draw_cmd& draw : draws.cmds) {
			if (draw.instance_count == 0)
				continue;

			// instances dropped because the heap could not grow
			if (draw.first_instance >= instance_count)
				continue;

			if (!draws.valid_indices(draw))
				continue;

			const UINT draw_count = static_cast<UINT>((std::min)(size_t(draw.instance_count), instance_count - draw.first_instance));
			const bool indexed = draw.index_count != 0;
			if (first || indexed != bound_indexed) {
				const D3D12_VERTEX_BUFFER_VIEW views[] = { indexed ? upload.m_vertices : geometry.m_vertices, upload.m_instances };
				list->IASetIndexBuffer(indexed ? &upload.m_indices : &geometry.m_indices);
				list->IASetVertexBuffers(0, first ? 2 : 1, views);
				bound_indexed = indexed;
			}

			const UINT texture = pick_texture(draw.texture);
			if (first || texture != bound_texture) {
				D3D12_GPU_DESCRIPTOR_HANDLE srv = geometry.m_textures->GetGPUDescriptorHandleForHeapStart();
				srv.ptr += UINT64(texture) * geometry.m_descriptor_size;
				list->SetGraphicsRootDescriptorTable(1, srv);
				if (stats)
					++stats->m_texture_binds;
				bound_texture = texture;
			}

			if (first || draw.scissor != bound_scissor) {
				const D3D12_RECT rect = { draw.scissor.left, draw.scissor.top, draw.scissor.right, draw.scissor.bottom };
				list->RSSetScissorRects(1, &rect);
				if (stats)
					++stats->m_scissor_sets;
				bound_scissor = draw.scissor;
			}

			first = false;
			list->DrawIndexedInstanced(indexed ? draw.index_count : 6, draw_count, draw.first_index, 0, draw.first_instance);
			if (stats) {
				++stats->m_draw_calls;
				stats->m_drawn_instances += draw_count;
			}
		}
	}
}
