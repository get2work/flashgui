#pragma once
#include <d3d11.h>
#include <d3d12.h>

namespace fgui::tests::probe {
	ID3D11DeviceContext* checked(ID3D11DeviceContext* context);
	ID3D12CommandAllocator* checked(ID3D12CommandAllocator* allocator);
	ID3D12GraphicsCommandList* checked(ID3D12GraphicsCommandList* list);
	HRESULT finish(ID3D11DeviceContext* context, ID3D11CommandList** commands, bool discard);
	HRESULT close(ID3D12GraphicsCommandList* list, ID3D12CommandAllocator* allocator, bool discard);
	void before_deferred();
	void before_target(UINT index);
	void before_reset();
#if defined(FLASHGUI_TEST_RESET)
	void before_wait();
	void before_targets();
	void before_diagnostic(HRESULT hr, const char* what);
	void before_sample();
	HRESULT observe_present(HRESULT hr);
	bool completed(bool ok, ID3D12Fence* fence, UINT64 value, bool flush);
#endif
#if defined(FLASHGUI_TEST_RESET_BEFORE) || defined(FLASHGUI_TEST_RESET)
	HRESULT waited(HRESULT hr, ID3D12Fence* fence, UINT64 value);
	HRESULT reset_allocator(ID3D12CommandAllocator* allocator, ID3D12GraphicsCommandList* list);
	HRESULT reset_list(ID3D12GraphicsCommandList* list, ID3D12CommandAllocator* allocator, ID3D12PipelineState* pso);
#endif
	void before_execute();
	void before_signal();
	HRESULT signaled(HRESULT hr);
	void before_present();
}
