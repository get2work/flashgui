#pragma once
#include <Windows.h>
#include <crtdbg.h>
#include <csignal>
#include <cstdlib>

// what copy.dll offers: a second linked copy of the library with its own globals and one static context
struct s_copy_calls {
	bool (*m_open)(bool legacy);
	bool (*m_frame)(bool legacy);
	bool (*m_alive)(bool legacy);
	HWND (*m_window)(bool legacy);
	void (*m_close)(bool legacy);
	void (*m_abort)();
	bool (*m_recover)(bool legacy); // null before the library can
};

// exit code 4 like the shared runner, but without detach code: copy.dll's destructors would meet the test's guards and turn
// the crash into a red. each module has its own C runtime, so each one calls this
inline void end_crashes() noexcept {
	static const auto crash = [](const char* text) {
		DWORD written = 0;
		WriteFile(GetStdHandle(STD_ERROR_HANDLE), text, DWORD(strlen(text)), &written, nullptr);
		TerminateProcess(GetCurrentProcess(), 4);
	};
	_set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
	std::signal(SIGABRT, [](int) { crash("Test runner aborted\n"); });
#ifdef _DEBUG
	_CrtSetReportHook([](int type, char* message, int*) -> int {
		if (type != _CRT_WARN)
			crash(message);
		return FALSE;
	});
#endif
}

using copy_calls_fn = const s_copy_calls* (*)();
