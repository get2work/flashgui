#include "test.h"
#include "owned_process.h"
#include <flashgui.h>
#include "../flashgui/backend.h"

#include <array>
#include <atomic>
#include <chrono>
#include <crtdbg.h>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <memory>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <type_traits>
#include <utility>

namespace {
	using namespace fgui;
	using namespace fgui::tests;
	using type = input_event_type;

	constexpr LPARAM key_repeat = LPARAM{ 1 } << 30;

	// what a widget layer does with the events, and what it relies on
	class c_consumer {
	public:
		uint64_t m_next_order = 1;
		int m_downs = 0, m_clicks = 0, m_cancels = 0, m_missed = 0;
		bool m_buttons[5]{};
		bool m_keys[256]{};

		void frame(const c_input& source) {
			const auto& events = source.events();
			if (events.m_first_order != m_next_order) {
				++m_missed;
				drop(false);
			}

			FGUI_CHECK(events.m_count <= input_event_capacity);
			auto order = events.m_first_order;
			auto held = events.m_buttons;
			for (const auto& event : events) {
				FGUI_CHECK(event.m_order == order++);
				FGUI_CHECK((event.m_type == type::cancel) == (event.m_cancel != input_cancel::none));
				route(event, held);
				held = event.m_buttons;
			}
			m_next_order = events.m_count ? events.end()[-1].m_order + 1 : events.m_first_order;
			FGUI_CHECK(m_next_order == events.m_first_order + events.m_count);
		}

		bool idle() const {
			for (const bool down : m_buttons)
				if (down)
					return false;
			for (const bool down : m_keys)
				if (down)
					return false;
			return true;
		}

	private:
		void drop(bool buttons_only) {
			for (bool& down : m_buttons)
				down = false;
			if (!buttons_only)
				for (bool& down : m_keys)
					down = false;
		}

		void route(const s_input_event& event, uint8_t held) {
			const auto bit = static_cast<uint8_t>(1 << event.m_button);
			switch (event.m_type) {
			case type::mouse_down:
				FGUI_CHECK(!(held & bit) && event.m_buttons == (held | bit) && !m_buttons[event.m_button]);
				m_buttons[event.m_button] = true;
				++m_downs;
				break;
			case type::mouse_up:
				FGUI_CHECK((held & bit) && event.m_buttons == (held & ~bit));
				m_clicks += m_buttons[event.m_button];
				m_buttons[event.m_button] = false;
				break;
			case type::key_down:
				FGUI_CHECK(event.m_buttons == held && (m_missed || event.m_repeat == m_keys[event.m_key]));
				m_keys[event.m_key] = m_keys[event.m_key] || !event.m_repeat;
				break;
			case type::key_up:
				FGUI_CHECK(event.m_buttons == held && (m_missed || m_keys[event.m_key]));
				m_keys[event.m_key] = false;
				break;
			case type::cancel:
				FGUI_CHECK(!event.m_buttons);
				++m_cancels;
				drop(event.m_cancel == input_cancel::capture_loss || event.m_cancel == input_cancel::lost_release);
				break;
			default:
				FGUI_CHECK(event.m_buttons == held);
				break;
			}
		}
	};

	const s_input_event& at(const c_input& source, size_t index) {
		FGUI_CHECK(index < source.events().m_count);
		return source.events().begin()[index];
	}

	void next_frame(c_input& source) {
		source.end_frame();
		FGUI_CHECK(source.events().m_count == 0);
		source.begin_frame();
	}

	bool is(const s_input_event& event, type kind, int x, int y) {
		return event.m_type == kind && event.m_has_position && event.m_position.x == x && event.m_position.y == y;
	}

	bool is_key(const s_input_event& event, type kind, int vk, bool repeat = false) {
		return event.m_type == kind && event.m_key == vk && event.m_repeat == repeat;
	}

	bool is_cancel(const s_input_event& event, input_cancel reason) {
		return event.m_type == type::cancel && event.m_cancel == reason;
	}

	bool is_text(const s_input_event& event, char32_t codepoint) {
		return event.m_type == type::text && event.m_codepoint == codepoint;
	}

	s_input_event make_key(type kind, int vk, bool repeat = false, uint8_t modifiers = 0) {
		s_input_event event;
		event.m_type = kind;
		event.m_key = static_cast<uint8_t>(vk);
		event.m_repeat = repeat;
		event.m_modifiers = modifiers;
		return event;
	}

	s_input_event make_button(type kind, int button, vec2i pos) {
		s_input_event event;
		event.m_type = kind;
		event.m_button = static_cast<uint8_t>(button);
		event.m_position = pos;
		event.m_has_position = true;
		return event;
	}

	LPARAM point(int x, int y) { return MAKELPARAM(x, y); }

	// a real window that never shows, a message-only one has no screen position
	class c_event_host {
		std::unique_ptr<HWND__, decltype(&DestroyWindow)> m_handle{ nullptr, DestroyWindow };

	public:
		c_input m_input;
		std::unique_ptr<c_win32_input> m_source;

		c_event_host() {
			m_handle.reset(CreateWindowExW(WS_EX_NOACTIVATE, L"STATIC", nullptr, WS_POPUP, 40, 30, 200, 100, nullptr, nullptr,
				GetModuleHandleW(nullptr), nullptr));
			if (!m_handle)
				throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "CreateWindowExW");
			FGUI_CHECK(!IsWindowVisible(get()) && IsWindowUnicode(get()));
			m_source = std::make_unique<c_win32_input>(get(), m_input);
			FGUI_CHECK(m_source->capture_input(true));
			m_input.begin_frame();
		}

		HWND get() const { return m_handle.get(); }
		void destroy() { m_handle.reset(); }
		void send(UINT msg, WPARAM wparam = 0, LPARAM lparam = 0) const { SendMessageW(get(), msg, wparam, lparam); }
	};

	class c_null_backend final : public c_backend {
	public:
		bool m_throws = false;

		void begin_frame() override {
			if (m_throws)
				throw std::runtime_error("begin");
		}
		void submit(const s_draw_list&) override {}
		void end_frame() override {}
		void abandon_frame() override {}
		void post_present() override {}
		texture_handle create_texture(uint32_t, uint32_t, const uint8_t*) override { return 0; }
		void destroy_texture(texture_handle) override {}
		uint32_t texture_free_count() const override { return 0; }
		void release_resources() override {}
		void resize(uint32_t, uint32_t) override {}
		void wait_for_gpu() override {}
		void shutdown() override {}
		uint32_t get_width() const override { return 160; }
		uint32_t get_height() const override { return 100; }
		bool is_device_lost() const override { return false; }
		void set_vsync(bool) override {}
	};
}

