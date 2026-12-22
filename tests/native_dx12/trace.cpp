#define FGUI_PROBES
#include "seam.h"
#include "trace.h"
#include "owned_process.h"
#include <d3d12sdklayers.h>
#include <dwrite_3.h>
#include <imm.h>
#include <intrin.h>
#include <atomic>
#include <cstdarg>
#include <cstring>
#include <deque>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <thread>
#include <unordered_map>
#include <utility>

#pragma comment(lib, "imm32.lib")

using Microsoft::WRL::ComPtr;

namespace fgui::tests::dx12 {
	struct s_object {
		std::string m_name;
		const char* m_kind = "";
		int m_refs = 0; // library references only
		bool m_host = false;
		// a buffer's address and mapping, or a descriptor heap's handles
		UINT64 m_address = 0, m_bytes = 0;
		BYTE* m_map = nullptr;
		SIZE_T m_cpu = 0;
		UINT64 m_gpu = 0;
		UINT m_step = 0, m_descriptors = 0;
		UINT64 m_signaled = 0; // of a fence
		std::vector<std::pair<UINT64, UINT64>> m_ranges; // mapped bytes that a command list draws from
	};

	struct s_method {
		size_t m_slot;
		void* m_hook;
	};

	struct s_interface {
		IID m_iid;
		IID m_base;
		std::string m_kind;
		std::vector<s_method> m_methods;
	};

	struct s_state {
		const char* m_name = "";
		const char* m_scope = nullptr;
		FILE* m_log = nullptr;
		const char* m_method = nullptr;
		const char* m_start = nullptr;
		UINT m_nth = 0;
		HRESULT m_result = S_OK;
		UINT m_held_fences = 0;
		ULONGLONG m_clock = 1000;
		size_t m_colors = 0;
		ID3D12CommandQueue* m_queue = nullptr; // the last one the library executed on
	};

	static s_state s;
	static std::deque<s_object> objects;
	static std::unordered_map<void*, s_object*> live;
	static std::map<std::string, UINT> ids;
	static std::unordered_map<HWND, std::string> windows;
	static std::unordered_map<HANDLE, std::string> events;
	static std::vector<s_interface> interfaces;
	static std::atomic<bool> finished = false;

	static SRWLOCK hook_lock = SRWLOCK_INIT;
	static std::unordered_map<void**, std::vector<std::pair<void*, void*>>> tables; // per slot the original and the hook

	static thread_local bool observed = false;
	static thread_local int bypass = 0;

	// inside this scope the test's own calls reach the native entry points unobserved
	struct s_raw {
		s_raw() noexcept { ++bypass; }
		~s_raw() { --bypass; }
		s_raw(const s_raw&) = delete;
		s_raw& operator=(const s_raw&) = delete;
	};

	[[noreturn]] static void terminate(UINT code) noexcept {
		std::fflush(stdout);
		if (s.m_log)
			std::fflush(s.m_log);
		TerminateProcess(GetCurrentProcess(), code);
		std::abort();
	}

	void stop(const char* site) noexcept {
		std::printf("UNSAFE case=%s scope=%s site=%s\n", s.m_name, s.m_scope ? s.m_scope : "none", site);
		terminate(43);
	}

	void require(bool ok, const char* site) noexcept {
		if (!ok)
			stop(site);
	}

	void checked(HRESULT hr, const char* site) noexcept {
		if (hr != S_OK) {
			std::printf("HRESULT 0x%08lx\n", static_cast<unsigned long>(hr));
			stop(site);
		}
	}

	static void log(const std::string& line) noexcept {
		if (s.m_log)
			require(std::fprintf(s.m_log, "%s\n", line.c_str()) > 0, "trace line");
	}

	void note(const char* format, ...) noexcept {
		char line[1024];
		va_list values;
		va_start(values, format);
		const auto size = std::vsnprintf(line, sizeof(line), format, values);
		va_end(values);
		require(size > 0 && size < int(sizeof(line)), "note length");
		log(line);
	}

	template <typename... t>
	static std::string text(const char* format, t... values) {
		char out[512];
		const auto size = std::snprintf(out, sizeof(out), format, values...);
		require(size >= 0 && size < int(sizeof(out)), "text length");
		return out;
	}

	static UINT64 digest(const void* data, size_t size, UINT64 hash = 14695981039346656037ull) noexcept {
		for (size_t i = 0; i < size; ++i)
			hash = (hash ^ static_cast<const BYTE*>(data)[i]) * 1099511628211ull;
		return hash;
	}

	// native code calls the hooked entries too, only calls returning into this executable are the library's
	static bool from_library(const void* caller) noexcept {
		if (!observed || bypass)
			return false;
		static const auto base = reinterpret_cast<const BYTE*>(GetModuleHandleW(nullptr));
		static const auto size = reinterpret_cast<const IMAGE_NT_HEADERS*>(base +
			reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew)->OptionalHeader.SizeOfImage;
		return caller >= base && caller < base + size;
	}

	// true if the test refuses this call
	static bool take(const char* method, HRESULT& result) noexcept {
		if (s.m_nth && s.m_start) {
			if (std::strcmp(s.m_start, method))
				return false;
			s.m_start = nullptr;
		}
		if (!s.m_nth || (s.m_method && std::strcmp(s.m_method, method)) || --s.m_nth)
			return false;
		std::fflush(s.m_log); // what comes next may crash
		result = s.m_result;
		return true;
	}

	void arm(const char* method, UINT nth, HRESULT hr, const char* start) noexcept {
		require(nth && !s.m_nth && FAILED(hr), "fault request");
		s.m_method = method;
		s.m_start = start;
		s.m_nth = nth;
		s.m_result = hr;
		note("test: refuses call %u of %s with 0x%08lx", nth, method ? method : "any", static_cast<unsigned long>(hr));
	}

	bool fired() noexcept {
		return !std::exchange(s.m_nth, 0);
	}

	void hold_fences(UINT reads) noexcept {
		s.m_held_fences = reads;
	}

	void advance_clock(ULONGLONG ms) noexcept {
		s.m_clock += ms;
	}

	int held() noexcept {
		int total = 0;
		for (const auto& o : objects)
			total += o.m_refs;
		return total;
	}

	static const s_interface* find_interface(const IID& iid) noexcept {
		for (const auto& entry : interfaces)
			if (entry.m_iid == iid)
				return &entry;
		return nullptr;
	}

	static s_object* find(const void* object) noexcept {
		const auto entry = live.find(const_cast<void*>(object));
		return entry == live.end() ? nullptr : entry->second;
	}

	static std::string name(const void* object) {
		if (!object)
			return "null";
		const auto* o = find(object);
		return o ? o->m_name : "untracked";
	}

	static void* original(const void* object, size_t slot) noexcept {
		AcquireSRWLockShared(&hook_lock);
		const auto entry = tables.find(*static_cast<void** const*>(object));
		void* found = entry != tables.end() && slot < entry->second.size() ? entry->second[slot].first : nullptr;
		ReleaseSRWLockShared(&hook_lock);
		require(found, "unhooked vtable");
		return found;
	}

