#include "gpu_fixture.h"
#include "desktop_batch.h"
#include <flashgui_dx11.h>
#include <flashgui_dx12.h>
#include <d3d11sdklayers.h>
#include <d3d12sdklayers.h>
#include <dxgimessages.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <utility>

namespace {
	using namespace fgui::tests;
	constexpr float background[] = { 0, 81.f / 255, 0, 156.f / 255 };
	constexpr D3D11_VIEWPORT viewport{ 2, 7, 45, 12, .3f, .7f };
	constexpr ULONGLONG timeout_ms = 10000;

	void check_hr(HRESULT hr, const char* expression, int line) {
		if (FAILED(hr)) {
			std::printf("HRESULT 0x%08lx: %s\n", static_cast<unsigned long>(hr), expression);
			check(false, expression, __FILE__, line);
		}
	}

#define FGUI_HR(call) check_hr((call), #call, __LINE__)

	bool unavailable(HRESULT hr) {
		return hr == DXGI_ERROR_SDK_COMPONENT_MISSING || hr == E_NOINTERFACE || hr == HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND);
	}

	bool enable_dx12_layer() {
		ComPtr<ID3D12Debug> debug;
		const auto hr = D3D12GetDebugInterface(IID_PPV_ARGS(&debug));
		if (unavailable(hr))
			return false;
		FGUI_HR(hr);
		debug->EnableDebugLayer();
		return true;
	}

	void copy_rows(pixels& out, const void* mapped, size_t pitch, const DXGI_SWAP_CHAIN_DESC1& desc) {
		static_assert(sizeof(rgba) == 4);
		const auto data = static_cast<const uint8_t*>(mapped);
		for (UINT y = 0; y < desc.Height; ++y)
			std::memcpy(out.data() + size_t(y) * desc.Width, data + y * pitch, size_t(desc.Width) * sizeof(rgba));
		if (desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM)
			for (auto& pixel : out)
				std::swap(pixel[0], pixel[2]);
	}

	template <typename t_queue, typename t_message>
	void check_device_messages(IUnknown* device, decltype(t_message::Severity) warning) {
		ComPtr<t_queue> queue;
		FGUI_HR(device->QueryInterface(IID_PPV_ARGS(&queue)));
		const UINT64 count = queue->GetNumStoredMessages();
		UINT64 problems = 0;
		for (UINT64 i = 0; i < count; ++i) {
			SIZE_T size = 0;
			FGUI_HR(queue->GetMessage(i, nullptr, &size));
			std::vector<uint8_t> data(size);
			auto message = reinterpret_cast<t_message*>(data.data());
			FGUI_HR(queue->GetMessage(i, message, &size));
			if (message->Severity <= warning) {
				std::printf("D3D #%d: %s\n", int(message->ID), message->pDescription);
				++problems;
			}
		}
		FGUI_CHECK(problems == 0 && queue->GetNumMessagesDiscardedByMessageCountLimit() == 0);
	}
}

namespace fgui::tests {
	c_gpu_fixture::c_gpu_fixture(gpu_api api) {
		FGUI_CHECK(!render && !window);
		try {
			create(api);
		} catch (...) {
			dump_failure();
			throw;
		}
	}

