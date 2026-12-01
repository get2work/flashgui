#pragma once
#include <wrl.h>
#include <d3d12.h>
#include <algorithm>
#include <iostream>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace fgui {
	// one per back buffer. the frame path reports HRESULTs instead of throwing, it runs inside a host's Present
	struct s_frame_resource {
		ComPtr<ID3D12CommandAllocator> command_allocator;
		ComPtr<ID3D12GraphicsCommandList> command_list;
		ComPtr<ID3D12Fence> fence;
		UINT64 fence_value = 0;
		HANDLE fence_event = nullptr;

		// instance stream upload heap, grown on demand
		ComPtr<ID3D12Resource> upload_heap;
		UINT8* upload_ptr = nullptr;
		size_t upload_size = 0;
		size_t upload_cursor = 0;
		D3D12_GPU_VIRTUAL_ADDRESS upload_gpu_base = 0;

		// heaps a grow replaced, this frame's list may still read them, so they live until the next reset
		std::vector<ComPtr<ID3D12Resource>> retired_heaps;

		static inline size_t align_up(size_t v, size_t a) { return (v + (a - 1)) & ~(a - 1); }

		size_t remaining(size_t alignment) const {
			const size_t off = align_up(upload_cursor, alignment);
			return off < upload_size ? upload_size - off : 0;
		}

		// 0 when it does not fit, grow first
		D3D12_GPU_VIRTUAL_ADDRESS push_bytes(const void* data, size_t size_bytes, size_t alignment = 16) {
			const size_t off = align_up(upload_cursor, alignment);

			if (!upload_ptr || off + size_bytes > upload_size)
				return 0;

			memcpy(upload_ptr + off, data, size_bytes);
			upload_cursor = off + size_bytes;

			return upload_gpu_base + off;
		}

		// initialize the frame resource, creating command allocators, command lists, fences, and upload heaps.
		// the heap size is the size of the upload heap in bytes.
		void initialize(ComPtr<ID3D12Device> device, D3D12_COMMAND_LIST_TYPE type, size_t heap_size) {

			if (FAILED(device->CreateCommandAllocator(type, IID_PPV_ARGS(&command_allocator)))) {
				throw std::runtime_error("Failed to create command allocator");
			}

			if (FAILED(device->CreateCommandList(0, type, command_allocator.Get(), nullptr, IID_PPV_ARGS(&command_list)))) {
				throw std::runtime_error("Failed to create command list");
			}

			// command lists are created in the recording state, reset expects a closed one
			if (FAILED(command_list->Close())) {
				throw std::runtime_error("Failed to close the new command list");
			}

			if (FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)))) {
				throw std::runtime_error("Failed to create fence");
			}

			if (FAILED(create_upload_heap(device.Get(), heap_size))) {
				throw std::runtime_error("Failed to create upload heap");
			}

			fence_value = 0;
			fence_event = CreateEvent(nullptr, FALSE, FALSE, nullptr);

			if (!fence_event) {
				throw std::runtime_error("Failed to create fence event");
			}
		}

		// replaces the heap only once the new one is created and mapped
		HRESULT create_upload_heap(ID3D12Device* device, size_t size) {
			D3D12_HEAP_PROPERTIES heap_props = {};
			heap_props.Type = D3D12_HEAP_TYPE_UPLOAD;

			D3D12_RESOURCE_DESC desc = {};
			desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
			desc.Width = size;
			desc.Height = 1;
			desc.DepthOrArraySize = 1;
			desc.MipLevels = 1;
			desc.SampleDesc.Count = 1;
			desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

			ComPtr<ID3D12Resource> heap;
			HRESULT hr = device->CreateCommittedResource(&heap_props, D3D12_HEAP_FLAG_NONE, &desc,
				D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&heap));
			if (FAILED(hr))
				return hr;

			// upload heaps stay mapped for their whole life
			UINT8* ptr = nullptr;
			hr = heap->Map(0, nullptr, reinterpret_cast<void**>(&ptr));
			if (FAILED(hr))
				return hr;
			if (!ptr)
				return E_POINTER;

			upload_heap = heap;
			upload_ptr = ptr;
			upload_size = size;
			upload_cursor = 0;
			upload_gpu_base = upload_heap->GetGPUVirtualAddress();
			return S_OK;
		}

		// a heap that holds at least min_size from its start, the old one is retired until the next reset
		HRESULT grow(ID3D12Device* device, size_t min_size) {
			const size_t size = align_up((std::max)(min_size, upload_size * 2), 64 * 1024);

			ComPtr<ID3D12Resource> old_heap = upload_heap;
			HRESULT hr = create_upload_heap(device, size);
			if (SUCCEEDED(hr) && old_heap)
				retired_heaps.push_back(old_heap);

			return hr;
		}

		void release() {
			// unmapping is implicit in the release
			upload_heap.Reset();
			upload_ptr = nullptr;
			upload_size = 0;
			upload_cursor = 0;
			retired_heaps.clear();

			command_allocator.Reset();
			command_list.Reset();

			fence.Reset();
			fence_value = 0;

			if (fence_event) {
				CloseHandle(fence_event);
				fence_event = nullptr;
			}
		}

		// only after wait_for_gpu, the allocator and the retired heaps must be idle
		HRESULT reset(ID3D12PipelineState* pso) {
			retired_heaps.clear();
			upload_cursor = 0;

			HRESULT hr = command_allocator->Reset();
			if (FAILED(hr))
				return hr;

			return command_list->Reset(command_allocator.Get(), pso);
		}

		HRESULT wait_for_gpu() const {
			if (!fence || fence->GetCompletedValue() >= fence_value)
				return S_OK;

			HRESULT hr = fence->SetEventOnCompletion(fence_value, fence_event);
			if (FAILED(hr))
				return hr;

			WaitForSingleObject(fence_event, INFINITE);
			return S_OK;
		}

		// the value only counts once it was signalled, wait_for_gpu would block forever on one that never was
		HRESULT signal(ID3D12CommandQueue* command_queue) {
			HRESULT hr = command_queue->Signal(fence.Get(), fence_value + 1);
			if (SUCCEEDED(hr))
				++fence_value;
			return hr;
		}
	};
}
