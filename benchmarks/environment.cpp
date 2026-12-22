#include "environment.h"
#include <Windows.h>
#include <intrin.h>
#include <powrprof.h>
#include <psapi.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <stdexcept>

namespace {
	using Microsoft::WRL::ComPtr;

	std::string format(const char* pattern, unsigned long a, unsigned long b = 0, unsigned long c = 0, unsigned long d = 0) {
		char text[96];
		std::snprintf(text, sizeof(text), pattern, a, b, c, d);
		return text;
	}

	std::string narrow(const wchar_t* text) {
		const int size = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
		std::string out(size > 0 ? size - 1 : 0, '\0');
		if (size > 1)
			WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), size, nullptr, nullptr);
		return out;
	}

	// GetVersionEx answers for the manifest, not the system
	std::string os_version() {
		using rtl_get_version = LONG(WINAPI*)(OSVERSIONINFOW*);
		const HMODULE module = GetModuleHandleW(L"ntdll.dll");
		const auto get = module ? reinterpret_cast<rtl_get_version>(reinterpret_cast<void*>(GetProcAddress(module, "RtlGetVersion"))) : nullptr;
		OSVERSIONINFOW info{};
		info.dwOSVersionInfoSize = sizeof(info);
		if (!get || get(&info) != 0)
			return "unknown";
		return format("%lu.%lu.%lu", info.dwMajorVersion, info.dwMinorVersion, info.dwBuildNumber);
	}

	std::string cpu_brand() {
		int words[4]{};
		__cpuid(words, static_cast<int>(0x80000000u));
		if (static_cast<unsigned>(words[0]) < 0x80000004u)
			return "unknown";

		char brand[49]{};
		for (int leaf = 0; leaf < 3; ++leaf) {
			__cpuid(words, static_cast<int>(0x80000002u) + leaf);
			memcpy(brand + leaf * 16, words, sizeof(words));
		}

		std::string out = brand;
		const size_t first = out.find_first_not_of(' ');
		const size_t last = out.find_last_not_of(' ');
		return first == std::string::npos ? "unknown" : out.substr(first, last - first + 1);
	}

	std::string power_scheme() {
		GUID* scheme = nullptr;
		if (PowerGetActiveScheme(nullptr, &scheme) != ERROR_SUCCESS || !scheme)
			return "unknown";

		wchar_t text[64]{};
		StringFromGUID2(*scheme, text, static_cast<int>(std::size(text)));
		LocalFree(scheme);
		return narrow(text);
	}

	// what Sleep(1) takes in this process. the dx11 backend polls for gpu completion with it, so its waits come in these steps
	uint64_t observe_sleep() {
		uint64_t samples[5]{};
		for (uint64_t& sample : samples) {
			const auto start = std::chrono::steady_clock::now();
			Sleep(1);
			sample = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count());
		}
		std::sort(std::begin(samples), std::end(samples));
		return samples[std::size(samples) / 2];
	}

	bool same_luid(const LUID& a, const LUID& b) {
		return a.LowPart == b.LowPart && a.HighPart == b.HighPart;
	}
}

