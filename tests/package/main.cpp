#include <flashgui.h>
#include <flashgui_dx11.h>
#include <flashgui_dx12.h>
#include <flashgui/effects.h>
#include <flashgui/path.h>
#include <flashgui/preview.h>
#include <flashgui/text_layout.h>
#include <crtdbg.h>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

static_assert(_MSVC_LANG == 201703L);

static void crash_without_dialogs() {
	SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
	_set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
	std::signal(SIGABRT, [](int) {
		std::fputs("package consumer aborted\n", stderr);
		std::_Exit(4);
	});
#ifdef _DEBUG
	_CrtSetReportHook([](int type, char* message, int*) -> int {
		if (type == _CRT_WARN)
			return FALSE;
		std::fputs(message, stderr);
		std::_Exit(4);
	});
#endif
}

int main() {
	crash_without_dialogs();
	// link both backends without creating a window or device
	if (fgui::initialize_dx11(2u, static_cast<IDXGISwapChain*>(nullptr)))
		return 1;
	if (fgui::initialize(2u, static_cast<IDXGISwapChain3*>(nullptr), nullptr))
		return 2;
	// and both hosted ones
	fgui::c_context hosted;
	if (fgui::initialize_hosted(hosted, fgui::s_hosted_dx11_config{}).m_status != fgui::hosted_status::invalid_argument)
		return 3;
	if (fgui::initialize_hosted(hosted, fgui::s_hosted_dx12_config{}).m_status != fgui::hosted_status::invalid_argument)
		return 5;

	fgui::c_curve_builder builder;
	std::vector<fgui::s_pointf> contour;
	fgui::s_path_mesh mesh;
	if (!builder.quadratic(contour, {}, { 4, 8 }, { 8, 0 }) || !fgui::fill_path({ contour }, fgui::fill_rule::even_odd, mesh) ||
		mesh.m_indices.empty() || mesh.m_indices.size() % 3 || mesh.m_bounds.width() != 8 || mesh.m_bounds.height() != 4)
		return 6;
	const auto indices = mesh.m_indices;
	contour.resize(fgui::c_curve_builder::max_points + 1);
	if (fgui::fill_path({ contour }, fgui::fill_rule::even_odd, mesh) || mesh.m_indices != indices)
		return 7;

	const auto layout = fgui::c_text_layout::create("e\xcc\x81");
	if (!layout || layout->clusters().size() != 1 || layout->clusters().front().m_end != 3)
		return 8;
	for (auto affinity : { fgui::text_affinity::leading, fgui::text_affinity::trailing })
		if (layout->caret(1, affinity) || !layout->caret(3, affinity))
			return 9;

	fgui::s_effect_image gradient;
	if (!fgui::linear_gradient(2, 1, { 0.5f, 0.5f }, { 1.5f, 0.5f }, { { 0, { 1, 0, 0 } }, { 1, { 0, 0, 1 } } }, gradient) ||
		gradient.m_pixels != std::vector<std::uint8_t>{ 255, 0, 0, 255, 0, 0, 255, 255 })
		return 10;

	fgui::s_preview_mesh model;
	fgui::c_model_preview preview;
	if (!fgui::parse_preview_obj("v -1 -1 0\nv 1 -1 0\nv 0 1 0\nf 1 2 3\n", model) ||
		!preview.render(model, {}, 16, 16) || preview.pick(8, 8) != 0u)
		return 11;

	fgui::s_image_desc image;
	image.m_bounds = fgui::s_rectf::from_edges(0, 0, 16, 8);
	image.m_rotation_radians = 0.5f;
	fgui::c_draw_batch batch;
	const auto item = batch.add_image(image);
	image.m_rotation_radians = -0.5f;
	if (!item || !batch.set_image(item, image) || batch.size() != 1)
		return 12;

	return fgui::render || fgui::window || fgui::is_window_alive() || fgui::is_device_lost();
}
