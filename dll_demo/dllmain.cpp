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
	if (GetConsoleWindow()) {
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

static bool install_hooks() {
	if (!mh_ok(MH_Initialize(), "MH_Initialize"))
		return false;

	if (mh_ok(MH_CreateHook(hooks::hookinfo.p_present, &hooks::present, reinterpret_cast<LPVOID*>(&hooks::o_present)), "MH_CreateHook(Present)") &&
		mh_ok(MH_CreateHook(hooks::hookinfo.p_resizebuffers, &hooks::resize_buffers, reinterpret_cast<LPVOID*>(&hooks::o_resize_buffers)), "MH_CreateHook(ResizeBuffers)") &&
		mh_ok(MH_EnableHook(MH_ALL_HOOKS), "MH_EnableHook"))
		return true;

	mh_ok(MH_Uninitialize(), "MH_Uninitialize");
	return false;
}

// false when the module has to stay loaded
static bool remove_hooks() {
	// the hooks only forward from here on, then no new call can enter them at all
	hooks::unloading = true;
	mh_ok(MH_DisableHook(MH_ALL_HOOKS), "MH_DisableHook");

	// a thread may sit inside a hook, or between its first instruction and the call counter
	do {
		std::this_thread::sleep_for(std::chrono::milliseconds(50));
	} while (hooks::active_calls != 0);

	const bool released = hooks::shutdown_renderer();

	// frees the trampolines, nothing can be running in them anymore
	mh_ok(MH_Uninitialize(), "MH_Uninitialize");
	return released;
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
		std::cerr << "[flashgui] Make sure you are running this on a process that uses DirectX 12 and has a valid swapchain." << std::endl;
		analyzed = false;
	}

	if (analyzed) {
		std::cout << "[flashgui] Process " << pid << " analyzed successfully." << std::endl;
		std::cout << "[flashgui] Command queue slot: " << hooks::hookinfo.command_queue_offset << std::endl;
		std::cout << "[flashgui] Present function address: " << hooks::hookinfo.p_present << std::endl;
		std::cout << "[flashgui] ResizeBuffers function address: " << hooks::hookinfo.p_resizebuffers << std::endl;
	}

	if (analyzed && install_hooks()) {
		// press END key to exit
		while (!(GetAsyncKeyState(VK_END) & 1))
			std::this_thread::sleep_for(std::chrono::milliseconds(50));

		std::cout << "[flashgui] END key pressed, exiting..." << std::endl;
		can_unload = remove_hooks();
	}
	else {
		std::cout << "[flashgui] Exiting in 5 seconds..." << std::endl;
		std::this_thread::sleep_for(std::chrono::seconds(5));
	}

	if (!can_unload) {
		// freeing the module would leave the host window calling into unmapped code
		std::cerr << "[flashgui] The host window may still call our window procedure, hooks are off and the renderer is gone but the module stays loaded" << std::endl;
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