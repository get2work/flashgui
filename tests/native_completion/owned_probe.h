#pragma once
#include <d3d12.h>
#include <dxgi1_4.h>
#include <cstdio>
#include <string>

namespace fgui {
	class c_dx12_backend;
	struct s_frame_resource;
}

namespace fgui::tests::owned_probe {
	enum class issue { upload, frame, copy };
	enum class site { release, shutdown, destroy };

	[[noreturn]] void stop(const char* where) noexcept;
	void worker_result(const std::string& test, const std::string& log, DWORD code);
	FILE* trace() noexcept;
	ID3D12CommandQueue* binding(c_dx12_backend& b) noexcept;
	void building(c_dx12_backend& b) noexcept;
	void targets(c_dx12_backend& b) noexcept;
	void resize_request(c_dx12_backend& b, UINT width, UINT height) noexcept;
	void before_resize(c_dx12_backend& b, UINT width, UINT height) noexcept;
	HRESULT resized(HRESULT hr) noexcept;
	void begin_upload(c_dx12_backend& b) noexcept;
	void staging(c_dx12_backend& b, ID3D12Resource* upload, ID3D12Resource* dest, UINT slot) noexcept;
	bool uploaded(c_dx12_backend& b, bool ok) noexcept;
	void publish(c_dx12_backend& b, ID3D12Resource* dest, UINT slot, D3D12_CPU_DESCRIPTOR_HANDLE cpu) noexcept;
	void select(c_dx12_backend& b) noexcept;
	void reset(const s_frame_resource& fr, ID3D12PipelineState* pso) noexcept;
	D3D12_GPU_DESCRIPTOR_HANDLE table(UINT slot, D3D12_GPU_DESCRIPTOR_HANDLE gpu) noexcept;
	void draw(ID3D12GraphicsCommandList* cmd, UINT count) noexcept;
	HRESULT close(issue kind, ID3D12GraphicsCommandList* cmd) noexcept;
	void execute(issue kind, ID3D12CommandQueue* queue, ID3D12CommandList* const* lists) noexcept;
	HRESULT frame_signal(const s_frame_resource& fr, ID3D12CommandQueue* queue) noexcept;
	void copy_target(ID3D12Device* device, IDXGISwapChain3* chain, UINT index, ID3D12Resource* buffer) noexcept;
	HRESULT copy_signal(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12Fence* fence) noexcept;
	HRESULT present(c_dx12_backend& b, UINT interval, UINT flags) noexcept;
	void begin_flush(c_dx12_backend& b, site caller, UINT slot) noexcept;
	HRESULT signal(c_dx12_backend& b, bool flush) noexcept;
	UINT64 completed(c_dx12_backend& b) noexcept;
	HRESULT registration(c_dx12_backend& b) noexcept;
	DWORD wake(c_dx12_backend& b) noexcept;
	void diagnostic(HRESULT hr, const std::string& message) noexcept;
	void returned(c_dx12_backend& b, bool ok) noexcept;
	void boundary(c_dx12_backend& b, site caller) noexcept;
	void credit(c_dx12_backend& b, UINT slot) noexcept;
	void empty_samples(c_dx12_backend& b) noexcept;
	void release_slot(const s_frame_resource& fr) noexcept;
	void close_event(HANDLE event) noexcept;
	void teardown(c_dx12_backend& b) noexcept;
	void destructor(c_dx12_backend& b, bool leaving) noexcept;
}
