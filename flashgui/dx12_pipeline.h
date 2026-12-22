#pragma once
#include <d3d12.h>
#include <algorithm>
#include <cstdint>
#include <wrl/client.h>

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
		D3D12_VERTEX_BUFFER_VIEW m_vertices[2]; // the quad's corners, then the instances
		D3D12_INDEX_BUFFER_VIEW m_indices;
		ID3D12DescriptorHeap* m_textures; // the caller has bound it
		UINT m_descriptor_size;
	};

	// throws. the root signature is the one of c_root_sig_builder
	ComPtr<ID3D12PipelineState> create_quad_pipeline(ID3D12Device* device, ID3D12RootSignature* root_signature, const c_shader_loader& shaders,
		DXGI_FORMAT format, const DXGI_SAMPLE_DESC& samples);

	/*
	* @param instance_count - how many of the list's instances are in the buffer, the rest is not drawn.
	* @param pick_texture - UINT(texture_handle), the descriptor to bind for a command's texture. Asked once per command that draws.
	* @param stats - optional.
	* @brief Replays the commands in order. The caller has bound target, pipeline, root signature, projection, heap and viewport.
	*/
	template <typename fn>
	void replay_draw_list(ID3D12GraphicsCommandList* list, const s_quad_geometry& geometry, const s_draw_list& draws, size_t instance_count,
		fn&& pick_texture, s_frame_stats* stats) {
		list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		list->IASetIndexBuffer(&geometry.m_indices);
		list->IASetVertexBuffers(0, 2, geometry.m_vertices);

		// commands replay in submission order, the srv table and scissor are only set when they change
		bool first = true;
		UINT bound_texture = 0;
		s_rect bound_scissor;

		for (const s_draw_cmd& draw : draws.cmds) {
			if (draw.instance_count == 0)
				continue;

			// instances dropped because the heap could not grow
			if (draw.first_instance >= instance_count)
				continue;

			const UINT draw_count = static_cast<UINT>((std::min)(size_t(draw.instance_count), instance_count - draw.first_instance));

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
			list->DrawIndexedInstanced(6, draw_count, 0, 0, draw.first_instance);
			if (stats) {
				++stats->m_draw_calls;
				stats->m_drawn_instances += draw_count;
			}
		}
	}
}