FGUI_TEST(input_event_pointer) {
	c_event_host host;
	auto& source = host.m_input;
	c_consumer consumer;

	// a drag inside one frame: the snapshot only knows the last position
	host.send(WM_MOUSEMOVE, 0, point(10, 20));
	host.send(WM_LBUTTONDOWN, MK_LBUTTON, point(10, 20));
	host.send(WM_MOUSEMOVE, MK_LBUTTON, point(50, 20));
	host.send(WM_MOUSEMOVE, MK_LBUTTON, point(-90, 60));
	host.send(WM_LBUTTONUP, 0, point(-91, 61));
	next_frame(source);
	FGUI_CHECK(source.events().m_count == 4 && !source.events().m_has_position && !source.events().m_buttons);
	FGUI_CHECK(is(at(source, 0), type::mouse_move, 10, 20) && !at(source, 0).m_buttons);
	FGUI_CHECK(is(at(source, 1), type::mouse_down, 10, 20) && at(source, 1).m_buttons == 1);
	FGUI_CHECK(is(at(source, 2), type::mouse_move, -90, 60) && at(source, 2).m_buttons == 1);
	FGUI_CHECK(is(at(source, 3), type::mouse_up, -91, 61) && !at(source, 3).m_buttons);
	FGUI_CHECK(at(source, 1).m_time <= at(source, 3).m_time && at(source, 0).m_time.time_since_epoch().count() > 0);
	FGUI_CHECK(source.state().mouse_clicked[0] && source.state().mouse_pos.x == -90);
	consumer.frame(source);
	FGUI_CHECK(consumer.m_clicks == 1);

	// CS_DBLCLKS replaces the second down
	host.send(WM_LBUTTONDOWN, MK_LBUTTON, point(1, 2));
	host.send(WM_LBUTTONUP, 0, point(1, 2));
	host.send(WM_LBUTTONDBLCLK, MK_LBUTTON, point(3, 4));
	host.send(WM_LBUTTONUP, 0, point(3, 4));
	next_frame(source);
	FGUI_CHECK(source.events().m_count == 4 && source.events().m_position.x == -91);
	FGUI_CHECK(is(at(source, 0), type::mouse_down, 1, 2) && is(at(source, 2), type::mouse_down, 3, 4));
	consumer.frame(source);
	FGUI_CHECK(consumer.m_clicks == 3 && consumer.m_downs == 3);

	// held over a frame, two buttons at once, the side buttons
	host.send(WM_RBUTTONDOWN, MK_RBUTTON, point(5, 5));
	next_frame(source);
	consumer.frame(source);
	host.send(WM_XBUTTONDOWN, MAKEWPARAM(MK_RBUTTON | MK_XBUTTON2, XBUTTON2), point(5, 5));
	host.send(WM_RBUTTONUP, MK_XBUTTON2, point(6, 5));
	host.send(WM_XBUTTONUP, MAKEWPARAM(0, XBUTTON2), point(6, 5));
	next_frame(source);
	FGUI_CHECK(source.events().m_buttons == 2 && source.events().m_count == 3);
	FGUI_CHECK(at(source, 0).m_button == 4 && at(source, 0).m_buttons == 18 && at(source, 1).m_buttons == 16);
	consumer.frame(source);
	FGUI_CHECK(consumer.m_clicks == 5 && consumer.idle() && !consumer.m_cancels && !consumer.m_missed);

	// the same position again is no move
	host.send(WM_MOUSEMOVE, 0, point(6, 5));
	next_frame(source);
	FGUI_CHECK(source.events().m_count == 0 && source.events().m_first_order == consumer.m_next_order);
	source.end_frame();
}

FGUI_TEST(input_event_keys) {
	c_event_host host;
	auto& source = host.m_input;
	c_consumer consumer;

	// keys and text in the order they were typed
	host.send(WM_KEYDOWN, 'A', 1);
	host.send(WM_CHAR, L'a', 1);
	host.send(WM_KEYUP, 'A', 1);
	host.send(WM_KEYDOWN, VK_HOME, 1);
	host.send(WM_KEYUP, VK_HOME, 1);
	host.send(WM_KEYDOWN, 'B', 1);
	host.send(WM_CHAR, L'b', 1);
	host.send(WM_KEYUP, 'B', 1);
	next_frame(source);
	FGUI_CHECK(source.events().m_count == 8 && source.state().text_input == L"ab");
	FGUI_CHECK(is_key(at(source, 0), type::key_down, 'A') && is_text(at(source, 1), U'a') && is_key(at(source, 2), type::key_up, 'A'));
	FGUI_CHECK(is_key(at(source, 3), type::key_down, VK_HOME) && is_key(at(source, 4), type::key_up, VK_HOME));
	FGUI_CHECK(is_key(at(source, 5), type::key_down, 'B') && is_text(at(source, 6), U'b'));
	consumer.frame(source);

	// held backspace: its characters are no text, every repeat is a key_down
	host.send(WM_KEYDOWN, VK_BACK, 1);
	host.send(WM_CHAR, L'\b', 1);
	host.send(WM_KEYDOWN, VK_BACK, key_repeat | 1);
	host.send(WM_CHAR, L'\b', key_repeat | 1);
	host.send(WM_KEYDOWN, VK_BACK, key_repeat | 1);
	next_frame(source);
	FGUI_CHECK(source.events().m_count == 3 && source.state().key_pressed[VK_BACK]);
	FGUI_CHECK(is_key(at(source, 0), type::key_down, VK_BACK) && is_key(at(source, 1), type::key_down, VK_BACK, true));
	consumer.frame(source);
	host.send(WM_KEYDOWN, VK_BACK, key_repeat | 1);
	host.send(WM_KEYUP, VK_BACK, key_repeat | 1);
	next_frame(source);
	FGUI_CHECK(source.events().m_count == 2 && is_key(at(source, 0), type::key_down, VK_BACK, true));
	FGUI_CHECK(!source.state().key_pressed[VK_BACK]);
	consumer.frame(source);

	// a repeat of a key pressed in another window waits for its release, the input method's key is none
	host.send(WM_KEYDOWN, VK_RETURN, key_repeat | 1);
	host.send(WM_KEYUP, VK_RETURN, key_repeat | 1);
	host.send(WM_KEYDOWN, VK_PROCESSKEY, 1);
	next_frame(source);
	FGUI_CHECK(source.events().m_count == 0);
	host.send(WM_KEYDOWN, VK_RETURN, 1);
	host.send(WM_KEYUP, VK_RETURN, 1);
	next_frame(source);
	FGUI_CHECK(source.events().m_count == 2);
	consumer.frame(source);
	FGUI_CHECK(consumer.idle());

	// windows names the side only in lparam
	host.send(WM_KEYDOWN, VK_SHIFT, 0x2a0001);
	host.send(WM_KEYUP, VK_SHIFT, 0x2a0001);
	next_frame(source);
	FGUI_CHECK(source.events().m_count == 2 && is_key(at(source, 0), type::key_down, VK_SHIFT) && is_key(at(source, 1), type::key_up, VK_SHIFT));
	consumer.frame(source);

	// the state at the event, not at the frame
	host.send(WM_KEYDOWN, VK_CONTROL, 1);
	host.send(WM_KEYDOWN, 'C', 1);
	host.send(WM_KEYUP, VK_CONTROL, 1);
	host.send(WM_LBUTTONDOWN, MK_LBUTTON | MK_SHIFT, 0);
	host.send(WM_KEYUP, 'C', 1);
	host.send(WM_LBUTTONUP, 0, 0);
	next_frame(source);
	FGUI_CHECK(source.events().m_count == 6);
	FGUI_CHECK((at(source, 1).m_modifiers & modifier_ctrl) && (at(source, 3).m_modifiers & modifier_shift));
	consumer.frame(source);
	source.end_frame();

	// without a window, so nobody's real keyboard takes part
	c_input plain;
	plain.push(make_key(type::key_down, VK_SHIFT));
	plain.push(make_key(type::key_down, 'A', false, modifier_alt));
	plain.add_text(L'A');
	plain.push(make_key(type::key_up, VK_SHIFT));
	plain.push(make_key(type::key_up, 'A'));
	plain.begin_frame();
	FGUI_CHECK(at(plain, 0).m_modifiers == modifier_shift && at(plain, 1).m_modifiers == (modifier_shift | modifier_alt));
	FGUI_CHECK(at(plain, 2).m_modifiers == (modifier_shift | modifier_alt) && !at(plain, 3).m_modifiers && !at(plain, 4).m_modifiers);
	FGUI_CHECK(plain.state().key_pressed['A'] && plain.state().key_released['A'] && plain.state().text_input == L"A");
}

