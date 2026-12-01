#pragma once
#include <atomic>
#include <chrono>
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

	/*
	* @brief The library's input, fed by whatever the user has: window messages (win32_input.h), a polled key state
	* (GetAsyncKeyState, a kernel key state reader) or a game's input manager. Push the current state from any thread at any
	* time before begin_frame. Whatever is not pushed keeps its last state, so a polled source pushes everything every frame
	* and a message source only what changed. begin_frame derives the rest: mouse_delta, pressed/released edges, clicks and
	* long presses. A press and release between two frames still show as pressed, released and clicked in the next one.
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

		// virtual key 0..255
		void set_key(int vk, bool down);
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

		void set_long_press_threshold(std::chrono::milliseconds threshold);

		// focus loss: every held key and button is released (released next frame, no click), the mouse position stays
		void clear();

		// merges what was pushed since the last call into state(), c_renderer::begin_frame calls it
		void begin_frame();

		// clears the per-frame fields of state(), c_renderer::end_frame calls it
		void end_frame();

		// render thread only, no lock
		const s_input_state& state() const { return m_state; }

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

		// caller holds m_lock
		void apply_keys(const uint64_t (&down)[4]);

		// written by the sources under m_lock, merged into m_state by begin_frame
		std::mutex m_lock;
		s_pending m_pending;

		s_input_state m_state;
		bool m_has_mouse_pos = false; // m_state.mouse_pos came from a source, so a delta can be taken from it

		std::atomic<uint64_t> m_frame = 0;
	};

	// the library's input, c_renderer::begin_frame publishes it
	extern c_input input;
}
