// the optional ui in a window of the library: window and frame loop. what is shown is in gallery.cpp and
// the page files, when a frame is drawn in pace.h
#include <flashgui_dx11.h>
#include <flashgui/ui.h>
#ifdef _DEBUG
#include <d3d12.h>
#include <wrl/client.h>
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <exception>
#include <sstream>
#include <string>

#include "gallery.h"
#include "pace.h"

// logical units, as far as the monitor has room for them
static void set_client_size(HWND hwnd, int width, int height) {
	const UINT dpi = GetDpiForWindow(hwnd);
	RECT rect = { 0, 0, MulDiv(width, static_cast<int>(dpi), 96), MulDiv(height, static_cast<int>(dpi), 96) };
	MONITORINFO monitor{};
	monitor.cbSize = sizeof(monitor);
	if (!AdjustWindowRectExForDpi(&rect, WS_OVERLAPPEDWINDOW, FALSE, 0, dpi) ||
		!GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitor))
		return;

	const RECT& area = monitor.rcWork;
	const int w = static_cast<int>((std::min)(rect.right - rect.left, area.right - area.left));
	const int h = static_cast<int>((std::min)(rect.bottom - rect.top, area.bottom - area.top));
	SetWindowPos(hwnd, nullptr, (area.left + area.right - w) / 2, (area.top + area.bottom - h) / 2, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
}

static LPCWSTR cursor_id(fgui::ui_cursor cursor) {
	switch (cursor) {
	case fgui::ui_cursor::hand: return IDC_HAND;
	case fgui::ui_cursor::text: return IDC_IBEAM;
	case fgui::ui_cursor::resize: return IDC_SIZENWSE;
	default: return IDC_ARROW;
	}
}

// after end_frame. false: the graphics device does not come back
static bool keep_running(const std::wstring& title, bool& stopped) {
	const HWND hwnd = fgui::window->handle;
	if (fgui::try_recover()) {
		if (stopped)
			SetWindowTextW(hwnd, title.c_str());
		stopped = false;
		return true;
	}

	if (!stopped)
		SetWindowTextW(hwnd, (title + L" (stopped, waiting for the graphics card)").c_str());
	stopped = true;
	Sleep(10); // nothing is presented, so nothing else slows the loop down
	return fgui::get_context_status().m_state != fgui::context_state::terminal;
}

// negative seconds: for as long as it takes. false if a message came first
static bool wait_for_messages(float seconds) {
	const DWORD timeout = seconds < 0.f ? INFINITE : static_cast<DWORD>(std::ceil(seconds * 1000.f));
	return MsgWaitForMultipleObjectsEx(0, nullptr, timeout, QS_ALLINPUT, MWMO_INPUTAVAILABLE) == WAIT_TIMEOUT;
}

static float milliseconds(uint64_t nanoseconds) { return static_cast<float>(nanoseconds) / 1000000.f; }

// false: the graphics device is lost
static bool run(const char* backend, const std::wstring& title) {
	fgui::c_ui_context ui;
	s_gallery gallery;
	auto& info = gallery.m_frame;
	info.m_backend = backend;

	c_pace pace;
	const c_frame_timer timer;
	auto last_frame = steady_clock::now();
	auto next_frame = last_frame;
	bool stopped = false;
	for (;;) {
		// before the messages, so that every frame shows the newest input
		timer.wait_until(next_frame);

		MSG msg{};
		while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
			if (msg.message == WM_QUIT)
				return true;
			TranslateMessage(&msg);
			DispatchMessageW(&msg);
			pace.wake();
		}
		if (!fgui::is_window_alive())
			return true;
		if (fgui::is_device_lost())
			return false;
		if (fgui::window->needs_resize()) // windows can deliver a new size without a message in the loop above
			pace.wake();

		const auto start = steady_clock::now();
		next_frame = start + least_frame_time;
		fgui::render->begin_frame();
		ui.begin_frame(*fgui::render, std::chrono::duration<float>(start - last_frame).count());
		draw_gallery(ui, gallery);
		ui.end_frame();
		fgui::render->end_frame();
		last_frame = start;

		const auto& output = ui.output();
		fgui::window->set_cursor(cursor_id(output.m_cursor));

		// shown in the next frame, smoothed to stay readable
		fgui::s_frame_stats stats{};
		if (fgui::render->get_frame_stats(stats) && stats.m_submitted) {
			const auto smooth = [](float& shown, float now) { shown += (now - shown) * 0.1f; };
			smooth(info.m_work_ms, milliseconds(stats.m_cpu_ns) - milliseconds(stats.m_gpu_wait_ns + stats.m_present_ns));
			smooth(info.m_ui_ms, milliseconds(stats.m_record_ns));
		}
		++info.m_count;

		if (!keep_running(title, stopped))
			return false;
		if (stopped) {
			pace.wake();
			continue;
		}

		const bool covered = stats.m_submitted && !stats.m_presented;
		const auto wait = pace.after_frame(output.m_redraw_after, gallery.m_settings.m_sleep, fgui::window->minimized(), covered);
		if (wait && !wait_for_messages(*wait))
			pace.wake();
	}
}

// nothing, or one of the two. false for anything else
static bool parse_options(const char* cmd_line, bool& dx11) {
	std::istringstream args(cmd_line);
	std::string arg, backend;
	while (args >> arg) {
		if (!backend.empty() || (arg != "--dx11" && arg != "--dx12"))
			return false;
		backend = arg;
	}
	dx11 = backend == "--dx11";
	return true;
}

static int fail(const std::string& text) {
	MessageBoxA(nullptr, text.c_str(), "FlashGUI ui_demo", MB_OK | MB_ICONERROR);
	return 1;
}

int __stdcall WinMain(_In_ HINSTANCE, _In_opt_ HINSTANCE, _In_ LPSTR cmd_line, _In_ int) {
	bool dx11 = false;
	if (!parse_options(cmd_line, dx11))
		return fail("usage: ui_demo [--dx11 | --dx12]");

	// before the first window. otherwise windows stretches the picture on a scaled monitor
	SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

#ifdef _DEBUG
	if (!dx11) {
		Microsoft::WRL::ComPtr<ID3D12Debug> debug;
		if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug))))
			debug->EnableDebugLayer();
	}
#endif

	if (!(dx11 ? fgui::initialize_dx11() : fgui::initialize()))
		return fail("The graphics device could not be created.");

	const std::wstring title = dx11 ? L"FlashGUI ui_demo, DirectX 11" : L"FlashGUI ui_demo, DirectX 12";
	SetWindowTextW(fgui::window->handle, title.c_str());
	set_client_size(fgui::window->handle, 1160, 800);
	fgui::render->use_window_dpi();
	fgui::render->set_frame_stats(true); // also tells whether a frame could be seen

	try {
		if (run(dx11 ? "DirectX 11" : "DirectX 12", title))
			return 0;
	} catch (const std::exception& error) {
		fgui::render->abandon_frame(); // it can still be open
		return fail(std::string("The demo had to stop: ") + error.what());
	}

	// what was queued before a device loss may still run on a software adapter, and the shutdown frees it
	if (!dx11)
		Sleep(1000);
	return fail("The graphics device was lost.");
}
