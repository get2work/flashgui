#include "pch.h"
#include "user_swapchain.h"

static constexpr const wchar_t* overlay_class_name = L"hosted_demo_overlay";

static LRESULT CALLBACK overlay_procedure(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
	if (msg == WM_DESTROY) {
		PostQuitMessage(0);
		return 0;
	}

	return DefWindowProcW(hwnd, msg, wparam, lparam);
}

// stands in for the window a user's own overlay method gives them: a click-through topmost popup over the work area, handed
// to flashgui as it is. WS_EX_NOREDIRECTIONBITMAP leaves no gdi surface under the composition visual
static HWND create_overlay_window(HINSTANCE instance) {
	WNDCLASSEXW wc{};
	wc.cbSize = sizeof(wc);
	wc.lpfnWndProc = overlay_procedure;
	wc.hInstance = instance;
	wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
	wc.lpszClassName = overlay_class_name;

	if (!RegisterClassExW(&wc))
		return nullptr;

	RECT work{};
	SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);

	HWND hwnd = CreateWindowExW(
		WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_NOREDIRECTIONBITMAP,
		overlay_class_name, L"hosted_demo", WS_POPUP,
		work.left, work.top, work.right - work.left, work.bottom - work.top,
		nullptr, nullptr, instance, nullptr);

	if (!hwnd)
		return nullptr;

	// a layered window stays invisible until it has attributes, full opacity leaves the alpha to the swapchain
	SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA);
	ShowWindow(hwnd, SW_SHOWNOACTIVATE);
	return hwnd;
}

// false once WM_QUIT arrived
static bool pump_messages() {
	MSG msg{};
	while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
		if (msg.message == WM_QUIT)
			return false;

		TranslateMessage(&msg);
		DispatchMessageW(&msg);
	}

	return true;
}

// the window never takes focus or clicks, so the keys and mouse are polled for the whole desktop
static void poll_input(HWND hwnd) {
	// the async key state layout: 2 bits per vk, the low one is down
	uint8_t bits[64] = {};
	for (int vk = 1; vk < 256; ++vk) {
		if (GetAsyncKeyState(vk) & 0x8000)
			bits[vk / 4] |= static_cast<uint8_t>(1 << (vk % 4 * 2));
	}
	fgui::input.set_keys_from_bits(bits);

	const int buttons[5] = { VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2 };
	for (int i = 0; i < 5; ++i)
		fgui::input.set_mouse_button(i, (bits[buttons[i] / 4] >> (buttons[i] % 4 * 2)) & 1);

	POINT cursor;
	if (GetCursorPos(&cursor) && ScreenToClient(hwnd, &cursor))
		fgui::input.set_mouse_position(fgui::vec2i(static_cast<int>(cursor.x), static_cast<int>(cursor.y)));
}

// outline on the client edge, crosshair at the centre, a 50% quad the desktop has to show through
static void draw_test_card(std::string_view mode, fgui::font_handle font) {
	const fgui::vec2i size = fgui::window->get_size();
	const fgui::vec2i centre(size.x / 2, size.y / 2);
	const DirectX::XMFLOAT4 white = { 1.f, 1.f, 1.f, 1.f };

	fgui::render->draw_quad_outline({ 0, 0 }, size, { 0.f, 1.f, 0.f, 1.f });

	fgui::render->draw_line({ centre.x - 30, centre.y }, { centre.x + 30, centre.y }, white);
	fgui::render->draw_line({ centre.x, centre.y - 30 }, { centre.x, centre.y + 30 }, white);

	fgui::render->draw_quad({ centre.x + 60, centre.y + 60 }, { 320, 160 }, { 0.2f, 0.5f, 1.f, 0.5f });
	fgui::render->draw_text("50% alpha", { centre.x + 70, centre.y + 70 }, font, white);

	fgui::render->draw_text(std::string(mode) + "   " + std::to_string(size.x) + "x" + std::to_string(size.y) +
		"   FPS: " + std::to_string(fgui::render->get_fps()), { 12, 10 }, font, { 0.f, 1.f, 1.f, 1.f });
	fgui::render->draw_text("END exits", { 12, 34 }, font, white);
}

