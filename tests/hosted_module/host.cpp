#include "../graphics_card.h"
#include "no_dialogs.h"

// hosted_module.exe --case CASE: loads hosted_module.dll, lets it work, then unloads it or just ends
int main(int count, char** arguments) {
	crash_without_dialogs();
	if (count != 3 || std::strcmp(arguments[1], "--case"))
		return 2;
	fgui::tests::card::watch_drivers(); // the dll asks for warp by itself. on any other way to the card this process ends
	fgui::tests::card::announce();
	const auto module = LoadLibraryW(L"hosted_module.dll");
	const auto run = module ? reinterpret_cast<void (*)(const char*)>(GetProcAddress(module, "run")) : nullptr;
	if (!run)
		return 2;
	const char* const name = arguments[2];
	run(name);
	if (std::strstr(name, "_host"))
		crash(name);
	if (std::strncmp(name, "unload_", 7) == 0) {
		FreeLibrary(module);
		const bool loaded = GetModuleHandleW(L"hosted_module.dll") != nullptr;
		const bool expected = std::strcmp(name, "unload_after_shutdown") != 0;
		std::printf("loaded %d expected %d\n", loaded, expected);
		std::fflush(stdout);
		if (loaded != expected)
			return 1;
		if (std::strcmp(name, "unload_live") == 0 && !reinterpret_cast<bool (*)()>(GetProcAddress(module, "draw_again"))())
			return 1;
		std::puts("EXIT clean");
	}
	std::fflush(stdout);
	return 0;
}
