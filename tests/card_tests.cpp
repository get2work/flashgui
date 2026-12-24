#include "graphics_card.h"
#include "test.h"
#include <flashgui_dx11.h>
#include <memory>

// how a test process stays off the graphics card, with made up adapters and devices. no real one is asked for: a batch or a run without
// arguments ends such a process with REFUSED. the first real device is in the README, "Graphics card"
namespace {
	using namespace fgui::tests;

	// an object with as much of a vtable as graphics_card.h and the library use before they give up
	struct s_fake {
		void** m_table = nullptr;
		s_fake* m_adapter = nullptr; // of a device
		bool m_software = false;
	};

	struct s_seen {
		int m_references = 0, m_warp = 0, m_fastest = 0, m_factories = 0, m_refused = 0;
		std::vector<D3D_DRIVER_TYPE> m_drivers;
		std::vector<const void*> m_adapters;
		HRESULT m_result = E_FAIL;
	};

	s_seen seen;
	void* factory_table[32], *adapter_table[16], *device_table[8], *maker_table[10];
	s_fake fake_dxgi{ factory_table }, fake_warp{ adapter_table, nullptr, true }, geforce{ adapter_table }, warp_device{ device_table, &fake_warp }, geforce_device{ device_table, &geforce }, maker{ maker_table };
	s_fake* next_device = nullptr;

	void give(s_fake& object, void** out) {
		++seen.m_references;
		*out = &object;
	}

	HRESULT STDMETHODCALLTYPE query(s_fake* self, REFIID, void** out) { return give(*self, out), S_OK; }
	ULONG STDMETHODCALLTYPE add(s_fake*) { return ++seen.m_references; }
	ULONG STDMETHODCALLTYPE release(s_fake*) { return --seen.m_references; }
	HRESULT STDMETHODCALLTYPE enum_warp(s_fake*, REFIID, void** out) { return ++seen.m_warp, give(fake_warp, out), S_OK; }
	HRESULT STDMETHODCALLTYPE enum_fastest(s_fake*, UINT, DXGI_GPU_PREFERENCE, REFIID, void** out) { return ++seen.m_fastest, give(geforce, out), S_OK; }
	HRESULT STDMETHODCALLTYPE get_adapter(s_fake* self, void** out) { return give(*self->m_adapter, out), S_OK; }
	HRESULT STDMETHODCALLTYPE get_desc1(s_fake* self, DXGI_ADAPTER_DESC1* out) {
		*out = {};
		wcscpy_s(out->Description, self->m_software ? L"made up WARP" : L"made up card");
		out->Flags = self->m_software ? DXGI_ADAPTER_FLAG_SOFTWARE : 0;
		return S_OK;
	}
	void STDMETHODCALLTYPE unexpected() { check(false, "a method that the fake does not have", __FILE__, __LINE__); }

	HRESULT WINAPI fake_factory(REFIID, void** out) { return ++seen.m_factories, give(fake_dxgi, out), S_OK; }
	HRESULT WINAPI fake_factory2(UINT, REFIID iid, void** out) { return fake_factory(iid, out); }

	HRESULT fake_device(IUnknown* adapter, D3D_DRIVER_TYPE driver, void** out) {
		seen.m_drivers.push_back(driver);
		seen.m_adapters.push_back(adapter);
		if (SUCCEEDED(seen.m_result) && out)
			give(*next_device, out);
		return seen.m_result;
	}

	HRESULT WINAPI fake_d3d11(IDXGIAdapter* adapter, D3D_DRIVER_TYPE driver, HMODULE, UINT, const D3D_FEATURE_LEVEL*, UINT, UINT, ID3D11Device** device,
		D3D_FEATURE_LEVEL*, ID3D11DeviceContext**) {
		return fake_device(adapter, driver, reinterpret_cast<void**>(device));
	}

	HRESULT WINAPI fake_d3d11_chain(IDXGIAdapter* adapter, D3D_DRIVER_TYPE driver, HMODULE, UINT, const D3D_FEATURE_LEVEL*, UINT, UINT, const DXGI_SWAP_CHAIN_DESC*,
		IDXGISwapChain**, ID3D11Device** device, D3D_FEATURE_LEVEL*, ID3D11DeviceContext**) {
		return fake_device(adapter, driver, reinterpret_cast<void**>(device));
	}

	HRESULT WINAPI fake_d3d12(IUnknown* adapter, D3D_FEATURE_LEVEL, REFIID, void** out) { return fake_device(adapter, D3D_DRIVER_TYPE_UNKNOWN, out); }

	HRESULT STDMETHODCALLTYPE maker_create(s_fake*, IUnknown* adapter, D3D_FEATURE_LEVEL, REFIID, void** out) { return fake_device(adapter, D3D_DRIVER_TYPE_UNKNOWN, out); }
	HRESULT WINAPI fake_interface(REFCLSID, REFIID, void** out) { return give(maker, out), S_OK; }

