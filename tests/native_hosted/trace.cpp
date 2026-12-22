#define FGUI_PROBES
#include "seam.h"
#include "trace.h"
#include "owned_process.h"
#include <d3d11sdklayers.h>
#include <dwrite_3.h>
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

using Microsoft::WRL::ComPtr;

namespace fgui::tests::hosted {
	struct s_object {
		std::string m_name;
		const char* m_kind = "";
		int m_refs = 0; // library references only
		bool m_host = false;
		BYTE* m_map = nullptr;
		UINT m_bytes = 0;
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
		rules m_rule = rules::native;
		FILE* m_log = nullptr;
		const char* m_method = nullptr;
		UINT m_nth = 0;
		HRESULT m_result = S_OK;
		UINT m_held_queries = 0;
		ULONGLONG m_clock = 1000, m_timestamp = 0;
		size_t m_colors = 0;
		bool m_finished = false;
	};

	static s_state s;
	static std::deque<s_object> objects;
	static std::unordered_map<void*, s_object*> live;
	static std::map<std::string, UINT> ids;
	static std::unordered_map<HWND, std::string> windows;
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

	// called before the native action, which never happens
	static void judge(const char* call) noexcept {
		if (s.m_rule != rules::hosted)
			return;
		note("FINDING case=%s call=%s scope=%s native=not_called", s.m_name, call, s.m_scope);
		std::printf("FINDING case=%s call=%s scope=%s native=not_called\n", s.m_name, call, s.m_scope);
		terminate(42);
	}

	// true if the test refuses this call
	static bool take(const char* method, HRESULT& result) noexcept {
		if (!s.m_nth || (s.m_method && std::strcmp(s.m_method, method)) || --s.m_nth)
			return false;
		result = s.m_result;
		return true;
	}

	void arm(const char* method, UINT nth, HRESULT hr) noexcept {
		require(nth && !s.m_nth && FAILED(hr), "fault request");
		s.m_method = method;
		s.m_nth = nth;
		s.m_result = hr;
		note("test: refuses call %u of %s with 0x%08lx", nth, method ? method : "any", static_cast<unsigned long>(hr));
	}

	bool fired() noexcept {
		return !std::exchange(s.m_nth, 0);
	}

