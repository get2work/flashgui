#pragma once
#include <Windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <bitset>
#include <cstdint>
#include <type_traits>
#include <vector>

#include "dx12_frame_resource.h"
#include "include/flashgui/handles.h"

using Microsoft::WRL::ComPtr;

namespace fgui {
	class c_wait_budget;
	class c_window;
	struct s_hosted_inventory;

	struct s_byte_account {
		UINT64 m_bytes = 0;
		UINT64 m_peak_bytes = 0;
		UINT64 m_limit = 0; // 0 while no limit applies, in every mode that has no custody entry
		UINT64 m_rejections = 0;
		capacity_limit m_last_rejection = capacity_limit::none;

		// asked before anything is created, flushed or released for it. charges nothing, and is the only comparison with a limit
		bool admit(UINT64 bytes) noexcept;

		// admit refused these bytes for an image or font: the smallest such request is worth another try once it fits
		void await_room(UINT64 bytes) noexcept;

		// a texture failed for another reason, a full table or an error: worth another try once one is freed
		void await_free() noexcept { m_free_awaited = true; }

		// whether a freed texture advances texture_free_count. not while only room is awaited, a program that replaces an image
		// in every frame would rebuild the refused font each time
		bool counts_free() noexcept { return std::exchange(m_free_awaited, false) || !m_awaited; }

		// how often that was the case, part of texture_free_count. takes the table lock only while a refusal is remembered
		uint32_t retries() const noexcept;

		void charge(UINT64 bytes) noexcept {
			m_bytes += bytes;
			m_peak_bytes = (std::max)(m_peak_bytes, m_bytes);
		}
		void credit(UINT64 bytes) noexcept { m_bytes -= bytes; }

	private:
		UINT64 room() const noexcept;

		bool m_refusal_logged = false;
		bool m_free_awaited = false;
		mutable UINT64 m_awaited = 0; // 0 for none
		mutable uint32_t m_retries = 0;
	};

	// every native object the gpu, a fence or the window system may still use for one context. move-only, nothing the gpu
	// reads depends on its address
	struct s_dx12_inventory : s_byte_account {
		ComPtr<ID3D12Device> device;
		ComPtr<ID3D12CommandQueue> cmd_queue;
		ComPtr<IDXGISwapChain3> own_swapchain; // standalone and the user's window

		std::vector<s_frame_resource> frame_resources; // one per back buffer, indexed by the back buffer index

		// one object per device for every context that builds the same one, each owner keeps its own reference
		ComPtr<ID3D12RootSignature> root_sig; // root signature for the pipeline
		ComPtr<ID3D12PipelineState> pso_triangle; // pipeline state object for triangles

		ComPtr<ID3D12DescriptorHeap> rtv_heap; // render target view heap
		std::vector<ComPtr<ID3D12Resource>> back_buffers; // own swapchain only, an external one's are acquired per frame
		ComPtr<ID3D12Resource> frame_target; // the open frame's back buffer, released once its commands are submitted

		std::vector<ComPtr<ID3D12Resource>> textures;
		std::bitset<texture_capacity + 2> m_pending_destroy; // unloaded, but still in its slot. contained contexts only
		ComPtr<ID3D12DescriptorHeap> srv_heap; // shader visible, one srv per texture slot

		// texture and geometry uploads, never the frame's list, so they are safe between begin_frame and end_frame
		ComPtr<ID3D12CommandAllocator> upload_allocator;
		ComPtr<ID3D12GraphicsCommandList> upload_list;
		ComPtr<ID3D12Fence> upload_fence; // also the queue flush fence
		UINT64 upload_fence_value = 0;
		UINT64 m_upload_reserved = 0; // highest value ever offered to Signal, contained contexts only
		s_fence_event upload_event;

		// persistent quad geometry (uploaded once at init, never changes)
		ComPtr<ID3D12Resource> quad_vb;
		ComPtr<ID3D12Resource> quad_ib;