	static void patch(void* object, size_t slot, void* hook) noexcept {
		auto** table = *static_cast<void***>(object);
		AcquireSRWLockExclusive(&hook_lock);
		auto& entries = tables[table];
		if (entries.size() <= slot)
			entries.resize(slot + 1);
		if (!entries[slot].first) {
			entries[slot] = { table[slot], hook };
			DWORD access = 0;
			require(VirtualProtect(table + slot, sizeof(void*), PAGE_READWRITE, &access), "vtable access");
			InterlockedExchangePointer(table + slot, hook);
			require(VirtualProtect(table + slot, sizeof(void*), access, &access), "vtable access");
		}
		ReleaseSRWLockExclusive(&hook_lock);
	}

	// the runtime could replace the table of an object while it is used, which would lose calls
	static void verify_hooks() noexcept {
		AcquireSRWLockShared(&hook_lock);
		bool intact = true;
		for (const auto& [table, entries] : tables)
			for (size_t i = 0; i < entries.size(); ++i)
				intact &= !entries[i].first || table[i] == entries[i].second;
		ReleaseSRWLockShared(&hook_lock);
		require(intact, "hook overwritten");
	}

	static HRESULT STDMETHODCALLTYPE query_interface(IUnknown* self, REFIID iid, void** out);
	static ULONG STDMETHODCALLTYPE add_ref(IUnknown* self);
	static ULONG STDMETHODCALLTYPE release(IUnknown* self);

	static void patch_object(void* object, const IID& iid) noexcept {
		patch(object, 0, reinterpret_cast<void*>(&query_interface));
		patch(object, 1, reinterpret_cast<void*>(&add_ref));
		patch(object, 2, reinterpret_cast<void*>(&release));
		if (iid == __uuidof(IUnknown))
			return;
		const auto* entry = find_interface(iid);
		require(entry, "unobserved interface");
		for (; entry; entry = find_interface(entry->m_base))
			for (const auto& method : entry->m_methods)
				patch(object, method.m_slot, method.m_hook);
	}

	// one more library reference
	static s_object& track(const IID& iid, void* object) noexcept {
		patch_object(object, iid);
		if (auto* known = find(object); known && (known->m_refs || known->m_host)) {
			++known->m_refs;
			return *known;
		}
		std::string kind = iid == __uuidof(IUnknown) ? "Unknown" : find_interface(iid)->m_kind;
		auto& o = objects.emplace_back();
		const auto entry = ids.try_emplace(kind).first;
		o.m_kind = entry->first.c_str();
		o.m_name = kind + "#" + std::to_string(++entry->second);
		o.m_refs = 1;
		live[object] = &o;
		return o;
	}

	void name_host(const char* text, IUnknown* object, const IID& iid) noexcept {
		require(object, text);
		auto* o = find(object);
		if (!o || !o->m_host)
			o = &objects.emplace_back();
		o->m_name = std::string("host.") + text;
		o->m_host = true;
		live[object] = o;
		patch_object(object, iid);
	}

	void forget_host(IUnknown* object) noexcept {
		auto* o = find(object);
		if (!o)
			return;
		require(o->m_host && !o->m_refs, "the library still holds a host object");
		std::erase_if(live, [o](const auto& entry) { return entry.second == o; });
	}

	void name_host(const char* text, HWND hwnd) noexcept {
		windows[hwnd] = std::string("host.") + text;
	}

	static HRESULT STDMETHODCALLTYPE query_interface(IUnknown* self, REFIID iid, void** out) {
		const auto next = reinterpret_cast<decltype(&query_interface)>(original(self, 0));
		if (!from_library(_ReturnAddress()))
			return next(self, iid, out);
		const auto* entry = find_interface(iid);
		require(entry || iid == __uuidof(IUnknown), "unobserved interface");
		auto* o = find(self);
		require(o, "query on an untracked object");
		s_raw raw;
		const auto hr = next(self, iid, out);
		log(o->m_name + ".QueryInterface(" + (entry ? entry->m_kind : "Unknown") + ") = " + text("0x%08lx", hr));
		if (SUCCEEDED(hr)) {
			++o->m_refs;
			live.try_emplace(*out, o);
			patch_object(*out, iid);
		}
		return hr;
	}

	static ULONG STDMETHODCALLTYPE add_ref(IUnknown* self) {
		const auto next = reinterpret_cast<decltype(&add_ref)>(original(self, 1));
		if (from_library(_ReturnAddress()))
			if (auto* o = find(self))
				++o->m_refs;
		s_raw raw;
		return next(self);
	}

	static ULONG STDMETHODCALLTYPE release(IUnknown* self) {
		const auto next = reinterpret_cast<decltype(&release)>(original(self, 2));
		auto* o = from_library(_ReturnAddress()) ? find(self) : nullptr;
		if (!o)
			return next(self);

		require(o->m_refs > 0, "released a reference the library does not hold");
		const bool device = !std::strcmp(o->m_kind, "Device");
		if (o->m_refs == 1 && device)
			messages(self);
		s_raw raw;
		const auto count = next(self);
		if (!--o->m_refs) {
			// the device goes only if nothing else is left, also nothing the tracer could have missed
			log("Release " + o->m_name + (device ? " native=" + std::to_string(count) : ""));
			if (!o->m_host)
				std::erase_if(live, [o](const auto& entry) { return entry.second == o; });
			if (s.m_queue == self)
				s.m_queue = nullptr;
		}
		return count;
	}

	// what a call was given. count is the last UINT before an array
	template <typename t>
	static void show(std::string& out, UINT count, const t& value);

	template <typename t>
	static std::string words(const t& value) {
		static_assert(sizeof(t) % 4 == 0);
		UINT data[sizeof(t) / 4];
		std::memcpy(data, &value, sizeof(t));
		std::string out = "{";
		for (const auto word : data)
			out += (out.size() > 1 ? " " : "") + (word > 0xffff ? text("0x%x", word) : std::to_string(word));
		return out + "}";
	}

	template <typename t, typename fn>
	static void list(std::string& out, UINT count, const t* values, fn print) {
		out += "[";
		for (UINT i = 0; i < count; ++i) {
			out += i ? " " : "";
			print(values[i]);
		}
		out += "]";
	}

	static std::string handle(D3D12_CPU_DESCRIPTOR_HANDLE value) {
		if (!value.ptr)
			return "null";
		for (const auto& [object, o] : live)
			if (o->m_cpu && value.ptr >= o->m_cpu && value.ptr < o->m_cpu + SIZE_T(o->m_descriptors) * o->m_step && !((value.ptr - o->m_cpu) % o->m_step))
				return o->m_name + ":" + std::to_string((value.ptr - o->m_cpu) / o->m_step);
		return "untracked";
	}

	static std::string handle(D3D12_GPU_DESCRIPTOR_HANDLE value) {
		for (const auto& [object, o] : live)
			if (o->m_gpu && value.ptr >= o->m_gpu && value.ptr < o->m_gpu + UINT64(o->m_descriptors) * o->m_step && !((value.ptr - o->m_gpu) % o->m_step))
				return o->m_name + ":" + std::to_string((value.ptr - o->m_gpu) / o->m_step);
		return "untracked";
	}