	// puts the fakes where windows was. the way from the program's calls to them is the real one
	class c_fakes {
	public:
		explicit c_fakes(bool allowed = false) : m_kept(card::state) {
			std::fill(std::begin(factory_table), std::end(factory_table), reinterpret_cast<void*>(&unexpected));
			std::fill(std::begin(adapter_table), std::end(adapter_table), reinterpret_cast<void*>(&unexpected));
			std::fill(std::begin(device_table), std::end(device_table), reinterpret_cast<void*>(&unexpected));
			std::fill(std::begin(maker_table), std::end(maker_table), reinterpret_cast<void*>(&unexpected));
			maker_table[card::create_device] = reinterpret_cast<void*>(&maker_create);
			for (void** table : { factory_table, adapter_table, device_table, maker_table }) {
				table[0] = reinterpret_cast<void*>(&query);
				table[1] = reinterpret_cast<void*>(&add);
				table[2] = reinterpret_cast<void*>(&release);
			}
			factory_table[card::enum_warp_adapter] = reinterpret_cast<void*>(&enum_warp);
			factory_table[card::enum_adapter_by_preference] = reinterpret_cast<void*>(&enum_fastest);
			adapter_table[10] = reinterpret_cast<void*>(&get_desc1);
			device_table[7] = reinterpret_cast<void*>(&get_adapter);
			seen = {};
			card::state = {};
			card::state.m_native = { &fake_factory, &fake_factory, &fake_factory2, &fake_d3d11, &fake_d3d11_chain, &fake_d3d12, &fake_interface };
			card::state.m_allowed = allowed;
			card::state.m_refuse = [](const char*, const wchar_t*) { ++seen.m_refused; };
		}
		~c_fakes() { card::state = m_kept; }
		c_fakes(const c_fakes&) = delete;
		c_fakes& operator=(const c_fakes&) = delete;

	private:
		card::s_state m_kept;
	};

	HRESULT make_d3d11(s_fake* adapter, D3D_DRIVER_TYPE driver, void** device = nullptr) {
		return D3D11CreateDevice(reinterpret_cast<IDXGIAdapter*>(adapter), driver, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, reinterpret_cast<ID3D11Device**>(device), nullptr, nullptr);
	}

	HRESULT make_d3d12(s_fake* adapter, void** device = nullptr) {
		return D3D12CreateDevice(reinterpret_cast<IUnknown*>(adapter), D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), device);
	}
}

FGUI_TEST(card_decision) {
	using card::choice;
	using card::decide;
	for (const auto driver : { D3D_DRIVER_TYPE_UNKNOWN, D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP, D3D_DRIVER_TYPE_REFERENCE }) {
		FGUI_CHECK(decide(false, driver, true, true) == choice::as_asked);
		FGUI_CHECK(decide(false, driver, true, false) == choice::refuse);
		FGUI_CHECK(decide(false, driver, false, false) == (driver == D3D_DRIVER_TYPE_HARDWARE ? choice::warp : choice::as_asked));
		FGUI_CHECK(decide(true, driver, true, false) == choice::as_asked && decide(true, driver, false, false) == choice::as_asked);
	}
}

FGUI_TEST(card_cases) {
	FGUI_CHECK(card_of("no_such_case") == card_use::never && card_of("context_windows_dx12") == card_use::never && card_of("hosted_empty_dx12") == card_use::never);
	FGUI_CHECK(card_of("gpu_wait_host_dx11") == card_use::needs && card_of("gpu_wait_other") == card_use::never);
	FGUI_CHECK(card_of("hosted_hardware_dx11") == card_use::needs && card_of("hosted_hardware_rgba8_dx12") == card_use::needs);
	FGUI_CHECK(card_of("gpu_standalone_dx12") == card_use::may && card_of("context_existing_dx12") == card_use::may);
}

