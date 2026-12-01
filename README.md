# FlashGUI

Small Direct3D 11 and 12 overlay renderer + tiny GUI primitives.

Includes:
- renderer core (Direct3D 12 by default, Direct3D 11 by opt-in): one instanced quad pass, SDF shapes, images, text rendering via DirectWrite glyph atlases
- standalone demo (`exe_demo`) and injector demo (`dll_demo` + `injector_demo`)
- precompiled shaders embedded as byte arrays (SM5 for D3D11, SM6 for D3D12) = no runtime shader compiler required
- font system powered by DirectWrite: system fonts are enumerated automatically and glyph atlases are built on demand

Prerequisites
- Windows 10/11 with a Windows 10/11 SDK (D3D11/D3D12/DXGI/DirectWrite headers & libs)
- Visual Studio 2026 (v145 toolset, x64 workload)
- vcpkg (manifest mode via `vcpkg.json`, the only dependency is `directx-headers` for `d3dx12.h`)
- A GPU with D3D12 feature level 12_1 support for the default backend, or D3D11 feature level 11_0 for the opt-in backend (library-owned D3D11 devices fall back to WARP)

Build with Visual Studio / MSBuild
1. Run `vcpkg integrate install` once, open `flashgui.sln`, set the platform to `x64` and build. vcpkg's MSBuild integration installs `directx-headers` into `vcpkg_installed\`, adds its include dir and links its libs (`DirectX-Guids` provides `IID_ID3D12Device` for `d3dx12.h`).
2. From a command line:
   - `MSBuild flashgui.sln /t:Build /p:Configuration=Debug /p:Platform=x64`
   - outputs land in `x64\Debug` (`flashgui.lib`, `exe_demo.exe`, `dll_demo.dll`, `injector_demo.exe`)
3. Run:
   - Standalone demo: run `exe_demo` for D3D12, or `exe_demo --dx11` for D3D11. F2 switches its input between the window's messages and a polled `GetAsyncKeyState` source pushed through `set_keys_from_bits`.
   - Injector demo: `dll_demo` is a DLL for manual injection into a D3D12 process, `injector_demo` injects it (use with caution).

Build with CMake
- CMake builds the static library (same sources, defines, language standard and system libs as `flashgui.vcxproj`) and installs it with a config package. `exe_demo` and `hosted_demo` are available behind `-DFLASHGUI_BUILD_EXAMPLES=ON`.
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
  - `fgui::initialize(HWND hwnd, UINT buffer_count = 4, bool per_pixel_alpha = false)` (`<flashgui.h>`) - your window: creates the device and swapchain for a window you own, see below.
  - `fgui::initialize(buffer_count, swapchain, cmd_queue = nullptr, hwnd = nullptr)` (`<flashgui_dx12.h>`) - external: renders into an `IDXGISwapChain3` the caller owns. No window is created; the hwnd is taken from the swapchain when it is not passed in. Pass the command queue the swapchain was created with: without it the library asks the swapchain (`GetDevice`), which answers `E_NOINTERFACE` on most Windows builds, and initialisation then fails. The caller keeps ownership of both objects: the queue is referenced, the swapchain and its back buffers are not held between frames. The real buffer count, size and format come from the swapchain description.
- To opt into D3D11, include `<flashgui_dx11.h>` and pick one of these calls:
  ```cpp
  fgui::initialize_dx11();                 // standalone, default buffer count: 4
  fgui::initialize_dx11(hwnd, 4, true);    // your HWND, with per-pixel alpha
  fgui::initialize_dx11(4, swapchain);     // your D3D11 IDXGISwapChain, no command queue
  ```
  For a D3D11 composition swapchain that has no HWND, pass the window as the third argument (`initialize_dx11(4, swapchain, hwnd)`). Keep the external swapchain alive until flashgui shuts down.
