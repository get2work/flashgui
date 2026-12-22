#include <flashgui.h>
#include <flashgui_dx11.h>
#include <flashgui_dx12.h>

static_assert(_MSVC_LANG == 201703L);

int main() {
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
		return 4;
	return fgui::render || fgui::window || fgui::is_window_alive() || fgui::is_device_lost();
}