	static const s_object* buffer_at(UINT64 address, UINT64 size) noexcept {
		for (const auto& [object, o] : live)
			if (o->m_address && address >= o->m_address && address + size <= o->m_address + o->m_bytes)
				return o;
		return nullptr;
	}

	// mapped bytes are part of the line, as the gpu would read them now
	static std::string range(UINT64 address, UINT64 size) {
		if (!address)
			return "null";
		const auto* o = buffer_at(address, size);
		if (!o)
			return "untracked";
		const auto offset = address - o->m_address;
		return o->m_name + text("+%llu %llu bytes", offset, size) + (o->m_map ? text(" %016llx", digest(o->m_map + offset, size_t(size))) : "");
	}

	static std::string blend(const D3D12_BLEND_DESC& desc) {
		std::string out = text("{%d %d", desc.AlphaToCoverageEnable, desc.IndependentBlendEnable);
		for (const auto& rt : desc.RenderTarget)
			out += text(" [%d %d %d %d %d %d %d %d %d %u]", rt.BlendEnable, rt.LogicOpEnable, rt.SrcBlend, rt.DestBlend, rt.BlendOp, rt.SrcBlendAlpha,
				rt.DestBlendAlpha, rt.BlendOpAlpha, rt.LogicOp, rt.RenderTargetWriteMask);
		return out + "}";
	}

	static std::string resource(const D3D12_RESOURCE_DESC& desc) {
		return text("{%d %llu %llux%ux%u %u %d %u:%u %d %d}", desc.Dimension, desc.Alignment, desc.Width, desc.Height, desc.DepthOrArraySize,
			desc.MipLevels, desc.Format, desc.SampleDesc.Count, desc.SampleDesc.Quality, desc.Layout, desc.Flags);
	}

	static std::string pipeline(const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc) {
		std::string out = "{root=" + name(desc.pRootSignature);
		const std::pair<const char*, D3D12_SHADER_BYTECODE> stages[] = { { "vs", desc.VS }, { "ps", desc.PS }, { "ds", desc.DS }, { "hs", desc.HS },
			{ "gs", desc.GS } };
		for (const auto& [stage, code] : stages)
			if (code.BytecodeLength)
				out += text(" %s=%zu:%016llx", stage, code.BytecodeLength, digest(code.pShaderBytecode, code.BytecodeLength));
		out += text(" stream=%u blend=", desc.StreamOutput.NumEntries) + blend(desc.BlendState) + text(" mask=0x%x rasterizer=", desc.SampleMask) +
			words(desc.RasterizerState);
		const auto& depth = desc.DepthStencilState;
		out += text(" depth={%d %d %d %d %u %u", depth.DepthEnable, depth.DepthWriteMask, depth.DepthFunc, depth.StencilEnable, depth.StencilReadMask,
			depth.StencilWriteMask) + words(depth.FrontFace) + words(depth.BackFace) + "} layout=";
		list(out, desc.InputLayout.NumElements, desc.InputLayout.pInputElementDescs, [&](const D3D12_INPUT_ELEMENT_DESC& e) {
			out += text("{%s%u %d %u %u %d %u}", e.SemanticName, e.SemanticIndex, e.Format, e.InputSlot, e.AlignedByteOffset, e.InputSlotClass,
				e.InstanceDataStepRate);
		});
		out += text(" strip=%d topology=%d targets=", desc.IBStripCutValue, desc.PrimitiveTopologyType);
		list(out, desc.NumRenderTargets, desc.RTVFormats, [&](DXGI_FORMAT format) { out += std::to_string(format); });
		return out + text(" dsv=%d samples=%u:%u node=%u cached=%zu flags=%d}", desc.DSVFormat, desc.SampleDesc.Count, desc.SampleDesc.Quality,
			desc.NodeMask, desc.CachedPSO.CachedBlobSizeInBytes, desc.Flags);
	}

	static std::string barrier(const D3D12_RESOURCE_BARRIER& value) {
		if (value.Type != D3D12_RESOURCE_BARRIER_TYPE_TRANSITION)
			return "opaque";
		const auto& t = value.Transition;
		return "{" + name(t.pResource) + text(" 0x%x-0x%x subresource=0x%x flags=%d}", t.StateBefore, t.StateAfter, t.Subresource, value.Flags);
	}

	static std::string copy_location(const D3D12_TEXTURE_COPY_LOCATION& value) {
		if (value.Type == D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX)
			return "{" + name(value.pResource) + text(" subresource=%u}", value.SubresourceIndex);
		const auto& f = value.PlacedFootprint.Footprint;
		return "{" + name(value.pResource) + text(" offset=%llu %d %ux%ux%u pitch=%u}", value.PlacedFootprint.Offset, f.Format, f.Width, f.Height, f.Depth,
			f.RowPitch);
	}

	static std::string view(const D3D12_SHADER_RESOURCE_VIEW_DESC& desc) {
		if (desc.ViewDimension != D3D12_SRV_DIMENSION_TEXTURE2D)
			return "opaque";
		const auto& t = desc.Texture2D;
		return text("{%d 2d mapping=0x%x mips=%u+%u plane=%u clamp=%.9g}", desc.Format, desc.Shader4ComponentMapping, t.MostDetailedMip, t.MipLevels,
			t.PlaneSlice, t.ResourceMinLODClamp);
	}

