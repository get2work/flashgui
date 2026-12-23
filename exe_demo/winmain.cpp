#include "pch.h"
#include <flashgui_dx11.h>
#ifdef _DEBUG
#include <d3d12.h>
#include <wrl/client.h>
#endif
#include <sstream>
#include <string_view>
#include "images/logo.h"

static void init_console() {
	// try to attach to a parent console. If none, create a new one.
	if (!AttachConsole(ATTACH_PARENT_PROCESS)) {
		AllocConsole();
	}

	SetConsoleOutputCP(CP_UTF8);

	// reopen C stdio to the console
	FILE* f_in = nullptr;
	FILE* f_out = nullptr;
	FILE* f_err = nullptr;

	freopen_s(&f_in, "CONIN$", "r", stdin);
	freopen_s(&f_out, "CONOUT$", "w", stdout);
	freopen_s(&f_err, "CONOUT$", "w", stderr);

	// make C stdio unbuffered for immediate prints
	setvbuf(stdout, nullptr, _IONBF, 0);
	setvbuf(stderr, nullptr, _IONBF, 0);

	// re-sync C++ iostreams with C stdio
	std::ios::sync_with_stdio(true);
	std::wcout.clear(); std::cout.clear(); std::wcerr.clear(); std::cerr.clear(); std::wcin.clear(); std::cin.clear();

	// replace with log manager
	std::cout << "[console] Initialized" << std::endl;
}

// text next to the box measure_text reports for it, the outline sits just outside the box
static void draw_measured_text(std::string_view text, fgui::vec2i pos, fgui::font_handle font, DirectX::XMFLOAT4 clr) {
	const fgui::vec2f measured = fgui::render->measure_text(text, font);
	const fgui::vec2i size(static_cast<int>(std::ceil(measured.x)), static_cast<int>(std::ceil(measured.y)));
	fgui::render->draw_quad_outline(pos - 1, size + 2, { 1.f, 0.3f, 0.3f, 0.8f });
	fgui::render->draw_text(text, pos, font, clr);
}

// the polled path, what a kernel key state reader or a game's input manager would push. GetAsyncKeyState stands in for one
static void poll_input(HWND hwnd) {
	// it sees the keys of every window
	if (GetForegroundWindow() != hwnd) {
		fgui::input.clear();
		return;
	}

	// the async key state layout: 2 bits per vk, the low one is down
	uint8_t bits[64] = {};
	for (int vk = 1; vk < 256; ++vk) {
		if (GetAsyncKeyState(vk) & 0x8000)
			bits[vk / 4] |= static_cast<uint8_t>(1 << (vk % 4 * 2));
	}
	fgui::input.set_keys_from_bits(bits);

	// the buttons are in the same block
	const int buttons[5] = { VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2 };
	for (int i = 0; i < 5; ++i)
		fgui::input.set_mouse_button(i, (bits[buttons[i] / 4] >> (buttons[i] % 4 * 2)) & 1);

	POINT cursor;
	if (GetCursorPos(&cursor) && ScreenToClient(hwnd, &cursor))
		fgui::input.set_mouse_position(fgui::vec2i(static_cast<int>(cursor.x), static_cast<int>(cursor.y)));
}

static bool parse_options(const char* cmd_line, std::string& backend, bool& stats_mode) {
	std::istringstream args(cmd_line);
	std::string arg;
	while (args >> arg) {
		if (arg == "--stats" && !stats_mode)
			stats_mode = true;
		else if ((arg == "--dx11" || arg == "--dx12") && backend.empty())
			backend = arg;
		else
			return false;
	}
	return !stats_mode || !backend.empty();
}

