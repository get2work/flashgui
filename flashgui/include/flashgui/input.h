#pragma once
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include "vec2.h"

namespace fgui {
	// Input states, published once per frame by c_input::begin_frame (read them on the render thread)
	struct s_input_state {
		vec2i mouse_pos;
		vec2i mouse_delta; // mouse_pos minus the last published one, plus whatever add_mouse_delta pushed
		bool mouse_down[5] = {};    // left, right, middle, backbutton, forwardbutton

		// time of the press, used for long press detection
		std::chrono::steady_clock::time_point mouse_down_time[5] = {};

		bool mouse_pressed[5] = {};  // true for one frame
		bool mouse_released[5] = {}; // true for one frame
		bool mouse_clicked[5] = {}; // true for one frame: pressed and released within long_press_threshold
		bool mouse_long_pressed[5] = {}; // true for one frame once a button is held for long_press_threshold (at the latest in the frame of its release), that release is no click
		int scroll_delta = 0; // whole notches this frame, fractions carry over to the next

		bool key_down[256] = {};
		bool key_pressed[256] = {};  // true for one frame
		bool key_released[256] = {}; // true for one frame

		// Text input buffer (characters typed this frame)
		std::wstring text_input;

		// false until a source pushed anything for that device. a keyboard-only source leaves the mouse at 0, 0 with no button down
		bool has_mouse = false;
		bool has_keyboard = false;

		std::chrono::milliseconds long_press_threshold = std::chrono::milliseconds(500);
	};

	enum class input_event_type : uint8_t {
		none,
		mouse_move,
		mouse_down,
		mouse_up,
		wheel,
		key_down,
		key_up,
		text,
		cancel
	};

	// why everything that was held ended without a release
	enum class input_cancel : uint8_t {
		none,
		focus_loss,
		capture_loss,  // another window took the mouse. ends the buttons, keys stay held
		cleared,       // c_input::clear
		overflow,      // more than input_event_capacity events without a frame, the unread ones are gone
		source_change, // the source was switched or detached, or its window destroyed
		lost_release   // a button went up where the source could not see it. ends the buttons, keys stay held
	};

	enum input_modifier : uint8_t {
		modifier_shift = 1,
		modifier_ctrl = 2,
		modifier_alt = 4,
		modifier_super = 8
	};

	constexpr size_t input_event_capacity = 256;

	// one change, with what was true right after it
	struct s_input_event {
		uint64_t m_order = 0; // one more than the event before it, across frames too
		std::chrono::steady_clock::time_point m_time; // of the push
		vec2i m_position;     // client pixels
		vec2f m_wheel;        // wheel: notches with fractions, y away from the user, x to the right
		char32_t m_codepoint = 0; // text: one printable code point
		input_event_type m_type = input_event_type::none;
		input_cancel m_cancel = input_cancel::none;
		uint8_t m_button = 0; // mouse_down and mouse_up, the order of s_input_state::mouse_down
		uint8_t m_key = 0;    // key_down and key_up, a virtual key
		uint8_t m_modifiers = 0; // input_modifier bits
		uint8_t m_buttons = 0; // bit per held button
		bool m_repeat = false; // key_down of a key that is held already
		bool m_has_position = false; // false until a source pushed one
	};

	// the events of one frame, oldest first
	struct s_input_events {
		const s_input_event* m_data = nullptr;
		size_t m_count = 0;

		// before the first event. the next frame starts with m_first_order + m_count, any other value means missed frames
		uint64_t m_first_order = 1;
		vec2i m_position;
		bool m_has_position = false;
		uint8_t m_buttons = 0;

		const s_input_event* begin() const { return m_data; }
		const s_input_event* end() const { return m_data + m_count; }
	};

	/*
	* @brief The library's input, fed by whatever the user has: window messages (win32_input.h), a polled key state
	* (GetAsyncKeyState, a kernel key state reader) or a game's input manager. Push the current state from any thread at any
	* time before begin_frame. Whatever is not pushed keeps its last state, so a polled source pushes everything every frame
	* and a message source only what changed. begin_frame derives the rest: mouse_delta, pressed/released edges, clicks and
	* long presses. A press and release between two frames still show as pressed, released and clicked in the next one.
	* events() has the same input in order. There every down ends with one up or with a cancel, which is no release. What is
	* still held after a cancel stays silent until it was released, or until push reports a new press of it. set_mouse_button
	* and set_key only state what is down, so they need an up first: a message handler that uses them loses the next press of
	* Alt after every alt + tab. Use push there.
	*/
	class c_input {
	public:
		// client area pixels, a vec2f rounds
		void set_mouse_position(vec2i pos);

		// raw movement from a source with a locked cursor (a game's input manager), added to mouse_delta on top of any position change
		void add_mouse_delta(vec2i delta);

		// 0..4, the order of s_input_state::mouse_down
		void set_mouse_button(int button, bool down);

		// positive is away from the user, a WM_MOUSEWHEEL delta / WHEEL_DELTA. nan and infinity are ignored
		void add_scroll(float notches);

		// positive is to the right. events only, s_input_state has no field for it
		void add_scroll_horizontal(float notches);

		// virtual key 0..255
		void set_key(int vk, bool down);

		// the first whole snapshot, and the first after a cancel that ended the keys, is a baseline for events(): what is down in
		// it was not pressed just now
		void set_keys(const bool (&down)[256]);