	template <typename t>
	static void show(std::string& out, UINT count, const t& value) {
		if constexpr (std::is_same_v<t, IID>) {
			const auto* entry = find_interface(value);
			out += entry ? entry->m_kind : "unknown_iid";
		} else if constexpr (std::is_same_v<t, D3D12_CPU_DESCRIPTOR_HANDLE> || std::is_same_v<t, D3D12_GPU_DESCRIPTOR_HANDLE>) {
			out += handle(value);
		} else if constexpr (std::is_same_v<t, D3D12_RESOURCE_DESC>) {
			out += resource(value);
		} else if constexpr (std::is_same_v<t, D3D12_RESOURCE_ALLOCATION_INFO>) {
			out += text("{%llu %llu}", value.SizeInBytes, value.Alignment);
		} else if constexpr (std::is_floating_point_v<t>) {
			out += text("%.9g", value);
		} else if constexpr (std::is_enum_v<t>) {
			out += std::to_string(static_cast<long long>(value));
		} else if constexpr (std::is_integral_v<t>) {
			out += value == UINT_MAX ? "0xffffffff" : std::to_string(value);
		} else if constexpr (std::is_same_v<t, HWND>) {
			out += windows.contains(value) ? windows[value] : "null";
		} else if constexpr (std::is_same_v<t, HANDLE>) {
			out += events.contains(value) ? events[value] : value ? "out" : "null";
		} else if constexpr (std::is_pointer_v<t>) {
			using target = std::remove_pointer_t<t>;
			using plain = std::remove_const_t<target>;
			if (!value)
				out += "null";
			else if constexpr (std::is_base_of_v<IUnknown, plain>)
				out += name(value);
			else if constexpr (std::is_pointer_v<plain> && std::is_const_v<target>)
				list(out, count, value, [&](void* object) { out += name(object); });
			else if constexpr (!std::is_const_v<target>)
				out += "out";
			else if constexpr (std::is_same_v<plain, FLOAT>)
				list(out, 4, value, [&](float v) { out += text("%.9g", v); });
			else if constexpr (std::is_same_v<plain, D3D12_VIEWPORT>)
				list(out, count, value, [&](const D3D12_VIEWPORT& v) {
					out += text("{%.9g %.9g %.9g %.9g %.9g %.9g}", v.TopLeftX, v.TopLeftY, v.Width, v.Height, v.MinDepth, v.MaxDepth);
				});
			else if constexpr (std::is_same_v<plain, D3D12_RECT>)
				list(out, count, value, [&](const D3D12_RECT& v) { out += text("{%ld %ld %ld %ld}", v.left, v.top, v.right, v.bottom); });
			else if constexpr (std::is_same_v<plain, D3D12_CPU_DESCRIPTOR_HANDLE>)
				list(out, count, value, [&](D3D12_CPU_DESCRIPTOR_HANDLE v) { out += handle(v); });
			else if constexpr (std::is_same_v<plain, D3D12_RESOURCE_BARRIER>)
				list(out, count, value, [&](const D3D12_RESOURCE_BARRIER& v) { out += barrier(v); });
			else if constexpr (std::is_same_v<plain, D3D12_VERTEX_BUFFER_VIEW>)
				list(out, count, value, [&](const D3D12_VERTEX_BUFFER_VIEW& v) {
					out += "{" + range(v.BufferLocation, v.SizeInBytes) + text(" stride=%u}", v.StrideInBytes);
				});
			else if constexpr (std::is_same_v<plain, D3D12_INDEX_BUFFER_VIEW>)
				out += "{" + range(value->BufferLocation, value->SizeInBytes) + text(" format=%d}", value->Format);
			else if constexpr (std::is_same_v<plain, D3D12_RESOURCE_DESC>)
				out += resource(*value);
			else if constexpr (std::is_same_v<plain, D3D12_GRAPHICS_PIPELINE_STATE_DESC>)
				out += pipeline(*value);
			else if constexpr (std::is_same_v<plain, D3D12_TEXTURE_COPY_LOCATION>)
				out += copy_location(*value);
			else if constexpr (std::is_same_v<plain, D3D12_SHADER_RESOURCE_VIEW_DESC>)
				out += view(*value);
			else if constexpr (std::is_same_v<plain, D3D12_HEAP_PROPERTIES> || std::is_same_v<plain, D3D12_COMMAND_QUEUE_DESC> ||
				std::is_same_v<plain, D3D12_DESCRIPTOR_HEAP_DESC> || std::is_same_v<plain, D3D12_QUERY_HEAP_DESC> ||
				std::is_same_v<plain, D3D12_BOX> || std::is_same_v<plain, DXGI_SWAP_CHAIN_DESC1>)
				out += words(*value);
			else
				out += "opaque"; // the launcher refuses a trace with one
		} else {
			out += "opaque";
		}
	}

	static void describe(std::string&, UINT) {}
	template <typename t, typename... rest>
	static void describe(std::string& out, UINT count, const t& value, const rest&... others);
	template <typename... rest>
	static void describe(std::string& out, UINT count, const void* const& code, const SIZE_T& size, const rest&... others);
	template <typename... rest>
	static void describe(std::string& out, UINT count, const void* const& constants, const UINT& offset, const rest&... others);

	template <typename... rest>
	static void more(std::string& out, UINT count, const rest&... others) {
		if constexpr (sizeof...(others) > 0) {
			out += ", ";
			describe(out, count, others...);
		}
	}

	template <typename t, typename... rest>
	static void describe(std::string& out, UINT count, const t& value, const rest&... others) {
		show(out, count, value);
		if constexpr (std::is_same_v<t, UINT>)
			count = value;
		more(out, count, others...);
	}

	template <typename... rest>
	static void describe(std::string& out, UINT count, const void* const& code, const SIZE_T& size, const rest&... others) {
		out += text("%zu bytes %016llx", size, digest(code, size));
		more(out, count, others...);
	}

	// the values of SetGraphicsRoot32BitConstants
	template <typename... rest>
	static void describe(std::string& out, UINT count, const void* const& constants, const UINT& offset, const rest&... others) {
		list(out, count, static_cast<const float*>(constants), [&](float v) { out += text("%.9g", v); });
		more(out, count, offset, others...);
	}

	// addresses differ from run to run, the trace names the object and the place in it instead
	static void locate(const IID& iid, void* object) noexcept {
		s_raw raw;
		auto& o = *find(object);
		if (iid == __uuidof(ID3D12Resource)) {
			auto* buffer = static_cast<ID3D12Resource*>(object);
			if (const auto desc = buffer->GetDesc(); desc.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER) {
				o.m_address = buffer->GetGPUVirtualAddress();
				o.m_bytes = desc.Width;
			}
		} else if (iid == __uuidof(ID3D12DescriptorHeap)) {
			auto* heap = static_cast<ID3D12DescriptorHeap*>(object);
			const auto desc = heap->GetDesc();
			ComPtr<ID3D12Device> device;
			checked(heap->GetDevice(IID_PPV_ARGS(&device)), "heap device");
			o.m_descriptors = desc.NumDescriptors;
			o.m_step = device->GetDescriptorHandleIncrementSize(desc.Type);
			o.m_cpu = heap->GetCPUDescriptorHandleForHeapStart().ptr;
			if (desc.Flags & D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE)
				o.m_gpu = heap->GetGPUDescriptorHandleForHeapStart().ptr;
		}
	}

	static void await(ID3D12Fence* fence, UINT64 value) noexcept {
		s_raw raw;
		const owned_handle event(CreateEventW(nullptr, FALSE, FALSE, nullptr), CloseHandle);
		require(event && fence->SetEventOnCompletion(value, event.get()) == S_OK && WaitForSingleObject(event.get(), 20000) == WAIT_OBJECT_0 &&
			fence->GetCompletedValue() >= value && fence->GetCompletedValue() != UINT64_MAX, "gpu work did not finish");
	}

