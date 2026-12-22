#include "pch.h"
#include "hooks.h"
#include <d3d11.h>
#include <flashgui_dx11.h>
#include <mutex>

using Microsoft::WRL::ComPtr;

hooks::s_hook_data hooks::hookinfo = {};

hooks::fn_present hooks::o_present = nullptr;
hooks::fn_resize_buffers hooks::o_resize_buffers = nullptr;
hooks::fn_execute_command_lists hooks::o_execute_command_lists = nullptr;

std::atomic<int> hooks::active_calls = 0;
std::atomic<bool> hooks::unloading = false;
std::atomic<bool> hooks::dx11_active = false;

namespace {
	// the guard drops the count before the hook epilogue, so unload still needs time to settle
	struct s_call_guard {
		s_call_guard() { ++hooks::active_calls; }
		~s_call_guard() { --hooks::active_calls; }
	};

	// the swapchain the renderer was built for, a different one means the host recreated it
	IDXGISwapChain* bound_swapchain = nullptr;
	IDXGISwapChain* waiting_swapchain = nullptr;
	std::mutex capture_lock;
	ComPtr<ID3D12Device> capture_device;
	ComPtr<ID3D12CommandQueue> captured_queue;

	// sticky: some host window still forwards through the library's window procedure
	bool subclass_left = false;

	// the host window's messages go to fgui::input through this subclass
	std::unique_ptr<fgui::c_win32_input> win32_input;

	HRESULT query_slot_queue(void* value, ID3D12CommandQueue** result) {
		void* vtable = nullptr;
		if (!value || !ReadProcessMemory(GetCurrentProcess(), value, &vtable, sizeof(vtable), nullptr) ||
			!vtable || vtable != hooks::hookinfo.command_queue_vtable)
			return E_POINTER;

		return static_cast<ID3D12CommandQueue*>(value)->QueryInterface(IID_PPV_ARGS(result));
	}

	ComPtr<ID3D12CommandQueue> sample_queue(ID3D12Device* device) {
		ComPtr<ID3D12Device> previous_device;
		ComPtr<ID3D12CommandQueue> queue;
		std::lock_guard guard(capture_lock);
		// a submission from an earlier frame must not become the next present's fallback
		queue.Swap(captured_queue);
		if (capture_device.Get() == device)
			return queue;

		previous_device = std::move(capture_device);
		capture_device = device;
		return {};
	}

