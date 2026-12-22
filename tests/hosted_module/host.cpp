#include "no_dialogs.h"

// hosted_module.exe CASE: loads hosted_module.dll, lets it work, then unloads it or just ends
int main(int count, char** arguments) {
	crash_without_dialogs();
	if (count != 2)
		return 2;
	const auto module = LoadLibraryW(L"hosted_module.dll");
	const auto run = module ? reinterpret_cast<void (*)(const char*)>(GetProcAddress(module, "run")) : nullptr;
	if (!run)
		return 2;
	run(arguments[1]);
	if (std::strstr(arguments[1], "_host"))
		crash(arguments[1]);
	if (std::strncmp(arguments[1], "unload_", 7) == 0) {
		FreeLibrary(module);
		const bool loaded = GetModuleHandleW(L"hosted_module.dll") != nullptr;
		const bool expected = std::strcmp(arguments[1], "unload_after_shutdown") != 0;
		std::printf("loaded %d expected %d\n", loaded, expected);
		std::fflush(stdout);
		if (loaded != expected)
			return 1;
		if (std::strcmp(arguments[1], "unload_live") == 0 && !reinterpret_cast<bool (*)()>(GetProcAddress(module, "draw_again"))())
			return 1;
		std::puts("EXIT clean");
	}
	std::fflush(stdout);
	return 0;
}
