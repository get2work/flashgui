#pragma once
#include <dxgi.h>

#include "flashgui.h"

namespace fgui {
	/*
	* @brief Standalone D3D11 mode: creates the library's own window, device and swapchain.
	* @return true on success or if D3D11 is already active, false otherwise.
	*/
	bool initialize_dx11(UINT buffer_count = 4);

	/*
	* @param hwnd - a valid window the caller owns. flashgui does not destroy it.
	* @param buffer_count - swapchain buffer count.
	* @param per_pixel_alpha - use a premultiplied composition swapchain instead of a plain HWND swapchain.
	* @brief Creates a D3D11 device and swapchain for the caller's window.
	* @return true on success or if D3D11 is already active, false otherwise.
	*/
	bool initialize_dx11(HWND hwnd, UINT buffer_count = 4, bool per_pixel_alpha = false);

	/*
	* @param buffer_count - the external swapchain's actual buffer count takes precedence.
	* @param swapchain - existing D3D11 swapchain, kept alive by the caller until flashgui shuts down.
	* @param hwnd - window the swapchain renders into; required if the swapchain has no HWND of its own.
	* @brief Renders into the caller's swapchain without clearing or presenting it. No command queue is needed.
	* The D3D11 device must support deferred contexts (do not use D3D11_CREATE_DEVICE_SINGLETHREADED).
	* The caller must serialize immediate-context access, including flashgui's use of that context.
	* @return true on success or if D3D11 is already active, false otherwise. Does not rebind an active renderer.
	*/
	bool initialize_dx11(UINT buffer_count, IDXGISwapChain* swapchain, HWND hwnd = nullptr);
}
