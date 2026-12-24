#pragma once
#include "include/flashgui/ui.h"
#include <bitset>

namespace fgui {
	// 0 to 1. grey has no hue and black no saturation, so a color alone does not tell where it was picked
	struct s_ui_hsv {
		float m_hue = 0.f, m_saturation = 0.f, m_value = 1.f;
	};

	// of one color field. it outlives the popup, so that a grey opens with its hue again
	struct s_ui_picker {
		uint64_t m_id = 0;    // of the popup. 0: free
		uint32_t m_frame = 0; // last call
		s_ui_hsv m_hsv{};
		s_color m_seen{};     // that m_hsv is for. another one comes from the application or was typed
		s_color m_old{};      // from when it opened

		// one change by the square and the bars. it begins with a press or key, and ends when neither is held
		s_color m_start{};
		s_ui_hsv m_start_hsv{};
		bool m_held = false; // at the end of the last call

		// the drag, like s_ui_change but in both directions
		s_rectf m_area{};
		s_pointf m_share{}; // of the area, from the left and the top. not limited to it
		s_pointf m_grab{}, m_down{};
		bool m_moved = false;
	};

	// of one shortcut field, while s_ui_exclusive is its own
	struct s_ui_recording {
		uint64_t m_id = 0;       // 0: free
		uint32_t m_frame = 0;    // last call
		uint8_t m_key = 0;       // the first that went down and is no modifier
		uint8_t m_modifiers = 0; // that went down
		uint8_t m_held = 0;      // that are down now, also from before. beside a key they count, but they take nothing by themselves
		float m_refused = 0.f;   // seconds that the box still says so
	};

	// a member of s_ui_state. two pickers: one can end in the frame in which another begins, and be called after it
	struct s_ui_capture_state {
		s_ui_picker m_pickers[2]{};
		// that, one that begins and ends within the frame, and the one that goes on
		s_ui_recording m_recordings[3]{};

		// buttons that shortcut_pressed told of, until they are released. they stay the program's, which goes on getting the movement
		uint8_t m_shortcut_buttons = 0;
		uint32_t m_shortcut_frame = 0;
		uint8_t m_shortcut_key = 0; // the last key that it told of. its repeats do nothing, also those of Tab

		uint8_t m_down_modifiers = 0; // whose press was seen
		uint8_t m_alone_modifier = 0; // the one of them beside which nothing else was held or pressed
		std::bitset<256> m_down_keys; // the other keys

		// what the keyboard layout writes on its keys. 0: not asked yet
		uint16_t m_signs[256]{};
		const void* m_layout = nullptr;
	};
}
