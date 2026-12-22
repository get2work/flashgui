#pragma once

#include "pch.h"

namespace hooks {
	using fn_present = HRESULT(WINAPI*)(IDXGISwapChain* p_this, UINT sync_interval, UINT flags);
	using fn_resize_buffers = HRESULT(WINAPI*)(IDXGISwapChain* p_this, UINT buffer_count, UINT width, UINT height, DXGI_FORMAT new_format, UINT swapchain_flags);

	using fn_execute_command_lists = void(WINAPI*)(ID3D12CommandQueue* p_this, UINT count, ID3D12CommandList* const* lists);

	struct s_hook_data {
		void* p_present = nullptr;
		void* p_resizebuffers = nullptr;
		void* p_execute_command_lists = nullptr;
		void* command_queue_vtable = nullptr;

		// slot index of the command queue inside the swapchain object, 0 = not found.
		// fallback only, IDXGISwapChain3::GetDevice is the supported way to get the queue.
		UINT command_queue_offset = 0;
	};

	/*
	* @param module_handle - handle of this module, owns the throwaway window class.
	* @brief Creates throwaway D3D12 objects to read the swapchain and command queue vtables.
	* @throws std::runtime_error if the d3d12 objects or the vtable cannot be obtained.
	*/
	s_hook_data get_info(HINSTANCE module_handle);
}