static void shutdown_flashgui() {
	fgui::render->wait_for_gpu();
	fgui::render.reset();
	fgui::window.reset();
}

// way a: the library creates the device and a composition swapchain for the window
static int run_way_a(HWND hwnd) {
	if (!fgui::initialize(hwnd, 4, true))
		return 1;

	const fgui::font_handle font = fgui::render->get_font(L"Verdana", 16, DWRITE_FONT_WEIGHT_BOLD);

	bool running = true;
	while (running && pump_messages()) {
		poll_input(hwnd);

		fgui::render->begin_frame();
		running = !fgui::input.state().key_pressed[VK_END];
		draw_test_card("a: fgui::initialize(hwnd, 4, true)", font);
		fgui::render->end_frame();
	}

	shutdown_flashgui();
	return 0;
}

// way b: the user's own device and swapchain, flashgui renders into it like into any host's
static int run_way_b(HWND hwnd) {
	c_user_swapchain user;

	int result = 0;
	try {
		user.create(hwnd, 4);
		if (!fgui::initialize(4, user.get_swapchain(), user.get_queue(), hwnd))
			return 1;

		const fgui::font_handle font = fgui::render->get_font(L"Verdana", 16, DWRITE_FONT_WEIGHT_BOLD);

		bool running = true;
		while (running && pump_messages() && IsWindow(hwnd)) {
			poll_input(hwnd);

			// the swapchain is ours to resize, flashgui lets go of its buffers around it
			RECT client{};
			if (GetClientRect(hwnd, &client) && client.right > 0 && client.bottom > 0 &&
				!user.has_size(static_cast<UINT>(client.right), static_cast<UINT>(client.bottom))) {
				fgui::release_swapchain_buffers();
				user.resize(static_cast<UINT>(client.right), static_cast<UINT>(client.bottom));
				if (!fgui::recreate_swapchain_buffers())
					throw std::runtime_error("Failed to recreate the flashgui swapchain buffers");
			}

			user.clear();

			fgui::render->begin_frame();
			running = !fgui::input.state().key_pressed[VK_END];
			draw_test_card("b: fgui::initialize(4, swapchain, queue, hwnd)", font);
			fgui::render->end_frame();

			if (fgui::is_device_lost())
				throw std::runtime_error("The flashgui device was lost");
			if (!IsWindow(hwnd))
				break;

			user.present();
			fgui::render->post_present();
		}
	}
	catch (const std::exception& ex) {
		std::cerr << "[hosted_demo] " << ex.what() << std::endl;
		result = 1;
	}

	// flashgui goes first, it uses the queue
	if (fgui::render)
		shutdown_flashgui();
	return result;
}

// hosted_demo [a|b]
int main(int argc, char** argv) {
	const std::string_view way = argc > 1 ? argv[1] : "a";
	if (way != "a" && way != "b") {
		std::cerr << "usage: hosted_demo [a|b]\n  a: fgui::initialize(hwnd), the library owns the gpu side (default)\n"
			"  b: your own device and swapchain, fgui::initialize(buffer_count, swapchain, queue, hwnd)" << std::endl;
		return 1;
	}

	HWND hwnd = create_overlay_window(GetModuleHandleW(nullptr));
	if (!hwnd) {
		std::cerr << "[hosted_demo] Failed to create the overlay window" << std::endl;
		return 1;
	}

#ifdef _DEBUG
	ComPtr<ID3D12Debug> debug;
	if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug))))
		debug->EnableDebugLayer();
#endif

	const int result = way == "b" ? run_way_b(hwnd) : run_way_a(hwnd);

	if (IsWindow(hwnd))
		DestroyWindow(hwnd);

	return result;
}
