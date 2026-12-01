#include "pch.h"
#include "user_swapchain.h"

static void throw_on_failure(HRESULT hr, const char* what) {
	if (FAILED(hr))
		throw std::runtime_error(std::string("Failed to ") + what + ", HRESULT: " + std::to_string(hr));
}

static D3D12_RESOURCE_BARRIER transition(ID3D12Resource* resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
	D3D12_RESOURCE_BARRIER barrier{};
	barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
	barrier.Transition.pResource = resource;
	barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
	barrier.Transition.StateBefore = before;
	barrier.Transition.StateAfter = after;
	return barrier;
}

c_user_swapchain::~c_user_swapchain() {
	if (m_queue && m_fence && m_fence_event)
		wait_for_gpu();

	if (m_fence_event)
		CloseHandle(m_fence_event);
}

void c_user_swapchain::create(HWND hwnd, UINT buffer_count) {
#ifdef _DEBUG
	ComPtr<ID3D12Debug> debug;
	if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug))))
		debug->EnableDebugLayer();
#endif

	ComPtr<IDXGIFactory2> factory;
	throw_on_failure(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)), "create the dxgi factory");
	throw_on_failure(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&m_device)), "create the device");

	D3D12_COMMAND_QUEUE_DESC queue_desc{};
	queue_desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
	throw_on_failure(m_device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&m_queue)), "create the command queue");

	RECT client{};
	GetClientRect(hwnd, &client);

	// premultiplied alpha needs a composition swapchain, an hwnd one ignores the alpha channel
	DXGI_SWAP_CHAIN_DESC1 desc{};
	desc.Width = static_cast<UINT>((std::max)(client.right, 1L));
	desc.Height = static_cast<UINT>((std::max)(client.bottom, 1L));
	desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
	desc.SampleDesc.Count = 1;
	desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
	desc.BufferCount = buffer_count;
	desc.Scaling = DXGI_SCALING_STRETCH;
	desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
	desc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;

	ComPtr<IDXGISwapChain1> swapchain1;
	throw_on_failure(factory->CreateSwapChainForComposition(m_queue.Get(), &desc, nullptr, &swapchain1), "create the composition swapchain");
	throw_on_failure(swapchain1.As(&m_swapchain), "query IDXGISwapChain3");

	throw_on_failure(DCompositionCreateDevice(nullptr, IID_PPV_ARGS(&m_dcomp_device)), "create the DirectComposition device");
	throw_on_failure(m_dcomp_device->CreateTargetForHwnd(hwnd, TRUE, &m_dcomp_target), "create the DirectComposition target");
	throw_on_failure(m_dcomp_device->CreateVisual(&m_dcomp_visual), "create the DirectComposition visual");
	throw_on_failure(m_dcomp_visual->SetContent(m_swapchain.Get()), "set the visual's content");
	throw_on_failure(m_dcomp_target->SetRoot(m_dcomp_visual.Get()), "set the root visual");
	throw_on_failure(m_dcomp_device->Commit(), "commit the DirectComposition tree");

	D3D12_DESCRIPTOR_HEAP_DESC heap_desc{};
	heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
	heap_desc.NumDescriptors = 1;
	throw_on_failure(m_device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&m_rtv_heap)), "create the rtv heap");

	throw_on_failure(m_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&m_allocator)), "create the command allocator");
	throw_on_failure(m_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, m_allocator.Get(), nullptr, IID_PPV_ARGS(&m_list)), "create the command list");
	throw_on_failure(m_list->Close(), "close the command list");

	throw_on_failure(m_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_fence)), "create the fence");
	m_fence_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
	if (!m_fence_event)
		throw std::runtime_error("Failed to create the fence event");
}

void c_user_swapchain::clear() {
	ComPtr<ID3D12Resource> buffer;
	if (FAILED(m_swapchain->GetBuffer(m_swapchain->GetCurrentBackBufferIndex(), IID_PPV_ARGS(&buffer))))
		return;

	const D3D12_CPU_DESCRIPTOR_HANDLE rtv = m_rtv_heap->GetCPUDescriptorHandleForHeapStart();
	m_device->CreateRenderTargetView(buffer.Get(), nullptr, rtv);

	// present waited for the last frame, so the allocator is free
	if (FAILED(m_allocator->Reset()) || FAILED(m_list->Reset(m_allocator.Get(), nullptr)))
		return;

	const D3D12_RESOURCE_BARRIER to_target = transition(buffer.Get(), D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
	m_list->ResourceBarrier(1, &to_target);

	const float transparent[4] = { 0.f, 0.f, 0.f, 0.f };
	m_list->ClearRenderTargetView(rtv, transparent, 0, nullptr);

	const D3D12_RESOURCE_BARRIER to_present = transition(buffer.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
	m_list->ResourceBarrier(1, &to_present);

	if (FAILED(m_list->Close()))
		return;

	ID3D12CommandList* lists[] = { m_list.Get() };
	m_queue->ExecuteCommandLists(1, lists);
}

void c_user_swapchain::present() {
	throw_on_failure(m_swapchain->Present(1, 0), "present the swapchain");
	throw_on_failure(wait_for_gpu(), "wait for the presented frame");
}

void c_user_swapchain::resize(UINT width, UINT height) {
	throw_on_failure(wait_for_gpu(), "wait for the gpu before resizing");
	throw_on_failure(m_swapchain->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0), "resize the swapchain buffers");
}

bool c_user_swapchain::has_size(UINT width, UINT height) const {
	DXGI_SWAP_CHAIN_DESC1 desc{};
	return SUCCEEDED(m_swapchain->GetDesc1(&desc)) && desc.Width == width && desc.Height == height;
}

HRESULT c_user_swapchain::wait_for_gpu() {
	HRESULT hr = m_queue->Signal(m_fence.Get(), ++m_fence_value);
	if (FAILED(hr))
		return hr;

	if (m_fence->GetCompletedValue() < m_fence_value) {
		hr = m_fence->SetEventOnCompletion(m_fence_value, m_fence_event);
		if (FAILED(hr))
			return hr;

		if (WaitForSingleObject(m_fence_event, INFINITE) == WAIT_FAILED)
			return HRESULT_FROM_WIN32(GetLastError());
	}

	// a removed device completes every fence with UINT64_MAX
	return m_device->GetDeviceRemovedReason();
}
