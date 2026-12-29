#include "hosted_dx12_fixture.h"
#include "test.h"
#include "graphics_card.h"
#include <intrin.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>

// see c_dx12_watch. every table entry gets a small generated piece of code that asks observe() where to go
namespace fgui::tests {
	namespace {
		const void* device_of(ID3D12DeviceChild* object) {
			const c_host_scope host;
			ComPtr<ID3D12Device> device;
			FGUI_CHECK(object->GetDevice(IID_PPV_ARGS(&device)) == S_OK);
			return device.Get();
		}

		thread_local UINT host_depth = 0;
		thread_local bool observing = false;
		thread_local UINT64 refused_result = 0;

		struct s_registers {
			UINT64 m_integer[4];
			__m128 m_float[4];
		};

		struct s_slot {
			native m_table = native::count;
			UINT m_index = 0;
			void* m_original = nullptr;
			const char* m_name = nullptr;
		};
		thread_local const s_slot* current_slot = nullptr;

		UINT64 STDMETHODCALLTYPE refused() { return refused_result; }

		// the executable, or the dll that this file and the library are linked into
		HMODULE own_module() {
			HMODULE module = nullptr;
			GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(&own_module), &module);
			return module;
		}

		bool from_library(const void* address) {
			static const auto base = reinterpret_cast<const BYTE*>(own_module());
			static const auto headers = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
			const auto at = static_cast<const BYTE*>(address);
			return at >= base && at < base + headers->OptionalHeader.SizeOfImage;
		}

		void write_entry(void** address, void* value) {
			DWORD access = 0;
			FGUI_CHECK(VirtualProtect(address, sizeof(void*), PAGE_READWRITE, &access));
			InterlockedExchangePointer(address, value);
			FGUI_CHECK(VirtualProtect(address, sizeof(void*), access, &access));
		}

		// {6e5e1d5c-1f0b-4b0e-9a53-2f3d6c0f9b12}
		constexpr GUID tag_id{ 0x6e5e1d5c, 0x1f0b, 0x4b0e, { 0x9a, 0x53, 0x2f, 0x3d, 0x6c, 0x0f, 0x9b, 0x12 } };

		constexpr UINT slot_counts[] = { 44, 19, 9, 60, 11, 15 };

		// a newer interface has the table of the older one with more behind it. the numbers are the abi's as well
		struct s_newer {
			native m_table;
			IID m_id;
			UINT m_slots;
		};
		const s_newer newer[] = {
			{ native::device, __uuidof(ID3D12Device1), 47 }, { native::device, __uuidof(ID3D12Device2), 48 }, { native::device, __uuidof(ID3D12Device3), 51 },
			{ native::device, __uuidof(ID3D12Device4), 57 }, { native::device, __uuidof(ID3D12Device5), 65 }, { native::device, __uuidof(ID3D12Device6), 66 },
			{ native::device, __uuidof(ID3D12Device7), 68 }, { native::device, __uuidof(ID3D12Device8), 73 }, { native::device, __uuidof(ID3D12Device9), 76 },
			{ native::device, __uuidof(ID3D12Device10), 79 },
			{ native::list, __uuidof(ID3D12GraphicsCommandList1), 66 }, { native::list, __uuidof(ID3D12GraphicsCommandList2), 67 }, { native::list, __uuidof(ID3D12GraphicsCommandList3), 68 },
			{ native::list, __uuidof(ID3D12GraphicsCommandList4), 77 }, { native::list, __uuidof(ID3D12GraphicsCommandList5), 79 }, { native::list, __uuidof(ID3D12GraphicsCommandList6), 80 },
			{ native::list, __uuidof(ID3D12GraphicsCommandList7), 81 },
			{ native::fence, __uuidof(ID3D12Fence1), 12 }, { native::resource, __uuidof(ID3D12Resource1), 16 }, { native::resource, __uuidof(ID3D12Resource2), 17 }
		};

		// how much of an object's table there is to watch
		UINT count_slots(IUnknown* object, native table) {
			UINT count = slot_counts[size_t(table)];
			for (const auto& each : newer) {
				ComPtr<IUnknown> other;
				if (each.m_table == table && SUCCEEDED(object->QueryInterface(each.m_id, &other)) && *reinterpret_cast<void**>(other.Get()) == *reinterpret_cast<void**>(object))
					count = std::max(count, each.m_slots);
			}
			return count;
		}

