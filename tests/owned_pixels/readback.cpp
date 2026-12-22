#include "readback.h"
#include "../test.h"
#include <flashgui.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>

namespace {
	using namespace fgui::tests;
	constexpr ULONGLONG timeout_ms = 10000;
	c_readback* active = nullptr;

	void check_hr(HRESULT hr, const char* expression, int line) {
		if (FAILED(hr)) {
			std::printf("HRESULT 0x%08lx: %s\n", static_cast<unsigned long>(hr), expression);
			check(false, expression, __FILE__, line);
		}
	}

#define FGUI_HR(call) check_hr((call), #call, __LINE__)

	void log_adapter(IDXGIAdapter* adapter, bool layer) {
		ComPtr<IDXGIAdapter1> adapter1;
		DXGI_ADAPTER_DESC1 desc{};
		FGUI_HR(adapter->QueryInterface(IID_PPV_ARGS(&adapter1)));
		FGUI_HR(adapter1->GetDesc1(&desc));
		std::printf("adapter=%ls software=%d D3D layer=%d\n", desc.Description,
			int((desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0), int(layer));
	}

	// never release the allocator or staging buffer on an unproven submission
	void wait_for_copy(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12Fence* fence) noexcept {
		const auto start = GetTickCount64();
		const auto hr = queue->Signal(fence, 1);
		for (;;) {
			const auto value = fence->GetCompletedValue();
			const auto reason = device->GetDeviceRemovedReason();
			if (hr != S_OK || value == UINT64_MAX || reason != S_OK || GetTickCount64() - start >= timeout_ms) {
				std::fprintf(stderr, "DX12 readback completion failed: signal=0x%08lx completed=%llu removal=0x%08lx\n",
					static_cast<unsigned long>(hr), value, static_cast<unsigned long>(reason));
				std::fflush(stderr);
				std::_Exit(1);
			}
			if (value == 1)
				return;
			Sleep(1);
		}
	}
}

namespace fgui::tests {
	c_readback::c_readback(gpu_api api, UINT buffers, bool composition)
		: m_api(api), m_buffers(buffers), m_composition(composition) {
		FGUI_CHECK(!active);
		const auto hr = DXGIGetDebugInterface1(0, IID_PPV_ARGS(&m_dxgi));
		if (hr != DXGI_ERROR_SDK_COMPONENT_MISSING && hr != E_NOINTERFACE && hr != HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND))
			FGUI_HR(hr);
		active = this;
	}

	c_readback::~c_readback() {
		active = nullptr;
	}

	void c_readback::check_messages() const {
		if (m_dx12) {
			const auto count = m_dx12->GetNumStoredMessages();
			for (UINT64 i = 0; i < count; ++i) {
				SIZE_T size = 0;
				FGUI_HR(m_dx12->GetMessage(i, nullptr, &size));
				std::vector<BYTE> bytes(size);
				auto message = reinterpret_cast<D3D12_MESSAGE*>(bytes.data());
				FGUI_HR(m_dx12->GetMessage(i, message, &size));
				if (message->Severity <= D3D12_MESSAGE_SEVERITY_WARNING) {
					std::printf("DX12 #%d: %s\n", int(message->ID), message->pDescription);
					FGUI_CHECK(false);
				}
			}
			FGUI_CHECK(!m_dx12->GetNumMessagesDiscardedByMessageCountLimit());
		}
		if (m_dxgi) {
			const auto count = m_dxgi->GetNumStoredMessages(DXGI_DEBUG_ALL);
			for (UINT64 i = 0; i < count; ++i) {
				SIZE_T size = 0;
				FGUI_HR(m_dxgi->GetMessage(DXGI_DEBUG_ALL, i, nullptr, &size));
				std::vector<BYTE> bytes(size);
				auto message = reinterpret_cast<DXGI_INFO_QUEUE_MESSAGE*>(bytes.data());
				FGUI_HR(m_dxgi->GetMessage(DXGI_DEBUG_ALL, i, message, &size));
				if (message->Severity <= DXGI_INFO_QUEUE_MESSAGE_SEVERITY_WARNING) {
					std::printf("DXGI #%d: %s\n", message->ID, message->pDescription);
					FGUI_CHECK(false);
				}
			}
			FGUI_CHECK(!m_dxgi->GetNumMessagesDiscardedByMessageCountLimit(DXGI_DEBUG_ALL));
		}
	}