	void c_gpu_fixture::create(gpu_api api) {
		m_hwnd.reset(CreateWindowExW(WS_EX_NOACTIVATE, L"STATIC", nullptr, WS_POPUP, 0, 0, 96, 64,
			nullptr, nullptr, GetModuleHandleW(nullptr), nullptr));
		FGUI_CHECK(m_hwnd && !IsWindowVisible(m_hwnd.get()));

		const auto debug_hr = DXGIGetDebugInterface1(0, IID_PPV_ARGS(&m_debug));
		if (!unavailable(debug_hr)) {
			FGUI_HR(debug_hr);
			m_debug->ClearStoredMessages(DXGI_DEBUG_ALL);
		}
		ComPtr<IDXGIFactory4> factory;
		FGUI_HR(CreateDXGIFactory2(m_debug ? DXGI_CREATE_FACTORY_DEBUG : 0, IID_PPV_ARGS(&factory)));
		ComPtr<IDXGIAdapter1> warp;
		const auto hr = factory->EnumWarpAdapter(IID_PPV_ARGS(&warp));
		if (hr == DXGI_ERROR_NOT_FOUND || hr == DXGI_ERROR_UNSUPPORTED)
			FGUI_SKIP("WARP adapter unavailable");
		FGUI_HR(hr);
		DXGI_ADAPTER_DESC1 adapter{};
		FGUI_HR(warp->GetDesc1(&adapter));
		FGUI_CHECK(adapter.Flags & DXGI_ADAPTER_FLAG_SOFTWARE);
		if (api == gpu_api::dx11)
			create_dx11(warp.Get());
		else
			create_dx12(warp.Get());
		std::printf("DX%d WARP %ls dpi=%u D3D layer=%d DXGI layer=%d\n", m_dx11 ? 11 : 12,
			adapter.Description, GetDpiForWindow(m_hwnd.get()), int(m_layer), int(m_debug != nullptr));

		m_desc.Width = 96;
		m_desc.Height = 64;
		m_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		m_desc.SampleDesc.Count = 1;
		m_desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT | DXGI_USAGE_SHADER_INPUT;
		m_desc.BufferCount = 2;
		m_desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
		ComPtr<IDXGISwapChain1> chain;
		IUnknown* owner = m_queue.Get();
		if (m_dx11)
			owner = m_dx11.Get();
		FGUI_HR(factory->CreateSwapChainForHwnd(owner, m_hwnd.get(), &m_desc, nullptr, nullptr, &chain));
		FGUI_HR(chain.As(&m_swapchain));
	}

