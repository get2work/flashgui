#pragma once
#include <d3d12.h>
#include <wrl/client.h>
#include <new>

namespace fgui {
	class c_dx12_backend;
	struct s_frame_resource;
}

namespace fgui::tests::resize_probe {
	[[noreturn]] void stop(const char* site);
	HRESULT checked(const char* site, HRESULT hr);
	void targets(c_dx12_backend& backend);
	void shrinking(c_dx12_backend& backend, size_t index);
	void resolving(c_dx12_backend& backend, UINT64 completed_value);
	void samples_released(c_dx12_backend& backend);
	void construction_failed();
	void starting_slot(size_t index);
	bool inject(const char* site);
	void created(const char* site, void* object);

	template <typename t, typename t_call>
	HRESULT construct(const char* site, Microsoft::WRL::ComPtr<t>& output, t_call call) {
		if (inject(site)) {
			// model the WRL output parameter releasing any previous blob
			output.Reset();
			return E_FAIL;
		}
		const HRESULT hr = checked(site, call());
		created(site, output.Get());
		return hr;
	}

	HRESULT initial_close(ID3D12GraphicsCommandList* list);
	void mapped(ID3D12Resource* heap, UINT8* ptr, size_t size);
	HANDLE new_event(bool upload);
	void close_event(HANDLE event, bool upload);
	void building(const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc);
	void built(ID3D12PipelineState* pso, const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc);

	void frame(const char* site);
	ID3D12GraphicsCommandList* command(ID3D12GraphicsCommandList* list, const char* site);
	void slot(const s_frame_resource& resource, bool reset, ID3D12PipelineState* pso = nullptr);
	void before_upload(c_dx12_backend& backend);
	void execute(c_dx12_backend& backend, ID3D12CommandList* list, bool upload);
	HRESULT signal(const s_frame_resource& resource, ID3D12CommandQueue* queue);
	HRESULT marker(c_dx12_backend& backend, bool flush);
	void wait(HANDLE event, const char* site);
	bool completed(c_dx12_backend& backend, bool success, bool flush);
	void flushed(c_dx12_backend& backend, bool success, const char* site);
	void host_completed(const char* site, ID3D12Device* device, ID3D12Fence* fence, UINT64 required);
}
