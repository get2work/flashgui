#include "test.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <crtdbg.h>
#include <process.h>
#include <algorithm>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <string>
#include <vector>

namespace fgui::tests {
	// only link static nodes before main; allocate and sort after all registrations
	static const s_registration* first = nullptr;

	s_registration::s_registration(std::string_view name, void (*run)()) noexcept
		: m_case{ name, run }, m_next(first) {
		first = this;
	}

	struct s_result {
		bool m_skipped;
		std::string_view m_file;
		int m_line;
		std::string m_reason;
	};

	void check(bool passed, const char* expression, const char* file, int line) {
		if (!passed)
			throw s_result{ false, file, line, expression };
	}

	void skip(std::string_view reason, const char* file, int line) {
		if (reason.find_first_not_of(" \t\r\n") == std::string_view::npos)
			throw s_result{ false, file, line, "missing skip reason" };

		throw s_result{ true, file, line, std::string(reason) };
	}

	// a dialog would wait for somebody to close it, and abort exits with 3, which means skipped here
	static void crash_without_dialogs() {
		SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
		_set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
		std::signal(SIGABRT, [](int) {
			std::fputs("Test runner aborted\n", stderr);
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

	static int run(const std::vector<s_case>& cases) {
		size_t passed = 0, failed = 0, skipped = 0;
		for (const auto& test : cases) {
			try {
				test.m_run();
				++passed;
				std::cout << "PASS " << test.m_name << '\n';
			} catch (const s_result& result) {
				const auto file = result.m_file.substr(result.m_file.find_last_of("/\\") + 1);
				if (result.m_skipped)
					++skipped;
				else
					++failed;
				std::cout << (result.m_skipped ? "SKIP " : "FAIL ") << test.m_name << ": "
					<< file << ':' << result.m_line << ": " << result.m_reason << '\n';
			} catch (const std::exception& error) {
				++failed;
				std::cout << "FAIL " << test.m_name << ": exception: " << error.what() << '\n';
			} catch (...) {
				++failed;
				std::cout << "FAIL " << test.m_name << ": unknown exception\n";
			}
			std::cout.flush(); // a later case can end the process without it
		}

		std::cout << "Total: " << cases.size() << ", passed: " << passed
			<< ", failed: " << failed << ", skipped: " << skipped << '\n';
		if (failed)
			return 1;
		return skipped ? 3 : 0;
	}

	static int select_cases(int argc, char** argv) {
		const std::string_view option = argc > 1 ? argv[1] : "";
		const std::string_view name = argc > 2 ? argv[2] : "";
		if (argc == 3 && option == "--self-test") {
			if (name == "pass")
				return run({ { "self_test_pass", [] { FGUI_CHECK(true); } } });
			if (name == "fail")
				return run({ { "self_test_fail", [] { FGUI_CHECK(false); } } });
			if (name == "skip")
				return run({ { "self_test_skip", [] { FGUI_SKIP("deliberate skip"); } } });
			if (name == "abort")
				return run({ { "self_test_abort", [] { std::abort(); } } });
			if (name == "assert")
				return run({ { "self_test_assert", [] { _ASSERTE(!"deliberate assertion"); std::abort(); } } });
		}

		const bool list = argc == 2 && option == "--list";
		const bool single = argc == 3 && option == "--case" && !name.empty();
		if (argc != 1 && !list && !single) {
			const std::string_view path = argc > 0 ? argv[0] : "";
			const auto program = path.substr(path.find_last_of("/\\:") + 1);
			std::cerr << "Usage: " << (program.empty() ? "runner" : program)
				<< " [--list | --case <exact_name> | --self-test pass|fail|skip|abort|assert]\n";
			return 2;
		}

		std::vector<s_case> cases;
		for (auto entry = first; entry; entry = entry->m_next)
			cases.push_back(entry->m_case);
		if (cases.empty()) {
			std::cerr << "No tests registered\n";
			return 2;
		}

		std::sort(cases.begin(), cases.end(), [](const s_case& a, const s_case& b) {
			return a.m_name < b.m_name;
		});
		std::string_view previous;
		for (const auto& test : cases) {
			if (test.m_name.empty() || test.m_name == previous) {
				std::cerr << "Empty or duplicate case name: " << test.m_name << '\n';
				return 2;
			}
			previous = test.m_name;
		}

		if (list) {
			for (const auto& test : cases)
				std::cout << test.m_name << '\n';
			return 0;
		}
		if (single) {
			for (const auto& test : cases)
				if (test.m_name == name)
					return run({ test });
			std::cerr << "Unknown case: " << name << '\n';
			return 2;
		}
		return run(cases);
	}
}

int main(int argc, char** argv) {
	fgui::tests::crash_without_dialogs();
	try {
		return fgui::tests::select_cases(argc, argv);
	} catch (const std::exception& error) {
		std::cerr << "Test runner error: " << error.what() << '\n';
		return 1;
	}
}
