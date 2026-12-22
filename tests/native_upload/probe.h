#pragma once
#include <d3d12.h>

namespace fgui {
	class c_dx12_backend;
}

namespace fgui::tests::upload_probe {
	enum class issue { upload, flush, frame, host };

	[[noreturn]] void stop(const char* site) noexcept;
	void creating(const c_dx12_backend& backend, bool list) noexcept;
	HRESULT construction(c_dx12_backend& backend) noexcept;
	void startup(c_dx12_backend& backend) noexcept;
	void attempt(UINT slot, UINT width, UINT height, const unsigned char* pixels) noexcept;
	void allocation(bool staging, UINT slot) noexcept;
	void other_list(ID3D12CommandAllocator* allocator, ID3D12GraphicsCommandList* list) noexcept;
	void latch() noexcept;
	void reporting(const char* message) noexcept;
	void maps(bool rollback, bool valid) noexcept;
	void prepare(ID3D12Resource* staging, ID3D12Resource* destination, UINT slot) noexcept;
	HRESULT reset_allocator(ID3D12CommandAllocator* allocator) noexcept;
	HRESULT reset_list(ID3D12GraphicsCommandList* list, ID3D12CommandAllocator* allocator) noexcept;
	bool update(ID3D12GraphicsCommandList* list, ID3D12Resource* destination, ID3D12Resource* staging) noexcept;
	void barrier(ID3D12GraphicsCommandList* list, ID3D12Resource* destination) noexcept;
	HRESULT close(ID3D12GraphicsCommandList* list, bool cleanup) noexcept;
	void execute(issue kind, ID3D12CommandQueue* queue, ID3D12CommandList** lists) noexcept;
	HRESULT signal(issue kind, ID3D12CommandQueue* queue, ID3D12Fence* fence, UINT64 value) noexcept;
	void wait(ID3D12Fence* fence, UINT64 value) noexcept;
	void publish(ID3D12Resource* destination, UINT slot, D3D12_CPU_DESCRIPTOR_HANDLE cpu) noexcept;
	D3D12_GPU_DESCRIPTOR_HANDLE bind(UINT slot, D3D12_GPU_DESCRIPTOR_HANDLE gpu) noexcept;
	void commit(ID3D12Resource* destination, UINT slot) noexcept;
	void destroy(c_dx12_backend& backend) noexcept;
}
