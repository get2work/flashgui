#include <Windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <DirectXMath.h>
#include <wrl/client.h>
#include <crtdbg.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#undef IID_PPV_ARGS
#define IID_PPV_ARGS(out) out

namespace lab {
	using Microsoft::WRL::ComPtr;
	struct c_window;
	using HWND = c_window*;
	[[noreturn]] void unexpected() { std::abort(); }
	struct s_input {
		UINT w, h;
		UINT64 bytes() const;
	};
	constexpr s_input old{800, 600}, a{1024, 768}, b{640, 480}, c{1280, 960}, wide{1280, 720};
	constexpr UINT64 descriptors = 16448, overlap = 64;
	// synthetic fixed resources (including descriptors) plus two 4-byte-per-pixel targets
	constexpr UINT64 fixed_bytes = 2441280, prior_peak = 6438976, alignment = 65536;
	struct s_calls {
		s_input m_raw{}, m_resize{};
		unsigned m_raw_calls = 0, m_client_reads = 0, m_generation = 0;
		UINT64 m_ask = 0, m_at_admit = 0, m_retired = 0, m_retire_total = 0, m_retire_descriptors = 0;
		UINT64 m_acquired_descriptors = 0;
		bool m_active_at_heap = false, m_packed = false;
		// admit, signal, proof, heap, retire (x), resize, describe, slot, view, bind, close
		char m_order[256]{};
		size_t m_length = 0;
		void event(char call) {
			if (m_length + 1 >= sizeof(m_order)) unexpected();
			m_order[m_length++] = call;
		}
		bool order(const char* calls) const { return !strcmp(m_order, calls); }
		UINT64 m_now = 0, m_pressure = 0;
		s_input m_client = old;
		unsigned m_admits = 0, m_signals = 0, m_proofs = 0, m_heaps = 0, m_resizes = 0, m_gets = 0, m_writes = 0, m_binds = 0, m_fits = 0;
		unsigned m_fail_get = 0;
		bool m_nested = false, m_fail_heap = false, m_fail_resize = false, m_excess = false, m_invalid_index = false;
		UINT64 m_heap_total = 0, m_heap_descriptors = 0, m_resize_total = 0, m_resize_descriptors = 0, m_acquired_total = 0;
		bool m_premature = false;
		UINT64 m_bound = 0;
	} seen;
	UINT64 s_input::bytes() const {
		const UINT64 raw = UINT64(w) * h * 4;
		return 2 * (seen.m_packed ? raw : (raw + alignment - 1) / alignment * alignment);
	}
	UINT64 retained_limit = 1;
	UINT64 retained_bytes() { return seen.m_pressure; }
	struct s_entries_guard { ~s_entries_guard() {} };
	void OutputDebugStringA(const char* text) { if (strstr(text, "size of its window again")) ++seen.m_fits; }
	UINT64 GetTickCount64() { return seen.m_now; }
	void Sleep(DWORD) { unexpected(); }
	DWORD WaitForSingleObject(HANDLE, DWORD) { unexpected(); }
	bool IsWindow(HWND) { unexpected(); }
	bool IsIconic(HWND) { return false; }
	bool GetClientRect(HWND window, RECT* rect) {
		if (!window) unexpected();
		++seen.m_client_reads;
		*rect = {0, 0, LONG(seen.m_client.w), LONG(seen.m_client.h)};
		return true;
	}
#include "common.inc"
	void message(c_window& window, s_input size) {
		seen.m_client = size;
		window.message(SIZE_RESTORED, MAKELPARAM(size.w, size.h));
	}
	void s_fence_event::registered(HRESULT) noexcept { unexpected(); }
	void s_fence_event::woken(bool) noexcept { unexpected(); }

