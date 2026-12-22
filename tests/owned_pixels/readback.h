#pragma once
#include "../gpu_fixture.h"
#include <d3d12sdklayers.h>

namespace fgui::tests {
	class c_readback {
	public:
		c_readback(gpu_api api, UINT buffers, bool composition);
		~c_readback();
		c_readback(const c_readback&) = delete;
		c_readback& operator=(const c_readback&) = delete;

		UINT samples() const { return m_samples; }
		bool has_dx12_layer() const { return m_dx12 != nullptr; }
		const pixels& frame() const { return m_frame; }
		void check_messages() const;

	private:
		friend void read_owned_dx11(IDXGISwapChain* swapchain);
		friend void read_owned_dx12(IDXGISwapChain* swapchain, ID3D12Device* device, ID3D12CommandQueue* queue);
		void prepare(IDXGISwapChain* swapchain, gpu_api api);
		bool copy_rows(const void* data, size_t pitch) noexcept;

		gpu_api m_api;
		UINT m_buffers;
		bool m_composition;
		UINT m_samples = 0;
		pixels m_frame;
		DXGI_SWAP_CHAIN_DESC1 m_desc{};
		ComPtr<IDXGIInfoQueue> m_dxgi;
		ComPtr<ID3D12InfoQueue> m_dx12;
	};
}