	void c_readback::prepare(IDXGISwapChain* swapchain, gpu_api api) {
		FGUI_CHECK(api == m_api && swapchain);
		ComPtr<IDXGISwapChain1> chain;
		FGUI_HR(swapchain->QueryInterface(IID_PPV_ARGS(&chain)));
		FGUI_HR(chain->GetDesc1(&m_desc));
		RECT client{};
		FGUI_CHECK(GetClientRect(window->handle, &client) && client.right >= 96 && client.bottom >= 64);
		FGUI_CHECK(m_desc.Width == UINT(client.right) && m_desc.Height == UINT(client.bottom));
		FGUI_CHECK(m_desc.Width == window->width && m_desc.Height == window->height);
		FGUI_CHECK(m_desc.BufferCount == m_buffers && m_desc.SampleDesc.Count == 1 && !m_desc.Stereo);
		FGUI_CHECK(m_desc.Format == (m_composition && api == gpu_api::dx11 ? DXGI_FORMAT_B8G8R8A8_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM));
		if (m_composition) {
			FGUI_CHECK(m_desc.AlphaMode == DXGI_ALPHA_MODE_PREMULTIPLIED);
		} else {
			HWND hwnd = nullptr;
			FGUI_HR(chain->GetHwnd(&hwnd));
			FGUI_CHECK(hwnd == window->handle);
			FGUI_CHECK(m_desc.AlphaMode == DXGI_ALPHA_MODE_UNSPECIFIED || m_desc.AlphaMode == DXGI_ALPHA_MODE_IGNORE);
		}
		if (!m_samples)
			std::printf("DX%d %ux%u dpi=%u buffers=%u format=%u alpha=%u DXGI queue=%d\n", api == gpu_api::dx11 ? 11 : 12,
				m_desc.Width, m_desc.Height, GetDpiForWindow(window->handle), m_buffers, UINT(m_desc.Format), UINT(m_desc.AlphaMode), int(m_dxgi != nullptr));
		m_frame.resize(size_t(m_desc.Width) * m_desc.Height);
	}

	bool c_readback::copy_rows(const void* data, size_t pitch) noexcept {
		static_assert(sizeof(rgba) == 4);
		const auto bytes = size_t(m_desc.Width) * sizeof(rgba);
		if (!data || pitch < bytes)
			return false;
		for (UINT y = 0; y < m_desc.Height; ++y)
			std::memcpy(m_frame.data() + size_t(y) * m_desc.Width, static_cast<const BYTE*>(data) + y * pitch, bytes);
		if (m_desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM)
			for (auto& pixel : m_frame)
				std::swap(pixel[0], pixel[2]);
		return true;
	}