FGUI_TEST(input_event_text) {
	c_event_host host;
	auto& source = host.m_input;
	host.send(WM_CHAR, 0xd83d);
	next_frame(source);
	FGUI_CHECK(source.events().m_count == 0);
	host.send(WM_CHAR, 0xde00);
	host.send(WM_CHAR, 0xde00);
	host.send(WM_CHAR, 0x7f); // ctrl + backspace
	host.send(WM_CHAR, 0x20ac);
	next_frame(source);
	FGUI_CHECK(source.events().m_count == 2 && is_text(at(source, 0), 0x1f600) && is_text(at(source, 1), 0x20ac));

	source.add_text(std::wstring_view(L"x\xd83d\xde01\xd83dy\n\xdc00"));
	s_input_event event;
	event.m_type = type::text;
	for (const char32_t codepoint : { char32_t{ 0x1f602 }, char32_t{ 0xd800 }, char32_t{ 0x110000 }, char32_t{ 9 } }) {
		event.m_codepoint = codepoint;
		source.push(event);
	}
	next_frame(source);
	FGUI_CHECK(source.events().m_count == 4 && is_text(at(source, 0), U'x') && is_text(at(source, 1), 0x1f601));
	FGUI_CHECK(is_text(at(source, 2), U'y') && is_text(at(source, 3), 0x1f602));
	FGUI_CHECK(source.state().text_input == L"x\xd83d\xde01\xd83dy\n\xdc00\xd83d\xde02");
	source.end_frame();
}

FGUI_TEST(input_event_wheel) {
	c_event_host host;
	auto& source = host.m_input;
	POINT screen{ 30, 40 };
	FGUI_CHECK(ClientToScreen(host.get(), &screen));
	const auto wheel_at = point(screen.x, screen.y);

	// no move came before it, so the position can only be its own
	host.send(WM_MOUSEWHEEL, MAKEWPARAM(0, 30), wheel_at);
	next_frame(source);
	FGUI_CHECK(source.events().m_count == 1 && is(at(source, 0), type::wheel, 30, 40));
	FGUI_CHECK(at(source, 0).m_wheel.y == 0.25f && at(source, 0).m_wheel.x == 0.f && !source.state().scroll_delta);
	FGUI_CHECK(source.state().mouse_pos.x == 0 && source.state().has_mouse);

	host.send(WM_MOUSEWHEEL, MAKEWPARAM(0, 90), wheel_at);
	host.send(WM_MOUSEWHEEL, MAKEWPARAM(0, 60), wheel_at);
	host.send(WM_MOUSEHWHEEL, MAKEWPARAM(0, -60), wheel_at);
	host.send(WM_MOUSEMOVE, 0, point(31, 40));
	host.send(WM_MOUSEWHEEL, MAKEWPARAM(0, -120), point(screen.x + 1, screen.y));
	next_frame(source);
	FGUI_CHECK(source.events().m_count == 3 && at(source, 0).m_wheel.y == 1.25f && at(source, 0).m_wheel.x == -0.5f);
	FGUI_CHECK(is(at(source, 1), type::mouse_move, 31, 40) && at(source, 2).m_wheel.y == -1.f);
	FGUI_CHECK(source.state().scroll_delta == 0); // 0.25 + 0.75 + 0.5 - 1, the carry of the snapshot

	// the snapshot knows only the vertical one
	for (const UINT msg : { WM_MOUSEHWHEEL, WM_MOUSEWHEEL }) {
		for (const int delta : { 120, 0 }) {
			c_input plain;
			win32_input_translate(plain, msg, MAKEWPARAM(0, delta), 0);
			plain.begin_frame();
			FGUI_CHECK(plain.state().has_mouse == (msg == WM_MOUSEWHEEL) && plain.events().m_count == (delta ? 1u : 0u));
			FGUI_CHECK(!delta || (msg == WM_MOUSEWHEEL ? at(plain, 0).m_wheel.y : at(plain, 0).m_wheel.x) == 1.f);
		}
	}

	source.add_scroll(std::numeric_limits<float>::quiet_NaN());
	source.add_scroll(std::numeric_limits<float>::infinity());
	source.add_scroll_horizontal(std::numeric_limits<float>::infinity());
	source.add_scroll(0.f);
	next_frame(source);
	FGUI_CHECK(source.events().m_count == 0);
	source.add_scroll((std::numeric_limits<float>::max)());
	source.add_scroll((std::numeric_limits<float>::max)());
	next_frame(source);
	FGUI_CHECK(source.events().m_count == 1 && at(source, 0).m_wheel.y == 2e6f);
	source.end_frame();
}

