#pragma once

#include <atomic>

#include "pch.h"
#include "discovery.h"

namespace hooks {
	extern s_hook_data hookinfo;

	// original functions
	extern fn_present o_present;
	extern fn_resize_buffers o_resize_buffers;

	// hooked calls currently executing, the unload waits for 0 before anything is freed
	extern std::atomic<int> active_calls;

	// set before the hooks are disabled, the hooks then only forward to the originals
	extern std::atomic<bool> unloading;

	extern HRESULT __fastcall present(IDXGISwapChain3* p_this, UINT sync_interval, UINT flags);
	extern HRESULT __fastcall resize_buffers(IDXGISwapChain3* p_this, UINT buffer_count, UINT width, UINT height, DXGI_FORMAT new_format, UINT swapchain_flags);

	// releases the window subclass, waits for the gpu and destroys the renderer, only once no hooked call is executing.
	// false when a host window may still call the library's window procedure, the module must then stay loaded
	bool shutdown_renderer();
}
