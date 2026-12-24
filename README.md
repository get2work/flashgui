# FlashGUI

Small Direct3D 11 and 12 UI renderer + tiny GUI primitives, for overlays, tools and for drawing inside your own renderer.

Includes:
- renderer core (Direct3D 12 by default, Direct3D 11 by opt-in): one instanced quad pass, SDF shapes, images, text rendering via DirectWrite glyph atlases
- [hosted rendering](#hosted-rendering) into your own D3D11 context or D3D12 command list
- [optional UI](docs/ui.md) with windows, layout, the usual controls, popups and notices, in development, not linked unless you use it
- standalone demo (`exe_demo`), UI demo (`ui_demo`) and injector demo (`dll_demo` + `injector_demo`)
- precompiled shaders embedded as byte arrays (SM5 for D3D11, SM6 for D3D12) = no runtime shader compiler required
- font system powered by DirectWrite: system fonts are enumerated automatically and glyph atlases are built on demand

Prerequisites
- Windows 10/11 with a Windows 10/11 SDK (D3D11/D3D12/DXGI/DirectWrite headers & libs)
- Visual Studio 2026 (v145 toolset, x64 workload)
- vcpkg (manifest mode via `vcpkg.json`, the only dependency is `directx-headers` for `d3dx12.h`)
- A GPU with D3D12 feature level 11_0 or higher for the default backend, or D3D11 feature level 11_0 for the opt-in backend (library-owned D3D11 devices fall back to WARP)

Build with Visual Studio / MSBuild
1. Run `vcpkg integrate install` once, open `flashgui.sln`, set the platform to `x64` and build. vcpkg's MSBuild integration installs `directx-headers` into `vcpkg_installed\`, adds its include dir and links its libs (`DirectX-Guids` provides `IID_ID3D12Device` for `d3dx12.h`).
2. From a command line:
   - `MSBuild flashgui.sln /t:Build /p:Configuration=Debug /p:Platform=x64`
   - outputs land in `x64\Debug` (`flashgui.lib`, `exe_demo.exe`, `hosted_demo.exe`, `ui_demo.exe`, `dll_demo.dll`, `injector_demo.exe`)
3. Run:
   - Standalone demo: run `exe_demo` for D3D12, or `exe_demo --dx11` for D3D11. F2 switches its input between the window's messages and a polled `GetAsyncKeyState` source pushed through `set_keys_from_bits`.
   - UI demo: run `ui_demo` for D3D12, or `ui_demo --dx11` for D3D11. It shows every control of the [optional UI](docs/ui.md), draws only when something changes and at most 120 frames per second. Both can be changed on its settings page.
   - Injector demo: `dll_demo` is a DLL for manual injection into a D3D11 or D3D12 process, `injector_demo` injects it (use with caution).

Build with CMake
- CMake builds the static library (same sources, defines, language standard and system libs as `flashgui.vcxproj`) and installs it with a config package. `exe_demo`, `hosted_demo` and `ui_demo` are available behind `-DFLASHGUI_BUILD_EXAMPLES=ON`.
- With vcpkg (toolchain file of a vcpkg root, e.g. the one bundled with Visual Studio):
  ```
  cmake -S . -B build -DCMAKE_TOOLCHAIN_FILE=<vcpkg-root>/scripts/buildsystems/vcpkg.cmake -DVCPKG_TARGET_TRIPLET=x64-windows-static
  cmake --build build --config Release
  cmake --install build --config Release --prefix <prefix>
  ```
  Add `-DVCPKG_MANIFEST_INSTALL=OFF -DVCPKG_INSTALLED_DIR=<repo>/vcpkg_installed` to reuse an existing `vcpkg_installed` instead of installing into the build dir.
- C runtime: CMake's default, the dynamic CRT (`/MD`, `/MDd`), unless `CMAKE_MSVC_RUNTIME_LIBRARY` is set. `-DFLASHGUI_STATIC_RUNTIME=ON` switches to the static CRT (`/MT`, `/MTd`) without a toolchain. The vcpkg toolchain file does not pick the CRT from the triplet in your own builds (only vcpkg's port builds do), so with a `-static` triplet also pass `-DFLASHGUI_STATIC_RUNTIME=ON` or set `CMAKE_MSVC_RUNTIME_LIBRARY`. `flashgui.vcxproj` stays on the static CRT.
- Consumers:
  ```
  find_package(flashgui CONFIG REQUIRED)
  target_link_libraries(app PRIVATE flashgui::flashgui)
  ```
  The installed tree is self-contained: headers are everything under `flashgui/include/`, and `d3d11`, `d3d12`, `dxgi`, `dcomp`, `d3dcompiler`, `dwrite`, `dxguid` and C++17 come with the target. The library works with either CRT, but the consumer has to use the same one it was built with (a mismatch fails to link with `LNK2038 ... RuntimeLibrary`). Install one configuration per prefix, Debug and Release share the library name.

