#include "pch.h"
#include "hooks.h"

using Microsoft::WRL::ComPtr;

hooks::s_hook_data hooks::hookinfo = {};

hooks::fn_present hooks::o_present = nullptr;
hooks::fn_resize_buffers hooks::o_resize_buffers = nullptr;

std::atomic<int> hooks::active_calls = 0;
std::atomic<bool> hooks::unloading = false;

namespace {
	// counts the call for the unload, from the first instruction of the hook to after the original returned
	struct s_call_guard {
		s_call_guard() { ++hooks::active_calls; }
		~s_call_guard() { --hooks::active_calls; }
	};

	// the swapchain the renderer was built for, a different one means the host recreated it
	IDXGISwapChain3* bound_swapchain = nullptr;

	// sticky: some host window still forwards through the library's window procedure
	bool subclass_left = false;

	// the host window's messages go to fgui::input through this subclass
	std::unique_ptr<fgui::c_win32_input> win32_input;

	void initialize_for(IDXGISwapChain3* p_swapchain) {
		hooks::shutdown_renderer();
		bound_swapchain = p_swapchain;

		// ask dxgi for the queue the swapchain was created from, it answers E_NOINTERFACE on most
		// windows builds (verified locally), hence the scanned slot fallback
		ComPtr<ID3D12CommandQueue> cmd_queue;
		HRESULT queue_hr = p_swapchain->GetDevice(IID_PPV_ARGS(&cmd_queue));

		if (FAILED(queue_hr) && hooks::hookinfo.command_queue_offset) {
			cmd_queue = static_cast<ID3D12CommandQueue*>(reinterpret_cast<void**>(p_swapchain)[hooks::hookinfo.command_queue_offset]);
		}

		// the library reads the real buffer count from the swapchain description. a failure leaves render null,
		// the hooks then pass straight through for this swapchain
		if (!fgui::initialize(3, p_swapchain, cmd_queue.Get())) {
			std::cerr << "[flashgui] Initialization failed, passing through to the original Present" << std::endl;
			return;
		}

		win32_input = std::make_unique<fgui::c_win32_input>(fgui::window->handle);
		if (!win32_input->capture_input(true))
			std::cerr << "[flashgui] Could not subclass the host window, the overlay gets no input" << std::endl;
	}

	// a frame that threw between begin_frame and end_frame still holds a back buffer and an open command list
	void abandon_frame() {
		try {
			if (fgui::render)
				fgui::render->abandon_frame();
		}
		catch (...) {
			// the next Present shuts down and initialises again
			bound_swapchain = nullptr;
		}
	}
}

bool hooks::shutdown_renderer() {
	// the host's window stops calling into the library before anything is destroyed
	if (win32_input && !win32_input->capture_input(false))
		subclass_left = true;

	win32_input.reset();

	if (fgui::render) {
		fgui::render->wait_for_gpu();
		fgui::render.reset();
	}

	fgui::window.reset();
	bound_swapchain = nullptr;

	return !subclass_left;
}

HRESULT __fastcall hooks::present(IDXGISwapChain3* p_swapchain, UINT sync_interval, UINT flags) {
	s_call_guard guard;

	if (unloading)
		return o_present(p_swapchain, sync_interval, flags);

	bool frame_failed = false;

	// nothing may escape into the host, a failing overlay only stops drawing
	try {
		if (p_swapchain != bound_swapchain)
			initialize_for(p_swapchain);

		// a polled source (a game's input manager, a kernel key state reader) pushes here, before begin_frame, instead
		// of the subclass:
		//   fgui::input.set_keys_from_bits(reader.block());     64 bytes, the async key state layout
		//   fgui::input.set_mouse_button(0, reader.down(VK_LBUTTON));
		//   fgui::input.set_mouse_position(fgui::vec2f(game_mouse.x, game_mouse.y));
		//   fgui::input.add_scroll(game_mouse.scroll);

		// DXGI_PRESENT_TEST only asks for occlusion, nothing is shown
		if (fgui::render && !fgui::is_device_lost() && !(flags & DXGI_PRESENT_TEST)) {
			fgui::render->begin_frame();
			fgui::render->draw_text("Hello, FlashGUI!", { 50, 50 }, L"Verdana", 12, { 1.f, 1.f, 0.f, 1.f });
			fgui::render->end_frame();
		}
	}
	catch (const std::exception& e) {
		std::cerr << "[flashgui] Frame failed: " << e.what() << std::endl;
		frame_failed = true;
	}
	catch (...) {
		std::cerr << "[flashgui] Frame failed with an unknown exception" << std::endl;
		frame_failed = true;
	}

	if (frame_failed)
		abandon_frame();

	HRESULT hr = o_present(p_swapchain, sync_interval, flags);

	if (fgui::render && p_swapchain == bound_swapchain)
		fgui::render->post_present();

	return hr;
}

HRESULT __fastcall hooks::resize_buffers(IDXGISwapChain3* p_this, UINT buffer_count, UINT width, UINT height, DXGI_FORMAT new_format, UINT swapchain_flags) {
	s_call_guard guard;

	const bool ours = !unloading && fgui::render && p_this == bound_swapchain;

	// ResizeBuffers fails while the renderer still references a back buffer
	if (ours)
		fgui::release_swapchain_buffers();

	HRESULT hr = o_resize_buffers(p_this, buffer_count, width, height, new_format, swapchain_flags);

	// sizes, format and count come from the swapchain's real description, the arguments may be 0 / unknown.
	// a failed resize leaves the old buffers in place, so the targets are rebuilt either way
	if (ours && !fgui::recreate_swapchain_buffers())
		std::cerr << "[flashgui] Could not rebuild after ResizeBuffers, drawing is paused" << std::endl;

	return hr;
}