- Both backends fill the globals `fgui::render` (`c_renderer`) and `fgui::window` (`c_window`). Every frame:
  - `render->begin_frame()`, draw calls, `render->end_frame()`. When flashgui owns the swapchain, `end_frame` presents. For external swapchains, the caller presents and then calls `render->post_present()`.
  - shut down with `render->wait_for_gpu()`, then `render.reset()`, then `window.reset()`.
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
- `fgui::is_window_alive()` checks the active HWND even if the device is lost. A minimized window is still alive.
- `fgui::is_device_lost()` turns true after a device removal (frames are skipped from then on, nothing is recreated), `fgui::set_vsync(bool)` switches the standalone swapchain between sync interval 1 and 0 (tearing when supported).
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
- `render->abandon_frame()` drops a frame that threw between `begin_frame` and `end_frame`, nothing of it is drawn, an external swapchain can be resized right after. It does not wait for the gpu, unless an image or font was unloaded during that frame: with D3D12, freeing its texture waits for the queue to go idle.
- Hooked flow (dll_demo):
  - Swapchain discovery belongs to the demo, not the library: `dll_demo/discovery.cpp` creates a throwaway device, queue, hidden window and swapchain, reads `Present` (vmt slot 8) and `ResizeBuffers` (vmt slot 13) off the `IDXGISwapChain3` vtable and, as a fallback only, scans the swapchain object for the slot holding its command queue.
  - `dllmain.cpp` hooks those two addresses with MinHook and owns the originals (`hooks::o_present`, `hooks::o_resize_buffers`).
  - On the first hooked `Present` the demo asks the swapchain for its command queue (`GetDevice`), falls back to the scanned slot, calls the external `fgui::initialize` and captures the host window with a `c_win32_input`. A `Present` on a different swapchain shuts the renderer down and initialises it again for that one, a frame that throws is abandoned. The `ResizeBuffers` hook wraps the original in the release/recreate pair. END unloads: hooks disabled, in-flight calls drained, input released, renderer and window destroyed. When `capture_input(false)` returned false the DLL stays loaded instead of `FreeLibraryAndExitThread`.
  - Injection into other processes can trigger anti-cheat / security detections, only use on trusted targets.

Draw API (`c_renderer`)
- Colours are straight alpha `XMFLOAT4`, positions and sizes are integer pixels.
- No `draw_*`, `measure_text` or `get_font` call throws, a bad argument or failed font draws nothing / returns 0.
- `draw_quad`, `draw_quad_outline`, `draw_line`, `draw_circle`, `draw_circle_outline` (ellipse inscribed in pos..pos+size), `draw_triangle`, `draw_image`. A negative size on the quads, circles and their outlines spans `pos + size .. pos`.
- `draw_text(text, pos, family, px_size, clr, weight, style)` or `draw_text(text, pos, font_handle, clr)`. Text is UTF-8, `pos` is the top-left of the first line's box (the baseline sits the font's ascent below it), `\n` starts a line, `\t` goes to the next stop of four spaces. Codepoints outside U+0020..U+00FF or missing from the font draw as `?`.
- `measure_text(text, font)` / `measure_text(text, family, px_size, ...)` returns the size of the box `draw_text` fills from `pos`.
- `push_clip_rect` / `pop_clip_rect`, nested clips intersect with their parent.
- Images: `load_image(rgba, w, h)`, `load_image(path)`, `load_image_from_memory(data, size)` return an `image_handle` (0 = failure, `load_image(path)` / `load_image_from_memory` log why), `unload_image` frees it.
- Fonts: `get_font(family, size_px, weight, style)` returns a `font_handle` (0 = failure), `unload_font` frees the atlas, `get_font_families()` lists the installed families.
- `unload_image` / `unload_font` called during a frame take effect after that frame, what was drawn with them still shows.
- `get_fps()`.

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
- D3D12 descriptor heaps & frame resources:
  - One shader-visible SRV heap with a slot per texture handle; slot 0 is a 1x1 white texture bound for untextured draws, slot 1 a transparent one bound for a texture destroyed while still referenced.
  - One frame resource per back buffer, each with its own fence and a growing instance upload heap; only the frame resource about to be reused is waited on.

Debugging tips
- Enable console output (demo apps already do) and read errors printed to stderr/stdout.
- Debug builds enable the D3D12 debug layer on devices created by flashgui, not on external devices.
- For device removed / presentation failures, the library logs the HRESULT and `GetDeviceRemovedReason()`.

Project layout (high level)
- `flashgui/` renderer, window, fonts, D3D11 (`dx11_backend.*`) and D3D12 backend (`dx12_*`: backend, frame resources, pso / root signature builders, shader loader)
- `flashgui/include/` public headers (`flashgui.h`, `flashgui_dx11.h`, `flashgui_dx12.h`, `flashgui/*.h`)
- `flashgui/shaders/` HLSL sources, precompiled bytecode and the generated byte arrays
- `exe_demo/` standalone demo app
- `hosted_demo/` rendering into a window the demo owns, through your HWND or your own swapchain
- `dll_demo/` injector-style demo (DLL main + entry thread, swapchain/vtable discovery, MinHook sources)
- `injector_demo/` injects `dll_demo.dll`
- `cmake/`, `CMakeLists.txt` CMake build and package config, `ports/flashgui` vcpkg port
- `vcpkg.json` dependency manifest for vcpkg

Contributing
- Feel free to open issues or PRs. Keep changes small and focused.
- If you modify shader HLSL sources, regenerate both backends' shader arrays.

License
- MIT, see `LICENSE`.

Contact / help
- For quick help: build in Debug, run the demo, and paste console output/errors into an issue.