		struct s_gpu_sample {
			ComPtr<ID3D12QueryHeap> m_heap;
			ComPtr<ID3D12Resource> m_readback;
			const UINT64* m_ticks = nullptr;
			UINT64 m_frequency = 0;
			bool m_failed = false;

			ComPtr<ID3D12Fence> m_fence;
			UINT64 m_fence_value = 0;
			UINT64 m_next_upload = 0;
			uint64_t m_frame_id = 0;

			HRESULT initialize(ID3D12Device* device, ID3D12CommandQueue* queue) noexcept;
		};

		// keep the original fence even if a resize retires its frame resource
		std::array<s_gpu_sample, DXGI_MAX_SWAP_CHAIN_BUFFERS> m_gpu_samples;

		// contained contexts pin a copy's pair before Execute, an issued one stays until its completion is proven
		struct s_pinned_copy {
			ComPtr<ID3D12Resource> m_destination;
			ComPtr<ID3D12Resource> m_staging;
			bool m_issued = false;
		};
		s_pinned_copy m_copy;

		UINT64 m_last_issue = 0; // executes and owned presents, whatever they returned

		// the newest upload_fence value whose Signal returned S_OK and the last issue it covers. a frame fence is signaled
		// before its Present, so it never covers the context
		UINT64 m_committed_value = 0;
		UINT64 m_committed_issue = 0;

		// contained contexts only
		UINT64 m_descriptor_bytes = 0; // estimate, part of m_bytes
		UINT64 m_target_bytes = 0; // estimate for the swapchain's buffers, part of m_bytes

		template <typename fn>
		void each_event(fn&& visit) {
			for (s_frame_resource& fr : frame_resources)
				visit(fr.fence_event);
			visit(upload_event);
		}

		// false while any handle may still be signalled. settles all it can without waiting, error as in s_fence_event::settle
		bool settle_events(HRESULT* error = nullptr) noexcept;

		uint32_t event_count() const noexcept;
		uint32_t resource_count() const noexcept; // buffers and textures

		// releases everything it still holds, users before what they use
		void release_all() noexcept;
	};

	static_assert(!std::is_copy_constructible_v<s_dx12_inventory> && std::is_nothrow_move_assignable_v<s_dx12_inventory>);

	// charged before the allocation it describes, returned unless the allocation stays
	struct s_byte_charge {
		s_byte_account& m_account;
		UINT64 m_bytes;

		s_byte_charge(s_byte_account& account, UINT64 bytes) noexcept : m_account(account), m_bytes(bytes) { m_account.charge(m_bytes); }
		~s_byte_charge() { m_account.credit(m_bytes); }
		s_byte_charge(const s_byte_charge&) = delete;
		s_byte_charge& operator=(const s_byte_charge&) = delete;

		void keep() noexcept { m_bytes = 0; }
	};

	// what an enrolled window's user data points to, so it stays valid when the c_window is gone. disconnecting only stops
	// later messages: a callback that already loaded the pointer has to return first. teardown therefore runs on the owner
	// thread, or on another one only while the owner dispatches nothing
	struct s_window_record {
		HWND m_hwnd = nullptr; // used by the owner thread only, cleared by WM_NCDESTROY only
		std::atomic<c_window*> m_window = nullptr;
		std::atomic<bool> m_issued = false; // from here on a close may not destroy the window
		std::atomic<bool> m_closed = false; // never cleared for this window
		std::atomic<bool> m_destroyed = false; // by its owner or the program, while its context lives
		wchar_t m_class[48] = {}; // names this record, so no other window or linked copy can share the class
		bool m_class_owned = false; // registered for this record, a class of the same name can also be foreign

		// the window procedure of this record's class. knows the window by m_hwnd, never by its user data
		LRESULT dispatch(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);
	};

	enum class custody_phase : uint8_t { free, reserved, active, detached, retained, disposing };