namespace fgui::bench {
	c_environment::c_environment(backend_api api) : m_api(api) {
		ComPtr<IDXGIFactory1> factory;
		if (FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory))))
			throw std::runtime_error("the DXGI factory for the adapter inventory could not be created");

		ComPtr<IDXGIAdapter1> adapter;
		for (UINT i = 0; SUCCEEDED(factory->EnumAdapters1(i, &adapter)); ++i) {
			s_adapter entry;
			entry.m_adapter = adapter;
			adapter.As(&entry.m_memory);
			if (SUCCEEDED(adapter->GetDesc1(&entry.m_desc)))
				m_adapters.push_back(std::move(entry));
			adapter.Reset();
		}

		// dx12_backend.cpp asks for the first high performance adapter, D3D11CreateDevice(nullptr, HARDWARE) takes the first
		// enumerated one
		ComPtr<IDXGIAdapter1> expected;
		ComPtr<IDXGIFactory6> factory6;
		if (api == backend_api::dx12) {
			if (SUCCEEDED(factory.As(&factory6)))
				factory6->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&expected));
		} else {
			factory->EnumAdapters1(0, &expected);
		}

		DXGI_ADAPTER_DESC1 desc{};
		if (expected && SUCCEEDED(expected->GetDesc1(&desc))) {
			for (size_t i = 0; i < m_adapters.size(); ++i) {
				if (same_luid(m_adapters[i].m_desc.AdapterLuid, desc.AdapterLuid))
					m_expected = static_cast<int>(i);
			}
		}

		ComPtr<IDXGIFactory5> factory5;
		BOOL tearing = FALSE;
		m_tearing = SUCCEEDED(factory.As(&factory5)) &&
			SUCCEEDED(factory5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &tearing, sizeof(tearing))) && tearing;
	}

	void c_environment::describe(c_meta& meta, HWND hwnd) const {
		meta.add("os_version", os_version());
		meta.add("cpu", cpu_brand());
		meta.add("logical_processors", GetActiveProcessorCount(ALL_PROCESSOR_GROUPS));

		SYSTEM_POWER_STATUS power{};
		meta.add("power_ac_line", GetSystemPowerStatus(&power) ? std::to_string(power.ACLineStatus) : "unknown");
		meta.add("power_scheme", power_scheme());
		meta.add("priority_class", format("0x%lx", GetPriorityClass(GetCurrentProcess())));

		LARGE_INTEGER frequency{};
		QueryPerformanceFrequency(&frequency);
		meta.add("qpc_frequency_hz", frequency.QuadPart);
		meta.add("sleep_1ms_observed_median_ns", observe_sleep());
		meta.add("window_dpi", GetDpiForWindow(hwnd));
		meta.add("dpi_awareness", static_cast<int>(GetAwarenessFromDpiAwarenessContext(GetThreadDpiAwarenessContext())));
		meta.add("system_allows_tearing", m_tearing);

		meta.add("adapter_rule", m_api == backend_api::dx12 ?
			"EnumAdapterByGpuPreference(0, HIGH_PERFORMANCE), reproduced from dx12_backend.cpp" :
			"first enumerated adapter, as D3D11CreateDevice(nullptr, HARDWARE); a WARP fallback inside the library is not visible here");
		meta.add("adapter_expected", m_expected);
		meta.add("adapter_count", m_adapters.size());
		for (size_t i = 0; i < m_adapters.size(); ++i) {
			const DXGI_ADAPTER_DESC1& desc = m_adapters[i].m_desc;
			const std::string key = "adapter" + std::to_string(i) + "_";
			meta.add(key + "description", narrow(desc.Description));
			meta.add(key + "vendor_device_subsys_revision", format("%04lx:%04lx:%08lx:%02lx", desc.VendorId, desc.DeviceId, desc.SubSysId, desc.Revision));
			meta.add(key + "luid", format("%08lx:%08lx", static_cast<unsigned long>(desc.AdapterLuid.HighPart), desc.AdapterLuid.LowPart));
			meta.add(key + "software", (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0);
			meta.add(key + "dedicated_video_bytes", static_cast<uint64_t>(desc.DedicatedVideoMemory));

			LARGE_INTEGER driver{};
			if (SUCCEEDED(m_adapters[i].m_adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &driver))) {
				meta.add(key + "driver_version", format("%lu.%lu.%lu.%lu", HIWORD(driver.HighPart), LOWORD(driver.HighPart),
					HIWORD(driver.LowPart), LOWORD(driver.LowPart)));
			} else {
				meta.add(key + "driver_version", "unknown");
			}
		}
	}

	void c_environment::sample_memory(c_meta& meta, std::string_view checkpoint) {
		const std::string key = "memory_" + std::string(checkpoint) + "_";

		PROCESS_MEMORY_COUNTERS_EX counters{};
		counters.cb = sizeof(counters);
		if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof(counters))) {
			meta.add(key + "private_bytes", static_cast<uint64_t>(counters.PrivateUsage));
			meta.add(key + "working_set_bytes", static_cast<uint64_t>(counters.WorkingSetSize));
			meta.add(key + "peak_working_set_bytes", static_cast<uint64_t>(counters.PeakWorkingSetSize));
		}

		for (size_t i = 0; i < m_adapters.size(); ++i) {
			s_adapter& adapter = m_adapters[i];
			DXGI_QUERY_VIDEO_MEMORY_INFO local{}, non_local{};
			if (!adapter.m_memory ||
				FAILED(adapter.m_memory->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &local)) ||
				FAILED(adapter.m_memory->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &non_local)))
				continue;

			const std::string name = key + "adapter" + std::to_string(i) + "_";
			meta.add(name + "local_bytes", local.CurrentUsage);
			meta.add(name + "non_local_bytes", non_local.CurrentUsage);
			if (!adapter.m_sampled)
				adapter.m_first_local = local.CurrentUsage;
			adapter.m_last_local = local.CurrentUsage;
			adapter.m_sampled = true;
		}
	}

	void c_environment::describe_growth(c_meta& meta) const {
		int grown = -1;
		uint64_t most = 0;
		for (size_t i = 0; i < m_adapters.size(); ++i) {
			const s_adapter& adapter = m_adapters[i];
			if (!adapter.m_sampled || adapter.m_last_local <= adapter.m_first_local)
				continue;
			if (adapter.m_last_local - adapter.m_first_local > most) {
				most = adapter.m_last_local - adapter.m_first_local;
				grown = static_cast<int>(i);
			}
		}

		// corroboration only: memory use says where this process allocated, not which device presented
		meta.add("adapter_most_local_growth", grown);
		meta.add("adapter_expected_matches_growth", grown < 0 ? "unknown" : grown == m_expected ? "1" : "0");
	}
}
