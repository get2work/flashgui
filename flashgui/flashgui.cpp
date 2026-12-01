#include "pch.h"
#include "include/flashgui_dx11.h"
#include "include/flashgui_dx12.h"
#include "dx11_backend.h"
#include "dx12_backend.h"

// link at the consumer, rather than merging two import libraries into flashgui.lib
#pragma comment(lib, "d3d11.lib")

using Microsoft::WRL::ComPtr;

namespace fgui {
	std::unique_ptr<c_window> window;
	std::unique_ptr<c_renderer> render;

	struct s_backend_access {
		static c_backend* get() {
			return render ? render->m_backend.get() : nullptr;
		}
	};

	static bool validate_window(HWND hwnd) {
		if (IsWindow(hwnd))
			return true;

		std::cerr << "[flashgui] Initialization needs a valid window" << std::endl;
		return false;
	}

	template <typename t_backend, typename t_make_backend>
	static bool initialize_renderer(bool create_window, HWND hwnd, t_make_backend make_backend) {
		if (render)
			return dynamic_cast<t_backend*>(s_backend_access::get()) != nullptr;

		try {
			// dx12 reads the window during initialization
			window = std::make_unique<c_window>(create_window, GetCurrentProcessId(), GetModuleHandleW(nullptr), hwnd);
			auto renderer = std::make_unique<c_renderer>(make_backend());
			renderer->initialize();
			render = std::move(renderer);
			return true;
		}
		catch (const std::exception& ex) {
			std::cerr << "[flashgui] Initialization failed: " << ex.what() << std::endl;
		}
		catch (...) {
			std::cerr << "[flashgui] Initialization failed with an unknown exception" << std::endl;
		}

		window.reset();
		return false;
	}

	bool initialize(UINT buffer_count, IDXGISwapChain3* swapchain, ID3D12CommandQueue* cmd_queue, HWND in_hwnd) {
		if (!swapchain) {
			std::cerr << "[flashgui] External initialization needs a swapchain" << std::endl;
			return false;
		}

		// GetHwnd fails on a swapchain made without an hwnd, c_window then looks the window up by pid
		if (!in_hwnd && FAILED(swapchain->GetHwnd(&in_hwnd)))
			in_hwnd = nullptr;
		if (in_hwnd && !validate_window(in_hwnd))
			return false;

		if (render)
			return dynamic_cast<c_dx12_backend*>(s_backend_access::get()) != nullptr;

		ComPtr<ID3D12CommandQueue> queue = cmd_queue;

		if (!queue) {
			// a d3d12 swapchain is created from a command queue, some dxgi versions hand it back as the "device"
			HRESULT hr = swapchain->GetDevice(IID_PPV_ARGS(&queue));
			if (FAILED(hr) || !queue) {
				std::cerr << "[flashgui] No command queue was supplied and the swapchain did not return one, HRESULT: " << hr << std::endl;
				return false;
			}
		}

		return initialize_renderer<c_dx12_backend>(false, in_hwnd, [&] {
			auto backend = std::make_unique<c_dx12_backend>(D3D_FEATURE_LEVEL_12_1, buffer_count);
			backend->initialize(swapchain, queue.Get());
			return backend;
		});
	}

	bool initialize(UINT buffer_count) {
		return initialize_renderer<c_dx12_backend>(true, nullptr, [&] {
			auto backend = std::make_unique<c_dx12_backend>(D3D_FEATURE_LEVEL_12_1, buffer_count);
			backend->initialize();
			return backend;
		});
	}

	bool initialize(HWND hwnd, UINT buffer_count, bool per_pixel_alpha) {
		if (!validate_window(hwnd))
			return false;

		return initialize_renderer<c_dx12_backend>(false, hwnd, [&] {
			auto backend = std::make_unique<c_dx12_backend>(D3D_FEATURE_LEVEL_12_1, buffer_count, s_backend_desc{ hwnd, per_pixel_alpha });
			backend->initialize();
			return backend;
		});
	}

	static bool initialize_dx11_renderer(bool create_window, HWND hwnd, UINT buffer_count, bool per_pixel_alpha, IDXGISwapChain* swapchain = nullptr) {
		return initialize_renderer<c_dx11_backend>(create_window, hwnd, [&] {
			auto backend = std::make_unique<c_dx11_backend>();
			backend->initialize(window->handle, buffer_count, per_pixel_alpha, swapchain);
			return backend;
		});
	}

	bool initialize_dx11(UINT buffer_count) {
		return initialize_dx11_renderer(true, nullptr, buffer_count, false);
	}

	bool initialize_dx11(HWND hwnd, UINT buffer_count, bool per_pixel_alpha) {
		if (!validate_window(hwnd))
			return false;

		return initialize_dx11_renderer(false, hwnd, buffer_count, per_pixel_alpha);
	}

	bool initialize_dx11(UINT buffer_count, IDXGISwapChain* swapchain, HWND hwnd) {
		if (!swapchain) {
			std::cerr << "[flashgui] External initialization needs a swapchain" << std::endl;
			return false;
		}

		if (!hwnd) {
			DXGI_SWAP_CHAIN_DESC desc{};
			if (SUCCEEDED(swapchain->GetDesc(&desc)))
				hwnd = desc.OutputWindow;
		}

		if (!validate_window(hwnd))
			return false;

		return initialize_dx11_renderer(false, hwnd, buffer_count, false, swapchain);
	}

	void release_swapchain_buffers() {
		if (c_backend* backend = s_backend_access::get())
			backend->release_resources();
	}

	bool recreate_swapchain_buffers() {
		c_backend* backend = s_backend_access::get();
		if (!backend)
			return false;

		// the size comes from the swapchain description, the host may have passed 0x0 to ResizeBuffers
		backend->resize(0, 0);

		const bool ready = !backend->is_device_lost() && backend->get_width() != 0 && backend->get_height() != 0;

		if (ready && window)
			window->set_size(backend->get_width(), backend->get_height());

		return ready;
	}

	bool is_window_alive() {
		return render && window && IsWindow(window->handle);
	}

	bool is_device_lost() {
		c_backend* backend = s_backend_access::get();
		return backend && backend->is_device_lost();
	}

	void set_vsync(bool enabled) {
		if (c_backend* backend = s_backend_access::get())
			backend->set_vsync(enabled);
	}
}
