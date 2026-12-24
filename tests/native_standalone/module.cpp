#include "module.h"
#include <flashgui.h>

static fgui::c_context context;

static fgui::c_renderer* renderer(bool legacy) {
	return legacy ? fgui::render.get() : context.get_renderer();
}

static fgui::c_window* target(bool legacy) {
	return legacy ? fgui::window.get() : context.get_window();
}

static bool open(bool legacy) {
	if (!(legacy ? fgui::initialize(2) : fgui::initialize(context, 2)))
		return false;
#if __has_include(<flashgui/frame_pacing.h>)
	renderer(legacy)->set_frame_pacing(fgui::s_frame_pacing::off()); // on the private desktop it counts as covered
#endif
	return true;
}

static bool frame(bool legacy) {
	auto* render = renderer(legacy);
	auto* window = target(legacy);
	if (!render || !window)
		return false;
	render->begin_frame();
	render->draw_quad({ 0, 0 }, window->get_size(), { 1.f, 0.f, 0.f, 1.f });
	render->end_frame();
	return true;
}

static bool alive(bool legacy) {
	return legacy ? fgui::is_window_alive() : fgui::is_window_alive(context);
}

static HWND handle(bool legacy) {
	auto* window = target(legacy);
	return window ? window->handle : nullptr;
}

static void close(bool legacy) {
	if (legacy) {
		fgui::render.reset();
		fgui::window.reset();
	} else {
		context.shutdown();
	}
}

#ifdef FGUI_HAS_RECOVERY
static bool recover(bool legacy) {
	return legacy ? fgui::try_recover() : fgui::try_recover(context);
}
#else
static constexpr bool (*recover)(bool) = nullptr;
#endif

extern "C" __declspec(dllexport) const s_copy_calls* copy_calls() {
	static const s_copy_calls calls{ open, frame, alive, handle, close, std::abort, recover };
	end_crashes();
	return &calls;
}