	int live = 0, resources = 0, heaps = 0;
	struct s_ref {
		ULONG refs = 1;
		s_ref() { ++live; }
		virtual ~s_ref() { --live; }
		ULONG AddRef() { return ++refs; }
		ULONG Release() {
			const ULONG left = --refs;
			if (!left) delete this;
			return left;
		}
	};
	struct CD3DX12_RESOURCE_DESC {
		static D3D12_RESOURCE_DESC Tex2D(DXGI_FORMAT format, UINT w, UINT h, UINT16 depth, UINT16 levels, UINT count, UINT quality, D3D12_RESOURCE_FLAGS flags) {
			return {D3D12_RESOURCE_DIMENSION_TEXTURE2D, 0, w, h, depth, levels, format, {count, quality}, D3D12_TEXTURE_LAYOUT_UNKNOWN, flags};
		}
		static D3D12_RESOURCE_DESC Buffer(size_t) { unexpected(); }
	};
	struct CD3DX12_RESOURCE_BARRIER {
		static D3D12_RESOURCE_BARRIER Transition(s_ref*, int, int) { return {}; }
	};
	struct ID3D12Resource : s_ref {
		UINT slot;
		unsigned m_generation = seen.m_generation;
		UINT64 m_view = 0;
		D3D12_RESOURCE_DESC desc;
		ID3D12Resource(UINT i, const DXGI_SWAP_CHAIN_DESC1& chain) : slot(i), desc(CD3DX12_RESOURCE_DESC::Tex2D(
			chain.Format, chain.Width, chain.Height, 1, 1, 1, 0, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET)) { ++resources; }
		~ID3D12Resource() override { --resources; }
		auto GetDesc() { return desc; }
	};
	struct ID3D12DescriptorHeap : s_ref {
		D3D12_DESCRIPTOR_HEAP_DESC desc;
		UINT64 base;
		s_byte_account* m_account;
		UINT64* m_subtotal;
		ID3D12DescriptorHeap(const D3D12_DESCRIPTOR_HEAP_DESC& d, UINT64 addr, s_byte_account* account, UINT64* subtotal)
			: desc(d), base(addr), m_account(account), m_subtotal(subtotal) { ++heaps; }
		~ID3D12DescriptorHeap() override {
			// observe overlap retirement only, not destruction of the final heap at fixture teardown
			if (--heaps) {
				seen.event('x');
				seen.m_retired = base;
				seen.m_retire_total = m_account->m_bytes;
				seen.m_retire_descriptors = *m_subtotal;
			}
		}
		auto GetDesc() { return desc; }
		D3D12_CPU_DESCRIPTOR_HANDLE GetCPUDescriptorHandleForHeapStart() { return {base}; }
	};
	struct ID3D12Fence : s_ref {
		UINT64 point = 0;
		UINT64 GetCompletedValue() { seen.event('p'); ++seen.m_proofs; return point; }
		HRESULT SetEventOnCompletion(UINT64, HANDLE) { unexpected(); }
	};
	struct ID3D12CommandQueue : s_ref {
		HRESULT Signal(ID3D12Fence* fence, UINT64 value) {
			if (value != fence->point + 1) unexpected();
			seen.event('s');
			++seen.m_signals;
			fence->point = value;
			return S_OK;
		}
	};
	struct s_inventory {
		s_byte_account* account;
		UINT64* subtotal;
		std::vector<ComPtr<ID3D12Resource>>* buffers;
		bool* ready;
		c_window* window;
		ComPtr<ID3D12DescriptorHeap>* m_heap;
	};
	struct ID3D12Device : s_ref {
		s_inventory inv{};
		HRESULT GetDeviceRemovedReason() { return S_OK; }
		UINT GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE) { return 32; }
		D3D12_RESOURCE_ALLOCATION_INFO GetResourceAllocationInfo(UINT, UINT, const D3D12_RESOURCE_DESC* desc) {
			const UINT64 bytes = 4 * desc->Width * desc->Height;
			const UINT64 stride = seen.m_packed ? 1 : alignment;
			return {(bytes + stride - 1) & ~(stride - 1), stride};
		}
		HRESULT CreateDescriptorHeap(const D3D12_DESCRIPTOR_HEAP_DESC* desc, ID3D12DescriptorHeap** out) {
			seen.event('h');
			++seen.m_heaps;
			seen.m_active_at_heap = *inv.ready && resources == 2 && inv.buffers->size() == 2;
			seen.m_heap_total = inv.account->m_bytes;
			seen.m_heap_descriptors = *inv.subtotal;
			if (desc->Type != D3D12_DESCRIPTOR_HEAP_TYPE_RTV || desc->NumDescriptors != 2 || desc->Flags) unexpected();
			if (std::exchange(seen.m_fail_heap, false)) {
				*out = nullptr;
				return E_OUTOFMEMORY;
			}
			*out = new ID3D12DescriptorHeap(*desc, 4096ull * (1 + seen.m_heaps), inv.account, inv.subtotal);
			return S_OK;
		}
		void CreateRenderTargetView(ID3D12Resource* buffer, void*, D3D12_CPU_DESCRIPTOR_HANDLE handle) {
			if (!buffer || !*inv.m_heap || handle.ptr != (*inv.m_heap)->base + 32 * buffer->slot || buffer->m_generation != seen.m_generation)
				unexpected();
			seen.event('v');
			buffer->m_view = handle.ptr;
			seen.m_premature |= resources != 2 || !inv.buffers->empty() || *inv.ready;
			++seen.m_writes;
		}
	};
	struct IDXGISwapChain3 {
		s_inventory inv{};
		DXGI_SWAP_CHAIN_DESC1 desc{old.w, old.h, DXGI_FORMAT_R8G8B8A8_UNORM, FALSE, {1, 0}, DXGI_USAGE_RENDER_TARGET_OUTPUT, 2,
			DXGI_SCALING_STRETCH, DXGI_SWAP_EFFECT_FLIP_DISCARD, DXGI_ALPHA_MODE_IGNORE, 0x800};
		HRESULT ResizeBuffers(UINT count, UINT w, UINT h, DXGI_FORMAT format, UINT flags) {
			if (resources || heaps != 1 || count != 2 || format != desc.Format || flags != desc.Flags || !w || !h) unexpected();
			seen.event('r');
			seen.m_resize = {w, h};
			++seen.m_resizes;
			seen.m_resize_total = inv.account->m_bytes;
			seen.m_resize_descriptors = *inv.subtotal;
			if (std::exchange(seen.m_fail_resize, false)) return E_FAIL;
			++seen.m_generation;
			desc.Width = seen.m_excess ? c.w : w;
			desc.Height = seen.m_excess ? c.h : h;
			if (std::exchange(seen.m_nested, false)) message(*inv.window, b);
			return S_OK;
		}
		HRESULT GetDesc1(DXGI_SWAP_CHAIN_DESC1* out) {
			seen.event('d');
			seen.m_acquired_descriptors = *inv.subtotal;
			seen.m_acquired_total = inv.account->m_bytes;
			*out = desc;
			return S_OK;
		}
		HRESULT GetBuffer(UINT index, ID3D12Resource** out) {
			if (index >= 2) unexpected();
			seen.event(index ? '1' : '0');
			if (++seen.m_gets == seen.m_fail_get) return E_FAIL;
			*out = new ID3D12Resource(index, desc);
			return S_OK;
		}
		UINT GetCurrentBackBufferIndex() { return seen.m_invalid_index ? 2 : 1; }
	};
	bool loss_confirmed(ID3D12Device*) { unexpected(); }
	using ID3D12RootSignature = s_ref;
	using ID3D12PipelineState = s_ref;
	struct s_commands : s_ref {
		HRESULT Close() { seen.event('c'); return S_OK; }
		HRESULT Reset(s_commands* = nullptr, s_ref* = nullptr) { return S_OK; }
		void SetDescriptorHeaps(UINT, ID3D12DescriptorHeap**) {}
		void SetGraphicsRootSignature(s_ref*) {}
		void SetGraphicsRoot32BitConstants(UINT, UINT, const void*, UINT) {}
		void RSSetViewports(UINT, D3D12_VIEWPORT*) {}
		void RSSetScissorRects(UINT, D3D12_RECT*) {}
		void ResourceBarrier(UINT, D3D12_RESOURCE_BARRIER*) {}
		void OMSetRenderTargets(UINT, D3D12_CPU_DESCRIPTOR_HANDLE* handle, BOOL, void*) { seen.event('b'); ++seen.m_binds; seen.m_bound = handle->ptr; }
		void ClearRenderTargetView(D3D12_CPU_DESCRIPTOR_HANDLE, const float*, UINT, void*) {}
	};
	struct s_frame_resource {
		std::vector<ComPtr<ID3D12Resource>> retired_heaps;
		ComPtr<s_commands> command_allocator, command_list;
		ComPtr<ID3D12Fence> fence;
		s_fence_event fence_event;
		UINT64 upload_cursor = 0, fence_value = 0, m_fence_done = 0, m_fence_reserved = 0;
		s_frame_resource() { command_allocator.Attach(new s_commands); command_list.Attach(new s_commands); }
		void initialize(ComPtr<ID3D12Device>, int, size_t) { unexpected(); }
		void release() { unexpected(); }
		HRESULT wait_for_gpu(UINT64*) { unexpected(); }
#include "frame.inc"
	};
	struct s_custody_entry {
		struct { bool m_closed = false; c_window* m_window = nullptr; } m_record;
		c_wait_budget* m_budget = nullptr;
		bool pinned = false;
		void pin_module() { pinned = true; }
	};
	struct s_frame_stats { UINT64 m_gpu_wait_ns{}, m_pipeline_binds{}, m_scissor_sets{}, m_pace_wait_ns{}, m_pace{}; };
	struct c_stats_timer { explicit c_stats_timer(UINT64*) {} };
