#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <winternl.h>
#include <d3d11.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "user32.lib")

// keeps a test process off the graphics card, however it was built. see README.md, "Graphics card".
// 1. whoever in this program asks for the fastest adapter or a hardware device gets warp, the library as well
// 2. a device on another adapter than warp is refused before it exists
// 3. if the driver of a card is loaded into the process anyway, on whatever way, the process ends before the driver runs
namespace fgui::tests::card {
	inline constexpr int refused_exit = 5; // exit_refused of the batch
	inline constexpr UINT enum_warp_adapter = 27, enum_adapter_by_preference = 29; // entries of IDXGIFactory6
	inline constexpr UINT create_device = 9;                                    // of ID3D12DeviceFactory

	enum class choice { as_asked, warp, refuse };

	// given: the caller names an adapter. otherwise windows takes the first one for a hardware device
	inline choice decide(bool allowed, D3D_DRIVER_TYPE driver, bool given, bool software) {
		if (allowed || (given && software))
			return choice::as_asked;
		if (given)
			return choice::refuse;
		return driver == D3D_DRIVER_TYPE_HARDWARE ? choice::warp : choice::as_asked;
	}

	// what the program imports. the tests put their own ones here
	struct s_native {
		decltype(&CreateDXGIFactory) m_factory = nullptr;
		decltype(&CreateDXGIFactory1) m_factory1 = nullptr;
		decltype(&CreateDXGIFactory2) m_factory2 = nullptr;
		decltype(&D3D11CreateDevice) m_d3d11 = nullptr;
		decltype(&D3D11CreateDeviceAndSwapChain) m_d3d11_chain = nullptr;
		decltype(&D3D12CreateDevice) m_d3d12 = nullptr;
		decltype(&D3D12GetInterface) m_d3d12_interface = nullptr;
	};
	using factory_create = HRESULT (STDMETHODCALLTYPE*)(ID3D12DeviceFactory*, IUnknown*, D3D_FEATURE_LEVEL, REFIID, void**);

