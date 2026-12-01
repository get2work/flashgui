#pragma once

#include "pch.h"

namespace hooks {
	using fn_present = HRESULT(WINAPI*)(IDXGISwapChain* p_this, UINT sync_interval, UINT flags);
	using fn_resize_buffers = HRESULT(WINAPI*)(IDXGISwapChain* p_this, UINT buffer_count, UINT width, UINT height, DXGI_FORMAT new_format, UINT swapchain_flags);

	struct s_hook_data {
		void* p_present = nullptr;
		void* p_resizebuffers = nullptr;

		// slot index of the command queue inside the swapchain object, 0 = not found.
		// fallback only, IDXGISwapChain3::GetDevice is the supported way to get the queue.
		UINT command_queue_offset = 0;
	};

	/*
	* @param module_handle - handle of this module, owns the throwaway window class.
	* @brief Creates a throwaway device, queue, window and swapchain to read the IDXGISwapChain3 vtable. Wrap in try-catch to handle exceptions.
	* @throws std::runtime_error if the d3d12 objects or the vtable cannot be obtained.
	*/
	s_hook_data get_info(HINSTANCE module_handle);
}