	void drain(ID3D12CommandQueue* queue) noexcept {
		s_raw raw;
		ComPtr<ID3D12Device> device;
		ComPtr<ID3D12Fence> fence;
		checked(queue->GetDevice(IID_PPV_ARGS(&device)), "queue device");
		checked(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)), "test fence");
		checked(queue->Signal(fence.Get(), 1), "test Signal");
		await(fence.Get(), 1);
	}

	// the references a call handed out. a Get with a count returns that many
	struct s_outputs {
		std::string& m_line;
		UINT m_count = 1;
		const IID* m_iid = nullptr;
		bool m_get;

		template <typename t>
		void add(t** out, UINT count, const IID& iid) {
			if (!out)
				return;
			m_line += " ->";
			for (UINT i = 0; i < count; ++i) {
				m_line += " " + (out[i] ? track(iid, out[i]).m_name : "null");
				if (out[i])
					locate(iid, out[i]);
			}
		}

		void take() {}
		template <typename t, typename... rest>
		void take(const t& value, const rest&... others) {
			if constexpr (std::is_same_v<t, UINT>) {
				if (m_get)
					m_count = value;
			} else if constexpr (std::is_same_v<t, IID>) {
				m_iid = &value;
			} else if constexpr (std::is_same_v<t, void**>) {
				if (m_iid) // not for the address a Map returns
					add(value, 1, *m_iid);
			} else if constexpr (std::is_pointer_v<t>) {
				using target = std::remove_pointer_t<t>;
				if constexpr (std::is_pointer_v<target> && !std::is_const_v<target>)
					if constexpr (std::is_base_of_v<IUnknown, std::remove_pointer_t<target>>)
						add(value, m_count, __uuidof(std::remove_pointer_t<target>));
			}
			take(others...);
		}
	};

	// runtime code can end in a jump to another hooked entry, which then returns into this executable like a library call
	template <typename fn, typename... args>
	static auto unobserved(fn next, args&&... values) {
		s_raw raw;
		return next(std::forward<args>(values)...);
	}

	// the few calls that need more than their arguments
	template <auto method>
	struct s_native {
		template <typename fn, typename t, typename... args>
		static auto call(std::string&, fn next, t* self, const args&... values) {
			return unobserved(next, self, values...);
		}
	};

	template <>
	struct s_native<&ID3D12Resource::Map> {
		template <typename fn>
		static HRESULT call(std::string&, fn next, ID3D12Resource* self, UINT part, const D3D12_RANGE* read, void** data) {
			const auto hr = unobserved(next, self, part, read, data);
			if (auto* o = find(self); SUCCEEDED(hr) && o && data)
				o->m_map = static_cast<BYTE*>(*data);
			return hr;
		}
	};

	template <>
	struct s_native<&ID3D12Resource::Unmap> {
		template <typename fn>
		static void call(std::string& line, fn next, ID3D12Resource* self, UINT part, const D3D12_RANGE* written) {
			if (auto* o = find(self); o && o->m_map) {
				line += text(" %llu bytes %016llx", o->m_bytes, digest(o->m_map, size_t(o->m_bytes)));
				o->m_map = nullptr;
			}
			unobserved(next, self, part, written);
		}
	};

	template <>
	struct s_native<&ID3D12GraphicsCommandList::Reset> {
		template <typename fn>
		static HRESULT call(std::string&, fn next, ID3D12GraphicsCommandList* self, ID3D12CommandAllocator* allocator, ID3D12PipelineState* pso) {
			if (auto* o = find(self))
				o->m_ranges.clear();
			return unobserved(next, self, allocator, pso);
		}
	};

	template <>
	struct s_native<&ID3D12GraphicsCommandList::IASetVertexBuffers> {
		template <typename fn>
		static void call(std::string&, fn next, ID3D12GraphicsCommandList* self, UINT first, UINT count, const D3D12_VERTEX_BUFFER_VIEW* views) {
			for (UINT i = 0; views && i < count; ++i)
				if (const auto* o = buffer_at(views[i].BufferLocation, views[i].SizeInBytes); o && o->m_map)
					find(self)->m_ranges.emplace_back(views[i].BufferLocation, views[i].SizeInBytes);
			unobserved(next, self, first, count, views);
		}
	};

	template <>
	struct s_native<&ID3D12CommandQueue::ExecuteCommandLists> {
		template <typename fn>
		static void call(std::string& line, fn next, ID3D12CommandQueue* self, UINT count, ID3D12CommandList* const* lists) {
			// written after it was bound would show here
			for (UINT i = 0; i < count; ++i)
				for (const auto& [address, size] : find(lists[i])->m_ranges)
					line += " reads " + range(address, size);
			unobserved(next, self, count, lists);
			s.m_queue = self;
			drain(self);
		}
	};

	template <>
	struct s_native<&ID3D12CommandQueue::Signal> {
		template <typename fn>
		static HRESULT call(std::string&, fn next, ID3D12CommandQueue* self, ID3D12Fence* fence, UINT64 value) {
			const auto hr = unobserved(next, self, fence, value);
			if (hr == S_OK) {
				await(fence, value);
				find(fence)->m_signaled = value;
			}
			return hr;
		}
	};

	template <>
	struct s_native<&ID3D12Fence::GetCompletedValue> {
		template <typename fn>
		static UINT64 call(std::string&, fn next, ID3D12Fence* self) {
			const auto value = unobserved(next, self);
			require(value == find(self)->m_signaled, "fence value the library did not signal");
			if (!value || !s.m_held_fences)
				return value;
			--s.m_held_fences;
			return value - 1;
		}
	};

	// hardware is asked for, WARP is given
	template <>
	struct s_native<&IDXGIFactory6::EnumAdapterByGpuPreference> {
		template <typename fn>
		static HRESULT call(std::string&, fn, IDXGIFactory6* self, UINT, DXGI_GPU_PREFERENCE, REFIID iid, void** out) {
			s_raw raw;
			return self->EnumWarpAdapter(iid, out);
		}
	};

	template <>
	struct s_native<&IDXGISwapChain::Present> {
		template <typename fn>
		static HRESULT call(std::string&, fn next, IDXGISwapChain* self, UINT interval, UINT flags) {
			{
				s_raw raw;
				ComPtr<IDXGISwapChain3> chain;
				ComPtr<ID3D12Resource> buffer;
				checked(self->QueryInterface(IID_PPV_ARGS(&chain)), "drawn swapchain");
				checked(chain->GetBuffer(chain->GetCurrentBackBufferIndex(), IID_PPV_ARGS(&buffer)), "drawn buffer");
				require(s.m_queue, "Present without an execute");
				s.m_colors = pixels(s.m_queue, buffer.Get());
			}
			const auto hr = unobserved(next, self, interval, flags);
			drain(s.m_queue);
			return hr;
		}
	};

	template <auto method>
	struct s_hook;

	// a member function returns a class through a hidden pointer behind self
	template <typename t, typename result, typename... args, result (STDMETHODCALLTYPE t::*method)(args...)>
		requires std::is_class_v<result>
	struct s_hook<method> {
		using fn = result* (STDMETHODCALLTYPE*)(t*, result*, args...);
		static inline size_t slot = 0;
		static inline const char* call = "";

		static result* STDMETHODCALLTYPE entry(t* self, result* out, args... values) {
			const auto next = reinterpret_cast<fn>(original(self, slot));
			if (!from_library(_ReturnAddress()))
				return next(self, out, values...);
			std::string line = name(self) + "." + call + "(";
			describe(line, 1, values...);
			line += ") = ";
			unobserved(next, self, out, values...);
			show(line, 1, *out);
			log(line);
			return out;
		}
	};

	template <typename t, typename result, typename... args, result (STDMETHODCALLTYPE t::*method)(args...)>
		requires (!std::is_class_v<result>)
	struct s_hook<method> {
		using fn = result (STDMETHODCALLTYPE*)(t*, args...);
		static inline size_t slot = 0;
		static inline const char* call = "";

		static result STDMETHODCALLTYPE entry(t* self, args... values) {
			const auto next = reinterpret_cast<fn>(original(self, slot));
			if (!from_library(_ReturnAddress()))
				return next(self, values...);

			std::string line = name(self) + "." + call + "(";
			describe(line, 1, values...);
			line += ")";
			s_outputs outputs{ line, 1, nullptr, std::strstr(call, "Get") != nullptr };
			if constexpr (std::is_void_v<result>) {
				s_native<method>::call(line, next, self, values...);
				outputs.take(values...);
				log(line);
			} else {
				// the helpers of d3dx12.h use the device without a check, and asking for it cannot fail
				if constexpr (std::is_same_v<result, HRESULT> && !std::is_same_v<t, ID3D12DeviceChild>) {
					HRESULT refused = S_OK;
					if (take(call, refused)) {
						log(line + " refused " + text("0x%08lx", refused));
						return refused;
					}
				}
				const result value = s_native<method>::call(line, next, self, values...);
				bool ok = true;
				if constexpr (std::is_same_v<result, HRESULT>) {
					line += text(" = 0x%08lx", value);
					ok = SUCCEEDED(value);
				} else if (std::is_pointer_v<result> || !std::strcmp(call, "GetGPUVirtualAddress")) {
					line += value ? " = set" : " = null";
				} else if constexpr (!std::is_pointer_v<result>) {
					line += " = " + std::to_string(value);
				}
				if (ok)
					outputs.take(values...);
				log(line);
				return value;
			}
		}
	};

	// a fake object whose entries tell their own index, so no index is written by hand
	static size_t revealed = SIZE_MAX;
	template <size_t slot>
	static size_t STDMETHODCALLTYPE reveal(void*, size_t out) {
		revealed = slot;
		return out; // where a returned class would be
	}

	template <size_t... slot>
	static void** reveal_table(std::index_sequence<slot...>) {
		static void* table[] = { reinterpret_cast<void*>(&reveal<slot>)... };
		return table;
	}

	template <typename t>
	static t dummy() {
		static std::remove_cv_t<std::remove_reference_t<t>> value{};
		return value;
	}

	template <typename t, typename result, typename... args>
	static size_t slot_of(result (STDMETHODCALLTYPE t::*method)(args...)) {
		void** table = reveal_table(std::make_index_sequence<160>{});
		revealed = SIZE_MAX;
		(reinterpret_cast<t*>(&table)->*method)(dummy<args>()...);
		require(revealed != SIZE_MAX, "vtable slot");
		return revealed;
	}

	template <auto method>
	static void observe(const char* call) {
		using hook = s_hook<method>;
		hook::slot = slot_of(method);
		hook::call = call;
		interfaces.back().m_methods.push_back({ hook::slot, reinterpret_cast<void*>(&hook::entry) });
	}

	static void add_interface(const IID& iid, const IID& base, const char* type) {
		std::string kind = type;
		for (const char* prefix : { "ID3D12", "IDXGI", "ID" }) // the last one leaves CompositionDevice
			if (kind.starts_with(prefix)) {
				kind.erase(0, std::strlen(prefix));
				break;
			}
		while (std::isdigit(static_cast<unsigned char>(kind.back())))
			kind.pop_back();
		interfaces.push_back({ iid, base, kind, {} });
	}

	static size_t slots(const s_interface* entry) noexcept {
		size_t total = 3;
		for (; entry; entry = find_interface(entry->m_base))
			total += entry->m_methods.size();
		return total;
	}

	static void add_interfaces() {
#define INTERFACE(type, base) add_interface(__uuidof(type), __uuidof(base), #type);
#define OBSERVE(type, method) observe<&type::method>(#method);
#include "methods.inl"
		// no gap and nothing after the last one: every call through these interfaces is seen
		for (const auto& entry : interfaces) {
			size_t next = slots(find_interface(entry.m_base));
			for (const auto& method : entry.m_methods)
				require(method.m_slot == next++, "methods.inl does not list every method in order");
		}

		// only what a window with per-pixel alpha uses. the launcher refuses a source that calls more
		INTERFACE(IDCompositionDevice, IUnknown)
		OBSERVE(IDCompositionDevice, Commit)
		OBSERVE(IDCompositionDevice, CreateTargetForHwnd)
		OBSERVE(IDCompositionDevice, CreateVisual)
		INTERFACE(IDCompositionTarget, IUnknown)
		OBSERVE(IDCompositionTarget, SetRoot)
		INTERFACE(IDCompositionVisual, IUnknown)
		OBSERVE(IDCompositionVisual, SetContent)
#undef INTERFACE
#undef OBSERVE
	}

	c_scope::c_scope(const char* name) noexcept : m_name(s.m_scope) {
		s.m_scope = name;
		observed = true;
		note("> %s", name);
	}

	c_scope::~c_scope() {
		verify_hooks();
		s.m_scope = m_name;
		observed = m_name != nullptr;
	}

	size_t pixels(ID3D12CommandQueue* queue, ID3D12Resource* target) noexcept {
		s_raw raw;
		ComPtr<ID3D12Device> device;
		checked(target->GetDevice(IID_PPV_ARGS(&device)), "readback device");
		const auto desc = target->GetDesc();
		D3D12_PLACED_SUBRESOURCE_FOOTPRINT layout{};
		UINT64 size = 0;
		device->GetCopyableFootprints(&desc, 0, 1, 0, &layout, nullptr, nullptr, &size);
		const D3D12_HEAP_PROPERTIES heap{ D3D12_HEAP_TYPE_READBACK };
		D3D12_RESOURCE_DESC buffer{ D3D12_RESOURCE_DIMENSION_BUFFER, 0, size, 1, 1, 1, DXGI_FORMAT_UNKNOWN, { 1, 0 }, D3D12_TEXTURE_LAYOUT_ROW_MAJOR };
		ComPtr<ID3D12Resource> copy;
		ComPtr<ID3D12CommandAllocator> allocator;
		ComPtr<ID3D12GraphicsCommandList> list;
		checked(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&copy)),
			"readback buffer");
		checked(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)), "readback allocator");
		checked(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&list)), "readback list");
		D3D12_RESOURCE_BARRIER barrier{ D3D12_RESOURCE_BARRIER_TYPE_TRANSITION };
		barrier.Transition = { target, 0, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_SOURCE };
		list->ResourceBarrier(1, &barrier);
		D3D12_TEXTURE_COPY_LOCATION from{ target, D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX }, to{ copy.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT };
		to.PlacedFootprint = layout;
		list->CopyTextureRegion(&to, 0, 0, 0, &from, nullptr);
		std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
		list->ResourceBarrier(1, &barrier);
		checked(list->Close(), "readback Close");
		ID3D12CommandList* const lists[] = { list.Get() };
		queue->ExecuteCommandLists(1, lists);
		drain(queue);
		void* mapped = nullptr;
		checked(copy->Map(0, nullptr, &mapped), "readback Map");
		auto hash = digest(nullptr, 0);
		std::set<UINT> colors;
		for (UINT y = 0; y < desc.Height; ++y) {
			const auto* row = static_cast<const BYTE*>(mapped) + size_t(y) * layout.Footprint.RowPitch;
			hash = digest(row, size_t(desc.Width) * 4, hash);
			colors.insert(reinterpret_cast<const UINT*>(row), reinterpret_cast<const UINT*>(row) + desc.Width);
		}
		copy->Unmap(0, nullptr);
		note("test: pixels %llux%u format=%d colors=%zu %016llx", desc.Width, desc.Height, desc.Format, colors.size(), hash);
		return colors.size();
	}

	size_t last_colors() noexcept {
		return std::exchange(s.m_colors, 0);
	}

	void messages(IUnknown* device) noexcept {
		s_raw raw;
		ComPtr<ID3D12InfoQueue> queue;
		checked(device->QueryInterface(IID_PPV_ARGS(&queue)), "D3D info queue");
		const auto count = queue->GetNumStoredMessages();
		UINT problems = 0;
		std::vector<BYTE> bytes;
		for (UINT64 i = 0; i < count; ++i) {
			SIZE_T size = 0;
			queue->GetMessage(i, nullptr, &size);
			bytes.resize(size);
			const auto message = reinterpret_cast<D3D12_MESSAGE*>(bytes.data());
			checked(queue->GetMessage(i, message, &size), "D3D message");
			if (message->ID == D3D12_MESSAGE_ID_DRAW_EMPTY_SCISSOR_RECTANGLE) {
				note("test: debug layer notes an empty scissor"); // valid, only replay records one
			} else if (message->Severity <= D3D12_MESSAGE_SEVERITY_WARNING) {
				std::printf("D3D12 #%d: %.800s\n", int(message->ID), message->pDescription);
				++problems;
			}
		}
		require(!problems && !queue->GetNumMessagesDiscardedByMessageCountLimit(), "debug layer message");
		queue->ClearStoredMessages();
		note("test: debug layer clean");
	}

	// a private desktop keeps the library's own window off the user's screen and Present results stable
	[[noreturn]] static void isolate(const char* test) {
		const owned_handle job(CreateJobObjectW(nullptr, nullptr), CloseHandle);
		JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};
		limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
		FGUI_CHECK(job && SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &limit, sizeof(limit)));
		FGUI_CHECK(AssignProcessToJobObject(job.get(), GetCurrentProcess()));
		auto desktop_name = L"flashgui_owned_" + std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(GetTickCount64());
		const auto desktop = CreateDesktopW(desktop_name.c_str(), nullptr, nullptr, 0,
			DESKTOP_CREATEWINDOW | DESKTOP_READOBJECTS | DESKTOP_WRITEOBJECTS | DESKTOP_HOOKCONTROL, nullptr);
		FGUI_CHECK(desktop);
		HANDLE output = nullptr;
		FGUI_CHECK(DuplicateHandle(GetCurrentProcess(), GetStdHandle(STD_OUTPUT_HANDLE), GetCurrentProcess(), &output, 0, TRUE,
			DUPLICATE_SAME_ACCESS));
		const auto child = launch_owned(desktop_name, test, output);
		DWORD code = 43;
		require(WaitForSingleObject(child.get(), 100000) == WAIT_OBJECT_0 && GetExitCodeProcess(child.get(), &code), "child timeout");
		std::_Exit(int(code));
	}

	void start(const char* test) {
		s.m_name = test;
		if (std::wstring_view(GetCommandLineW()).substr(0, 15) != L"flashgui_owned_")
			isolate(test);
		require(!std::setvbuf(stdout, nullptr, _IONBF, 0) && !std::setvbuf(stderr, nullptr, _IONBF, 0), "stdout");
		// the third window of a process on a private desktop would take two seconds in the text service
		ImmDisableIME(0);
		ComPtr<ID3D12Debug> debug;
		if (FAILED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug))))
			FGUI_SKIP("D3D12 debug layer unavailable");
		debug->EnableDebugLayer();
		require(!fopen_s(&s.m_log, (std::string(test) + ".trace").c_str(), "wbx"), "new trace file");
		add_interfaces();
		std::thread([] {
			for (int i = 0; i < 900 && !finished; ++i)
				Sleep(100);
			if (!finished)
				stop("watchdog");
		}).detach();
	}

	void finish(bool retained) noexcept {
		require(!s.m_scope && !s.m_nth, "case ended inside a call or with an armed fault");
		note("test: library holds %d references", held());
		require(retained || !held(), "leaked references");
		log("END");
		require(!std::fclose(std::exchange(s.m_log, nullptr)), "trace file");
		finished = true;
	}

	static bool probed() noexcept {
		return observed && !bypass;
	}

	static bool refused(const char* call, HRESULT& hr, const std::string& line) noexcept {
		if (!take(call, hr))
			return false;
		log(line + " refused " + text("0x%08lx", hr));
		return true;
	}

	static bool from_dx12(const char* file) noexcept {
		return probed() && std::strstr(file, "dx12_");
	}

	static std::string window_name(HWND hwnd) {
		return windows.contains(hwnd) ? windows[hwnd] : "window";
	}
}

