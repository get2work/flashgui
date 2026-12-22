#pragma once
#include <array>
#include <Windows.h>
#include <d3d11.h>
#include <stdexcept>
#include <wrl/client.h>

#include "frame_stats.h"
#include "include/flashgui/draw_list.h"
#include "include/flashgui/handles.h"

namespace fgui {

	struct s_dx11_failure : std::runtime_error {
		s_dx11_failure(HRESULT hr, const std::string& message) : std::runtime_error(message), m_error(hr) {}

		HRESULT m_error;
	};

	// what drawing needs apart from who owns the target and the context. create_pipeline throws, the rest returns failures
	class c_dx11_pipeline {
	protected:
		template <typename t>
		using ComPtr = Microsoft::WRL::ComPtr<t>;

		c_dx11_pipeline() = default;
		~c_dx11_pipeline() = default;

		static void throw_on_failure(HRESULT hr, const char* what);
		void create_pipeline();
		void release_pipeline(); // everything but the device
		HRESULT upload_texture(texture_handle slot, UINT width, UINT height, const uint8_t* rgba_pixels);
		HRESULT upload_buffer(ID3D11DeviceContext* context, ID3D11Buffer* buffer, const void* data, size_t bytes);
		HRESULT upload_projection(ID3D11DeviceContext* context, UINT width, UINT height);
		void bind(ID3D11DeviceContext* context, ID3D11RenderTargetView* target, UINT width, UINT height, s_frame_stats* stats);
		HRESULT reserve_instances(size_t bytes, s_frame_stats* stats);
		void replay(ID3D11DeviceContext* context, const s_draw_list& list, UINT width, UINT height, s_frame_stats* stats);

		ComPtr<ID3D11Device> m_device;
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
	};
}
