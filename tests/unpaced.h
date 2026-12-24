#pragma once
#include "test.h"
#include <flashgui_dx11.h>

// on a private desktop every window counts as covered, and the library slows its own down to 10 frames per second then. a test
// that is not about pacing starts them with these
namespace fgui::tests {
	inline bool unpace(c_renderer* renderer) { return renderer && renderer->set_frame_pacing(s_frame_pacing::off()); }
	inline bool unpace(c_context& context) { return unpace(context.get_renderer()); }

	inline bool initialize_unpaced(c_context& context, UINT buffer_count = 4) { return initialize(context, buffer_count) && unpace(context); }
	inline bool initialize_unpaced(UINT buffer_count = 4) { return initialize(buffer_count) && unpace(render.get()); }
	inline bool initialize_unpaced_dx11(c_context& context, UINT buffer_count = 4) { return initialize_dx11(context, buffer_count) && unpace(context); }
	inline bool initialize_unpaced_dx11(UINT buffer_count = 4) { return initialize_dx11(buffer_count) && unpace(render.get()); }
}