using namespace fgui::tests::dx12;

HRESULT probe_create_device11(IDXGIAdapter*, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL*, UINT, UINT, ID3D11Device**,
	D3D_FEATURE_LEVEL*, ID3D11DeviceContext**) noexcept {
	stop("unexpected D3D11CreateDevice");
}

template <typename fn>
static HRESULT create(const char* call, std::string line, REFIID iid, void** out, fn next) noexcept {
	HRESULT hr = S_OK;
	if (refused(call, hr, line))
		return hr;
	{
		s_raw raw;
		hr = next();
	}
	line += text(" = 0x%08lx", hr);
	if (SUCCEEDED(hr))
		line += " -> " + track(iid, *out).m_name;
	log(line);
	return hr;
}

HRESULT probe_create_device(IUnknown* adapter, D3D_FEATURE_LEVEL level, REFIID iid, void** out) noexcept {
	require(probed(), "D3D12CreateDevice outside of a public call");
	{
		s_raw raw;
		ComPtr<IDXGIAdapter1> given;
		DXGI_ADAPTER_DESC1 desc{};
		require(adapter && SUCCEEDED(adapter->QueryInterface(IID_PPV_ARGS(&given))) && SUCCEEDED(given->GetDesc1(&desc)) &&
			(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE), "not the WARP adapter");
	}
	std::string line = "D3D12CreateDevice(";
	describe(line, 1, adapter, level, iid);
	return create("D3D12CreateDevice", line + ")", iid, out, [&] { return D3D12CreateDevice(adapter, level, iid, out); });
}

