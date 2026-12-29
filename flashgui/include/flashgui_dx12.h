#pragma once
#include <d3d12.h>
#include <dxgi1_6.h>

#include "flashgui.h"
#include "flashgui/hosted.h"

namespace fgui {

	/*
	* @param buffer_count - frame resource count hint, the real one is read from the swapchain description.
	* @param swapchain - existing IDXGISwapChain3 owned by the caller, required.
	* @param cmd_queue - command queue the swapchain was created with, required: nullptr returns false.
	* @param in_hwnd - window the swapchain renders into, nullptr to take it from the swapchain. Supply it for
	* windowless chains: only the legacy overload falls back to a process search, ambiguous with multiple windows.
	* @brief External mode: renders into a swapchain the caller owns, no window and no swapchain are created. Neither the
	* swapchain nor its back buffers are referenced between frames, a resize, format or buffer count change is picked up
	* by the next begin_frame. A new swapchain needs a shutdown (c_win32_input::capture_input(false),
	* wait_for_gpu, context.shutdown() or render and window reset) and initialize again, nothing of flashgui may be called between the host destroying the old one and that.
	* @return true on success or if D3D12 is already active, false otherwise.
	*/
	bool initialize(UINT buffer_count, IDXGISwapChain3* swapchain, ID3D12CommandQueue* cmd_queue, HWND in_hwnd = nullptr);
	bool initialize(c_context& context, UINT buffer_count, IDXGISwapChain3* swapchain, ID3D12CommandQueue* cmd_queue, HWND in_hwnd = nullptr);

	struct s_hosted_dx12_config {
		ID3D12Device* m_device = nullptr;           // retained until shutdown
		uint32_t m_frame_count = 3;                 // 1..16, the host's frames in flight times its ui passes per frame
		DXGI_FORMAT m_format = DXGI_FORMAT_UNKNOWN; // required, the format of the render target view
		uint32_t m_sample_count = 1;                // quality 0 only
	};

	// where end_frame_hosted is called
	enum class hosted_pass : uint8_t {
		none,  // outside BeginRenderPass and EndRenderPass
		native // inside: the host's pass has bound the target, and uploads need record_uploads_hosted before it
	};

	struct s_hosted_dx12_frame {
		ID3D12GraphicsCommandList* m_list = nullptr; // open DIRECT list, borrowed until the frame ends
		D3D12_CPU_DESCRIPTOR_HANDLE m_target{};      // rtv in RENDER_TARGET state, ignored in a native pass
		uint32_t m_width = 0;                        // 0 skips the frame
		uint32_t m_height = 0;
		DXGI_FORMAT m_format = DXGI_FORMAT_UNKNOWN;  // only if this target differs from the config
		uint32_t m_sample_count = 0;                 // only if this target differs from the config
		hosted_pass m_pass = hosted_pass::none;
	};

	/*
	* @brief Also needed to recover from a device loss if a context was destroyed, or context.shutdown() called, with frames
	* unresolved: what it left holds the lost device, and D3D12CreateDevice can fail until that is gone. Before releasing the
	* lost device, close or release its lists and release the command queue as for shutdown_hosted, then call this once with
	* that device and an empty context. It returns device_lost and frees what was left. Only after a removal reason that
	* GetDeviceRemovedReason does not document, that stays until the process ends.
	*/
	s_hosted_result initialize_hosted(c_context& context, const s_hosted_dx12_config& config) noexcept;

	/*
	* @brief Opens a frame, draw through context.get_renderer(). Records nothing. Keep m_ticket and report what happened to
	* the frame: report_submitted, report_discarded or report_completed.
	*/
	s_hosted_result begin_frame_hosted(c_context& context, const s_hosted_dx12_frame& frame) noexcept;

	/*
	* @param list - open DIRECT list outside any native render pass, with predication disabled. It has to be executed before
	* this frame's draws, and only together with them.
	* @brief Records the uploads this frame still needs. Call after drawing, before BeginRenderPass. Only hosted_pass::native
	* needs it: without it new text and images stay invisible, see m_missing_draws. Native passes forbid begin_target.
	* With a managed target, failure preparing a required upload sticks through retries and end_frame_hosted. End or
	* abandon the frame and report its ticket: earlier copies remain recorded. A bad list argument can be corrected.
	*/
	s_hosted_result record_uploads_hosted(c_context& context, ID3D12GraphicsCommandList* list) noexcept;

	/*
	* @param fence - signaled only by the queue that executed the lists, to a value it reaches after the last of them. The
	* Signal may follow this call. Retained until it passed, or released when replaced or withdrawn. nullptr and 0 if completion is not known.
	* @brief Call after ExecuteCommandLists returned. A second call may supply, replace or withdraw a value that has not passed,
	* for example after a failed Signal.
	* @return ok also for an empty ticket, so it can follow every submission.
	*/
	s_hosted_result report_submitted(c_context& context, c_hosted_ticket ticket, ID3D12Fence* fence, UINT64 value) noexcept;
}