static bool fix_card_size(HWND hwnd) {
	// resizing changes the scissors and can eliminate the clipped runs
	WINDOWINFO info{};
	info.cbSize = sizeof(info);
	if (!GetWindowInfo(hwnd, &info))
		return false;

	info.dwStyle &= ~(WS_THICKFRAME | WS_MAXIMIZEBOX);
	RECT rect = { 0, 0, 800, 600 };
	return AdjustWindowRectEx(&rect, info.dwStyle, FALSE, info.dwExStyle) &&
		SetWindowLongPtrW(hwnd, GWL_STYLE, info.dwStyle) &&
		SetWindowPos(hwnd, nullptr, 0, 0, rect.right - rect.left, rect.bottom - rect.top,
			SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

static void report_stats(bool dx11, const fgui::s_frame_stats& stats) {
	std::cout << "[stats] " << (dx11 ? "DX11" : "DX12") << " renderer_frame=" << stats.m_frame_id
		<< " recorded_instances=" << stats.m_instances << " indexed_draws=" << stats.m_draw_calls
		<< " issued_instances=" << stats.m_drawn_instances << " instance_upload_bytes=" << stats.m_upload_bytes
		<< " texture_binds=" << stats.m_texture_binds << " scissor_sets=" << stats.m_scissor_sets
		<< " pipeline_binds=" << stats.m_pipeline_binds << " dropped_instances=" << stats.m_dropped_instances << '\n';

	const std::wstring title = std::wstring(dx11 ? L"FlashGUI DX11" : L"FlashGUI DX12") + L" frame " + std::to_wstring(stats.m_frame_id) +
		L" rec " + std::to_wstring(stats.m_instances) + L" draws " + std::to_wstring(stats.m_draw_calls) +
		L" issued " + std::to_wstring(stats.m_drawn_instances) + L" upload " + std::to_wstring(stats.m_upload_bytes) +
		L" B tex " + std::to_wstring(stats.m_texture_binds) + L" scissor " + std::to_wstring(stats.m_scissor_sets) +
		L" pipe " + std::to_wstring(stats.m_pipeline_binds) + L" drop " + std::to_wstring(stats.m_dropped_instances);
	if (!SetWindowTextW(fgui::window->handle, title.c_str())) {
		const DWORD error = GetLastError();
		std::cerr << "[stats] Could not set window title: " << error << '\n';
	}
}

struct s_shown_status {
	fgui::context_state m_state = fgui::context_state::healthy;
	fgui::context_failure m_failure = fgui::context_failure::none;
	char m_title[512] = {}; // from before the stop
};

// after end_frame. a stopped context draws nothing, so the title and the console say why. false: it cannot come back
static bool keep_running(s_shown_status& shown) {
	const HWND hwnd = fgui::window->handle;

	// after a long wait for the gpu, standalone dx12 draws again only through this call
	if (fgui::try_recover()) {
		if (shown.m_state != fgui::context_state::healthy) {
			std::cout << "[context] healthy again\n";
			SetWindowTextA(hwnd, shown.m_title);
			shown = {};
		}
		return true;
	}

	const auto status = fgui::get_context_status();
	if (status.m_state != shown.m_state || status.m_failure != shown.m_failure) {
		if (shown.m_state == fgui::context_state::healthy)
			GetWindowTextA(hwnd, shown.m_title, static_cast<int>(std::size(shown.m_title)));
		shown.m_state = status.m_state;
		shown.m_failure = status.m_failure;

		// in the order of the enums
		const char* const states[] = { "inactive", "healthy", "recoverable", "recovering", "terminal" };
		const char* const failures[] = { "none", "recording_failed", "wait_setup_failed", "wait_timeout", "completion_unknown", "signal_failed",
			"recovery_exhausted", "counter_exhausted", "event_unknown", "device_unconfirmed", "device_lost" };
		const std::string text = std::string(states[static_cast<size_t>(status.m_state)]) + ", " + failures[static_cast<size_t>(status.m_failure)];
		std::cout << "[context] " << text << '\n';
		SetWindowTextA(hwnd, ("FlashGUI stopped: " + text).c_str());
	}
	if (status.m_state == fgui::context_state::terminal)
		return false;

	Sleep(10); // nothing is presented, so nothing else slows the loop down
	return true;
}

int __stdcall WinMain(_In_ HINSTANCE h_instance, _In_opt_ HINSTANCE, _In_ LPSTR cmd_line, _In_ int) {

	init_console();
	std::string backend;
	bool stats_mode = false;
	if (!parse_options(cmd_line, backend, stats_mode)) {
		std::cerr << "usage: exe_demo [(--dx11|--dx12) [--stats]]" << std::endl;
		return 1;
	}

	const bool dx11 = backend == "--dx11";
#ifdef _DEBUG
	if (!dx11) {
		Microsoft::WRL::ComPtr<ID3D12Debug> debug;
		if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug))))
			debug->EnableDebugLayer();
	}