HRESULT probe_create_factory(UINT flags, REFIID iid, void** out) noexcept {
	require(probed(), "CreateDXGIFactory2 outside of a public call");
	std::string line = "CreateDXGIFactory2(";
	describe(line, 1, flags, iid);
	return create("CreateDXGIFactory2", line + ")", iid, out, [&] { return CreateDXGIFactory2(flags, iid, out); });
}

HRESULT probe_create_composition(IDXGIDevice* device, REFIID iid, void** out) noexcept {
	require(probed(), "DCompositionCreateDevice outside of a public call");
	std::string line = "DCompositionCreateDevice(";
	describe(line, 1, device, iid);
	return create("DCompositionCreateDevice", line + ")", iid, out, [&] { return DCompositionCreateDevice(device, iid, out); });
}

// coverage bytes of an installed font change while the system-wide cache warms up, an isolated factory reads it too.
// the same files from memory never touch it
static HRESULT STDMETHODCALLTYPE memory_fonts(IDWriteFactory* self, IDWriteFontCollection** out, BOOL) {
	ComPtr<IDWriteFactory5> factory;
	ComPtr<IDWriteInMemoryFontFileLoader> loader;
	ComPtr<IDWriteFontSetBuilder1> builder;
	ComPtr<IDWriteFontSet> set;
	ComPtr<IDWriteFontCollection1> fonts;
	checked(self->QueryInterface(IID_PPV_ARGS(&factory)), "IDWriteFactory5");
	checked(factory->CreateInMemoryFontFileLoader(&loader), "font loader");
	checked(factory->RegisterFontFileLoader(loader.Get()), "font loader registration");
	checked(factory->CreateFontSetBuilder(&builder), "font set builder");
	wchar_t folder[MAX_PATH];
	require(GetWindowsDirectoryW(folder, MAX_PATH) != 0, "windows folder");
	for (const auto* name : { L"verdana.ttf", L"verdanab.ttf", L"verdanai.ttf", L"verdanaz.ttf" }) {
		std::ifstream file(std::wstring(folder) + L"\\Fonts\\" + name, std::ios::binary);
		const std::vector<char> bytes{ std::istreambuf_iterator<char>(file), {} };
		require(!bytes.empty(), "Verdana file");
		ComPtr<IDWriteFontFile> font;
		checked(loader->CreateInMemoryFontFileReference(factory.Get(), bytes.data(), UINT32(bytes.size()), nullptr, &font), "font bytes"); // copied
		checked(builder->AddFontFile(font.Get()), "font file");
	}
	checked(builder->CreateFontSet(&set), "font set");
	checked(factory->CreateFontCollectionFromFontSet(set.Get(), &fonts), "font collection");
	*out = fonts.Detach();
	return S_OK;
}