	bool is_direct_queue_for(ID3D12CommandQueue* queue, ID3D12Device* device) {
		ComPtr<IUnknown> host_identity;
		ComPtr<IUnknown> queue_identity;
		return queue && queue->GetDesc().Type == D3D12_COMMAND_LIST_TYPE_DIRECT &&
			SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&host_identity))) &&
			SUCCEEDED(queue->GetDevice(IID_PPV_ARGS(&queue_identity))) && queue_identity.Get() == host_identity.Get();
	}

	ComPtr<ID3D12CommandQueue> find_queue(IDXGISwapChain3* swapchain, ID3D12Device* device, bool log_attempt) {
		auto captured = sample_queue(device);
		ComPtr<ID3D12CommandQueue> queue;
		const HRESULT queue_hr = swapchain->GetDevice(IID_PPV_ARGS(&queue));
		if (SUCCEEDED(queue_hr) && is_direct_queue_for(queue.Get(), device)) {
			std::cerr << "[flashgui] Command queue: GetDevice" << std::endl;
			return queue;
		}
		if (log_attempt)
			std::cerr << "[flashgui] GetDevice did not return a matching DIRECT queue, HRESULT: " << queue_hr << std::endl;
		queue.Reset();

		if (hooks::hookinfo.command_queue_offset) {
			void* value = nullptr;
			const auto slot = reinterpret_cast<void**>(swapchain) + hooks::hookinfo.command_queue_offset;
			const bool readable = ReadProcessMemory(GetCurrentProcess(), slot, &value, sizeof(value), nullptr) != FALSE;
			const HRESULT slot_hr = readable ? query_slot_queue(value, queue.GetAddressOf()) : E_POINTER;
			const bool accepted = SUCCEEDED(slot_hr) && is_direct_queue_for(queue.Get(), device);
			if (log_attempt || accepted)
				std::cerr << "[flashgui] Command queue slot value: " << value << (accepted ? " (accepted)" : " (rejected)")
					<< ", HRESULT: " << slot_hr << std::endl;
			if (accepted)
				return queue;
			queue.Reset();
		}

		if (captured)
			std::cerr << "[flashgui] Command queue: ExecuteCommandLists" << std::endl;
		return captured;
	}

	void initialize_for(IDXGISwapChain* p_swapchain) {
		const bool log_attempt = p_swapchain != waiting_swapchain;
		if (log_attempt)
			hooks::shutdown_renderer();

		DXGI_SWAP_CHAIN_DESC desc = {};
		const HRESULT desc_hr = p_swapchain->GetDesc(&desc);
		if (FAILED(desc_hr)) {
			bound_swapchain = p_swapchain;
			std::cerr << "[flashgui] Could not describe the swapchain, HRESULT: " << desc_hr << std::endl;
			return;
		}

		ComPtr<ID3D11Device> device11;
		ComPtr<ID3D12Device> device12;
		const bool dx11 = SUCCEEDED(p_swapchain->GetDevice(IID_PPV_ARGS(&device11))) && device11;
		const bool dx12 = !dx11 && SUCCEEDED(p_swapchain->GetDevice(IID_PPV_ARGS(&device12))) && device12;
		if (log_attempt)
			std::cerr << "[flashgui] Host swapchain: " << (dx11 ? "D3D11" : dx12 ? "D3D12" : "unsupported")
				<< ", format: " << desc.BufferDesc.Format << ", buffer count: " << desc.BufferCount
				<< ", swap effect: " << desc.SwapEffect << std::endl;

		ComPtr<IDXGISwapChain3> swapchain3;
		ComPtr<ID3D12CommandQueue> cmd_queue;
		if (dx12 && SUCCEEDED(p_swapchain->QueryInterface(IID_PPV_ARGS(&swapchain3)))) {
			cmd_queue = find_queue(swapchain3.Get(), device12.Get(), log_attempt);
			if (!cmd_queue) {
				waiting_swapchain = p_swapchain;
				if (log_attempt)
					std::cerr << "[flashgui] No matching DIRECT queue yet, waiting for ExecuteCommandLists" << std::endl;
				return;
			}
		}

		// once bound, don't capture the overlay's own submissions
		sample_queue(nullptr);
		waiting_swapchain = nullptr;
		bound_swapchain = p_swapchain;
		if (dx11 && (device11->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED)) {
			std::cerr << "[flashgui] D3D11 host device must support deferred contexts" << std::endl;
			return;
		}

		if (dx11) {
			hooks::dx11_active = true;
			if (hooks::unloading) {
				hooks::dx11_active = false;
				return;
			}
		}

		const bool initialized = dx11 ? fgui::initialize_dx11(desc.BufferCount, p_swapchain, desc.OutputWindow) :
			dx12 && swapchain3 && fgui::initialize(desc.BufferCount, swapchain3.Get(), cmd_queue.Get(), desc.OutputWindow);
		if (!initialized) {
			hooks::dx11_active = false;
			std::cerr << "[flashgui] Initialization failed, passing through to the original Present" << std::endl;
			return;
		}

		std::cerr << "[flashgui] Initialized " << (dx11 ? "D3D11" : "D3D12") << " overlay" << std::endl;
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
	sample_queue(nullptr);
	bound_swapchain = nullptr;
	waiting_swapchain = nullptr;
	dx11_active = false;

	return !subclass_left;
}

void WINAPI hooks::execute_command_lists(ID3D12CommandQueue* p_this, UINT count, ID3D12CommandList* const* lists) {
	s_call_guard guard;

	o_execute_command_lists(p_this, count, lists);
	if (unloading)
		return;

	ComPtr<ID3D12Device> device;
	ComPtr<ID3D12CommandQueue> previous_queue;
	std::lock_guard guard_capture(capture_lock);
	if (capture_device && SUCCEEDED(p_this->GetDevice(IID_PPV_ARGS(&device))) &&
		device.Get() == capture_device.Get() && p_this->GetDesc().Type == D3D12_COMMAND_LIST_TYPE_DIRECT &&
		p_this != captured_queue.Get()) {
		previous_queue = std::move(captured_queue);
		captured_queue = p_this;
	}
}

HRESULT WINAPI hooks::present(IDXGISwapChain* p_swapchain, UINT sync_interval, UINT flags) {
	s_call_guard guard;

	if (unloading) {
		if (dx11_active && p_swapchain == bound_swapchain)
			shutdown_renderer();
		return o_present(p_swapchain, sync_interval, flags);
	}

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

HRESULT WINAPI hooks::resize_buffers(IDXGISwapChain* p_this, UINT buffer_count, UINT width, UINT height, DXGI_FORMAT new_format, UINT swapchain_flags) {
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
