#pragma once
#include "test.h"
#include <Windows.h>
#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <wrl/client.h>
#include <algorithm>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

namespace fgui::tests {
	using owned_handle = std::unique_ptr<void, decltype(&CloseHandle)>;

	inline void check_desktop(HDESK desktop, std::wstring_view expected) {
		wchar_t actual[128]{};
		BOOL active = TRUE;
		FGUI_CHECK(desktop && GetUserObjectInformationW(desktop, UOI_NAME, actual, sizeof(actual), nullptr));
		FGUI_CHECK(expected == actual);
		FGUI_CHECK(GetUserObjectInformationW(desktop, UOI_IO, &active, sizeof(active), nullptr) && !active);
	}

	// never inherit the runner's desktop, console input or unrelated handles
	inline owned_handle launch_owned(std::wstring& desktop, const std::string& test, HANDLE output) {
		SECURITY_ATTRIBUTES security{ sizeof(security), nullptr, TRUE };
		const auto nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &security,
			OPEN_EXISTING, 0, nullptr);
		FGUI_CHECK(nul != INVALID_HANDLE_VALUE);
		owned_handle standard_input(nul, CloseHandle);
		HANDLE handles[] = { standard_input.get(), output };
		SIZE_T size = 0;
		InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
		FGUI_CHECK(size && GetLastError() == ERROR_INSUFFICIENT_BUFFER);
		std::vector<BYTE> storage(size);
		auto list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
		FGUI_CHECK(InitializeProcThreadAttributeList(list, 1, 0, &size));
		using list_ptr = std::unique_ptr<std::remove_pointer_t<decltype(list)>, decltype(&DeleteProcThreadAttributeList)>;
		list_ptr attributes(list, DeleteProcThreadAttributeList);
		FGUI_CHECK(UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles, sizeof(handles), nullptr, nullptr));

		STARTUPINFOEXW startup{};
		startup.lpAttributeList = list;
		auto& info = startup.StartupInfo;
		info.cb = sizeof(startup);
		info.lpDesktop = desktop.data();
		info.dwFlags = STARTF_USESTDHANDLES | STARTF_FORCEOFFFEEDBACK;
		info.hStdInput = standard_input.get();
		info.hStdOutput = info.hStdError = output;
		std::wstring path(32768, L'\0');
		const auto length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
		FGUI_CHECK(length && length < path.size());
		path.resize(length);
		// explicit executable path, unique desktop name as argv[0] for the child guard
		auto command = desktop + L" --case " + std::wstring(test.begin(), test.end());
		PROCESS_INFORMATION child{};
		FGUI_CHECK(CreateProcessW(path.c_str(), command.data(), nullptr, nullptr, TRUE,
			CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr, &info, &child));
		CloseHandle(child.hThread);
		return owned_handle(child.hProcess, CloseHandle);
	}

	inline void run_isolated(const std::string& test, std::wstring& name) {
		const auto original = GetThreadDesktop(GetCurrentThreadId());
		FGUI_CHECK(original);
		using desktop_ptr = std::unique_ptr<std::remove_pointer_t<HDESK>, decltype(&CloseDesktop)>;
		desktop_ptr desktop(CreateDesktopW(name.c_str(), nullptr, nullptr, 0,
			DESKTOP_CREATEWINDOW | DESKTOP_READOBJECTS | DESKTOP_WRITEOBJECTS, nullptr), CloseDesktop);
		if (!desktop) {
			const auto error = GetLastError();
			std::printf("CreateDesktopW error %lu\n", error);
			if (error == ERROR_ACCESS_DENIED || error == ERROR_NOT_ENOUGH_MEMORY || error == ERROR_NOT_ENOUGH_QUOTA)
				FGUI_SKIP("private desktop unavailable");
			FGUI_CHECK(desktop);
		}
		if (GetThreadDesktop(GetCurrentThreadId()) != original)
			FGUI_CHECK(SetThreadDesktop(original));
		check_desktop(desktop.get(), name);

		SECURITY_ATTRIBUTES security{ sizeof(security), nullptr, TRUE };
		HANDLE reader = nullptr, writer = nullptr;
		FGUI_CHECK(CreatePipe(&reader, &writer, &security, 0));
		owned_handle in(reader, CloseHandle), out(writer, CloseHandle);
		auto child = launch_owned(name, test, writer);
		out.reset();
		constexpr size_t log_limit = 8192;
		std::string log;
		bool truncated = false;
		const auto start = GetTickCount64();
		for (;;) {
			const auto status = WaitForSingleObject(child.get(), 20);
			// drain the last available bytes even on the poll that hits the deadline
			DWORD available = 0;
			if (!PeekNamedPipe(reader, nullptr, 0, nullptr, &available, nullptr))
				FGUI_CHECK(GetLastError() == ERROR_BROKEN_PIPE);
			while (available) {
				char data[1024];
				DWORD count = 0;
				FGUI_CHECK(ReadFile(reader, data, (std::min<DWORD>)(sizeof(data), available), &count, nullptr) && count);
				log.append(data, count);
				if (log.size() > log_limit) {
					log.erase(0, log.size() - log_limit);
					truncated = true;
				}
				available -= count;
			}
			if (status == WAIT_TIMEOUT && GetTickCount64() - start < 60000)
				continue;
			log.erase(std::remove(log.begin(), log.end(), '\r'), log.end());
			if (status == WAIT_OBJECT_0 && !truncated)
				break;

			// a truncated log might have dropped an earlier [flashgui] error
			const char* reason = status == WAIT_OBJECT_0 ? "owned child log exceeded 8 KiB" :
				status == WAIT_FAILED ? "owned child wait failed" : "owned child failed to exit within 60 seconds";
			std::fprintf(stderr, "%s: %s%s\n", test.c_str(), reason, truncated ? " (tail only)" : "");
			std::fwrite(log.data(), 1, log.size(), stderr);
			std::fputc('\n', stderr);
			std::fflush(stderr);
			if (status != WAIT_OBJECT_0) {
				FGUI_CHECK(TerminateProcess(child.get(), 1));
				FGUI_CHECK(WaitForSingleObject(child.get(), 5000) == WAIT_OBJECT_0);
			}
			throw std::runtime_error(reason);
		}
		DWORD exit_code = 0;
		FGUI_CHECK(GetExitCodeProcess(child.get(), &exit_code));
		FGUI_CHECK(CloseDesktop(desktop.get()));
		desktop.release();
		// a crash can also exit 3; only the matching runner result can authorize a skip
		const auto marker = (exit_code == 3 ? "SKIP " : exit_code ? "FAIL " : "PASS ") + test + (exit_code ? ": " : "\n");
		const auto result = log.find(marker);
		std::printf("%s", log.substr(0, result).c_str());
		if (result == std::string::npos)
			throw std::runtime_error("missing isolated result, exit " + std::to_string(exit_code));
		if (exit_code) {
			const auto reason = result + marker.size();
			const auto detail = log.substr(reason, log.find('\n', reason) - reason);
			if (exit_code == 3)
				FGUI_SKIP(detail);
			throw std::runtime_error(detail);
		}
		FGUI_CHECK(log.find("[flashgui]") == std::string::npos);
	}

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

	// a thread alone would share the input frame counter and process-wide D3D debug settings
	inline bool owned_worker(const std::string& test) {
		constexpr std::wstring_view prefix = L"flashgui_owned_";
		const std::wstring_view command = GetCommandLineW();
		if (command.substr(0, prefix.size()) == prefix) {
			// TerminateProcess cannot flush buffered worker diagnostics
			FGUI_CHECK(std::setvbuf(stdout, nullptr, _IONBF, 0) == 0);
			FGUI_CHECK(std::setvbuf(stderr, nullptr, _IONBF, 0) == 0);
			const auto name = command.substr(0, command.find(L' '));
			check_desktop(GetThreadDesktop(GetCurrentThreadId()), name);
			return true;
		}
		LARGE_INTEGER stamp{};
		FGUI_CHECK(QueryPerformanceCounter(&stamp));
		auto name = std::wstring(prefix) + std::to_wstring(GetCurrentProcessId()) + L"_" + std::to_wstring(stamp.QuadPart);
		run_isolated(test, name);
		return false;
	}
}