		/*
		* @param bits - 64 bytes, 2 bits per virtual key: vk sits in byte vk / 4, bit (vk % 4) * 2 is down, the bit above it
		* (toggled) is ignored. The layout of the windows async key state (win32k's gafAsyncKeyState), so a block read from
		* there goes in as is.
		* @brief Sets all 256 keys. VK_LBUTTON, VK_RBUTTON, VK_MBUTTON and VK_XBUTTON1/2 only land in key_down, push them to
		* set_mouse_button for the mouse.
		*/
		void set_keys_from_bits(const uint8_t* bits);

		// printable characters, they go to text_input. a surrogate pair pushed one wchar_t at a time lands in one frame
		void add_text(wchar_t ch);
		void add_text(std::wstring_view text);

		/*
		* @param event - m_type and its fields, m_position with m_has_position, m_modifiers for keys that were never pushed.
		* The rest is filled in here. Invalid ones are ignored.
		* @brief For a source that gets messages, not states: a down is a new press, also of what is silent since a cancel. If
		* events() has the button as held already, its release was lost and a cancel comes first. A key that is held already
		* repeats, with or without m_repeat, and with m_repeat one that is not held stays silent. Reaches state() like the
		* function for that device. A cancel does not, see cancel.
		*/
		void push(const s_input_event& event);

		/*
		* @param held - bit per button, the order of s_input_state::mouse_down.
		* @brief For a source that knows which buttons are down without an edge: if events() reported more, their release was
		* lost and a cancel ends them. state() stays as it is.
		*/
		void check_buttons(uint8_t held);

		void set_long_press_threshold(std::chrono::milliseconds threshold);

		// focus loss: every held key and button is released (released next frame, no click), the mouse position stays. events()
		// gets a cancel instead of releases
		void clear();

		// clear with the reason that events() reports, also if nothing is held. the same reason again counts once the source
		// pushed something in between
		void clear_for(input_cancel reason);

		// ends what is held for events() only, state() stays as it is
		void cancel(input_cancel reason);

		// merges what was pushed since the last call into state(), c_renderer::begin_frame calls it
		void begin_frame();

		// clears the per-frame fields of state(), c_renderer::end_frame calls it
		void end_frame();

		// render thread only, no lock
		const s_input_state& state() const { return m_state; }

		// render thread only, no lock. valid from begin_frame to end_frame, also in a frame that is skipped or abandoned
		const s_input_events& events() const { return m_events; }

		// frames ended so far
		uint64_t get_frame() const { return m_frame; }
	private:
		struct s_pending {
			vec2i mouse_pos;
			bool has_mouse_pos = false;
			vec2i mouse_delta; // add_mouse_delta since the last begin_frame
			bool mouse_down[5] = {};
			std::chrono::steady_clock::time_point mouse_down_time[5] = {};
			bool mouse_pressed[5] = {};
			bool mouse_released[5] = {};
			bool mouse_clicked[5] = {};
			bool mouse_long_pressed[5] = {}; // released past the threshold before a begin_frame saw it
			bool long_press_reported[5] = {};
			double scroll = 0.0; // summed in a float, 120 x 1/120 stayed short of a notch

			// bit vk % 64 of word vk / 64
			uint64_t key_down[4] = {};
			uint64_t key_pressed[4] = {};
			uint64_t key_released[4] = {};

			std::wstring text;
			wchar_t high_surrogate = 0; // waits for its low half
			bool has_mouse = false;
			bool has_keyboard = false;
			std::chrono::milliseconds long_press_threshold = std::chrono::milliseconds(500);
		};

		// what the events said so far, and what they did not say yet
		struct s_event_source {
			s_input_event m_unread[input_event_capacity];
			s_input_events m_next; // of m_unread, but without the pointer
			uint64_t m_order = 1;  // of the next event
			vec2i m_position;
			bool m_has_position = false;

			// reported down, and down but silent since a cancel or a baseline
			uint8_t m_buttons = 0;
			uint8_t m_silent_buttons = 0;
			uint64_t m_keys[4] = {};
			uint64_t m_silent_keys[4] = {};
			bool m_has_baseline = false;

			uint8_t m_modifiers = 0; // from the last push
			input_cancel m_last_cancel = input_cancel::none; // the source said nothing since
		};

		// callers hold m_lock
		void apply_position(vec2i pos);
		void apply_button(int button, bool down);
		void apply_scroll(float notches);
		void apply_key(int vk, bool down);
		void apply_keys(const uint64_t (&down)[4]);
		void apply_text(char32_t codepoint);
		void release_all();

		bool merge(const s_input_event& event);
		void report(s_input_event event);
		void make_room();
		void report_position(vec2i pos);
		void report_button(int button, bool down, bool new_press);
		void report_key(int vk, bool down, bool new_press, bool repeat = false);
		void report_keys(const uint64_t (&down)[4]);
		void report_wheel(vec2f notches);
		void report_text(char32_t codepoint);
		void report_cancel(input_cancel reason);
		void report_overflow();
		void publish_events();
		uint8_t modifiers() const;

		// written by the sources under m_lock, merged into m_state and m_events by begin_frame
		std::mutex m_lock;
		s_pending m_pending;
		s_event_source m_source;

		s_input_state m_state;
		bool m_has_mouse_pos = false; // m_state.mouse_pos came from a source, so a delta can be taken from it

		s_input_event m_published[input_event_capacity];
		s_input_events m_events;

		std::atomic<uint64_t> m_frame = 0;
	};

	// the library's input, c_renderer::begin_frame publishes it
	extern c_input input;
}
