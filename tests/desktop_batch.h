#pragma once
#include "test.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <winternl.h>
#include <intrin.h>
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#pragma comment(lib, "user32.lib")

// the only way a test process with a window or a device is started, see README.md, "Desktop". one batch at a time on the whole
// pc, one private desktop per batch, one child at a time
namespace fgui::tests {
	using owned_handle = std::unique_ptr<void, decltype(&CloseHandle)>;

	inline constexpr wchar_t owned_prefix[] = L"flashgui_owned_"; // the first word of a child's command line. the rest is its desktop
	inline constexpr wchar_t bare_prefix[] = L"flashgui_bare";    // a child without a desktop
	inline constexpr wchar_t dry_prefix[] = L"flashgui_dry";      // as well, and it gets no device either
	inline constexpr wchar_t shown_prefix[] = L"flashgui_shown";  // it may open windows on the desktop of the user
	inline constexpr DWORD shortest_pause = 250;

	// 0 to 3 are those of the runner. 4 is an abort
	enum batch_exit : int { exit_passed, exit_failed, exit_invalid, exit_skipped, exit_refused = 5, exit_stopped };

	inline bool started_as(std::wstring_view prefix) {
		return std::wstring_view(GetCommandLineW()).substr(0, prefix.size()) == prefix;
	}

	inline bool is_batch_child() { return started_as(owned_prefix) || started_as(bare_prefix) || started_as(dry_prefix) || started_as(shown_prefix); }

	namespace refusal {
		struct s_function {
			const wchar_t* m_module;
			const char* m_name;
			bool m_device;
		};

		inline constexpr s_function functions[] = {
			{ L"user32.dll", "CreateWindowExW", false }, { L"user32.dll", "CreateWindowExA", false },
			{ L"user32.dll", "CreateDesktopW", false }, { L"user32.dll", "CreateDesktopA", false },
			{ L"user32.dll", "MessageBoxW", false }, { L"user32.dll", "MessageBoxA", false },
			{ L"dxgi.dll", "CreateDXGIFactory", true }, { L"dxgi.dll", "CreateDXGIFactory1", true }, { L"dxgi.dll", "CreateDXGIFactory2", true },
			{ L"d3d11.dll", "D3D11CreateDevice", true }, { L"d3d11.dll", "D3D11CreateDeviceAndSwapChain", true },
			{ L"d3d12.dll", "D3D12CreateDevice", true }, { L"d3d12.dll", "D3D12GetInterface", true }, // the second one has a factory for devices
			{ L"dcomp.dll", "DCompositionCreateDevice", true }, { L"dcomp.dll", "DCompositionCreateDevice2", true }
		};

		// takes the place of a function, so it must not return
		template <size_t index>
		__declspec(noinline) void refused() {
			HMODULE module = nullptr;
			wchar_t path[MAX_PATH]{};
			GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
				static_cast<const wchar_t*>(_ReturnAddress()), &module);
			GetModuleFileNameW(module, path, MAX_PATH);
			const auto name = wcsrchr(path, L'\\');
			std::printf("REFUSED %s, called by %ls. the case needs more than tests/case_needs.cpp says\n", functions[index].m_name, name ? name + 1 : path);
			std::fflush(stdout);
			TerminateProcess(GetCurrentProcess(), exit_refused);
		}

		inline void replace(const s_function& function, void* handler) {
			const auto module = GetModuleHandleW(function.m_module);
			const auto target = module ? reinterpret_cast<BYTE*>(GetProcAddress(module, function.m_name)) : nullptr;
			if (!target)
				return; // the program is not linked with it
			BYTE code[] = { 0x48, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xe0 }; // mov rax, handler. jmp rax
			std::memcpy(code + 2, &handler, sizeof(handler));
			DWORD access = 0;
			if (!VirtualProtect(target, sizeof(code), PAGE_EXECUTE_READWRITE, &access))
				throw std::runtime_error("cannot refuse windows and devices");
			std::memcpy(target, code, sizeof(code));
			VirtualProtect(target, sizeof(code), access, &access);
			FlushInstructionCache(GetCurrentProcess(), target, sizeof(code));
		}

