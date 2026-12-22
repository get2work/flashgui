#pragma once

#include <atomic>

#include "pch.h"
#include "discovery.h"

namespace hooks {
	extern s_hook_data hookinfo;

	// original functions
	extern fn_present o_present;
	extern fn_resize_buffers o_resize_buffers;
	extern fn_execute_command_lists o_execute_command_lists;

	// hooked calls currently executing, the unload waits for 0 before anything is freed
	extern std::atomic<int> active_calls;

	// stops drawing and lets D3D11 release its renderer on Present before the hooks are disabled
	extern std::atomic<bool> unloading;
	extern std::atomic<bool> dx11_active;

	extern HRESULT WINAPI present(IDXGISwapChain* p_this, UINT sync_interval, UINT flags);
	extern HRESULT WINAPI resize_buffers(IDXGISwapChain* p_this, UINT buffer_count, UINT width, UINT height, DXGI_FORMAT new_format, UINT swapchain_flags);

	// releases the subclass and renderer on the render thread or after the hooks drain.
	// false when a host window may still call the library's window procedure, the module must then stay loaded
	bool shutdown_renderer();

	void WINAPI execute_command_lists(ID3D12CommandQueue* p_this, UINT count, ID3D12CommandList* const* lists);
}
