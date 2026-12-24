#include "test.h"
#include <flashgui/win32_input.h>

#include <chrono>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <memory>
#include <system_error>
#include <type_traits>

namespace {
	constexpr auto click_threshold = std::chrono::hours(24);

	void next_frame(fgui::c_input& target) {
		target.end_frame();
		target.begin_frame();
	}

	LRESULT CALLBACK host_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
		// a forwarded message echoes its id; a swallowed one returns zero
		if ((msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) || (msg >= WM_KEYFIRST && msg <= WM_KEYLAST))
			return msg;
		return DefWindowProcW(hwnd, msg, wparam, lparam);
	}

	class c_host_class {
	public:
		const HINSTANCE m_module = GetModuleHandleW(nullptr);
		const wchar_t* const m_name = L"flashgui_input_test";

		c_host_class() {
			FGUI_CHECK(m_module != nullptr);
			WNDCLASSW wc{};
			wc.hInstance = m_module;
			wc.lpszClassName = m_name;
			wc.lpfnWndProc = host_proc;
			if (!RegisterClassW(&wc))
				throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "RegisterClassW");
		}

		c_host_class(const c_host_class&) = delete;
		c_host_class& operator=(const c_host_class&) = delete;
		~c_host_class() { UnregisterClassW(m_name, m_module); }
	};

	class c_input_host {
		c_host_class m_class;
		std::unique_ptr<std::remove_pointer_t<HWND>, decltype(&DestroyWindow)> m_handle{ nullptr, DestroyWindow };

	public:
		explicit c_input_host(HWND parent = HWND_MESSAGE) {
			m_handle.reset(CreateWindowExW(0, m_class.m_name, nullptr, parent ? 0 : WS_POPUP, 0, 0, 0, 0, parent, nullptr, m_class.m_module, nullptr));
			if (!m_handle)
				throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "CreateWindowExW");
			FGUI_CHECK(IsWindowUnicode(get()));
		}

		HWND get() const { return m_handle.get(); }
		LRESULT send(UINT msg, WPARAM wparam = 0, LPARAM lparam = 0) const {
			return SendMessageW(get(), msg, wparam, lparam);
		}
	};
}

FGUI_TEST(input_edges) {
	fgui::c_input target;
	const auto& state = target.state();
	c_input_host host;
	fgui::c_win32_input source(host.get(), target);
	FGUI_CHECK(source.capture_input(true));
	target.set_long_press_threshold(click_threshold);
	host.send(WM_KEYDOWN, 'A');
	host.send(WM_LBUTTONDOWN, MK_LBUTTON);
	FGUI_CHECK(!state.has_keyboard && !state.has_mouse);
	target.begin_frame();
	FGUI_CHECK(state.has_keyboard && state.has_mouse);
	FGUI_CHECK(state.key_down['A'] && state.key_pressed['A'] && !state.key_released['A']);
	FGUI_CHECK(state.mouse_down[0] && state.mouse_pressed[0] && !state.mouse_released[0]);

	host.send(WM_KEYDOWN, 'A');
	host.send(WM_LBUTTONDOWN, MK_LBUTTON);
	next_frame(target);
	FGUI_CHECK(state.key_down['A'] && !state.key_pressed['A']);
	FGUI_CHECK(state.mouse_down[0] && !state.mouse_pressed[0]);

	host.send(WM_KEYUP, 'A');
	host.send(WM_KEYDOWN, 'A');
	host.send(WM_LBUTTONUP);
	host.send(WM_LBUTTONDOWN, MK_LBUTTON);
	next_frame(target);
	target.begin_frame();
	FGUI_CHECK(state.key_down['A'] && state.key_pressed['A'] && state.key_released['A']);
	FGUI_CHECK(state.mouse_down[0] && state.mouse_pressed[0] && state.mouse_released[0]);
	FGUI_CHECK(state.mouse_clicked[0] && !state.mouse_long_pressed[0]);
	FGUI_CHECK(source.capture_input(false));

	target.set_key(0, true);
	target.set_key(255, true);
	next_frame(target);
	FGUI_CHECK(state.key_down[0] && state.key_down[255]);
	bool keys[256]{};
	keys['B'] = true;
	target.set_keys(keys);
	next_frame(target);
	FGUI_CHECK(!state.key_down['A'] && state.key_released['A']);
	FGUI_CHECK(state.key_released[0] && state.key_released[255]);
	FGUI_CHECK(state.key_down['B'] && state.key_pressed['B']);
	target.set_key('C', true);
	next_frame(target);
	FGUI_CHECK(state.key_down['B'] && state.key_down['C'] && !state.key_pressed['B']);

	uint8_t bits[64]{};
	bits[0] = 0x06; // toggle for key 0, down for VK_LBUTTON
	target.set_mouse_button(0, false);
	target.set_keys_from_bits(bits);
	next_frame(target);
	FGUI_CHECK(!state.key_down[0] && state.key_pressed[VK_LBUTTON] && !state.mouse_down[0]);
	FGUI_CHECK(state.key_released['B'] && state.key_released['C']);
}

