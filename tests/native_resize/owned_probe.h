#pragma once
#include <d3d12.h>
#include <new>
#include <string>

namespace fgui {
	class c_dx12_backend;
	struct s_frame_resource;
}

namespace fgui::tests::owned_probe {
	enum class point { upload, drain, release, shutdown, unload };
	[[noreturn]] void stop(const char* site);
	void worker_result(const std::string& test, const std::string& log, DWORD code);
	HRESULT checked(HRESULT hr, const char* site);
	ID3D12CommandQueue* binding(c_dx12_backend& backend);
	void built(ID3D12PipelineState* pso, const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc);
	void before_resize(c_dx12_backend& backend, UINT width, UINT height);
	void targets(c_dx12_backend& backend);
	bool assign(c_dx12_backend& backend);
	void assigned(c_dx12_backend& backend);
	bool inject(c_dx12_backend& backend, UINT index);
	HRESULT acquired(c_dx12_backend& backend, UINT index, HRESULT hr);
	void view(c_dx12_backend& backend, UINT index, D3D12_CPU_DESCRIPTOR_HANDLE handle);
	void select_target(c_dx12_backend& backend);
	void select_slot(c_dx12_backend& backend);
	void slot(const s_frame_resource& resource, ID3D12PipelineState* pso);
	void sample();
	ID3D12GraphicsCommandList* command(ID3D12GraphicsCommandList* list, const char* site);
	HRESULT discard(ID3D12GraphicsCommandList* list);
	void execute(c_dx12_backend& backend, ID3D12CommandList* list, bool upload);
	HRESULT signal(const s_frame_resource& resource, ID3D12CommandQueue* queue);
	HRESULT marker(c_dx12_backend& backend, bool upload);
	void wait(HANDLE event);
	bool completed(c_dx12_backend& backend, bool ok, point site);
	void teardown(c_dx12_backend& backend);
	void readback(c_dx12_backend& backend);
	HRESULT present(c_dx12_backend& backend, UINT interval, UINT flags);
}