// in every build: nothing that opens a device leaves this program past graphics_card.h
FGUI_TEST(card_imports) {
	auto* const base = reinterpret_cast<const BYTE*>(GetModuleHandleW(nullptr));
	const auto* const headers = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
	const auto* each = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + headers->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress);
	int redirected = 0;
	for (; each->Name; ++each) {
		const auto* const name = reinterpret_cast<const char*>(base + each->Name);
		const auto module = GetModuleHandleA(name);
		// other ways to a device: whoever adds one has to redirect it first
		for (const char* other : { "d3d9.dll", "d3d10.dll", "d3d10_1.dll", "d2d1.dll", "opengl32.dll", "vulkan-1.dll", "nvapi64.dll", "opencl.dll" })
			FGUI_CHECK(_stricmp(name, other));
		if (_stricmp(name, "d3d11.dll") && _stricmp(name, "d3d12.dll") && _stricmp(name, "dxgi.dll"))
			continue;
		for (auto* entry = reinterpret_cast<const void* const*>(base + each->FirstThunk); *entry; ++entry) {
			if (card::native_of(*entry) != *entry) {
				++redirected;
				continue;
			}
			bool harmless = false;
			for (const char* known : { "D3D12GetDebugInterface", "D3D12SerializeRootSignature", "D3D12SerializeVersionedRootSignature", "DXGIGetDebugInterface1" })
				harmless = harmless || reinterpret_cast<const void*>(GetProcAddress(module, known)) == *entry;
			if (!harmless)
				std::printf("%s has an import that graphics_card.h does not know\n", name);
			FGUI_CHECK(harmless);
		}
	}
	const auto& native = card::state.m_native;
	FGUI_CHECK(native.m_factory1 && native.m_factory2 && native.m_d3d11 && native.m_d3d11_chain && native.m_d3d12 && native.m_d3d12_interface && redirected >= 6);
	FGUI_CHECK(!card::state.m_allowed && card::state.m_redirected == size_t(redirected) && card::state.m_driver_count);
}

namespace {
	// a program that imports D3D11CreateDevice, as the loader leaves it. address: what is in the table. late: a delayed import
	struct s_program {
		std::unique_ptr<BYTE, void (*)(BYTE*)> m_image{ static_cast<BYTE*>(VirtualAlloc(nullptr, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE)),
			[](BYTE* image) { VirtualFree(image, 0, MEM_RELEASE); } };

		template <typename type>
		type& at(size_t offset) { return *reinterpret_cast<type*>(m_image.get() + offset); }
		void*& entry() { return at<void*>(0x540); }

		s_program(void* address, bool late) {
			FGUI_CHECK(m_image);
			at<IMAGE_DOS_HEADER>(0).e_lfanew = 0x40;
			at<IMAGE_NT_HEADERS>(0x40).OptionalHeader.DataDirectory[late ? IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT : IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress = 0x400;
			strcpy_s(&at<char>(0x700), 16, "d3d11.dll");
			strcpy_s(&at<char>(0x602), 32, "D3D11CreateDevice"); // behind the hint
			if (late) {
				at<IMAGE_DELAYLOAD_DESCRIPTOR>(0x400).DllNameRVA = 0x700;
				return;
			}
			auto& each = at<IMAGE_IMPORT_DESCRIPTOR>(0x400);
			each.Name = 0x700;
			each.OriginalFirstThunk = 0x500;
			each.FirstThunk = 0x540;
			at<IMAGE_THUNK_DATA>(0x500).u1.AddressOfData = 0x600;
			entry() = address;
		}
	};
}

FGUI_TEST(card_unredirected) {
	void* const native = reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"d3d11.dll"), "D3D11CreateDevice"));
	{
		const c_fakes fakes;
		s_program program(native, false);
		card::redirect_imports(program.m_image.get());
		FGUI_CHECK(program.entry() == reinterpret_cast<void*>(&card::create_d3d11) && card::state.m_redirected == 1 && !seen.m_refused);
	}
	{
		// somebody else was faster, so the call would go to him
		const c_fakes fakes;
		s_program program(reinterpret_cast<void*>(&fake_d3d12), false);
		card::redirect_imports(program.m_image.get());
		FGUI_CHECK(program.entry() == reinterpret_cast<void*>(&fake_d3d12) && !card::state.m_redirected && seen.m_refused == 1);
	}
	{
		const c_fakes fakes;
		s_program program(nullptr, true);
		card::redirect_imports(program.m_image.get());
		FGUI_CHECK(!card::state.m_redirected && seen.m_refused == 1);
	}
}

FGUI_TEST(card_no_driver) {
	const c_fakes fakes;
	card::find_drivers();
	FGUI_CHECK(card::state.m_driver_count && !seen.m_refused);
	card::state.m_driver_count = 0;
	card::find_drivers(L"SOFTWARE\\Microsoft\\Windows"); // it has keys, but no drivers in them
	FGUI_CHECK(!card::state.m_driver_count && seen.m_refused == 1);
}