FGUI_TEST(input_focus) {
	fgui::c_input target;
	const auto& state = target.state();
	c_input_host host;
	fgui::c_win32_input source(host.get(), target);
	FGUI_CHECK(source.capture_input(true));
	target.set_long_press_threshold(click_threshold);
	target.begin_frame();
	for (UINT loss : { WM_KILLFOCUS, WM_ACTIVATE }) {
		host.send(WM_MOUSEMOVE, 0, MAKELPARAM(12, 34));
		host.send(WM_KEYDOWN, 'A');
		host.send(WM_RBUTTONDOWN, MK_RBUTTON);
		next_frame(target);
		FGUI_CHECK(state.key_down['A'] && state.key_pressed['A']);
		FGUI_CHECK(state.mouse_down[1] && state.mouse_pressed[1]);

		host.send(WM_CHAR, L'Q');
		host.send(loss, WA_INACTIVE);
		FGUI_CHECK(state.key_down['A'] && state.mouse_down[1]);
		next_frame(target);
		FGUI_CHECK(!state.key_down['A'] && state.key_released['A']);
		FGUI_CHECK(!state.mouse_down[1] && state.mouse_released[1]);
		FGUI_CHECK(!state.mouse_clicked[1] && !state.mouse_long_pressed[1]);
		FGUI_CHECK(state.mouse_pos.x == 12 && state.mouse_pos.y == 34);
		FGUI_CHECK(state.text_input == L"Q");

		host.send(WM_KEYUP, 'A');
		host.send(WM_RBUTTONUP);
		next_frame(target);
		FGUI_CHECK(!state.key_released['A'] && !state.mouse_released[1] && !state.mouse_clicked[1]);
		FGUI_CHECK(state.text_input.empty());
	}
	FGUI_CHECK(source.capture_input(false));
}

// SetCapture and the lock of the subclass, with a hidden window that is not only for messages. what is decided when:
// input_event_capture_rule
FGUI_TEST(win32_mouse_capture) {
	fgui::c_input target;
	c_input_host host(nullptr);
	{
		fgui::c_win32_input source(host.get(), target);
		FGUI_CHECK(source.capture_input(true));
		target.begin_frame();
		host.send(WM_LBUTTONDOWN, MK_LBUTTON);
		FGUI_CHECK(GetCapture() == nullptr); // off by default
		host.send(WM_LBUTTONUP);

		source.set_mouse_capture(true);
		host.send(WM_LBUTTONDOWN, MK_LBUTTON);
		FGUI_CHECK(GetCapture() == host.get());
		host.send(WM_RBUTTONDOWN, MK_LBUTTON | MK_RBUTTON);
		host.send(WM_LBUTTONUP, MK_RBUTTON);
		FGUI_CHECK(GetCapture() == host.get());
		host.send(WM_RBUTTONUP); // sends WM_CAPTURECHANGED into the subclass again
		FGUI_CHECK(GetCapture() == nullptr);
		next_frame(target);
		for (const auto& event : target.events())
			FGUI_CHECK(event.m_type != fgui::input_event_type::cancel);

		host.send(WM_LBUTTONDOWN, MK_LBUTTON);
		host.send(WM_KILLFOCUS);
		FGUI_CHECK(GetCapture() == nullptr);

		// the host's own one is left alone
		SetCapture(host.get());
		host.send(WM_LBUTTONDOWN, MK_LBUTTON);
		host.send(WM_LBUTTONUP);
		FGUI_CHECK(GetCapture() == host.get());
		ReleaseCapture();

		host.send(WM_LBUTTONDOWN, MK_LBUTTON);
		FGUI_CHECK(source.capture_input(false) && GetCapture() == nullptr);
		FGUI_CHECK(source.capture_input(true));
		host.send(WM_LBUTTONDOWN, MK_LBUTTON);
		FGUI_CHECK(GetCapture() == host.get());
	}
	FGUI_CHECK(GetCapture() == nullptr); // the destructor
}

