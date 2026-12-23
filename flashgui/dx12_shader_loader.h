#pragma once
#include <wrl.h>
#include <d3d12.h>
#include <string>
#include <vector>
#include <iostream>
#include <stdexcept>
#include <d3dcompiler.h> // For D3DCreateBlob declaration

#include "shaders/quad_ps.h"
#include "shaders/quad_vs.h"

using Microsoft::WRL::ComPtr;

namespace fgui {
	// a creation of the pipeline failed. its setup throws, the frame path reports HRESULTs
	struct s_dx12_failure : std::runtime_error {
		s_dx12_failure(HRESULT hr, const std::string& message) : std::runtime_error(message), m_error(hr) {}

		HRESULT m_error;
	};

	// a memory limit refused a hosted setup
	struct s_dx12_refusal : std::runtime_error {
		using std::runtime_error::runtime_error;
	};

	class c_shader_loader {
	public:
		c_shader_loader() = default;

		void initialize() {
			// load VS bytecode
			throw_if_failed(D3DCreateBlob(g_quad_vs_length, &m_vs_blob));
			memcpy(m_vs_blob->GetBufferPointer(), &g_quad_vs, g_quad_vs_length);

			// load PS bytecode
			throw_if_failed(D3DCreateBlob(g_quad_ps_length, &m_ps_blob));
			memcpy(m_ps_blob->GetBufferPointer(), &g_quad_ps, g_quad_ps_length);

			std::cout << "[Shader Loader] Bytecode loaded: VS=" << g_quad_vs_length
				<< "B PS=" << g_quad_ps_length << "B\n";
		}

		D3D12_SHADER_BYTECODE get_vs() const {
			return { m_vs_blob->GetBufferPointer(), m_vs_blob->GetBufferSize() };
		}

		ComPtr<ID3DBlob> get_vs_blob() const {
			return m_vs_blob;
		}

		ComPtr<ID3DBlob> get_ps_blob() const {
			return m_ps_blob;
		}

		D3D12_SHADER_BYTECODE get_ps() const {
			return { m_ps_blob->GetBufferPointer(), m_ps_blob->GetBufferSize() };
		}

	private:

		inline void throw_if_failed(HRESULT hr) {
			if (FAILED(hr)) {
				char buf[128];
				sprintf_s(buf, "Failed to create a shader blob, HRESULT: 0x%08X", static_cast<unsigned>(hr));
				throw s_dx12_failure(hr, buf);
			}
		}

		ComPtr<ID3DBlob> m_vs_blob, m_ps_blob;
	};
}