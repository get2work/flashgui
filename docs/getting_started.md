# Getting started

Initialization, the frame, drawing and the demos. Building and installing: [build](build.md). Exact signatures and
contracts: [public API](public_api.md). Controls: [UI guide](ui.md) and [make your own style](ui.md#themes-scale-and-density). Drawing inside your own renderer:
[hosted rendering](hosted_rendering.md). Input: [input](input.md).

## Initialization and the frame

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
    Frame, buttons, icon, colors, fullscreen, transparency, close request and more: see [windows of the library](public_api.md#windows-of-the-library). `window->set_title(...)` and the like change it later.
  - A window of the library makes only 10 frames per second while it is minimized or covered, a limit is off by default: see [frame rate and slowdown](public_api.md#frame-rate-and-slowdown). Windows of yours are never slowed down unless you ask for it.
  - `fgui::initialize(HWND hwnd, UINT buffer_count = 4, bool per_pixel_alpha = false)` (`<flashgui.h>`) - your window: creates the device and swapchain for a window you own, see below.
  - `fgui::initialize(buffer_count, swapchain, cmd_queue, hwnd = nullptr)` (`<flashgui_dx12.h>`) - external: renders into an `IDXGISwapChain3` the caller owns. No window is created; the hwnd is taken from the swapchain when it is not passed in. The command queue the swapchain was created with is required: `nullptr` returns `false`. It used to be optional; calls that left it out no longer compile. The caller keeps ownership of both objects: the queue is referenced, the swapchain and its back buffers are not held between frames. The real buffer count, size and format come from the swapchain description.
- To opt into D3D11, include `<flashgui_dx11.h>` and pick one of these calls:
  ```cpp
  fgui::initialize_dx11();                 // standalone, default buffer count: 4
  fgui::initialize_dx11(hwnd, 4, true);    // your HWND, with per-pixel alpha
  fgui::initialize_dx11(4, swapchain);     // your D3D11 IDXGISwapChain, no command queue
  ```
  For a D3D11 composition swapchain that has no HWND, pass the window as the third argument (`initialize_dx11(4, swapchain, hwnd)`). Keep the external swapchain alive until flashgui shuts down.
- These calls fill the globals `fgui::render` (`c_renderer`) and `fgui::window` (`c_window`). Each also has an overload with a leading `fgui::c_context&`, which owns its own renderer, window and input, see [explicit contexts](public_api.md#choose-one-initialization-mode). `fgui::get_render_mode()` tells which mode is active. Every frame:
  - `render->begin_frame()`, draw calls, `render->end_frame()`. When flashgui owns the swapchain, `end_frame` presents. For external swapchains, the caller presents and then calls `render->post_present()`.
  - own window with D3D12: also call `fgui::try_recover()` after `end_frame`, see [status and recovery](public_api.md#status-and-recovery).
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

## External swapchains

- Both backends expose `fgui::release_swapchain_buffers()` in `<flashgui.h>` to drop flashgui's references before `ResizeBuffers`, and `fgui::recreate_swapchain_buffers()` to read the new buffer size and format after it succeeds. Use them as a pair (frames in between are skipped). Both backends also follow a plain resize automatically if you don't need the explicit GPU wait. The caller is still responsible for releasing its own references before resizing.
- A new swapchain needs a re-initialise: `capture_input(false)` on your `c_win32_input` (if any), `render->wait_for_gpu()`, `render.reset()`, `window.reset()`, then initialize with the new swapchain. Shut flashgui down before destroying the old swapchain. An initialization call for the active backend does not rebind; a call for a different backend returns `false`. Shut down before switching backends.
- `fgui::is_window_alive()` is false without an initialized renderer and window, or once the window handle is gone; device loss does not change it. A minimized window is still alive. Closing a standalone D3D12 window hides it and makes this false at once, see [standalone DX12 lifetime](public_api.md#standalone-dx12-lifetime).
- `fgui::is_device_lost()` turns true after a device removal (frames are skipped from then on, nothing is recreated), `fgui::set_vsync(bool)` switches the swapchain FlashGUI owns (own window or your HWND) between sync interval 1 and 0 (tearing when supported).

## A frame that throws

- `render->abandon_frame()` drops a frame that threw between `begin_frame` and `end_frame`, nothing of it is drawn, an external swapchain can be resized right after. It does not wait for the gpu, unless an image or font was unloaded during that frame: with D3D12 (outside hosted mode, which never waits), freeing its texture waits for the queue to go idle.

## Draw API (`c_renderer`)

- Colours are straight alpha `XMFLOAT4`, positions and sizes are integer pixels. The `*_desc` calls (`<flashgui/drawing.h>`) take float logical units with a DPI scale, see [descriptors and DPI](public_api.md#descriptors-and-dpi-p04-implemented).
- Invalid arguments and failed fonts do not throw: the call draws nothing or returns an empty result. Running out of memory can: `draw_*`, `push_clip_rect*`, `get_font` and measuring text by family or descriptor may throw `std::bad_alloc`. If that happens between `begin_frame` and `end_frame`, call `abandon_frame`.
- `draw_quad`, `draw_quad_outline`, `draw_line`, `draw_circle`, `draw_circle_outline` (ellipse inscribed in pos..pos+size), `draw_triangle`, `draw_image`. A negative size on the quads, circles and their outlines spans `pos + size .. pos`.
- `draw_text(text, pos, family, px_size, clr, weight, style)` or `draw_text(text, pos, font_handle, clr)`. Text is UTF-8, `pos` is the top-left of the first line's box (the baseline sits the font's ascent below it), `\n` starts a line, `\t` goes to the next stop of four spaces. Codepoints outside U+0020..U+00FF or missing from the font draw as `?`.
- `measure_text(text, font)` / `measure_text(text, family, px_size, ...)` returns the size of the box `draw_text` fills from `pos`.
- `push_clip_rect` / `pop_clip_rect`, nested clips intersect with their parent.
- Images: `load_image(rgba, w, h)`, `load_image(path)`, `load_image_from_memory(data, size)` return an `image_handle` (empty = failure, `load_image(path)` / `load_image_from_memory` log why), `unload_image` frees it.
- Fonts: `get_font(family, size_px, weight, style)` returns a `font_handle` (empty = failure), `unload_font` frees the atlas, `get_font_families()` lists the installed families.
- `unload_image` / `unload_font` called during a frame take effect after that frame, what was drawn with them still shows.
- `get_fps()`, and opt-in [frame statistics](public_api.md#frame-statistics-flashguiframe_statsh-experimental) (experimental).
- Also: rounded quads (`draw_rounded_quad_desc`), [layers](public_api.md#layers), [draw batches](public_api.md#draw-batches) that repeat recorded draws with one call, and [parts of an image](public_api.md#image-parts).

## Fonts and shaders

- Fonts are obtained via DirectWrite (`IDWriteFactory2` + the system font collection), which enumerates all fonts installed on the system.
- A glyph atlas (grayscale coverage, U+0020..U+00FF) is rasterised on the first `get_font` for a family/size/weight/style and cached until `unload_font`.
- No external font files or offline baking step is required.
- The shaders are compiled ahead of time and embedded as byte arrays (SM5 for D3D11, SM6 for D3D12), so no runtime shader compiler is needed. To change them see [regenerating the embedded shaders](build.md#regenerating-the-embedded-shaders).

## Standalone D3D12 lifetime

- This applies when FlashGUI creates the window and uses D3D12, details in [public API](public_api.md#standalone-dx12-lifetime).
- At most eight such contexts exist per linked copy, including ones whose GPU work is still retained; the next `initialize` returns `false`.
- `WM_CLOSE` hides the window at once after something was drawn; it is destroyed when the context shuts down and the GPU is done.
- **If one FlashGUI call has waited 5 seconds for the GPU, drawing stops until `fgui::try_recover()` returns true.** Frames are skipped, the window keeps its last picture and new images and fonts are empty, even if the GPU is fine again a moment later. A program that never calls `try_recover` stays that way until it shuts down. Call it after `end_frame`, on the thread that called `initialize`; when it returns false, sleep a little, because nothing is presented and your loop is not slowed down ([example](public_api.md#status-and-recovery)). The limit is `s_context_config::m_wait_timeout_ms`; time inside `Present` or a driver does not count.
- Some failures are final. `fgui::get_context_status()` then says `context_state::terminal`: shut down and initialize again.
- The time limit also applies in `initialize`, which then returns `false`, and in shutdown. Both then keep what the GPU may still use, possibly until the process exits, and a DLL that contains FlashGUI stays loaded until then.
- One context may use 512 MiB of GPU memory (`m_memory_limit`). An 8192x8192 image or 16 swapchain buffers at 4K do not fit: the image comes back empty, `initialize` returns `false`.
- `fgui::initialize()` without a context always uses these defaults. For a slow software adapter or large images use a `c_context` with your own `s_context_config`.
- **Your window and your swapchain (D3D12) have no time limit:** a GPU that never finishes can block the call forever.
- The time limit and recovery were tested mainly on WARP, Microsoft's software adapter, with only a short run on one graphics card. There, the only refusal at a memory limit was one during setup.
- Shut down on the thread that initialized. A DLL containing FlashGUI can stay loaded after `FreeLibrary`; do not initialize or shut down in `DllMain`.

## Known limit: GPU removal

- If the GPU is removed while work is queued, releasing FlashGUI's memory can crash the process. This was reproduced on WARP, also with standalone D3D12; whether hardware does it is unknown, and the retention policy is not decided yet. Hosted hosts avoid it in most cases by releasing their command queue first; standalone mode owns its queue and has no such workaround.
- On a software adapter, wait about a second after a device loss before you shut down, and before a later `initialize` if you shut a context down while it was stopped. That lowers the risk. No delay is proof that the queued work has ended.

## Implementation notes and troubleshooting

- Text rendering:
  - The pixel shader reconstructs UV like: `uv = lerp(inst_uv.xy, inst_uv.zw, quad_pos)`.
  - Glyphs are sampled with a point sampler (s0) at whole-pixel positions, images with a linear one (s1), so packed glyphs do not bleed.
  - If text does not show, check the console for a failed atlas upload and confirm the family name with `get_font_families()`.
- D3D12 descriptor heaps & frame resources (standalone, your HWND and your swapchain):
  - One shader-visible SRV heap with a slot per texture handle; slot 0 is a 1x1 white texture bound for untextured draws, slot 1 a transparent one bound for a texture destroyed while still referenced.
  - One frame resource per back buffer, each with its own fence and a growing instance upload heap; only the frame resource about to be reused is waited on.

Debugging tips

- Enable console output (demo apps already do) and read errors printed to stderr/stdout.
- flashgui never enables the D3D12 debug layer. To use it, call `ID3D12Debug::EnableDebugLayer` before creating any D3D12 device in the process, as the demos do in `_DEBUG` builds (see [public API](public_api.md#debug-layer)).
- For device removed / presentation failures, the library logs the HRESULT and `GetDeviceRemovedReason()`.
- To report a problem: build in Debug, run the demo and paste the console output into an issue.

## Demos

- Standalone demo: run `exe_demo` for D3D12, or `exe_demo --dx11` for D3D11. F2 switches its input between the window's messages and a polled `GetAsyncKeyState` source pushed through `set_keys_from_bits`.
- UI demo: run `ui_demo` for D3D12, or `ui_demo --dx11` for D3D11. It shows every control of the [optional UI](ui.md), draws only when something changes and at most 120 frames per second. Change both in Settings, or use [Copy C++ style](ui.md#copy-a-style-from-the-demo) there to take a custom look into your application.
- Injector demo: `dll_demo` is a DLL for manual injection into a D3D11 or D3D12 process, `injector_demo` injects it (use with caution).

`hosted_demo` is described under [your own window](#initialization-and-the-frame).

The DLL demo (hooked flow):

- The demo discovers `Present`, `ResizeBuffers` and `ExecuteCommandLists` with throwaway D3D12 objects, then hooks them with MinHook. Discovery needs D3D12 even for a D3D11 host.
- `Present` checks the host device. D3D11 needs no queue: don't use `D3D11_CREATE_DEVICE_SINGLETHREADED`, and serialize immediate-context access with the overlay's work inside `Present`.
- D3D12 tries `GetDevice`, then the scanned swapchain slot if the pointer's vtable matches the discovery queue's. If neither works, `Present` passes through until it sees a DIRECT queue submit on the swapchain's device. The most recent qualifying submission since the previous `Present` wins; this still can't prove which same-device queue owns the swapchain. Set `FLASHGUI_SKIP_QUEUE_SLOT=1` in the host to test without the slot.
- A different swapchain is rebound, a frame that throws is abandoned, and `ResizeBuffers` wraps the original in the release/recreate pair. END stops drawing and gives D3D11 up to one second to release the renderer on `Present`. If no `Present` does so, the unload thread releases it after disabling the hooks and draining calls. This assumes a paused host is not using its immediate context elsewhere. The DLL stays loaded if a callback can't be safely detached.
- Unloading a hook DLL from inside the host is best-effort; production code usually keeps the module loaded.
- Injection into other processes can trigger anti-cheat / security detections, only use on trusted targets.

## Project layout

- `flashgui/` renderer, window, fonts, optional UI (`ui*`), D3D11 (`dx11_backend.*`) and D3D12 backend (`dx12_*`: backend, pipeline, frame resources, pso / root signature builders, shader loader), and hosted rendering (`hosted*`, `dx11_hosted_backend.*`, `dx12_hosted_*`)
- `flashgui/include/` public headers (`flashgui.h`, `flashgui_dx11.h`, `flashgui_dx12.h`, `flashgui/*.h`)
- `flashgui/shaders/` HLSL sources, precompiled bytecode and the generated byte arrays
- `exe_demo/` standalone demo app
- `ui_demo/` the optional UI in a window of the library
- `hosted_demo/` rendering into a window the demo owns, through your HWND or your own swapchain
- `dll_demo/` injector-style demo (DLL main + entry thread, swapchain/vtable discovery, MinHook sources)
- `injector_demo/` injects `dll_demo.dll`
- `tests/`, `benchmarks/` test runners and workloads
- `docs/` [documentation index](README.md), pictures in `docs/images`
- `tools/` source-copy build check and compilation database
- `cmake/`, `CMakeLists.txt` CMake build and package config, `ports/flashgui` vcpkg port
- `vcpkg.json` dependency manifest for vcpkg