FGUI_TEST(input_utf16) {
	fgui::c_input target;
	const auto& state = target.state();
	c_input_host host;
	fgui::c_win32_input source(host.get(), target);
	FGUI_CHECK(source.capture_input(true));
	host.send(WM_CHAR, L'\r');
	host.send(WM_CHAR, 0x20ac);
	host.send(WM_CHAR, 0x00e9);
	host.send(WM_CHAR, 0xd83d);
	host.send(WM_CHAR, 0xde00);
	target.begin_frame();
	FGUI_CHECK(state.text_input == L"\u20ac\u00e9\U0001f600");
	FGUI_CHECK(state.has_keyboard && !state.has_mouse);

	host.send(WM_CHAR, 0xd83d);
	next_frame(target);
	FGUI_CHECK(state.text_input.empty());
	host.send(WM_CHAR, 0xde00);
	next_frame(target);
	FGUI_CHECK(state.text_input == L"\U0001f600");

	host.send(WM_CHAR, 0xde00);
	host.send(WM_CHAR, 0xd83d);
	host.send(WM_CHAR, L'Z');
	host.send(WM_CHAR, 0xde00);
	next_frame(target);
	FGUI_CHECK(state.text_input == L"Z");
	FGUI_CHECK(source.capture_input(false));
}

FGUI_TEST(input_click_long_press) {
	fgui::c_input target;
	const auto& state = target.state();
	target.set_long_press_threshold(click_threshold);
	target.set_mouse_button(0, true);
	target.set_mouse_button(0, false);
	target.begin_frame();
	FGUI_CHECK(!state.mouse_down[0] && state.mouse_pressed[0] && state.mouse_released[0]);
	FGUI_CHECK(state.mouse_clicked[0] && !state.mouse_long_pressed[0]);

	// cross the threshold after publication, before a frame can see a long hold
	target.set_mouse_button(0, true);
	next_frame(target);
	FGUI_CHECK(state.mouse_down[0] && !state.mouse_clicked[0] && !state.mouse_long_pressed[0]);
	target.set_long_press_threshold(std::chrono::milliseconds(0));
	target.set_mouse_button(0, false);
	next_frame(target);
	FGUI_CHECK(state.mouse_released[0] && !state.mouse_clicked[0] && state.mouse_long_pressed[0]);
	next_frame(target);
	FGUI_CHECK(!state.mouse_released[0] && !state.mouse_clicked[0] && !state.mouse_long_pressed[0]);

	target.set_mouse_button(0, true);
	next_frame(target);
	FGUI_CHECK(state.mouse_down[0] && state.mouse_long_pressed[0]);
	next_frame(target);
	FGUI_CHECK(state.mouse_down[0] && !state.mouse_long_pressed[0]);
	target.set_mouse_button(0, false);
	next_frame(target);
	FGUI_CHECK(state.mouse_released[0] && !state.mouse_clicked[0] && !state.mouse_long_pressed[0]);
}

FGUI_TEST(input_mouse_delta) {
	fgui::c_input target;
	const auto& state = target.state();
	c_input_host host;
	fgui::c_win32_input source(host.get(), target);
	FGUI_CHECK(source.capture_input(true));
	host.send(WM_MOUSEMOVE, 0, MAKELPARAM(10, 20));
	target.begin_frame();
	FGUI_CHECK(state.mouse_pos.x == 10 && state.mouse_pos.y == 20);
	FGUI_CHECK(state.mouse_delta.x == 0 && state.mouse_delta.y == 0);

	host.send(WM_MOUSEMOVE, 0, MAKELPARAM(-4, 30));
	target.add_mouse_delta({ 3, -2 });
	target.add_mouse_delta({ 1, 5 });
	next_frame(target);
	FGUI_CHECK(state.mouse_pos.x == -4 && state.mouse_pos.y == 30);
	FGUI_CHECK(state.mouse_delta.x == -10 && state.mouse_delta.y == 13);
	FGUI_CHECK(source.capture_input(false));

	target.add_mouse_delta({ 6, -7 });
	next_frame(target);
	FGUI_CHECK(state.mouse_pos.x == -4 && state.mouse_pos.y == 30);
	FGUI_CHECK(state.mouse_delta.x == 6 && state.mouse_delta.y == -7);
	next_frame(target);
	FGUI_CHECK(state.mouse_delta.x == 0 && state.mouse_delta.y == 0);
}

