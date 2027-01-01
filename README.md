# FlashGUI

A small C++17 GUI library for Direct3D 11 and 12 on Windows, for tools, overlays and your own renderer.

<kbd>C++17</kbd> <kbd>Windows x64</kbd> <kbd>Direct3D 11 / 12</kbd> <kbd><a href="LICENSE">MIT</a></kbd>

<img src="docs/images/example.png" width="1000" alt="The FlashGUI demo gallery: page navigation, a list of profiles, sliders, a stepper, a color field and Save and Revert buttons on a dark theme">

<sub>The gallery pictures are the library's own draw commands painted on the CPU, not screenshots of a window.</sub>

## What it does

| Feature | In short |
| --- | --- |
| **Controls** | Windows, layout, buttons, sliders and ranges (integer or floating point), lists, trees, text fields with optional masking, dialogs, tooltips and notices. Optional: [UI guide](docs/ui.md). |
| **Themes** | Nine presets including Light, in two densities, your own palette, or your own painting of each part. |
| **Custom windows** | Your own title bar, transparency, fullscreen: [windows of the library](docs/public_api.md#windows-of-the-library). |
| **Frame limit** | `set_max_fps`, sleep until something changes, automatic slowdown when minimized or covered: [details](docs/public_api.md#frame-rate-and-slowdown). |
| **Draw batches** | Record with `add_quad`, `add_text`, ..., replay with one `draw_batch` call: [details](docs/public_api.md#draw-batches). |
| **Hosted rendering** | Draw into your own D3D11 context or D3D12 command list: [guide](docs/hosted_rendering.md). |
| **Renderer alone** | Instanced shapes, images and DirectWrite text without the UI. No runtime shader compiler. |

<p>
<img src="docs/images/choices.png" width="410" alt="Combo boxes, a scrolling font list, tabs and a tree with check boxes">
<img src="docs/images/color_picker.png" width="410" alt="An open color picker with a hue bar and hex and RGB fields, beside keyboard shortcut fields">
<br><sub>Combos, lists, tabs and trees; the color picker with shortcut fields.</sub>
</p>
<p>
<img src="docs/images/notices.png" width="410" alt="Info, success, warning and error notifications stacked over a page of buttons and fields">
<img src="docs/images/themes.png" width="410" alt="The same settings group in the Azure, Vermilion, Tundra and Mint themes">
<br><sub>Notifications over a page of the gallery; one panel in four of the themes.</sub>
</p>

## Built with FlashGUI

[Mesh Tool](https://github.com/get2work/rt_meshtool) uses FlashGUI to lay out the controls around the preview and handle mouse and keyboard input.
Mesh Tool renders the 3D model itself and displays the result through `fgui::import_dx11_image`.

<p>
<a href="docs/images/mesh_tool_editor.png"><img src="docs/images/mesh_tool_editor.png" width="48%" alt="Mesh Tool editor with Accessories selected, a 3D model in the center and four accessory options on the right"></a>
<a href="docs/images/mesh_tool_library.png"><img src="docs/images/mesh_tool_library.png" width="48%" alt="Mesh Tool library with Crimson Frost selected, a 3D preview and the model details panel"></a>
<br><sub>Editor and library screenshots from the Mesh Tool v0.1.8 read-only demo.</sub>
</p>

## Quick start

- Windows 10 or 11, Visual Studio 2026 (v145, x64) with a Windows SDK, and vcpkg (only for `directx-headers`).
- A GPU for D3D12 feature level 11_0 with shader model 6.0, or D3D11 feature level 11_0.

```bat
git clone https://github.com/get2work/flashgui
cd flashgui
vcpkg integrate install
MSBuild flashgui.sln /t:flashgui,ui_demo /p:Configuration=Release /p:Platform=x64
```

`x64\Release\ui_demo.exe` shows every control (`--dx11` for Direct3D 11). For your own program, add `flashgui/include`,
use the static runtime (`/MT`) and link `flashgui.lib`, `d3d12`, `dxgi`, `dwrite`, `d3dcompiler` and `dxguid`.
CMake and vcpkg: [build](docs/build.md#visual-studio-cmake-and-vcpkg).

<!--code:readme-->
```cpp
#include <flashgui.h>
#include <flashgui/ui.h>
#include <chrono>
#include <string>

int main() {
	SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
	if (!fgui::initialize()) // Direct3D 12. for 11: initialize_dx11(), <flashgui_dx11.h>
		return 1;
	fgui::render->use_window_dpi();
	{
		fgui::c_ui_context ui; // keep it across frames
		std::string name = "Ada";
		bool animate = true;
		float volume = 75.f;
		int quality = 1;
		fgui::s_rectf place = fgui::s_rectf::from_extent({ 40.f, 40.f }, { 420.f, 230.f });
		auto last = std::chrono::steady_clock::now();
		for (;;) {
			MSG msg{};
			while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
				TranslateMessage(&msg);
				DispatchMessageW(&msg);
			}
			if (!fgui::is_window_alive() || fgui::is_device_lost())
				break;

			const auto now = std::chrono::steady_clock::now();
			fgui::render->begin_frame();
			ui.begin_frame(*fgui::render, std::chrono::duration<float>(now - last).count());
			last = now;
			fgui::s_ui_window_desc desc;
			desc.m_placement = &place;
			if (auto window = ui.window("settings", "Settings", desc)) {
				ui.text_field("name", "Name", name);
				ui.checkbox("animate", "Animate", animate);
				ui.slider("volume", "Volume", volume, { 0.f, 100.f, 1.f, " %" });
				ui.combo("quality", "Quality", quality, { "Draft", "Normal", "Best" });
				ui.button("apply", "Apply"); // .m_activated tells you it was pressed
			}
			ui.end_frame();
			fgui::render->redraw_after(ui.output().m_redraw_after); // sleep until something changes
			fgui::render->end_frame();

			if (!fgui::try_recover() && fgui::get_context_status().m_state == fgui::context_state::terminal)
				break;
		}
	}
	if (fgui::is_device_lost())
		Sleep(1000); // queued work may still run on a software adapter
	fgui::render->wait_for_gpu();
	fgui::render.reset();
	fgui::window.reset();
}
```
<!--/code-->

<img src="docs/images/quick_start.png" width="460" alt="The program's Settings window with a text field, a check box, a slider, a combo box and an Apply button on black">

<a id="hosted-rendering"></a>

## Which mode do I need?

| You want | Use |
| --- | --- |
| A window made by FlashGUI | `initialize()`; FlashGUI presents |
| To draw into a window you made | `initialize(hwnd)`; FlashGUI presents |
| To draw into your swapchain after your own work | `initialize(n, chain, ...)`; you present, then `post_present()` |
| To draw inside your command list, render pass or context | [hosted](docs/hosted_rendering.md); you present |

The D3D11 calls are named `initialize_dx11`, except hosted: `initialize_hosted`.

## Documentation

| Read | For |
| --- | --- |
| [Getting started](docs/getting_started.md) | Initialization, drawing, lifetime, troubleshooting, demos, project layout |
| [UI guide](docs/ui.md) | Every control, layout, themes, coming from ImGui |
| [Input](docs/input.md) | Feeding mouse and keyboard, Win32 provider |
| [Hosted rendering](docs/hosted_rendering.md) | D3D11 and D3D12 examples and the host's rules |
| [Public API](docs/public_api.md) | Every call and its contract |
| [Build](docs/build.md) | MSBuild, CMake, vcpkg, shaders |
| [All documents](docs/README.md) | Architecture, testing, roadmap |

## Status and known limits

FlashGUI is in development. Much of it is tested without a window or on WARP, Microsoft's software renderer:
[what has and has not run](docs/testing.md#ui-cases).

- Optional UI: tried by hand in a real window on one graphics card; most checks use a recording backend.
- Frame limit and slowdown: tried there too. Previous custom title bar, transparency and fullscreen: visible windows on WARP.
- Redesigned Notes: CPU preview only.
- Draw batches: [Debug hosted WARP](docs/handoff.md#draw-batch-checks) passed both API pixel checks at `62802cf`. The DX12 upload check failed there and passed on a separate retest after a fixture fix. [Immediate and mixed draws](docs/testing.md#drawing-mode-regressions) passed on Debug WARP in all four render modes. Image parts have CPU tests; image atlas pixel verification remains open.
- Hosted rendering: mainly WARP, short offscreen runs on one graphics card. No performance figures.
- Text covers U+0020 to U+00FF; other characters show as `?`. No shaping or wrapping in the renderer's `draw_text`.
- Removing the GPU while work is queued can crash at release (seen on WARP): [details](docs/getting_started.md#known-limit-gpu-removal).

## Contributing and license

Issues and pull requests are welcome; keep changes small. After editing HLSL, regenerate
[both shader sets](docs/build.md#regenerating-the-embedded-shaders). MIT license, see [LICENSE](LICENSE).