		template <size_t... index>
		void install(bool windows, bool devices, std::index_sequence<index...>) {
			(((functions[index].m_device ? devices : windows) ? replace(functions[index], reinterpret_cast<void*>(&refused<index>)) : void()), ...);
		}
	}

	// from now on the first of them ends this process with exit_refused before windows hears of it. whoever asks, a dll as well
	inline void refuse(bool windows, bool devices) {
		refusal::install(windows, devices, std::make_index_sequence<std::size(refusal::functions)>{});
	}

	inline void check_desktop(HDESK desktop, std::wstring_view expected) {
		wchar_t actual[128]{};
		BOOL active = TRUE;
		FGUI_CHECK(desktop && GetUserObjectInformationW(desktop, UOI_NAME, actual, sizeof(actual), nullptr));
		FGUI_CHECK(expected == actual);
		FGUI_CHECK(GetUserObjectInformationW(desktop, UOI_IO, &active, sizeof(active), nullptr) && !active);
	}

	// the command line says which desktop this process was started on
	inline void check_own_desktop() {
		const std::wstring_view command = GetCommandLineW();
		check_desktop(GetThreadDesktop(GetCurrentThreadId()), command.substr(0, command.find(L' ')));
	}

	struct s_process_start {
		DWORD m_id = 0;
		ULONGLONG m_time = 0; // a FILETIME

		bool operator==(const s_process_start& other) const { return m_id == other.m_id && m_time == other.m_time; }
		bool operator!=(const s_process_start& other) const { return !(*this == other); }
	};

	// the oldest process of that name in this session. an ordinary user may not open dwm.exe, but may list it
	inline s_process_start find_process(std::wstring_view name) {
		const auto query = reinterpret_cast<decltype(&NtQuerySystemInformation)>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQuerySystemInformation"));
		DWORD session = 0;
		ProcessIdToSessionId(GetCurrentProcessId(), &session);
		std::vector<BYTE> data(1 << 20);
		ULONG size = 0;
		NTSTATUS status = 0;
		while ((status = query(SystemProcessInformation, data.data(), ULONG(data.size()), &size)) == NTSTATUS(0xc0000004)) // too small
			data.resize(data.size() * 2);
		if (!NT_SUCCESS(status))
			throw std::runtime_error("cannot list the processes");
		s_process_start found;
		for (size_t offset = 0;;) {
			const auto entry = reinterpret_cast<const SYSTEM_PROCESS_INFORMATION*>(data.data() + offset);
			const std::wstring_view image(entry->ImageName.Buffer ? entry->ImageName.Buffer : L"", entry->ImageName.Length / sizeof(wchar_t));
			if (entry->SessionId == session && image.size() == name.size() && !_wcsnicmp(image.data(), name.data(), name.size())) {
				ULONGLONG time = 0;
				std::memcpy(&time, entry->Reserved1 + 24, sizeof(time)); // CreateTime, winternl.h does not name it
				if (!found.m_id || time < found.m_time)
					found = { DWORD(reinterpret_cast<uintptr_t>(entry->UniqueProcessId)), time };
			}
			if (!entry->NextEntryOffset)
				return found;
			offset += entry->NextEntryOffset;
		}
	}

	inline constexpr ULONGLONG one_second = 10'000'000;

	inline ULONGLONG now() {
		FILETIME time{};
		GetSystemTimeAsFileTime(&time);
		return ULONGLONG(time.dwHighDateTime) << 32 | time.dwLowDateTime;
	}

	inline std::string clock_text(ULONGLONG time) {
		const FILETIME utc{ DWORD(time), DWORD(time >> 32) };
		SYSTEMTIME universal{}, local{};
		FileTimeToSystemTime(&utc, &universal);
		SystemTimeToTzSpecificLocalTime(nullptr, &universal, &local);
		char text[40];
		sprintf_s(text, "%04u-%02u-%02u %02u:%02u:%02u.%03u", local.wYear, local.wMonth, local.wDay, local.wHour, local.wMinute, local.wSecond, local.wMilliseconds);
		return text;
	}

	inline std::string describe(const s_process_start& process) {
		return process.m_id ? std::to_string(process.m_id) + " since " + clock_text(process.m_time) : "not running";
	}

	// dwm.exe starts with the session. one that is younger was started again, and the next test should not come right after it
	inline bool restarted_lately(const s_process_start& dwm, const s_process_start& session, ULONGLONG time) {
		return dwm.m_time > session.m_time + 60 * one_second && time < dwm.m_time + 600 * one_second;
	}

	// a desktop can freeze while dwm.exe lives on. windows then leaves a folder with one of these names. everybody may list them
	inline std::set<std::wstring> find_reports(const std::filesystem::path& root) {
		std::set<std::wstring> found;
		for (const wchar_t* folder : { L"ReportQueue", L"ReportArchive" }) {
			WIN32_FIND_DATAW data{};
			const auto search = FindFirstFileW((root / folder / L"*").c_str(), &data);
			if (search == INVALID_HANDLE_VALUE)
				throw std::runtime_error("watch incomplete, cannot list the error reports of windows in " + (root / folder).string() + ", error " + std::to_string(GetLastError()));
			do {
				for (const wchar_t* name : { L"Critical_DWM", L"Kernel_141", L"Kernel_1a8", L"Kernel_1b8" })
					if (!_wcsnicmp(data.cFileName, name, wcslen(name)))
						found.insert(data.cFileName);
			} while (FindNextFileW(search, &data));
			FindClose(search);
		}
		return found;
	}

	// names, so that a report which moves to the archive or an old one that goes makes no difference
	inline std::wstring new_report(const std::set<std::wstring>& before, const std::set<std::wstring>& now) {
		for (const auto& each : now)
			if (!before.count(each))
				return each;
		return {};
	}

	// what a case that did not pass says about the desktop or the card. then nothing else may be started.
	// injected: the case fakes some of it, and says so
	inline const char* trouble(std::string log, bool injected = false) {
		std::transform(log.begin(), log.end(), log.begin(), [](unsigned char c) { return char(std::tolower(c)); });
		const auto contains = [&](const char* text) { return log.find(text) != std::string::npos; };
		if (contains("refused the graphics card"))
			return "a test asked for the graphics card";
		bool faked = false; // "injected=0" is the word of a healthy one
		for (auto at = log.find("inject"); injected && at != std::string::npos; at = log.find("inject", at + 1))
			faked = faked || (log.compare(at, 10, "injected=0") && log.compare(at, 12, "injections=0"));
		faked = faked || (injected && contains("synthetic"));
		if (!faked)
			for (const char* code : { "0x887a0005", "0x887a0006", "0x887a0007", "0x887a0020", // removed, hung, reset, driver error
				"-2005270523", "-2005270522", "-2005270521", "-2005270496", "2289696773", "2289696774", "2289696775", "2289696800" })
				if (contains(code))
					return "a device was removed";
		for (size_t start = 0; start < log.size();) {
			const auto end = (std::min)(log.find('\n', start), log.size());
			auto line = log.substr(start, end - start);
			start = end + 1;
			const auto has = [&](const char* text) { return line.find(text) != std::string::npos; };
			const bool failure = !faked && line.rfind("fail ", 0) == 0;
			if (line.rfind("fail ", 0) == 0)
				line.erase(0, line.find(": ")); // the name of a case says nothing
			if (failure && has("is_device_lost"))
				return "a device was lost";
			const auto present = line.find("present");
			if (present == std::string::npos)
				continue;
			// its status comes behind it, or in front as in "hresult 0x...: present"
			auto status = line.find("0x", present);
			if (status == std::string::npos)
				status = line.find("hresult 0x") == std::string::npos ? std::string::npos : line.find("0x");
			const auto value = status == std::string::npos ? 0 : std::strtoul(line.c_str() + status, nullptr, 16);
			// the harnesses print every status. on a private desktop it is always "occluded"
			if ((value && !(injected && value == 0x087a0001)) || failure || has("hresult: -"))
				return "Present failed";
		}
		return nullptr;
	}

	enum class outcome { passed, failed, skipped, crashed, hung, refused };
	inline constexpr const char* outcome_words[] = { "PASS", "FAIL", "SKIP", "CRASH", "HANG", "REFUSED" };

	struct s_ending {
		outcome m_outcome = outcome::passed;
		int m_exit = 0; // what a runner of this one case returns
		std::string m_reason;
	};

	// a crash can also exit with 1 or 3, only the matching line of the runner proves a result
	inline s_ending judge(const std::string& test, const std::string& log, DWORD code, bool timeout, DWORD limit) {
		constexpr size_t log_limit = 8192;
		constexpr std::string_view isolated_line = "ISOLATED\n";
		const bool isolated = log.find(isolated_line) != std::string::npos;
		if (timeout)
			return { outcome::hung, exit_failed, "exception: owned child failed to exit within " + std::to_string(limit) + " seconds" };
		if (code == exit_refused) {
			const auto line = log.find("REFUSED ");
			return { outcome::refused, exit_refused, line == std::string::npos ? "" : log.substr(line, log.find('\n', line) - line) };
		}
		const auto marker = (code == exit_skipped ? "SKIP " : code ? "FAIL " : "PASS ") + test + (code ? ": " : "\n");
		const auto result = code <= exit_skipped && code != exit_invalid ? log.find(marker) : std::string::npos;
		if (result == std::string::npos) {
			// a watchdog of the fixtures ends the process with 1 and says why
			const bool stopped = !isolated && code == exit_failed && log.find("FAIL ") != std::string::npos;
			return { stopped ? outcome::failed : outcome::crashed, isolated ? int(exit_failed) : code ? int(code) : int(exit_failed),
				"exception: missing isolated result, exit " + std::to_string(code) };
		}
		if (code) {
			const auto reason = result + marker.size();
			return { code == exit_skipped ? outcome::skipped : outcome::failed, int(code), log.substr(reason, log.find('\n', reason) - reason) };
		}
		// an owned worker leaves nothing of the library's errors unnoticed. a longer log might have lost one
		if (isolated && log.size() > log_limit + isolated_line.size())
			return { outcome::failed, exit_failed, "exception: owned child log exceeded 8 KiB" };
		if (isolated && log.find("[flashgui]") != std::string::npos)
			return { outcome::failed, exit_failed, "an error of the library in the log" };
		return {};
	}

	struct s_batch_case {
		std::string m_names; // several, with spaces between, share a process
		needs m_needs = needs::window;
	};

	struct s_batch_options {
		std::wstring m_worker;   // another program that takes --case. empty: this one
		std::wstring m_out;      // the logs. empty: a single case, its log is printed
		std::string m_hooks;     // tests of the batch itself, with children that need nothing: own mutex, watches NAME.exe and NAME_reports
		DWORD m_pause = shortest_pause;
		DWORD m_limit = 65;      // seconds for each child, a little more than c_gpu_watchdog
		DWORD m_total = 1800;    // seconds for all
		DWORD m_wait = 600;      // seconds for another batch to end
		size_t m_max = SIZE_MAX;
		size_t m_count = 0;      // with m_served, for the progress file
		bool m_dry = false;      // children get no window and no device, and end when they ask for one
		bool m_served = false;   // cases come from the standard input, one per line. the next line is read after the result was printed
		bool m_injected = false; // the worker fakes lost devices, so its log says nothing about real ones
	};

	class c_batch {
	public:
		c_batch(s_batch_options options, std::vector<s_batch_case> cases) : m_options(std::move(options)), m_cases(std::move(cases)) {}

		int run() {
			if (const auto wrong = invalid()) {
				std::fprintf(stderr, "%s\n", wrong);
				return exit_invalid;
			}
			const auto folder = program().parent_path();
			const bool single = m_options.m_out.empty();
			const std::filesystem::path out = single ? folder : std::filesystem::path(m_options.m_out);
			if (!single)
				std::filesystem::create_directories(out);

			const auto name = L"Global\\flashgui_desktop_tests" + std::wstring(m_options.m_hooks.begin(), m_options.m_hooks.end());
			owned_handle mutex(CreateMutexW(nullptr, FALSE, name.c_str()), CloseHandle);
			if (!mutex)
				return stopped("cannot use the mutex of the desktop tests, error " + std::to_string(GetLastError()));
			auto turn = WaitForSingleObject(mutex.get(), 0);
			if (turn == WAIT_TIMEOUT) {
				std::printf("another run of desktop tests is active on this pc. waiting up to %lu s for its end\n", m_options.m_wait);
				std::fflush(stdout);
				turn = WaitForSingleObject(mutex.get(), m_options.m_wait * 1000);
			}
			if (turn == WAIT_TIMEOUT)
				return stopped("not started, another run of desktop tests is still active");
			if (turn != WAIT_OBJECT_0 && turn != WAIT_ABANDONED)
				return stopped("cannot wait for the mutex of the desktop tests");

			int code = exit_stopped;
			try {
				code = locked(out, single, turn == WAIT_ABANDONED);
			} catch (const std::exception& error) {
				code = stopped(error.what());
				try {
					if (m_progress)
						note("stopped, " + std::string(error.what()));
				} catch (const std::exception&) {
					// the file itself can be the reason
				}
			}
			m_desktop.reset();
			ReleaseMutex(mutex.get());
			return code;
		}

	private:
		struct s_ended {
			DWORD m_code = 0;
			bool m_timeout = false;
			bool m_orphaned = false;
			std::string m_disturbed; // ended by the parent, which saw this
			ULONGLONG m_ms = 0;
		};

		static std::filesystem::path program() {
			std::wstring path(32768, L'\0');
			path.resize(GetModuleFileNameW(nullptr, path.data(), DWORD(path.size())));
			return path;
		}

		const char* invalid() const {
			if (m_options.m_pause < shortest_pause || m_options.m_pause > 600'000)
				return "the pause between two children is at least 250 ms";
			if (!m_options.m_limit || !m_options.m_total || !m_options.m_max || m_options.m_limit > 3600 || m_options.m_total > 28'800 || m_options.m_wait > 28'800)
				return "impossible limit";
			if (!m_options.m_served && m_cases.empty())
				return "no cases";
			if (!m_options.m_hooks.empty() && (m_options.m_served || std::any_of(m_cases.begin(), m_cases.end(), [](const s_batch_case& each) {
				return each.m_needs != needs::nothing;
			})))
				return "--hooks is only for children that need nothing";
			return nullptr;
		}

		int locked(const std::filesystem::path& out, bool single, bool abandoned) {
			const auto progress = out / (single ? "desktop_runs.txt" : "progress.txt");
			if (!single && std::filesystem::exists(progress))
				return stopped("the folder has the progress of another run, use a new one");
			if (single && too_many(read(progress), now() / one_second))
				return stopped("30 single cases in ten minutes. put the names into a file and use --batch FILE, that needs one desktop for all");
			m_progress = owned_handle(CreateFileW(progress.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_FLAG_WRITE_THROUGH, nullptr), CloseHandle);
			if (m_progress.get() == INVALID_HANDLE_VALUE) {
				m_progress.release();
				return stopped("cannot write the progress file");
			}

			const std::wstring hooks(m_options.m_hooks.begin(), m_options.m_hooks.end());
			m_watched = hooks.empty() ? L"dwm.exe" : hooks + L".exe";
			wchar_t data[MAX_PATH]{};
			GetEnvironmentVariableW(L"ProgramData", data, MAX_PATH);
			m_report_folder = hooks.empty() ? std::filesystem::path(data) / L"Microsoft/Windows/WER" : program().parent_path() / (hooks + L"_reports");
			m_reports = find_reports(m_report_folder);
			const auto before = m_dwm = find_process(m_watched);
			const auto worker = m_options.m_worker.empty() ? program() : std::filesystem::path(m_options.m_worker);
			const auto count = (std::min)(m_options.m_served ? m_options.m_count : m_cases.size(), m_options.m_max);
			note((single ? "start single t=" : "start batch t=") + std::to_string(now() / one_second) + " pid=" + std::to_string(GetCurrentProcessId()) + " worker=" +
				worker.filename().string() + " cases=" + std::to_string(count) + " pause=" + std::to_string(m_options.m_pause) + " ms dwm=" + describe(before) + " reports=" + std::to_string(m_reports.size()));
			if (abandoned) {
				note("the run before this one was ended without its own end");
				std::printf("the run before this one ended without its own end, its children are gone\n");
			}
			if (!before.m_id)
				return stopped("no dwm.exe in this session");
			if (m_options.m_hooks.empty() && restarted_lately(before, find_process(L"winlogon.exe"), now()))
				return stopped("dwm.exe was started again a moment ago, " + describe(before) + ". wait ten minutes and tell the owner");

			const auto start = GetTickCount64();
			size_t done = 0;
			s_batch_case next;
			std::string reason;
			while (reason.empty() && take(done, next)) {
				if (done >= m_options.m_max) {
					reason = "limit of " + std::to_string(m_options.m_max) + " cases";
					break;
				}
				const auto used = (GetTickCount64() - start) / 1000;
				if (used >= m_options.m_total) {
					reason = "time limit of " + std::to_string(m_options.m_total) + " s for the whole run";
					break;
				}
				const auto label = next.m_names.find(' ') == std::string::npos ? next.m_names : "several_" + std::to_string(done + 1);
				const auto place = std::to_string(++done) + "/" + std::to_string(count) + " " + next.m_names;
				// on the disk before the child exists, so that a crash of the pc can be matched with a case
				note("case " + place);
				const auto path = out / (single ? "desktop_case.log" : label + ".log");
				const auto limit = (std::min<ULONGLONG>)(m_options.m_limit, m_options.m_total - used);
				const auto ended = launch(worker, next, path, DWORD(limit));
				const auto log = read(path);
				if (!ended.m_disturbed.empty()) {
					// ended by us, which says nothing about the case
					--done;
					reason = ended.m_disturbed + ". while " + next.m_names + " ran, it was ended";
					break;
				}
				note("done " + place + " exit=" + (ended.m_timeout ? "timeout" : std::to_string(ended.m_code)) + " ms=" + std::to_string(ended.m_ms));
				const bool bad = report(next.m_names, log, ended, DWORD(limit), single);
				// after the last one as well, or the next launcher would follow at once
				Sleep(m_options.m_pause);
				reason = disturbed();
				if (const auto found = reason.empty() && bad ? trouble(log, m_options.m_injected) : nullptr)
					reason = found;
				else if (reason.empty() && ended.m_orphaned)
					reason = "the launcher is gone";
				if (!reason.empty())
					reason += ". after " + next.m_names;
			}
			m_not_run = m_options.m_served ? 0 : m_cases.size() - done;
			return finish(reason, single);
		}

		std::string disturbed() const {
			if (const auto now = find_process(m_watched); now != m_dwm)
				return "dwm.exe was " + describe(m_dwm) + " and is " + describe(now);
			if (const auto name = new_report(m_reports, find_reports(m_report_folder)); !name.empty())
				return "windows reports a new error of the desktop or the card, " + std::filesystem::path(name).string();
			return {};
		}

		int finish(const std::string& reason, bool single) {
			char line[160];
			sprintf_s(line, "Total: %u, passed: %u, failed: %u, skipped: %u, crashed: %u, hung: %u, refused: %u, not run: %zu", m_total, m_counts[0], m_counts[1],
				m_counts[2], m_counts[3], m_counts[4], m_counts[5], m_not_run);
			if (!single && m_options.m_worker.empty())
				std::puts(line);
			note(reason.empty() ? "end " + (m_options.m_worker.empty() ? std::string(line) : "of the list") : "stopped, " + reason);
			if (!reason.empty())
				return stopped(reason);
			return m_code;
		}

		static int stopped(const std::string& reason) {
			std::printf("STOPPED %s\n", reason.c_str());
			std::fflush(stdout);
			return exit_stopped;
		}

		bool take(size_t done, s_batch_case& next) {
			if (!m_options.m_served) {
				if (done == m_cases.size())
					return false;
				next = m_cases[done];
				return true;
			}
			const auto source = GetStdHandle(STD_INPUT_HANDLE);
			std::string line;
			char c = 0;
			for (DWORD count = 0; ReadFile(source, &c, 1, &count, nullptr) && count && c != '\n';)
				if (c != '\r')
					line += c;
			if (line.empty())
				return false;
			next = parse(line, needs::window);
			return true;
		}

		static std::string read(const std::filesystem::path& path) {
			std::string out;
			FILE* file = nullptr;
			if (_wfopen_s(&file, path.c_str(), L"rb") || !file)
				return out;
			char data[4096];
			while (const auto count = std::fread(data, 1, sizeof(data), file))
				out.append(data, count);
			std::fclose(file);
			out.erase(std::remove(out.begin(), out.end(), '\r'), out.end());
			return out;
		}

		void note(const std::string& text) const {
			const auto line = clock_text(now()) + " " + text + "\r\n";
			DWORD written = 0;
			if (!WriteFile(m_progress.get(), line.data(), DWORD(line.size()), &written, nullptr) || written != line.size() || !FlushFileBuffers(m_progress.get()))
				throw std::runtime_error("cannot write the progress file");
		}

		// created for the first case that wants it. it goes with the last handle, so nothing is left when this process is killed
		void create_desktop() {
			if (m_desktop)
				return;
			m_desktop_name = owned_prefix + std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(GetTickCount64());
			m_desktop.reset(CreateDesktopW(m_desktop_name.c_str(), nullptr, nullptr, 0,
				DESKTOP_CREATEWINDOW | DESKTOP_READOBJECTS | DESKTOP_WRITEOBJECTS | DESKTOP_HOOKCONTROL, nullptr));
			if (!m_desktop)
				throw std::runtime_error("no private desktop, error " + std::to_string(GetLastError()));
		}

		// never inherit the console input or unrelated handles
		s_ended launch(const std::filesystem::path& worker, const s_batch_case& each, const std::filesystem::path& log, DWORD limit) {
			const auto require = [](bool passed, const char* what) {
				if (!passed)
					throw std::runtime_error(std::string("cannot start a child: ") + what + ", error " + std::to_string(GetLastError()));
			};
			SECURITY_ATTRIBUTES security{ sizeof(security), nullptr, TRUE };
			const auto open = [&](const wchar_t* path, DWORD access, DWORD mode) {
				const auto file = CreateFileW(path, access, FILE_SHARE_READ | FILE_SHARE_WRITE, &security, mode, 0, nullptr);
				require(file != INVALID_HANDLE_VALUE, "its files");
				return owned_handle(file, CloseHandle);
			};
			const auto nothing = open(L"NUL", GENERIC_READ, OPEN_EXISTING);
			const auto output = open(log.c_str(), GENERIC_WRITE, CREATE_ALWAYS);

			owned_handle job(CreateJobObjectW(nullptr, nullptr), CloseHandle);
			JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
			limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
			require(job && SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &limits, sizeof(limits)), "its job");

			HANDLE handles[] = { nothing.get(), output.get() };
			HANDLE jobs[] = { job.get() };
			SIZE_T size = 0;
			InitializeProcThreadAttributeList(nullptr, 2, 0, &size);
			std::vector<BYTE> storage(size);
			const auto list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
			require(InitializeProcThreadAttributeList(list, 2, 0, &size), "attributes");
			using list_ptr = std::unique_ptr<std::remove_pointer_t<LPPROC_THREAD_ATTRIBUTE_LIST>, decltype(&DeleteProcThreadAttributeList)>;
			const list_ptr attributes(list, DeleteProcThreadAttributeList);
			require(UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles, sizeof(handles), nullptr, nullptr) &&
				UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST, jobs, sizeof(jobs), nullptr, nullptr), "attributes");

			STARTUPINFOEXW startup{};
			startup.lpAttributeList = list;
			auto& info = startup.StartupInfo;
			info.cb = sizeof(startup);
			info.dwFlags = STARTF_USESTDHANDLES | STARTF_FORCEOFFFEEDBACK;
			info.hStdInput = nothing.get();
			info.hStdOutput = info.hStdError = output.get();
			std::wstring first = m_options.m_dry ? dry_prefix : bare_prefix;
			if (!m_options.m_dry && (each.m_needs == needs::window || each.m_needs == needs::messages)) {
				create_desktop();
				info.lpDesktop = m_desktop_name.data();
				first = m_desktop_name;
			}
			if (!m_options.m_dry && each.m_needs == needs::shown)
				first = shown_prefix;
			const bool several = each.m_names.find(' ') != std::string::npos;
			auto command = first + (several ? L" --several " : L" --case ") + std::wstring(each.m_names.begin(), each.m_names.end());
			PROCESS_INFORMATION child{};
			const auto start = GetTickCount64();
			require(CreateProcessW(worker.c_str(), command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr,
				nullptr, &info, &child), "the process");
			CloseHandle(child.hThread);
			const owned_handle process(child.hProcess, CloseHandle);

			s_ended ended;
			auto looked = start;
			while (WaitForSingleObject(process.get(), 20) == WAIT_TIMEOUT) {
				LARGE_INTEGER bytes{};
				const bool flooded = GetFileSizeEx(output.get(), &bytes) && bytes.QuadPart > 64 * 1024 * 1024;
				ended.m_orphaned = m_options.m_served && !PeekNamedPipe(GetStdHandle(STD_INPUT_HANDLE), nullptr, 0, nullptr, nullptr, nullptr) &&
					GetLastError() == ERROR_BROKEN_PIPE;
				ended.m_timeout = flooded || GetTickCount64() - start >= limit * 1000ull;
				if (const auto now = GetTickCount64(); now - looked >= 1000) {
					looked = now;
					ended.m_disturbed = disturbed();
				}
				if (!ended.m_timeout && !ended.m_orphaned && ended.m_disturbed.empty())
					continue;
				TerminateJobObject(job.get(), 1);
				if (WaitForSingleObject(process.get(), 10000) != WAIT_OBJECT_0)
					throw std::runtime_error((ended.m_disturbed.empty() ? "" : ended.m_disturbed + ". ") + each.m_names + " does not end within 10 s after it was ended");
				break;
			}
			ended.m_ms = GetTickCount64() - start;
			require(GetExitCodeProcess(process.get(), &ended.m_code), "exit code");
			return ended; // closing the job ends what the child has started
		}

		// true if the log should be searched for trouble
		bool report(const std::string& names, const std::string& log, const s_ended& ended, DWORD limit, bool single) {
			if (!m_options.m_worker.empty()) {
				std::printf("RESULT %s %s %llu\n", names.c_str(), ended.m_timeout ? "timeout" : std::to_string(ended.m_code).c_str(), ended.m_ms);
				std::fflush(stdout);
				return ended.m_timeout || (ended.m_code != exit_passed && ended.m_code != exit_skipped && ended.m_code != 42); // 42: a finding of a guard
			}
			if (single)
				std::fwrite(log.data(), 1, log.size(), stdout);
			if (names.find(' ') != std::string::npos)
				return report_several(names, log, ended, limit);
			const auto ending = judge(names, log, ended.m_code, ended.m_timeout, limit);
			++m_total;
			++m_counts[size_t(ending.m_outcome)];
			const auto word = outcome_words[size_t(ending.m_outcome)];
			if (!single)
				std::printf("%s %s%s%s (%llu ms)\n", word, names.c_str(), ending.m_reason.empty() ? "" : ": ", ending.m_reason.c_str(), ended.m_ms);
			else if (ending.m_exit != int(ended.m_code) || ended.m_timeout || ending.m_outcome == outcome::crashed)
				std::printf("FAIL %s: %s\n", names.c_str(), ending.m_reason.c_str());
			std::fflush(stdout);
			add(single ? ending.m_exit : ending.m_outcome == outcome::skipped ? int(exit_skipped) : ending.m_outcome == outcome::passed ? int(exit_passed) : int(exit_failed));
			return ending.m_outcome != outcome::passed && ending.m_outcome != outcome::skipped;
		}

		bool report_several(const std::string& names, const std::string& log, const s_ended& ended, DWORD limit) {
			unsigned count = 0, passed = 0, failed = 0, skipped = 0;
			const auto total = log.rfind("\nTotal: ");
			const auto wanted = unsigned(std::count(names.begin(), names.end(), ' ')) + 1;
			const bool complete = !ended.m_timeout && total != std::string::npos &&
				sscanf_s(log.c_str() + total, "\nTotal: %u, passed: %u, failed: %u, skipped: %u", &count, &passed, &failed, &skipped) == 4 && count == wanted &&
				ended.m_code == DWORD(failed ? exit_failed : skipped ? exit_skipped : exit_passed); // it can crash behind its last line
			for (size_t start = 0; start < log.size(); start = log.find('\n', start) + 1) {
				const auto line = log.substr(start, log.find('\n', start) - start);
				if (line.rfind("PASS ", 0) == 0 || line.rfind("FAIL ", 0) == 0 || line.rfind("SKIP ", 0) == 0 || line.rfind("REFUSED ", 0) == 0)
					std::printf("%s\n", line.c_str());
				if (log.find('\n', start) == std::string::npos)
					break;
			}
			m_total += wanted;
			if (complete) {
				m_counts[0] += passed;
				m_counts[1] += failed;
				m_counts[2] += skipped;
				add(failed ? int(exit_failed) : skipped ? int(exit_skipped) : int(exit_passed));
			} else {
				// nobody knows how far it came, so all of them count
				m_counts[ended.m_timeout ? 4 : 3] += wanted;
				add(exit_failed);
				if (ended.m_timeout)
					std::printf("HANG one of %u cases in one process, not ended within %lu s. run them alone\n", wanted, limit);
				else
					std::printf("CRASH one of %u cases in one process, exit %lu. run them alone\n", wanted, ended.m_code);
			}
			std::fflush(stdout);
			return !complete || failed;
		}

		void add(int code) {
			if (code == exit_skipped && m_code == exit_passed)
				m_code = code;
			else if (code != exit_passed && code != exit_skipped)
				m_code = code;
		}

	public:
		// loops of single cases are how the desktops became hundreds
		static bool too_many(const std::string& text, ULONGLONG seconds) {
			constexpr std::string_view mark = "start single t=";
			size_t recent = 0;
			for (auto at = text.find(mark); at != std::string::npos; at = text.find(mark, at + 1))
				recent += std::strtoull(text.c_str() + at + mark.size(), nullptr, 10) + 600 > seconds;
			return recent >= 30;
		}

		// NAME... [nothing|messages|device|window]
		static s_batch_case parse(const std::string& line, needs otherwise) {
			s_batch_case out{ {}, otherwise };
			for (size_t start = 0; start < line.size();) {
				const auto end = (std::min)(line.find_first_of(" \t", start), line.size());
				const auto word = line.substr(start, end - start);
				start = end + 1;
				if (word.empty())
					continue;
				if (word == "nothing")
					out.m_needs = needs::nothing;
				else if (word == "messages")
					out.m_needs = needs::messages;
				else if (word == "device")
					out.m_needs = needs::device;
				else if (word == "window")
					out.m_needs = needs::window;
				else if (word.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_") != std::string::npos)
					throw std::runtime_error("not the name of a case: " + word);
				else
					out.m_names += (out.m_names.empty() ? "" : " ") + word;
			}
			return out;
		}

	private:
		s_batch_options m_options;
		std::vector<s_batch_case> m_cases;
		owned_handle m_progress{ nullptr, CloseHandle };
		std::unique_ptr<std::remove_pointer_t<HDESK>, decltype(&CloseDesktop)> m_desktop{ nullptr, CloseDesktop };
		std::wstring m_desktop_name;
		std::wstring m_watched;
		s_process_start m_dwm;
		std::filesystem::path m_report_folder;
		std::set<std::wstring> m_reports;
		unsigned m_counts[6]{};
		unsigned m_total = 0;
		size_t m_not_run = 0;
		int m_code = exit_passed;
	};
}
