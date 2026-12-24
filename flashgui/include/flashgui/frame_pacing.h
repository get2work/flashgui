#pragma once
#include <cstdint>

namespace fgui {
	// what the next frame waits for. of several that wait equally long the last one in this list is named
	enum class frame_pace : uint8_t {
		full,      // nothing, but vsync may still block in Present
		limited,   // m_max_fps
		resting,   // c_renderer::redraw_after
		unfocused,
		covered,
		minimized, // or hidden, or without a client area
		stopped    // the context draws nothing, see get_context_status
	};

	enum class frame_wait : uint8_t {
		automatic, // end_frame waits. for a swapchain of yours and hosted rendering it does not, there this is like manual
		manual     // nothing waits by itself: wait_for_frame, or your own wait with time_to_next_frame
	};

	/*
	* @brief Frames per second, each 0 for no limit or 0.1 to 10000. The lowest that applies counts, vsync included. A window
	* of the library starts with these values, everything else with off().
	*/
	struct s_frame_pacing {
		// exact on average. it ignores messages, only below 10 one brings the next frame after 0.1 s. to slow down use the others
		float m_max_fps = 0.f;

		// a message to the window, wake or the end of the state ends these waits early
		float m_minimized_fps = 10.f;
		float m_covered_fps = 10.f;  // completely, on another virtual desktop or outside of all monitors. seen again within 0.1 s
		float m_unfocused_fps = 0.f;
		frame_wait m_wait = frame_wait::automatic;

		// five numbers in a row say nothing
		s_frame_pacing() noexcept {}

		static s_frame_pacing off() noexcept {
			s_frame_pacing pacing;
			pacing.m_minimized_fps = pacing.m_covered_fps = 0.f;
			return pacing;
		}
	};
}
