#include "pch.h"
#include "discovery.h"

using Microsoft::WRL::ComPtr;

namespace {
	// vmt function indices for IDXGISwapChain3
	enum class idxgi_swapchain_vmt : UINT {
		present = 8,
		resize_buffers = 13
	};

	enum class id3d12_command_queue_vmt : UINT {
		execute_command_lists = 10
	};

	// the dummy swapchain only exists to be read, so its size is irrelevant
	constexpr UINT dummy_size = 100;

	// window and class have to be gone on every exit path, including the throwing ones
	struct s_dummy_window {
		static constexpr const char* class_name = "XBox Game Bar";

		HINSTANCE instance = nullptr;
		HWND handle = nullptr;
		bool registered = false;

		explicit s_dummy_window(HINSTANCE module_handle) : instance(module_handle) {
			WNDCLASSA wc = {};
			wc.lpfnWndProc = DefWindowProcA;
			wc.hInstance = instance;
			wc.lpszClassName = class_name;

			registered = RegisterClassA(&wc) != 0;

			// never shown, the host is the one drawing on screen
			handle = CreateWindowExA(
				WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST,
				class_name,
				"Overlay",
				WS_POPUP,
				0, 0,
				dummy_size, dummy_size,
				nullptr, nullptr, instance, nullptr
			);
		}

		~s_dummy_window() {
			if (handle)
				DestroyWindow(handle);

			if (registered)
				UnregisterClassA(class_name, instance);
		}

		s_dummy_window(const s_dummy_window&) = delete;
		s_dummy_window& operator=(const s_dummy_window&) = delete;
	};
}

hooks::s_hook_data hooks::get_info(HINSTANCE module_handle) {
	s_hook_data info = {};

	ComPtr<IDXGIFactory7> dxgi_factory;

	HRESULT hr = CreateDXGIFactory2(0, IID_PPV_ARGS(&dxgi_factory));
	if (FAILED(hr)) {
		throw std::runtime_error("Failed to create DXGI factory, HRESULT: " + std::to_string(hr));
	}

	ComPtr<IDXGIAdapter1> adapter;

	hr = dxgi_factory->EnumAdapterByGpuPreference(
		0, // adapter index
		DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, // prefer high-performance GPU
		IID_PPV_ARGS(&adapter)
	);

	if (FAILED(hr)) {
		throw std::runtime_error("Failed to enumerate adapter, HRESULT: " + std::to_string(hr));
	}

	ComPtr<ID3D12Device> device;

	const D3D_FEATURE_LEVEL levels[] = {
		D3D_FEATURE_LEVEL_12_1,
		D3D_FEATURE_LEVEL_12_0,
		D3D_FEATURE_LEVEL_11_1,
		D3D_FEATURE_LEVEL_11_0
	};

	D3D_FEATURE_LEVEL feature_level = D3D_FEATURE_LEVEL_12_1;
	for (auto level : levels) {
		hr = D3D12CreateDevice(adapter.Get(), level, IID_PPV_ARGS(&device));
		if (SUCCEEDED(hr)) {
			feature_level = level;
			break;
		}
	}

	if (FAILED(hr)) {
		throw std::runtime_error("Failed to create D3D12 device, HRESULT: " + std::to_string(hr));
	}

	printf("[discovery] Created D3D12 device with feature level: 0x%X\n", feature_level);

	ComPtr<ID3D12CommandQueue> command_queue;

	D3D12_COMMAND_QUEUE_DESC queue_desc = {};
	queue_desc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
	queue_desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;

	hr = device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&command_queue));
	if (FAILED(hr)) {
		throw std::runtime_error("Failed to create command queue, HRESULT: " + std::to_string(hr));
	}

	s_dummy_window dummy(module_handle);

	if (!dummy.handle) {
		throw std::runtime_error("Failed to create dummy window");
	}

	DXGI_SWAP_CHAIN_DESC1 swapchain_desc = {};

	swapchain_desc.Width = dummy_size;
	swapchain_desc.Height = dummy_size;
	swapchain_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	swapchain_desc.Stereo = FALSE;
	swapchain_desc.SampleDesc.Count = 1;
	swapchain_desc.SampleDesc.Quality = 0;

	swapchain_desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
	swapchain_desc.BufferCount = 2; // double buffering, the count does not matter for discovery

	swapchain_desc.Scaling = DXGI_SCALING_STRETCH;
	swapchain_desc.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;
	swapchain_desc.AlphaMode = DXGI_ALPHA_MODE_UNSPECIFIED;
	swapchain_desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;

	ComPtr<IDXGISwapChain1> swapchain1;

	hr = dxgi_factory->CreateSwapChainForHwnd(
		command_queue.Get(), // command queue for the swapchain
		dummy.handle, // handle to the dummy window
		&swapchain_desc, // swapchain description
		nullptr, // no additional parameters
		nullptr, // no restrict to output
		&swapchain1 // output swapchain pointer
	);

	if (FAILED(hr)) {
		throw std::runtime_error("Failed to create swapchain1, HRESULT: " + std::to_string(hr));
	}

	ComPtr<IDXGISwapChain3> swapchain3;

	hr = swapchain1.As(&swapchain3);
	if (FAILED(hr)) {
		throw std::runtime_error("Failed to query IDXGISwapChain3, HRESULT: " + std::to_string(hr));
	}

	void** slots = reinterpret_cast<void**>(swapchain3.Get());

	// the command queue pointer lives inside the swapchain object, the slot differs between windows builds
	for (UINT slot = 1; slot < 0x1000; slot++) {
		void* value = nullptr;
		if (!ReadProcessMemory(GetCurrentProcess(), slots + slot, &value, sizeof(value), nullptr))
			break;
		if (value == command_queue.Get()) {
			info.command_queue_offset = slot;
			break;
		}
	}

	char skip_queue_slot[2] = {};
	if (GetEnvironmentVariableA("FLASHGUI_SKIP_QUEUE_SLOT", skip_queue_slot, sizeof(skip_queue_slot)) == 1 && skip_queue_slot[0] == '1') {
		info.command_queue_offset = 0;
		std::cerr << "[discovery] Command queue slot disabled" << std::endl;
	}
	else if (!info.command_queue_offset) {
		std::cerr << "[discovery] Command queue slot not found, only GetDevice and ExecuteCommandLists will be tried" << std::endl;
	}

	void** vmt_table_ptr = *reinterpret_cast<void***>(swapchain3.Get());

	if (!vmt_table_ptr) {
		throw std::runtime_error("Failed to get swapchain vtable pointer");
	}

	info.p_present = vmt_table_ptr[(UINT)idxgi_swapchain_vmt::present];
	info.p_resizebuffers = vmt_table_ptr[(UINT)idxgi_swapchain_vmt::resize_buffers];
	auto* command_queue_vtable = *reinterpret_cast<void***>(command_queue.Get());
	info.command_queue_vtable = command_queue_vtable;
	info.p_execute_command_lists = command_queue_vtable[(UINT)id3d12_command_queue_vmt::execute_command_lists];

	return info;

	// comPtrs and the dummy window are released when they go out of scope, so no need to clean up manually.
}
