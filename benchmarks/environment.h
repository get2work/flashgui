#pragma once
#include "bench.h"
#include <dxgi1_6.h>
#include <wrl/client.h>

namespace fgui::bench {
	// the machine, the adapters and the process memory, read through this program's own DXGI factory. the library exposes
	// neither its device nor its swapchain, so nothing here is read from them
	class c_environment {
	public:
		/*
		* @param api - selects which of the library's adapter choices to reproduce.
		* @brief Enumerates the adapters. Call before the library creates its device, so the first memory checkpoint precedes it.
		*/
		explicit c_environment(backend_api api);

		// outside every timed interval: it sleeps a few times to observe what Sleep(1) takes
		void describe(c_meta& meta, HWND hwnd) const;

		/*
		* @param checkpoint - short name that becomes part of the keys.
		* @brief Adds the process memory counters and this process's video memory use on every adapter that reports it.
		*/
		void sample_memory(c_meta& meta, std::string_view checkpoint);

		// compares the first and the last checkpoint: the adapter the library renders on is the one whose use grew
		void describe_growth(c_meta& meta) const;

	private:
		struct s_adapter {
			Microsoft::WRL::ComPtr<IDXGIAdapter1> m_adapter;
			Microsoft::WRL::ComPtr<IDXGIAdapter3> m_memory;
			DXGI_ADAPTER_DESC1 m_desc{};
			uint64_t m_first_local = 0;
			uint64_t m_last_local = 0;
			bool m_sampled = false;
		};

		backend_api m_api;
		std::vector<s_adapter> m_adapters;
		int m_expected = -1; // index the library's selection rule picks, -1 when it could not be reproduced
		bool m_tearing = false;
	};
}