Using flashgui through vcpkg
- `ports/flashgui` is an overlay port: it downloads a tagged source archive of `get2work/flashgui` from GitHub and builds the CMake package. `REF` and `SHA512` in `portfile.cmake` are placeholders until a release is pushed.
1. Release: commit, push and tag it. Keep the tag, `project(flashgui VERSION ...)` in `CMakeLists.txt` and `version-string` in `ports/flashgui/vcpkg.json` in step.
   ```
   git push origin master
   git tag v1.0.0
   git push origin v1.0.0
   ```
2. Hash: in `portfile.cmake` set `REF v1.0.0` and `SHA512 0`, run the install from step 3 once. The download fails and vcpkg prints the archive's actual hash, copy it into `SHA512`. Every new tag needs both updated.
3. Consume it as an overlay port:
   - manifest mode (also the vcpkg bundled with Visual Studio): the consumer's `vcpkg.json` lists `"dependencies": [ "flashgui" ]`, its `vcpkg-configuration.json` has a `default-registry` with a baseline (copy the one from this repo) and `"overlay-ports": [ "<path to flashgui>/ports" ]`. Then `vcpkg install --triplet x64-windows-static` or let the CMake toolchain install it on configure.
   - classic mode (a standalone vcpkg clone, the Visual Studio copy has none): `vcpkg install flashgui:x64-windows-static --overlay-ports=<path to flashgui>/ports`.
   - CMake, configured with `-DCMAKE_TOOLCHAIN_FILE=<vcpkg-root>/scripts/buildsystems/vcpkg.cmake -DVCPKG_TARGET_TRIPLET=<triplet>`:
     ```
     find_package(flashgui CONFIG REQUIRED)
     target_link_libraries(app PRIVATE flashgui::flashgui)
     ```
     With `x64-windows-static` the consumer also needs `set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")` (or the cache variable), CMake's default is the dynamic CRT.
4. While developing, `vcpkg install flashgui --head --overlay-ports=<path to flashgui>/ports` builds the tip of `master` without a REF / SHA512 (classic mode only, so a standalone vcpkg clone).
5. Sharing it wider: either keep a git registry of your own (a repo with `ports/` plus a `versions/` database, consumers add it under `"registries"` in `vcpkg-configuration.json`), or send the port as a PR to `microsoft/vcpkg` so it ships in the default registry.
6. Triplets: `x64-windows-static` (`/MT`), `x64-windows-static-md` and `x64-windows` (`/MD`) all build and pass vcpkg's post-build checks. flashgui is always a static library (`vcpkg_check_linkage(ONLY_STATIC_LIBRARY)`), `x64-windows` just gets a static `flashgui.lib` on the dynamic CRT. x64 only.