	void hold_queries(UINT polls) noexcept {
		s.m_held_queries = polls;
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

	// without the debug layer the D3D11 runtime rewrites the table of a context while it is used, which would lose calls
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
		if (!entry) {
			judge("unobserved_interface");
			stop("unobserved interface");
		}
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
		if (kind == "DeviceContext") {
			s_raw raw;
			kind = static_cast<ID3D11DeviceContext*>(object)->GetType() == D3D11_DEVICE_CONTEXT_DEFERRED ? "deferred" : "immediate";
		}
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
		if (!entry && iid != __uuidof(IUnknown)) {
			judge("unobserved_interface");
			stop("unobserved interface");
		}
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

	static std::string blend(const D3D11_BLEND_DESC& desc) {
		std::string out = text("{%d %d", desc.AlphaToCoverageEnable, desc.IndependentBlendEnable);
		for (const auto& rt : desc.RenderTarget)
			out += text(" [%d %d %d %d %d %d %d %u]", rt.BlendEnable, rt.SrcBlend, rt.DestBlend, rt.BlendOp, rt.SrcBlendAlpha, rt.DestBlendAlpha,
				rt.BlendOpAlpha, rt.RenderTargetWriteMask);
		return out + "}";
	}

	static std::string depth_stencil(const D3D11_DEPTH_STENCIL_DESC& desc) {
		return text("{%d %d %d %d %u %u", desc.DepthEnable, desc.DepthWriteMask, desc.DepthFunc, desc.StencilEnable, desc.StencilReadMask,
			desc.StencilWriteMask) + words(desc.FrontFace) + words(desc.BackFace) + "}";
	}

	template <typename t>
	inline constexpr bool is_list = std::is_same_v<t, D3D11_RECT> || std::is_same_v<t, D3D11_VIEWPORT> || std::is_same_v<t, UINT> ||
		std::is_same_v<t, INT> || std::is_same_v<t, D3D_FEATURE_LEVEL>;

	template <typename t, typename fn>
	static void list(std::string& out, UINT count, const t* values, fn print) {
		out += "[";
		for (UINT i = 0; i < count; ++i) {
			out += i ? " " : "";
			print(values[i]);
		}
		out += "]";
	}

	template <typename t>
	static void show(std::string& out, UINT count, const t& value) {
		if constexpr (std::is_same_v<t, IID>) {
			const auto* entry = find_interface(value);
			out += entry ? entry->m_kind : "unknown_iid";
		} else if constexpr (std::is_floating_point_v<t>) {
			out += text("%.9g", value);
		} else if constexpr (std::is_enum_v<t>) {
			out += std::to_string(static_cast<long long>(value));
		} else if constexpr (std::is_integral_v<t>) {
			out += value == UINT_MAX ? "0xffffffff" : std::to_string(value);
		} else if constexpr (std::is_same_v<t, HWND>) {
			out += windows.contains(value) ? windows[value] : "null";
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
			else if constexpr (std::is_same_v<plain, D3D11_VIEWPORT>)
				list(out, count, value, [&](const D3D11_VIEWPORT& v) {
					out += text("{%.9g %.9g %.9g %.9g %.9g %.9g}", v.TopLeftX, v.TopLeftY, v.Width, v.Height, v.MinDepth, v.MaxDepth);
				});
			else if constexpr (std::is_same_v<plain, UINT> || std::is_same_v<plain, INT> || std::is_same_v<plain, D3D_FEATURE_LEVEL>)
				list(out, count, value, [&](plain v) { out += std::to_string(v); });
			else if constexpr (std::is_same_v<plain, D3D11_RECT>)
				list(out, count, value, [&](const D3D11_RECT& v) { out += text("{%ld %ld %ld %ld}", v.left, v.top, v.right, v.bottom); });
			else if constexpr (std::is_same_v<plain, D3D11_BLEND_DESC>)
				out += blend(*value);
			else if constexpr (std::is_same_v<plain, D3D11_DEPTH_STENCIL_DESC>)
				out += depth_stencil(*value);
			else if constexpr (std::is_same_v<plain, D3D11_BUFFER_DESC> || std::is_same_v<plain, D3D11_TEXTURE2D_DESC> ||
				std::is_same_v<plain, D3D11_QUERY_DESC> || std::is_same_v<plain, D3D11_RASTERIZER_DESC> ||
				std::is_same_v<plain, D3D11_SAMPLER_DESC> || std::is_same_v<plain, DXGI_SWAP_CHAIN_DESC1>)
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
	static void describe(std::string& out, UINT count, const D3D11_BUFFER_DESC* const& desc, const D3D11_SUBRESOURCE_DATA* const& data,
		const rest&... others);
	template <typename... rest>
	static void describe(std::string& out, UINT count, const D3D11_TEXTURE2D_DESC* const& desc, const D3D11_SUBRESOURCE_DATA* const& data,
		const rest&... others);
	template <typename... rest>
	static void describe(std::string& out, UINT count, const D3D11_INPUT_ELEMENT_DESC* const& layout, const UINT& size, const rest&... others);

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

	template <typename... rest>
	static void describe(std::string& out, UINT count, const D3D11_BUFFER_DESC* const& desc, const D3D11_SUBRESOURCE_DATA* const& data,
		const rest&... others) {
		show(out, count, desc);
		out += data ? text(", data %016llx", digest(data->pSysMem, desc->ByteWidth)) : ", null";
		more(out, count, others...);
	}

	template <typename... rest>
	static void describe(std::string& out, UINT count, const D3D11_TEXTURE2D_DESC* const& desc, const D3D11_SUBRESOURCE_DATA* const& data,
		const rest&... others) {
		show(out, count, desc);
		if (data) {
			auto hash = digest(nullptr, 0);
			for (UINT y = 0; y < desc->Height; ++y)
				hash = digest(static_cast<const BYTE*>(data->pSysMem) + size_t(y) * data->SysMemPitch, size_t(desc->Width) * 4, hash);
			out += text(", pitch %u %016llx", data->SysMemPitch, hash);
		} else {
			out += ", null";
		}
		more(out, count, others...);
	}

	template <typename... rest>
	static void describe(std::string& out, UINT count, const D3D11_INPUT_ELEMENT_DESC* const& layout, const UINT& size, const rest&... others) {
		list(out, size, layout, [&](const D3D11_INPUT_ELEMENT_DESC& e) {
			out += text("{%s%u %d %u %u %d %u}", e.SemanticName, e.SemanticIndex, e.Format, e.InputSlot, e.AlignedByteOffset, e.InputSlotClass,
				e.InstanceDataStepRate);
		});
		more(out, count, others...);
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
			for (UINT i = 0; i < count; ++i)
				m_line += " " + (out[i] ? track(iid, out[i]).m_name : "null");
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
				require(m_iid, "output without an interface");
				add(value, 1, *m_iid);
			} else if constexpr (std::is_same_v<t, ID3D11ClassInstance**>) {
				add(value, value ? *std::get<0>(std::tie(others...)) : 0, __uuidof(ID3D11ClassInstance));
			} else if constexpr (std::is_same_v<t, ID3D11DepthStencilView**>) {
				add(value, 1, __uuidof(ID3D11DepthStencilView));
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
	struct s_native<&ID3D11DeviceContext::Map> {
		template <typename fn>
		static HRESULT call(std::string&, fn next, ID3D11DeviceContext* self, ID3D11Resource* resource, UINT part, D3D11_MAP type, UINT flags,
			D3D11_MAPPED_SUBRESOURCE* mapped) {
			const auto hr = unobserved(next, self, resource, part, type, flags, mapped);
			auto* o = find(resource);
			if (FAILED(hr) || !o)
				return hr;
			s_raw raw;
			ComPtr<ID3D11Buffer> buffer;
			if (FAILED(resource->QueryInterface(IID_PPV_ARGS(&buffer))))
				return hr;
			D3D11_BUFFER_DESC desc{};
			buffer->GetDesc(&desc);
			o->m_map = static_cast<BYTE*>(mapped->pData);
			o->m_bytes = desc.ByteWidth;
			// undefined after a discard anyway. a fixed pattern makes the digest of the whole buffer repeatable
			if (type == D3D11_MAP_WRITE_DISCARD)
				std::memset(o->m_map, 0xcd, o->m_bytes);
			return hr;
		}
	};

	template <>
	struct s_native<&ID3D11DeviceContext::Unmap> {
		template <typename fn>
		static void call(std::string& line, fn next, ID3D11DeviceContext* self, ID3D11Resource* resource, UINT part) {
			if (auto* o = find(resource); o && o->m_map) {
				UINT written = o->m_bytes;
				while (written && o->m_map[written - 1] == 0xcd)
					--written;
				line += text(" %u bytes, written to %u, %016llx", o->m_bytes, written, digest(o->m_map, o->m_bytes));
				o->m_map = nullptr;
			}
			unobserved(next, self, resource, part);
		}
	};

	template <>
	struct s_native<&ID3D11DeviceContext::GetData> {
		template <typename fn>
		static HRESULT call(std::string&, fn next, ID3D11DeviceContext* self, ID3D11Asynchronous* query, void* data, UINT size, UINT) {
			// how often the library has to ask would depend on the machine
			if (s.m_held_queries) {
				--s.m_held_queries;
				return S_FALSE;
			}
			const auto start = GetTickCount64();
			HRESULT hr;
			while ((hr = unobserved(next, self, query, data, size, 0)) == S_FALSE) {
				require(GetTickCount64() - start < 10000, "query timeout");
				Sleep(1);
			}
			if (hr != S_OK || !data)
				return hr;
			if (size == sizeof(D3D11_QUERY_DATA_TIMESTAMP_DISJOINT))
				*static_cast<D3D11_QUERY_DATA_TIMESTAMP_DISJOINT*>(data) = { 1000000, FALSE };
			else if (size == sizeof(UINT64))
				*static_cast<UINT64*>(data) = s.m_timestamp += 1000;
			return hr;
		}
	};

	template <>
	struct s_native<&IDXGISwapChain::Present> {
		template <typename fn>
		static HRESULT call(std::string&, fn next, IDXGISwapChain* self, UINT interval, UINT flags) {
			{
				s_raw raw;
				ComPtr<ID3D11Texture2D> buffer;
				checked(self->GetBuffer(0, IID_PPV_ARGS(&buffer)), "drawn buffer");
				s.m_colors = pixels(buffer.Get());
			}
			return unobserved(next, self, interval, flags);
		}
	};

	template <auto method>
	struct s_hook;

	template <typename t, typename result, typename... args, result (STDMETHODCALLTYPE t::*method)(args...)>
	struct s_hook<method> {
		using fn = result (STDMETHODCALLTYPE*)(t*, args...);
		static inline size_t slot = 0;
		static inline const char* call = "";
		static inline bool forbidden = false;

		static result STDMETHODCALLTYPE entry(t* self, args... values) {
			const auto next = reinterpret_cast<fn>(original(self, slot));
			if (!from_library(_ReturnAddress()))
				return next(self, values...);

			if (forbidden)
				judge(call);
			std::string line = name(self) + "." + call + "(";
			describe(line, 1, values...);
			line += ")";
			s_outputs outputs{ line, 1, nullptr, std::strstr(call, "Get") != nullptr };
			if constexpr (std::is_void_v<result>) {
				s_native<method>::call(line, next, self, values...);
				outputs.take(values...);
				log(line);
			} else {
				if constexpr (std::is_same_v<result, HRESULT>) {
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
				} else if constexpr (std::is_pointer_v<result>) {
					line += value ? " = set" : " = null";
				} else {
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
	static size_t STDMETHODCALLTYPE reveal(void*) {
		revealed = slot;
		return 0;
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
	static void observe(const char* call, bool forbidden) {
		using hook = s_hook<method>;
		hook::slot = slot_of(method);
		hook::call = call;
		hook::forbidden = forbidden;
		interfaces.back().m_methods.push_back({ hook::slot, reinterpret_cast<void*>(&hook::entry) });
	}

	static void add_interface(const IID& iid, const IID& base, const char* type) {
		std::string kind = type;
		for (const char* prefix : { "ID3D11", "IDXGI", "ID" }) // the last one leaves CompositionDevice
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
#define OBSERVE(type, method) observe<&type::method>(#method, false);
#define FORBID(type, method) observe<&type::method>(#method, true);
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
#undef FORBID
	}

	c_scope::c_scope(const char* name, rules rule) noexcept : m_name(s.m_scope), m_rule(s.m_rule) {
		s.m_scope = name;
		s.m_rule = rule;
		observed = true;
		note("> %s", name);
	}

	c_scope::~c_scope() {
		verify_hooks();
		s.m_scope = m_name;
		s.m_rule = m_rule;
		observed = m_name != nullptr;
	}

	size_t pixels(ID3D11Texture2D* target) noexcept {
		s_raw raw;
		ComPtr<ID3D11Device> device;
		ComPtr<ID3D11DeviceContext> context;
		target->GetDevice(&device);
		device->GetImmediateContext(&context);
		D3D11_TEXTURE2D_DESC desc{};
		target->GetDesc(&desc);
		desc.Usage = D3D11_USAGE_STAGING;
		desc.BindFlags = desc.MiscFlags = 0;
		desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		ComPtr<ID3D11Texture2D> copy;
		checked(device->CreateTexture2D(&desc, nullptr, &copy), "readback texture");
		context->CopyResource(copy.Get(), target);
		D3D11_MAPPED_SUBRESOURCE mapped{};
		checked(context->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &mapped), "readback Map");
		auto hash = digest(nullptr, 0);
		std::set<UINT> colors;
		for (UINT y = 0; y < desc.Height; ++y) {
			const auto* row = static_cast<const BYTE*>(mapped.pData) + size_t(y) * mapped.RowPitch;
			hash = digest(row, size_t(desc.Width) * 4, hash);
			colors.insert(reinterpret_cast<const UINT*>(row), reinterpret_cast<const UINT*>(row) + desc.Width);
		}
		context->Unmap(copy.Get(), 0);
		note("test: pixels %ux%u format=%d colors=%zu %016llx", desc.Width, desc.Height, desc.Format, colors.size(), hash);
		return colors.size();
	}

	size_t last_colors() noexcept {
		return std::exchange(s.m_colors, 0);
	}

	void state(ID3D11DeviceContext* context) noexcept {
		s_raw raw;
		std::string line = "test: state";
		const auto add = [&](const char* what, const auto& object) { line += std::string(" ") + what + "=" + name(object.Get()); };

		ComPtr<ID3D11RenderTargetView> target;
		ComPtr<ID3D11DepthStencilView> depth;
		context->OMGetRenderTargets(1, &target, &depth);
		add("target", target);
		add("depth", depth);
		ComPtr<ID3D11BlendState> blend;
		ComPtr<ID3D11DepthStencilState> depth_stencil;
		ComPtr<ID3D11RasterizerState> rasterizer;
		float factor[4]{};
		UINT mask = 0, reference = 0, count = 1;
		context->OMGetBlendState(&blend, factor, &mask);
		context->OMGetDepthStencilState(&depth_stencil, &reference);
		context->RSGetState(&rasterizer);
		add("blend", blend);
		line += text(" factor=%g,%g,%g,%g mask=0x%x", factor[0], factor[1], factor[2], factor[3], mask);
		add("depth_stencil", depth_stencil);
		line += text(" reference=%u", reference);
		add("rasterizer", rasterizer);
		D3D11_VIEWPORT viewport{};
		context->RSGetViewports(&count, &viewport);
		line += text(" viewports=%u:%g,%g,%g,%g,%g,%g", count, viewport.TopLeftX, viewport.TopLeftY, viewport.Width, viewport.Height,
			viewport.MinDepth, viewport.MaxDepth);
		D3D11_RECT scissor{};
		count = 1;
		context->RSGetScissorRects(&count, &scissor);
		line += text(" scissors=%u:%ld,%ld,%ld,%ld", count, scissor.left, scissor.top, scissor.right, scissor.bottom);

		ComPtr<ID3D11InputLayout> layout;
		ComPtr<ID3D11Buffer> buffers[2], indices, constants;
		D3D11_PRIMITIVE_TOPOLOGY topology{};
		DXGI_FORMAT format{};
		UINT strides[2]{}, offsets[2]{}, offset = 0;
		context->IAGetInputLayout(&layout);
		context->IAGetPrimitiveTopology(&topology);
		context->IAGetVertexBuffers(0, 1, &buffers[0], &strides[0], &offsets[0]);
		context->IAGetVertexBuffers(1, 1, &buffers[1], &strides[1], &offsets[1]);
		context->IAGetIndexBuffer(&indices, &format, &offset);
		add("layout", layout);
		line += text(" topology=%d", topology);
		add("vertices0", buffers[0]);
		add("vertices1", buffers[1]);
		line += text(" strides=%u,%u offsets=%u,%u", strides[0], strides[1], offsets[0], offsets[1]);
		add("indices", indices);
		line += text(" format=%d offset=%u", format, offset);

		ComPtr<ID3D11VertexShader> vs;
		ComPtr<ID3D11PixelShader> ps;
		ComPtr<ID3D11ShaderResourceView> resource, vs_alias, cs_alias;
		ComPtr<ID3D11SamplerState> samplers[2];
		context->VSGetShader(&vs, nullptr, nullptr);
		context->PSGetShader(&ps, nullptr, nullptr);
		context->VSGetConstantBuffers(0, 1, &constants);
		context->PSGetShaderResources(0, 1, &resource);
		context->PSGetSamplers(0, 1, &samplers[0]);
		context->PSGetSamplers(1, 1, &samplers[1]);
		context->VSGetShaderResources(6, 1, &vs_alias);
		context->CSGetShaderResources(25, 1, &cs_alias);
		add("vs", vs);
		add("ps", ps);
		add("constants", constants);
		add("resource", resource);
		add("sampler0", samplers[0]);
		add("sampler1", samplers[1]);
		add("vs6", vs_alias);
		add("cs25", cs_alias);
		log(line);
	}

	void messages(IUnknown* device) noexcept {
		s_raw raw;
		ComPtr<ID3D11InfoQueue> queue;
		checked(device->QueryInterface(IID_PPV_ARGS(&queue)), "D3D info queue");
		const auto count = queue->GetNumStoredMessages();
		UINT problems = 0;
		std::vector<BYTE> bytes;
		for (UINT64 i = 0; i < count; ++i) {
			SIZE_T size = 0;
			queue->GetMessage(i, nullptr, &size);
			bytes.resize(size);
			const auto message = reinterpret_cast<D3D11_MESSAGE*>(bytes.data());
			checked(queue->GetMessage(i, message, &size), "D3D message");
			if (message->ID == D3D11_MESSAGE_ID_QUERY_END_ABANDONING_PREVIOUS_RESULTS) {
				note("test: debug layer notes an abandoned query"); // valid, the wait before it failed
			} else if (message->Severity <= D3D11_MESSAGE_SEVERITY_WARNING) {
				std::printf("D3D11 #%d: %.800s\n", int(message->ID), message->pDescription);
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
		const auto hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_DEBUG, nullptr, 0, D3D11_SDK_VERSION,
			nullptr, nullptr, nullptr);
		if (hr == DXGI_ERROR_SDK_COMPONENT_MISSING)
			FGUI_SKIP("D3D11 debug layer unavailable");
		require(SUCCEEDED(hr), "WARP device");
		require(!fopen_s(&s.m_log, (std::string(test) + ".trace").c_str(), "wbx"), "new trace file");
		add_interfaces();
		std::thread([] {
			for (int i = 0; i < 900 && !finished; ++i)
				Sleep(100);
			if (!finished)
				stop("watchdog");
		}).detach();
	}

	void finish() noexcept {
		require(!s.m_scope && !s.m_nth, "case ended inside a call or with an armed fault");
		note("test: library holds %d references", held());
		require(!held(), "leaked references");
		log("END");
		require(!std::fclose(std::exchange(s.m_log, nullptr)), "trace file");
		finished = true;
	}

	static bool probed(const char* call, bool forbidden) noexcept {
		if (!observed || bypass)
			return false;
		if (forbidden)
			judge(call);
		return true;
	}

	static bool refused(const char* call, HRESULT& hr, const std::string& line) noexcept {
		if (!take(call, hr))
			return false;
		log(line + " refused " + text("0x%08lx", hr));
		return true;
	}

	static bool from_dx11(const char* file) noexcept {
		return observed && !bypass && std::strstr(file, "dx11_");
	}

	static std::string window_name(HWND hwnd) {
		return windows.contains(hwnd) ? windows[hwnd] : "window";
	}
}

using namespace fgui::tests::hosted;

HRESULT probe_create_device(IDXGIAdapter* adapter, D3D_DRIVER_TYPE driver, HMODULE software, UINT flags, const D3D_FEATURE_LEVEL* levels,
	UINT count, UINT sdk, ID3D11Device** device, D3D_FEATURE_LEVEL* level, ID3D11DeviceContext** context) noexcept {
	const bool ours = probed("D3D11CreateDevice", true);
	std::string line = "D3D11CreateDevice(";
	describe(line, 1, adapter, driver, flags, count, levels, sdk);
	line += ")";
	HRESULT hr = S_OK;
	if (ours && refused("D3D11CreateDevice", hr, line))
		return hr;
	{
		// hardware is asked for, WARP and the debug layer are given
		s_raw raw;
		hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, software, flags | D3D11_CREATE_DEVICE_DEBUG, levels, count, sdk, device, level, context);
	}
	if (ours) {
		line += text(" = 0x%08lx", hr);
		if (SUCCEEDED(hr)) {
			s_outputs outputs{ line, 1, nullptr, false };
			outputs.take(device, context);
		}
		log(line);
	}
	return hr;
}

HRESULT probe_create_device_and_chain(IDXGIAdapter* adapter, D3D_DRIVER_TYPE driver, HMODULE software, UINT flags,
	const D3D_FEATURE_LEVEL* levels, UINT count, UINT sdk, const DXGI_SWAP_CHAIN_DESC* desc, IDXGISwapChain** chain,
	ID3D11Device** device, D3D_FEATURE_LEVEL* level, ID3D11DeviceContext** context) noexcept {
	require(!probed("D3D11CreateDeviceAndSwapChain", true), "unexpected D3D11CreateDeviceAndSwapChain");
	return D3D11CreateDeviceAndSwapChain(adapter, driver, software, flags, levels, count, sdk, desc, chain, device, level, context);
}

HRESULT probe_create_device12(IUnknown* adapter, D3D_FEATURE_LEVEL level, REFIID iid, void** out) noexcept {
	require(!probed("D3D12CreateDevice", true), "unexpected D3D12CreateDevice");
	return D3D12CreateDevice(adapter, level, iid, out);
}

HRESULT probe_create_factory(REFIID iid, void** out) noexcept {
	require(!probed("CreateDXGIFactory", true), "unexpected CreateDXGIFactory");
	return CreateDXGIFactory(iid, out);
}

HRESULT probe_create_factory1(REFIID iid, void** out) noexcept {
	require(!probed("CreateDXGIFactory1", true), "unexpected CreateDXGIFactory1");
	return CreateDXGIFactory1(iid, out);
}

HRESULT probe_create_factory2(UINT flags, REFIID iid, void** out) noexcept {
	require(!probed("CreateDXGIFactory2", true), "unexpected CreateDXGIFactory2");
	return CreateDXGIFactory2(flags, iid, out);
}

HRESULT probe_create_composition(IDXGIDevice* device, REFIID iid, void** out) noexcept {
	if (!probed("DCompositionCreateDevice", true))
		return DCompositionCreateDevice(device, iid, out);
	std::string line = "DCompositionCreateDevice(";
	describe(line, 1, device, iid);
	line += ")";
	HRESULT hr = S_OK;
	if (refused("DCompositionCreateDevice", hr, line))
		return hr;
	{
		s_raw raw;
		hr = DCompositionCreateDevice(device, iid, out);
	}
	line += text(" = 0x%08lx", hr);
	if (SUCCEEDED(hr))
		line += " -> " + track(iid, *out).m_name;
	log(line);
	return hr;
}

HRESULT probe_create_composition2(IUnknown* device, REFIID iid, void** out) noexcept {
	require(!probed("DCompositionCreateDevice2", true), "unexpected DCompositionCreateDevice2");
	return DCompositionCreateDevice2(device, iid, out);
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
	if (probed("RegisterClassExW", true))
		log("RegisterClassExW");
	return RegisterClassExW(type);
}

HWND probe_create_window(DWORD extended, const wchar_t* type, const wchar_t* title, DWORD style, int x, int y, int width, int height,
	HWND parent, HMENU menu, HINSTANCE instance, void* parameter) noexcept {
	const bool ours = probed("CreateWindowExW", true);
	const auto hwnd = CreateWindowExW(extended, type, title, style, x, y, width, height, parent, menu, instance, parameter);
	if (ours && hwnd) {
		windows[hwnd] = "window#" + std::to_string(++ids["window"]);
		log("CreateWindowExW -> " + windows[hwnd]);
	}
	return hwnd;
}

BOOL probe_destroy_window(HWND hwnd) noexcept {
	if (probed("DestroyWindow", true))
		log("DestroyWindow " + window_name(hwnd));
	return DestroyWindow(hwnd);
}

BOOL probe_show_window(HWND hwnd, int command) noexcept {
	if (probed("ShowWindow", true))
		log("ShowWindow " + window_name(hwnd) + " " + std::to_string(command));
	return ShowWindow(hwnd, command);
}

LONG_PTR probe_set_window_long(HWND hwnd, int index, LONG_PTR value) noexcept {
	probed("SetWindowLongPtrW", true);
	return SetWindowLongPtrW(hwnd, index, value);
}

LONG_PTR probe_set_window_long_a(HWND hwnd, int index, LONG_PTR value) noexcept {
	probed("SetWindowLongPtrA", true);
	return SetWindowLongPtrA(hwnd, index, value);
}

HANDLE probe_create_event(SECURITY_ATTRIBUTES* security, BOOL manual, BOOL signaled, const wchar_t* name) noexcept {
	require(!probed("CreateEventW", true), "unexpected CreateEventW");
	return CreateEventW(security, manual, signaled, name);
}

HANDLE probe_create_thread(SECURITY_ATTRIBUTES* security, SIZE_T stack, LPTHREAD_START_ROUTINE run, void* parameter, DWORD flags, DWORD* id) noexcept {
	require(!probed("CreateThread", true), "unexpected CreateThread");
	return CreateThread(security, stack, run, parameter, flags, id);
}

DWORD probe_wait(HANDLE handle, DWORD timeout) noexcept {
	require(!probed("WaitForSingleObject", true), "unexpected WaitForSingleObject");
	return WaitForSingleObject(handle, timeout);
}

void probe_sleep(DWORD ms) noexcept {
	if (probed("Sleep", true))
		return log("Sleep " + std::to_string(ms));
	Sleep(ms);
}

ULONGLONG probe_ticks() noexcept {
	if (!probed("GetTickCount64", false))
		return GetTickCount64();
	log("GetTickCount64 = " + std::to_string(s.m_clock));
	return s.m_clock;
}

void probe_debug_output(const char* message) noexcept {
	if (!probed("OutputDebugStringA", false))
		return OutputDebugStringA(message);
	std::string line = message;
	while (!line.empty() && line.back() == '\n')
		line.pop_back();
	log("OutputDebugStringA " + line);
}

BOOL probe_client_rect(const char* file, HWND hwnd, RECT* rect) noexcept {
	const auto result = GetClientRect(hwnd, rect);
	if (from_dx11(file))
		note("GetClientRect %s = %d %ldx%ld", window_name(hwnd).c_str(), result, result ? rect->right : 0, result ? rect->bottom : 0);
	return result;
}

BOOL probe_is_iconic(const char* file, HWND hwnd) noexcept {
	const auto result = IsIconic(hwnd);
	if (from_dx11(file))
		note("IsIconic %s = %d", window_name(hwnd).c_str(), result);
	return result;
}

BOOL probe_is_window(const char* file, HWND hwnd) noexcept {
	const auto result = IsWindow(hwnd);
	if (from_dx11(file))
		note("IsWindow %s = %d", window_name(hwnd).c_str(), result);
	return result;
}