FGUI_TEST(input_scroll) {
	fgui::c_input target;
	const auto& state = target.state();
	c_input_host host;
	fgui::c_win32_input source(host.get(), target);
	FGUI_CHECK(source.capture_input(true));
	for (int i = 0; i < 3; ++i)
		host.send(WM_MOUSEWHEEL, MAKEWPARAM(0, 40));
	target.begin_frame();
	FGUI_CHECK(state.scroll_delta == 1);
	for (int i = 1; i <= 1200; ++i) {
		target.add_scroll(1.f / WHEEL_DELTA);
		next_frame(target);
		FGUI_CHECK(state.scroll_delta == (i % WHEEL_DELTA == 0 ? 1 : 0));
	}

	host.send(WM_MOUSEWHEEL, MAKEWPARAM(0, -60));
	target.add_scroll(-0.75f);
	next_frame(target);
	FGUI_CHECK(state.scroll_delta == -1);
	target.add_scroll(std::numeric_limits<float>::quiet_NaN());
	target.add_scroll(std::numeric_limits<float>::infinity());
	next_frame(target);
	FGUI_CHECK(state.scroll_delta == 0);
	next_frame(target);
	FGUI_CHECK(state.scroll_delta == 0);
	target.add_scroll(1.f);
	next_frame(target);
	FGUI_CHECK(state.scroll_delta == 0);
	target.add_scroll(0.25f);
	next_frame(target);
	FGUI_CHECK(state.scroll_delta == 1);
	FGUI_CHECK(source.capture_input(false));
}

FGUI_TEST(input_blocking) {
	fgui::c_input target;
	const auto& state = target.state();
	c_input_host host;
	fgui::c_win32_input source(host.get(), target);
	FGUI_CHECK(source.capture_input(true));
	target.begin_frame();
	const auto check_delivery = [&](bool mouse_blocked, bool keyboard_blocked) {
		FGUI_CHECK(host.send(WM_LBUTTONDOWN, MK_LBUTTON) == (mouse_blocked ? 0 : WM_LBUTTONDOWN));
		FGUI_CHECK(host.send(WM_LBUTTONUP) == WM_LBUTTONUP);
		FGUI_CHECK(host.send(WM_KEYDOWN, 'B') == (keyboard_blocked ? 0 : WM_KEYDOWN));
		FGUI_CHECK(host.send(WM_CHAR, L'b') == (keyboard_blocked ? 0 : WM_CHAR));
		FGUI_CHECK(host.send(WM_KEYUP, 'B') == WM_KEYUP);
	};

	source.block_input(true, false);
	check_delivery(true, false);
	next_frame(target);
	FGUI_CHECK(state.mouse_pressed[0] && state.mouse_released[0] && !state.mouse_down[0]);
	check_delivery(true, false);
	source.block_input(true, true);
	check_delivery(true, true);
	next_frame(target);
	FGUI_CHECK(state.text_input == L"bb");

	source.block_input(false, true);
	check_delivery(true, true);
	next_frame(target);
	FGUI_CHECK(state.key_pressed['B'] && state.key_released['B'] && !state.key_down['B']);
	FGUI_CHECK(state.text_input == L"b");
	check_delivery(false, true);
	next_frame(target);
	check_delivery(false, false);
	FGUI_CHECK(source.capture_input(false));
}

FGUI_TEST(input_capture_teardown) {
	fgui::c_input target;
	c_input_host host;
	const auto original = GetWindowLongPtrW(host.get(), GWLP_WNDPROC);
	FGUI_CHECK(original != 0);
	const auto check_detached = [&] {
		FGUI_CHECK(GetWindowLongPtrW(host.get(), GWLP_WNDPROC) == original);
		FGUI_CHECK(GetPropW(host.get(), L"fgui_win32_input") == nullptr);
		FGUI_CHECK(GetPropW(host.get(), L"fgui_original_proc") == nullptr);
		FGUI_CHECK(host.send(WM_CHAR, L'x') == WM_CHAR);
		next_frame(target);
		FGUI_CHECK(target.state().text_input.empty());
	};

	{
		fgui::c_win32_input source(host.get(), target);
		FGUI_CHECK(source.capture_input(true));
		FGUI_CHECK(GetWindowLongPtrW(host.get(), GWLP_WNDPROC) != original);
		host.send(WM_CHAR, L'a');
		target.begin_frame();
		FGUI_CHECK(target.state().text_input == L"a");
		FGUI_CHECK(source.capture_input(false));
		check_detached();

		// leave the second capture to the destructor
		FGUI_CHECK(source.capture_input(true));
		host.send(WM_CHAR, L'b');
		next_frame(target);
		FGUI_CHECK(target.state().text_input == L"b");
	}
	check_detached();
}
