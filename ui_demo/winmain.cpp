// the optional ui in a window of the library: window and frame loop. what is shown is in gallery.cpp and
// the page files
#include <flashgui_dx11.h>
#include <flashgui/ui.h>
#ifdef _DEBUG
#include <d3d12.h>
#include <wrl/client.h>
#endif

#include <chrono>
#include <exception>
#include <sstream>
#include <string>

#include "gallery.h"

using steady_clock = std::chrono::steady_clock;

static LPCWSTR cursor_id(fgui::ui_cursor cursor) {
	switch (cursor) {
	case fgui::ui_cursor::hand: return IDC_HAND;
	case fgui::ui_cursor::text: return IDC_IBEAM;
	case fgui::ui_cursor::resize: return IDC_SIZENWSE;
	default: return IDC_ARROW;
	}
}

// after end_frame. false: the graphics device does not come back
static bool keep_running(const std::string& title, bool& stopped) {
	if (fgui::try_recover()) {
		if (stopped)
			fgui::window->set_title(title);
		stopped = false;
		return true;
	}

	if (!stopped)
		fgui::window->set_title(title + " (stopped, waiting for the graphics card)");
	stopped = true;
	return fgui::get_context_status().m_state != fgui::context_state::terminal;
}

static float milliseconds(uint64_t nanoseconds) { return static_cast<float>(nanoseconds) / 1000000.f; }

// the generated source uses only ascii
static bool copy_style(std::string_view source) {
	const HWND owner = fgui::window->handle;
	if (!owner || source.empty())
		return false;

	const HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, (source.size() + 1) * sizeof(wchar_t));
	if (!memory)
		return false;
	if (auto* text = static_cast<wchar_t*>(GlobalLock(memory))) {
		for (const char ch : source)
			*text++ = ch;
		*text = 0;
		GlobalUnlock(memory);
		if (OpenClipboard(owner)) {
			const bool copied = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, memory);
			CloseClipboard();
			if (copied)
				return true; // the clipboard owns the memory
		}
	}
	GlobalFree(memory);
	return false;
}

// false: the graphics device is lost
static bool run(const char* backend, const std::string& title) {
	fgui::c_ui_context ui;
	s_gallery gallery;
	gallery.m_copy_style = copy_style;
	auto& info = gallery.m_frame;
	info.m_backend = backend;

	auto last_frame = steady_clock::now();
	bool stopped = false;
	for (;;) {
		MSG msg{};
		while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
			if (msg.message == WM_QUIT)
				return true;
			TranslateMessage(&msg);
			DispatchMessageW(&msg);
		}
		if (!fgui::is_window_alive())
			return true;
		if (fgui::is_device_lost())
			return false;

		const auto start = steady_clock::now();
		fgui::render->begin_frame();
		ui.begin_frame(*fgui::render, std::chrono::duration<float>(start - last_frame).count());
		draw_gallery(ui, gallery);
		ui.end_frame();
		last_frame = start;

		const auto& output = ui.output();
		fgui::window->set_cursor(cursor_id(output.m_cursor));

		// end_frame waits: for the frame limit, and with this until something changes
		if (gallery.m_settings.m_sleep)
			fgui::render->redraw_after(output.m_redraw_after);
		fgui::render->end_frame();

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

#ifdef _DEBUG
	if (!dx11) {
		Microsoft::WRL::ComPtr<ID3D12Debug> debug;
		if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug))))
			debug->EnableDebugLayer();
	}
#endif

	const std::string title = dx11 ? "FlashGUI ui_demo, DirectX 11" : "FlashGUI ui_demo, DirectX 12";
	fgui::s_window_desc desc;
	desc.m_title = title;
	desc.m_size = { 1160.f, 800.f };
	desc.m_min_size = { 580.f, 400.f }; // below that the pages have no room beside the navigation
	desc.m_center = true;
	desc.m_dpi = fgui::window_dpi::per_monitor; // otherwise windows stretches the picture on a scaled monitor
	if (!(dx11 ? fgui::initialize_dx11(desc) : fgui::initialize(desc)))
		return fail("The graphics device could not be created.");

	fgui::set_max_fps(frame_limit(s_settings_page{}));
	fgui::render->set_frame_stats(true); // for the settings page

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