FGUI_TEST(input_event_focus) {
	for (const UINT loss : { WM_KILLFOCUS, WM_ACTIVATE }) {
		c_event_host host;
		auto& source = host.m_input;
		c_consumer consumer;

		// a real release
		host.send(WM_LBUTTONDOWN, MK_LBUTTON, point(7, 8));
		host.send(WM_LBUTTONUP, 0, point(7, 8));
		host.send(WM_LBUTTONDOWN, MK_LBUTTON, point(7, 8));
		host.send(WM_KEYDOWN, VK_SPACE, 1);
		next_frame(source);
		consumer.frame(source);
		FGUI_CHECK(consumer.m_clicks == 1 && consumer.m_buttons[0] && consumer.m_keys[VK_SPACE]);

		// the snapshot calls it a release as before, the events do not. both messages of one loss are one cancel
		host.send(loss, WA_INACTIVE);
		host.send(WM_KILLFOCUS);
		next_frame(source);
		FGUI_CHECK(source.state().mouse_released[0] && source.state().key_released[VK_SPACE] && !source.state().mouse_clicked[0]);
		FGUI_CHECK(source.events().m_count == 1 && is_cancel(at(source, 0), input_cancel::focus_loss) && source.events().m_buttons == 1);
		consumer.frame(source);
		FGUI_CHECK(consumer.m_clicks == 1 && consumer.idle());

		// late ups and repeats belong to what was cancelled
		host.send(WM_LBUTTONUP, 0, point(7, 8));
		host.send(WM_KEYDOWN, VK_SPACE, key_repeat | 1);
		host.send(WM_KEYUP, VK_SPACE, 1);
		next_frame(source);
		FGUI_CHECK(source.events().m_count == 0);

		// the next press counts at once, although the button's up went to another window
		host.send(WM_LBUTTONDOWN, MK_LBUTTON, point(7, 8));
		host.send(WM_KILLFOCUS);
		host.send(WM_LBUTTONDOWN, MK_LBUTTON, point(7, 8));
		host.send(WM_LBUTTONUP, 0, point(7, 8));
		next_frame(source);
		FGUI_CHECK(source.events().m_count == 4);
		consumer.frame(source);
		FGUI_CHECK(consumer.m_clicks == 2 && consumer.m_cancels == 2 && consumer.idle());

		// nothing held: still told once, a popup may close on it
		host.send(loss, WA_INACTIVE);
		next_frame(source);
		FGUI_CHECK(source.events().m_count == 1 && is_cancel(at(source, 0), input_cancel::focus_loss));
		host.send(loss, WA_INACTIVE);
		next_frame(source);
		FGUI_CHECK(source.events().m_count == 0);

		// back without any input, then lost again: a popup can have opened by itself meanwhile
		// not sent, the default procedure would take the focus
		FGUI_CHECK(!win32_input_message(source, host.get(), loss == WM_KILLFOCUS ? WM_SETFOCUS : WM_ACTIVATE, WA_ACTIVE, 0));
		next_frame(source);
		FGUI_CHECK(source.events().m_count == 0);
		host.send(loss, WA_INACTIVE);
		next_frame(source);
		FGUI_CHECK(source.events().m_count == 1 && is_cancel(at(source, 0), input_cancel::focus_loss));
		source.end_frame();
	}

	c_input source;
	source.push(make_button(type::mouse_down, 0, { 1, 1 }));
	source.clear();
	source.cancel(input_cancel::none);
	source.begin_frame();
	FGUI_CHECK(source.events().m_count == 2 && is_cancel(at(source, 1), input_cancel::cleared));
	FGUI_CHECK(source.state().mouse_pressed[0] && source.state().mouse_released[0] && !source.state().mouse_down[0]);
}

FGUI_TEST(input_event_lost_release) {
	c_event_host host;
	auto& source = host.m_input;
	c_consumer consumer;

	// a host without SetCapture: let go outside, and the next move says that nothing is held
	host.send(WM_LBUTTONDOWN, MK_LBUTTON, point(5, 5));
	host.send(WM_KEYDOWN, 'W', 1);
	host.send(WM_MOUSEMOVE, MK_LBUTTON, point(6, 5));
	host.send(WM_MOUSEMOVE, 0, point(9, 5));
	next_frame(source);
	FGUI_CHECK(source.events().m_count == 5 && is_cancel(at(source, 3), input_cancel::lost_release));
	FGUI_CHECK(is(at(source, 4), type::mouse_move, 9, 5) && source.state().mouse_down[0]);
	consumer.frame(source);
	FGUI_CHECK(!consumer.m_clicks && !consumer.m_buttons[0] && consumer.m_keys['W']);

	// or it comes back with a new press
	host.send(WM_LBUTTONDOWN, MK_LBUTTON, point(5, 5));
	host.send(WM_LBUTTONDOWN, MK_LBUTTON, point(8, 5));
	host.send(WM_LBUTTONUP, 0, point(8, 5));
	next_frame(source);
	FGUI_CHECK(source.events().m_count == 4 && is_cancel(at(source, 1), input_cancel::lost_release));
	consumer.frame(source);
	FGUI_CHECK(consumer.m_clicks == 1 && consumer.m_keys['W']);

	// the capture goes to another window. only the buttons end
	host.send(WM_RBUTTONDOWN, MK_RBUTTON, point(5, 5));
	host.send(WM_CAPTURECHANGED, 0, reinterpret_cast<LPARAM>(host.get()));
	host.send(WM_CAPTURECHANGED, 0, 0);
	host.send(WM_CAPTURECHANGED, 0, 0);
	host.send(WM_KEYUP, 'W', 1);
	next_frame(source);
	FGUI_CHECK(source.events().m_count == 3 && is_cancel(at(source, 1), input_cancel::capture_loss) && source.state().mouse_down[1]);
	FGUI_CHECK(is_key(at(source, 2), type::key_up, 'W'));
	consumer.frame(source);
	FGUI_CHECK(consumer.idle());

	// a source that goes away, by itself or with its window
	host.send(WM_LBUTTONDOWN, MK_LBUTTON, point(5, 5));
	FGUI_CHECK(host.m_source->capture_input(false));
	next_frame(source);
	FGUI_CHECK(source.events().m_count == 2 && is_cancel(at(source, 1), input_cancel::source_change) && source.state().mouse_down[0]);
	FGUI_CHECK(host.m_source->capture_input(true));
	host.send(WM_LBUTTONDOWN, MK_LBUTTON, point(5, 5));
	host.destroy();
	next_frame(source);
	FGUI_CHECK(source.events().m_count == 2 && is_cancel(at(source, 1), input_cancel::source_change));
	source.end_frame();
}

