#pragma once
#include <d3d12.h>
#include <dxgi1_6.h>

#include "flashgui.h"

namespace fgui {

	/*
	* @param buffer_count - frame resource count hint, the real one is read from the swapchain description.
	* @param swapchain - existing IDXGISwapChain3 owned by the caller, required.
	* @param cmd_queue - command queue the swapchain was created with, required in practice: nullptr only tries
	* swapchain->GetDevice(IID_PPV_ARGS(&queue)), which returns E_NOINTERFACE on current windows, and initialization fails.
	* @param in_hwnd - window the swapchain renders into, nullptr to take it from the swapchain.
	* @brief External mode: renders into a swapchain the caller owns, no window and no swapchain are created. Neither the
	* swapchain nor its back buffers are referenced between frames, a resize, format or buffer count change is picked up
	* by the next begin_frame. A new swapchain needs a shutdown (c_win32_input::capture_input(false),
	* wait_for_gpu, render and window reset) and initialize again, nothing of flashgui may be called between the host destroying the old one and that.
	* @return true on success or if D3D12 is already active, false otherwise.
	*/
	bool initialize(UINT buffer_count, IDXGISwapChain3* swapchain, ID3D12CommandQueue* cmd_queue = nullptr, HWND in_hwnd = nullptr);
}
