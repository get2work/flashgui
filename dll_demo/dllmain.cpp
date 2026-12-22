#include "pch.h"
#include "hooks.h"

#include "third_party/minhook/include/MinHook.h"

static void init_console() {
	// ignore parent console, create new one
	AllocConsole();

	SetConsoleOutputCP(CP_UTF8);

	// reopen C stdio to the console
	FILE* f_in = nullptr;
	FILE* f_out = nullptr;
	FILE* f_err = nullptr;

	freopen_s(&f_in, "CONIN$", "r", stdin);
	freopen_s(&f_out, "CONOUT$", "w", stdout);
	freopen_s(&f_err, "CONOUT$", "w", stderr);

	// make C stdio unbuffered for immediate prints
	setvbuf(stdout, nullptr, _IONBF, 0);
	setvbuf(stderr, nullptr, _IONBF, 0);

	// re-sync C++ iostreams with C stdio
	std::ios::sync_with_stdio(true);
	std::wcout.clear(); std::cout.clear(); std::wcerr.clear(); std::cerr.clear(); std::wcin.clear(); std::cin.clear();

	// replace with log manager
	std::cout << "[console] Initialized" << std::endl;
}

static void shutdown_console() {
	if (GetConsoleWindow() || GetStdHandle(STD_OUTPUT_HANDLE) != INVALID_HANDLE_VALUE) {
		FreeConsole();
	}
}

// MH_OK or logs what failed
static bool mh_ok(MH_STATUS status, const char* what) {
	if (status == MH_OK)
		return true;

	std::cerr << "[flashgui] " << what << " failed: " << MH_StatusToString(status) << std::endl;
	return false;
}

static bool remove_hooks();

static bool install_hooks(bool& can_unload) {
	if (!mh_ok(MH_Initialize(), "MH_Initialize"))
		return false;

	if (mh_ok(MH_CreateHook(hooks::hookinfo.p_present, &hooks::present, reinterpret_cast<LPVOID*>(&hooks::o_present)), "MH_CreateHook(Present)") &&
		mh_ok(MH_CreateHook(hooks::hookinfo.p_resizebuffers, &hooks::resize_buffers, reinterpret_cast<LPVOID*>(&hooks::o_resize_buffers)), "MH_CreateHook(ResizeBuffers)") &&
		mh_ok(MH_CreateHook(hooks::hookinfo.p_execute_command_lists, &hooks::execute_command_lists, reinterpret_cast<LPVOID*>(&hooks::o_execute_command_lists)), "MH_CreateHook(ExecuteCommandLists)")) {
		if (mh_ok(MH_EnableHook(MH_ALL_HOOKS), "MH_EnableHook"))
			return true;

		can_unload = remove_hooks();
	}
	else {
		can_unload = mh_ok(MH_Uninitialize(), "MH_Uninitialize");
	}
	return false;
}

// false when the module has to stay loaded
static bool remove_hooks() {
	hooks::unloading = true;
	// the host owns the D3D11 immediate context, so release it from Present
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
	while (hooks::dx11_active) {
		if (std::chrono::steady_clock::now() >= deadline) {
			std::cerr << "[flashgui] No Present to release the D3D11 renderer; tearing down after the hooks drain" << std::endl;
			break;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}
	if (!mh_ok(MH_DisableHook(MH_ALL_HOOKS), "MH_DisableHook"))
		return false;

	// a zero count can miss a hook epilogue; settling reduces the risk but doesn't prove it's safe to unload
	constexpr auto unload_settle_ms = 1000;
	constexpr auto poll_interval = std::chrono::milliseconds(50);
	using settle_clock = std::chrono::steady_clock;
	settle_clock::time_point settle_deadline{};
	for (;;) {
		if (hooks::active_calls != 0)
			settle_deadline = {};
		else if (settle_deadline == settle_clock::time_point{})
			settle_deadline = settle_clock::now() + std::chrono::milliseconds(unload_settle_ms);
		else if (settle_clock::now() >= settle_deadline)
			break;

		std::this_thread::sleep_for(poll_interval);
	}

	// if Present is paused, this uses the D3D11 context off-thread and assumes the host left it idle
	const bool released = hooks::shutdown_renderer();

	// frees the trampolines, nothing can be running in them anymore
	return mh_ok(MH_Uninitialize(), "MH_Uninitialize") && released;
}

// a CreateThread thread, FreeLibraryAndExitThread is not paired with _beginthreadex
static DWORD WINAPI entry_function(LPVOID param) {
	DWORD pid = GetCurrentProcessId();
	HMODULE module_handle = static_cast<HMODULE>(param);

	init_console();
	std::cout << "[flashgui] Analyzing process " << pid << std::endl;
	
	bool analyzed = true;
	bool can_unload = true;

	try {
		hooks::hookinfo = hooks::get_info(module_handle);
	}
	catch (const std::runtime_error& e) {
		// catch any runtime errors and print them to the console
		std::cerr << "[flashgui] Error: " << e.what() << std::endl;
		std::cerr << "[flashgui] Failed to analyze process " << pid << std::endl;
		std::cerr << "[flashgui] The demo needs D3D12 for hook discovery, even on a D3D11 host." << std::endl;
		analyzed = false;
	}

	if (analyzed) {
		std::cout << "[flashgui] Process " << pid << " analyzed successfully." << std::endl;
		std::cout << "[flashgui] Command queue slot: " << hooks::hookinfo.command_queue_offset << std::endl;
		std::cout << "[flashgui] Present function address: " << hooks::hookinfo.p_present << std::endl;
		std::cout << "[flashgui] ResizeBuffers function address: " << hooks::hookinfo.p_resizebuffers << std::endl;
		std::cout << "[flashgui] ExecuteCommandLists function address: " << hooks::hookinfo.p_execute_command_lists << std::endl;
	}

	if (analyzed && install_hooks(can_unload)) {
		// press END key to exit
		while (!(GetAsyncKeyState(VK_END) & 0x8001))
			std::this_thread::sleep_for(std::chrono::milliseconds(50));

		std::cout << "[flashgui] END key pressed, exiting..." << std::endl;
		can_unload = remove_hooks();
	}
	else {
		std::cout << "[flashgui] Exiting in 5 seconds..." << std::endl;
		std::this_thread::sleep_for(std::chrono::seconds(5));
	}

	if (!can_unload) {
		std::cerr << "[flashgui] Could not safely detach all callbacks, the module stays loaded" << std::endl;
		shutdown_console();
		return 0;
	}

	std::cout << "[flashgui] Exiting..." << std::endl;
	shutdown_console();

	// FreeLibrary followed by any code of ours would run on an unmapped module
	FreeLibraryAndExitThread(module_handle, 0);
}

BOOL APIENTRY DllMain(HMODULE h_module,
	DWORD  ul_reason_for_call,
	LPVOID lpReserved
)
{
	switch (ul_reason_for_call)
	{
	case DLL_PROCESS_ATTACH:
		DisableThreadLibraryCalls(h_module);
		{
			HANDLE h_thread = CreateThread(nullptr, 0, &entry_function, h_module, 0, nullptr);
			if (h_thread) {
				CloseHandle(h_thread);
			}
		}
		break;
	case DLL_THREAD_ATTACH:
	case DLL_THREAD_DETACH:
	case DLL_PROCESS_DETACH:
		break;
	}
	return TRUE;
}