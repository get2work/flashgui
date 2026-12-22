#pragma once
#include <wrl.h>
#include <d3d12.h>
#include <string>
#include <vector>
#include <iostream>
#include <stdexcept>
#include <directx/d3dx12.h>

#include "dx12_shader_loader.h"

using Microsoft::WRL::ComPtr;

namespace fgui {
	// Root signature builder that serializes to D3D_ROOT_SIGNATURE_VERSION_1 for maximum compatibility
	class c_root_sig_builder {
	public:
		explicit c_root_sig_builder(ComPtr<ID3D12Device> device) : m_device(device) {
			if (!m_device) {
				throw std::runtime_error("c_root_sig_builder: device is null");
			}
		}

		// b0 = 16 constants (projection), t0 = one srv table (one texture per draw), s0 = point clamp, s1 = linear clamp
		ComPtr<ID3D12RootSignature> build_safe() {
			if (!m_device) {
				throw std::runtime_error("Invalid D3D12 device");
			}

			// a single descriptor, the table start is the bound slot and the heap ends after the last one
			D3D12_DESCRIPTOR_RANGE srv_range{};
			srv_range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
			srv_range.NumDescriptors = 1;
			srv_range.BaseShaderRegister = 0; // t0
			srv_range.RegisterSpace = 0;
			srv_range.OffsetInDescriptorsFromTableStart = 0;

			D3D12_ROOT_PARAMETER params[2] = {};

			params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
			params[0].Constants.ShaderRegister = 0; // b0
			params[0].Constants.RegisterSpace = 0;
			params[0].Constants.Num32BitValues = 16;
			params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

			params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
			params[1].DescriptorTable.NumDescriptorRanges = 1;
			params[1].DescriptorTable.pDescriptorRanges = &srv_range;
			params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

			D3D12_STATIC_SAMPLER_DESC samplers[2] = {};

			samplers[0].Filter = D3D12_FILTER_MIN_MAG_MIP_POINT; // glyphs
			samplers[0].AddressU = samplers[0].AddressV = samplers[0].AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
			samplers[0].ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
			samplers[0].MaxLOD = D3D12_FLOAT32_MAX;
			samplers[0].ShaderRegister = 0; // s0
			samplers[0].RegisterSpace = 0;
			samplers[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

			samplers[1] = samplers[0];
			samplers[1].Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR; // scaled images
			samplers[1].ShaderRegister = 1; // s1

			D3D12_ROOT_SIGNATURE_DESC desc{};
			desc.NumParameters = 2;
			desc.pParameters = params;
			desc.NumStaticSamplers = 2;
			desc.pStaticSamplers = samplers;
			desc.Flags =
				D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT |
				D3D12_ROOT_SIGNATURE_FLAG_DENY_HULL_SHADER_ROOT_ACCESS |
				D3D12_ROOT_SIGNATURE_FLAG_DENY_DOMAIN_SHADER_ROOT_ACCESS |
				D3D12_ROOT_SIGNATURE_FLAG_DENY_GEOMETRY_SHADER_ROOT_ACCESS;

			ComPtr<ID3DBlob> sig;
			ComPtr<ID3DBlob> error;
			HRESULT hr = D3D12SerializeRootSignature(
				&desc,
				D3D_ROOT_SIGNATURE_VERSION_1,
				&sig,
				&error
			);
			if (FAILED(hr)) {
				if (error) {
					OutputDebugStringA((char*)error->GetBufferPointer());
				}
				throw s_dx12_failure(hr, "D3D12SerializeRootSignature(build_safe) failed");
			}

			ComPtr<ID3D12RootSignature> root_signature;
			hr = m_device->CreateRootSignature(
				0,
				sig->GetBufferPointer(),
				sig->GetBufferSize(),
				IID_PPV_ARGS(&root_signature)
			);
			if (FAILED(hr)) {
				std::string msg = "[flashgui] CreateRootSignature(build_safe) failed, HRESULT: " + std::to_string(hr) + "\n";
				OutputDebugStringA(msg.c_str());
				throw s_dx12_failure(hr, "CreateRootSignature(build_safe) failed");
			}

			return root_signature;
		}

	private:
		ComPtr<ID3D12Device> m_device;
	};
}