#include "base.inc"
}
namespace fgui = lab;
#include "proof.inc"
namespace lab {
	struct s_failure { const char* reason; };
	void check(bool result, const char* reason) { if (!result) throw s_failure{reason}; }
#include "tracks.inc"
	int passed = 0, caught = 0, failures = 0;
	template<class T>
	void run(const char* label, void (T::*test)(), const char* expected) {
		seen = {};
		rejections = 0;
		last_rejection = capacity_limit::none;
		const char* reason = "ok";
		try {
			T instance;
			(instance.*test)();
		} catch (s_failure result) { reason = result.reason; }
		if (live || resources || heaps || seen.m_signals != seen.m_proofs) unexpected();
		const bool match = !strcmp(reason, expected);
		const bool green = !strcmp(reason, "ok");
		if (!match) ++failures;
		else if (green) ++passed;
		else ++caught;
		std::printf("%s %s expected=%s observed=%s at=%llu admit=%u flush=%u heaps=%u resize=%u gets=%u writes=%u binds=%u "
			"ask=%llu generation=%u order=%s\n",
			!match ? "FAIL" : green ? "PASS" : "RED", label, expected, reason, seen.m_now, seen.m_admits, seen.m_signals, seen.m_heaps,
			seen.m_resizes, seen.m_gets, seen.m_writes, seen.m_binds, seen.m_ask, seen.m_generation, seen.m_order);
	}
}

