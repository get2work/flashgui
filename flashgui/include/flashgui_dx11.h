#pragma once
#include <dxgi.h>

#include "flashgui.h"
#include "flashgui/hosted.h"

struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11ShaderResourceView;
struct ID3D11RenderTargetView;

namespace fgui {
	/*
	* @brief Standalone D3D11 mode: creates the library's own window, device and swapchain.
	* @return true on success or if D3D11 is already active, false otherwise.
	*/
	bool initialize_dx11(UINT buffer_count = 4);
	bool initialize_dx11(c_context& context, UINT buffer_count = 4);

	/*
	* @brief Standalone D3D11 mode with a window of your choice, see initialize(const s_window_desc&, UINT).
	*/
	bool initialize_dx11(const s_window_desc& desc, UINT buffer_count = 4);
	bool initialize_dx11(c_context& context, const s_window_desc& desc, UINT buffer_count = 4);

	/*
	* @param hwnd - a valid window the caller owns. flashgui does not destroy it.
	* @param buffer_count - swapchain buffer count.
	* @param per_pixel_alpha - use a premultiplied composition swapchain instead of a plain HWND swapchain.
	* @brief Creates a D3D11 device and swapchain for the caller's window.
	* @return true on success or if D3D11 is already active, false otherwise.
	*/
	bool initialize_dx11(HWND hwnd, UINT buffer_count = 4, bool per_pixel_alpha = false);
	bool initialize_dx11(c_context& context, HWND hwnd, UINT buffer_count = 4, bool per_pixel_alpha = false);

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
	bool initialize_dx11(c_context& context, UINT buffer_count, IDXGISwapChain* swapchain, HWND hwnd = nullptr);

	/*
	* @param renderer - standalone D3D11 renderer, on its render thread between frames.
	* @brief Use its immediate context only before begin_frame. Unbind outputs and finish queries first.
	* FlashGUI does not preserve your pipeline state.
	* @return Borrowed device until loss or renderer shutdown. Do not release it. Null in other modes or during a frame.
	*/
	ID3D11Device* dx11_device(c_renderer& renderer) noexcept;

	/*
	* @param renderer - as for dx11_device.
	* @param view - same-device, single-sample Texture2D SRV, R8G8B8A8_UNORM with premultiplied alpha.
	* @brief Retains the view without copying. Finish writes before begin_frame, including any MSAA resolve.
	* @return A normal image for draw_image and unload_image, empty on invalid input, unavailable device or no free slot.
	*/
	image_handle import_dx11_image(c_renderer& renderer, ID3D11ShaderResourceView* view);

	struct s_hosted_dx11_config {
		ID3D11Device* m_device = nullptr;         // retained until shutdown
		ID3D11DeviceContext* m_context = nullptr; // its immediate context, retained until shutdown
	};

	struct s_hosted_dx11_frame {
		ID3D11RenderTargetView* m_target = nullptr; // borrowed until the frame ends. format and samples are read from it
		uint32_t m_width = 0;                       // 0 skips the frame
		uint32_t m_height = 0;
	};

	s_hosted_result initialize_hosted(c_context& context, const s_hosted_dx11_config& config) noexcept;

	/*
	* @brief Opens a frame, draw through context.get_renderer(). Binds nothing. No report is needed on D3D11.
	*/
	s_hosted_result begin_frame_hosted(c_context& context, const s_hosted_dx11_frame& frame) noexcept;
}