FGUI_TEST(input_event_overflow) {
	c_input source;
	c_consumer consumer;
	source.push(make_button(type::mouse_down, 1, { 1, 1 }));
	source.push(make_key(type::key_down, 'W'));
	source.begin_frame();
	consumer.frame(source);
	source.end_frame();

	// moves and wheels are bounded by what lies between them
	for (int i = 0; i < 10000; ++i)
		source.set_mouse_position({ i, 2 });
	source.begin_frame();
	FGUI_CHECK(source.events().m_count == 1 && at(source, 0).m_position.x == 9999 && !consumer.m_cancels);
	consumer.frame(source);
	source.end_frame();

	// nobody took a frame. the right button and W go up in between
	for (int i = 0; i < 1000; ++i) {
		source.push(make_button(type::mouse_down, 0, { i, 3 }));
		if (i == 500) {
			source.push(make_button(type::mouse_up, 1, { i, 3 }));
			source.push(make_key(type::key_up, 'W'));
		}
		source.push(make_button(type::mouse_up, 0, { i, 3 }));
	}
	source.push(make_button(type::mouse_down, 0, { 77, 3 }));
	source.begin_frame();
	FGUI_CHECK(source.events().m_count <= input_event_capacity && is_cancel(at(source, 0), input_cancel::overflow));
	for (size_t i = 1; i < source.events().m_count; ++i)
		FGUI_CHECK(at(source, i).m_type != type::cancel);
	FGUI_CHECK(is(at(source, source.events().m_count - 1), type::mouse_down, 77, 3));
	consumer.frame(source);
	FGUI_CHECK(consumer.m_cancels == 1 && !consumer.m_missed && consumer.m_buttons[0] && !consumer.m_buttons[1] && !consumer.m_keys['W']);
	FGUI_CHECK(source.state().mouse_down[0] && !source.state().mouse_down[1] && source.state().mouse_released[1]);
	source.end_frame();
	source.push(make_button(type::mouse_up, 0, { 77, 3 }));
	source.begin_frame();
	consumer.frame(source);
	FGUI_CHECK(consumer.idle());
	source.end_frame();

	// every fill level, with a button held over the overflow and its up as the event that does not fit
	for (int fill = 0; fill < 2 * static_cast<int>(input_event_capacity); ++fill) {
		c_input full;
		c_consumer reader;
		full.push(make_button(type::mouse_down, 1, { 0, 0 }));
		for (int i = 0; i < fill; ++i)
			full.push(make_key(i & 1 ? type::key_up : type::key_down, 'A'));
		full.push(make_button(type::mouse_up, 1, { 0, 0 }));
		full.push(make_key(type::key_up, 'A'));
		full.begin_frame();
		reader.frame(full);
		FGUI_CHECK(reader.idle() && reader.m_clicks == (reader.m_cancels ? 0 : 1) && reader.m_cancels <= 1);
		full.end_frame();
	}

	// frames that were published but never ended add up
	c_consumer reader;
	for (int i = 0; i < 300; ++i) {
		source.push(make_button(type::mouse_down, 0, { i, 3 }));
		source.push(make_button(type::mouse_up, 0, { i, 3 }));
		source.push(make_key(type::key_down, 'A', i != 0));
		source.begin_frame();
		FGUI_CHECK(source.events().m_count <= input_event_capacity);
	}
	reader.m_next_order = source.events().m_first_order;
	reader.frame(source);
	FGUI_CHECK(reader.m_cancels == 1 && !reader.m_missed && !reader.m_buttons[0]);
}

// an overflow whose cancel is dropped by the next one, before anybody read it
FGUI_TEST(input_event_overflow_twice) {
	for (const int vk : { 'W', 'Q' }) { // held and not held
		for (const bool read : { false, true }) {
			c_input source;
			c_consumer consumer;
			const auto type_text = [&](int count) {
				for (int i = 0; i < count; ++i)
					source.add_text(L'x');
			};

			// two frames that never ended, as after a begin that threw
			source.push(make_button(type::mouse_down, 0, { 1, 1 }));
			source.push(make_key(type::key_down, 'W'));
			type_text(198);
			source.begin_frame();
			type_text(56);
			source.begin_frame();
			FGUI_CHECK(source.events().m_count == input_event_capacity);
			if (read)
				consumer.frame(source);

			type_text(255);
			source.push(make_key(type::key_up, vk));
			source.begin_frame();
			FGUI_CHECK(source.events().m_count == 1 && source.events().m_first_order == 1);
			FGUI_CHECK(is_cancel(at(source, 0), input_cancel::overflow));
			consumer.frame(source);
			FGUI_CHECK(consumer.idle() && !consumer.m_clicks && consumer.m_missed == (read ? 1 : 0));
			source.end_frame();
		}
	}
}

// what reports nothing needs no room
FGUI_TEST(input_event_no_event) {
	const std::pair<const char*, void (*)(c_input&)> pushes[] = {
		{ "up of a key", [](c_input& source) { source.push(make_key(type::key_up, 'Q')); } },
		{ "up of a silent key", [](c_input& source) { source.push(make_key(type::key_up, 'S')); } },
		{ "repeat of a silent key", [](c_input& source) { source.push(make_key(type::key_down, 'S', true)); } },
		{ "repeat of a key", [](c_input& source) { source.push(make_key(type::key_down, 'Q', true)); } },
		{ "polled silent key", [](c_input& source) { source.set_key('S', true); } },
		{ "polled key", [](c_input& source) { source.set_key('H', true); } },
		{ "up of a button", [](c_input& source) { source.push(make_button(type::mouse_up, 0, { 0, 0 })); } },
		{ "up of a silent button", [](c_input& source) { source.push(make_button(type::mouse_up, 1, { 0, 0 })); } },
		{ "polled silent button", [](c_input& source) { source.set_mouse_button(1, true); } },
		{ "polled button", [](c_input& source) { source.set_mouse_button(2, true); } },
	};
	for (const auto& [name, push] : pushes) {
		c_input source;
		source.push(make_key(type::key_down, 'S'));
		source.push(make_button(type::mouse_down, 1, { 0, 0 }));
		source.cancel(input_cancel::focus_loss);
		source.push(make_key(type::key_down, 'H'));
		source.push(make_button(type::mouse_down, 2, { 0, 0 }));
		source.begin_frame();
		source.end_frame();
		for (int i = 0; i < 255; ++i)
			source.add_text(L'x');
		push(source);
		source.begin_frame();
		if (source.events().m_count != 255)
			std::printf("%s: %zu events\n", name, source.events().m_count);
		FGUI_CHECK(source.events().m_count == 255 && is_text(at(source, 0), U'x') && is_text(at(source, 254), U'x'));
		source.end_frame();

		// what is held was not touched
		source.push(make_key(type::key_up, 'H'));
		source.push(make_button(type::mouse_up, 2, { 0, 0 }));
		next_frame(source);
		FGUI_CHECK(source.events().m_count == 2);
	}
}