		// two that the setup needs, then free functions that wait, make something or show something
		constexpr const char* imports[] = {
			"D3DCreateBlob", "D3D12SerializeRootSignature",
			"WaitForSingleObject", "WaitForSingleObjectEx", "WaitForMultipleObjects", "WaitForMultipleObjectsEx", "MsgWaitForMultipleObjects",
			"MsgWaitForMultipleObjectsEx", "SignalObjectAndWait", "WaitOnAddress", "Sleep", "SleepEx", "SwitchToThread", "SleepConditionVariableSRW",
			"SleepConditionVariableCS", "CreateEventA", "CreateEventW", "CreateEventExA", "CreateEventExW", "CreateSemaphoreW", "CreateSemaphoreExW",
			"CreateThread", "CreateThreadpoolWork", "CreateThreadpoolWait", "CreateThreadpoolTimer", "RegisterWaitForSingleObject",
			"CreateWindowExA", "CreateWindowExW", "RegisterClassA", "RegisterClassW", "RegisterClassExA", "RegisterClassExW", "ShowWindow",
			"DestroyWindow", "UnregisterClassA", "UnregisterClassW", "SetWindowPos", "MoveWindow", "SetWindowLongPtrA", "SetWindowLongPtrW", "GetWindowLongPtrA", "GetWindowLongPtrW",
			"OutputDebugStringA", "OutputDebugStringW", // allowed, but counted
			"PostMessageA", "PostMessageW", "SendMessageA", "SendMessageW", "PostThreadMessageW", "SetWindowsHookExW", "SetEvent", "ResetEvent",
			"PeekMessageA", "PeekMessageW", "GetMessageA", "GetMessageW", "DispatchMessageW", "SetCursor", "GetAsyncKeyState", "GetKeyState",
			"CreateDXGIFactory", "CreateDXGIFactory1", "CreateDXGIFactory2", "D3D12CreateDevice", "D3D12GetInterface", "D3D12GetDebugInterface",
			"D3D11CreateDevice", "D3D11CreateDeviceAndSwapChain", "D3D11On12CreateDevice", "DCompositionCreateDevice", "DCompositionCreateDevice2", "DCompositionCreateDevice3"
		};
	}

	struct c_dx12_watch::s_object {
		UINT m_id = 0;
		made m_kind = made::count;
		const void* m_address = nullptr; // for finding it while it lives, never used as an object
		const void* m_device = nullptr;  // gpu addresses repeat on another one
		bool m_live = true;
		bool m_staging = false;
		bool m_executed = false;    // a copy into it was reported as executed
		UINT64 m_bytes = 0;
		D3D12_GPU_VIRTUAL_ADDRESS m_gpu = 0;
		SIZE_T m_cpu_start = 0;     // descriptor heaps
		UINT64 m_gpu_start = 0;
		UINT m_descriptors = 0;
		bool m_rtv = false;
		std::vector<UINT> m_views;  // object behind each descriptor, 0 is none
		std::vector<UINT> m_copied_by;
		std::vector<UINT> m_unsent; // of these, dropped before they ran
		UINT64 m_charge = 0;        // docs/dx12_completion_design.md 3.1
	};

	struct c_dx12_watch::s_frame {
		ID3D12GraphicsCommandList* m_list = nullptr;
		const void* m_device = nullptr;
		D3D12_CPU_DESCRIPTOR_HANDLE m_target{};
		enum class step { initial, writing, cleared, ready } m_step = step::initial;
		UINT m_producer = 0;
		target_draws m_expected = target_draws::clear_only;
		bool m_producer_drawn = false, m_root_drawn = false, m_sampled = false;
		bool m_producer_bound = false, m_root_bound = false;
		std::set<UINT> m_objects;
		std::set<std::pair<UINT, UINT>> m_descriptors;
		std::set<UINT> m_copied, m_ready; // destinations, and those with their barrier
		std::map<UINT, std::vector<BYTE>> m_memory;
		std::set<UINT> m_missed;          // sampled with nothing behind it
		UINT m_heap = 0;
		std::pair<UINT, UINT> m_table{};
		std::set<UINT> m_set;             // state that this frame has set itself
		UINT m_vertex_slots = 0;          // bit per slot
		bool m_open = true;
		bool m_drawn = false;
	};

	struct c_dx12_watch::s_state {
		std::recursive_mutex m_lock;
		BYTE* m_code = nullptr;
		size_t m_used = 0;
		std::set<void*> m_tables;
		std::map<UINT, s_object> m_objects;
		std::map<UINT, s_frame> m_frames; // unresolved ones
		UINT m_next_object = 1;
		UINT m_current = UINT_MAX;
		phase m_phase = phase::other;
		std::optional<s_target_desc> m_creating;
		UINT m_managed = 0;
		std::map<std::pair<native, UINT>, UINT> m_calls;
		struct s_hook {
			UINT m_id;
			native m_table;
			UINT m_slot;
			UINT64 m_result;
			hook m_action;
		};
		std::vector<s_hook> m_hooks;
		UINT m_next_hook = 1;
	};

	// friend of the watch, so that the free functions below can be plain
	struct s_watch_access {
		static c_dx12_watch::s_state& state() { return *c_dx12_watch::get().m_state; }

		static c_dx12_watch::s_object* find(const void* address) {
			for (auto& [id, object] : state().m_objects)
				if (object.m_live && object.m_address == address)
					return &object;
			return nullptr;
		}

		static c_dx12_watch::s_object* find_gpu(const void* device, UINT64 address) {
			for (auto& [id, object] : state().m_objects)
				if (object.m_live && object.m_device == device && object.m_gpu && address >= object.m_gpu && address < object.m_gpu + object.m_bytes)
					return &object;
			return nullptr;
		}

		static void gone(UINT id) {
			auto& s = state();
			const std::lock_guard<std::recursive_mutex> guard(s.m_lock);
			auto& object = s.m_objects[id];
			object.m_live = false;
			for (const auto& [frame, data] : s.m_frames)
				if (data.m_objects.count(id))
					violate("released object " + std::to_string(id) + " (kind " + std::to_string(int(object.m_kind)) + ") that unresolved frame " + std::to_string(frame) + " uses");
		}

		static void violate(const std::string& text) { c_dx12_watch::get().violate(text); }
		static void track(ID3D12Object* object, void* address, made kind);
		static void observe(const s_slot& slot, void* const* arguments);
		static void observe_list(c_dx12_watch::s_frame& frame, UINT slot, void* const* arguments);
		static bool allowed(const s_slot& slot, void* const* arguments);
		static void write_view(SIZE_T handle, UINT object, bool rtv = false);
		static void copy_views(SIZE_T to, SIZE_T from, UINT count);
		static UINT& created() { return c_dx12_watch::get().m_created; }
	};

	namespace {
		// lives as private data of an object and goes with it
		class c_tag : public IUnknown {
		public:
			explicit c_tag(UINT id) : m_id(id) {}
			HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** out) override { *out = nullptr; return E_NOINTERFACE; }
			ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&m_references); }
			ULONG STDMETHODCALLTYPE Release() override {
				const auto left = InterlockedDecrement(&m_references);
				if (!left) {
					const bool nested = std::exchange(observing, true);
					s_watch_access::gone(m_id);
					observing = nested;
					delete this;
				}
				return left;
			}

		private:
			UINT m_id;
			LONG m_references = 1;
		};

		template <typename t>
		t original() { return reinterpret_cast<t>(current_slot->m_original); }

		// the creating calls run through these, so the new object can be followed
		HRESULT STDMETHODCALLTYPE make_resource(ID3D12Device* device, const D3D12_HEAP_PROPERTIES* heap, D3D12_HEAP_FLAGS flags, const D3D12_RESOURCE_DESC* desc,
			D3D12_RESOURCE_STATES state, const D3D12_CLEAR_VALUE* clear, REFIID id, void** out) {
			const auto hr = original<decltype(&make_resource)>()(device, heap, flags, desc, state, clear, id, out);
			if (SUCCEEDED(hr) && out && *out)
				s_watch_access::track(static_cast<ID3D12Resource*>(*out), *out, desc->Dimension != D3D12_RESOURCE_DIMENSION_BUFFER ? made::texture :
					heap->Type == D3D12_HEAP_TYPE_UPLOAD ? made::upload : made::buffer);
			return hr;
		}
		HRESULT STDMETHODCALLTYPE make_placed(ID3D12Device* device, ID3D12Heap* heap, UINT64 offset, const D3D12_RESOURCE_DESC* desc,
			D3D12_RESOURCE_STATES state, const D3D12_CLEAR_VALUE* clear, REFIID id, void** out) {
			const auto hr = original<decltype(&make_placed)>()(device, heap, offset, desc, state, clear, id, out);
			if (SUCCEEDED(hr) && out && *out)
				s_watch_access::track(static_cast<ID3D12Resource*>(*out), *out, desc->Dimension != D3D12_RESOURCE_DIMENSION_BUFFER ? made::texture : made::upload);
			return hr;
		}
		// ID3D12Device4, 8 and 10. the leading members of both descriptions are the same
		HRESULT STDMETHODCALLTYPE make_resource1(ID3D12Device* device, const D3D12_HEAP_PROPERTIES* heap, D3D12_HEAP_FLAGS flags, const D3D12_RESOURCE_DESC* desc,
			UINT state, const D3D12_CLEAR_VALUE* clear, void* session, REFIID id, void** out) {
			const auto hr = original<decltype(&make_resource1)>()(device, heap, flags, desc, state, clear, session, id, out);
			if (SUCCEEDED(hr) && out && *out)
				s_watch_access::track(static_cast<ID3D12Resource*>(*out), *out, desc->Dimension != D3D12_RESOURCE_DIMENSION_BUFFER ? made::texture :
					heap->Type == D3D12_HEAP_TYPE_UPLOAD ? made::upload : made::buffer);
			return hr;
		}
		HRESULT STDMETHODCALLTYPE make_resource3(ID3D12Device* device, const D3D12_HEAP_PROPERTIES* heap, D3D12_HEAP_FLAGS flags, const D3D12_RESOURCE_DESC* desc,
			UINT layout, const D3D12_CLEAR_VALUE* clear, void* session, UINT32 formats, const DXGI_FORMAT* castable, REFIID id, void** out) {
			const auto hr = original<decltype(&make_resource3)>()(device, heap, flags, desc, layout, clear, session, formats, castable, id, out);
			if (SUCCEEDED(hr) && out && *out)
				s_watch_access::track(static_cast<ID3D12Resource*>(*out), *out, desc->Dimension != D3D12_RESOURCE_DIMENSION_BUFFER ? made::texture :
					heap->Type == D3D12_HEAP_TYPE_UPLOAD ? made::upload : made::buffer);
			return hr;
		}
		template <typename t_desc, typename t_object, made kind>
		HRESULT STDMETHODCALLTYPE make_simple(ID3D12Device* device, const t_desc* desc, REFIID id, void** out) {
			const auto hr = original<decltype(&make_simple<t_desc, t_object, kind>)>()(device, desc, id, out);
			if (SUCCEEDED(hr) && out && *out)
				s_watch_access::track(static_cast<t_object*>(*out), *out, kind);
			return hr;
		}
		HRESULT STDMETHODCALLTYPE make_root(ID3D12Device* device, UINT node, const void* blob, SIZE_T size, REFIID id, void** out) {
			const auto hr = original<decltype(&make_root)>()(device, node, blob, size, id, out);
			if (SUCCEEDED(hr) && out && *out)
				s_watch_access::track(static_cast<ID3D12RootSignature*>(*out), *out, made::root);
			return hr;
		}

		void* creator(const s_slot& slot) {
			if (slot.m_table != native::device)
				return nullptr;
			switch (slot.m_index) {
			case create_pipeline: return reinterpret_cast<void*>(&make_simple<D3D12_GRAPHICS_PIPELINE_STATE_DESC, ID3D12PipelineState, made::pipeline>);
			case create_descriptors: return reinterpret_cast<void*>(&make_simple<D3D12_DESCRIPTOR_HEAP_DESC, ID3D12DescriptorHeap, made::descriptors>);
			case create_heap: return reinterpret_cast<void*>(&make_simple<D3D12_HEAP_DESC, ID3D12Heap, made::heap>);
			case create_root_signature: return reinterpret_cast<void*>(&make_root);
			case create_resource: return reinterpret_cast<void*>(&make_resource);
			case create_placed: return reinterpret_cast<void*>(&make_placed);
			case 47: return reinterpret_cast<void*>(&make_simple<D3D12_PIPELINE_STATE_STREAM_DESC, ID3D12PipelineState, made::pipeline>);
			case 53:
			case 69: return reinterpret_cast<void*>(&make_resource1);
			case 76: return reinterpret_cast<void*>(&make_resource3);
			default: return nullptr;
			}
		}

		// called by the generated code. returns what the call continues with
		void* __cdecl observe(const s_slot* slot, s_registers* registers, void** stack) noexcept {
			if (host_depth || observing || !from_library(stack[0]))
				return slot->m_original;

			observing = true;
			void* target = slot->m_original;
			try {
				auto& s = s_watch_access::state();
				const std::lock_guard<std::recursive_mutex> guard(s.m_lock);
				void* arguments[10];
				for (UINT i = 0; i < 10; ++i)
					arguments[i] = i < 4 ? reinterpret_cast<void*>(registers->m_integer[i]) : stack[i + 1];
				++s.m_calls[{ slot->m_table, slot->m_index }];
				bool refuse = false;
				for (size_t i = 0; i < s.m_hooks.size() && !refuse; ++i) {
					auto& hook = s.m_hooks[i];
					if (hook.m_table == slot->m_table && hook.m_slot == slot->m_index && hook.m_action(arguments)) {
						refuse = true;
						refused_result = hook.m_result;
					}
				}
				if (!s_watch_access::allowed(*slot, arguments))
					s_watch_access::violate(std::string("called ") + (slot->m_name ? slot->m_name : "table " + std::to_string(int(slot->m_table)) +
						" slot " + std::to_string(slot->m_index)) + " in phase " + std::to_string(int(s.m_phase)));
				if (refuse) {
					target = reinterpret_cast<void*>(&refused);
				} else {
					s_watch_access::observe(*slot, arguments);
					if (auto* make = creator(*slot)) {
						current_slot = slot;
						target = make;
					}
				}
			} catch (...) {
				std::fputs("the watch failed\n", stderr);
			}
			observing = false;
			return target;
		}

		void append(BYTE*& at, std::initializer_list<BYTE> bytes) {
			for (const auto byte : bytes)
				*at++ = byte;
		}
		void append(BYTE*& at, const void* value) {
			std::memcpy(at, &value, sizeof(value));
			at += sizeof(value);
		}

		// keeps every argument register, so it fits any signature. no unwind data: observe() does not throw and the call itself is a jump
		void* generate(BYTE*& at, const s_slot* slot) {
			auto* const start = at;
			append(at, { 0x48, 0x81, 0xec, 0x88, 0, 0, 0 });          // sub rsp, 88h
			append(at, { 0x48, 0x89, 0x4c, 0x24, 0x20, 0x48, 0x89, 0x54, 0x24, 0x28, 0x4c, 0x89, 0x44, 0x24, 0x30, 0x4c, 0x89, 0x4c, 0x24, 0x38 }); // rcx rdx r8 r9
			append(at, { 0x0f, 0x11, 0x44, 0x24, 0x40, 0x0f, 0x11, 0x4c, 0x24, 0x50, 0x0f, 0x11, 0x54, 0x24, 0x60, 0x0f, 0x11, 0x5c, 0x24, 0x70 }); // xmm0-3
			append(at, { 0x48, 0xb9 });                               // mov rcx, slot
			append(at, slot);
			append(at, { 0x48, 0x8d, 0x54, 0x24, 0x20 });             // lea rdx, [rsp+20h]
			append(at, { 0x4c, 0x8d, 0x84, 0x24, 0x88, 0, 0, 0 });    // lea r8, [rsp+88h]
			append(at, { 0x48, 0xb8 });                               // mov rax, observe
			append(at, reinterpret_cast<const void*>(&observe));
			append(at, { 0xff, 0xd0 });                               // call rax
			append(at, { 0x48, 0x8b, 0x4c, 0x24, 0x20, 0x48, 0x8b, 0x54, 0x24, 0x28, 0x4c, 0x8b, 0x44, 0x24, 0x30, 0x4c, 0x8b, 0x4c, 0x24, 0x38 });
			append(at, { 0x0f, 0x10, 0x44, 0x24, 0x40, 0x0f, 0x10, 0x4c, 0x24, 0x50, 0x0f, 0x10, 0x54, 0x24, 0x60, 0x0f, 0x10, 0x5c, 0x24, 0x70 });
			append(at, { 0x48, 0x81, 0xc4, 0x88, 0, 0, 0 });          // add rsp, 88h
			append(at, { 0xff, 0xe0 });                               // jmp rax
			while (reinterpret_cast<UINT_PTR>(at) % 16)
				*at++ = 0xcc;
			return start;
		}
	}

	void s_watch_access::track(ID3D12Object* object, void* address, made kind) {
		const c_host_scope host;
		auto& s = state();
		const std::lock_guard<std::recursive_mutex> guard(s.m_lock);
		++created();
		// root signatures and pipelines can be the same object as an earlier one
		if (find(address))
			return;
		const UINT id = s.m_next_object++;
		auto& entry = s.m_objects[id];
		entry.m_id = id;
		entry.m_kind = kind;
		entry.m_address = address;
		entry.m_device = device_of(static_cast<ID3D12DeviceChild*>(object));
		if (kind == made::upload || kind == made::buffer || kind == made::texture) {
			auto* const resource = static_cast<ID3D12Resource*>(address);
			const auto desc = resource->GetDesc();
			entry.m_bytes = desc.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER ? desc.Width : 0;
			if (entry.m_bytes)
				entry.m_gpu = resource->GetGPUVirtualAddress();
			ComPtr<ID3D12Device> device;
			FGUI_CHECK(resource->GetDevice(IID_PPV_ARGS(&device)) == S_OK);
			entry.m_charge = device->GetResourceAllocationInfo(0, 1, &desc).SizeInBytes;
			if (desc.Flags & (D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL)) {
				if (!s.m_creating || s.m_managed || desc.Flags != D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET ||
					desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || desc.Format != DXGI_FORMAT_R8G8B8A8_UNORM ||
					desc.Width != s.m_creating->m_width || desc.Height != s.m_creating->m_height || desc.DepthOrArraySize != 1 ||
					desc.MipLevels != 1 || desc.SampleDesc.Count != 1 || desc.SampleDesc.Quality)
					violate("made an unexpected render target");
				else
					s.m_managed = id;
			}
		}
		if (kind == made::descriptors) {
			auto* const heap = static_cast<ID3D12DescriptorHeap*>(address);
			const auto desc = heap->GetDesc();
			ComPtr<ID3D12Device> device;
			FGUI_CHECK(heap->GetDevice(IID_PPV_ARGS(&device)) == S_OK);
			entry.m_descriptors = desc.NumDescriptors;
			entry.m_views.resize(desc.NumDescriptors);
			entry.m_cpu_start = heap->GetCPUDescriptorHandleForHeapStart().ptr;
			if (desc.Flags & D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE)
				entry.m_gpu_start = heap->GetGPUDescriptorHandleForHeapStart().ptr;
			entry.m_bytes = device->GetDescriptorHandleIncrementSize(desc.Type); // of one
			entry.m_charge = desc.NumDescriptors * entry.m_bytes;
			entry.m_rtv = desc.Type == D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
			if (desc.Type != D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV && desc.Type != D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER && !(s.m_creating && entry.m_rtv))
				violate("made a heap for target views");
		}
		auto* const tag = new c_tag(id);
		FGUI_CHECK(object->SetPrivateDataInterface(tag_id, tag) == S_OK);
		tag->Release();
	}

	void s_watch_access::write_view(SIZE_T handle, UINT object, bool rtv) {
		auto& s = state();
		for (auto& [id, heap] : s.m_objects) {
			if (!heap.m_live || heap.m_kind != made::descriptors || handle < heap.m_cpu_start || handle >= heap.m_cpu_start + heap.m_descriptors * heap.m_bytes)
				continue;
			if (heap.m_rtv != rtv || (handle - heap.m_cpu_start) % heap.m_bytes)
				return violate("wrote a view to an incompatible descriptor");
			const auto index = UINT((handle - heap.m_cpu_start) / heap.m_bytes);
			for (const auto& [frame, data] : s.m_frames)
				if (data.m_descriptors.count({ id, index }))
					violate("overwrote descriptor " + std::to_string(index) + " that unresolved frame " + std::to_string(frame) + " uses");
			heap.m_views[index] = object;
			return;
		}
		violate("wrote a descriptor outside of its own heaps");
	}

	void s_watch_access::copy_views(SIZE_T to, SIZE_T from, UINT count) {
		for (const auto& [id, heap] : state().m_objects) {
			if (!heap.m_live || heap.m_kind != made::descriptors || from < heap.m_cpu_start || from >= heap.m_cpu_start + heap.m_descriptors * heap.m_bytes)
				continue;
			const auto size = SIZE_T(heap.m_bytes);
			const auto first = (from - heap.m_cpu_start) / size;
			const auto views = heap.m_views;
			for (UINT i = 0; i < count; ++i)
				write_view(to + i * size, first + i < views.size() ? views[first + i] : 0);
			return;
		}
		violate("copied descriptors from elsewhere");
	}

	bool s_watch_access::allowed(const s_slot& slot, void* const* a) {
		const auto now = state().m_phase;
		const UINT i = slot.m_index;
		if (slot.m_name && !std::strncmp(slot.m_name, "OutputDebugString", 17))
			return true;
		if (now == phase::exit)
			return false;
		if (slot.m_table == native::import)
			return now == phase::other && (i == import_blob || i == import_serialize);
		if (i == 0) {
			// calls through an interface that is not in the list would not be seen
			const auto& id = *static_cast<const IID*>(a[1]);
			return std::any_of(std::begin(newer), std::end(newer), [&](const s_newer& each) { return each.m_id == id; }) || id == __uuidof(IUnknown) || id == __uuidof(ID3D12Object) || id == __uuidof(ID3D12Device) || id == __uuidof(ID3D12DeviceChild) ||
				id == __uuidof(ID3D12GraphicsCommandList) || id == __uuidof(ID3D12CommandList) || id == __uuidof(ID3D12Fence) || id == __uuidof(ID3D12Resource) || id == __uuidof(ID3D12Pageable);
		}
		if (i <= 6 || (i == get_device && slot.m_table != native::device))
			return true;
		switch (slot.m_table) {
		case native::device:
			if (i == create_rtv)
				return state().m_creating.has_value();
			return i == 7 || i == create_pipeline || i == check_feature || i == create_descriptors || i == 15 || i == create_root_signature || i == create_view || i == 22 ||
				i == 23 || i == 24 || i == 25 || i == create_resource || i == create_heap || i == create_placed || i == removed_reason || i == 38 || i == 43 ||
				i == 47 || i == 53 || i == 56 || i == 68 || i == 69 || i == 72 || i == 76; // newer forms of the same: queries, pipeline and committed resources
		case native::fence:
			// 5.2: only begin, reports, a full texture table and shutdown look at one
			return i == fence_value && now != phase::load && now != phase::uploads && now != phase::end && now != phase::native_end;
		case native::resource:
			return i < 15 || i == 16; // mapping its own memory
		case native::list:
			if (i == list_type)
				return true;
			if (now == phase::uploads)
				return i == list_copy_texture || i == list_barrier;
			if (now == phase::end && i == list_clear_rtv) {
				const auto frame = state().m_frames.find(state().m_current);
				return frame != state().m_frames.end() && frame->second.m_producer;
			}
			if (now == phase::end && (i == list_copy_texture || i == list_barrier || i == list_targets))
				return true;
			if (now == phase::end || now == phase::native_end)
				return i == list_draw || i == list_draw_indexed || (i >= list_topology && i <= list_scissors) || i == list_pipeline || i == list_descriptors ||
					i == list_root || i == list_table || i == 34 || i == list_constants || i == 38 || i == 40 || i == list_indices || i == list_vertices;
			return false;
		default:
			return false;
		}
	}

	void s_watch_access::observe(const s_slot& slot, void* const* a) {
		auto& s = state();
		if (slot.m_table == native::device && slot.m_index == create_resource && s.m_creating) {
			const auto* desc = static_cast<const D3D12_RESOURCE_DESC*>(a[3]);
			if (desc && (desc->Flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET) && UINT(UINT_PTR(a[4])) != D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE)
				violate("created a target outside the shader resource state");
		} else if (slot.m_table == native::device && slot.m_index == create_rtv) {
			const auto* object = find(a[1]);
			if (!object || object->m_id != s.m_managed)
				return violate("made an RTV of another resource");
			write_view(SIZE_T(a[3]), object->m_id, true);
		} else if (slot.m_table == native::device && slot.m_index == create_view) {
			const auto* const object = a[1] ? find(a[1]) : nullptr;
			if (a[1] && !object)
				violate("made a view of something it does not own");
			write_view(SIZE_T(a[3]), object ? object->m_id : 0);
		} else if (slot.m_table == native::device && slot.m_index == 24) {
			copy_views(SIZE_T(a[2]), SIZE_T(a[3]), UINT(UINT_PTR(a[1])));
		} else if (slot.m_table == native::device && slot.m_index == 23) {
			violate("used CopyDescriptors, which the watch cannot follow");
		} else if (slot.m_table == native::list && slot.m_index >= list_draw) {
			const auto frame = s.m_frames.find(s.m_current);
			if (frame == s.m_frames.end())
				return violate("recorded outside of a frame");
			observe_list(frame->second, slot.m_index, a);
		}
	}

	void s_watch_access::observe_list(c_dx12_watch::s_frame& frame, UINT slot, void* const* a) {
		auto& s = state();
		if (frame.m_list != a[0])
			violate("recorded into another list");
		frame.m_set.insert(slot);
		const auto refer = [&](c_dx12_watch::s_object* object, const char* what) {
			if (object)
				frame.m_objects.insert(object->m_id);
			else
				violate(std::string("refers to ") + what + " it does not own");
			return object;
		};
		using step = c_dx12_watch::s_frame::step;
		const auto producer_view = [&](SIZE_T handle) {
			if (!frame.m_producer || s.m_phase != phase::end)
				return false;
			for (const auto& [id, heap] : s.m_objects) {
				if (!heap.m_live || !heap.m_rtv || heap.m_device != frame.m_device || handle < heap.m_cpu_start)
					continue;
				const auto offset = handle - heap.m_cpu_start;
				const auto index = offset / heap.m_bytes;
				if (!(offset % heap.m_bytes) && index < heap.m_views.size() && heap.m_views[index] == frame.m_producer) {
					frame.m_objects.insert(id);
					frame.m_descriptors.insert({ id, UINT(index) });
					return true;
				}
			}
			return false;
		};
		switch (slot) {
		case list_copy_texture: {
			const auto& to = *static_cast<const D3D12_TEXTURE_COPY_LOCATION*>(a[1]);
			const auto& from = *static_cast<const D3D12_TEXTURE_COPY_LOCATION*>(a[5]);
			auto* const target = refer(find(to.pResource), "a copy destination");
			auto* const source = refer(find(from.pResource), "a copy source");
			if (source)
				source->m_staging = true;
			if (!target)
				return;
			if (target->m_copied_by.size() > target->m_unsent.size())
				violate("copied twice into texture " + std::to_string(target->m_id));
			target->m_copied_by.push_back(s.m_current);
			frame.m_copied.insert(target->m_id);
			if (frame.m_drawn)
				violate("copied after a draw");
			return;
		}
		case list_barrier: {
			const auto* barriers = static_cast<const D3D12_RESOURCE_BARRIER*>(a[2]);
			for (UINT i = 0; i < UINT(UINT_PTR(a[1])); ++i) {
				const auto* const object = barriers[i].Type == D3D12_RESOURCE_BARRIER_TYPE_TRANSITION ? find(barriers[i].Transition.pResource) : nullptr;
				if (object && object->m_id == frame.m_producer && s.m_phase == phase::end) {
					const auto& transition = barriers[i].Transition;
					frame.m_objects.insert(object->m_id); // a clear alone keeps the texture on the ticket
					if (barriers[i].Flags || (transition.Subresource && transition.Subresource != D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES))
						violate("invalid target subresource or split transition");
					if (frame.m_step == step::initial && transition.StateBefore == D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE &&
						transition.StateAfter == D3D12_RESOURCE_STATE_RENDER_TARGET)
						frame.m_step = step::writing;
					else if (frame.m_step == step::cleared && transition.StateBefore == D3D12_RESOURCE_STATE_RENDER_TARGET &&
						transition.StateAfter == D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE)
						frame.m_step = step::ready;
					else
						violate("wrong managed target transition or order");
					continue;
				}
				if (!object || barriers[i].Transition.StateBefore != D3D12_RESOURCE_STATE_COPY_DEST ||
					barriers[i].Transition.StateAfter != D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE || !frame.m_copied.count(object->m_id) || !frame.m_ready.insert(object->m_id).second)
					violate("recorded a barrier that is not one of its uploads");
			}
			return;
		}
		case list_descriptors: {
			auto* const* heaps = static_cast<ID3D12DescriptorHeap* const*>(a[2]);
			frame.m_heap = 0;
			for (UINT i = 0; i < UINT(UINT_PTR(a[1])); ++i)
				if (const auto* const heap = refer(find(heaps[i]), "a descriptor heap"))
					frame.m_heap = heap->m_views.empty() ? frame.m_heap : heap->m_id;
			return;
		}
		case list_root:
			refer(find(a[1]), "a root signature");
			return;
		case list_pipeline:
			refer(find(a[1]), "a pipeline");
			return;
		case list_table: {
			const auto handle = UINT64(a[2]);
			for (const auto& [id, heap] : s.m_objects)
				if (heap.m_live && heap.m_device == frame.m_device && heap.m_gpu_start && handle >= heap.m_gpu_start && handle < heap.m_gpu_start + heap.m_descriptors * heap.m_bytes) {
					frame.m_table = { id, UINT((handle - heap.m_gpu_start) / heap.m_bytes) };
					if (id != frame.m_heap)
						violate("used a table of a heap that is not set");
					frame.m_descriptors.insert(frame.m_table);
					return;
				}
			violate("used a table outside of its heaps");
			return;
		}
		case list_indices:
			if (const auto* view = static_cast<const D3D12_INDEX_BUFFER_VIEW*>(a[1]))
				refer(find_gpu(frame.m_device, view->BufferLocation), "an index buffer");
			return;
		case list_vertices:
			// 7.5: the host relies on the slots behind the first two
			if (UINT_PTR(a[1]) + UINT_PTR(a[2]) > 2)
				violate("bound vertex buffers beyond slot 1");
			for (UINT i = 0; i < UINT(UINT_PTR(a[2])) && i < 32; ++i)
				frame.m_vertex_slots |= a[3] ? 1u << (UINT(UINT_PTR(a[1])) + i) % 32 : 0;
			for (UINT i = 0; a[3] && i < UINT(UINT_PTR(a[2])); ++i)
				refer(find_gpu(frame.m_device, static_cast<const D3D12_VERTEX_BUFFER_VIEW*>(a[3])[i].BufferLocation), "a vertex buffer");
			return;
		case list_clear_rtv: {
			const auto* color = static_cast<const float*>(a[2]);
			if (frame.m_step != step::writing || !producer_view(SIZE_T(a[1])) || UINT(UINT_PTR(a[3])) ||
				!color || color[0] != 0.f || color[1] != 0.f || color[2] != 0.f || color[3] != 0.f)
				return violate("expected one full transparent managed clear");
			frame.m_step = step::cleared;
			return;
		}
		case list_targets: {
			const auto* target = static_cast<const D3D12_CPU_DESCRIPTOR_HANDLE*>(a[2]);
			if (UINT_PTR(a[1]) != 1 || !target || a[4])
				return violate("bound another target");
			if (frame.m_producer && (frame.m_step == step::writing || frame.m_step == step::cleared) && producer_view(target->ptr))
				frame.m_producer_bound = true;
			else if (target->ptr == frame.m_target.ptr && (!frame.m_producer || frame.m_step == step::ready))
				frame.m_root_bound = true;
			else
				violate("bound another target or bound out of order");
			return;
		}
		case list_draw:
		case list_draw_indexed: {
			if (frame.m_producer && !(frame.m_step == step::cleared && frame.m_producer_bound) && !(frame.m_step == step::ready && frame.m_root_bound))
				violate("drew before the managed clear or without binding the right target");
			if (frame.m_step == step::cleared)
				frame.m_producer_drawn = true;
			else if (frame.m_step == step::ready)
				frame.m_root_drawn = true;
			// 7.5: the host may have changed anything since the last frame, also in the same list
			if (!frame.m_drawn)
				for (const UINT needed : { list_topology, list_viewports, list_scissors, list_pipeline, list_descriptors, list_root, list_table, list_constants, list_indices, list_vertices, list_targets })
					if (!frame.m_set.count(needed) && (needed != list_targets || s.m_phase == phase::end))
						violate("drew without setting slot " + std::to_string(needed) + " in this frame");
			if (!frame.m_drawn && (frame.m_vertex_slots & 3) != 3)
				violate("drew without setting vertex buffers 0 and 1 in this frame");
			frame.m_drawn = true;
			const auto heap = s.m_objects.find(frame.m_table.first);
			if (heap == s.m_objects.end())
				return;
			const UINT id = heap->second.m_views[frame.m_table.second];
			if (!id)
				return;
			const auto& texture = s.m_objects[id];
			frame.m_objects.insert(id);
			if (!texture.m_live)
				violate("samples texture " + std::to_string(id) + ", which is gone");
			else if (id == frame.m_producer) {
				if (frame.m_step != step::ready || !frame.m_root_bound)
					violate("sampled the producer before returning to the root");
				frame.m_sampled = true;
			} else if (!frame.m_ready.count(id) && !texture.m_executed)
				violate("samples texture " + std::to_string(id) + ", whose copy is not certain to run");
			return;
		}
		default:
			return;
		}
	}

	c_host_scope::c_host_scope() noexcept { ++host_depth; }
	c_host_scope::~c_host_scope() { --host_depth; }

	c_dx12_watch::c_dx12_watch() : m_state(new s_state) {
		constexpr size_t size = 1 << 20;
		m_state->m_code = static_cast<BYTE*>(VirtualAlloc(nullptr, size, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
		FGUI_CHECK(m_state->m_code);
		m_violations.reserve(64);

		// the import table, which the linked library shares
		auto* const base = reinterpret_cast<BYTE*>(own_module());
		const auto* const headers = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
		const auto* modules = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + headers->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress);
		std::set<std::string> patched;
		for (; modules->Name; ++modules) {
			const auto* names = reinterpret_cast<const IMAGE_THUNK_DATA*>(base + modules->OriginalFirstThunk);
			auto* entries = reinterpret_cast<void**>(base + modules->FirstThunk);
			const auto module = GetModuleHandleA(reinterpret_cast<const char*>(base + modules->Name));
			for (; names->u1.AddressOfData; ++names, ++entries) {
				// some libraries import by ordinal, d3d12.lib for example
				const char* const name = IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal) ? nullptr : reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData)->Name;
				const auto found = std::find_if(std::begin(imports), std::end(imports), [&](const char* each) {
					return name ? !std::strcmp(each, name) : module && reinterpret_cast<const void*>(GetProcAddress(module, each)) == card::native_of(*entries);
				});
				if (found == std::end(imports))
					continue;
				auto* at = m_state->m_code + m_state->m_used;
				write_entry(entries, generate(at, new s_slot{ native::import, UINT(found - std::begin(imports)), *entries, *found }));
				m_state->m_used = at - m_state->m_code;
				patched.insert(*found);
			}
		}
		// used by this file's users in every build, the third by ordinal. the linker drops others that a program does not need
		for (const char* const name : { "Sleep", "WaitForSingleObject", "D3D12CreateDevice", "CreateDXGIFactory2", "D3DCreateBlob", "D3D12SerializeRootSignature", "DestroyWindow" })
			FGUI_CHECK(patched.count(name));
	}

	c_dx12_watch& c_dx12_watch::get() {
		static auto* const instance = new c_dx12_watch; // outlives every static context
		return *instance;
	}

	void c_dx12_watch::attach(IUnknown* object, native table) {
		const c_host_scope host;
		void** const entries = *reinterpret_cast<void***>(object);
		if (!m_state->m_tables.insert(entries).second)
			return;
		const UINT count = count_slots(object, table);
		for (UINT i = 0; i < count; ++i) {
			auto* at = m_state->m_code + m_state->m_used;
			write_entry(entries + i, generate(at, new s_slot{ table, i, entries[i], nullptr }));
			m_state->m_used = at - m_state->m_code;
		}
	}

	void c_dx12_watch::set_phase(phase now) noexcept { m_state->m_phase = now; }

	target_handle c_dx12_watch::create_target(c_renderer& renderer, const s_target_desc& desc) {
		FGUI_CHECK(!m_state->m_creating && (!m_state->m_managed || !m_state->m_objects.at(m_state->m_managed).m_live));
		m_state->m_managed = 0;
		m_state->m_creating = desc;
		set_phase(phase::load);
		const auto target = renderer.create_target(desc);
		set_phase(phase::other);
		m_state->m_creating.reset();
		check();
		FGUI_CHECK(target && renderer.is_valid(target) && m_state->m_managed);
		return target;
	}

	void c_dx12_watch::expect_target(UINT frame, target_draws draws) {
		auto& data = m_state->m_frames.at(frame);
		FGUI_CHECK(m_state->m_managed && m_state->m_objects.at(m_state->m_managed).m_live);
		data.m_producer = m_state->m_managed;
		data.m_expected = draws;
	}

	void c_dx12_watch::open(UINT frame, ID3D12GraphicsCommandList* list, D3D12_CPU_DESCRIPTOR_HANDLE target) {
		auto& data = m_state->m_frames[frame];
		data.m_list = list;
		data.m_device = device_of(list);
		data.m_target = target;
		m_state->m_current = frame;
	}

	void c_dx12_watch::seal(UINT frame) {
		const c_host_scope host;
		const std::lock_guard<std::recursive_mutex> guard(m_state->m_lock);
		const auto found = m_state->m_frames.find(frame);
		if (found == m_state->m_frames.end())
			return;
		auto& data = found->second;
		if (data.m_producer) {
			FGUI_CHECK(data.m_step == s_frame::step::ready && data.m_objects.count(data.m_producer));
			const bool painted = data.m_expected == target_draws::paint_only || data.m_expected == target_draws::paint_and_sample;
			const bool sampled = data.m_expected == target_draws::sample_only || data.m_expected == target_draws::paint_and_sample;
			FGUI_CHECK(data.m_producer_bound == painted && data.m_producer_drawn == painted);
			FGUI_CHECK(data.m_root_drawn == sampled && data.m_sampled == sampled);
			FGUI_CHECK(data.m_drawn == (painted || sampled) && data.m_root_bound == data.m_drawn);
		}
		for (const auto id : data.m_copied)
			if (!data.m_ready.count(id))
				violate("left a copy without its barrier");
		for (const auto id : data.m_objects) {
			const auto& object = m_state->m_objects[id];
			if (object.m_kind != made::upload || !object.m_live)
				continue;
			void* bytes = nullptr;
			auto* const resource = static_cast<ID3D12Resource*>(const_cast<void*>(object.m_address));
			FGUI_CHECK(resource->Map(0, nullptr, &bytes) == S_OK);
			data.m_memory[id].assign(static_cast<const BYTE*>(bytes), static_cast<const BYTE*>(bytes) + object.m_bytes);
			const D3D12_RANGE nothing{};
			resource->Unmap(0, &nothing);
		}
	}

	void c_dx12_watch::verify() {
		const c_host_scope host;
		const std::lock_guard<std::recursive_mutex> guard(m_state->m_lock);
		for (auto& [frame, data] : m_state->m_frames)
			for (auto& [id, memory] : data.m_memory) {
				const auto& object = m_state->m_objects[id];
				if (!object.m_live)
					continue; // reported when it went
				void* bytes = nullptr;
				auto* const resource = static_cast<ID3D12Resource*>(const_cast<void*>(object.m_address));
				if (resource->Map(0, nullptr, &bytes) != S_OK)
					continue; // a removed device
				if (std::memcmp(bytes, memory.data(), memory.size())) {
					violate("rewrote memory that unresolved frame " + std::to_string(frame) + " reads");
					memory.assign(static_cast<const BYTE*>(bytes), static_cast<const BYTE*>(bytes) + memory.size());
				}
				const D3D12_RANGE nothing{};
				resource->Unmap(0, &nothing);
			}
	}

	void c_dx12_watch::executed(UINT frame) {
		const auto found = m_state->m_frames.find(frame);
		if (found != m_state->m_frames.end())
			for (const auto id : found->second.m_copied)
				m_state->m_objects[id].m_executed = true;
	}

	void c_dx12_watch::resolve(UINT frame, bool unsent) {
		const auto found = m_state->m_frames.find(frame);
		if (found == m_state->m_frames.end())
			return;
		if (unsent)
			for (const auto id : found->second.m_copied)
				m_state->m_objects[id].m_unsent.push_back(frame);
		m_state->m_frames.erase(found);
	}

	UINT c_dx12_watch::calls(native table, UINT slot) const {
		const auto found = m_state->m_calls.find({ table, slot });
		return found == m_state->m_calls.end() ? 0 : found->second;
	}

	UINT c_dx12_watch::debug_lines() const {
		UINT total = 0;
		for (UINT i = 0; i < std::size(imports); ++i)
			total += std::strncmp(imports[i], "OutputDebugString", 17) ? 0 : calls(native::import, i);
		return total;
	}

	UINT c_dx12_watch::all_calls(native table) const {
		UINT total = 0;
		for (const auto& [slot, count] : m_state->m_calls)
			total += slot.first == table && slot.second > get_device ? count : 0;
		return total;
	}

	void c_dx12_watch::reset_calls() { m_state->m_calls.clear(); }

	UINT c_dx12_watch::live(made kind) const {
		UINT count = 0;
		for (const auto& [id, object] : m_state->m_objects)
			count += object.m_live && object.m_kind == kind;
		return count;
	}

	UINT c_dx12_watch::live_total() const {
		UINT count = 0;
		for (const auto& [id, object] : m_state->m_objects)
			count += object.m_live;
		return count;
	}

	UINT64 c_dx12_watch::live_bytes() const {
		UINT64 bytes = 0;
		for (const auto& [id, object] : m_state->m_objects)
			bytes += object.m_live ? object.m_charge : 0;
		return bytes;
	}

	UINT c_dx12_watch::live_staging() const {
		UINT count = 0;
		for (const auto& [id, object] : m_state->m_objects)
			count += object.m_live && object.m_staging;
		return count;
	}

	UINT c_dx12_watch::copies(UINT frame) const {
		const auto found = m_state->m_frames.find(frame);
		return found == m_state->m_frames.end() ? 0 : UINT(found->second.m_copied.size());
	}

	bool c_dx12_watch::recorded(UINT frame) const {
		const auto found = m_state->m_frames.find(frame);
		return found != m_state->m_frames.end() && (found->second.m_drawn || !found->second.m_objects.empty());
	}

	void c_dx12_watch::violate(const std::string& text) {
		if (!m_muted)
			m_violations.push_back(text);
	}

	std::vector<std::string> c_dx12_watch::take_violations() { return std::exchange(m_violations, {}); }

	void c_dx12_watch::check() {
		const auto found = take_violations();
		for (size_t i = 0; i < found.size() && i < 8; ++i)
			std::printf("the library %s\n", found[i].c_str());
		FGUI_CHECK(found.empty());
	}

	UINT c_dx12_watch::add_hook(native table, UINT slot, UINT64 result, hook action) {
		m_state->m_hooks.push_back({ m_state->m_next_hook, table, slot, result, std::move(action) });
		return m_state->m_next_hook++;
	}

	void c_dx12_watch::remove_hook(UINT id) {
		auto& hooks = m_state->m_hooks;
		hooks.erase(std::remove_if(hooks.begin(), hooks.end(), [&](const auto& hook) { return hook.m_id == id; }), hooks.end());
	}

	bool c_dx12_watch::busy() noexcept { return observing || host_depth; }

	c_dx12_fault::c_dx12_fault(native table, UINT slot, UINT nth, UINT64 result, bool all, std::function<bool(void* const*)> filter)
		: m_id(c_dx12_watch::get().add_hook(table, slot, result, [this, nth, all, filter](void* const* arguments) {
			if (filter && !filter(arguments))
				return false;
			++m_calls;
			return m_calls == nth || (all && m_calls > nth);
		})) {}

	c_dx12_fault::~c_dx12_fault() { c_dx12_watch::get().remove_hook(m_id); }
}
