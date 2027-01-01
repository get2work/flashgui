# FlashGUI public API

**2026-12-21 · `5886689` plus the pre-existing README and integration-demo edits; updated 2026-12-22 for the merged slice 1a, DX11 hosted and required DX12 queue changes, 2026-12-23 for the DX12 time and memory limits.**
This is a source reference, not a runtime or compilation report. Signatures below
are in `fgui` or the indicated class; `text` blocks show declarations, not code
to redeclare. Only the [last section](#proposals-and-migration) describes future APIs.

## Headers and owners

Use `flashgui/include` as the include root. Target C++17 in consumers, and match
the library's CRT and build configuration. The implementation uses a newer
language mode. See [build](build.md) and [architecture](architecture.md).

| Header | Current surface |
| --- | --- |
| [flashgui.h](../flashgui/include/flashgui.h) | Default DX12 standalone and host-window creation, shared lifecycle, renderer, window, input and Win32 provider. No native D3D device argument, but Windows, DirectWrite and DirectXMath types are visible. |
| [flashgui_dx12.h](../flashgui/include/flashgui_dx12.h) | Includes the umbrella and `flashgui/hosted.h`; adds external DX12 initialization and the DX12 hosted calls `initialize_hosted`, `begin_frame_hosted`, `record_uploads_hosted` and `report_submitted`. |
| [flashgui_dx11.h](../flashgui/include/flashgui_dx11.h) | Includes the umbrella and `flashgui/hosted.h`; adds DX11 initialization, [standalone image import](#standalone-dx11-images) and the DX11 hosted calls `initialize_hosted` and `begin_frame_hosted`. |
| [flashgui/renderer.h](../flashgui/include/flashgui/renderer.h), [flashgui/window.h](../flashgui/include/flashgui/window.h) | `c_renderer`, `c_window`. |
| [flashgui/window_desc.h](../flashgui/include/flashgui/window_desc.h), [flashgui/frame_pacing.h](../flashgui/include/flashgui/frame_pacing.h) | `s_window_desc`, `s_window_state`, `s_window_region`; `s_frame_pacing`. Included by the two above. See [Windows of the library](#windows-of-the-library) and [Frame rate and slowdown](#frame-rate-and-slowdown). |
| [flashgui/vec2.h](../flashgui/include/flashgui/vec2.h), [flashgui/handles.h](../flashgui/include/flashgui/handles.h), [flashgui/draw_list.h](../flashgui/include/flashgui/draw_list.h) | Vectors, handles, `s_context_config`, context status and retention statistics, rectangle and exposed command data. |
| [flashgui/draw_batch.h](../flashgui/include/flashgui/draw_batch.h) | `c_draw_batch`, `c_batch_item`: draws that are described once and repeated; see [Draw batches](#draw-batches). |
| [flashgui/drawing.h](../flashgui/include/flashgui/drawing.h) | Float `s_pointf`, `s_rectf`, `s_color`, `pixel_snap`, the `s_*_desc` records and `s_text_metrics`; see [Descriptors and DPI](#descriptors-and-dpi-p04-implemented). |
| [flashgui/input.h](../flashgui/include/flashgui/input.h), [flashgui/win32_input.h](../flashgui/include/flashgui/win32_input.h) | `c_input`, `s_input_state`, `s_input_events`, `input`, message translation and `c_win32_input`. |
| [flashgui/frame_stats.h](../flashgui/include/flashgui/frame_stats.h) | Experimental opt-in `s_frame_stats`; see [Frame statistics](#frame-statistics-flashguiframe_statsh-experimental). |
| [flashgui/ui.h](../flashgui/include/flashgui/ui.h), [flashgui/ui_style.h](../flashgui/include/flashgui/ui_style.h) | Optional UI, in development: `c_ui_context`, controls, style. Not in the umbrella; see [Optional UI](#ui). |
| [flashgui/hosted.h](../flashgui/include/flashgui/hosted.h) | Hosted rendering calls, results and tickets for DX11 and DX12; see [Hosted rendering](#hosted-rendering). |

These are all 18 public headers; `tests/header_checks.py` compiles each alone as C++17. Everything else under `flashgui/` (backends, fonts, `image_decoder.h`, `ansi_input.h`, `mouse_capture.h`, the private `frame_stats.h`) is private and not installed.

`fgui::render` and `fgui::window` are owning `std::unique_ptr<c_renderer>` and
`std::unique_ptr<c_window>`. Check initialization before dereferencing. Do not
move them out, replace them independently or retain pointers through reset.
`fgui::input` is a separate `c_input` object, not a pointer and not recreated by
resetting the other two. Serialize rendering, asset access, resize and teardown;
the ability to push input from multiple threads does not extend to drawing.

## Standalone example (C++17)

This program owns the single FlashGUI lifetime. It draws a background explicitly,
uses a cached font, reads one input snapshot and exits on Escape or window close.
Check the installed family on your system. The catch path discards a still-open
frame, not any already submitted work.

```cpp
#include <flashgui.h>

int main() {
	if (!fgui::initialize())
		return 1;

	int result = 0;
	try {
		const auto font = fgui::render->get_font(L"Segoe UI", 16);
		if (!font)
			result = 1;

		bool running = font != 0;
		while (running) {
			MSG msg{};
			while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
				if (msg.message == WM_QUIT) {
					running = false;
					break;
				}
				TranslateMessage(&msg);
				DispatchMessageW(&msg);
			}
			if (!running || !fgui::is_window_alive() || fgui::is_device_lost())
				break;

			fgui::render->begin_frame();
			const auto& in = fgui::input.state();
			running = !in.key_pressed[VK_ESCAPE];
			fgui::render->draw_quad({ 0, 0 }, fgui::window->get_size(), { 0.08f, 0.09f, 0.1f, 1.f });
			fgui::render->push_clip_rect({ 16, 16 }, { 240, 40 });
			fgui::render->draw_text("Press Escape to close", { 24, 24 }, font, { 1.f, 1.f, 1.f, 1.f });
			fgui::render->pop_clip_rect();
			fgui::render->end_frame();

			// after a long wait for the GPU, standalone DX12 draws again only through this call
			if (!fgui::try_recover()) {
				if (fgui::get_context_status().m_state == fgui::context_state::terminal)
					break;
				Sleep(10);
			}
		}
		if (fgui::is_device_lost())
			Sleep(1000); // software adapter: queued work may still run
		if (fgui::get_context_status().m_state != fgui::context_state::healthy)
			result = 1;
	} catch (...) {
		fgui::render->abandon_frame();
		result = 1;
	}

	fgui::render->wait_for_gpu();
	fgui::render.reset();
	fgui::window.reset();
	return result;
}
```

Reset releases remaining assets. For standalone DX11, include `<flashgui_dx11.h>`
and use `fgui::initialize_dx11()` instead. See [exe_demo](../exe_demo/winmain.cpp)
for a larger drawing workload.

## Choose one initialization mode

```text
bool initialize(UINT buffer_count = 4);
bool initialize(const s_window_desc& desc, UINT buffer_count = 4);
bool initialize(HWND hwnd, UINT buffer_count = 4, bool per_pixel_alpha = false);
bool initialize(UINT buffer_count, IDXGISwapChain3* swapchain,
                ID3D12CommandQueue* cmd_queue, HWND in_hwnd = nullptr);

bool initialize_dx11(UINT buffer_count = 4);
bool initialize_dx11(const s_window_desc& desc, UINT buffer_count = 4);
bool initialize_dx11(HWND hwnd, UINT buffer_count = 4, bool per_pixel_alpha = false);
bool initialize_dx11(UINT buffer_count, IDXGISwapChain* swapchain, HWND hwnd = nullptr);
```

- **Standalone:** FlashGUI creates the window, device and swapchain, with `desc` a window
  [of your choice](#windows-of-the-library). Pump Unicode messages on the window thread. Both backends present. P03-002.b contract: each
  active frame, even an empty one, starts with a transparent black clear of the
  owned target before any draw (both backends; standalone DX12 was
  previously undefined, fixed by accepted P03-002.b). Draw a full background if you need an
  opaque result.
- **Your HWND:** pass a valid window you keep alive and pump. FlashGUI creates
  the graphics objects, polls the client size, skips empty/minimized clients,
  clears transparent black and presents. It does not own the window, styles or
  input. Use `fgui::initialize(hwnd, 4, true)` for premultiplied DirectComposition
  output, e.g. for a layered or `WS_EX_NOREDIRECTIONBITMAP` window. `false` uses a
  plain HWND chain. The second argument is a **count**, not the alpha flag.
  Use a valid flip-chain count (2–16; DX11 checks explicitly).
- **Your swapchain:** the count argument is required but the actual buffers win.
  Keep the chain, HWND and host graphics objects valid until shutdown. The chain
  is borrowed, not kept alive by FlashGUI. Neither clear nor present is automatic;
  the owned-only clear above never applies to a supplied chain.
  Feed input yourself. The [hosted example](../hosted_demo/winmain.cpp) contrasts
  a host HWND with a host-owned chain. For the latter, the frame order is
  host pass → `render->begin_frame()` → draws → `render->end_frame()` → host
  `Present` → `render->post_present()`.
  - DX12: `fgui::initialize(4, chain, queue, hwnd)` takes the **DIRECT queue that
    created this chain**. The queue is required: null returns `false`. The backend
    retains the queue and device, but does not establish that a supplied queue is
    the right one. Null HWND tries `GetHwnd`
    then a process-window search; pass the actual HWND for composition. Order
    host rendering before FlashGUI, with the buffer in `PRESENT`. FlashGUI
    transitions to `RENDER_TARGET` and back. Manage external minimization yourself.
  - DX11: `fgui::initialize_dx11(4, chain, hwnd)` needs no queue. Supply the
    HWND if `OutputWindow` is absent. Use a device with feature level ≥ 11_0 and
    deferred-context support, not `D3D11_CREATE_DEVICE_SINGLETHREADED`. Serialize
    immediate-context use, including waits and teardown. External execution requests
    state restoration. Empty or iconic clients skip rendering.

[Initialization](../flashgui/flashgui.cpp) reports ordinary validation/setup
failure as `false`. **True does not mean a new binding was made.** After applicable
argument checks an active backend of the same type returns success without applying
new parameters, checking recovery or switching modes. A different backend returns
`false`, and so does a [stopped](#standalone-dx12-lifetime) standalone DX12 context. In particular, do not destroy the old chain on the strength of another
successful `initialize` call. Shut down first, then reinitialize and reload assets.

**Explicit contexts (P03, implemented).** Each of the six initializers above (DX12 and DX11 standalone, HWND and
external chain) has an overload with a leading `c_context&` and otherwise identical arguments; so do
`release_swapchain_buffers`, `recreate_swapchain_buffers`, `is_window_alive`, `is_device_lost`, `get_context_status`,
`try_recover` and `set_vsync`.
A context owns one input, window and renderer, is neither copyable nor movable, and takes an optional
`s_context_config`. Status and resize act on that context only. Use `get_input()` (never null), and
`get_window()` / `get_renderer()` (null before initialization or after `shutdown()`). `shutdown()` releases the
renderer then the window; stop input sources and check `c_win32_input::capture_input(false)` first, and keep host
objects alive until it returns. Pending input and frame count survive it. Serialize lifecycle and rendering per
context and use distinct targets. The library never calls `EnableDebugLayer`; see [Debug layer](#debug-layer). An explicit
context requires a determinable HWND; failure leaves sibling contexts untouched. Legacy globals keep their
signatures and `render.reset()` then `window.reset()`. Only standalone DX12 can recover, see
[Status and recovery](#status-and-recovery). The snippet is illustrative, not compiled here.

```cpp
fgui::c_context ctx(fgui::s_context_config{ 64 }); // 64 shared image, font and target slots
if (fgui::initialize_dx11(ctx, hwnd)) {
	auto* r = ctx.get_renderer();
	fgui::image_handle img = r->load_image(rgba, w, h);
	if (r->is_valid(img)) { /* nonempty is not enough */ }
	ctx.shutdown();
}
```

<a id="render-mode"></a>

### Render mode

`get_render_mode` returns a `fgui::render_mode`, the same for D3D11 and D3D12:

| Value | Meaning |
| --- | --- |
| `none` | Not initialized: before initialization, after a failed one, and after shutdown (`shutdown()`, `shutdown_hosted` or `render.reset()`). |
| `standalone` | FlashGUI's own window, device and swapchain. |
| `caller_window` | Your window, FlashGUI's device and swapchain. |
| `external` | Your swapchain; FlashGUI submits its own work. |
| `hosted` | You own the root target, recording context or list, submission and presentation ([Hosted rendering](#hosted-rendering)). |

A refused or repeated `initialize` on an active context does not change the mode. Device loss and a stopped context keep it.

<a id="hosted-rendering"></a>

### Hosted rendering

Implemented, reviewed, accepted on 2026-12-22 for local evidence, WARP only; the null-descriptor check on hardware passed
on one graphics card on 2026-12-23 ([first graphics card run](handoff.md#first-graphics-card-run)). [Hosted rendering](hosted_rendering.md) has one example per API and the host's rules,
[hosted.h](../flashgui/include/flashgui/hosted.h) the contract of each call, and
[design section 4](hosted_rendering_design.md#4-public-api) the statuses and examples. The integration guide
(P17 slice J) and a demo (slice H) do not exist yet. No overload takes the global `fgui::render`.

**[Managed targets](hosted_rendering.md#managed-targets) (partial P07).** [c_renderer](../flashgui/include/flashgui/renderer.h) adds `target_handle create_target(const s_target_desc&)` (`uint32_t m_width, m_height` in pixels), `bool destroy_target(target_handle)`, `bool is_valid(target_handle) const noexcept`, `bool begin_target(target_handle)`, `bool end_target()` and `bool draw_target(target_handle, s_rectf bounds, s_color tint = {})`. Only one producer before the hosted root; no native pass.

**DX12 memory limits (accepted on 2026-12-23; refusals while running and hosted refusals tested on WARP only).** `m_memory_limit` (512 MiB
per context) and the retained limit (1 GiB, `set_retention_limit`) apply here too. Over one of them `initialize_hosted`
returns `limit_reached`, new images, fonts and managed targets can return empty handles, and a frame can miss draws: `m_missing_draws` counts
those whose texture got no copy, `m_dropped_instances` those that did not fit the draw upload (the whole list if it contains indexed paths). For a managed target, failure to reserve both passes' draw data or prepare a required upload fails the frame instead. Reports and shutdown are not refused for memory limits. Hosted contexts never wait, so `m_wait_timeout_ms` and `m_recovery_attempts` do nothing, but a
value out of range still fails the setup with `invalid_argument`.

<a id="standalone-dx12-lifetime"></a>

### Standalone DX12: close, stop and unload

**Phase 3 slice 1a, accepted on 2026-12-22. The time and memory limits, recovery and status: accepted on 2026-12-23.** Applies only when FlashGUI creates the window *and* uses D3D12;
[the design](dx12_completion_design.md) has the reasons. The evidence is mainly from WARP: the time limit, recovery and status had a short [run on one graphics card](handoff.md#first-graphics-card-run),
and no real device removal or visible window was tested. The only performance figure is the [CPU cost](handoff.md#slice-1b-cpu-cost).

- **Count.** One linked copy of FlashGUI has at most eight such contexts, including hosted DX12 ones and those whose GPU
  work or window is still retained after shutdown. The ninth `initialize` returns `false`.
- **Close.** Once something was submitted, `WM_CLOSE` hides the window at once instead of destroying it:
  `window->handle` becomes null, `is_window_alive()` returns `false` and an open frame is discarded. The window is
  destroyed when the context shuts down and its GPU work is finished, so an `HWND` you saved stays valid until then.
  DX11 windows are still destroyed at once.
- **Stop.** When FlashGUI can no longer prove that the GPU finished, or one call has waited `m_wait_timeout_ms` in total,
  the context stops. Frames are skipped, draws ignored, new images and fonts return empty handles, cached fonts still
  measure, `wait_for_gpu` returns at once and `recreate_swapchain_buffers` and `initialize` return `false`.
  [`get_context_status`](#status-and-recovery) names the state and the cause. `is_device_lost()` is true only if the device
  itself reports removal.
- **Recover.** In the states `recoverable` and `recovering`, call `try_recover` after each `end_frame` until it returns
  true. It never waits for the GPU. In the state `terminal`, shut down and initialize again. Shutting down before it
  returned true keeps what the GPU may still use. After `recovering`, a later `initialize` on the same thread frees that
  once the GPU is done; after `recoverable` it usually stays until the process exits. So call `try_recover` at least once
  before you give up.
- **Time.** The limit covers FlashGUI's own waits, not the time inside `Present`, `ResizeBuffers` or a driver. On a stuck
  GPU `Present` itself can block for about 2 s per frame first (measured on WARP), so the stop comes later than 5 s. Each
  context has its own limit. A GPU capture or a slow software adapter uses it up. Holding the process in a debugger
  normally does not use it up.
- **Memory.** New memory above `m_memory_limit` is refused, and so is all new memory while earlier contexts hold the
  retained limit or more (`set_retention_limit`). A refused image or font is an empty handle. A refused resize keeps the old
  buffers, stretched to the window, until the next size change. If the draw upload cannot grow, a frame with indexed paths loses all draws; a quad-only frame loses the
  last ones (`s_frame_stats::m_dropped_instances`). Shutdown and `try_recover` are never refused. Counted is what FlashGUI
  asked D3D12 for: on WARP, DXGI reported one more set of swapchain buffers.
- **Removal (known limit).** A confirmed device loss releases memory although queued work may still run. On WARP that can
  crash the process: at the shutdown of a stopped or a healthy context, in a later `initialize` that frees what an earlier
  one left, and in [hosted mode](hosted_rendering_design.md#103-device-loss). Whether hardware does is unknown. On a software
  adapter wait about a second first. A frame is not enough, and no delay is proof. The owner has not decided the policy
  ([design section 16](hosted_rendering_design.md#16-open-questions-and-limits), question 4).
- **Threads.** Run `context.shutdown()`, or `window.reset()` with the globals, on the thread that called `initialize`.
  Only `render.reset()` may run elsewhere. Otherwise the window stays visible until that thread initializes again.
  **Join the render thread first**, on whatever thread the shutdown runs: `window->close()` also wakes one that rests. While
  another thread draws, from `begin_frame` to the end of the frame, or waits in `end_frame` or `wait_for_frame`,
  `context.shutdown()` refuses: one line on `std::cerr`, `get_renderer()` stays, nothing is freed, and nothing the context
  uses may be destroyed yet. **Never poll `shutdown()` or `get_renderer()`:** between two frames nobody can see whether that
  thread goes on, so the call succeeds and frees what the next frame uses. The destructor of a context and `render.reset()`
  do not ask at all. A frame left open by a thread that has ended does not count. One left open by a thread that goes on, as
  in a thread pool, does: call `abandon_frame()`, on any thread, as soon as no other one is in a call of the renderer. Then
  the shutdown succeeds. `shutdown_hosted` answers `busy` when it refuses, on DX11 too: join then, do not try again.
  For a frame left open it answers `frame_open`.
- **DLLs.** A DLL that contains FlashGUI stays loaded while it has such a context, even after `FreeLibrary`. It stays
  loaded until the process exits once a shutdown or a failed `initialize` left unproven work behind, the device was lost,
  or a context became `terminal` for any reason but `recording_failed`. A context that recovered before its shutdown, or
  that could still finish its work after `recording_failed`, does not keep the DLL. Keep
  your own module reference until the FlashGUI call, and any code of that DLL that made it, has returned: shutdown can
  release the last other one. Do not initialize or shut down in
  `DllMain`, under the loader lock or in a `thread_local` destructor, and do not make a context `thread_local`. If the
  process exits first, cleanup is left to Windows.

<a id="status-and-recovery"></a>

### Status and recovery

**DX12 time and memory limits: accepted on 2026-12-23, mainly on WARP evidence. The time limit, recovery and a setup refused at the memory limit have run on one graphics card; other refusals on WARP only. See the [CPU cost and its limits](handoff.md#slice-1b-cpu-cost).** The types are in
[handles.h](../flashgui/include/flashgui/handles.h), the calls in [flashgui.h](../flashgui/include/flashgui.h).

```text
s_context_status get_context_status() noexcept;      // also (const c_context&). on the thread that renders
bool try_recover() noexcept;                         // also (c_context&). after end_frame, on the thread that called initialize
s_retention_stats get_retention_stats() noexcept;    // every context of this library copy, from any thread
bool set_retention_limit(uint64_t bytes) noexcept;   // 1 GiB by default, from any thread. false for 0
```

| State | What to do |
| --- | --- |
| `inactive` | not initialized, or the setup failed |
| `healthy` | nothing. A closed window does not change it: ask `is_window_alive` |
| `recoverable`, `recovering` | go on with frames and call `try_recover` after each `end_frame`, or give up and shut down |
| `terminal` | shut down, then initialize again |

After `end_frame`, with an explicit context (leave the argument out for the globals):

```cpp
// false: leave the loop and shut down
bool go_on(fgui::c_context& ui) {
	if (fgui::try_recover(ui))
		return true;
	const auto state = fgui::get_context_status(ui).m_state;
	if (state == fgui::context_state::terminal || state == fgui::context_state::inactive)
		return false;
	Sleep(10); // nothing is presented while stopped, so nothing else slows the loop down
	return true;
}
```

- **Do not stop calling `begin_frame` and `end_frame`** while stopped: input goes on, draws are ignored. Leave the loop
  when the window is closed, and decide how long you want to wait: a GPU that never finishes keeps `try_recover` at `false`.
- **`false` does not always mean stopped.** It is also returned inside an open frame, before initialization, and on another
  thread than the one that called `initialize` (standalone DX12; the debug output says so once).
- **Attempts.** `try_recover` may try `m_recovery_attempts` times per stop, 3 by default. Asking again while the state is
  `recovering` does not count. If the last one fails, the state is `terminal` with `recovery_exhausted`.
- **Cause.** `m_first_failure` is what stopped the context, `m_failure` what decides its state now. The second can change
  during a recovery.
- **What is left.** `get_retention_stats` counts earlier contexts that still take one of the eight places,
  `m_retained_entries`, also if only their window is left.

What each kind of context reports:

| Context | States | Bytes and counts | `try_recover` |
| --- | --- | --- | --- |
| Standalone DX12 | all | yes | recovers |
| Your window or swapchain, DX12 | `healthy`, or `terminal` with `device_lost` or `recording_failed`. **A failed wait or Signal goes unnoticed** | 0 | tells whether it is healthy, asks nobody |
| DX11, not hosted | `healthy`, or `terminal` with `device_lost`; `m_error` stays 0 | 0 | the same |
| Hosted DX11 and DX12 | `healthy`, or `terminal` with `device_lost`, or with `device_unconfirmed` if the reason is undocumented or only a call reported the loss. A later check can turn that into `device_lost` | DX12 only, no events | asks the device, then the same |

**Was it a limit?** An empty handle can have other reasons, so compare the counter:

```cpp
fgui::image_handle load(fgui::c_context& ui, const uint8_t* rgba, uint32_t w, uint32_t h) {
	const auto before = fgui::get_context_status(ui).m_rejections;
	const auto image = ui.get_renderer()->load_image(rgba, w, h);
	const auto now = fgui::get_context_status(ui);
	if (!image && now.m_rejections != before)
		OutputDebugStringA(now.m_last_rejection == fgui::capacity_limit::retained_bytes ?
			"earlier contexts still hold too much\n" : "over m_memory_limit, unload something first\n");
	return image;
}
```

- Load a refused image again yourself. Text drawn by family name tries its font again once there is more room.
- A resize shows in the same counter. After a failed `initialize` there is no context to ask: compare
  `get_retention_stats().m_rejections` instead, its `m_last_rejection` also knows `contexts`.
- **The globals always use the default limits.** They can ask, recover and call `set_retention_limit`, but another time or
  memory limit needs a `c_context`.

```cpp
fgui::s_context_config config;
config.m_wait_timeout_ms = 15000;              // 1..600000, there is no value for "forever"
config.m_memory_limit = 1024ull * 1024 * 1024; // not 0
fgui::c_context ui(config);
```

### Debug layer

The library never calls `ID3D12Debug::EnableDebugLayer`. In `_DEBUG` builds an owned DX12 device only requests
`DXGI_CREATE_FACTORY_DEBUG`. The layer is process-wide, so an application that wants it enables it **once,
before creating any D3D12 device** in the process; enabling it after a device exists can remove that device.
[exe_demo](../exe_demo/winmain.cpp) (DX12 only) and [hosted_demo](../hosted_demo/winmain.cpp) do this under
`_DEBUG`, and the test workers call `request_dx12_debug()` ([owned_process.h](../tests/owned_process.h)) before
their first device. Hosts with external swapchains manage their own devices as before.

## Frame, status and teardown

| Current call | Meaning |
| --- | --- |
| `bool fgui::is_window_alive()` | Requires active globals and `IsWindow(window->handle)` (overload takes `const c_context&`). A minimized window may be alive, and a live window does not imply a working device. |
| `bool fgui::is_device_lost()` | Reports latched backend loss, not a fresh diagnostic. False without a backend. Stop rendering on loss; there is no automatic reconstruction. A standalone DX12 context can also stop without a loss, so this alone does not tell whether it draws. |
| `s_context_status fgui::get_context_status() noexcept` | State, cause, memory (overload takes `const c_context&`). Never waits, never asks the device. See [Status and recovery](#status-and-recovery). |
| `bool fgui::try_recover() noexcept` | Standalone DX12: brings a stopped context back (overload takes `c_context&`). Elsewhere it only tells whether the context is healthy. |
| `s_retention_stats fgui::get_retention_stats() noexcept`, `bool fgui::set_retention_limit(uint64_t bytes) noexcept` | What earlier standalone and hosted DX12 contexts of this library copy left, and from how many bytes on new memory is refused. |
| `fgui::render_mode fgui::get_render_mode() noexcept` | How the globals were initialized (overload takes `const c_context&`); values [below](#render-mode). |
| `void fgui::set_vsync(bool enabled)` | Owned chains: interval 1 by default, 0 when disabled. Tearing only when supported and eligible, never with composition. No backend means no change. |
| `bool fgui::set_max_fps(float fps) noexcept` | At most that many frames per second, 0 for no limit. See [Frame rate and slowdown](#frame-rate-and-slowdown). |
| `void c_renderer::begin_frame()` | Publishes input, starts backend recording if possible, refreshes the target and resets clips. No readiness result. A skipped frame still needs an end or abandon. |
| `void c_renderer::end_frame()` | Normally submits in call order, or in the order of the [layers](#layers), and presents only owned chains. Clears the CPU list, processes queued unloads and ends input. Then it can [wait](#frame-rate-and-slowdown). Not a GPU completion marker. |
| `void c_renderer::abandon_frame()` | Cancels an open frame, clears the list and transients and drains queued unloads; no-op if closed. May wait for older GPU use. A new begin also drops a forgotten frame. |
| `void c_renderer::post_present()` | External only: after your `Present`. Updates DX12 index or checks DX11 device/client status. Inspect your own HRESULT; the call cannot report host presentation failure. |
| `void c_renderer::wait_for_gpu()` | Attempts a blocking drain, with no returned success status. Not required per frame or a substitute for host synchronization. |
| `int c_renderer::get_fps() const` | Approximate count of frame starts per update interval, including skipped work, not measured presents or GPU time. See [performance](performance.md). |
| `void c_renderer::set_frame_stats(bool enabled)` | **Implemented, experimental (P01-005 open).** Render thread only. Off by default; takes effect at the next `begin_frame`, never mid-frame. Pending GPU samples may arrive after re-enabling, under their original frame IDs. |
| `bool c_renderer::get_frame_stats(s_frame_stats& out) const` | Render thread only; never waits for the GPU. Copies the latest finished profiled frame (ended or abandoned), unchanged on failure. False until one exists; a disabled begin clears the snapshot. |

### Frame statistics (`flashgui/frame_stats.h`, experimental)

`s_frame_stats` is a plain struct. All `m_*_ns` fields are wall-clock nanoseconds on the render thread. `m_gpu_wait_ns` and `m_present_ns` are subsets of the phases that contain them, not extra phases. A submitted frame is not a completed frame.

| Field | Meaning |
| --- | --- |
| `m_frame_id` | Counts every begin on this renderer from 1 |
| `m_cpu_ns` | Begin through end or abandon, including caller work |
| `m_record_ns` | Begin returning to end or abandon |
| `m_submit_ns` | Backend submit |
| `m_end_ns` | Remaining end or abandon work, including deferred releases |
| `m_gpu_wait_ns`, `m_present_ns` | Blocking waits and `Present`; `m_presented` is true only when a renderer-owned `Present` returned `S_OK` |
| `m_instances`, `m_commands` | Recorded, after clip rejection. `m_commands` counts commands that draw something, after [layers](#layers) were merged. In an abandoned frame they are not merged yet |
| `m_draw_calls`, `m_drawn_instances`, `m_dropped_instances` | Backend draws issued; instances drawn; instances offered to submit but not drawn |
| `m_texture_binds`, `m_scissor_sets`, `m_pipeline_binds` | Backend state changes, counting the initial bind or set. `m_scissor_sets` includes `begin_frame`'s: the 313-instance test card gives 5 on DX12 and 4 on DX11 |
| `m_upload_bytes` | Instances (one paint per indexed run), vertices and indices; excludes textures and constants |
| `m_buffer_growths` | Not comparable across backends: DX11 counts the first lazy allocation, DX12 preallocates 1 MiB per frame slot and counts each slot's growth |
| `m_draw_list_capacity_bytes` | Reserved CPU instance, command, vertex and index storage, excluding allocator overhead and the second command list that `merge_layers` uses |
| `m_gpu_valid`, `m_gpu_frame_id`, `m_gpu_ns` | Delayed GPU timestamp for an **older** frame; meaningful only when `m_gpu_valid` |
| `m_gpu_missing` | Cumulative across toggles; not a pending count |
| `m_submitted`, `m_abandoned`, `m_skipped` | Frame outcome |
| `m_pace_wait_ns`, `m_pace` | What the pacing waited before this frame began, and why. Not part of `m_cpu_ns` |

Limits observed in review (`_scratch/p01-005-review/findings.md`):

- **DX12 latency:** a sample is resolved when its slot is recorded again with stats on, so latency equals the buffer count. The last `buffer_count` samples before disabling or shutdown are neither reported nor counted missing.
- **DX11:** at most one sample is consumed per frame; the pending count stays at its high-water mark.
- **DX11 external swapchain:** no GPU sampling (nothing is issued on the host context), but every submitted frame increments `m_gpu_missing`. Read it as "unsupported in this mode", not lost samples.
- **DX12 buffer-count shrink:** a pending sample in a dropped slot is neither resolved nor counted missing until the count grows back or shutdown. The `frame_stats_dx12` sequence ([stats tests](../tests/stats_tests.md)) checks shrink and regrow on a WARP external chain; not hardware.
- Shutdown with unproven pending samples retains the query objects, which keeps the device alive; reported only through `OutputDebugString`.

The statistics path adds no GPU wait; existing blocking sites are only wrapped in timers. Stats-on overhead has only P01 diagnostic observations ([performance](performance.md#p01-benchmark-observations-diagnosis-only)): repeated negative on-minus-off differences on DX11 show the method cannot yet resolve it, so **no overhead figure exists**.

Call drawing and clip methods **only between begin and end**. Outside an open frame,
instance pushes and clip push/pop are ignored. Unload defers raw texture release while a
frame is open. A latched standalone resize suppresses drawing for that frame.
A backend can also skip recording independently. If application work throws between
begin and end, abandon before resize or reuse. The normal error paths include empty
results, skipped commands and diagnostics, not a uniform exception or status API.
Drawing methods are not declared `noexcept` and make no nonthrowing promise: vector
and cache allocations, for example, can throw. Only `is_valid` and `get_resource_stats`
are `noexcept`.

**External resize:** see [Resize, loss and shutdown](resource_lifetime.md#resize-loss-and-shutdown)
for host synchronization, reference release and recovery. End or abandon first:
**neither release path closes the renderer's CPU frame**, even if the backend
abandons recording. Automatic size detection does not synchronize host work.

| Current call | Meaning |
| --- | --- |
| `void fgui::release_swapchain_buffers()` | Releases backend targets before `ResizeBuffers`, not the chain or all renderer assets. |
| `bool fgui::recreate_swapchain_buffers()` | Use only after successful `ResizeBuffers`. Requests `resize(0, 0)` to follow the actual chain and refreshes cached window size on success. False includes no backend, device loss or zero target dimensions. Do not resume drawing on failure. On external DX11 after release, a failed view refresh keeps drawing blocked. Retry recreation on a healthy device until the target is nonempty. |
| `void c_renderer::release_resources()` / `void c_renderer::create_resources()` | Also delegate to the backend, but creation passes cached window dimensions and returns no readiness result. Prefer the free functions above. |

**Teardown:** there is no public `fgui::shutdown()`. Check provider detachment
before reset. Reset `render` before `window` and keep borrowed objects alive
through both resets. The void GPU wait is not proof of completion after loss;
see [resource lifetime](resource_lifetime.md) for failure-path risks.

## Coordinates, shapes and clipping

These are `c_renderer` members. `pos` and `size` are top-left and **extent** in
target pixels, +x right, +y down. Colors are straight-alpha RGBA floats in [0, 1].
Rotations are radians about the box center, positive clockwise on screen.

```text
void draw_quad(vec2i pos, vec2i size, DirectX::XMFLOAT4 clr, float rotation = 0.f);
void draw_quad_outline(vec2i pos, vec2i size, DirectX::XMFLOAT4 clr,
                       float width = 1.f, float rotation = 0.f);
void draw_line(vec2i start, vec2i end, DirectX::XMFLOAT4 clr, float width = 1.f);
void draw_circle(vec2i pos, vec2i size, DirectX::XMFLOAT4 clr, float angle = 0.f);
void draw_circle_outline(vec2i pos, vec2i size, DirectX::XMFLOAT4 clr,
                         float angle = 0.f, float width = 1.f);
void draw_triangle(vec2i p1, vec2i p2, vec2i p3, DirectX::XMFLOAT4 clr);
void push_clip_rect(vec2i pos, vec2i size);
void pop_clip_rect();
```

**Outline order differs.** For a two-pixel inside stroke rotated by 0.3 radians,
these are the corresponding calls inside a frame:

```cpp
const DirectX::XMFLOAT4 white{ 1.f, 1.f, 1.f, 1.f };
fgui::render->draw_quad_outline({ 12, 12 }, { 80, 40 }, white, 2.f, 0.3f);
fgui::render->draw_circle_outline({ 108, 12 }, { 80, 40 }, white, 0.3f, 2.f);
```

- Circles are inscribed ellipses. Negative extents on boxes and ellipses span
  `pos + size` to `pos` on that axis. Avoid collapsed bounds, nonfinite floats
  and values that overflow integer bounds; they are not uniformly validated.
  Lines have round caps; nonpositive line/outline widths skip. Triangles are
  filled and accept either winding.
- Push intersects `[x, x+w) × [y, y+h)` with the parent or target. Nonpositive
  clip extents do **not** reverse direction. An empty result suppresses instances.
  Balance pushes with pops; an extra pop does nothing. Clips are axis-aligned,
  not transformed with a rotating shape. See [rendering contracts](rendering_contracts.md).
- `vec2i` and `vec2f` expose `x`, `y`, zero defaults, two-int/two-float and
  `DirectX::XMINT2`/`XMFLOAT2` constructors and conversions to both DirectX types.
  `vec2i(float, float)` and construction from `XMFLOAT2` truncate. `vec2f` accepts
  `vec2i`; conversion **back** uses `floor(v + 0.5)` (`-1.5` becomes `-1`), while
  conversion to `XMINT2` truncates. A `vec2f` argument today does not preserve
  fractional draw positions. Avoid mixed scalar types in braced pairs.
  `vec2i` also has `+`/`-` with a vector or int, `+=` with either, `-=` with a
  vector and `clamp_to_screen(win_size, size)`; oversized objects can yield a
  negative clamped origin. The integer calls above do no DPI or client-to-target mapping.

### Descriptors and DPI (P04, implemented)

Float-based entry points in [drawing.h](../flashgui/include/flashgui/drawing.h) and
`c_renderer`, added beside the legacy calls, which are unchanged. P04 stays open:
it is verified by CPU-side tests only (below), not by rendered pixels or monitors.

```text
void draw_quad_desc(const s_fill_desc&);            void draw_circle_desc(const s_fill_desc&);
void draw_quad_outline_desc(const s_outline_desc&); void draw_circle_outline_desc(const s_outline_desc&);
void draw_line_desc(const s_line_desc&);            void draw_triangle_desc(const s_triangle_desc&);
void draw_image_desc(const s_image_desc&);          void draw_text_desc(std::string_view, const s_text_desc&);
s_pointf measure_text_desc(std::string_view, const s_text_desc&) const;
bool get_text_metrics(const s_text_desc&, s_text_metrics& out) const;
void push_clip_rect_f(s_rectf bounds);
bool set_dpi_scale(float scale);  void use_window_dpi();  float dpi_scale() const;
s_pointf target_size() const;
s_pointf client_to_logical(s_pointf client) const;  s_pointf logical_mouse_position() const;
```

```cpp
// illustrative, not compiled here; s_outline_desc has a constructor, so assign its fields
fgui::render->set_dpi_scale(1.5f); // applies at the next begin_frame
// inside a frame:
const auto box = fgui::s_rectf::from_extent({ 10.25f, 8.5f }, { 120.f, 32.f });
fgui::render->draw_quad_desc({ box, { 0.1f, 0.12f, 0.15f, 1.f }, 0.f, fgui::pixel_snap::nearest });
fgui::s_outline_desc rim;
rim.m_bounds = box;
rim.m_color = { 1.f, 1.f, 1.f, 1.f };
rim.m_snap = fgui::pixel_snap::nearest;
fgui::render->draw_quad_outline_desc(rim);
const fgui::s_text_desc label{ L"Segoe UI", 14.f, { 16.f, 52.f }, { 1.f, 1.f, 1.f, 1.f } };
const auto extent = fgui::render->measure_text_desc("Label", label); // logical units
fgui::render->draw_text_desc("Label", label);
const bool hot = box.contains(fgui::render->logical_mouse_position());
```

**Rounded quads (first part of P06-001, WARP evidence only).** `void draw_rounded_quad_desc(const s_rounded_quad_desc&)`
draws fill, optional top-to-bottom fade and optional inside border as one instance:

```cpp
fgui::s_rounded_quad_desc button;
button.m_bounds = box;
button.m_radii = 4.f; // or { top_left, top_right, bottom_right, bottom_left }
button.m_color = { 0.20f, 0.23f, 0.29f, 1.f };
button.m_bottom_color = fgui::s_color{ 0.15f, 0.17f, 0.22f, 1.f };
button.m_border_width = 1.f;
button.m_border_color = { 0.30f, 0.34f, 0.42f, 1.f };
button.m_snap = fgui::pixel_snap::nearest;
fgui::render->draw_rounded_quad_desc(button);
```

- Radii that do not fit are all reduced by one factor (CSS rule), so a huge finite radius gives a capsule or circle.
- The border replaces the fill: under a translucent border the background shows, not the fill. For a border only, make
  `m_color` transparent.
- The fade spans the whole height, turns with `m_rotation_radians` and interpolates premultiplied.
- `nearest` also rounds the border width to whole pixels, at least one. `draw_quad_outline_desc` does not.
- Negative or nonfinite radii or border widths ignore the draw, besides the reasons under *Rejection* below.

- **Units and conventions.** Descriptor coordinates, sizes, widths and text sizes are logical units; the
  frozen scale converts them to target pixels. +x right, +y down, rotation in radians, clockwise on screen
  about the (snapped) centre. Colors are straight RGBA, each channel in [0, 1], with no transfer conversion.
  `s_rectf::from_extent` takes origin and signed extent; `from_edges` keeps the two corners as given. Reversed
  axes normalize on boxes and ellipses and mirror an image on that axis before `s_image_desc::m_rotation_radians` (default zero). A nonfinite angle skips the image, also in a batch.
- **Rejection.** An invalid draw is ignored, not reported: outside a frame, nonfinite or out-of-range color,
  an unknown `pixel_snap`, an empty or collapsed span, a degenerate triangle, a stale image, or device
  coordinates and positive stroke widths beyond 2^20 pixels. A stroke width of 0 or less draws nothing.
- **Scale.** Default is the identity: scale 1 and no mapping. `set_dpi_scale` accepts 0.25 through 8 and returns
  false otherwise, keeping the previous request. `use_window_dpi` reads `GetDpiForWindow` for the bound window at
  each `begin_frame`, falling back to 1; it does not change process DPI awareness. A valid `set_dpi_scale`
  reverts to a fixed scale. The scale is **frozen at `begin_frame`**: a change made mid-frame applies to the next
  frame, and `dpi_scale()` returns the frozen value. It affects descriptors, `push_clip_rect_f`, `draw_local_path`
  and client-to-logical or local conversions; legacy integer calls, `push_clip_rect` and `measure_text` are not scaled.
- **Snap.** `pixel_snap::none` (default) keeps fractional device edges. `nearest` rounds scaled device edges and
  vertices with `floor(v + 0.5)`, so ties go toward positive infinity, before rotation. Lines with an odd
  rounded device width (`floor(width + 0.5)`) snap endpoints to pixel centres (`floor(v) + 0.5`); even widths
  snap to grid lines. Snapping is per descriptor and never changes hit-test bounds.
- **Clips.** `push_clip_rect_f` takes half-open logical edges, scales them once and keeps pixel centres inside
  `ceil(edge * scale - 0.5)` after clamping to the target. It intersects with the parent. Reversed or invalid
  bounds push an empty clip. Pair with `pop_clip_rect` in the same frame. Clip rounding does not follow the draw snap.
- **Inverse mapping.** `client_to_logical` takes raw client pixels with no pixel-centre offset. It scales by the
  target-to-`GetClientRect` ratio when a window is attached (1:1 otherwise), then divides by the frozen scale.
  Nonfinite or overflowing results return `{0, 0}`. `logical_mouse_position` converts the mouse position
  published at `begin_frame`, without changing input state, so hit tests use the same frozen scale as drawing.
  `s_rectf::contains` is half-open on the right and bottom.
- **Text.** The em size becomes `pixels = floor(size * scale + 0.5)`, which must lie in [1, 512]. The origin
  always snaps to whole target pixels. Family, weight and normal style only. The size is rounded in
  double arithmetic on the binary32 scale: `15.f` at `1.3f` gives 19, not 20. `measure_text_desc` returns the
  logical line box (physical extent divided by the scale), or zero for an invalid descriptor or unavailable
  font. Drawing and measurement share the frozen scale and atlas.
- **Weight (new, tested on WARP only).** `s_text_desc::m_weight` is 400 by default and takes 1 through 999; 600 is
  semibold. DirectWrite picks the family's nearest face. Any other value draws nothing and measures zero.
- **Metrics (new, tested on WARP only).** `get_text_metrics` gives ascent, cap height and line height in logical units.
  The baseline is `m_ascent` below the top of a line, capitals reach `m_cap_height` above it. To centre a label by its
  capitals, put its top at `centre - m_ascent + m_cap_height / 2`. It returns false for an invalid descriptor or an
  unavailable font and leaves `out` as it was. Like measuring, it can create an atlas.
- **Target size (new, tested on WARP only).** `target_size()` is the logical size of the render target as of the last
  `begin_frame`, overridden inside a managed target scope, and zero while there is no target.
- **Font cache ownership.** Both text descriptor calls, including the const `measure_text_desc`, can create
  and cache the atlas for the rounded pixel size. Scale changes do not evict it. Each distinct pixel size and weight holds
  a font slot and a texture until unloaded. To release one, take its handle with
  `get_font(family, pixels, weight)` using the same rounded pixel count and call `unload_font`; coordinate that with
  other callers sharing the atlas, as for any family lookup.
- **CPU paths** (`flashgui/path.h`). `c_curve_builder` appends quadratic and cubic curves and elliptical arcs in device pixels (0.25 pixel tolerance). `fill_path` accepts simple, disjoint or nested contours (even-odd or nonzero); `stroke_path` takes one simple contour and `s_stroke_style`. Both replace `s_path_mesh` with clockwise indexed triangles, not renderer commands. No AA or snapping. Crossing edges, collapsed offsets or exceeding limits (4096 input points, 65536 vertices, 98304 indices) fail without changing output.
- **Path drawing.** `c_renderer::draw_path(mesh, color)` takes device coordinates; `draw_local_path(mesh, color)` applies the local transform then frozen DPI to logical vertices, reversing reflected triangles. Both copy the mesh during the call, take `const s_path_mesh&` and `const s_color&`, and use the current layer and root scissor. Supply exact bounds over all vertices, nonempty in-range clockwise triangle triples within the mesh limits above, input and device coordinates within ±2097152, and straight RGBA in [0,1]. No snapping or analytic AA. Invalid or collapsed geometry (including winding lost to float rounding), invalid color, no drawable frame, empty clip, packed upload overflow or allocation failure returns false without recording. True means recorded, not uploaded.
- **Not claimed.** No real-monitor DPI change, mixed-DPI or per-monitor-aware window behavior has been
  exercised, and host-window or swapchain resize beyond the ratio above is not tracked. Per-context DPI
  propagation, cache invalidation (P04-003) and a general transform stack (P05) are planned. Tests
  `dpi_requests`, `dpi_input`, `dpi_geometry`, `dpi_text`, `dpi_text_invalid`, `descriptor_values` and
  `descriptor_rejection` in [renderer_tests.cpp](../tests/renderer_tests.cpp) check recorded instances through a
  recording backend, not both GPU backends.

### Local triangles and picking (P05-001)

**Explicit, render thread only.** Only `draw_local_triangle_desc`, `draw_local_path` and `client_to_local` use the renderer's local
transform stack. All earlier calls, including `draw_triangle_desc`, UI, text, batches and both clip calls, keep
their own coordinates. `push_clip_rect_f` still takes **root** logical edges. There is no local clip API;
a rotated or sheared clip is not approximated by a bounding box. Rebuild consumers with the new renderer layout.

`fgui::s_affine2d` defaults to identity. Its double rows `(m_xx, m_xy, m_tx)` and `(m_yx, m_yy, m_ty)` multiply
`(x, y, 1)` in logical space. Use `translation(x, y)`, `scale(x, y)` (negative mirrors) or `rotation(radians, pivot)`
(clockwise, +y down, `T(pivot) R T(-pivot)`, origin by default). Factories just set coefficients. The following
return `bool`, leaving `out` untouched on failure:

- `parent.compose(child, out)` writes `parent(child(point))` to an `s_affine2d`. `inverse(out)` writes the reverse mapping.
- `map(point, out)` takes and returns `s_pointf`. Values are checked before narrowing to float.
- Nonfinite values, overflow and singular or poorly conditioned matrices fail. Divide the linear part by its
  largest absolute entry: a zero divisor or an absolute determinant at most `1e-6` after division fails.

`push_local_transform(child)` checks the child, the product with the current parent and its inverse. Pop only on
`true`. Failure leaves the stack unchanged, including if growth throws `std::bad_alloc`. Each frame and each layer
starts at identity. Extra pops stop there. `end_layer` restores the enclosing stack; `merge_layers` leaves it alone.
Ending, abandoning or forgetting a frame discards the stack. Outside a drawable frame (including an empty target),
push and picking return false; draw and pop do nothing.

`draw_local_triangle_desc` applies the product to all vertices before frozen DPI and optional device snapping, with the same limits and
degeneracy checks as `draw_triangle_desc`. Picking uses the `client_to_logical` client/target ratio, rejects points
outside the current half-open **device scissor**, then undoes DPI and the product. No pixel-centre offset or draw
snap. On false the output is untouched. On true test local edges yourself, or use `s_rectf::contains`. At 150% with a
1:1 target the example maps local `(2,3)` to client `(24,16.5)` and back.

```cpp
// using namespace fgui; call each frame, even when the pointer has left the clip
void handle(c_renderer& r, bool& captured) {
    const auto& mouse = r.input().state();
    if (mouse.mouse_released[0])
        captured = false;
    if (!r.push_local_transform(s_affine2d::translation(20, 8)))
        return;
    if (r.push_local_transform(s_affine2d::scale(-2, 1))) {
        s_pointf p;
        const s_pointf client{ float(mouse.mouse_pos.x), float(mouse.mouse_pos.y) };
        if (mouse.mouse_pressed[0] && mouse.mouse_down[0] && r.client_to_local(client, p) &&
            p.m_x >= 0 && p.m_y >= 0 && p.m_x + p.m_y < 8)
            captured = true;
        r.draw_local_triangle_desc({ { 0, 0 }, { 8, 0 }, { 0, 8 } });
        r.pop_local_transform();
    }
    r.pop_local_transform();
}
```

`captured` is caller state, not OS capture. This frame snapshot example handles release independently of hit
success. Use ordered input events when press, motion and release can arrive together. `layer_affine_input` in
[layer_tests.cpp](../tests/layer_tests.cpp) exercises it with a CPU recording backend, not a window or GPU.

<a id="layers"></a>

### Layers

**New, tested on WARP only.** Draws normally appear in call order. A layer puts what it contains above lower orders, so a
popup can be drawn in the middle of its window and still cover the windows that follow:

```text
void begin_layer(uint32_t order); // equal orders keep their call order
void end_layer();                 // back to the enclosing layer, or to order 0
void merge_layers();              // optional, end_frame does it
```

```cpp
// illustrative
renderer.begin_layer(1);
draw_window(renderer);
renderer.begin_layer(100);
draw_popup(renderer); // above every window, not cut by this one
renderer.end_layer();
draw_rest_of_window(renderer); // order 1 again
renderer.end_layer();
```

- Draws before the first layer stay below everything. Draws after the last `end_layer` have order 0.
- The order of the enclosing layer does not limit the inner one.
- A layer starts with the whole target as clip. `end_layer` restores the clips from before, also if pops are missing.
  `pop_clip_rect` does not reach the clips outside of the layer.
- After `merge_layers` later draws lie above all earlier ones. An open layer goes on.
- The calls are ignored where draws are. A layer that is still open ends with the frame.
- `std::bad_alloc` leaves everything as it was. After one from `end_frame` the frame is still open: call it again or
  `abandon_frame`.

<a id="draw-batches"></a>

### Draw batches

**New.** Tested on a recording CPU backend. In [Debug hosted WARP checks](handoff.md#draw-batch-checks), the DX11 and DX12 batch pixel cases passed. The DX12 upload case passed separately after a test fixture fix. A `c_draw_batch` keeps draws that stay the same over many frames. You describe
them once, then one call repeats them. Text is laid out only when it changes.

```cpp
// illustrative
fgui::c_draw_batch panel;
panel.add_quad({ fgui::s_rectf::from_extent({ 0.f, 0.f }, { 280.f, 60.f }), { 0.12f, 0.13f, 0.16f } });
panel.add_text("Server", { L"Segoe UI", 14.f, { 12.f, 8.f } });
const auto status = panel.add_text("Offline", { L"Segoe UI", 16.f, { 12.f, 30.f } });

// in every frame, wherever a draw call could stand
panel.set_text(status, online ? "Online" : "Offline"); // the same text again costs next to nothing
renderer.draw_batch(panel, { 40.f, 80.f });            // the place of its origin, optionally an opacity

// once, when the status line is no longer needed
panel.remove(status);                                 // the next draw shows just the background and title
```

**When it pays off, and when not**

- **It does** for a lot of text or many shapes that stay the same: a long table, a map, a log, an overlay full of labels. What pays is not measuring and converting again. If a few
  lines of a large batch change, only those are done again.
- **It does not** for an ordinary screen. Recording one costs a few microseconds, so nobody will see a difference. Use a batch there only if it makes your code shorter.
- **It costs more** than draw calls if you clear and fill it in every frame, or if most of its texts change in every frame. It saves no work of the graphics card.
- [Measured numbers](performance.md#draw-batches).

**What to know**

- **Same picture.** A batch gives what the same draw calls would give at that point, in the clip and the layer of that moment. It never needs more draw calls than they do. Items that lie
  outside of the clip are left out.
- **Offset.** It is rounded to whole pixels, and the batch moves in one piece, so an edge or a text can lie up to one pixel beside where the same single draw would put it, at every scale, also at 1. Only a whole
  offset at scale 1 gives exactly the same. What has to stay glued to the content of a batch belongs into the batch.
- **Changing.** `set_...` replaces one item, also between two draws of the same frame. `set_visible(id, false)` hides it but keeps its place and its id.
- **Removing.** `remove(id)` drops one item, including its copied strings. It leaves earlier draws, other ids, paint order and open clips alone. `size()` includes hidden items but not removed ones.
  `remove` and `set_...` return `false` for an empty, foreign or removed id. Removing can move later items in memory; for frequent changes prefer hiding and reusing one. `clear` removes
  all items and clips and keeps the memory; every id from before is refused after it.
- **Copies.** Ids made before a copy or an assignment are valid in both batches, each for its own item. Removing it in one leaves the other intact. Ids made after it belong only to the batch that made them, the other one refuses them (`false`).
- **Clips.** `push_clip` and `pop_clip` of the batch hold for the items added in between and move with it. Its layer is the one you draw it in.
- **It looks after itself.** Another DPI scale or renderer converts it again at the next draw, an unloaded font is built again. **An unloaded image is not**: its items draw nothing until
  `set_image` or `set_nine_slice` gives them a live one, also after a shutdown and a new `initialize`. `missing_items()` counts what had nothing to draw with in the last draw.
- **Lifetime.** Any order is fine: fill it before the initialization, change or destroy it right after `draw_batch`, keep it through a shutdown. It holds no GPU memory.
- **Threads.** One at a time. Filling needs no renderer, so a worker can fill one and hand it over with `std::move`.
- **Two renderers in turn** convert everything each time. Give each its own copy.
- **Exceptions.** `std::bad_alloc` leaves the batch as it was. From `draw_batch` it leaves the frame as it was too, and the next call goes on. `add_...` and `push_clip` throw
  `std::length_error` at the 32-bit item or clip limit. If the module exhausts its 32-bit list numbers, `add_...` on a batch needing a new number throws rather than reusing an id.
- **Rebuild** the static library and its callers together for `remove` and nine-slice support: batch storage changed.
- Not possible: scaling, turning or tinting a whole batch, layers or other batches inside, italic text. One very long text is one item, so add it line by line.

## Standalone DX11 images

In `flashgui_dx11.h` (include `<d3d11.h>` to use the native interfaces):

```text
ID3D11Device* dx11_device(c_renderer& renderer) noexcept;
image_handle import_dx11_image(c_renderer& renderer, ID3D11ShaderResourceView* view);
```

- **Standalone DX11 only**, e.g. `initialize_dx11(desc)` then `dx11_device(*render)`. Both calls return null for a caller HWND, external chain, hosted renderer, DX12, stopped renderer, lost device or open frame. Use the render thread between frames, never from a callback into the renderer. The device is borrowed until loss or shutdown; do not release it. `GetImmediateContext` gives you a separate reference to release.
- Create your own offscreen attachments on that device. Import a live, single-sample, non-array `Texture2D` SRV with format `DXGI_FORMAT_R8G8B8A8_UNORM`. The shader samples level zero of the view; `image_size` reports that mip's pixels. Supply **premultiplied** RGBA in the UI's color space (or opaque pixels). No conversion, sRGB decode or pixel validation. Null, foreign and unsupported views or no free slot give an empty handle.
- Import once per view. Each import retains the SRV and texture, not a copy. Submit all writes on the same immediate context **before** `begin_frame`: unbind outputs, resolve MSAA to the single-sample image, end queries and leave no conflicting bindings or maps. Rebind your own state each time: standalone submission resets immediate state, skipped frames need not. No concurrent use, cross-device synchronization or access to the library's swapchain.
- Draw with `draw_image` or `draw_image_desc` inside the frame. Only write again after `end_frame` or `abandon_frame` returns. Immediate-context ordering does not require a CPU wait between passes. Replace the image on target resize and call `unload_image` on the old handle, not every frame: [retirement can block](resource_lifetime.md#from-draw-to-retirement-today). Drop your own references before shutdown and recreate everything on a replacement device.

## Images, fonts and numeric handles

```text
image_handle load_image(const uint8_t* rgba_pixels, uint32_t width, uint32_t height);
image_handle load_image(const std::string& path);
image_handle load_image_from_memory(const unsigned char* img_data, int img_size);
void draw_image(image_handle img, vec2i pos, vec2i size,
                DirectX::XMFLOAT4 tint = { 1.f, 1.f, 1.f, 1.f });
void unload_image(image_handle img);
s_pointf image_size(image_handle img) const noexcept; // pixels as loaded, zero for an image that is not live
```

Pass tightly packed straight RGBA8 bytes to the raw overload. It copies before
premultiplying; supply a valid buffer for `width * height * 4` bytes and check
positive dimensions and arithmetic yourself. Backend limits are checked **after**
the raw copy for nonempty input. Use the file or encoded-memory overload for
PNG/JPEG data. `img_size` is a positive byte count fitting `int`. Decode failures
are logged. Decoding happens in a private translation unit; no decoder type or stb header is public. Source storage is not retained after the call. `draw_image` samples the
whole image with linear filtering, tint and optional mirroring via negative size.
An empty handle (`nullptr`) or a stale one draws nothing. Prefer loading once rather than inside a frame loop.

**CPU image helpers.** Neither helper uses a GPU render target. Pass the straight RGBA8 result to `load_image` on the render thread; draw and unload the handle as usual. See [Graphics](../ui_demo/page_graphics.cpp).

- [effects.h](../flashgui/include/flashgui/effects.h): `linear_gradient` and `radial_gradient` interpolate 2–256 ordered stops in [0,1] premultiplied (last wins ties). `blur_image` and `drop_shadow` pad for a tent filter of radius 0–128; `mask_image` multiplies alpha at matching origins. Add `m_origin_x` and `m_origin_y` to placement in pixels. `s_effect_image` allows 1–4096 per side, at most 4194304 pixels including padding. Failure leaves output unchanged, even in place.
- [preview.h](../flashgui/include/flashgui/preview.h): `c_model_preview::render` borrows an `s_preview_mesh` and `s_preview_camera` synchronously, one thread per view. Right-handed, +Y up, CCW front; orbit in radians, pan in pixels, zoom 1/16–16. Up to 65536 vertices, 32768 triangles and one nearest-clamped texture (≤2048 per side, alpha below 128 discarded, otherwise opaque). `parse_preview_obj` accepts ≤4 MiB ASCII OBJ with `v`, optional `vt` and triangular `f` using positive earlier indices. Render at 1–1024 pixels per side, at most 16 Mi clipped triangle bounding-box pixels. Failure clears the view. `rgba()` lasts until render, `clear` or destruction. `pick` returns the visible zero-based face, if any, in top-left local pixels within a half-open clip.

<a id="image-parts"></a>**A part of an image.** `s_image_desc::m_source` picks a rectangle in pixels of the image, so many icons can share one image and
one of the 254 texture slots:

```cpp
// illustrative. icons of 16 x 16 in one row, one transparent pixel between them
fgui::s_image_desc icon{ sheet, fgui::s_rectf::from_extent({ 8.f, 8.f }, { 16.f, 16.f }), {}, fgui::pixel_snap::nearest };
icon.m_source = fgui::s_rectf::from_extent({ index * 17.f, 0.f }, { 16.f, 16.f });
renderer.draw_image_desc(icon);
```

- **Sampling.** `m_sampling` is appended to `s_image_desc` and `s_nine_slice_desc`. Existing aggregate initializers that omit it keep `image_sampling::legacy_linear`: filtering can mix neighbours, so leave one transparent pixel between separate icons when scaling or drawing at fractional positions. **Rebuild the library and callers together.**
  Choose `image_sampling::linear` for filtered icons without gutters or `image_sampling::nearest` for point sampling. Both clamp to the centres of the first and last texels touched on each axis. Fractional cuts can share a texel; use integer source edges for isolation. `pixel_snap` changes placement, not filtering.
- **Nine-slice.** Pass `s_nine_slice_desc` to `draw_nine_slice` or batch `add_nine_slice` / `set_nine_slice`. Nonnegative margins in source pixels must leave a positive centre. Each margin pixel takes one logical unit; opposite margins shrink proportionally to fit before snapping. Invalid input skips the whole draw.
  Margins refer to the unmirrored source. Reverse source or destination on an axis to mirror, both to cancel. Sampling applies per cell: `linear` and `nearest` clamp each cell independently, while `legacy_linear` can filter across cuts.
- For sharp icons use `pixel_snap::nearest` and a sheet made for that size: 16 units at a scale of 1.5 need 24 pixels.
- A reversed axis mirrors, as in `m_bounds`. A part that reaches out of the image or has no area draws nothing.
- Icons that follow each other share a draw call. Icon, text, icon, text still changes the texture each time, so draw all icons, then all texts.

```text
std::vector<std::wstring> get_font_families() const;
font_handle get_font(std::wstring_view family, int size_px,
                     DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL,
                     DWRITE_FONT_STYLE style = DWRITE_FONT_STYLE_NORMAL);
void unload_font(font_handle font);
void draw_text(std::string_view text, vec2i pos, font_handle font, DirectX::XMFLOAT4 clr);
void draw_text(std::string_view text, vec2i pos, const wchar_t* font_family, int px_size,
               DirectX::XMFLOAT4 clr, DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL,
               DWRITE_FONT_STYLE style = DWRITE_FONT_STYLE_NORMAL);
vec2f measure_text(std::string_view text, font_handle font) const;
vec2f measure_text(std::string_view text, const wchar_t* font_family, int px_size,
                   DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL,
                   DWRITE_FONT_STYLE style = DWRITE_FONT_STYLE_NORMAL) const;
```

- **Optional CPU layout** (`flashgui/text_layout.h`). `c_text_layout::create` borrows up to 65535 UTF-8 bytes for the call and returns an owned immutable DirectWrite layout or null. Use one thread at a time. Lines, clusters, fallback runs, wrapping, alignment, `hit_test` and `caret` use top-left DIPs and original byte offsets. `rasterize` returns straight white RGBA via `s_text_bitmap` for manual `load_image`; add the pixel offsets for overhang. Neither renderer text nor UI editing uses this layout.
  - `selection_rects(begin, end, out)` takes ordered UTF-8 byte offsets at DirectWrite cluster edges. It replaces `out` with up to 65535 positive-area DIP boxes for `[begin, end)`, split at wraps and bidi runs. Empty ranges succeed; invalid input or failure returns false with empty output.
  - `next_visual(hit)` moves left to right by line, then down, breaking ties by increasing byte offset; `previous_visual(hit)` reverses that order. Keep the returned affinity: the same byte can have two positions at a soft wrap or direction change. Coincident positions for that byte share a stop. Invalid hits, failure and either limit return `nullopt`. Clusters depend on shaping and font fallback, not Unicode grapheme boundaries.
- Enumerate installed family names as wide strings. `get_font` accepts a wide
  view and positive pixel em size. Family-based draw/measure take a null-terminated
  wide name; null means no draw or zero size. Use UTF-8 for the **text**. The
  decoder is strict: each maximal invalid subpart (Unicode maximal-subpart
  practice) becomes one U+FFFD, which takes the `?` atlas fallback. Overlong
  forms, surrogates and values above U+10FFFF no longer decode, so malformed
  input may measure and draw differently than before (for example, an overlong
  encoding is no longer a control character); valid text is unchanged. Drawing
  and measurement share the decoder with the UI editor. This is not a
  shaping API. The DirectWrite atlas covers
  U+0020 through U+00FF. Missing/out-of-range characters use the `?` entry, not
  another face. No automatic kerning, ligatures, fallback runs or wrapping.
- `pos` starts the first line box. The baseline is one ascent below it. LF starts
  a line, CR is ignored, tab goes to the next four-space stop. `measure_text`
  returns widest line advance × total line-box height, **not ink bounds**. Empty
  text with a valid atlas still has one line. Advances accumulate as floats;
  drawing rounds the horizontal pen for each glyph and adds integer bearings.
  Unknown fonts draw nothing and measure `{0, 0}`.
- **Family measurement is not a pure query.** Just like family drawing, even
  `const measure_text` can build, upload and retain an atlas, consume a texture
  slot and block. Repeated lookups of the same family, size, weight and style
  share a handle, not separate ownership. Use the handle overloads in repeated
  layout/draw loops. Coordinate unloading across callers.
- A missing family, invalid size or raster/packing failure (maximum atlas edge
  4096) caches failure for the font cache lifetime. Texture creation failures
  retry after a backend texture free, and after a refusal by a memory limit once there is more room; exhausting font IDs alone is not permanently
  cached. Mid-frame unload normally frees the texture only after submit or abandon.

**Typed handles.** `image_handle`, `font_handle` and `target_handle` are distinct opaque `c_handle<kind>` types
([handles.h](../flashgui/include/flashgui/handles.h)); `texture_handle` remains the raw `uint16_t`
backend slot and is not accepted by the public draw calls. A default or `nullptr` handle is empty and
load/lookup failure returns it. `explicit operator bool` is true for any nonempty handle, **not** for a
live one; use `c_renderer::is_valid`. Same-kind `==` and `!=` compare identity; integer and cross-kind
conversions and arithmetic do not compile. Passing a handle through C varargs is unsupported, not
diagnosed at compile time. A stale, foreign or wrong-kind handle draws nothing,
measures zero and is ignored by unload. Handles are valid only for the renderer that returned them and
must not be persisted as numbers. Images, font atlases and managed targets share one logical table of
`s_context_config::m_resource_capacity` entries (1–254, default 254) and the 254 raw slots (2–255;
0/1 are internal white/transparent). Backend availability can be lower while releases are deferred.
Unload invalidates every copy immediately, even later in the same frame; instances already recorded keep
their texture until submission or abandonment. Outside a frame destruction can block immediately. No
public update/replace API yet. `s_resource_stats c_renderer::get_resource_stats() const noexcept`
reports capacity, live images, fonts and targets, queued CPU releases and permanently exhausted entries on request
(render thread; not GPU residency).

## Input and windows

Push into `fgui::input` before renderer begin. Each push locks pending state;
a batch of separate calls is not atomic. A polled source should refresh its full
state; message sources can publish changes only. Read the returned reference on
the render thread between begin and end. Do not publish or end the global input a
second time yourself.

```text
void set_mouse_position(vec2i pos);
void add_mouse_delta(vec2i delta);
void set_mouse_button(int button, bool down);
void add_scroll(float notches);
void set_key(int vk, bool down);
void set_keys(const bool (&down)[256]);
void set_keys_from_bits(const uint8_t* bits);
void add_text(wchar_t ch);
void add_text(std::wstring_view text);
void set_long_press_threshold(std::chrono::milliseconds threshold);
void clear();
void begin_frame();
void end_frame();
const s_input_state& state() const;
uint64_t get_frame() const;
```

`c_input::begin_frame` publishes and `end_frame` clears transients and increments
`get_frame()` (ended frames). A separate `c_input` needs its own lifecycle.

`c_input& c_renderer::input() const noexcept` (new, tested on WARP only) is the input that this renderer publishes:
`fgui::input` for the global one, `get_input()` of its context otherwise. Code that only gets a renderer needs no second
parameter for it.

| `s_input_state` fields | Interpretation |
| --- | --- |
| `has_mouse`, `has_keyboard` | False until the respective source pushes data; not connection or focus indicators. |
| `mouse_pos`, `mouse_delta` | Integer client pixels. The first position establishes an origin. Subsequent position differences plus accumulated raw deltas give this frame's movement. Avoid counting the same motion twice. |
| `mouse_down`, `mouse_down_time`, `mouse_pressed`, `mouse_released` | Five buttons: 0 left, 1 right, 2 middle, 3 back, 4 forward. Press time uses a steady clock. Both edges can be true in one frame; flags do not count events. |
| `mouse_clicked`, `mouse_long_pressed`, `long_press_threshold` | Release before the threshold (default 500 ms) clicks. At/after the threshold, long press fires once per hold, at latest on release, without a click for that hold. |
| `scroll_delta` | Whole notches this frame, positive away from user; fractional remainder carries. Nonfinite pushes ignored. |
| `key_down`, `key_pressed`, `key_released` | 256 virtual keys. Both snapshot setters replace all keys. Packed input requires 64 bytes: down is bit `2 * (vk % 4)` of byte `vk / 4`; toggle ignored. Mouse virtual keys do not replace `set_mouse_button`. Invalid indices are ignored. |
| `text_input` | `std::wstring` for the frame. Single UTF-16 units are paired across pushes for surrogates; a wide view appends directly. Not the UTF-8 expected by `draw_text`. |

`clear()` releases held keys/buttons for the next snapshot without synthesizing
clicks. It does not reset position, device presence, pending text, accumulated
scroll or the frame counter. Use it on focus loss, not as a complete stream reset.

<a id="input-events"></a>

### Input events

**Implemented for the planned UI layer (P10-002.a), reviewed, tested with sent messages only.** `events()` has the same input as `state()`, but in order: every edge with
its position, modifiers and time. Use it where a press and its release, or keys and text, must not be mixed up. The snapshot above is unchanged.

```text
const s_input_events& events() const;      // render thread, between begin_frame and end_frame
void push(const s_input_event& event);     // for a source that gets messages. also reaches state()
void check_buttons(uint8_t held);          // the source knows which buttons are down
void clear_for(input_cancel reason);       // clear() with another reason
void cancel(input_cancel reason);          // for events() only
void add_scroll_horizontal(float notches); // for events() only
```

```cpp
// illustrative. m_pressed and m_next_order belong to the application
const auto& events = fgui::input.events();
if (events.m_first_order != m_next_order)
	m_pressed = false; // frames were missed
for (const auto& event : events) {
	if (event.m_type == fgui::input_event_type::cancel)
		m_pressed = false; // no release: nothing happens
	else if (event.m_type == fgui::input_event_type::mouse_down && event.m_button == 0)
		m_pressed = hit(event.m_position);
	else if (event.m_type == fgui::input_event_type::mouse_up && event.m_button == 0 && std::exchange(m_pressed, false) && hit(event.m_position))
		activate();
}
m_next_order = events.m_first_order + events.m_count;
```

- **Every down ends with one up or with a cancel**, and there is never an up without its down. `m_cancel` has the reason: focus loss, capture loss,
  `clear()`, overflow, change of source, or a release that got lost. A capture loss and a lost release end the buttons only, all others the keys too.
  What is still held stays silent until it was released. Focus loss gives a cancel even if nothing was held.
- **Merged:** moves that follow each other, and wheel steps at one position. Nothing else, and never across another event.
- **Limit:** `input_event_capacity` (256) events without a frame. Beyond that the unread ones are dropped, and the list starts with one cancel.
- **Frames:** events of a skipped, abandoned or forgotten frame are gone after it, so read them in skipped frames too. They stay pending when a hosted begin
  is refused or skipped, and when `begin_frame` throws. Pending ones survive `shutdown()`.
- **Polled sources** give the same events, one per change. They cannot give taps between two polls, the order inside one poll, repeats or text. Push
  the position before the buttons. The first whole key snapshot, and the first after a cancel, only tells what is held already.
- **Message handlers of your own** should call `win32_input_message` or `push`. `set_mouse_button` and `set_key` only state what is held, so after a
  focus loss they need an up before the next down counts. That up went to the other window: with `set_key` the next press of Alt is lost after
  every alt + tab.

### Win32 provider

- `bool fgui::win32_input_translate(c_input& target, UINT msg, WPARAM wparam, LPARAM lparam)`
  forwards supported mouse, wheel, key, character and focus-loss messages. True
  means recognized, not an instruction to swallow the message. Use a Unicode
  window and `W` message pump for UTF-16 `WM_CHAR`. Standalone does this forwarding
  by default; `window->set_window_input(false)` disables it for another source.
- `bool fgui::win32_input_message(c_input& target, HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)` is the same with the window. Prefer it if you read
  [events](#input-events): only then a wheel event has its own position and a lost mouse capture is reported. Both return
  false for what only reaches the events: horizontal wheel, `WM_CAPTURECHANGED`, `WM_SETFOCUS` and `WM_DESTROY`.
- FlashGUI's own window captures the mouse while a button is held. For a host's window `void c_win32_input::set_mouse_capture(bool enabled)`
  does that, off by default. The mouse is given back with the last button, on a lost focus and by `capture_input(false)`. A window that takes
  it itself is neither disturbed nor released. Called on another thread than the window's during a drag, `capture_input(false)` and the
  destructor post `WM_CANCELMODE` to the window, whose `DefWindowProc` gives the mouse back. The message comes
  later: it also ends a capture that the host took in the meantime. Without capture a drag ends when the mouse comes back without the button.
- For a host window, forward messages yourself **or** use
  `explicit c_win32_input(HWND hwnd, c_input& target = input)`. Keep the target
  alive. `bool capture_input(bool enable)` installs/removes the provider; check
  both results. Disable explicitly before teardown. False on detach can mean a
  later subclass still forwards or other calls did not drain within two seconds;
  keep the code loaded. The destructor attempts removal without waiting. The
  provider handles ANSI `WM_CHAR` using the window thread's keyboard layout,
  including split DBCS pairs, not split UTF-8 sequences.
- `void block_input(bool mouse, bool keyboard)` renews blocking for each true
  category through the end of the next input frame; false does not cancel an
  existing interval. Key/button ups pass through. `HWND get_window() const`
  returns the target. `LRESULT window_proc(HWND, UINT, WPARAM, LPARAM)` is the
  provider callback; nonzero requests swallowing. The provider is noncopyable.

### Windows of the library

**Implemented 2026-12-23. The rules (styles, sizes, hit test, placement) are checked without a window. Nothing has been seen in a real window yet.**

`initialize(desc)` and `initialize_dx11(desc)` create the window that an `s_window_desc` describes ([window_desc.h](../flashgui/include/flashgui/window_desc.h)),
`initialize(buffer_count)` keeps its fixed one, 800 x 600 pixels with the title "FlashGUI". Both can be changed later with the setters of `c_window`.

```cpp
fgui::s_window_desc desc;
desc.m_title = "Notes";
desc.m_size = { 960.f, 640.f };                // client area, 1/96 inch
desc.m_min_size = { 330.f, 240.f };
desc.m_center = true;
desc.m_dpi = fgui::window_dpi::per_monitor;    // for a program without a manifest
desc.m_ask_before_close = true;
if (!fgui::initialize(desc))
	return 1;
```

- **Units.** `s_pointf` is in window units: 1/96 inch, or pixels with `m_scale_with_dpi = false`. `vec2i` is in screen pixels. With `m_scale_with_dpi` the renderer starts with
  `use_window_dpi`.
- **Failure.** A description that contradicts itself gives `false`, with the reason on `std::cerr`, before anything is created: a size, limit or opacity out of range, invalid UTF-8,
  an unknown enum value, opacity below 1 or click-through without `m_transparent`, a child window (`m_parent`) with a frame, an owner, fullscreen, topmost, opacity or click-through,
  and an owner or parent of another thread. A setup that fails later never shows a window.
- **Setters** return `bool` and belong on the thread that initialized. `false`: another thread, a window of yours, a closed one, a value out of range, or Windows refused. `desc()`
  tells what is in force, with the size and place to come back to, so it can be saved.
- **State.** `state()` is the window as of the last `begin_frame`: mode, focus, place, size, scale, and flags that are true for one frame, `m_close_requested` among them. After
  that request call `close()`, or do nothing to stay open.
- **End of the session** (sign out, restart): there is no close request, also with `m_ask_before_close`. Windows gets the answer "go ahead" and ends the program after `WM_ENDSESSION`,
  so a question would stay unanswered. To save, handle [`WM_ENDSESSION`](https://learn.microsoft.com/en-us/windows/win32/shutdown/wm-endsession) in `m_on_message` when its `wparam`
  is not 0, without asking. `WM_QUERYENDSESSION` arrives there before it and can be answered with 0 to refuse, which Windows advises against.
- **DPI awareness** is inherited. `window_dpi::per_monitor` switches the calling thread and leaves it there, unless the setup fails. A render thread of its own has to do the same.
- **A title bar of your own:** `window_frame::custom`, and in every frame `set_regions` with the strip as `caption`, its controls as `client` and the maximize button as
  `maximize_button`. In a window with a fixed size the strip drags up to its upper edge, otherwise that edge resizes. Shadow, snapping, resizing and the system menu stay those of Windows, and the mouse reaches your input as anywhere else. `borderless_app` in
  [window_usage.cpp](../tests/window_usage.cpp) is the complete pattern with the optional UI, next to a tool window, an overlay, a frame limit and two windows.
- **While the user drags or resizes**, no frame is drawn and the last picture is stretched. With `m_transparent` it keeps its size instead.
- **Owner.** An owned window (`m_owner`) stays above its owner and is minimized with it. When the owner closes, D3D11 destroys its owned windows. D3D12 hides them like the owner
  itself once it has drawn, `is_window_alive` stays `true` for them, and they are destroyed when the owner's context shuts down.
- **Closing.** Use `close()`. If your code, the hook or an owner calls `DestroyWindow` instead, the open frame is discarded and nothing is presented any more. On D3D12 `close()` is still the
  better way: it hides the window and destroys it only after the queued work is finished.
- **Message hook.** `m_on_message` sees every message from `WM_CREATE` to `WM_DESTROY` before the library. It may destroy the window or shut the context down. A window that ends without
  a `WM_DESTROY` of its own, because queued work still needs it, gets that call as well. Leave `WM_SIZE` and `WM_WINDOWPOSCHANGED` to the library.
- **The hook inside a call of the library:** `Present` and `ResizeBuffers` can deliver messages, so it can run inside `begin_frame` and `end_frame`. There `c_context::shutdown` frees nothing
  yet: `is_window_alive` turns `false`, and the next `shutdown`, `initialize` or the end of the context does the rest. Do not call `render.reset()` or destroy the context there.
- A missing `m_icon_resource` is reported to the debug output only, the window keeps the default icon.
- `m_activate = false` with `window_mode::maximized` takes the focus all the same: Windows has no such command.

**Transparency.** `m_transparent` shows what lies under every pixel that is not drawn, on both APIs, through a composition swapchain. It never tears and cannot be changed later. Child
windows lie above its picture. In a child window itself it is untested.

**`m_opacity` below 1 and `m_click_through` need `m_transparent`, on both APIs.** Without it `initialize` and the setters return `false`. Both make a layered window: Microsoft documents
that [with a composition tree](https://learn.microsoft.com/en-us/windows/win32/api/dcomp/nf-dcomp-idcompositiondevice-createtargetforhwnd), and says nothing about the flip swapchain of an
ordinary window. There it [fails, one user reports](https://learn.microsoft.com/en-us/answers/questions/2104163/setlayeredwindowattributes-is-no-work), with D3D12 and with a flip swapchain of D3D11, while
the older kind of D3D11 swapchain, which copies, works. This library never creates that kind, so there is one rule for both. At opacity 0 the mouse goes through as well.

On D3D12 a transparent window closes with the guarantee of an ordinary one ([difference](dx12_completion_design.md#82-composition-slice-4)). The memory limits count its swapchain, not
what DirectComposition and Windows keep for it.

**Not in Windows 10:** corners, the colors of title bar and border, snap layouts. The setters return `true` and nothing changes.

### Frame rate and slowdown

**Implemented 2026-12-23, the arithmetic and the wait are checked without a window.**

```text
bool fgui::set_max_fps(float fps) noexcept;                                   // also (c_context&, float). 0: no limit
bool c_renderer::set_frame_pacing(const s_frame_pacing& pacing) noexcept;     // and frame_pacing()
void c_renderer::redraw_after(float seconds) noexcept;                        // before end_frame, for that frame
float c_renderer::time_to_next_frame() const noexcept;                        // never waits
void c_renderer::wake() noexcept;                                             // any thread
void fgui::wait_for_frame() noexcept;                                         // also (contexts), with frame_wait::manual
```

| Mode | Starts with | `end_frame` waits |
| --- | --- | --- |
| window of the library | no limit, 10 frames per second while minimized or hidden, 10 while covered | yes |
| your window | `s_frame_pacing::off()` | only after you set a rate |
| your swapchain, hosted | `s_frame_pacing::off()` | never. Put `time_to_next_frame` into your own wait |

- The wait comes after `Present`, so the next frame begins with the newest input. The limit is exact on average and catches nothing up after a hitch.
- **The slowdown ends with any message, the limit does not,** or a moving mouse would lift it. Only below 10 frames per second one brings the next frame early, 0.1 s after the last. `wake`
  ends the slowdown, never the limit, and closing is noticed within 0.1 s. For a low rate use the slowdown: with a limit of 10 input can show 0.1 s late.
- **Covered** means that opaque windows hide the whole client area, or that it is on another virtual desktop or outside of all monitors. It is looked up at most every 100 ms.
  A window above that is see-through without telling Windows makes yours slow although it is visible.
- **Before your own pass**, call `bool c_window::covered_now() const noexcept` on the window thread before `begin_frame`. This checks the current client even with pacing off. It does not use the last Present result or read or update `state().m_covered`. A missing, hidden, minimized, cloaked, off-monitor or empty window also returns true. Otherwise only full coverage by opaque top-level windows above the root counts. The search ignores tool, transparent, no-redirection and shaped windows, and layered windows without proven opacity. This is a window-system estimate, not a pixel test. Keep pumping messages and recheck after a bounded wait: uncovering need not send your window a message.
- Several windows on one thread: the thread waits for the earliest. For exact rates of each use `frame_wait::manual` with `wait_for_frame` (`two_windows` in the same file).
- A stopped context makes at most 100 loops per second, unless its pacing is off. The same if a frame could not be presented although the window can be seen.
- **A failed resize** is tried again after 50 ms, then after twice as long each time, at most a second. Nothing can be drawn meanwhile, except on D3D12 with buffers of the old size, so the loop waits for
  the next try. Input, `wake` and closing get through at once, and another size is tried at once. `get_context_status` stays `healthy`, because device and context are: a frame that could not be
  drawn counts as `m_skipped` in the frame statistics. `std::cerr` tells of the first failure and of the end, the debug output of every try.
- While a thread rests, nobody asks whether the device was lost. The next frame notices it.
- Destroying a window **of yours** on another thread than the one that waits does not end a rest. Call `wake` afterwards.
- `m_pace_wait_ns` and `m_pace` of the [frame statistics](#frame-statistics-flashguiframe_statsh-experimental) tell how long the pacing waited before the frame, and why.
- Before Windows 10 1803 there is no exact timer, the real rate can lie below the limit.

**Changed for existing programs, only for windows that the library creates:** a minimized, hidden or covered one now makes 10 frames per second. Work that a program does in the same loop
slows down too, and a recording of a covered window shows it. The old behavior: `fgui::render->set_frame_pacing(fgui::s_frame_pacing::off());`. A loop that abandons its frames while the window
is minimized keeps the pause of 10 ms. Rebuild everything: `c_context`, `c_window`, `c_renderer` and `s_frame_stats` have grown.

### Exposed low-level types

These declarations are visible, but are not a second initialization or submission API.

- `c_window(bool create_window = true, DWORD pid = GetCurrentProcessId(), HINSTANCE module_handle = GetModuleHandleA(nullptr), HWND in_hwnd = nullptr)`
  is noncopyable. `handle`, `width`, `height` expose cached state; `vec2i get_size() const`,
  `bool minimized() const`, `HINSTANCE get_instance() const` and `DWORD get_pid() const`
  query it or the window. Last nonzero dimensions can remain while minimized.
  `void set_size(UINT, UINT)` only changes the cache. `bool needs_resize() const`
  and `void resize_complete()` serve renderer coordination, not host resize requests.
  `void set_cursor(LPCWSTR id) noexcept` (new, tested with a hidden window) picks a system cursor such as `IDC_IBEAM` for
  the client area of a standalone window; null gives the arrow back. It can be called from any thread and shows with the
  next mouse movement. While a button is held, the window captures the mouse and shows this cursor outside of it too, so
  it can be changed during a drag. A window that never calls it behaves as before. A window of yours ignores it: answer
  `WM_SETCURSOR` yourself.
  `void set_window_input(bool enabled)` controls standalone forwarding. The standalone
  `fgui::hk::window_procedure` serves FlashGUI's standalone windows, including messages
  forwarded by a host that subclasses one, and routes per `HWND` to the owning `c_window`,
  not through a global. It takes `(HWND, UINT, WPARAM, LPARAM)` and returns `LRESULT`.
  A standalone DX12 window has its own window class; the public procedure passes its messages
  on to that class's procedure, so subclassing with `SetWindowLongPtrW(GWLP_WNDPROC)` and
  forwarding here works for both backends. Replacing the **class** procedure
  (`SetClassLongPtrW` with `GCLP_WNDPROC`) is not supported: forwarded messages are lost and
  the context's entry is never freed, so after eight of them `initialize` returns `false`.
- `explicit c_renderer(std::unique_ptr<c_backend> backend)` assumes an initialized
  private backend. `void initialize()` sets up renderer resources and can throw.
  Do not call it again on the published renderer. Use the free initializers.
- `s_rect` stores signed left/top/right/bottom edges, with `intersect`, `empty`,
  `==` and `!=`. `s_shape_instance` has a default constructor and a position,
  size, color constructor with optional rotation, stroke width, type (all zero),
  UVs (full rectangle) and parameters (zero). `s_draw_cmd` holds texture, scissor,
  first instance and count, first index and count. `s_draw_list` exposes `instances`, `cmds`, `vertices`, `indices`, [packed upload offsets and validation](rendering_contracts.md#cpu--gpu-layout),
  `void push(const s_shape_instance&, texture_handle, const s_rect&)`, `append` for several instances at once and
  `void clear()`. The renderer owns its own private list; constructing another
  does not render it. No public custom submission exists. To repeat draws use a [draw batch](#draw-batches).

<a id="ui"></a>

## Optional UI (`flashgui/ui.h`)

**In development (P10 to P13, slices S1 to S6), tested with a recording backend, on a graphics device only in part ([what has not run](testing.md#ui-cases)).** Windows,
layout, controls, popups and notices above the renderer. [ui_demo](../ui_demo/gallery.h) shows all of them, one `page_*.cpp` per page. `flashgui.h` does not include it, and a program that never uses it links none of it. The
[default look](design_system.md) can be restyled or replaced. How to use it, with examples: [UI guide](ui.md).

### What works today

Everything that `ui.h` declares is built.

| | Built | |
| --- | --- | --- |
| Frame and report | `begin_frame`, `end_frame`, `output`, `event_used`, `event_owned`, `next_pointer_event`, `next_viewport_event`, `shortcut_pressed`, `stats`, `problem` | |
| Containers | `window`, `group`, `row`, `check_row`, `columns`, `scroll_area`, `popup`, `open_popup`, `close_popup`, `push_id`, `disabled` | |
| Controls | `label`, `section`, `progress`, `badge`, `button`, `checkbox` (two or three states), `leading_checkbox` (bool), `toggle`, `radio`, `combo`, `list_box`, `table`, `tabs`, `nav_list`, `tree_row`, `menu_item`, `slider`, `stepper`, `range_slider` (`float`, `int`), `text_field`, `color_field`, `keybind`, `space` | |
| Display | `plot(key, samples, count, desc = {})` returns `s_ui_plot_result` | [Read-only line or bars](ui.md#plots), CPU recording only so far |
| Notices | `tooltip`, `notify`, `dismiss_notice`, `clear_notices`, `shortcut_text` | |
| Look | `set_style`, `style`, `current_style`, `override_style`, `override_color`, `override_metric`, `override_painter`, `s_ui_style::set_painter` | [Custom styles](ui.md#themes-scale-and-density), nine presets in two densities |
| Your own controls | `item`, `item_at`, `button_behavior`, `slider_behavior`, `draw_text`, `measure`, `paint`, `paint_default` | |

**Rebuild the library and all UI consumers together.** `s_ui_style` adds per-part painter bindings, `s_ui_config` adds
`m_typeahead` (off by default) and `s_ui_track` adds a fourth member, `m_max`. Three-field initializers still work;
update structured bindings. When taking the address of `content` or `flex`, specify the function pointer type to select an overload.

### Styles and painters

- Call `set_style` between frames. `style()` returns the base; `current_style()` includes open overrides. Copy the latter before editing it. `override_style(const s_ui_style&)` keeps the base font family. Tooltips and notices use the frame's base at `end_frame`.
- `s_ui_style::set_painter(ui_part, ui_painter, void* user = nullptr)` takes precedence over `m_painter` and `m_painter_user`. Passing a null painter clears only that part, restoring the style-wide fallback or, if absent, built-in drawing.
- `override_painter(ui_painter, void* user = nullptr)` replaces both levels until its scope ends. A null painter here selects built-in drawing for every part. Callback data is borrowed, not owned by the context. `paint_default` bypasses dispatch but uses the active style.
- Existing style-wide painters need no changes. `set_style` copies the family name but takes effect only at the next `begin_frame`. Keep old callbacks and data alive through the switch and while any copy can call them. Scoped bindings must remain valid until the scope closes.

### Rows, columns and areas

- `row("name", { s_ui_track::content(), s_ui_track::flex() })` puts one child into each cell, further children start the next line. **At most 8 tracks**, more
  are ignored. `s_ui_track::content(min, max)` and `flex(weight, min, max)` limit logical widths. Omitted, negative or nonfinite maxima mean no cap. Zero is a cap; the minimum wins a conflict.
- Content starts from the last measurement, capped, and shrinks toward its minimum to leave room for flex minima. Positive weights divide the rest, redistributing around both limits. Zero weight gets the minimum. Unused space stays on the right.
- Cumulative shares snap to target pixels where limits allow; the last participating share gets the remainder. If minima and gaps do not fit, the row keeps them, clips at the container edge and reports `row_too_wide`.
- `columns(2)` takes groups by `s_ui_group_desc::m_column`. In a narrow window the columns go below each other.
- **A scroll bar takes no width from the content.** It lies in the middle of the free space beside it: the padding of the window, group or popup, the gap to the next cell, or
  the inset of a list. So the content of an area ends where its neighbors above and below end, with and without a bar. All of that space takes the mouse: drag the bar, or
  press above or below it to go on by a page. In a list with a bar that is the end of every entry as well, a press there does not choose; the text of an entry never reaches below it.
- An area that is lower than about 24 units shows its bar, but only the wheel and the keys move it.
- Nothing scrolls just to show a padding, or a `space` at the end that is no higher than a gap.
- Only an area at the edge of another one that scrolls itself, without a group between them, has no such space. Its content gives way by 8 units while it has a bar.
- A window can be resized at its lower right corner, not below `m_min_size`. Its size goes to `m_placement`. `m_resizable = false` turns it off.
- `m_fill_target` makes a window as large as the render target, for a program whose whole window is UI. It has no rim and square corners, does not move, and stays below all others.
- `space(height)` adds that much empty height to the gap that is there anyway. In a row it takes one cell. A height that is not above 0 adds nothing.
- `s_ui_label_desc::m_wrap` breaks a label into as many lines as it needs. Otherwise it is one line, cut with `..`, and its tooltip has all of it.

### Popups

Call `open_popup("menu")` when it should open and `popup("menu")` in **every** frame, in the same scope. A press outside closes it and does nothing else, Escape
closes the innermost. `m_modal` makes a dialog: centered, everything else is dimmed, a press outside does not close it, and while it is open every key press belongs to the UI, also `Ctrl + S`. Up to 8 in each other. A popup lies
over all windows, whatever is called later. After it closes the focus goes back to the control that opened it.

<a id="fixed-height-tables"></a>

### Keyed tables

`table(key, uint64_t& selected, const s_ui_table_source&, const s_ui_table_desc&)` returns an `s_ui_table_result`:
`s_ui_result` for the body plus `m_request` (`s_ui_table_sort`, column -1 when absent). Header actions request a sort,
never change the model. Supply the actual sort in `m_sort`. Data, callbacks and the array of `s_ui_table_column` are
borrowed for the call only. Each cell text is consumed before another callback. Use zero-based `int` indices, nonzero
stable row keys and an inverse lookup. Zero selected means no selection. Optional `m_row_offset` supplies cumulative heights with logarithmic lookup; null keeps fixed-height rows. See [keyed tables](ui.md#keyed-tables) for
limits, keyboard commands, scroll anchoring, invalidation and the example. Recording backend only so far.

### Values and text

- A slider, range slider or stepper is **one** Tab stop. A digit or Enter opens its value box, Enter takes the number, Escape drops it. The number goes to the
  nearest step inside of the range. A comma is a decimal point, so `1,000` is 1.
- For `range_slider` with two `int` references use `s_ui_int_range{ min, max, step, unit }` with `min < max` and a positive step (default 1).
  No `float` conversion of the limits. Space switches ends. The moving end cannot cross the other.
- **A click waits one frame** if something typed in a control that you call later has to be saved first. The value is written in the frame of the click, what was clicked reports in the next one
  ([order](#ui-order)).
- `text_field` edits a copy: Enter, Tab or a press elsewhere commits, Escape drops. Only Enter also gives `m_activated`, also with an unchanged text, so it can confirm a dialog. With `m_live` it writes at every key. A value longer than `m_max_bytes` is
  shown but cannot be edited. Plain fields support bounded undo and redo for the current edit; replacing the caller value resets history.
- `s_ui_text_field_desc::m_password` masks the value for display and disables copy and cut. It is **not secure storage**; see [Text](ui.md#text).
- Copy and paste use the Windows clipboard, or your functions in `s_ui_config`. While something is typed, `output().m_wants_text` is true.

### Color and shortcuts

- `color_field` opens a picker: hue, saturation, value, channels from 0 to 255 and a hex box, with alpha if you allow it. One drag or one typed number is one commit, a press outside keeps the
  color, Escape gives the old one back. A channel that already shows the wanted byte keeps its exact `float`.
- While the square or a bar is held the picker writes the color. What the application writes meanwhile is overwritten, and Escape gives back the color from before the drag.
- `keybind` records the next key or mouse button after a click or Enter, with Ctrl, Shift and Alt. Escape or a second click cancels, Backspace or Delete alone clears it. If `m_accept` refuses a
  shortcut the box says so for a moment and goes on recording. FlashGUI only stores it. `shortcut_text` gives its name, in English.
- `bool shortcut_pressed(s_ui_shortcut shortcut)` is true once per press of the key or mouse button, not for repeats, with exactly these modifiers. The press counts as used then: a second call
  gets false. It is false for what the UI has: typed, recorded, or what would be typed into the control with the focus, everything behind a dialog, and a mouse button over the UI.
  A modifier alone counts at its release, if no other key or button was held or pressed and no wheel turned meanwhile, and does not count as used. Left and right are the same one.
- Only frames with `ui.begin_frame` see a press. For a key that hides the UI see the [guide](ui.md#colors-and-shortcuts).
- AltGr is recorded as Ctrl + Alt, and a shortcut with Ctrl + Alt also fires where AltGr writes a sign. A text field with the focus gets the sign as well. Print and what Windows keeps for itself (Win + L) cannot be recorded.

**Known limits when several inputs around a recording arrive in the same frame:**

- `event_used` and `shortcut_pressed` are right from the call of `keybind` on. Asked between `ui.begin_frame` and that call they still take the keys that start or belong to the recording for free ones.
- One call tells of one recording. A second one within the frame is told of by the next call, and a letter typed after it in that frame is dropped.
- What Tab did after the start stays done: scrolling, or another window in front with Ctrl. If it opened a text field or a value box, the recording is cancelled.
- Escape also closes the popup that the box is in.
- After the recorded shortcut, Page Up, Page Down, Home, End and Ctrl + Tab do nothing, and neither do Space, Enter or arrows after a Tab. A text field called before the box gets the focus, but not
  the text of that frame.
- If the click that starts also ends typing or another recording in a control that is called after the box, this one starts one frame later, and a key after that click goes to
  your program.

### Tooltips and notifications

`tooltip(text)` belongs to the control before it and appears after 350 ms, also for the keyboard focus. The reason of `disabled` and cut texts appear by themselves.

`notify(level, text, seconds, heading)` queues up to four notices for 1 to 10 seconds. Repeating the newest resets its timer. `dismiss_notice()` removes the newest if present; `clear_notices()` empties the queue. Changes are ignored while painting notices or tooltips. Notices appear at the bottom right; `s_ui_metrics::m_notice_bottom` keeps room below them, for example for a status line. The heading is the level in **English** (Info, Success,
Warning, Error) unless you pass your own: `ui.notify(ui_level::error, text, 5.f, "Fehler")`. Blanks and line breaks alone count as nothing: a heading like that is the
level, and a text like that is only shown if there is a heading. In a target less than about 100 units wide or 75 high nothing is drawn, but the time runs.

### Example

For a window of the library, whose input arrives by itself:

```cpp
#include <flashgui.h>
#include <flashgui/ui.h>

struct s_settings {
	bool m_animate = true;
	float m_opacity = 75.f;
	fgui::s_rectf m_window = fgui::s_rectf::from_extent({ 40.f, 40.f }, { 420.f, 300.f });
};

void save(const s_settings& settings);

static void draw_settings(fgui::c_ui_context& ui, s_settings& settings) {
	fgui::s_ui_window_desc desc;
	desc.m_placement = &settings.m_window;
	if (auto window = ui.window("settings", "Settings", desc)) {
		if (auto group = ui.group("interface", "Interface")) {
			ui.checkbox("animate", "Animate state changes", settings.m_animate);
			const auto opacity = ui.slider("opacity", "Panel opacity", settings.m_opacity, { 0.f, 100.f, 1.f, " %" });
			if (opacity.m_committed)
				save(settings); // once per drag
			if (ui.button("reset", "Reset").m_activated)
				settings.m_opacity = 75.f;
		}
	}
}

void draw_frame(fgui::c_ui_context& ui, s_settings& settings, float elapsed_seconds) {
	fgui::render->begin_frame();
	ui.begin_frame(*fgui::render, elapsed_seconds);
	draw_settings(ui, settings);
	ui.end_frame();
	fgui::render->end_frame();
}
```

Keep one `c_ui_context` per window for as long as the window lives. It owns no GPU object and no value of yours.

### Frame order

`renderer.begin_frame`, `ui.begin_frame`, windows and controls, `ui.end_frame`, `renderer.end_frame`. What you draw before
`ui.begin_frame` lies below the UI, what you draw after `ui.end_frame` above it.

- Run the UI in **every open renderer frame, also in a skipped one**, or it misses a release. If a hosted
  `begin_frame_hosted` returns `skipped` or `busy`, no frame is open: do not run it then.
- `ui.begin_frame` hands the events of this frame to the controls of the **last** one. A click lands on what the user saw, and
  a new control takes its first press one frame after it appeared.
- After an exception call `renderer.abandon_frame()`. The next `ui.begin_frame` cancels what was going on.
- Scopes (`window`, `group`, `scroll_area`, `push_id`, `disabled`, overrides) need a name, as in `if (auto window = ...)`, and end with their C++ block.
- Names (the first parameter) identify a control inside its scope and must be unique there. The visible text can change.

### Results

| `s_ui_result` | Meaning |
| --- | --- |
| `m_changed` | The value is another one than before the call, also while a drag goes on |
| `m_committed` | The edit ended and its value stands: button or key released, or a check box clicked. Once per edit. Save here: your variable has that value in this call, and nothing takes it back later |
| `m_cancelled` | The edit ended with the value from before it: Escape, or focus lost or control disabled during a drag or a recording. A text edit stays open when the window loses the focus |
| `m_activated` | A click, Space or Enter. Of a text field: it was Enter |
| `m_context` | Right click, or the menu key. In a list the right click chooses its row first, so a menu is about `index` |

A frame without input never writes a value. A drag or edit whose control is no longer called ends with the last written value, and `output().m_lost_id` is not 0 in that
frame. The number is an internal id, for a color picker that of the part that was held, so only compare it with 0.
If two are lost at once, the second is told in the next frame.

One call reports one edit. If a control gets more in one frame, as after a long one, the next edit follows in the next frame and nothing is lost: three quick clicks on
a stepper are three calls with `m_committed`. A range that turns invalid during an edit cancels it. `close_popup` commits what is typed in the popup, as a press outside
does; the field reports it in its next call, so go on calling `popup` in every frame. A drag or a held arrow key in a popup that
closes ends with `m_committed` and the last value, or with `m_lost_id` if its control was called before `close_popup` in that frame. The key does nothing more until it is pressed again.

<a id="ui-order"></a>When an edit ends, the order of the inputs is kept also from one control to another: what comes in the same frame for a control that you call **before** the edited one waits for
the next frame, and everything after it as well. So a number that is typed below a list is written before a click in that list chooses another row, also if the press that
ends the typing is the only input of its frame. An edit in which nothing was typed ends without that; an item of your own with `ui_role::text_field` always counts as typed in. Frames in which no edit ends never wait. What waits asks for the next
frame by `m_redraw_after`, and every frame takes at least one of it. It is dropped if the UI misses input in frames without it, if a frame is abandoned, and if more than
`input_event_capacity` (256) inputs wait because the program sends more in every frame than controls can report. The last two cancel what is being edited, as missed input does.

Scrolling never waits: the wheel, Tab and the page keys move the picture in their own frame. A click that waits is for the control and the row that it was aimed at, wherever they are when it acts. In a
list, radio group, tabs or navigation it finds the row by its text; if that is gone, or is there more than once at other places, the click does nothing. The same if its control is gone. A click
into a popup that closes later in the same frame still counts there, but not in a shortcut field, and not if the button is still held and the popup opens again in that frame. After a waiting click on a combo
Escape closes the popup around it, not the list. If the scale changes, what was typed is kept and the waiting click still counts, but one on a track does not move the blade.

In a text field a waiting click keeps its offset from the left edge, not a fraction of the width. Moving the field does not move the caret to another character if the text and its metrics stay the same.
A slider drag that waits when its popup closes takes the last movement before it closed, or the press if there was none. A completed click on a track or stepper sign does not start typing:
Escape can close the popup and losing focus closes loose popups. Escape cancels a still held press, drag or arrow key first. Losing focus keeps a dialog or a popup with a text edit open.

`shortcut_pressed` does not wait either: a shortcut in the same frame as such a click is told before the click has acted.

### Output for the host

Valid from `ui.end_frame` to the next `ui.begin_frame`: `m_wants_mouse`, `m_wants_keyboard`, `m_wants_text`, `m_redraw_after` (seconds until the UI
looks different without input, negative for never) and `m_lost_id`. With `c_win32_input` pass the first two on:
`host.block_input(output.m_wants_mouse, output.m_wants_keyboard)`. A host that reads `c_input::events()` itself asks `event_used(index)` for each event. For a custom control, call `event_owned(item, index)` before `end_frame` with this frame's `item` or `item_at` result. It checks a current input index, including a captured release outside the enabled item. To include delayed input, call `next_pointer_event(item, cursor, out)` until false before `end_frame`. Start a `size_t` cursor at zero per enabled item and frame. It returns delayed events first: owned mouse down, move or up in client pixels, or `cancel` for shared loss or the item's non-repeating Escape press.

### Draw only when something changes

`m_redraw_after` tells how long the picture stays as it is without input:

| Value | Do |
| --- | --- |
| 0 | Draw the next frame, something moves |
| positive | Wait for input, but at most that many seconds |
| negative | Wait for input |

- In a window of the library pass it on before `end_frame`: `fgui::render->redraw_after(ui.output().m_redraw_after)`. `end_frame` then waits, and
  input ends that. [winmain.cpp](../ui_demo/winmain.cpp) of `ui_demo` does this.
- In a loop of your own draw at least two more frames after input, whatever the value says: a control can change what was already drawn above it, and a
  resize skips a frame. With `redraw_after` and `time_to_next_frame` this is done already.
- The elapsed time must advance while `m_redraw_after` is 0: with 0 every time a fade never ends and the host never sleeps.
- Pass the real time since the last frame, also after a long sleep. A fade that begins or turns around starts at zero in that frame.

### Controls of your own

`item` places the control, takes the focus and the events, `button_behavior` or `slider_behavior` gives the result, and you draw. `s_ui_item::m_hover` and
`m_press` go from 0 to 1 and back with the times of `s_ui_motion`, ready for `s_ui_paint` or your own colors. `m_hovered` and `m_active` switch at once. At most
16 controls fade at the same time, others jump. Fades ask for frames also if you do not show them.

`item_at(c_ui_key, ui_role, const s_rectf&)` returns an `s_ui_item` with the same routing as `item` but no effect on the flow cursor or measured extent. Bounds are logical offsets from the content or current row cell origin; empty or nonfinite bounds register nothing. See [manual placement](ui.md#your-own-controls).

`ui_role::viewport` is a custom item, not a renderer. Both `item` and `item_at` give it slider navigation keys and capture the first left or right drag, including movement and release outside its bounds. Use `next_viewport_event` with a zero-based cursor per viewport and frame for pointer events, navigation key down/up and vertical wheel in order. It includes delayed pointer and key events that have no current `event_owned` index. Wheel input never waits. A right drag does not request a context menu. See [routing and cancellation](ui.md#your-own-controls).

`s_ui_result leading_checkbox(c_ui_key key, std::string_view label, bool& value)` places the indicator before the label. Same whole-row hit area, painter, focus and result as `checkbox`.

`stats().m_problem_count` and `problem(index)` report mistakes, such as the same name twice in one scope. Debug builds also write them to the debug output.

### Keyboard

`s_ui_config::m_typeahead` enables [prefix lookup](ui.md#typeahead) in focused list boxes and open combos (32 scalars, 750 ms). Lists select immediately; combos require confirmation. The default remains single-initial cycling.

Tab and Shift + Tab move the focus, Ctrl + Tab changes the window, Space and Enter activate. Arrows move a slider by one step, Page Up and Page Down by
ten, Home and End to its limits. Lists, tabs, menus and radio groups are one stop too, arrows move inside.

If the focused control has no use for Page Up, Page Down, Home and End, they scroll. **Without a focus they stay the host's until the last mouse press was on
the UI.** Tab belongs to the UI from the start; a left click outside of the UI takes the focus away and gives Tab to the host until the next press on the UI.

### Limits

- Text is U+0020 to U+00FF in one font family. Text fields edit one line by code point, without an IME window. Passwords and numeric editors have no history.
- Single-value sliders and steppers use `s_ui_range` even for `int`: `float` limits and steps can lose precision beyond 2^24.
- Tooltips keep 512 bytes, notifications 512 of the text and 128 of the heading. Lists and combos look at their first 256 entries for their natural width.
- The per-context text measurement cache uses 64-bit fingerprints, not retained strings. Under pressure it keeps recent entries and grows to at most 131,072 slots (65,536 entries). Further misses still measure without caching. A successful font unload invalidates measurements and wrapped notice layouts before reuse.
- At most 32 windows, 64 open scopes and `s_ui_config::m_max_entries` (4096) controls. What does not fit is reported and does not react.
- The UI follows the renderer's DPI scale and has none of its own. Each scale needs up to four font atlases, which stay until the renderer dies.
- Serialize all calls with the renderer. No accessibility interface, no performance numbers yet.

## Proposals and migration

**Planned, not callable today** except where marked implemented. These sketches
describe migration, not final signatures. See [decisions](decisions.md) and [roadmap](roadmap.md).

- **UI (implemented):** opt into `ui_role::viewport` for custom dual-button drags and wheel input, or `leading_checkbox` for a left-hand check. Rebuild with the updated library. Older role numbers and the standard checkbox layout are unchanged; add the new role to exhaustive switches.
- **`c_window::covered_now()`** is additive. Link the updated library to query visibility before a frame. Coverage also recognizes clients at screen origin and ignores windows whose extended style cannot be read.
- **[Standalone DX11 images](#standalone-dx11-images) (implemented):** additive. Link the updated library to use the two free functions; existing image calls need no changes.
- **Managed targets:** rebuild the library and all callers together; `c_renderer` and `s_resource_stats` changed layout. The appended `m_live_targets` makes five-name structured bindings ill-formed. Add a sixth name or access members by name.
- **Hosted rendering (implemented):** additive ([Hosted rendering](#hosted-rendering)). One static library holds both
  backends, so a DX11-only host links the DX12 import libraries too.
- **Standalone DX12 lifetime (Phase 3 slice 1a; accepted on 2026-12-22):** no signature
  changed, but behavior did ([details](#standalone-dx12-lifetime)). `WM_CLOSE` hides the window instead of destroying
  it once something was submitted, a ninth context is refused, a stopped context refuses `initialize` and
  `recreate_swapchain_buffers`, and a DLL can stay loaded after `FreeLibrary`. **Migration:** do not expect a saved
  `HWND` to be destroyed at close; shut down on the initializing thread, and before initializing again after a stop; do
  not rely on `FreeLibrary` alone to unload.
- **DX12 time and memory limits (accepted on 2026-12-23; tested mainly on WARP):** rebuild every
  consumer. `s_context_config` and `c_context` grow, and the linker does not notice an old object file. A structured binding
  of `s_context_config` stops compiling. **Check lists that leave out inner braces, they compile and mean something else:**
  `s_context_config configs[] = { 64, 32 };` was two capacities and is now one context with a time limit of 32 ms. Write
  `{ { 64 }, { 32 } }`.
  **Behavior, standalone:** waits end after 5 s instead of never, and the context then skips frames until `try_recover`
  returns true. **Behavior, standalone and hosted:** memory above 512 MiB per context is refused, and so is new memory
  while earlier contexts hold 1 GiB. **Migration:** call `try_recover` after `end_frame` and leave the loop on
  `context_state::terminal`; `is_device_lost()` alone does not cover every stop. Programs that need more than a limit use a
  `c_context` with their own `s_context_config`. No value waits forever, `m_wait_timeout_ms = 600000` comes closest.
- **Input events (P10-002.a, implemented and reviewed):** additive ([Input events](#input-events)). `c_input` and `c_context` are about 25 KB larger.
  **Migration:** rebuild every consumer, the linker does not notice an old object file.
- **Optional UI (in development):** see [Optional UI](#ui). `notify` has a fourth, optional parameter since slice S6. Rebuild UI consumers for the trailing `s_ui_table_source::m_row_offset` and update structured bindings.
- **Opt-in controls and light look (implemented):** `make_theme(make_palette(ui_preset::light))` keeps light surfaces (`m_lifted`) and uses dark marks and status colors (`m_light`). Azure remains the default; earlier preset numbers are unchanged.
  **Migration:** rebuild UI consumers. `s_ui_text_field_desc` and `s_ui_palette` each have another trailing bool, default false. Update structured bindings and use an explicit type when taking the address of `range_slider`, now overloaded.
- **Look of the optional UI (2026-12-24): not additive.** Rebuild every consumer, `s_ui_theme`, `s_ui_palette` and `s_ui_metrics` grow and the linker does not notice an old object file.
  - **Another default look.** `default_ui_preset` is the new preset `ui_preset::azure`, before it was `slate`. The seven older presets have new colors too: darker, with quieter borders.
    **Migration:** for the old choice use `make_theme(make_palette(ui_preset::slate))`; the old colors themselves are gone.
  - **New roles in `ui_color`:** `surface_header_hot_top`, `surface_header_hot_bottom`, `surface_header_glint`, `surface_edit`, `border_button`, `border_check`, `border_check_hot` and `text_header`.
    They and `azure` stand at the end, so stored numbers keep their meaning; only `count` is another.
  - **A theme that a program fills role by role** stays as it is: `set_style` takes for a new role that is left out the older one that was used there, for example `border_check` from `border_control`
    and `text_header` from `text_primary`. That needs an `s_ui_theme` that starts empty, which has a constructor now and cannot be written as a list of colors any more.
    Do not clear it with `memset`: transparent black counts as chosen, so titles and rims of check boxes stay invisible. Write `s_ui_theme theme;`.
    **Migration:** a program that starts from `make_theme` or `s_ui_style` and replaces roles has to set the new ones as well, they have the colors of the preset.
    `override_color` for titles of groups, buttons or check boxes needs the new roles too.
  - **A palette of a program's own** gives darker panels and navy headers. `s_ui_palette::m_lifted = true` takes the first four colors as they are.
    Titles of groups have at least 4.5:1 in every state if the ink has it on the canvas.
  - **`s_ui_metrics::m_scrollbar` is 4 instead of 10 and means something else:** the thickness of the bar, which lies in free space that is there anyway. Before it was the width of a strip that
    areas kept free of content. **Migration:** remove a value that was chosen for the strip. At most 32; above 8 the content of a window gives way while there is a bar.
  - `s_ui_metrics::m_notice_bottom` is new: free room below the notifications, 0 by default.
- **Layers, text weight and metrics, `target_size`, `input`, `set_cursor` (new, tested on WARP; `set_cursor` in hidden library windows on the graphics card):** additive.
  Weight 400 is what descriptors drew before. **Migration:** rebuild every consumer, `s_text_desc` and `c_renderer` grow and
  the linker does not notice an old object file. A structured binding of `s_text_desc` stops compiling.
- **Indexed paths and image rotation:** rebuild the library and all consumers together. `c_renderer`, `s_draw_cmd`, `s_draw_list` and `s_image_desc` changed layout. Update structured bindings; the instance stride remains 76 bytes.
- **[Draw batches](#draw-batches), [parts of an image](#image-parts), `image_size` (new):** additive. A draw without `m_source` records what it did before.
  **Migration:** rebuild every consumer, `s_image_desc` grows and the linker does not notice an old object file. A structured binding of `s_image_desc` stops compiling.
- **Context (P03, implemented):** see Explicit contexts above and
  [resource lifetime](resource_lifetime.md#p03-lifetime-freeze). The default path
  and `render.reset()` then `window.reset()` are preserved.
- **Resources (P03, implemented):** typed generation-checked handles reject stale
  and wrong-kind use; recorded draws keep their slot. **Migration:** rebuild all
  consumers. The empty handle replaces integer 0: write `nullptr` or test `!h`,
  and use `is_valid` for liveness. In C++17 contextual conversion works in
  conditions, elsewhere use `static_cast<bool>(h)`. Numeric persistence,
  arithmetic and integer or cross-kind conversion are unsupported. Native GPU
  retirement (P03-007) remains planned.
- **External DX12 queue (implemented):** `cmd_queue` has no default any more and null
  returns `false`; the library no longer asks the swapchain for its queue.
  **Migration:** calls that left it out stop compiling. Pass the DIRECT queue given to
  `CreateSwapChainForHwnd` or `CreateSwapChainForComposition`. Parameter types and
  order, and so the exported symbols, are unchanged; `in_hwnd` keeps its default.
- **Advanced drawing (P04, partly implemented):** descriptors, snap, float clips and
  the DPI scale are callable (see [Descriptors and DPI](#descriptors-and-dpi-p04-implemented)).
  Legacy calls are unchanged and `vec2f` overloads were not added to the existing `{x, y}` calls; the two
  legacy outlines still order width and rotation differently. Remaining P04 work is in the roadmap.
- **Later modules:** effects and embedded 3D are planned. Shaped layout is CPU-only, not a renderer method. The optional UI is a class of its own beside it.
  Keep rendering independently usable. See [design system](design_system.md),
  [coding standards](coding_standards.md) and [testing](testing.md).