	void read_owned_dx11(IDXGISwapChain* swapchain) {
		FGUI_CHECK(active);
		active->prepare(swapchain, gpu_api::dx11);
		ComPtr<ID3D11Device> device;
		ComPtr<ID3D11DeviceContext> context;
		FGUI_HR(swapchain->GetDevice(IID_PPV_ARGS(&device)));
		device->GetImmediateContext(&context);
		if (!active->m_samples) {
			ComPtr<IDXGIDevice> dxgi;
			ComPtr<IDXGIAdapter> adapter;
			FGUI_HR(device.As(&dxgi));
			FGUI_HR(dxgi->GetAdapter(&adapter));
			log_adapter(adapter.Get(), (device->GetCreationFlags() & D3D11_CREATE_DEVICE_DEBUG) != 0);
		}

		ComPtr<ID3D11Texture2D> buffer, staging;
		FGUI_HR(swapchain->GetBuffer(0, IID_PPV_ARGS(&buffer)));
		D3D11_TEXTURE2D_DESC desc{};
		buffer->GetDesc(&desc);
		const auto& expected = active->m_desc;
		FGUI_CHECK(desc.Width == expected.Width && desc.Height == expected.Height && desc.Format == expected.Format);
		desc.Usage = D3D11_USAGE_STAGING;
		desc.BindFlags = desc.MiscFlags = 0;
		desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		FGUI_HR(device->CreateTexture2D(&desc, nullptr, &staging));
		context->CopyResource(staging.Get(), buffer.Get());
		context->Flush();
		D3D11_MAPPED_SUBRESOURCE mapped{};
		const auto start = GetTickCount64();
		for (;;) {
			const auto hr = context->Map(staging.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
			if (hr == S_OK)
				break;
			FGUI_HR(device->GetDeviceRemovedReason());
			FGUI_CHECK(hr == DXGI_ERROR_WAS_STILL_DRAWING && GetTickCount64() - start < timeout_ms);
			Sleep(1);
		}
		const auto copied = active->copy_rows(mapped.pData, mapped.RowPitch);
		context->Unmap(staging.Get(), 0);
		FGUI_CHECK(copied);
		FGUI_HR(device->GetDeviceRemovedReason());
		++active->m_samples;
	}

	void read_owned_dx12(IDXGISwapChain* swapchain, ID3D12Device* device, ID3D12CommandQueue* queue) {
		FGUI_CHECK(active && device && queue && queue->GetDesc().Type == D3D12_COMMAND_LIST_TYPE_DIRECT);
		active->prepare(swapchain, gpu_api::dx12);
		if (!active->m_samples) {
			ComPtr<IDXGIFactory4> factory;
			ComPtr<IDXGIAdapter1> adapter;
			FGUI_HR(swapchain->GetParent(IID_PPV_ARGS(&factory)));
			FGUI_HR(factory->EnumAdapterByLuid(device->GetAdapterLuid(), IID_PPV_ARGS(&adapter)));
			const auto hr = device->QueryInterface(IID_PPV_ARGS(&active->m_dx12));
			if (hr != E_NOINTERFACE)
				FGUI_HR(hr);
			log_adapter(adapter.Get(), active->m_dx12 != nullptr);
		}

		ComPtr<IDXGISwapChain3> chain;
		FGUI_HR(swapchain->QueryInterface(IID_PPV_ARGS(&chain)));
		const auto index = chain->GetCurrentBackBufferIndex();
		FGUI_CHECK(index < active->m_buffers);
		ComPtr<ID3D12Resource> buffer, staging;
		FGUI_HR(chain->GetBuffer(index, IID_PPV_ARGS(&buffer)));
		const auto desc = buffer->GetDesc();
		const auto& expected = active->m_desc;
		FGUI_CHECK(desc.Width == expected.Width && desc.Height == expected.Height && desc.Format == expected.Format);
		D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout{};
		D3D12_RESOURCE_DESC copy{};
		device->GetCopyableFootprints(&desc, 0, 1, 0, &layout, nullptr, nullptr, &copy.Width);
		const auto pitch = layout.Footprint.RowPitch;
		FGUI_CHECK(!layout.Offset && layout.Footprint.Height == desc.Height && layout.Footprint.Width == desc.Width);
		FGUI_CHECK(copy.Width != UINT64_MAX && copy.Width >= UINT64(desc.Height - 1) * pitch + desc.Width * sizeof(rgba));
		copy.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
		copy.Height = copy.DepthOrArraySize = copy.MipLevels = 1;
		copy.SampleDesc.Count = 1;
		copy.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
		D3D12_HEAP_PROPERTIES heap{};
		heap.Type = D3D12_HEAP_TYPE_READBACK;
		FGUI_HR(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &copy,
			D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&staging)));

		ComPtr<ID3D12Fence> fence;
		ComPtr<ID3D12CommandAllocator> allocator;
		ComPtr<ID3D12GraphicsCommandList> commands;
		FGUI_HR(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)));
		FGUI_HR(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)));
		FGUI_HR(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&commands)));
		D3D12_RESOURCE_BARRIER barrier{};
		barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
		barrier.Transition.pResource = buffer.Get();
		barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
		barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
		commands->ResourceBarrier(1, &barrier);
		D3D12_TEXTURE_COPY_LOCATION src{}, dst{};
		src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
		src.pResource = buffer.Get();
		dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
		dst.pResource = staging.Get();
		dst.PlacedFootprint = layout;
		commands->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
		std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
		commands->ResourceBarrier(1, &barrier);
		FGUI_HR(commands->Close());
		ID3D12CommandList* lists[] = { commands.Get() };
		queue->ExecuteCommandLists(1, lists);
		wait_for_copy(device, queue, fence.Get());

		void* data = nullptr;
		FGUI_HR(staging->Map(0, nullptr, &data));
		const auto copied = active->copy_rows(data, pitch);
		const D3D12_RANGE no_writes{};
		staging->Unmap(0, &no_writes);
		FGUI_CHECK(copied);
		FGUI_HR(device->GetDeviceRemovedReason());
		++active->m_samples;
	}
}
