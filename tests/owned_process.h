#pragma once
#include "desktop_batch.h"
#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <wrl/client.h>
#include <cstdio>
#include <string>

namespace fgui::tests {
	// call once in the worker, before creating any devices
	inline bool request_dx12_debug() {
#ifdef _DEBUG
		Microsoft::WRL::ComPtr<ID3D12Debug> debug;
		const auto hr = D3D12GetDebugInterface(IID_PPV_ARGS(&debug));
		if (hr == DXGI_ERROR_SDK_COMPONENT_MISSING || hr == E_NOINTERFACE || hr == HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND)) {
			std::puts("D3D12 debug layer unavailable");
			return false;
		}
		FGUI_CHECK(SUCCEEDED(hr) && debug);
		debug->EnableDebugLayer();
		return true;
#else
		return false;
#endif
	}

	// a thread alone would share the input frame counter and process-wide D3D debug settings. the runner has started this process
	// through the batch, so the case only says that its log has to be free of errors
	inline bool owned_worker(const std::string&) {
		FGUI_CHECK(is_batch_child() && std::wstring_view(GetCommandLineW()).find(L" --several ") == std::wstring_view::npos);
		std::puts("ISOLATED");
		return true;
	}
}
