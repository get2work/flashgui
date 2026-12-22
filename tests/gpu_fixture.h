#pragma once
#include <d3d11.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <dxgidebug.h>
#include <wrl/client.h>
#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace fgui::tests {
	using Microsoft::WRL::ComPtr;
	using rgba = std::array<uint8_t, 4>;
	using pixels = std::vector<rgba>;

	enum class gpu_api { dx11, dx12 };

	class c_gpu_fixture {
	public:
		explicit c_gpu_fixture(gpu_api api);
		~c_gpu_fixture();

		void attach();
		void detach();
		void clear() { prepare_frame(true); }
		void prepare_frame(bool clear_target);
		void present();
		pixels readback();
		void resize(UINT width, UINT height, UINT count, DXGI_FORMAT format);
		void blocked_resize();
		void finish();
		[[nodiscard]] bool finish_capture();

	private:
		void create(gpu_api api);
		void dump_failure() noexcept;
		void check_device();
		void create_dx11(IDXGIAdapter* adapter);
		void create_dx12(IDXGIAdapter* adapter);
		void check_state();
		void copy_dx11(pixels& out);
		void copy_dx12(pixels& out);
		void execute(ID3D12Resource* target, ID3D12Resource* destination = nullptr,
			D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout = {});
		void wait(const char* operation);
		void check_dxgi(bool blocked = false);

		std::unique_ptr<HWND__, decltype(&DestroyWindow)> m_hwnd{ nullptr, DestroyWindow };
		ComPtr<IDXGIInfoQueue> m_debug;
		ComPtr<ID3D11Device> m_dx11;
		ComPtr<ID3D11DeviceContext> m_context;
		ComPtr<ID3D11ShaderResourceView> m_view;
		ComPtr<ID3D12Device> m_dx12;
		ComPtr<ID3D12CommandQueue> m_queue;
		ComPtr<ID3D12DescriptorHeap> m_heap;
		ComPtr<ID3D12Fence> m_fence;
		UINT64 m_value = 0;
		ComPtr<IDXGISwapChain3> m_swapchain;
		DXGI_SWAP_CHAIN_DESC1 m_desc{};
		UINT m_present_count = 0;
		bool m_layer = false;
	};
}