	void c_gpu_fixture::create_dx11(IDXGIAdapter* adapter) {
		auto create = [&](UINT flags) {
			return D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, flags, nullptr, 0,
				D3D11_SDK_VERSION, &m_dx11, nullptr, &m_context);
		};
		auto hr = create(D3D11_CREATE_DEVICE_DEBUG);
		m_layer = hr != DXGI_ERROR_SDK_COMPONENT_MISSING;
		if (!m_layer)
			hr = create(0);
		if (hr == DXGI_ERROR_UNSUPPORTED)
			FGUI_SKIP("DX11 WARP device unavailable");
		FGUI_HR(hr);
	}

	void c_gpu_fixture::create_dx12(IDXGIAdapter* adapter) {
		// enabling twice can remove an existing device
		static const bool layer = enable_dx12_layer();
		m_layer = layer;
		const auto hr = D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&m_dx12));
		if (hr == DXGI_ERROR_UNSUPPORTED)
			FGUI_SKIP("DX12 WARP device unavailable");
		FGUI_HR(hr);
		D3D12_COMMAND_QUEUE_DESC queue{};
		queue.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
		FGUI_HR(m_dx12->CreateCommandQueue(&queue, IID_PPV_ARGS(&m_queue)));
		FGUI_HR(m_dx12->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_fence)));
		D3D12_DESCRIPTOR_HEAP_DESC heap{};
		heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
		heap.NumDescriptors = 1;
		FGUI_HR(m_dx12->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&m_heap)));
	}

	c_gpu_fixture::~c_gpu_fixture() {
		detach();
		if (m_context)
			m_context->ClearState();
		if (std::uncaught_exceptions())
			dump_failure();
	}

	void c_gpu_fixture::attach() {
		FGUI_CHECK(!render && !window);
		if (m_dx11)
			FGUI_CHECK(initialize_dx11(4, m_swapchain.Get()));
		else
			FGUI_CHECK(initialize(4, m_swapchain.Get(), m_queue.Get()));
		FGUI_CHECK(render && is_window_alive() && window->handle == m_hwnd.get() && !is_device_lost());
		FGUI_CHECK(window->width == m_desc.Width && window->height == m_desc.Height);
	}

	void c_gpu_fixture::detach() {
		if (render) {
			render->abandon_frame();
			render->wait_for_gpu();
			render.reset();
		}
		window.reset();
	}

	void c_gpu_fixture::prepare_frame(bool clear_target) {
		FGUI_HR(m_swapchain->GetLastPresentCount(&m_present_count));
		if (m_dx12) {
			if (!clear_target)
				return;
			ComPtr<ID3D12Resource> buffer;
			FGUI_HR(m_swapchain->GetBuffer(m_swapchain->GetCurrentBackBufferIndex(), IID_PPV_ARGS(&buffer)));
			execute(buffer.Get());
			return;
		}

		ComPtr<ID3D11Texture2D> buffer;
		FGUI_HR(m_swapchain->GetBuffer(0, IID_PPV_ARGS(&buffer)));
		if (clear_target) {
			ComPtr<ID3D11RenderTargetView> target;
			FGUI_HR(m_dx11->CreateRenderTargetView(buffer.Get(), nullptr, &target));
			m_context->ClearRenderTargetView(target.Get(), background);
		}

		// these aliases must survive binding the same buffer for output
		FGUI_HR(m_dx11->CreateShaderResourceView(buffer.Get(), nullptr, &m_view));
		m_context->VSSetShaderResources(6, 1, m_view.GetAddressOf());
		m_context->CSSetShaderResources(25, 1, m_view.GetAddressOf());
		m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP);
		m_context->RSSetViewports(1, &viewport);
	}

	void c_gpu_fixture::check_state() {
		ComPtr<ID3D11ShaderResourceView> vs, cs;
		m_context->VSGetShaderResources(6, 1, &vs);
		m_context->CSGetShaderResources(25, 1, &cs);
		FGUI_CHECK(m_view && vs == m_view && cs == m_view);
		D3D11_PRIMITIVE_TOPOLOGY topology{};
		m_context->IAGetPrimitiveTopology(&topology);
		FGUI_CHECK(topology == D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP);
		UINT count = 1;
		D3D11_VIEWPORT actual{};
		m_context->RSGetViewports(&count, &actual);
		FGUI_CHECK(count == 1 && std::memcmp(&actual, &viewport, sizeof(actual)) == 0);
		m_context->ClearState();
		m_view.Reset();
	}

	void c_gpu_fixture::present() {
		if (m_view)
			check_state();
		const UINT index = m_swapchain->GetCurrentBackBufferIndex();
		const auto hr = m_swapchain->Present(0, 0);
		// nothing is ever visible on a private desktop, the buffers go on all the same
		const bool covered = hr == DXGI_STATUS_OCCLUDED && started_as(owned_prefix);
		if (hr != S_OK && !covered)
			std::printf("HRESULT 0x%08lx: Present\n", static_cast<unsigned long>(hr));
		FGUI_CHECK(hr == S_OK || covered);
		render->post_present();
		if (m_dx12)
			FGUI_CHECK(m_swapchain->GetCurrentBackBufferIndex() == (index + 1) % m_desc.BufferCount);
		FGUI_CHECK(!is_device_lost());
	}

	pixels c_gpu_fixture::readback() {
		UINT presents = 0;
		FGUI_HR(m_swapchain->GetLastPresentCount(&presents));
		FGUI_CHECK(presents == m_present_count && !is_device_lost());
		pixels out(size_t(m_desc.Width) * m_desc.Height);
		if (m_dx11) {
			check_state();
			copy_dx11(out);
		} else {
			copy_dx12(out);
		}
		return out;
	}

	void c_gpu_fixture::copy_dx11(pixels& out) {
		ComPtr<ID3D11Texture2D> buffer, staging;
		FGUI_HR(m_swapchain->GetBuffer(0, IID_PPV_ARGS(&buffer)));
		D3D11_TEXTURE2D_DESC desc{};
		buffer->GetDesc(&desc);
		FGUI_CHECK(desc.Width == m_desc.Width && desc.Height == m_desc.Height && desc.Format == m_desc.Format);
		desc.Usage = D3D11_USAGE_STAGING;
		desc.BindFlags = desc.MiscFlags = 0;
		desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		FGUI_HR(m_dx11->CreateTexture2D(&desc, nullptr, &staging));
		m_context->CopyResource(staging.Get(), buffer.Get());
		m_context->Flush();
		D3D11_MAPPED_SUBRESOURCE mapped{};
		const auto start = GetTickCount64();
		for (;;) {
			const auto hr = m_context->Map(staging.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
			if (hr != DXGI_ERROR_WAS_STILL_DRAWING) {
				FGUI_HR(hr);
				break;
			}
			FGUI_CHECK(GetTickCount64() - start < timeout_ms);
			Sleep(1);
		}
		copy_rows(out, mapped.pData, mapped.RowPitch, m_desc);
		m_context->Unmap(staging.Get(), 0);
	}

	void c_gpu_fixture::copy_dx12(pixels& out) {
		ComPtr<ID3D12Resource> buffer, staging;
		FGUI_HR(m_swapchain->GetBuffer(m_swapchain->GetCurrentBackBufferIndex(), IID_PPV_ARGS(&buffer)));
		const auto desc = buffer->GetDesc();
		FGUI_CHECK(desc.Width == m_desc.Width && desc.Height == m_desc.Height && desc.Format == m_desc.Format);
		D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout{};
		D3D12_RESOURCE_DESC copy{};
		m_dx12->GetCopyableFootprints(&desc, 0, 1, 0, &layout, nullptr, nullptr, &copy.Width);
		copy.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
		copy.Height = copy.DepthOrArraySize = copy.MipLevels = 1;
		copy.SampleDesc.Count = 1;
		copy.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
		D3D12_HEAP_PROPERTIES heap{};
		heap.Type = D3D12_HEAP_TYPE_READBACK;
		FGUI_HR(m_dx12->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &copy,
			D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&staging)));
		execute(buffer.Get(), staging.Get(), layout);
		void* data = nullptr;
		FGUI_HR(staging->Map(0, nullptr, &data));
		copy_rows(out, static_cast<const uint8_t*>(data) + layout.Offset, layout.Footprint.RowPitch, m_desc);
		const D3D12_RANGE no_writes{};
		staging->Unmap(0, &no_writes);
	}

	void c_gpu_fixture::execute(ID3D12Resource* target, ID3D12Resource* destination, D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout) {
		ComPtr<ID3D12CommandAllocator> allocator;
		ComPtr<ID3D12GraphicsCommandList> commands;
		FGUI_HR(m_dx12->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)));
		FGUI_HR(m_dx12->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&commands)));
		D3D12_RESOURCE_BARRIER barrier{};
		barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
		barrier.Transition.pResource = target;
		barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
		barrier.Transition.StateAfter = destination ? D3D12_RESOURCE_STATE_COPY_SOURCE : D3D12_RESOURCE_STATE_RENDER_TARGET;
		commands->ResourceBarrier(1, &barrier);
		if (destination) {
			D3D12_TEXTURE_COPY_LOCATION src{}, dst{};
			src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
			src.pResource = target;
			dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
			dst.pResource = destination;
			dst.PlacedFootprint = layout;
			commands->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
		} else {
			const auto handle = m_heap->GetCPUDescriptorHandleForHeapStart();
			m_dx12->CreateRenderTargetView(target, nullptr, handle);
			commands->ClearRenderTargetView(handle, background, 0, nullptr);
		}
		std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
		commands->ResourceBarrier(1, &barrier);
		FGUI_HR(commands->Close());
		ID3D12CommandList* lists[] = { commands.Get() };
		m_queue->ExecuteCommandLists(1, lists);
		wait(destination ? "readback" : "clear");
	}

	void c_gpu_fixture::wait(const char* operation) {
		// unwinding would release resources still in flight
		if (m_value >= UINT64_MAX - 1) {
			std::fflush(stdout);
			std::fprintf(stderr, "FAIL DX12 host completion (%s): fence exhausted at %llu\n", operation, m_value);
			std::fflush(stderr);
			std::_Exit(1);
		}
		const auto expected = ++m_value;
		const auto start = GetTickCount64();
		const auto hr = m_queue->Signal(m_fence.Get(), expected);
		for (;;) {
			const auto value = m_fence->GetCompletedValue();
			const auto reason = m_dx12->GetDeviceRemovedReason();
			if (hr != S_OK || value > expected || reason != S_OK || GetTickCount64() - start >= timeout_ms) {
				std::fflush(stdout);
				std::fprintf(stderr, "FAIL DX12 host completion (%s): signal=0x%08lx fence=%llu completed=%llu removal=0x%08lx\n",
					operation, static_cast<unsigned long>(hr), expected, value, static_cast<unsigned long>(reason));
				std::fflush(stderr);
				std::_Exit(1);
			}
			if (value == expected)
				return;
			Sleep(1);
		}
	}

	void c_gpu_fixture::blocked_resize() {
		if (m_queue)
			wait("blocked resize");
		check_dxgi();
		ComPtr<IUnknown> retained;
		FGUI_HR(m_swapchain->GetBuffer(0, IID_PPV_ARGS(&retained)));
		const auto hr = m_swapchain->ResizeBuffers(0, 128, 128, DXGI_FORMAT_UNKNOWN, 0);
		FGUI_CHECK(hr == DXGI_ERROR_INVALID_CALL);
		check_dxgi(true);
	}

	void c_gpu_fixture::resize(UINT width, UINT height, UINT count, DXGI_FORMAT format) {
		FGUI_CHECK(format == DXGI_FORMAT_R8G8B8A8_UNORM || format == DXGI_FORMAT_B8G8R8A8_UNORM);
		if (m_queue)
			wait("resize");
		FGUI_HR(m_swapchain->ResizeBuffers(count, width, height, format, 0));
		FGUI_HR(m_swapchain->GetDesc1(&m_desc));
		FGUI_CHECK(m_desc.Width == width && m_desc.Height == height && m_desc.BufferCount == count && m_desc.Format == format);
	}

	void c_gpu_fixture::check_dxgi(bool blocked) {
		if (!m_debug)
			return;
		const auto count = m_debug->GetNumStoredMessages(DXGI_DEBUG_ALL);
		UINT64 problems = 0;
		for (UINT64 i = 0; i < count; ++i) {
			SIZE_T size = 0;
			FGUI_HR(m_debug->GetMessage(DXGI_DEBUG_ALL, i, nullptr, &size));
			std::vector<uint8_t> data(size);
			auto message = reinterpret_cast<DXGI_INFO_QUEUE_MESSAGE*>(data.data());
			FGUI_HR(m_debug->GetMessage(DXGI_DEBUG_ALL, i, message, &size));
			if (message->Severity > DXGI_INFO_QUEUE_MESSAGE_SEVERITY_WARNING)
				continue;
			if (blocked && message->Producer == DXGI_DEBUG_DXGI &&
				message->ID == DXGI_MSG_IDXGISwapChain_ResizeBuffers_UnreleasedReferences &&
				message->Severity == DXGI_INFO_QUEUE_MESSAGE_SEVERITY_ERROR) {
				std::printf("Expected blocked resize DXGI #%d\n", message->ID);
				blocked = false;
				continue;
			}
			std::printf("DXGI #%d: %s\n", message->ID, message->pDescription);
			++problems;
		}
		FGUI_CHECK(!blocked);
		FGUI_CHECK(problems == 0 && m_debug->GetNumMessagesDiscardedByMessageCountLimit(DXGI_DEBUG_ALL) == 0);
		m_debug->ClearStoredMessages(DXGI_DEBUG_ALL);
	}

	void c_gpu_fixture::check_device() {
		if (!m_layer)
			return;
		if (m_dx11)
			check_device_messages<ID3D11InfoQueue, D3D11_MESSAGE>(m_dx11.Get(), D3D11_MESSAGE_SEVERITY_WARNING);
		if (m_dx12)
			check_device_messages<ID3D12InfoQueue, D3D12_MESSAGE>(m_dx12.Get(), D3D12_MESSAGE_SEVERITY_WARNING);
	}

	void c_gpu_fixture::dump_failure() noexcept {
		// neither queue may mask the original failure or the other queue
		try {
			check_device();
		} catch (...) {
			std::fprintf(stderr, "D3D queue check failed during unwind\n");
		}
		try {
			check_dxgi();
		} catch (...) {
			std::fprintf(stderr, "DXGI queue check failed during unwind\n");
		}
	}

	bool c_gpu_fixture::finish_capture() {
		detach();
		FGUI_CHECK(IsWindow(m_hwnd.get()) && !IsWindowVisible(m_hwnd.get()));
		if (m_queue)
			wait("shutdown");
		m_swapchain.Reset();
		m_queue.Reset();
		m_heap.Reset();
		m_fence.Reset();
		if (m_dx11) {
			m_context->ClearState();
			m_context->Flush();
			m_context.Reset();
			FGUI_HR(m_dx11->GetDeviceRemovedReason());
		} else {
			FGUI_HR(m_dx12->GetDeviceRemovedReason());
		}
		check_device();
		m_dx11.Reset();
		m_dx12.Reset();
		m_hwnd.reset();
		check_dxgi();
		return m_layer && m_debug;
	}

	void c_gpu_fixture::finish() {
		if (!finish_capture())
			FGUI_SKIP("rendered but missing D3D or DXGI debug layer (see layer flags)");
	}
}
