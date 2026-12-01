#pragma once
#include "pch.h"

using Microsoft::WRL::ComPtr;

// way b: the device, queue and composition swapchain a user with a d3d12 renderer of their own already has. flashgui
// renders into it through the external initialize, this side clears, resizes and presents
class c_user_swapchain {
public:
	c_user_swapchain() = default;
	~c_user_swapchain();

	c_user_swapchain(const c_user_swapchain&) = delete;
	c_user_swapchain& operator=(const c_user_swapchain&) = delete;

	// throws std::runtime_error naming the step that failed
	void create(HWND hwnd, UINT buffer_count);

	// the user's own pass, here only a clear to transparent, flashgui draws on top of it
	void clear();

	// presents, then waits for the gpu so the clear's allocator is free again next frame; throws on failure
	void present();

	// no buffer may be referenced, fgui::release_swapchain_buffers first; throws on failure
	void resize(UINT width, UINT height);

	bool has_size(UINT width, UINT height) const;

	IDXGISwapChain3* get_swapchain() const { return m_swapchain.Get(); }
	ID3D12CommandQueue* get_queue() const { return m_queue.Get(); }
private:
	HRESULT wait_for_gpu();

	ComPtr<ID3D12Device> m_device;
	ComPtr<ID3D12CommandQueue> m_queue;
	ComPtr<IDXGISwapChain3> m_swapchain;

	ComPtr<IDCompositionDevice> m_dcomp_device;
	ComPtr<IDCompositionTarget> m_dcomp_target;
	ComPtr<IDCompositionVisual> m_dcomp_visual;

	ComPtr<ID3D12DescriptorHeap> m_rtv_heap; // one rtv, rewritten for the current back buffer
	ComPtr<ID3D12CommandAllocator> m_allocator;
	ComPtr<ID3D12GraphicsCommandList> m_list;
	ComPtr<ID3D12Fence> m_fence;
	UINT64 m_fence_value = 0;
	HANDLE m_fence_event = nullptr;
};