#define RUN(track, name, expected) lab::run(#track "/" #name, &lab::track::s_case::name, expected)
int main() {
	lab::crash_without_dialogs();
	std::ostringstream diagnostics;
	auto previous = std::cerr.rdbuf(diagnostics.rdbuf());
	RUN(before, refused, "extra-flush");
	RUN(before, latch_only, "same-latch");
	RUN(before, deadline_only, "readmission");
	RUN(before, pending, "pending-repeat");
	RUN(before, held_refusal, "refused-cache");
	RUN(before, stale, "early-stale");
	RUN(before, nested, "nested-cache");
	RUN(before, normal, "ok");
	RUN(before, late, "prefix-write");
	RUN(before, backoff, "ok");
	RUN(before, liability, "excess-stop");
	RUN(before, growth_late, "growth-prefix");
	RUN(before, growth_refused, "refusal-flush");
	RUN(before, resize_failure, "fallback-prefix");
	std::puts("UNREACHED before/heap_failure no replacement heap call");
#ifdef FGUI_RESIZE_CANDIDATE
	RUN(no_refresh, normal, "refresh");
	RUN(reset_delay, backoff, "delay");
	RUN(stale_charge, growth_context, "growth-retained");
	RUN(readmit_total, growth_refused, "refusal-delta");
	RUN(replace_again, growth_late, "retry-replacement");
	RUN(reuse_on_growth, resize_failure, "retry-fresh-heap");
	RUN(keep_subtotal, heap_failure, "subtotal-rollback");
	RUN(index_mask, liability, "excess-stop");
	RUN(repeat_flush, refused, "extra-flush");
	RUN(early_latch, refused, "same-latch");
	RUN(early_timer, late, "early-stage");
	RUN(forget_refusal, refused, "readmission");
	RUN(forget_refusal, pending, "pending-repeat");
	RUN(ignore_change, changed, "new-size");
	RUN(wrong_key, stale, "request-key");
	RUN(lose_nested, nested, "nested-cache");
	RUN(lose_refused, held_refusal, "refused-cache");
	RUN(prefix, late, "prefix-write");
	RUN(keep_overlap, heap_failure, "heap-rollback");
	RUN(keep_delta, resize_failure, "delta-rollback");
	RUN(uncapped, capped_success, "fallback-cap");
	RUN(late_due, capped_success, "fallback-due");
	RUN(sticky_delay, change_width, "changed-reset");
	RUN(sticky_delay, change_height, "changed-reset");
	RUN(one_dimension, change_height, "changed-capped");
	RUN(one_dimension, change_width, "changed-capped");
	RUN(zero_admit, zero_threshold, "zero-admission");
	RUN(all_growth, below_heap, "boundary-heap");
	RUN(exclude_equal, equal_heap, "boundary-heap");
	RUN(candidate, capped_success, "ok");
	RUN(candidate, change_width, "ok");
	RUN(candidate, change_height, "ok");
	RUN(candidate, zero_threshold, "ok");
	RUN(candidate, below_heap, "ok");
	RUN(candidate, equal_heap, "ok");
	RUN(candidate, refused, "ok");
	RUN(candidate, latch_only, "ok");
	RUN(candidate, deadline_only, "ok");
	RUN(candidate, growth_late, "ok");
	RUN(candidate, growth_refused, "ok");
	RUN(candidate, growth_context, "ok");
	RUN(candidate, pending, "ok");
	RUN(candidate, held_refusal, "ok");
	RUN(candidate, changed, "ok");
	RUN(candidate, stale, "ok");
	RUN(candidate, nested, "ok");
	RUN(candidate, normal, "ok");
	RUN(candidate, late, "ok");
	RUN(candidate, heap_failure, "ok");
	RUN(candidate, resize_failure, "ok");
	RUN(candidate, backoff, "ok");
	RUN(candidate, liability, "ok");
	constexpr int expected_green = 25, expected_red = 41, expected_exit = 0;
#else
	std::puts("UNREACHED candidate and mutations: baseline only");
	constexpr int expected_green = 2, expected_red = 12, expected_exit = 1;
#endif
	std::cerr.rdbuf(previous);
	if (lab::passed != expected_green || lab::caught != expected_red) {
		std::printf("FAIL case totals: required green=%d red=%d, observed green=%d red=%d\n",
			expected_green, expected_red, lab::passed, lab::caught);
		++lab::failures;
	}
	std::printf("green=%d expected-red=%d unexpected=%d\n", lab::passed, lab::caught, lab::failures);
	return lab::failures ? 2 : expected_exit;
}