HRESULT probe_create_dwrite(DWRITE_FACTORY_TYPE, REFIID iid, IUnknown** out) noexcept {
	const auto hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_ISOLATED, iid, out);
	if (SUCCEEDED(hr))
		patch(*out, 3, reinterpret_cast<void*>(&memory_fonts)); // GetSystemFontCollection
	return hr;
}

ATOM probe_register_class(const WNDCLASSEXW* type) noexcept {
	if (probed())
		log("RegisterClassExW");
	return RegisterClassExW(type);
}

BOOL probe_unregister_class(const wchar_t* type, HINSTANCE instance) noexcept {
	const auto result = UnregisterClassW(type, instance);
	if (probed())
		log("UnregisterClassW = " + std::to_string(result));
	return result;
}

HWND probe_create_window(DWORD extended, const wchar_t* type, const wchar_t* title, DWORD style, int x, int y, int width, int height,
	HWND parent, HMENU menu, HINSTANCE instance, void* parameter) noexcept {
	const auto hwnd = CreateWindowExW(extended, type, title, style, x, y, width, height, parent, menu, instance, parameter);
	if (probed() && hwnd) {
		windows[hwnd] = "window#" + std::to_string(++ids["window"]);
		log("CreateWindowExW -> " + windows[hwnd]);
	}
	return hwnd;
}

BOOL probe_destroy_window(HWND hwnd) noexcept {
	if (probed())
		log("DestroyWindow " + window_name(hwnd));
	return DestroyWindow(hwnd);
}

BOOL probe_show_window(HWND hwnd, int command) noexcept {
	if (probed())
		log("ShowWindow " + window_name(hwnd) + " " + std::to_string(command));
	return ShowWindow(hwnd, command);
}

HANDLE probe_create_event(SECURITY_ATTRIBUTES* security, BOOL manual, BOOL signaled, const wchar_t* name) noexcept {
	require(probed(), "CreateEventW outside of a public call");
	const auto line = text("CreateEventW(%d, %d)", manual, signaled);
	HRESULT hr = S_OK;
	if (refused("CreateEventW", hr, line))
		return nullptr;
	const auto handle = CreateEventW(security, manual, signaled, name);
	require(handle, "event");
	log(line + " -> " + (events[handle] = "event#" + std::to_string(++ids["event"])));
	return handle;
}

BOOL probe_close_handle(HANDLE handle) noexcept {
	if (const auto event = events.find(handle); event != events.end()) {
		log("CloseHandle " + event->second);
		events.erase(event);
	}
	return CloseHandle(handle);
}

DWORD probe_wait(HANDLE handle, DWORD timeout) noexcept {
	require(probed() && events.contains(handle), "wait for something unknown");
	const auto line = "WaitForSingleObject(" + events[handle] + ", " + (timeout == INFINITE ? "INFINITE" : std::to_string(timeout)) + ")";
	HRESULT hr = S_OK;
	if (refused("WaitForSingleObject", hr, line)) {
		SetLastError(ERROR_INVALID_HANDLE);
		return WAIT_FAILED;
	}
	const auto result = WaitForSingleObject(handle, (std::min)(timeout, DWORD(20000)));
	require(timeout != INFINITE || result == WAIT_OBJECT_0, "library wait did not end");
	log(line + " = " + std::to_string(result));
	return result;
}

void probe_sleep(DWORD ms) noexcept {
	if (probed())
		return log("Sleep " + std::to_string(ms));
	Sleep(ms);
}

ULONGLONG probe_ticks() noexcept {
	if (!probed())
		return GetTickCount64();
	log("GetTickCount64 = " + std::to_string(s.m_clock));
	return s.m_clock;
}

void probe_debug_output(const char* message) noexcept {
	if (!probed())
		return OutputDebugStringA(message);
	std::string line = message;
	while (!line.empty() && line.back() == '\n')
		line.pop_back();
	log("OutputDebugStringA " + line);
}

BOOL probe_get_module(DWORD flags, const wchar_t* name, HMODULE* out) noexcept {
	if (probed())
		log("GetModuleHandleExW " + std::to_string(flags));
	return GetModuleHandleExW(flags, name, out);
}

BOOL probe_free_library(HMODULE module) noexcept {
	if (probed())
		log("FreeLibrary");
	return FreeLibrary(module);
}

BOOL probe_client_rect(const char* file, HWND hwnd, RECT* rect) noexcept {
	const auto result = GetClientRect(hwnd, rect);
	if (from_dx12(file))
		note("GetClientRect %s = %d %ldx%ld", window_name(hwnd).c_str(), result, result ? rect->right : 0, result ? rect->bottom : 0);
	return result;
}

BOOL probe_is_iconic(const char* file, HWND hwnd) noexcept {
	const auto result = IsIconic(hwnd);
	if (from_dx12(file))
		note("IsIconic %s = %d", window_name(hwnd).c_str(), result);
	return result;
}

BOOL probe_is_window(const char* file, HWND hwnd) noexcept {
	const auto result = IsWindow(hwnd);
	if (from_dx12(file))
		note("IsWindow %s = %d", window_name(hwnd).c_str(), result);
	return result;
}
