// the C declarations name every vtable entry, so no index is written by hand
#define CINTERFACE
#include <Windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include "vtable.h"

#define SLOT(type, method) (offsetof(type##Vtbl, method) / sizeof(void*))

namespace fgui::tests::standalone {
	static_assert(SLOT(ID3D12Resource, QueryInterface) == 0 && SLOT(ID3D12Resource, AddRef) == 1 && SLOT(ID3D12Resource, Release) == 2);

	extern constexpr s_slots slots{
		SLOT(ID3D12DeviceChild, GetDevice),
		{ SLOT(ID3D12Device, CreateCommandQueue), SLOT(ID3D12Device, CreateCommandAllocator), SLOT(ID3D12Device, CreateCommandList),
			SLOT(ID3D12Device, CreateFence), SLOT(ID3D12Device, CreateCommittedResource), SLOT(ID3D12Device, CreateDescriptorHeap),
			SLOT(ID3D12Device, CreateRootSignature), SLOT(ID3D12Device, CreateGraphicsPipelineState),
			SLOT(ID3D12Device, CreateShaderResourceView), SLOT(ID3D12Device, CreateQueryHeap),
			SLOT(ID3D12Device, GetDeviceRemovedReason) },
		{ SLOT(ID3D12CommandQueue, ExecuteCommandLists), SLOT(ID3D12CommandQueue, Signal), SLOT(ID3D12CommandQueue, Wait) },
		SLOT(ID3D12CommandAllocator, Reset),
		{ SLOT(ID3D12GraphicsCommandList, Close), SLOT(ID3D12GraphicsCommandList, Reset), SLOT(ID3D12GraphicsCommandList, ResourceBarrier),
			SLOT(ID3D12GraphicsCommandList, CopyBufferRegion), SLOT(ID3D12GraphicsCommandList, CopyTextureRegion),
			SLOT(ID3D12GraphicsCommandList, SetPipelineState), SLOT(ID3D12GraphicsCommandList, SetGraphicsRootSignature),
			SLOT(ID3D12GraphicsCommandList, SetDescriptorHeaps), SLOT(ID3D12GraphicsCommandList, SetGraphicsRootDescriptorTable),
			SLOT(ID3D12GraphicsCommandList, IASetVertexBuffers), SLOT(ID3D12GraphicsCommandList, IASetIndexBuffer),
			SLOT(ID3D12GraphicsCommandList, DrawIndexedInstanced), SLOT(ID3D12GraphicsCommandList, EndQuery),
			SLOT(ID3D12GraphicsCommandList, ResolveQueryData) },
		{ SLOT(ID3D12Fence, GetCompletedValue), SLOT(ID3D12Fence, SetEventOnCompletion) },
		{ SLOT(ID3D12Resource, Map), SLOT(ID3D12Resource, Unmap) },
		{ SLOT(IDXGIFactory7, EnumAdapterByGpuPreference), SLOT(IDXGIFactory7, CreateSwapChainForHwnd) },
		{ SLOT(IDXGISwapChain3, Present), SLOT(IDXGISwapChain3, GetBuffer), SLOT(IDXGISwapChain3, ResizeBuffers),
			SLOT(IDXGISwapChain3, GetDesc1), SLOT(IDXGISwapChain3, GetCurrentBackBufferIndex) }
	};
}
