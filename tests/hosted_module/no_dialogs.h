#pragma once
#include <Windows.h>
#include <crtdbg.h>
#include <process.h>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>

// as crash_without_dialogs in runner.cpp. the exe and the dll each have a crt of their own, so each of them calls it
static void crash_without_dialogs() {
	SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
	_set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
	std::signal(SIGABRT, [](int) {
		std::fputs("aborted\n", stderr);
		_exit(4);
	});
#ifdef _DEBUG
	_CrtSetReportHook([](int type, char* message, int*) -> int {
		if (type == _CRT_WARN)
			return FALSE;
		std::fputs(message, stderr);
		_exit(4);
	});
#endif
}

// the ways to end that could show one. what is left of the name behind the first _ says where
static void crash(const char* how) {
	if (!std::strncmp(how, "crash", 5))
		*static_cast<volatile int*>(nullptr) = 1;
	if (!std::strncmp(how, "abort", 5))
		std::abort();
	if (!std::strncmp(how, "assert", 6))
		_ASSERTE(!"on purpose");
}