FGUI_TEST(card_d3d11) {
	const c_fakes fakes;
	FGUI_CHECK(make_d3d11(nullptr, D3D_DRIVER_TYPE_HARDWARE) == E_FAIL && make_d3d11(nullptr, D3D_DRIVER_TYPE_WARP) == E_FAIL && make_d3d11(&fake_warp, D3D_DRIVER_TYPE_UNKNOWN) == E_FAIL);
	FGUI_CHECK(D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, nullptr, nullptr, nullptr, nullptr, nullptr) == E_FAIL);
	const std::vector<D3D_DRIVER_TYPE> drivers{ D3D_DRIVER_TYPE_WARP, D3D_DRIVER_TYPE_WARP, D3D_DRIVER_TYPE_UNKNOWN, D3D_DRIVER_TYPE_WARP };
	FGUI_CHECK(seen.m_drivers == drivers && !seen.m_refused);
	FGUI_CHECK(make_d3d11(&geforce, D3D_DRIVER_TYPE_UNKNOWN) == E_ACCESSDENIED && seen.m_drivers.size() == 4 && seen.m_refused == 1);

	// whatever was asked for, the adapter of the device decides
	void* device = nullptr;
	seen.m_result = S_OK;
	next_device = &geforce_device;
	FGUI_CHECK(make_d3d11(nullptr, D3D_DRIVER_TYPE_HARDWARE, &device) == E_ACCESSDENIED && !device && !seen.m_references && seen.m_refused == 2);
	next_device = &warp_device;
	FGUI_CHECK(make_d3d11(nullptr, D3D_DRIVER_TYPE_HARDWARE, &device) == S_OK && device == &warp_device && seen.m_references == 1);
}

FGUI_TEST(card_d3d12) {
	const c_fakes fakes;
	// without an adapter windows would take the first one, the card
	FGUI_CHECK(make_d3d12(nullptr) == E_FAIL && seen.m_adapters == std::vector<const void*>{ &fake_warp } && seen.m_warp == 1);
	FGUI_CHECK(make_d3d12(&fake_warp) == E_FAIL && seen.m_adapters.back() == &fake_warp && seen.m_adapters.size() == 2);
	FGUI_CHECK(make_d3d12(&geforce) == E_ACCESSDENIED && seen.m_refused == 1 && seen.m_adapters.size() == 2 && !seen.m_references);
}

// the second way to a D3D12 device, used by c_dx12_host::kind::independent
FGUI_TEST(card_device_factory) {
	const c_fakes fakes;
	ID3D12DeviceFactory* devices = nullptr;
	for (int i = 0; i < 2; ++i)
		FGUI_CHECK(D3D12GetInterface(CLSID_D3D12DeviceFactory, __uuidof(ID3D12DeviceFactory), reinterpret_cast<void**>(&devices)) == S_OK);
	const auto make = [&](s_fake* adapter) {
		void* device = nullptr;
		return devices->CreateDevice(reinterpret_cast<IUnknown*>(adapter), D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), &device);
	};
	FGUI_CHECK(make(nullptr) == E_FAIL && make(&fake_warp) == E_FAIL && seen.m_adapters == (std::vector<const void*>{ &fake_warp, &fake_warp }));
	FGUI_CHECK(make(&geforce) == E_ACCESSDENIED && seen.m_refused == 1 && seen.m_adapters.size() == 2);
}

FGUI_TEST(card_allowed) {
	const c_fakes fakes(true);
	IDXGIFactory6* created = nullptr;
	void* adapter = nullptr;
	FGUI_CHECK(CreateDXGIFactory2(0, __uuidof(IDXGIFactory6), reinterpret_cast<void**>(&created)) == S_OK);
	FGUI_CHECK(created->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, __uuidof(IDXGIAdapter1), &adapter) == S_OK && adapter == &geforce);
	FGUI_CHECK(make_d3d11(nullptr, D3D_DRIVER_TYPE_HARDWARE) == E_FAIL && seen.m_drivers.back() == D3D_DRIVER_TYPE_HARDWARE);
	FGUI_CHECK(make_d3d12(&geforce) == E_FAIL && seen.m_adapters.back() == &geforce && !seen.m_refused);
}

// the library itself, up to its first device. it borrows the desktop's own window, of which it only reads the size
FGUI_TEST(card_library) {
	const c_fakes fakes;
	FGUI_CHECK(!fgui::initialize(GetDesktopWindow(), 3, false) && !fgui::render && !fgui::window);
	FGUI_CHECK(seen.m_factories && seen.m_warp && !seen.m_fastest && !seen.m_refused && !seen.m_references);
	FGUI_CHECK(seen.m_adapters.size() == 4 && std::count(seen.m_adapters.begin(), seen.m_adapters.end(), &fake_warp) == 4); // one for each feature level

	seen = {};
	FGUI_CHECK(!fgui::initialize_dx11(GetDesktopWindow(), 3, false) && !fgui::render && !fgui::window);
	// its first try is a hardware device, its second warp
	const std::vector<D3D_DRIVER_TYPE> drivers{ D3D_DRIVER_TYPE_WARP, D3D_DRIVER_TYPE_WARP };
	FGUI_CHECK(seen.m_drivers == drivers && !seen.m_refused);
}