FGUI_TEST(input_event_polled) {
	c_input source;
	c_consumer consumer;
	bool keys[256]{};
	keys[VK_RETURN] = true;

	// down in the first poll: when it was pressed is not known
	source.set_keys(keys);
	source.begin_frame();
	FGUI_CHECK(source.events().m_count == 0 && source.state().key_pressed[VK_RETURN]);
	keys[VK_RETURN] = false;
	source.set_keys(keys);
	next_frame(source);
	FGUI_CHECK(source.events().m_count == 0);

	keys[VK_SHIFT] = keys[VK_LSHIFT] = keys['A'] = keys[VK_LBUTTON] = true;
	for (int frame = 0; frame < 3; ++frame) {
		source.set_keys(keys);
		source.set_mouse_position({ 4, 5 });
		source.set_mouse_button(0, true);
		next_frame(source);
		consumer.frame(source);
		if (frame) {
			FGUI_CHECK(source.events().m_count == 0 && source.state().mouse_down[0]);
			continue;
		}
		FGUI_CHECK(source.events().m_count == 5);
		FGUI_CHECK(is_key(at(source, 0), type::key_down, VK_SHIFT) && is_key(at(source, 1), type::key_down, 'A'));
		FGUI_CHECK(at(source, 1).m_modifiers == modifier_shift && is_key(at(source, 2), type::key_down, VK_LSHIFT));
		FGUI_CHECK(is(at(source, 3), type::mouse_move, 4, 5) && is(at(source, 4), type::mouse_down, 4, 5));
	}

	// focus loss as exe_demo does it, every frame. once per loss, although nothing was held after the first then it polls again with everything still down
	for (int frame = 0; frame < 3; ++frame) {
		source.clear();
		next_frame(source);
		FGUI_CHECK(source.events().m_count == (frame ? 0u : 1u));
		consumer.frame(source);
	}
	keys[VK_TAB] = true; // alt + tab
	for (int frame = 0; frame < 2; ++frame) {
		source.set_keys(keys);
		source.set_mouse_button(0, true);
		next_frame(source);
		FGUI_CHECK(source.events().m_count == 0 && source.state().mouse_down[0] && source.state().key_down['A']);
	}
	uint8_t bits[64]{};
	source.set_keys_from_bits(bits);
	source.set_mouse_button(0, false);
	next_frame(source);
	FGUI_CHECK(source.events().m_count == 0 && source.state().mouse_released[0]);
	FGUI_CHECK(!consumer.m_clicks && consumer.m_cancels == 1 && consumer.idle());

	source.clear();
	next_frame(source);
	FGUI_CHECK(source.events().m_count == 1 && is_cancel(at(source, 0), input_cancel::cleared));
	consumer.frame(source);
	source.set_keys_from_bits(bits);

	bits[VK_ESCAPE / 4] = 1 << (VK_ESCAPE % 4 * 2);
	source.set_keys_from_bits(bits);
	source.set_mouse_button(0, true);
	source.set_mouse_button(0, false);
	source.set_key('Q', true);
	source.set_key('Q', true);
	source.set_key('Q', false);
	next_frame(source);
	FGUI_CHECK(source.events().m_count == 5 && is_key(at(source, 0), type::key_down, VK_ESCAPE));
	consumer.frame(source);
	FGUI_CHECK(consumer.m_clicks == 1 && consumer.m_keys[VK_ESCAPE]);
}

FGUI_TEST(input_event_baseline) {
	c_input source;
	c_consumer early, late;
	source.push(make_button(type::mouse_down, 0, { 1, 1 }));
	source.push(make_key(type::key_down, VK_RETURN));
	source.begin_frame();
	early.frame(source);

	// starts while both are held. without events there is already something to see
	next_frame(source);
	FGUI_CHECK(source.events().m_buttons == 1 && source.events().m_has_position && source.events().m_position.x == 1);
	late.frame(source);
	FGUI_CHECK(late.m_missed == 1);
	source.push(make_key(type::key_down, VK_RETURN, true));
	source.push(make_key(type::key_up, VK_RETURN));
	source.push(make_button(type::mouse_up, 0, { 1, 1 }));
	next_frame(source);
	early.frame(source);
	late.frame(source);
	FGUI_CHECK(early.m_clicks == 1 && !late.m_clicks && late.idle() && !early.m_missed && late.m_missed == 1);

	// hidden for some frames in the middle of a press
	source.push(make_button(type::mouse_down, 0, { 1, 1 }));
	next_frame(source);
	late.frame(source);
	source.push(make_button(type::mouse_up, 0, { 1, 1 }));
	source.push(make_button(type::mouse_down, 0, { 9, 9 }));
	next_frame(source);
	source.push(make_button(type::mouse_up, 0, { 9, 9 }));
	next_frame(source);
	late.frame(source);
	FGUI_CHECK(!late.m_clicks && late.m_missed == 2 && late.idle());
}

FGUI_TEST(input_event_order) {
	c_input source;
	c_consumer consumer;
	const auto read = [&](size_t count) {
		source.begin_frame();
		FGUI_CHECK(source.events().m_count == count && source.events().m_first_order == consumer.m_next_order);
		consumer.frame(source);
	};
	read(0);
	source.end_frame();

	// moves merged into the last event use up no number, before and after the frame
	source.push(make_button(type::mouse_down, 0, { 1, 1 }));
	source.set_mouse_position({ 2, 2 });
	source.set_mouse_position({ 3, 3 });
	read(2);
	const auto last = at(source, 1).m_order;
	source.set_mouse_position({ 4, 4 });
	source.set_mouse_position({ 5, 5 });
	FGUI_CHECK(source.events().m_count == 2 && is(at(source, 1), type::mouse_move, 3, 3)); // what was read stays
	source.end_frame();
	read(1);
	FGUI_CHECK(at(source, 0).m_order == last + 1);
	source.end_frame();

	// pushed between frames, and inside one
	source.clear();
	read(1);
	source.cancel(input_cancel::source_change);
	source.end_frame();
	source.cancel(input_cancel::focus_loss);
	read(2);
	source.end_frame();
	for (int i = 0; i < 1000; ++i)
		source.add_text(L'x');
	source.begin_frame();
	FGUI_CHECK(source.events().m_first_order == consumer.m_next_order && is_cancel(at(source, 0), input_cancel::overflow));
	consumer.frame(source);
	source.end_frame();
	read(0);
	source.end_frame();
	FGUI_CHECK(!consumer.m_missed);

	// twice without an end: the same list again and what came since behind it
	source.push(make_button(type::mouse_down, 0, { 1, 1 }));
	read(1);
	const auto first = source.events().m_first_order;
	source.push(make_button(type::mouse_up, 0, { 1, 1 }));
	source.begin_frame();
	FGUI_CHECK(source.events().m_count == 2 && source.events().m_first_order == first && !source.events().m_buttons);
	FGUI_CHECK(is(at(source, 0), type::mouse_down, 1, 1) && is(at(source, 1), type::mouse_up, 1, 1));

	// one that read the first list sees old orders, and takes them for missed frames
	c_consumer fresh;
	fresh.m_next_order = first;
	fresh.frame(source);
	FGUI_CHECK(!fresh.m_missed && fresh.m_clicks == 1 && consumer.m_next_order != first);
	source.end_frame();
	fresh.m_next_order = source.events().m_first_order;
	source.begin_frame();
	fresh.frame(source);
	FGUI_CHECK(!fresh.m_missed);
	source.end_frame();
}

