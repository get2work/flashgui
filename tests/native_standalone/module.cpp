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
	return legacy ? fgui::initialize(2) : fgui::initialize(context, 2);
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

extern "C" __declspec(dllexport) const s_copy_calls* copy_calls() {
	static const s_copy_calls calls{ open, frame, alive, handle, close, std::abort };
	end_crashes();
	return &calls;
}