	// may be called with the loader's lock held, so nothing of the c runtime
	[[noreturn]] inline void end_process(const char* what, const wchar_t* name) {
		char line[400];
		const int size = wsprintfA(line, "REFUSED the graphics card: %s %ls. only a case marked for it in tests/case_needs.cpp may open it, and only with FGUI_HARDWARE=1\n",
			what, name);
		DWORD written = 0;
		WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), line, DWORD(size), &written, nullptr);
		TerminateProcess(GetCurrentProcess(), refused_exit);
		for (;;)
			Sleep(INFINITE);
	}

	struct s_state {
		s_native m_native;
		bool m_allowed = false;
		bool m_reported[2]{};
		void (*m_refuse)(const char*, const wchar_t*) = &end_process; // comes back only in the tests, the call then gives E_ACCESSDENIED
		SRWLOCK m_lock = SRWLOCK_INIT;
		void** m_tables[16]{}; // of factories. a hook that a test puts over ours stays there
		size_t m_table_count = 0;
		void** m_device_table = nullptr; // of ID3D12DeviceFactory
		factory_create m_factory_create = nullptr;
		wchar_t m_drivers[32][64]{};
		size_t m_driver_count = 0;
		size_t m_redirected = 0; // entries of the import table
	};
	inline s_state state;

	struct s_adapter {
		bool m_software = false;
		wchar_t m_name[128] = L"unknown adapter";
	};

	inline s_adapter describe(IUnknown* object) {
		s_adapter out;
		IDXGIAdapter1* adapter = nullptr;
		DXGI_ADAPTER_DESC1 desc{};
		if (object && SUCCEEDED(object->QueryInterface(__uuidof(IDXGIAdapter1), reinterpret_cast<void**>(&adapter))) && adapter) {
			if (SUCCEEDED(adapter->GetDesc1(&desc))) {
				out.m_software = (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0;
				wcscpy_s(out.m_name, desc.Description);
			}
			adapter->Release();
		}
		return out;
	}

	// once for each api, a case may create hundreds of devices
	inline void report(bool twelve, const s_adapter& adapter) {
		if (state.m_reported[twelve])
			return;
		state.m_reported[twelve] = true;
		std::printf("ADAPTER D3D%d %ls, %s\n", twelve ? 12 : 11, adapter.m_name, adapter.m_software ? "software" : "HARDWARE");
	}

	inline HRESULT STDMETHODCALLTYPE enum_by_preference(IDXGIFactory6* self, UINT index, DXGI_GPU_PREFERENCE, REFIID iid, void** out) {
		return index ? DXGI_ERROR_NOT_FOUND : self->EnumWarpAdapter(iid, out);
	}

	inline void replace_entry(void** entry, void* hook, const wchar_t* name) {
		DWORD access = 0;
		if (!VirtualProtect(entry, sizeof(void*), PAGE_READWRITE, &access))
			state.m_refuse("cannot redirect", name);
		InterlockedExchangePointer(entry, hook);
		VirtualProtect(entry, sizeof(void*), access, &access);
	}

	// all factories of a class share a table
	inline HRESULT guard_factory(HRESULT hr, void** out) {
		if (FAILED(hr) || !out || !*out || state.m_allowed)
			return hr;
		AcquireSRWLockExclusive(&state.m_lock);
		const auto known = [](void** table) {
			return std::find(state.m_tables, state.m_tables + state.m_table_count, table) != state.m_tables + state.m_table_count;
		};
		IDXGIFactory6* factory = nullptr;
		if (!known(*static_cast<void***>(*out)) &&
			SUCCEEDED(static_cast<IUnknown*>(*out)->QueryInterface(__uuidof(IDXGIFactory6), reinterpret_cast<void**>(&factory))) && factory) {
			void** const table = *reinterpret_cast<void***>(factory);
			if (!known(table)) {
				if (state.m_table_count == std::size(state.m_tables))
					state.m_refuse("cannot redirect", L"IDXGIFactory6");
				replace_entry(table + enum_adapter_by_preference, reinterpret_cast<void*>(&enum_by_preference), L"IDXGIFactory6");
				state.m_tables[state.m_table_count++] = table;
			}
			factory->Release();
		}
		ReleaseSRWLockExclusive(&state.m_lock);
		return hr;
	}

	inline HRESULT WINAPI create_factory(REFIID iid, void** out) { return guard_factory(state.m_native.m_factory(iid, out), out); }
	inline HRESULT WINAPI create_factory1(REFIID iid, void** out) { return guard_factory(state.m_native.m_factory1(iid, out), out); }
	inline HRESULT WINAPI create_factory2(UINT flags, REFIID iid, void** out) { return guard_factory(state.m_native.m_factory2(flags, iid, out), out); }

	inline choice choose(IUnknown* adapter, D3D_DRIVER_TYPE driver, const char* call, s_adapter& found) {
		if (adapter)
			found = describe(adapter);
		const auto chosen = decide(state.m_allowed, driver, adapter != nullptr, found.m_software);
		if (chosen == choice::refuse)
			state.m_refuse(call, found.m_name);
		return chosen;
	}

	inline HRESULT created(HRESULT hr, ID3D11Device** device) {
		if (FAILED(hr) || !device || !*device || state.m_reported[0])
			return hr;
		IDXGIDevice* dxgi = nullptr;
		IDXGIAdapter* adapter = nullptr;
		if (SUCCEEDED((*device)->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgi))) && dxgi) {
			dxgi->GetAdapter(&adapter);
			dxgi->Release();
		}
		const auto found = describe(adapter);
		if (adapter)
			adapter->Release();
		if (!state.m_allowed && !found.m_software) {
			state.m_refuse("a D3D11 device is on", found.m_name);
			(*device)->Release();
			*device = nullptr;
			return E_ACCESSDENIED;
		}
		report(false, found);
		return hr;
	}

	inline HRESULT WINAPI create_d3d11(IDXGIAdapter* adapter, D3D_DRIVER_TYPE driver, HMODULE module, UINT flags, const D3D_FEATURE_LEVEL* levels, UINT count,
		UINT sdk, ID3D11Device** device, D3D_FEATURE_LEVEL* level, ID3D11DeviceContext** context) {
		s_adapter found;
		const auto chosen = choose(adapter, driver, "D3D11CreateDevice on", found);
		if (chosen == choice::refuse)
			return E_ACCESSDENIED;
		if (chosen == choice::warp)
			driver = D3D_DRIVER_TYPE_WARP;
		return created(state.m_native.m_d3d11(adapter, driver, module, flags, levels, count, sdk, device, level, context), device);
	}

	inline HRESULT WINAPI create_d3d11_chain(IDXGIAdapter* adapter, D3D_DRIVER_TYPE driver, HMODULE module, UINT flags, const D3D_FEATURE_LEVEL* levels, UINT count,
		UINT sdk, const DXGI_SWAP_CHAIN_DESC* desc, IDXGISwapChain** chain, ID3D11Device** device, D3D_FEATURE_LEVEL* level, ID3D11DeviceContext** context) {
		s_adapter found;
		const auto chosen = choose(adapter, driver, "D3D11CreateDeviceAndSwapChain on", found);
		if (chosen == choice::refuse)
			return E_ACCESSDENIED;
		if (chosen == choice::warp)
			driver = D3D_DRIVER_TYPE_WARP;
		return created(state.m_native.m_d3d11_chain(adapter, driver, module, flags, levels, count, sdk, desc, chain, device, level, context), device);
	}

	template <typename fn>
	HRESULT make_d3d12(IUnknown* adapter, void** out, fn native) {
		s_adapter found;
		IDXGIAdapter1* warp = nullptr;
		const auto chosen = choose(adapter, D3D_DRIVER_TYPE_HARDWARE, "D3D12CreateDevice on", found);
		if (chosen == choice::refuse)
			return E_ACCESSDENIED;
		if (chosen == choice::warp) {
			IDXGIFactory4* factory = nullptr;
			auto hr = state.m_native.m_factory2 ? state.m_native.m_factory2(0, __uuidof(IDXGIFactory4), reinterpret_cast<void**>(&factory)) : E_NOTIMPL;
			if (SUCCEEDED(hr)) {
				hr = factory->EnumWarpAdapter(__uuidof(IDXGIAdapter1), reinterpret_cast<void**>(&warp));
				factory->Release();
			}
			if (FAILED(hr))
				return hr;
			adapter = warp;
			found = describe(warp);
			if (!found.m_software) {
				state.m_refuse("EnumWarpAdapter gave", found.m_name);
				warp->Release();
				return E_ACCESSDENIED;
			}
		}
		const auto hr = native(adapter);
		if (warp)
			warp->Release();
		if (SUCCEEDED(hr) && out && *out && (adapter || !state.m_allowed))
			report(true, found);
		return hr;
	}

	inline HRESULT WINAPI create_d3d12(IUnknown* adapter, D3D_FEATURE_LEVEL level, REFIID iid, void** out) {
		return make_d3d12(adapter, out, [&](IUnknown* chosen) { return state.m_native.m_d3d12(chosen, level, iid, out); });
	}

	inline HRESULT STDMETHODCALLTYPE create_from_factory(ID3D12DeviceFactory* self, IUnknown* adapter, D3D_FEATURE_LEVEL level, REFIID iid, void** out) {
		return make_d3d12(adapter, out, [&](IUnknown* chosen) { return state.m_factory_create(self, chosen, level, iid, out); });
	}

	inline HRESULT WINAPI get_interface(REFCLSID id, REFIID iid, void** out) {
		constexpr GUID device_factory{ 0x114863bf, 0xc386, 0x4aee, { 0xb3, 0x9d, 0x8f, 0x0b, 0xbb, 0x06, 0x29, 0x55 } };
		const auto hr = state.m_native.m_d3d12_interface(id, iid, out);
		if (FAILED(hr) || !out || !*out || state.m_allowed || std::memcmp(&id, &device_factory, sizeof(id)))
			return hr;
		AcquireSRWLockExclusive(&state.m_lock);
		void** const table = *static_cast<void***>(*out);
		if (table != state.m_device_table) {
			if (state.m_device_table)
				state.m_refuse("cannot redirect a second", L"ID3D12DeviceFactory");
			state.m_factory_create = reinterpret_cast<factory_create>(table[create_device]);
			replace_entry(table + create_device, reinterpret_cast<void*>(&create_from_factory), L"ID3D12DeviceFactory");
			state.m_device_table = table;
		}
		ReleaseSRWLockExclusive(&state.m_lock);
		return hr;
	}

	struct s_import {
		const wchar_t* m_module;
		const char* m_name;
		void* m_hook;
		void** m_native;
	};

	inline const s_import* imports(size_t& count) {
		static const s_import all[] = {
			{ L"dxgi.dll", "CreateDXGIFactory", reinterpret_cast<void*>(&create_factory), reinterpret_cast<void**>(&state.m_native.m_factory) },
			{ L"dxgi.dll", "CreateDXGIFactory1", reinterpret_cast<void*>(&create_factory1), reinterpret_cast<void**>(&state.m_native.m_factory1) },
			{ L"dxgi.dll", "CreateDXGIFactory2", reinterpret_cast<void*>(&create_factory2), reinterpret_cast<void**>(&state.m_native.m_factory2) },
			{ L"d3d11.dll", "D3D11CreateDevice", reinterpret_cast<void*>(&create_d3d11), reinterpret_cast<void**>(&state.m_native.m_d3d11) },
			{ L"d3d11.dll", "D3D11CreateDeviceAndSwapChain", reinterpret_cast<void*>(&create_d3d11_chain), reinterpret_cast<void**>(&state.m_native.m_d3d11_chain) },
			{ L"d3d12.dll", "D3D12CreateDevice", reinterpret_cast<void*>(&create_d3d12), reinterpret_cast<void**>(&state.m_native.m_d3d12) },
			{ L"d3d12.dll", "D3D12GetInterface", reinterpret_cast<void*>(&get_interface), reinterpret_cast<void**>(&state.m_native.m_d3d12_interface) }
		};
		count = std::size(all);
		return all;
	}

	// what an entry of the import table meant before
	inline const void* native_of(const void* entry) {
		size_t count = 0;
		for (auto each = imports(count); count; ++each, --count)
			if (each->m_hook == entry && *each->m_native)
				return *each->m_native;
		return entry;
	}

	inline void refuse_import(const char* name) {
		wchar_t wide[64]{};
		MultiByteToWideChar(CP_ACP, 0, name, -1, wide, 63);
		state.m_refuse("cannot redirect", wide);
	}

	// the import table of this executable. test code and library are linked into it, so it has every call of both.
	// one that is asked for and not found in its place would reach the card without a word
	inline void redirect_imports(BYTE* base = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr))) {
		const auto& directories = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew)->OptionalHeader.DataDirectory;
		const auto late = directories[IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT].VirtualAddress, first = directories[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress;
		size_t count = 0;
		const auto* const all = imports(count);

		// a dll that is loaded later has no addresses yet
		for (const auto* each = reinterpret_cast<const IMAGE_DELAYLOAD_DESCRIPTOR*>(base + late); late && each->DllNameRVA; ++each)
			for (const char* module : { "dxgi.dll", "d3d11.dll", "d3d12.dll" })
				if (const auto name = reinterpret_cast<const char*>(base + each->DllNameRVA); !_stricmp(name, module))
					refuse_import(name);

		for (const auto* each = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + first); first && each->Name; ++each) {
			const auto module = GetModuleHandleA(reinterpret_cast<const char*>(base + each->Name));
			const auto* names = reinterpret_cast<const IMAGE_THUNK_DATA*>(base + each->OriginalFirstThunk);
			auto* entry = reinterpret_cast<void**>(base + each->FirstThunk);
			for (; module && names->u1.AddressOfData; ++names, ++entry)
				for (size_t i = 0; i < count; ++i) {
					if (module != GetModuleHandleW(all[i].m_module))
						continue;
					// d3d12.lib imports by ordinal
					void* const native = reinterpret_cast<void*>(GetProcAddress(module, all[i].m_name));
					const bool asked = IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal) ?
						native && reinterpret_cast<void*>(GetProcAddress(module, MAKEINTRESOURCEA(IMAGE_ORDINAL(names->u1.Ordinal)))) == native :
						!std::strcmp(reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + names->u1.AddressOfData)->Name, all[i].m_name);
					DWORD access = 0;
					if (!asked)
						continue;
					if (!native || *entry != native || !VirtualProtect(entry, sizeof(void*), PAGE_READWRITE, &access)) {
						refuse_import(all[i].m_name);
						continue;
					}
					*all[i].m_native = native;
					*entry = all[i].m_hook;
					VirtualProtect(entry, sizeof(void*), access, &access);
					++state.m_redirected;
				}
		}
	}

	struct s_loaded { // LDR_DLL_NOTIFICATION_DATA, no header has it
		ULONG m_flags;
		const UNICODE_STRING* m_path;
		const UNICODE_STRING* m_name;
		void* m_base;
		ULONG m_size;
	};

	inline bool is_driver(const wchar_t* name, size_t length) {
		for (size_t i = 0; i < state.m_driver_count; ++i)
			if (std::wcslen(state.m_drivers[i]) == length && !_wcsnicmp(state.m_drivers[i], name, length))
				return true;
		return false;
	}

	inline void add_driver(const std::wstring& path) {
		const auto name = path.substr(path.find_last_of(L"\\/") + 1);
		if (name.empty() || name.size() >= std::size(state.m_drivers[0]) || !_wcsicmp(name.c_str(), L"d3d10warp.dll") || is_driver(name.c_str(), name.size()))
			return;
		if (state.m_driver_count == std::size(state.m_drivers))
			throw std::runtime_error("too many graphics drivers");
		wcscpy_s(state.m_drivers[state.m_driver_count++], name.c_str());
	}

	// the user mode drivers of every display adapter, as windows itself finds them
	inline void find_drivers(const wchar_t* path = L"SYSTEM\\CurrentControlSet\\Control\\Class\\{4d36e968-e325-11ce-bfc1-08002be10318}") {
		HKEY adapters = nullptr;
		if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_ENUMERATE_SUB_KEYS, &adapters) != ERROR_SUCCESS)
			throw std::runtime_error("cannot list the graphics drivers");
		wchar_t key[64];
		for (DWORD i = 0, size = 64; RegEnumKeyExW(adapters, i, key, &size, nullptr, nullptr, nullptr, nullptr) != ERROR_NO_MORE_ITEMS; ++i, size = 64) {
			std::vector<wchar_t> names(8192);
			DWORD bytes = DWORD(names.size() * sizeof(wchar_t));
			if (RegGetValueW(adapters, key, L"UserModeDriverName", RRF_RT_REG_MULTI_SZ | RRF_RT_REG_SZ, nullptr, names.data(), &bytes) == ERROR_SUCCESS)
				for (const wchar_t* each = names.data(); *each; each += std::wcslen(each) + 1)
					add_driver(each);
		}
		RegCloseKey(adapters);
		if (!state.m_driver_count)
			state.m_refuse("cannot watch for its driver,", L"windows names none");
	}

	inline void CALLBACK on_load(ULONG reason, const s_loaded* data, void*) {
		if (reason == 1 && is_driver(data->m_name->Buffer, data->m_name->Length / sizeof(wchar_t))) {
			wchar_t name[64]{};
			std::memcpy(name, data->m_name->Buffer, (std::min<size_t>)(data->m_name->Length, sizeof(name) - sizeof(wchar_t)));
			end_process("its driver was about to start,", name);
		}
	}

	// windows tells of a dll before any code of it runs
	inline void watch_drivers() {
		using callback = void (CALLBACK*)(ULONG, const s_loaded*, void*);
		find_drivers();
		for (size_t i = 0; i < state.m_driver_count; ++i)
			if (GetModuleHandleW(state.m_drivers[i]))
				end_process("its driver is loaded already,", state.m_drivers[i]);
		void* cookie = nullptr;
		const auto notify = reinterpret_cast<NTSTATUS (NTAPI*)(ULONG, callback, void*, void**)>(
			GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "LdrRegisterDllNotification"));
		if (!notify || notify(0, &on_load, nullptr, &cookie) < 0)
			throw std::runtime_error("cannot watch for graphics drivers");
	}

	// between.py looks for this line in every log: without it a test program has no protection
	inline void announce() {
		std::printf("CARD %s, %zu calls redirected, %zu drivers watched\n", state.m_allowed ? "open" : "closed", state.m_redirected, state.m_driver_count);
		std::fflush(stdout);
	}

	// once, before the first case
	inline void keep_out(bool allowed) {
		state.m_allowed = allowed;
		redirect_imports();
		if (!allowed)
			watch_drivers();
		announce();
	}
}
