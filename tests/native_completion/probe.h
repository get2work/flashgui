#pragma once
#include <d3d12.h>

namespace fgui {
	class c_dx12_backend;
	struct s_frame_resource;
}

namespace fgui::tests::completion_probe {
	enum class issue { host, frame, upload, flush };
	enum class caller { wait, release, shutdown };

	[[noreturn]] void stop(const char* site) noexcept;
	void diagnostic(HRESULT hr, const char* action, bool sent) noexcept;
	HRESULT close(issue kind, ID3D12GraphicsCommandList* list) noexcept;
	void execute(issue kind, ID3D12CommandQueue* queue, ID3D12CommandList** lists) noexcept;
	HRESULT host_signal(const char* operation, UINT64 value) noexcept;
	void resize(UINT count, UINT width, UINT height, DXGI_FORMAT format) noexcept;
	HRESULT signal(issue kind, ID3D12CommandQueue* queue, ID3D12Fence* fence, UINT64 old) noexcept;
	UINT64 read(ID3D12Fence* fence, UINT64 value, HANDLE event) noexcept;
	HRESULT registration(ID3D12Fence* fence, UINT64 value, HANDLE event) noexcept;
	DWORD wake(HANDLE event) noexcept;
	void acquire() noexcept;
	HRESULT waited(const s_frame_resource& slot, HRESULT hr) noexcept;
	void reset(const s_frame_resource& slot) noexcept;
	void draw(ID3D12GraphicsCommandList* list, UINT texture, UINT count) noexcept;
	void targets(c_dx12_backend& backend) noexcept;
	void flushed(caller from, bool success) noexcept;
	void close_event(HANDLE event) noexcept;
	void destruct(c_dx12_backend& backend) noexcept;
	void begin_upload() noexcept;

	struct s_upload_guard {
		ID3D12Resource* m_staging;
		ID3D12Resource* m_destination;
		UINT m_slot;

		s_upload_guard(ID3D12Resource* staging, ID3D12Resource* destination, UINT slot) noexcept;
		bool finish(bool success) noexcept;
		~s_upload_guard() noexcept;
	};
}