#endif

	if (!(dx11 ? fgui::initialize_dx11() : fgui::initialize()))
		return 1;

	if (stats_mode && !fix_card_size(fgui::window->handle)) {
		const DWORD error = GetLastError();
		std::cerr << "[stats] Could not fix test card size: " << error << '\n';
		return 1;
	}

	// enumerate fonts

	auto families = fgui::render->get_font_families();

	std::wcout << L"System font families:\n";
	for (const auto& family : families) {
		std::wcout << L" - " << family << L"\n";
	}

	// initialize fonts
	auto verdanab20 = fgui::render->get_font(L"Verdana", 20, DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STYLE_NORMAL);
	printf("VerdanaBold20 font: %s\n", verdanab20 ? "loaded" : "failed to load");

	auto verdana15 = fgui::render->get_font(L"Verdana", 15);
	auto impact28 = fgui::render->get_font(L"Impact", 28, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL);
	printf("Impact font: %s\n", impact28 ? "loaded" : "failed to load");
	
	MSG msg{}; bool running = true;

	std::vector<uint8_t> test_pixels(64 * 64 * 4, 255); // solid white RGBA
	
	fgui::image_handle test_img = fgui::render->load_image(test_pixels.data(), 64, 64);
	fgui::image_handle logo_handle = fgui::render->load_image_from_memory(logo_png, logo_png_size);

	const DirectX::XMFLOAT4 white = { 1.f, 1.f, 1.f, 1.f };

	int wheel_total = 0; // scroll_delta only holds this frame's notches
	int clicks = 0, long_presses = 0;
	std::wstring typed;

	// F2 switches between the window's messages and a polled source
	bool polled = false;

	const fgui::s_input_state fixed_input{ { 400, 300 } };
	int submissions_left = 0;
	if (stats_mode) {
		fgui::render->set_frame_stats(true);
		submissions_left = 4;
		std::cout << "[stats] Static 800x600 card: FPS 0000 is a placeholder, pointer 400,300 and input labels are fixed.\n"
			"[stats] Fourth submitted frame only; binds include initial sets. Not GPU completion or a capture ID.\n";
	}

	s_shown_status shown;
	while (running) {
		while (PeekMessage(&msg, NULL, NULL, NULL, PM_REMOVE)) {
			if (msg.message == WM_QUIT) { running = false; break; }
			TranslateMessage(&msg);
			DispatchMessage(&msg);
		}

		if (!running || !fgui::is_window_alive() || fgui::is_device_lost()) break;

		if (polled)
			poll_input(fgui::window->handle);

		fgui::render->begin_frame();

		const fgui::s_input_state& in = stats_mode ? fixed_input : fgui::input.state();
		wheel_total += in.scroll_delta;
		clicks += in.mouse_clicked[0];
		long_presses += in.mouse_long_pressed[0];
		typed += in.text_input; // empty with the polled source, it has no text
		if (typed.size() > 30)
			typed.erase(0, typed.size() - 30);

		if (in.key_pressed[VK_F2]) {
			polled = !polled;
			fgui::window->set_window_input(!polled);
		}

		//background
		fgui::render->draw_quad({ 0, 0 }, fgui::window->get_size(), { 0.05f, 0.05f, 0.1f, 1.f });

		fgui::render->draw_text(stats_mode ? "flashgui test card   FPS: 0000" : "flashgui test card   FPS: " + std::to_string(fgui::render->get_fps()),
			{ 10, 8 }, verdanab20, { 0.f, 1.f, 1.f, 1.f });

		// lines in all 8 directions from each centre, 1px and 2px
		const fgui::vec2i dirs[8] = { { 1, 0 }, { 1, 1 }, { 0, 1 }, { -1, 1 }, { -1, 0 }, { -1, -1 }, { 0, -1 }, { 1, -1 } };
		for (const auto& d : dirs) {
			fgui::render->draw_line({ 60, 100 }, { 60 + d.x * 40, 100 + d.y * 40 }, white, 1.f);
			fgui::render->draw_line({ 160, 100 }, { 160 + d.x * 40, 100 + d.y * 40 }, { 1.f, 0.8f, 0.3f, 1.f }, 2.f);
		}

		// 1px and 2px quads, then outlines of 1px and 2px that have to stay inside their rect
		fgui::render->draw_quad({ 220, 60 }, { 60, 1 }, white);
		fgui::render->draw_quad({ 290, 60 }, { 60, 2 }, white);
		fgui::render->draw_quad({ 220, 70 }, { 1, 60 }, white);
		fgui::render->draw_quad({ 230, 70 }, { 50, 50 }, { 0.3f, 0.3f, 0.8f, 1.f });
		fgui::render->draw_quad_outline({ 230, 70 }, { 50, 50 }, white, 1.f);
		fgui::render->draw_quad({ 290, 70 }, { 50, 50 }, { 0.3f, 0.3f, 0.8f, 1.f });
		fgui::render->draw_quad_outline({ 290, 70 }, { 50, 50 }, white, 2.f);

		// rotated quad and outline
		fgui::render->draw_quad({ 365, 70 }, { 60, 36 }, { 0.3f, 0.9f, 0.5f, 1.f }, 0.4f);
		fgui::render->draw_quad_outline({ 445, 70 }, { 60, 36 }, { 0.3f, 0.9f, 0.5f, 1.f }, 2.f, -0.4f);

		// triangles, both windings, they must not be clipped by their box
		fgui::render->draw_triangle({ 530, 60 }, { 610, 60 }, { 570, 135 }, { 0.7f, 0.7f, 1.f, 1.f });
		fgui::render->draw_triangle({ 630, 135 }, { 690, 55 }, { 780, 120 }, { 1.f, 0.5f, 0.7f, 1.f });

		// circles: filled, 1px and 4px outlines, rotated ellipse
		fgui::render->draw_circle({ 20, 160 }, { 60, 60 }, { 1.f, 0.5f, 0.f, 1.f });
		fgui::render->draw_circle_outline({ 95, 160 }, { 60, 60 }, { 1.f, 0.7f, 0.7f, 1.f }, 0.f, 1.f);
		fgui::render->draw_circle_outline({ 170, 160 }, { 60, 60 }, { 1.f, 0.7f, 0.7f, 1.f }, 0.f, 4.f);
		fgui::render->draw_quad_outline({ 170, 160 }, { 60, 60 }, { 1.f, 1.f, 1.f, 0.3f });
		fgui::render->draw_circle({ 245, 170 }, { 80, 40 }, { 0.5f, 0.8f, 1.f, 1.f }, 0.5f);
		fgui::render->draw_circle_outline({ 335, 170 }, { 80, 40 }, { 0.5f, 0.8f, 1.f, 1.f }, -0.5f, 2.f);

		// images: the logo scaled down, a tinted white texture
		fgui::render->draw_image(logo_handle, { 430, 150 }, { 120, 120 });
		fgui::render->draw_image(test_img, { 560, 150 }, { 64, 64 }, { 1.f, 0.5f, 0.5f, 0.8f });

		// clipped panel: the circle, text and nested green quad stop at the panel edges
		fgui::render->draw_quad({ 570, 240 }, { 210, 120 }, { 0.2f, 0.2f, 0.3f, 1.f });
		fgui::render->push_clip_rect({ 570, 240 }, { 210, 120 });
		fgui::render->draw_circle({ 720, 300 }, { 120, 120 }, { 1.f, 0.5f, 0.f, 1.f });
		fgui::render->draw_text("clipped to the panel", { 580, 270 }, impact28, white);
		fgui::render->push_clip_rect({ 600, 320 }, { 300, 300 }); // nested, intersects to 600..780 x 320..360
		fgui::render->draw_quad({ 590, 310 }, { 300, 300 }, { 0.3f, 0.9f, 0.3f, 0.6f });
		fgui::render->pop_clip_rect();
		fgui::render->pop_clip_rect();

		// text inside the box measure_text reports: multi-line, latin-1 as utf-8 escapes (accented words, copyright, plus-minus,
		// sharp s, one half), a tab, and the euro sign and a cjk character, which are outside the atlas and fall back to '?'
		draw_measured_text("multi-line text, measured\n"
			"Latin-1: caf\xC3\xA9 na\xC3\xAFve \xC3\x85ngstr\xC3\xB6m \xC2\xA9 \xC2\xB1 \xC3\x9F \xC2\xBD\n"
			"\ttab, fallback: \xE2\x82\xAC \xE6\x97\xA5", { 20, 250 }, verdana15, white);
		draw_measured_text("Impact gyjpq \xC3\x80\xC3\x89", { 20, 330 }, impact28, { 1.f, 1.f, 0.f, 1.f });
		draw_measured_text("Mouse wheel: " + std::to_string(wheel_total), { 300, 330 }, impact28, white);

		fgui::render->draw_text("mouse pos: " + std::to_string(in.mouse_pos.x) + ", " + std::to_string(in.mouse_pos.y) +
			"   lmb: " + std::to_string(in.mouse_down[0]) +
			" rmb: " + std::to_string(in.mouse_down[1]) +
			" mmb: " + std::to_string(in.mouse_down[2]) +
			"   clicks: " + std::to_string(clicks) + " long presses: " + std::to_string(long_presses), { 20, 390 }, verdana15, { 1.f, 1.f, 0.f, 1.f });

		// ascii is enough for the demo
		std::string typed_text;
		for (wchar_t ch : typed)
			typed_text += ch < 0x80 ? static_cast<char>(ch) : '?';

		const char* input_label = stats_mode ? "input: fixed for capture (mouse and keyboard disabled)" :
			polled ? "input: polled GetAsyncKeyState -> set_keys_from_bits (F2: window messages)" : "input: window messages (F2: polled GetAsyncKeyState)";
		fgui::render->draw_text(input_label, { 20, 415 }, L"Verdana", 14, white);
		fgui::render->draw_text("typed: " + typed_text, { 20, 435 }, L"Verdana", 14, white);
		fgui::render->draw_text(stats_mode ? "FPS: fixed sample value, not a live rate" : "Hold INSERT to draw the logo at full size",
			{ 20, 455 }, L"Verdana", 14, white);

		// top right, clear of the input readout
		if (in.key_down[VK_INSERT]) {
			fgui::render->draw_image(logo_handle, { fgui::window->get_size().x - 266, 10 }, { 256, 256 });
		}

		fgui::render->end_frame();

		if (submissions_left) {
			fgui::s_frame_stats stats{};
			if (fgui::render->get_frame_stats(stats) && stats.m_submitted && --submissions_left == 0)
				report_stats(dx11, stats);
		}

		if (!keep_running(shown))
			break;
	}

	// a software adapter can still run what was queued, and the shutdown frees it. lowers the risk of a crash, proves nothing
	if (!dx11 && fgui::is_device_lost())
		Sleep(1000);

	return 0;
}