FGUI_TEST(input_event_threads) {
	c_input source;
	c_consumer consumer;
	std::thread([&] {
		for (int i = 0; i < 100; ++i) {
			source.push(make_button(type::mouse_down, 0, { i, i }));
			source.push(make_button(type::mouse_up, 0, { i, i }));
		}
	}).join();
	source.begin_frame();
	for (int i = 0; i < 100; ++i)
		FGUI_CHECK(is(at(source, 2 * i), type::mouse_down, i, i) && is(at(source, 2 * i + 1), type::mouse_up, i, i));
	consumer.frame(source);
	source.end_frame();
	FGUI_CHECK(consumer.m_clicks == 100);

	// two sources while frames run. too fast for the frames is allowed, a stuck or invented click is not
	constexpr int clicks = 20000;
	std::atomic<int> running = 2;
	const auto click = [&](int button) {
		for (int i = 0; i < clicks; ++i) {
			source.push(make_button(type::mouse_down, button, { i, button }));
			source.set_key('A' + button, true);
			source.set_key('A' + button, false);
			source.push(make_button(type::mouse_up, button, { i, button }));
			if (i % 64 == 0)
				std::this_thread::yield();
		}
		--running;
	};
	std::thread left(click, 0), right(click, 1);
	try {
		while (running) {
			source.begin_frame();
			consumer.frame(source);
			source.end_frame();
		}
	} catch (...) {
		left.join();
		right.join();
		throw;
	}
	left.join();
	right.join();
	source.begin_frame();
	consumer.frame(source);
	source.end_frame();
	FGUI_CHECK(consumer.idle() && !consumer.m_missed && consumer.m_clicks > 100 && consumer.m_clicks <= 100 + 2 * clicks);
	if (!consumer.m_cancels)
		FGUI_CHECK(consumer.m_clicks == 100 + 2 * clicks);
}

FGUI_TEST(input_event_random) {
	constexpr input_cancel reasons[] = { input_cancel::focus_loss, input_cancel::capture_loss, input_cancel::source_change };
	std::mt19937 random(80248);
	for (int run = 0; run < 200; ++run) {
		c_input source, plain;
		c_consumer consumer;
		bool keys[256]{};
		const auto pick = [&](int count) { return static_cast<int>(random() % count); };
		for (int step = 0; step < 2000; ++step) {
			const int button = pick(5), vk = 'A' + pick(4);
			const vec2i pos(pick(8), pick(8));
			const bool down = pick(2) != 0;
			switch (pick(14)) {
			case 0: case 1: source.push(make_button(down ? type::mouse_down : type::mouse_up, button, pos)); break;
			case 2: case 3: source.push(make_key(down ? type::key_down : type::key_up, vk, pick(2) != 0)); break;
			case 4: source.set_mouse_button(button, down); break;
			case 5: source.set_key(vk, down); break;
			case 6: keys[vk] = down; source.set_keys(keys); break;
			case 7: source.set_mouse_position(pos); break;
			case 8: source.add_scroll(0.5f); break;
			case 9: source.add_text(L'x'); break;
			case 10: source.check_buttons(static_cast<uint8_t>(pick(32))); break;
			case 11: if (!pick(8)) source.clear(); else source.cancel(reasons[pick(3)]); break;
			default:
				// long stalls are part of it
				if (pick(run % 2 ? 4 : 400))
					break;
				source.begin_frame();
				consumer.frame(source);
				source.end_frame();
			}
		}

		// everything is let go, by a source that only states what it sees
		source.set_keys({});
		for (int i = 0; i < 5; ++i)
			source.set_mouse_button(i, false);
		source.begin_frame();
		consumer.frame(source);
		FGUI_CHECK(consumer.idle() && !consumer.m_missed);
		source.end_frame();
	}
}

