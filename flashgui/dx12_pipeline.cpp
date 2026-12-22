#include "pch.h"
#include "dx12_pipeline.h"
#include "dx12_pso_builder.h"

using namespace fgui;

ComPtr<ID3D12PipelineState> fgui::create_quad_pipeline(ID3D12Device* device, ID3D12RootSignature* root_signature, const c_shader_loader& shaders,
	DXGI_FORMAT format, const DXGI_SAMPLE_DESC& samples) {
	std::vector<D3D12_INPUT_ELEMENT_DESC> input_layout = {
		{ "POSITION",   0, DXGI_FORMAT_R32G32_FLOAT,    0, 0,  D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,   0 },
		{ "TEXCOORD",   1, DXGI_FORMAT_R32G32_FLOAT,    1, 0,  D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, 1 },
		{ "TEXCOORD",   2, DXGI_FORMAT_R32G32_FLOAT,    1, 8,  D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, 1 },
		{ "TEXCOORD",   3, DXGI_FORMAT_R32_FLOAT,       1, 16, D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, 1 },
		{ "TEXCOORD",   4, DXGI_FORMAT_R32_FLOAT,       1, 20, D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, 1 },
		{ "TEXCOORD",   5, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 24, D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, 1 },
		{ "TEXCOORD",   6, DXGI_FORMAT_R32_UINT,        1, 40, D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, 1 },
		{ "TEXCOORD",   7, DXGI_FORMAT_R32G32B32A32_FLOAT,    1, 44, D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, 1 },
		{ "TEXCOORD",   8, DXGI_FORMAT_R32G32B32A32_FLOAT,    1, 60, D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, 1 }
	};

	static_assert(offsetof(s_shape_instance, uv) == 44 && offsetof(s_shape_instance, params) == 60 && sizeof(s_shape_instance) == 76,
		"input layout offsets have to follow s_shape_instance");

	return c_pso_builder(device)
		.set_root_signature(root_signature)
		.set_vertex_shader(shaders.get_vs_blob())
		.set_pixel_shader(shaders.get_ps_blob())
		.set_input_layout(input_layout)
		.set_rtv_format(0, format)
		.disable_depth()
		.set_cull_none() // a mirrored image (one negative size) flips the winding, c_renderer normalises the sdf shapes' boxes
		.enable_alpha_blending(true) // <- enable premultiplied blending
		.set_primitive_topology(D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE)
		.set_dsv_format(DXGI_FORMAT_UNKNOWN)
		.set_num_render_targets(1)
		.set_sample_desc(samples)
		.allow_empty_input_layout(true) // tolerate missing input layout in certain environments
		.build();
}