	enum class custody_kind : uint8_t {
		window, // the library's own window, bound to its thread
		hosted  // a host's device. no window and no event, so any thread may dispose of it
	};

	constexpr size_t custody_capacity = 8;
	constexpr size_t custody_events = 33;
	static_assert(DXGI_MAX_SWAP_CHAIN_BUFFERS + 1 <= custody_events);

	// accounts for one enrolled context until its last native object, event handle and window are gone. only the thread that
	// reserved it disposes of what a context with a window leaves here
	struct s_custody_entry {
		custody_phase m_phase = custody_phase::free;
		custody_kind m_kind = custody_kind::window;
		bool m_window_left = false; // the window was reset before the renderer
		uint64_t m_owner = 0;
		HMODULE m_module = nullptr;
		bool m_module_kept = false; // could not be pinned, so its reference is never given back
		BOOLEAN (NTAPI* m_exiting)() = nullptr; // set in a dll only
		s_dx12_inventory* m_inventory = nullptr; // empty until a transfer, as is the next one. an entry has one of them
		s_hosted_inventory* m_hosted = nullptr;
		c_wait_budget* m_budget = nullptr; // on the stack of the call that uses this context now

		// what it holds since a handover or collection pass, 0 before. copied in with the phase, because its owner takes the
		// inventory apart without the table lock
		UINT64 m_bytes = 0;
		uint32_t m_event_count = 0;
		uint32_t m_resource_count = 0;

		s_window_record m_record;
		s_fence_event m_events[custody_events]; // handles that outlived the objects they were registered with, after device loss only

		// 1-based, 0 is no entry
		uint8_t slot() const noexcept;

		bool owned_here() const noexcept;

		// a dll's static destructors at process exit, which run under the loader lock
		bool exiting() const noexcept { return m_exiting && m_exiting(); }

		void activate() noexcept;

		// work that may never be proven has to outlive a host that unloads us
		void pin_module() noexcept;

		/*
		* @param inventory - left empty.
		* @param transfer - keep it here instead of releasing it, without any native call.
		* @param failure - why the context stopped, for the statistics if anything stays.
		* @brief The backend's half of the handover, exactly once. Releasing needs proof that nothing runs any more; a handle
		* that is not settled then, which only a lost device leaves, stays here.
		*/
		void detach_backend(s_dx12_inventory& inventory, bool transfer, context_failure failure) noexcept;

		// the window's half, exactly once. frees the entry when nothing remains
		void detach_window() noexcept;

		// both halves for a hosted context, exactly once. transfer keeps the inventory here without any native call
		void detach_hosted(s_hosted_inventory& inventory, bool transfer) noexcept;
	};

	// one pass over what this thread or any hosted context retained. a hosted setup leaves windows and their events alone,
	// only the next setup with a window on their thread collects them
	void collect_retained(custody_kind collector) noexcept;

	// owns a reservation until the constructed c_window or the hosted backend takes it over
	class c_custody_guard {
	public:
		c_custody_guard() = default;
		c_custody_guard(c_custody_guard&& other) noexcept : m_entry(other.release()) {}
		c_custody_guard& operator=(c_custody_guard&&) = delete;
		~c_custody_guard();

		// collects what a hosted context and, for a window, this thread retained earlier, then takes an entry unless too much is
		// still retained. before any window, window class or hosted resource exists
		bool reserve(custody_kind kind = custody_kind::window);

		// whether reserve failed because of a limit, not of an error
		bool limited() const noexcept { return m_limited; }

		s_custody_entry* get() const noexcept { return m_entry; }
		s_custody_entry* release() noexcept { return std::exchange(m_entry, nullptr); }

	private:
		s_custody_entry* m_entry = nullptr;
		bool m_limited = false;
	};

	// nullptr for slot 0
	s_custody_entry* custody_entry(size_t slot) noexcept;
}