FGUI_TEST(input_event_frames) {
	if (!owned_worker("input_event_frames"))
		return;
	c_input first, second;
	c_window owned(true, GetCurrentProcessId(), GetModuleHandleW(nullptr), nullptr, first);
	auto backend = std::make_unique<c_null_backend>();
	auto& failing = *backend;
	c_renderer a(std::move(backend), owned, first);
	c_window attached(false, GetCurrentProcessId(), GetModuleHandleW(nullptr), owned.handle, second);
	c_renderer b(std::make_unique<c_null_backend>(), attached, second);
	c_consumer consumer;
	SendMessageW(owned.handle, WM_KILLFOCUS, 0, 0);
	a.begin_frame();
	consumer.frame(first);
	a.end_frame();
	const auto click = [&] {
		SendMessageW(owned.handle, WM_LBUTTONDOWN, MK_LBUTTON, point(3, 4));
		SendMessageW(owned.handle, WM_LBUTTONUP, 0, point(3, 4));
	};

	// a resize skips the drawing of a frame, not its input
	SendMessageW(owned.handle, WM_SIZE, SIZE_RESTORED, point(333, 222));
	FGUI_CHECK(owned.needs_resize());
	click();
	a.begin_frame();
	FGUI_CHECK(!owned.needs_resize() && first.events().m_count == 2);
	consumer.frame(first);
	a.end_frame();
	FGUI_CHECK(first.events().m_count == 0 && consumer.m_clicks == 1);

	// a frame of the other context takes nothing from this one
	click();
	second.set_mouse_position({ 8, 9 });
	b.begin_frame();
	FGUI_CHECK(second.events().m_count == 1 && is(at(second, 0), type::mouse_move, 8, 9));
	a.begin_frame();
	FGUI_CHECK(second.events().m_count == 1 && is(at(second, 0), type::mouse_move, 8, 9));
	b.end_frame();
	FGUI_CHECK(first.events().m_count == 2 && second.events().m_count == 0);
	consumer.frame(first);

	// abandoned and forgotten frames end their events too
	a.abandon_frame();
	FGUI_CHECK(first.events().m_count == 0);
	click();
	a.begin_frame();
	consumer.frame(first);
	click();
	a.begin_frame();
	FGUI_CHECK(first.events().m_count == 2);
	consumer.frame(first);
	a.end_frame();
	FGUI_CHECK(consumer.m_clicks == 4 && !consumer.m_missed);

	// a begin that threw opened no frame, the next one has its events as well
	failing.m_throws = true;
	click();
	bool thrown = false;
	try {
		a.begin_frame();
	} catch (const std::runtime_error&) {
		thrown = true;
	}
	failing.m_throws = false;
	click();
	a.begin_frame();
	FGUI_CHECK(thrown && first.events().m_count == 4);
	consumer.frame(first);
	a.end_frame();
	FGUI_CHECK(consumer.m_clicks == 6 && !consumer.m_missed);

	// SetCapture for the second button sends WM_CAPTURECHANGED as well, that is no loss
	SendMessageW(owned.handle, WM_LBUTTONDOWN, MK_LBUTTON, point(3, 4));
	SendMessageW(owned.handle, WM_RBUTTONDOWN, MK_LBUTTON | MK_RBUTTON, point(3, 4));
	FGUI_CHECK(GetCapture() == owned.handle);
	a.begin_frame();
	FGUI_CHECK(first.events().m_count == 2 && at(first, 1).m_buttons == 3);
	consumer.frame(first);
	a.end_frame();
	FGUI_CHECK(ReleaseCapture());
	a.begin_frame();
	FGUI_CHECK(first.events().m_count == 1 && is_cancel(at(first, 0), input_cancel::capture_loss));
	consumer.frame(first);
	a.end_frame();

	// another source takes over
	click();
	SendMessageW(owned.handle, WM_LBUTTONDOWN, MK_LBUTTON, point(3, 4));
	owned.set_window_input(false);
	owned.set_window_input(false);
	first.set_mouse_button(0, true);
	first.set_mouse_button(0, false);
	a.begin_frame();
	FGUI_CHECK(first.events().m_count == 4 && is_cancel(at(first, 3), input_cancel::source_change));
	consumer.frame(first);
	a.end_frame();
	ReleaseCapture();
	owned.set_window_input(true);

	SendMessageW(owned.handle, WM_LBUTTONDOWN, MK_LBUTTON, point(3, 4));
	SendMessageW(owned.handle, WM_CLOSE, 0, 0);
	FGUI_CHECK(!owned.handle);
	first.begin_frame();
	consumer.frame(first);
	FGUI_CHECK(consumer.idle() && consumer.m_clicks == 7 && is_cancel(at(first, first.events().m_count - 1), input_cancel::source_change));
	first.end_frame();
}

// a message that is being handled while another thread switches its source off
FGUI_TEST(input_event_switch) {
	if (!owned_worker("input_event_switch"))
		return;
	constexpr int rounds = 20000;
	c_input source;
	c_window owned(true, GetCurrentProcessId(), GetModuleHandleW(nullptr), nullptr, source);
	std::atomic<int> started = 0, switched = 0;
	std::thread other([&] {
		for (int round = 1; round <= rounds; ++round) {
			while (started != round)
				YieldProcessor();
			for (int i = round % 256; i; --i)
				YieldProcessor();
			owned.set_window_input(false);
			switched = round;
		}
	});

	int stuck = 0;
	for (int round = 1; round <= rounds; ++round) {
		started = round;
		SendMessageW(owned.handle, WM_LBUTTONDOWN, MK_LBUTTON, point(3, 4));
		while (switched != round)
			YieldProcessor();

		source.begin_frame();
		const auto& events = source.events();
		stuck += (events.m_count ? events.end()[-1].m_buttons : events.m_buttons) != 0;
		source.end_frame();
		owned.set_window_input(true);
		SendMessageW(owned.handle, WM_LBUTTONUP, 0, point(3, 4));
	}
	other.join();
	std::printf("held after the switch: %d of %d\n", stuck, rounds);
	FGUI_CHECK(!stuck);
}

// a closed DX12 window is only hidden while its work may still run
FGUI_TEST(input_event_close_dx12) {
	if (!owned_worker("input_event_close_dx12"))
		return;
	request_dx12_debug();
	c_context context;
	c_consumer consumer;
	FGUI_CHECK(initialize(context, 2));
	auto& source = context.get_input();
	const auto hwnd = context.get_window()->handle;
	SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, point(3, 4));
	context.get_renderer()->begin_frame();
	consumer.frame(source);
	context.get_renderer()->end_frame();
	FGUI_CHECK(consumer.m_buttons[0]);

	SendMessageW(hwnd, WM_CLOSE, 0, 0);
	FGUI_CHECK(IsWindow(hwnd) && !context.get_window()->handle && !GetCapture());
	context.get_renderer()->begin_frame();
	FGUI_CHECK(source.events().m_count && is_cancel(at(source, source.events().m_count - 1), input_cancel::source_change));
	consumer.frame(source);
	context.get_renderer()->end_frame();
	FGUI_CHECK(consumer.idle() && !consumer.m_clicks);

	// what nobody read is still there after the context
	source.push(make_button(type::mouse_down, 0, { 5, 6 }));
	context.shutdown();
	source.begin_frame();
	consumer.frame(source);
	FGUI_CHECK(consumer.m_buttons[0] && !consumer.m_missed);
	source.end_frame();
}

#ifdef _DEBUG
namespace {
	std::atomic<int> allocations = 0;

	int __cdecl count_allocations(int operation, void*, size_t, int, long, const unsigned char*, int) {
		if (operation != _HOOK_FREE)
			++allocations;
		return TRUE;
	}
}
#endif

FGUI_TEST(input_event_allocations) {
#ifndef _DEBUG
	FGUI_SKIP("needs the debug heap");
#else
	const auto source = std::make_unique<c_input>();
	const auto frame = [&](int count) {
		for (int i = 0; i < count; ++i) {
			source->set_mouse_position({ i, i });
			source->push(make_button(type::mouse_down, 0, { i, i }));
			source->push(make_key(type::key_down, 'A', i != 0));
			source->add_text(L'a');
			source->add_scroll(0.25f);
			source->push(make_button(type::mouse_up, 0, { i, i }));
		}
		source->clear();
		source->begin_frame();
		const auto read = source->events().m_count;
		source->end_frame();
		return read;
	};
	frame(200); // the text of the snapshot grows once

	const auto previous = _CrtSetAllocHook(count_allocations);
	size_t read = 0;
	for (int i = 0; i < 100; ++i)
		read += frame(i % 2 ? 200 : 20);
	const int counted = allocations;
	const auto control = std::make_unique<int>(1);
	const int controlled = allocations;
	_CrtSetAllocHook(previous);
	FGUI_CHECK(counted == 0 && controlled > 0 && *control && read > 100);
#endif
}