Usage
- The library only renders and never looks for a swapchain to hook. `fgui::initialize` selects D3D12:
  - `fgui::initialize(UINT buffer_count = 4)` (`<flashgui.h>`, no D3D types) - standalone: creates the window, device and swapchain itself.
  - `fgui::initialize(const s_window_desc& desc, UINT buffer_count = 4)` (`<flashgui.h>`) - standalone with a window of your choice:
    ```cpp
    fgui::s_window_desc desc;
    desc.m_title = "Notes";
    desc.m_size = { 960.f, 640.f };
    desc.m_min_size = { 330.f, 240.f };
    if (!fgui::initialize(desc)) // or initialize_dx11(desc)
        return 1;
    fgui::set_max_fps(60.f);
    ```
    Frame, buttons, icon, colors, fullscreen, transparency, close request and more: see [windows of the library](docs/public_api.md#windows-of-the-library). `window->set_title(...)` and the like change it later.
  - A window of the library makes only 10 frames per second while it is minimized or covered, a limit is off by default: see [frame rate and slowdown](docs/public_api.md#frame-rate-and-slowdown). Windows of yours are never slowed down unless you ask for it.
  - `fgui::initialize(HWND hwnd, UINT buffer_count = 4, bool per_pixel_alpha = false)` (`<flashgui.h>`) - your window: creates the device and swapchain for a window you own, see below.
  - `fgui::initialize(buffer_count, swapchain, cmd_queue, hwnd = nullptr)` (`<flashgui_dx12.h>`) - external: renders into an `IDXGISwapChain3` the caller owns. No window is created; the hwnd is taken from the swapchain when it is not passed in. The command queue the swapchain was created with is required: `nullptr` returns `false`. It used to be optional; calls that left it out no longer compile. The caller keeps ownership of both objects: the queue is referenced, the swapchain and its back buffers are not held between frames. The real buffer count, size and format come from the swapchain description.
- To opt into D3D11, include `<flashgui_dx11.h>` and pick one of these calls:
  ```cpp
  fgui::initialize_dx11();                 // standalone, default buffer count: 4
  fgui::initialize_dx11(hwnd, 4, true);    // your HWND, with per-pixel alpha
  fgui::initialize_dx11(4, swapchain);     // your D3D11 IDXGISwapChain, no command queue
  ```
  For a D3D11 composition swapchain that has no HWND, pass the window as the third argument (`initialize_dx11(4, swapchain, hwnd)`). Keep the external swapchain alive until flashgui shuts down.
- These calls fill the globals `fgui::render` (`c_renderer`) and `fgui::window` (`c_window`). Each also has an overload with a leading `fgui::c_context&`, which owns its own renderer, window and input, see [explicit contexts](docs/public_api.md#choose-one-initialization-mode). `fgui::get_render_mode()` tells which mode is active. Every frame:
  - `render->begin_frame()`, draw calls, `render->end_frame()`. When flashgui owns the swapchain, `end_frame` presents. For external swapchains, the caller presents and then calls `render->post_present()`.
  - own window with D3D12: also call `fgui::try_recover()` after `end_frame`, see [status and recovery](docs/public_api.md#status-and-recovery).
  - shut down with `render->wait_for_gpu()`, then `render.reset()`, then `window.reset()`. Keep this order: after `window.reset()` the renderer would use a destroyed window. Only the own-window D3D12 mode notices that and skips the frame.
- Rendering into your own window: you already have a window (an overlay you made, a layered popup, anything) and want flashgui to draw into it.

  | | own window | your HWND | your swapchain |
  |---|---|---|---|
  | D3D12 | `initialize(buffer_count)` | `initialize(hwnd, buffer_count, per_pixel_alpha)` | `initialize(buffer_count, swapchain, queue, hwnd)` |
  | D3D11 | `initialize_dx11(buffer_count)` | `initialize_dx11(hwnd, buffer_count, per_pixel_alpha)` | `initialize_dx11(buffer_count, swapchain, hwnd)` |
  | window | flashgui's | yours | yours |
  | device, swapchain (and D3D12 queue) | flashgui's | flashgui's | yours |
  | who presents | `end_frame` | `end_frame` | you, then `post_present()` |
  | resize | follows the window size | client size polled every `begin_frame` | follows the swapchain description |
  | input | the window's messages | you push it | you push it |

  - With your HWND every frame is cleared to transparent black. Frames are skipped while the client area is 0x0 or the window is minimised. The window is never destroyed with the library.
  - `per_pixel_alpha = false` makes a plain hwnd swapchain like the standalone one. `true` makes a composition swapchain with premultiplied alpha and binds it to the window through DirectComposition, so whatever is not drawn shows what lies under the window. You need it for layered windows and for `WS_EX_NOREDIRECTIONBITMAP` windows; without it a layered window shows the cleared black. Tearing is never used with it, `set_vsync` still works.
  - With your own swapchain nothing new is needed: make it a composition swapchain with `DXGI_ALPHA_MODE_PREMULTIPLIED` yourself if you want the transparency.
  - flashgui never sets window styles, position or display affinity. Whether your window is click-through, topmost or excluded from capture (`SetWindowDisplayAffinity` with `WDA_EXCLUDEFROMCAPTURE` and the like) is your own decision, made on your window outside the library.
  - Input is not read from your window: push it into `fgui::input` (a polled key state works for a click-through window), or capture your window with a `c_win32_input` of your own.
  - `hosted_demo/` shows both ways on a click-through topmost layered popup: `hosted_demo a` (your HWND, the default) and `hosted_demo b` (your own device and composition swapchain). END exits.
- External swapchains:
  - Both backends expose `fgui::release_swapchain_buffers()` in `<flashgui.h>` to drop flashgui's references before `ResizeBuffers`, and `fgui::recreate_swapchain_buffers()` to read the new buffer size and format after it succeeds. Use them as a pair (frames in between are skipped). Both backends also follow a plain resize automatically if you don't need the explicit GPU wait. The caller is still responsible for releasing its own references before resizing.
  - a new swapchain needs a re-initialise: `capture_input(false)` on your `c_win32_input` (if any), `render->wait_for_gpu()`, `render.reset()`, `window.reset()`, then initialize with the new swapchain. Shut flashgui down before destroying the old swapchain. An initialization call for the active backend does not rebind; a call for a different backend returns `false`. Shut down before switching backends.
- `fgui::is_window_alive()` is false without an initialized renderer and window, or once the window handle is gone; device loss does not change it. A minimized window is still alive. Closing a standalone D3D12 window hides it and makes this false at once, see [standalone DX12 lifetime](docs/public_api.md#standalone-dx12-lifetime).
- `fgui::is_device_lost()` turns true after a device removal (frames are skipped from then on, nothing is recreated), `fgui::set_vsync(bool)` switches the swapchain FlashGUI owns (own window or your HWND) between sync interval 1 and 0 (tearing when supported).
- Input (`<flashgui/input.h>`): the library takes mouse/keyboard state from whatever you have, window messages, a polled key state (`GetAsyncKeyState`, a kernel key state reader) or a game's input manager. You push into `fgui::input`, the UI reads `fgui::input.state()`.
  - Push: `set_mouse_position(vec2i)` (a `vec2f` rounds), `add_mouse_delta(vec2i)` (raw movement for a locked cursor, added to `mouse_delta` on top of any position change), `set_mouse_button(0..4, down)`, `add_scroll(notches)` (float, fractions carry over), `set_key(vk, down)`, `set_keys(const bool (&)[256])`, `set_keys_from_bits(const uint8_t* bits)`, `add_text(wchar_t / std::wstring_view)`, `set_long_press_threshold(ms)`, `clear()` on focus loss.
  - `set_keys_from_bits` takes 64 bytes in the windows async key state layout (win32k's `gafAsyncKeyState`): key `vk` in byte `vk / 4`, bit `(vk % 4) * 2` is down, the bit above it (toggled) is ignored. A block read from there goes in as is. The mouse buttons in it (`VK_LBUTTON`, ...) only land in `key_down`, push them to `set_mouse_button` as well.
  - Anything not pushed keeps its last state: a polled source pushes everything every frame, a message source only what changed. A device nothing was pushed for stays absent (`has_mouse` / `has_keyboard` false, the mouse sits at 0, 0 with no button down).
  - `render->begin_frame()` publishes once per frame and derives the rest from consecutive snapshots: `mouse_delta`, `mouse_pressed` / `mouse_released`, `mouse_clicked` (released within `long_press_threshold`), `mouse_long_pressed` (once per hold, at the latest in the frame of its release, which is then no click), `key_pressed` / `key_released`, whole `scroll_delta` notches. Per-frame fields last one frame, a press and release between two frames still shows as both edges and a click.
  - Threading: push from any thread at any time before `begin_frame`, each call takes a small lock. Read `state()` on the render thread only, between `begin_frame` and `end_frame`, without a lock.
- Win32 provider (`<flashgui/win32_input.h>`): `win32_input_translate(fgui::input, msg, wparam, lparam)` from any window procedure you own. It reads `WM_CHAR` as UTF-16, so the window has to be a Unicode one (the standalone window is). A host that pumps messages with the A functions (`GetMessageA` / `PeekMessageA` / `DispatchMessageA`, the default of a multi-byte build) gets a Unicode window's `WM_CHAR` narrowed to ANSI on the way, anything outside the code page arrives as `?`.
  - The standalone window feeds it on its own. `window->set_window_input(false)` stops that for a source of your own.
  - A host's window: `c_win32_input`, created with the hwnd after initialise. `capture_input(true)` subclasses the window, `capture_input(false)` before the renderer and window are destroyed. That returns false when the subclass could not be released cleanly (a later subclass still forwards through ours, or a call did not return in time), an injected DLL must then stay loaded.
  - `block_input(mouse, keyboard)` on it, called every frame it is wanted, hides those messages from the host window from the call until the end of the frame after the last call. Button and key ups always pass. On an ANSI host window `WM_CHAR` is converted from the code page of the keyboard layout of the window's thread, which is what Windows narrowed it with (`CP_ACP` for a layout without one). Double-byte characters are taken packed in one message or as lead then trail byte, a UTF-8 character split over several messages is not.
- `render->abandon_frame()` drops a frame that threw between `begin_frame` and `end_frame`, nothing of it is drawn, an external swapchain can be resized right after. It does not wait for the gpu, unless an image or font was unloaded during that frame: with D3D12 (outside hosted mode, which never waits), freeing its texture waits for the queue to go idle.
- Hooked flow (dll_demo):
  - The demo discovers `Present`, `ResizeBuffers` and `ExecuteCommandLists` with throwaway D3D12 objects, then hooks them with MinHook. Discovery needs D3D12 even for a D3D11 host.
  - `Present` checks the host device. D3D11 needs no queue: don't use `D3D11_CREATE_DEVICE_SINGLETHREADED`, and serialize immediate-context access with the overlay's work inside `Present`.
  - D3D12 tries `GetDevice`, then the scanned swapchain slot if the pointer's vtable matches the discovery queue's. If neither works, `Present` passes through until it sees a DIRECT queue submit on the swapchain's device. The most recent qualifying submission since the previous `Present` wins; this still can't prove which same-device queue owns the swapchain. Set `FLASHGUI_SKIP_QUEUE_SLOT=1` in the host to test without the slot.
  - A different swapchain is rebound, a frame that throws is abandoned, and `ResizeBuffers` wraps the original in the release/recreate pair. END stops drawing and gives D3D11 up to one second to release the renderer on `Present`. If no `Present` does so, the unload thread releases it after disabling the hooks and draining calls. This assumes a paused host is not using its immediate context elsewhere. The DLL stays loaded if a callback can't be safely detached.
  - Unloading a hook DLL from inside the host is best-effort; production code usually keeps the module loaded.
  - Injection into other processes can trigger anti-cheat / security detections, only use on trusted targets.

<a id="hosted-rendering"></a>

Hosted rendering
FlashGUI can draw inside a frame you record yourself. You own the device, the command list or context, the targets, submission and presentation; `end_frame_hosted` only adds the UI's draws, and FlashGUI never executes, signals, waits or presents. Status: new, and tested mainly on **WARP, Microsoft's software renderer**. On a graphics card there were only short offscreen tests, on one NVIDIA RTX 4070 Ti. Real GPU removal with D3D11 and performance are untested too.

Which mode to use:

| You want | Use |
| --- | --- |
| an overlay or tool that needs nothing from your renderer | own window, or your HWND |
| the UI in your swapchain, with FlashGUI recording and submitting its own work after yours | your swapchain |
| the UI inside your own command list, render pass or immediate context, or in a target that is no swapchain | hosted |

(`hosted_demo/` is older than this mode: it shows the "your HWND" and "your swapchain" modes.)

Hosted mode always uses an explicit `fgui::c_context`. Draw through `ui.get_renderer()` between begin and end, push input into `ui.get_input()`, pass the target size with every frame, and serialize every call on one context. Calls return an `s_hosted_result`; it converts to `true` for `hosted_status::ok` and `m_error` holds the `HRESULT`. Targets are `R8G8B8A8_UNORM`, `B8G8R8A8_UNORM` or `R10G10B10A2_UNORM` with 1, 2, 4 or 8 samples (quality 0), as far as the device supports them. **sRGB and float targets are refused** (`unsupported_format`); for an sRGB swapchain, pass a UNORM view of the buffer.

D3D11 example. The state of your immediate context is restored by `end_frame_hosted`, and there is nothing to report:
```cpp
#include <d3d11.h>
#include <flashgui_dx11.h>

bool start_ui(fgui::c_context& ui, ID3D11Device* device, ID3D11DeviceContext* immediate) {
	fgui::s_hosted_dx11_config config;
	config.m_device = device;
	config.m_context = immediate;
	return static_cast<bool>(fgui::initialize_hosted(ui, config));
}

// after your scene, before your Present
bool draw_ui(fgui::c_context& ui, ID3D11RenderTargetView* target, UINT width, UINT height) {
	fgui::s_hosted_dx11_frame frame;
	frame.m_target = target;
	frame.m_width = width;
	frame.m_height = height;
	if (!fgui::begin_frame_hosted(ui, frame))
		return false; // minimized or device lost

	fgui::c_renderer& draw = *ui.get_renderer();
	draw.draw_quad({ 16, 16 }, { 240, 48 }, { 0.1f, 0.12f, 0.15f, 0.9f });
	draw.draw_text("Hosted", { 28, 28 }, L"Segoe UI", 16, { 1.f, 1.f, 1.f, 1.f });
	return static_cast<bool>(fgui::end_frame_hosted(ui));
}

bool stop_ui(fgui::c_context& ui) {
	return static_cast<bool>(fgui::shutdown_hosted(ui));
}
```

D3D12 example. D3D12 cannot tell FlashGUI when your GPU is done, so every frame has a ticket that you report:
```cpp
#include <flashgui_dx12.h>

bool start_ui(fgui::c_context& ui, ID3D12Device* device, DXGI_FORMAT target_format) {
	fgui::s_hosted_dx12_config config;
	config.m_device = device;
	config.m_format = target_format;
	config.m_frame_count = 3; // 1..16: your frames in flight times your ui passes per frame
	return static_cast<bool>(fgui::initialize_hosted(ui, config));
}

// the list is an open DIRECT list, the target is in RENDER_TARGET and already holds your scene
fgui::c_hosted_ticket record_ui(fgui::c_context& ui, ID3D12GraphicsCommandList* list,
		D3D12_CPU_DESCRIPTOR_HANDLE target, UINT width, UINT height) {
	fgui::s_hosted_dx12_frame frame;
	frame.m_list = list;
	frame.m_target = target;
	frame.m_width = width;
	frame.m_height = height;
	const auto begun = fgui::begin_frame_hosted(ui, frame);
	if (!begun)
		return {}; // minimized, busy, unreported (a report is missing) or device lost: no ui this frame

	fgui::c_renderer& draw = *ui.get_renderer();
	draw.draw_quad({ 16, 16 }, { 240, 48 }, { 0.1f, 0.12f, 0.15f, 0.9f });
	draw.draw_text("Hosted", { 28, 28 }, L"Segoe UI", 16, { 1.f, 1.f, 1.f, 1.f });
	if (!fgui::end_frame_hosted(ui))
		OutputDebugStringA("the ui was not drawn\n");
	return begun.m_ticket; // report it either way
}

// call after record_ui, once you have set your own state again and recorded the rest of the list
bool submit_ui(fgui::c_context& ui, fgui::c_hosted_ticket ticket, ID3D12CommandQueue* queue,
		ID3D12GraphicsCommandList* list, ID3D12Fence* fence, UINT64 value) {
	if (FAILED(list->Close())) {
		(void)fgui::report_discarded(ui, ticket); // release this list, never close it again
		return false;
	}
	ID3D12CommandList* lists[] = { list };
	queue->ExecuteCommandLists(1, lists);
	if (FAILED(queue->Signal(fence, value))) {
		(void)fgui::report_submitted(ui, ticket, nullptr, 0); // executed, completion unknown
		return false;
	}
	return static_cast<bool>(fgui::report_submitted(ui, ticket, fence, value));
}

// first wait until your queue has finished these lists, then close or release every one of them.
// after a device loss, release your swapchains and your command queue instead of waiting
bool stop_ui(fgui::c_context& ui) {
	(void)fgui::report_idle(ui); // settles frames whose ticket was lost or completion is unknown
	return static_cast<bool>(fgui::shutdown_hosted(ui)); // busy or unreported: something is still open
}
```
An empty ticket (a skipped frame) may be reported like any other; it does nothing.

Rules that are easy to get wrong (D3D12):
- **Report every frame whose begin returned `ok`**, also after a failed end, an abandoned or an empty frame. Use `report_submitted` with your fence, `report_discarded` for lists that never ran and never will, or `report_completed` if you have no fence and know the GPU is done. Unreported frames fill the `m_frame_count` slots, then begin returns `unreported`.
- **Close or release the frame's lists before you report it completed, discarded or idle.** After a failed `Close`, only release the list: closing it again is an error, and it cannot be reset.
- **Wait for your fence before `shutdown_hosted`**, otherwise it returns `busy` and releases nothing.
- **After a device loss, release the last reference to the command queue before you shut FlashGUI down** (`shutdown_hosted`, `context.shutdown()` or the destructor). Swapchains created on that queue hold a reference too. Close or release the unreported lists first.
- **To recover from a device loss**, shut every context on that device down that way before you create the new device. If a context was destroyed, or `context.shutdown()` called, with work still in flight, what it left behind holds the lost device and creating a new one can fail. Close or release its lists, release the command queue, then call `initialize_hosted` once with the lost device and an empty context: it returns `device_lost` and frees what was left. Then release the lost device and create the new one. (This needs a loss reason that FlashGUI counts as confirmed, see [device loss](docs/hosted_rendering_design.md#103-device-loss).)
- **Inside a native render pass** set `frame.m_pass = fgui::hosted_pass::native` and call `record_uploads_hosted(ui, list)` after drawing and before `BeginRenderPass`. If you forget, `end_frame_hosted` still returns `ok`; only its `m_missing_draws` shows that new text and images were not drawn.
- **Set your state again after `end_frame_hosted`:** pipeline, graphics root signature and root arguments, both descriptor heaps (and compute descriptor tables), viewports, scissor rectangles, topology, index buffer, vertex buffers 0 and 1, and, outside a native pass, render targets. Disable predication, variable rate shading, programmable sample positions and view instancing masks before it (predication also before `record_uploads_hosted`); they would affect the UI.
- Run a frame's lists again only if `m_uploads` from `end_frame_hosted` is 0. If one frame uses several lists, execute all of them in recording order, or none.
- All frames of a context go to one DIRECT queue. The device needs shader model 6.0.
- `context.shutdown()` and the destructor do not check: work that cannot be proven finished stays allocated, with a reference to your device. Hosted and standalone D3D12 contexts share a limit of eight per linked copy of FlashGUI (`limit_reached`).
- One hosted context may use 512 MiB (`s_context_config::m_memory_limit`), and nothing new is allocated while earlier contexts still hold 1 GiB (`fgui::set_retention_limit`). Over a limit `initialize_hosted` returns `limit_reached`, new images and fonts are empty, and a frame can miss draws (`m_missing_draws`, `m_dropped_instances`).
- With frame statistics on, `m_presented` is always false in hosted mode, and `m_gpu_missing` grows with every recorded frame, on both APIs: there is no GPU timing.

Linking: one static library holds both backends, so **a host that uses only D3D11 still links `d3d12`, `dxgi`, `dwrite`, `d3dcompiler` and `dxguid`**. In your own Visual Studio project add those five; `d3d11`, `dcomp` and `advapi32` come with the MSBuild library. The CMake target brings all of them.

The full contract is in [hosted.h](flashgui/include/flashgui/hosted.h) and the [hosted rendering design](docs/hosted_rendering_design.md#4-public-api).

Standalone D3D12 lifetime
- This applies when FlashGUI creates the window and uses D3D12, details in [public API](docs/public_api.md#standalone-dx12-lifetime).
- At most eight such contexts exist per linked copy, including ones whose GPU work is still retained; the next `initialize` returns `false`.
- `WM_CLOSE` hides the window at once after something was drawn; it is destroyed when the context shuts down and the GPU is done.
- **If one FlashGUI call has waited 5 seconds for the GPU, drawing stops until `fgui::try_recover()` returns true.** Frames are skipped, the window keeps its last picture and new images and fonts are empty, even if the GPU is fine again a moment later. A program that never calls `try_recover` stays that way until it shuts down. Call it after `end_frame`, on the thread that called `initialize`; when it returns false, sleep a little, because nothing is presented and your loop is not slowed down ([example](docs/public_api.md#status-and-recovery)). The limit is `s_context_config::m_wait_timeout_ms`; time inside `Present` or a driver does not count.
- Some failures are final. `fgui::get_context_status()` then says `context_state::terminal`: shut down and initialize again.
- The time limit also applies in `initialize`, which then returns `false`, and in shutdown. Both then keep what the GPU may still use, possibly until the process exits, and a DLL that contains FlashGUI stays loaded until then.
- One context may use 512 MiB of GPU memory (`m_memory_limit`). An 8192x8192 image or 16 swapchain buffers at 4K do not fit: the image comes back empty, `initialize` returns `false`.
- `fgui::initialize()` without a context always uses these defaults. For a slow software adapter or large images use a `c_context` with your own `s_context_config`.
- **Your window and your swapchain (D3D12) have no time limit:** a GPU that never finishes can block the call forever.
- The time limit and recovery were tested mainly on WARP, Microsoft's software adapter, with only a short run on one graphics card. There, the only refusal at a memory limit was one during setup.
- Shut down on the thread that initialized. A DLL containing FlashGUI can stay loaded after `FreeLibrary`; do not initialize or shut down in `DllMain`.

Known limit: GPU removal
- If the GPU is removed while work is queued, releasing FlashGUI's memory can crash the process. This was reproduced on WARP, also with standalone D3D12; whether hardware does it is unknown, and the retention policy is not decided yet. Hosted hosts avoid it in most cases by releasing their command queue first; standalone mode owns its queue and has no such workaround.
- On a software adapter, wait about a second after a device loss before you shut down, and before a later `initialize` if you shut a context down while it was stopped. That lowers the risk. No delay is proof that the queued work has ended.

Draw API (`c_renderer`)
- Colours are straight alpha `XMFLOAT4`, positions and sizes are integer pixels. The `*_desc` calls (`<flashgui/drawing.h>`) take float logical units with a DPI scale, see [descriptors and DPI](docs/public_api.md#descriptors-and-dpi-p04-implemented).
- Invalid arguments and failed fonts do not throw: the call draws nothing or returns an empty result. Running out of memory can: `draw_*`, `push_clip_rect*`, `get_font` and measuring text by family or descriptor may throw `std::bad_alloc`. If that happens between `begin_frame` and `end_frame`, call `abandon_frame`.
- `draw_quad`, `draw_quad_outline`, `draw_line`, `draw_circle`, `draw_circle_outline` (ellipse inscribed in pos..pos+size), `draw_triangle`, `draw_image`. A negative size on the quads, circles and their outlines spans `pos + size .. pos`.
- `draw_text(text, pos, family, px_size, clr, weight, style)` or `draw_text(text, pos, font_handle, clr)`. Text is UTF-8, `pos` is the top-left of the first line's box (the baseline sits the font's ascent below it), `\n` starts a line, `\t` goes to the next stop of four spaces. Codepoints outside U+0020..U+00FF or missing from the font draw as `?`.
- `measure_text(text, font)` / `measure_text(text, family, px_size, ...)` returns the size of the box `draw_text` fills from `pos`.
- `push_clip_rect` / `pop_clip_rect`, nested clips intersect with their parent.
- Images: `load_image(rgba, w, h)`, `load_image(path)`, `load_image_from_memory(data, size)` return an `image_handle` (empty = failure, `load_image(path)` / `load_image_from_memory` log why), `unload_image` frees it.
- Fonts: `get_font(family, size_px, weight, style)` returns a `font_handle` (empty = failure), `unload_font` frees the atlas, `get_font_families()` lists the installed families.
- `unload_image` / `unload_font` called during a frame take effect after that frame, what was drawn with them still shows.
- `get_fps()`, and opt-in [frame statistics](docs/public_api.md#frame-statistics-flashguiframe_statsh-experimental) (experimental).

Font system
- Fonts are obtained via DirectWrite (`IDWriteFactory2` + the system font collection), which enumerates all fonts installed on the system.
- A glyph atlas (grayscale coverage, U+0020..U+00FF) is rasterised on the first `get_font` for a family/size/weight/style and cached until `unload_font`.
- No external font files or offline baking step is required.

Shader system
- `flashgui/shaders/vertex.hlsl` / `pixel.hlsl` are compiled with DXC (`vs_6_0` / `ps_6_0`) to `quad_vs.cso` / `quad_ps.cso`, then turned into the byte arrays `quad_vs.c/.h` / `quad_ps.c/.h` with `bin2c`. Both tools are in `flashgui/shaders/`.
- To regenerate the D3D12 shaders after editing the HLSL, run `hlsl_to_c_files.bat` from `flashgui/shaders/` (it waits for a key press at the end). The library compiles the `.c` files in and `dx12_shader_loader.h` copies the arrays into `ID3DBlob`s at initialisation, `d3dcompiler.lib` is only linked for `D3DCreateBlob`.
- For D3D11, run `dx11_compile.ps1` from a Windows SDK developer shell (or pass `-fxc <path>`). It compiles the same HLSL with FXC (`vs_5_0` / `ps_5_0`) and writes the include-only `dx11_shaders.h`. Rebuild after regenerating both sets.

Important implementation notes & troubleshooting
- Text rendering:
  - The pixel shader reconstructs UV like: `uv = lerp(inst_uv.xy, inst_uv.zw, quad_pos)`.
  - Glyphs are sampled with a point sampler (s0) at whole-pixel positions, images with a linear one (s1), so packed glyphs do not bleed.
  - If text does not show, check the console for a failed atlas upload and confirm the family name with `get_font_families()`.
- D3D12 descriptor heaps & frame resources (standalone, your HWND and your swapchain):
  - One shader-visible SRV heap with a slot per texture handle; slot 0 is a 1x1 white texture bound for untextured draws, slot 1 a transparent one bound for a texture destroyed while still referenced.
  - One frame resource per back buffer, each with its own fence and a growing instance upload heap; only the frame resource about to be reused is waited on.

Debugging tips
- Enable console output (demo apps already do) and read errors printed to stderr/stdout.
- flashgui never enables the D3D12 debug layer. To use it, call `ID3D12Debug::EnableDebugLayer` before creating any D3D12 device in the process, as the demos do in `_DEBUG` builds (see [public API](docs/public_api.md#debug-layer)).
- For device removed / presentation failures, the library logs the HRESULT and `GetDeviceRemovedReason()`.

Project layout (high level)
- `flashgui/` renderer, window, fonts, D3D11 (`dx11_backend.*`) and D3D12 backend (`dx12_*`: backend, pipeline, frame resources, pso / root signature builders, shader loader), and hosted rendering (`hosted*`, `dx11_hosted_backend.*`, `dx12_hosted_*`)
- `flashgui/include/` public headers (`flashgui.h`, `flashgui_dx11.h`, `flashgui_dx12.h`, `flashgui/*.h`)
- `flashgui/shaders/` HLSL sources, precompiled bytecode and the generated byte arrays
- `exe_demo/` standalone demo app
- `ui_demo/` the optional UI in a window of the library
- `hosted_demo/` rendering into a window the demo owns, through your HWND or your own swapchain
- `dll_demo/` injector-style demo (DLL main + entry thread, swapchain/vtable discovery, MinHook sources)
- `injector_demo/` injects `dll_demo.dll`
- `tests/`, `benchmarks/` test runners and workloads
- `docs/` [documentation index](docs/README.md)
- `cmake/`, `CMakeLists.txt` CMake build and package config, `ports/flashgui` vcpkg port
- `vcpkg.json` dependency manifest for vcpkg

Contributing
- Feel free to open issues or PRs. Keep changes small and focused.
- If you modify shader HLSL sources, regenerate both backends' shader arrays.

License
- MIT, see `LICENSE`.

Contact / help
- For quick help: build in Debug, run the demo, and paste console output/errors into an issue.
