#include "desktop_batch.h"
#include "graphics_card.h"
#include <crtdbg.h>
#include <process.h>
#include <algorithm>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <fstream>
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

	static const s_need* need_rows = nullptr;
	static size_t need_count = 0;
	static bool skips_forbidden = false;

	s_needs_table::s_needs_table(const s_need* rows, size_t count) noexcept {
		need_rows = rows;
		need_count = count;
	}

	static s_need find_need(std::string_view name) noexcept {
		if (name.substr(0, 10) == "self_test_")
			return { name, needs::nothing };
		s_need found{ name, needs::window };
		size_t length = 0;
		for (size_t i = 0; i < need_count; ++i) {
			auto row = need_rows[i].m_name;
			const bool prefix = row.back() == '*';
			if (prefix)
				row.remove_suffix(1);
			// an exact name counts one more than the same prefix
			if ((prefix ? name.substr(0, row.size()) : name) == row && row.size() + !prefix > length) {
				length = row.size() + !prefix;
				found = need_rows[i];
			}
		}
		return found;
	}

	needs needs_of(std::string_view name) noexcept { return find_need(name).m_needs; }
	card_use card_of(std::string_view name) noexcept { return find_need(name).m_card; }

	// the owner's word
	static bool card_allowed() {
		wchar_t value[8]{};
		return GetEnvironmentVariableW(L"FGUI_HARDWARE", value, 8) == 1 && value[0] == L'1';
	}

	static bool show_allowed() {
		wchar_t value[8]{};
		return GetEnvironmentVariableW(L"FGUI_SHOW", value, 8) == 1 && value[0] == L'1';
	}

	void forbid_skips() noexcept { skips_forbidden = true; }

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
		if (skips_forbidden)
			throw s_result{ false, file, line, "skipped, which is no result here: " + std::string(reason) };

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

	// they need nothing, so they can test the batch as well
	static const s_case self_tests[] = {
		{ "self_test_pass", [] { FGUI_CHECK(true); } },
		{ "self_test_fail", [] { FGUI_CHECK(false); } },
		{ "self_test_skip", [] { FGUI_SKIP("deliberate skip"); } },
		{ "self_test_abort", [] { std::abort(); } },
		{ "self_test_assert", [] { _ASSERTE(!"deliberate assertion"); std::abort(); } },
		{ "self_test_crash", [] { *static_cast<volatile int*>(nullptr) = 1; } },
		{ "self_test_hang", [] { Sleep(INFINITE); } },
		{ "self_test_wait", [] { Sleep(3000); } },
		{ "self_test_present", [] { std::printf("HRESULT 0x887a0001: Present\n"); FGUI_CHECK(!"deliberate Present failure"); } },
		{ "self_test_removed", [] { std::printf("HRESULT 0x887a0005: deliberate\n"); FGUI_CHECK(false); } },
		// the total line is out by then
		{ "self_test_late", [] { std::atexit([] { *static_cast<volatile int*>(nullptr) = 1; }); } },
		{ "self_test_lost", [] { const bool is_device_lost = true; FGUI_CHECK(!is_device_lost); } },
		// any dll that windows has and nobody uses stands in for the driver of a card
		{ "self_test_driver", [] { card::add_driver(L"C:\\x\\cabinet.dll"); FGUI_CHECK(!LoadLibraryW(L"cabinet.dll")); } },
		// no such class, so there is no window even if nobody refuses
		{ "self_test_window", [] { FGUI_CHECK(!CreateWindowExW(0, L"flashgui_no_such_class", nullptr, 0, 0, 0, 0, 0, nullptr, nullptr, nullptr, nullptr)); } }
	};

	static std::vector<s_case> registered() {
		std::vector<s_case> cases;
		for (auto entry = first; entry; entry = entry->m_next)
			cases.push_back(entry->m_case);
		std::sort(cases.begin(), cases.end(), [](const s_case& a, const s_case& b) {
			return a.m_name < b.m_name;
		});
		std::string_view previous;
		for (const auto& test : cases) {
			if (test.m_name.empty() || test.m_name == previous)
				throw std::invalid_argument("Empty or duplicate case name: " + std::string(test.m_name));
			previous = test.m_name;
		}
		return cases;
	}

	static s_case find_case(const std::vector<s_case>& cases, std::string_view name) {
		for (const auto& test : cases)
			if (test.m_name == name)
				return test;
		for (const auto& test : self_tests)
			if (test.m_name == name)
				return test;
		throw std::invalid_argument("Unknown case: " + std::string(name));
	}

	static std::vector<std::string> split(const std::string& text) {
		std::vector<std::string> out;
		for (size_t start = 0; start < text.size();) {
			const auto end = (std::min)(text.find(' ', start), text.size());
			if (end > start)
				out.push_back(text.substr(start, end - start));
			start = end + 1;
		}
		return out;
	}

	// a line has one case, or several that share a process. # begins a comment
	static std::vector<s_batch_case> read_cases(const char* path, needs otherwise) {
		std::ifstream file(path);
		if (!file)
			throw std::invalid_argument("Cannot read the list of cases");
		std::vector<s_batch_case> out;
		for (std::string line; std::getline(file, line);) {
			line.erase(std::remove(line.begin(), line.end(), '\r'), line.end());
			if (auto each = c_batch::parse(line.substr(0, line.find('#')), otherwise); !each.m_names.empty())
				out.push_back(std::move(each));
		}
		return out;
	}

	// nothing in this process may ask for a window or a device
	static int run_here(const std::vector<s_case>& cases) {
		refuse(true, true);
		card::keep_out(false);
		return run(cases);
	}

	static int run_child(int argc, char** argv) {
		// a process that is ended from outside cannot write what it has buffered
		if (std::setvbuf(stdout, nullptr, _IONBF, 0) || std::setvbuf(stderr, nullptr, _IONBF, 0))
			return exit_invalid;
		const auto all = registered();
		std::vector<s_case> cases;
		auto most = needs::nothing;
		const bool open = argc == 3 && card_allowed() && card_of(argv[2]) != card_use::never;
		for (int i = 2; i < argc; ++i) {
			cases.push_back(find_case(all, argv[i]));
			most = (std::max)(most, needs_of(argv[i]));
			if (card_of(argv[i]) == card_use::needs && !open && !started_as(dry_prefix))
				cases.back().m_run = [] { FGUI_SKIP("opens the graphics card, which only FGUI_HARDWARE=1 allows"); };
		}
		const bool owned = started_as(owned_prefix);
		if (owned)
			check_own_desktop();
		const bool shown = started_as(shown_prefix) && argc == 3 && most == needs::shown && show_allowed();
		refuse(!owned && !shown, most < needs::device || started_as(dry_prefix) || (most == needs::shown && !shown));
		card::keep_out(open);
		return run(cases);
	}

	static int run_batch(int argc, char** argv) {
		s_batch_options options;
		const std::string_view list = argv[2];
		const auto number = [](const char* text) {
			char* end = nullptr;
			const auto value = std::strtoul(text, &end, 10);
			if (!*text || *end || *text == '-')
				throw std::invalid_argument("Not a number: " + std::string(text));
			return DWORD(value);
		};
		for (int i = 3; i < argc; ++i) {
			const std::string_view option = argv[i];
			if (option == "--dry")
				options.m_dry = true;
			else if (option == "--injected")
				options.m_injected = true;
			else if (i + 1 == argc)
				throw std::invalid_argument("Unknown option or no value: " + std::string(option));
			else if (const char* value = argv[++i]; option == "--out")
				options.m_out = std::filesystem::absolute(value).wstring();
			else if (option == "--worker")
				options.m_worker = std::filesystem::absolute(value).wstring();
			else if (option == "--hooks")
				options.m_hooks = value;
			else if (option == "--pause")
				options.m_pause = number(value);
			else if (option == "--limit")
				options.m_limit = number(value);
			else if (option == "--total")
				options.m_total = number(value);
			else if (option == "--wait")
				options.m_wait = number(value);
			else if (option == "--max")
				options.m_max = number(value);
			else if (option == "--count")
				options.m_count = number(value);
			else
				throw std::invalid_argument("Unknown option: " + std::string(option));
		}
		if (options.m_out.empty())
			throw std::invalid_argument("--batch needs --out DIRECTORY for its logs");

		std::vector<s_batch_case> lines;
		if (list == "-") {
			options.m_served = true;
			if (options.m_worker.empty())
				throw std::invalid_argument("--batch - needs --worker");
		} else if (!options.m_worker.empty()) {
			lines = read_cases(argv[2], needs::window);
		} else {
			const auto cases = registered();
			if (list == "desktop" || list == "all") {
				s_batch_case together{ {}, needs::messages };
				for (const auto& test : cases) {
					const auto need = needs_of(test.m_name);
					if (need == needs::shown) {
						std::cout << "Left out, only by name: " << test.m_name << std::endl;
						continue;
					}
					if (card_of(test.m_name) == card_use::needs && !card_allowed() && !options.m_dry) {
						std::cout << "Left out, opens the graphics card: " << test.m_name << std::endl;
						continue;
					}
					if (list == "desktop" && need == needs::messages)
						together.m_names += (together.m_names.empty() ? "" : " ") + std::string(test.m_name);
					else if (list == "all" || need != needs::nothing)
						lines.push_back({ std::string(test.m_name), need });
				}
				if (!together.m_names.empty())
					lines.insert(lines.begin(), together);
			} else {
				lines = read_cases(argv[2], needs::window);
				for (auto& line : lines) {
					const auto names = split(line.m_names);
					auto most = needs::nothing;
					for (const auto& name : names) {
						find_case(cases, name);
						most = (std::max)(most, needs_of(name));
					}
					// only a program without a table takes the word of the list
					if (need_rows || most == needs::nothing)
						line.m_needs = most;
					if (most == needs::shown && !show_allowed() && !options.m_dry)
						throw std::invalid_argument("Opens a window on this desktop, which only FGUI_SHOW=1 allows: " + line.m_names);
					if (names.size() > 1 && line.m_needs > needs::messages)
						throw std::invalid_argument("Cases with a window or a device do not share a process: " + line.m_names);
				}
			}
		}
		return c_batch(std::move(options), std::move(lines)).run();
	}

	static int select_cases(int argc, char** argv) {
		const std::string_view option = argc > 1 ? argv[1] : "";
		const std::string_view name = argc > 2 ? argv[2] : "";
		if (is_batch_child() && argc > 2 && (option == "--case" || option == "--several"))
			return run_child(argc, argv);
		if (argc == 3 && option == "--self-test")
			for (const char* each : { "pass", "fail", "skip", "abort", "assert" })
				if (name == each)
					return run_here({ find_case({}, "self_test_" + std::string(name)) });
		if (argc > 2 && option == "--batch")
			return run_batch(argc, argv);

		const bool list = argc == 2 && (option == "--list" || option == "--needs");
		const bool single = argc == 3 && option == "--case" && !name.empty();
		const bool several = argc == 3 && option == "--cases" && !name.empty();
		if (argc != 1 && !list && !single && !several) {
			const std::string_view path = argc > 0 ? argv[0] : "";
			const auto program = path.substr(path.find_last_of("/\\:") + 1);
			std::cerr << "Usage: " << (program.empty() ? "runner" : program)
				<< " [--list | --needs | --case <exact_name> | --cases <file> | --batch <file>|desktop|all --out <new directory> [options] |"
				" --self-test pass|fail|skip|abort|assert]\n"
				"Options of --batch: --max <cases> --total <s> --limit <s per child> --pause <ms, 250 or more> --wait <s for another run> --dry\n";
			return 2;
		}

		const auto cases = registered();
		if (cases.empty()) {
			std::cerr << "No tests registered\n";
			return 2;
		}

		if (list) {
			constexpr const char* words[] = { "nothing", "messages", "device", "window", "shown" };
			for (const auto& test : cases) {
				constexpr const char* cards[] = { "", " may-use-the-card", " needs-the-card" };
				if (option == "--needs")
					std::cout << words[size_t(needs_of(test.m_name))] << ' ' << test.m_name << cards[size_t(card_of(test.m_name))] << '\n';
				else
					std::cout << test.m_name << '\n';
			}
			return 0;
		}
		if (single) {
			const auto test = find_case(cases, name);
			if (needs_of(name) == needs::nothing)
				return run_here({ test });
			if (needs_of(name) == needs::shown && !show_allowed())
				throw std::invalid_argument("Opens a window on this desktop, which only FGUI_SHOW=1 allows");
			return c_batch({}, { { std::string(name), needs_of(name) } }).run();
		}

		std::vector<s_case> chosen;
		if (several) {
			for (const auto& line : read_cases(argv[2], needs::nothing))
				for (const auto& each : split(line.m_names)) {
					if (needs_of(each) != needs::nothing)
						throw std::invalid_argument("Needs a window or a device, use --batch: " + each);
					chosen.push_back(find_case(cases, each));
				}
			if (chosen.empty())
				throw std::invalid_argument("No cases in the list");
			return run_here(chosen);
		}

		for (const auto& test : cases)
			if (needs_of(test.m_name) == needs::nothing)
				chosen.push_back(test);
		const auto shown = std::count_if(cases.begin(), cases.end(), [](const s_case& test) { return needs_of(test.m_name) == needs::shown; });
		const auto left = cases.size() - chosen.size() - shown;
		const int code = run_here(chosen);
		if (shown)
			std::cout << "Not run: " << shown << " cases for eyes. They open a window on this desktop, only by name, see tests/README.md\n";
		if (!left)
			return code;
		std::cout << "Not run: " << left << " cases that need a window or a device. They run only with --batch desktop --out <new directory>, see tests/README.md\n";
		return code ? code : 3;
	}
}

int main(int argc, char** argv) {
	fgui::tests::crash_without_dialogs();
	try {
		return fgui::tests::select_cases(argc, argv);
	} catch (const fgui::tests::s_result& result) {
		std::cerr << "Test runner error: " << result.m_reason << '\n';
		return 1;
	} catch (const std::invalid_argument& error) {
		std::cerr << error.what() << '\n';
		return 2;
	} catch (const std::exception& error) {
		std::cerr << "Test runner error: " << error.what() << '\n';
		return 1;
	}
}
