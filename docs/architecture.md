# FlashGUI architecture

**Source audit · 2026-12-21 · `5886689` plus the pre-existing working-tree edits**
(`README.md`, `dll_demo/`, `injector_demo/`); map, modes and counts updated 2026-12-22. This describes the files on disk, not
an assertion that a build, device or failure path was exercised. [Public API](public_api.md)
explains how to call the library. [Decisions](decisions.md) records why the
[target architecture](#target-architecture) differs from today's implementation.

Today FlashGUI is a Windows static library with **one active renderer, one window
wrapper and one global input stream**. Both backends consume the same ordered list
of instanced quads. No widget runtime is required to draw. The
[optional UI](#optional-ui) sits above the renderer and is in development.

## Repository map

| Boundary | Where to look | What belongs here today |
| --- | --- | --- |
| Consumer surface | [flashgui/include/](../flashgui/include/), [flashgui.cpp](../flashgui/flashgui.cpp) | Umbrella and native entry points, declarations and exposed value types; validation, backend selection, globals and lifecycle helpers. |
| Frame recording | [renderer.cpp](../flashgui/renderer.cpp), [draw_list.h](../flashgui/include/flashgui/draw_list.h) | Immediate drawing, box/line/triangle construction, clips, CPU instances and adjacent runs. The renderer keeps no scene between frames. |
| Repeated draws | [draw_batch.h](../flashgui/include/flashgui/draw_batch.h), [draw_batch.cpp](../flashgui/draw_batch.cpp), `build_batch` and `draw_batch` in `renderer.cpp` | `c_draw_batch`, owned by the application: descriptors with copies of their strings, and the instances that the last renderer made of them. It refers to a renderer only by the identity of its resource table, owns nothing of the GPU and holds no pin: after a removal in that table it looks its textures up again. The draw copies into the frame's stream, so backends, uploads, limits and hosted tickets are untouched ([ADR-015](decisions.md)). |
| Assets | [fonts.h](../flashgui/fonts.h), [fonts.cpp](../flashgui/fonts.cpp), [image_decoder.h](../flashgui/image_decoder.h), [image_decoder.cpp](../flashgui/image_decoder.cpp), `renderer.cpp`, [resources.h](../flashgui/resources.h), `flashgui/images/stb_image.h` | DirectWrite collection, metrics, rasterization and atlas cache. The private decoder TU alone defines the stb implementation and owns decoded straight RGBA8 storage until `renderer.cpp` uploads it once on the caller thread; it has no backend, thread, cache or extra copy. UTF-8 layout, premultiplication and pending texture frees remain in the renderer translation unit. |
| Platform | [window.cpp](../flashgui/window.cpp), [window_control.cpp](../flashgui/window_control.cpp), [window_frame.cpp](../flashgui/window_frame.cpp), [frame_pacer.cpp](../flashgui/frame_pacer.cpp), [input.cpp](../flashgui/input.cpp), [win32_input.cpp](../flashgui/win32_input.cpp) | Window creation/attachment, pushed input snapshots, message translation and optional host input provider. The standalone window procedures are in `window.cpp`, setters and messages of a described window in `window_control.cpp`, its rules as functions without a window in `window_frame.cpp`. `frame_pacer.cpp` decides when the next frame is due and waits. |
| Optional UI | [ui.h](../flashgui/include/flashgui/ui.h), [ui_style.h](../flashgui/include/flashgui/ui_style.h), `flashgui/ui*.cpp`, [ui_state.h](../flashgui/ui_state.h) | Windows, controls, layout, event routing, style and the default painter. In development, see [below](#optional-ui). |
| Graphics | [backend.h](../flashgui/backend.h), [DX11](../flashgui/dx11_backend.cpp), [DX12](../flashgui/dx12_backend.cpp), [DX11 hosted](../flashgui/dx11_hosted_backend.cpp), [DX12 hosted](../flashgui/dx12_hosted_backend.cpp) | Private `c_backend` interface and four implementations. The two hosted ones derive from `c_hosted_backend` (`hosted_backend.h`); each shares its API's pipeline (`dx11_pipeline.*`, `dx12_pipeline.*`) with the other backend of that API, and `hosted.cpp` implements the calls of `hosted.h`. DX12 hosted adds `hosted_frames.h` (ticket state machine), `hosted_uploads.h` (use masks and upload readiness) and `dx12_hosted_inventory.h` (what a context holds). `dx12_custody.*` accounts for standalone and hosted DX12 contexts and retains their unproven work. `dx12_pipeline.*`, `dx12_frame_resource.h`, `dx12_root_sig_builder.h`, `dx12_pso_builder.h` and `dx12_shader_loader.h` are backend helpers, not consumer headers. |
| Shader assets | [shaders/](../flashgui/shaders/) | Shared `vertex.hlsl` and `pixel.hlsl`. DXC and bin2c produce SM6 objects and embedded C arrays; FXC produces the SM5 `dx11_shaders.h`. DX12 copies the arrays into blobs at setup. No runtime HLSL compilation. Rebuilding C++ alone does not regenerate these assets. |
| Build and packaging | [solution](../flashgui.sln), [library project](../flashgui/flashgui.vcxproj), [CMake](../CMakeLists.txt), [cmake/](../cmake/), [ports/flashgui/](../ports/flashgui/) | MSBuild x64 is the reference path. `vcpkg.json` requests `directx-headers` for internal use and `vcpkg-configuration.json` pins the registry. CMake describes the same sources, a static `flashgui::flashgui` export, the installed public headers and optional executable examples (off by default); it was repaired in P02-003 and verified locally with Ninja ([tests/package](../tests/package/README.md)), accepted for local evidence only, and older than the current source and header lists. The overlay port has placeholder revision and hash and its restore was not run. Optional examples never gate the core, the optional UI is part of the core library, and no effects or 3D target exists; later ones must depend on the core, not the reverse. See [build status and shader workflow](build.md), not just the package declarations. |
| Standalone example | [exe_demo/winmain.cpp](../exe_demo/winmain.cpp) | Backend selection, message pump, alternate input source, shapes, text, clips and image test card. [image_to_bytes.py](../image_to_bytes.py) is a separate file-to-header utility, not a runtime decoder or build step. It emits `<stem>_png_data`; the checked-in demo uses `logo_png`, so it is not a drop-in regenerator for that header. |
| UI example | [ui_demo/](../ui_demo/winmain.cpp) | The optional UI in a library window: [gallery.h](../ui_demo/gallery.h) has the values of all pages, [gallery.cpp](../ui_demo/gallery.cpp) the frame around them, one `page_*.cpp` each page. The library decides when a frame is drawn. Uses the public headers only. |
| Host examples | [hosted_demo/winmain.cpp](../hosted_demo/winmain.cpp), [user_swapchain.cpp](../hosted_demo/user_swapchain.cpp) | DX12 with an application HWND, or with an application device, queue and composition swapchain. The example's clear, resize, present and per-present GPU wait belong to the host, not to the external renderer contract. |
| Other solution projects | `dll_demo/`, `injector_demo/` | Separate integration demonstration and supporting executable. Their lifecycle and demo-only dependencies are not part of `flashgui.lib`, its installed headers or the core architecture. No runtime validation of this integration here. |

`_scratch/` is local working space, not a permanent test suite. At the audited revision
there were no `tests/` or `benchmarks/` trees; P01 has since added untracked
`tests/` (CPU, lifecycle, WARP and `owned_pixels` runners) and `benchmarks/`
(see [handoff](handoff.md); the test-only readback macro is private to `tests/owned_pixels`). Examples illustrate paths;
they do not establish parity, correctness or performance.

## Current ownership and setup

```text
fgui::window  unique_ptr<c_window>   -> owns standalone HWND or borrows host HWND
fgui::input   c_input                <- pushes from application or Win32 provider
fgui::render  unique_ptr<c_renderer>
  ├─ s_draw_list, target rect, clip stack, pending texture IDs, FPS/frame flags
  ├─ unique_ptr<c_fonts>             -> borrows c_backend*, owns CPU atlas records
  └─ unique_ptr<c_backend>           -> c_dx12_backend, c_dx11_backend, c_dx11_hosted_backend OR c_dx12_hosted_backend
       └─ native objects, targets, texture slots, uploads and completion tracking
```

`initialize_renderer` in `flashgui.cpp` installs the window first (DX12 reads it),
constructs and initializes a backend, transfers it to a local renderer, then calls
`c_renderer::initialize` to create fonts and set the target rect. Only then is
`render` published. Wrappers check applicable window/swapchain arguments; on an
active renderer the backend type check can report success **without rebinding**,
even if mode, HWND, count or device would differ. A different backend returns
`false`. This is not a recovery or switch mechanism.

Setup uses exceptions internally. The factory catches construction failures,
logs, resets the window and returns `false`; local owners unwind. DX11 also calls
`shutdown` on setup failure. Concrete destructors call `shutdown`; DX12 guards
repeat shutdown. A missing DirectWrite factory fails setup even for shape-only
callers. Collection acquisition is a separate unchecked case, discussed below.

| Mode (both backends) | Ownership, input and sizing | Clear and present on an active frame |
| --- | --- | --- |
| Standalone | Library creates a Unicode window (initial client request 800 × 600), device and chain. Application pumps messages. `WM_SIZE` records nonzero changes; renderer skips the latched resize frame. Standalone messages feed input by default. | Clears transparent black before draws, including empty frames (P03-002.b). DX11 does today; DX12 clears only when it owns the buffers (`!hooked`); before this it had no standalone clear. Backend presents. |
| Host HWND | Caller keeps window and message pump. Library creates graphics objects, polls client size and skips iconic/empty clients. Caller feeds input. Optional per-pixel alpha uses a premultiplied DirectComposition swapchain and visual rather than a plain HWND chain. | Both clear transparent black and present. Plain HWND presentation does not imply desktop transparency. |
| Native external swapchain | Caller keeps HWND, device and chain alive, orders host work, supplies input and controls resize. External chain pointer is borrowed; the backend retains device and queue/context references. Back-buffer views/resources are obtained for the frame, not kept as owned targets between frames. | Neither backend clears or presents. Host draws first, FlashGUI draws, host presents and calls `post_present`. Host handles its own presentation errors. |

**DX11 hosted** (accepted on 2026-12-22) is a fourth mode with no window or swapchain: the host
owns the device, immediate context, target and presentation, and `end_frame_hosted` replays the draw list into that
context and restores its state ([design](hosted_rendering_design.md#8-dx11)).
**DX12 hosted** (accepted on 2026-12-22, WARP, plus short [runs on one graphics card](handoff.md#first-graphics-card-run)) records into the host's
open list, and the host reports each frame's fate by ticket so that memory is reused only after proof
([completion](hosted_rendering_design.md#5-dx12-completion), [uploads](hosted_rendering_design.md#6-dx12-uploads),
[recording](hosted_rendering_design.md#7-dx12-recording)).

- **DX12** defaults to a library-created DIRECT queue in owned modes. Device
  creation tries feature levels 12_1, 12_0, 11_1 and 11_0 on the selected
  adapter; a successful device alone does not establish SM6 pipeline support.
  External mode needs the actual creation queue, not just any queue on that
  device. The argument is required, null fails initialization.
  Provide the HWND for a windowless chain rather than relying on the window
  wrapper's process-window heuristic. The external branch (`hooked` internally)
  follows `GetDesc1` and the buffer index, not an HWND minimization policy.
- **DX11** requires feature level 11_0 or higher and deferred context support.
  Owned creation tries hardware then WARP. External mode takes the HWND from the
  caller or `OutputWindow`, and checks client availability even on an external
  chain. Serialize all immediate-context access with the host. No queue argument.
- Owned chains default to sync interval 1. Interval 0 can use tearing only on a
  supported, appropriately created, windowed non-composition chain. Neither
  backend takes over host presentation policy for native external rendering.

## Current frame and data flow

1. **Publish.** `c_renderer::begin_frame` drops an unfinished CPU list, processes
   its deferred frees and ends that input frame if necessary. It publishes input,
   updates a count of frame starts, latches `window->needs_resize()` and calls
   backend begin. Each backend first abandons old recording. On a latched resize
   the renderer abandons this recording and acknowledges the flag. It refreshes
   the target bounds, clears the clip stack and marks the CPU frame open. This
   happens even if the backend did not obtain a drawable target.
2. **Record.** Draw calls append `s_shape_instance` values under the current
   intersected scissor, defaulting to the target. Empty scissors suppress pushes;
   this is not general per-shape visibility culling. A negative box extent is
   normalized for shapes but mirrors an image. Line endpoints occupy `params`;
   triangle points occupy `uv` and `params`. Lines and triangles use expanded
   bounds and analytical coverage, not public indexed geometry. See
   [rendering contracts](rendering_contracts.md) for sampling, coordinate,
   stroke, clipping and blending details.
3. **Batch without sorting.** One 76-byte instance stream plus `s_draw_cmd`
   ranges (`first_instance`, `instance_count`, `texture`, `scissor`). With equal
   scissors an untextured shape joins the current run; a textureless run can take
   its first texture. Only glyphs and images sample. A different scissor starts a run
   even with the same texture. Slot 0 is white; a missing slot binds transparent
   slot 1, which does not hide untextured neighbors.
4. **Submit.** Unless skipping the resize frame, renderer end passes the list by
   const reference to `submit` and calls backend end. A backend without a recording
   skips both operations. Normal replay copies the instance block once, changes
   texture/scissor as needed and calls `DrawIndexedInstanced` with six persistent
   quad indices per run. The renderer then clears its list (retains capacity),
   closes the CPU frame, destroys queued textures and ends input. No completion
   or success result is returned to the caller.
5. **Cancel instead.** After an exception while recording, `abandon_frame` on the
   **renderer** discards the open backend recording, CPU list and input edges,
   and processes pending frees. DX12 closes without executing transitions; DX11
   finishes and discards deferred commands. This cannot undo an execution or
   an independent upload already submitted. Pending frees may block.
6. **Wait.** After everything else `end_frame` hands over to the `c_frame_pacer` of the renderer. It waits only for a swapchain that the library
   presents, and only if a limit, a slowdown or `redraw_after` says so ([rules](public_api.md#frame-rate-and-slowdown)). `c_frame_schedule` has the
   arithmetic and takes every time as a parameter. The pacers of a library copy are in one list behind a lock, so that a thread with
   several windows waits for the earliest. A window tells its pacer about input, focus and its end.

### Backend work behind the same interface

| Responsibility | DX12 | DX11 |
| --- | --- | --- |
| Acquisition and reuse | `s_frame_resource` per back buffer, with allocator, command list, fence/event and growing mapped instance heap. Wait before resetting that slot; replaced heaps survive to reset. Owned chains retain buffers; external frames fetch the current buffer. | Acquire buffer 0 and make a view for the frame. Record on a private deferred context. Map dynamic projection/instance buffers with write-discard. |
| Execution | Record `PRESENT → RENDER_TARGET → PRESENT`, execute, release the frame's reference and signal its fence. `post_present` refreshes the index. | Finish then execute on the immediate context, requesting state restoration for external chains. Drop command references. `post_present` checks removal and client availability. |
| Resource traffic | Separate upload list, staging memory and blocking fence wait on the same queue. One shader-visible SRV heap. | Immutable RGBA textures and SRVs. GPU flush uses an event query, immediate `Flush` and polling. |
| Size changes | Rebuild from actual description, including frame count and format/sample-dependent pipeline. Retries back off and can use old buffers in the interim. | Read dimensions from the buffer. Owned resize follows the client; failure skips rendering and delays same-size retry. |

**Frame ownership during resize.** The [resize, loss and shutdown procedure](resource_lifetime.md#resize-loss-and-shutdown)
requires ending or abandoning the renderer frame before releasing targets.
`release_swapchain_buffers()` reaches the backend via `s_backend_access`;
`render->release_resources()` delegates to the same backend method. Both can
discard command recording without clearing `m_frame_open`, the CPU draw list,
pending texture frees or input edges.

Frame errors can skip work or latch device loss; recovery is not automatic. A standalone DX12 context also stops for
good when GPU completion cannot be proven ([slice 1a](resource_lifetime.md#owner-approved-dx12-contract)).
The renderer destructor calls backend shutdown, then the fonts member is destroyed
before the backend object. Only the standalone wrapper destroys its HWND. The
independent `input` object survives both resets.

### Input and typography

- Standalone messages go to the `c_window` that owns the HWND, not through the
  global window. DX11 windows share one class whose procedure, `hk::window_procedure`,
  finds the window in the HWND's user data. Each standalone DX12 window has its own
  class and procedure, which find it through its custody entry (`dx12_custody.h`);
  `hk::window_procedure` forwards to them for hosts that subclass such a window.
  `c_window` manages capture, size and close messages.
  Both procedures call `c_window::handle_message` first: message hook, close request, limits, DPI and a frame that the
  program draws. A native call there can end the window or its context, so each step asks `s_window_watch` before it goes on.
  `win32_input_translate` or an optional `c_win32_input` can feed a host stream.
  `c_input` merges pushes under a mutex, publishes `s_input_state` for the render
  thread and clears transients on end. Both edges can survive one interval;
  repeated edges are flags. The ordered log is `c_input::events()`, published
  and cleared with the snapshot ([input events](public_api.md#input-events)). Snapshot access does not
  synchronize renderer, window or resource operations.
- Images are decoded or copied, premultiplied on the CPU and uploaded. Fonts use
  `IDWriteFactory2`, one system family/weight/style/em-size key per cached atlas,
  glyph analysis and grayscale coverage packed into RGBA. `layout_text` walks
  UTF-8 for measurement and drawing. Advances stay fractional; glyph origins are
  snapped to whole pixels. The U+0020–U+00FF table substitutes `?`, not shaped
  fallback runs. Family-based measurement can build/upload a font even though
  the method is `const`. No dynamic glyph insertion, shaping, bidi layout or
  automatic wrapping is provided.
- Images and atlases share 254 user texture slots. Font numbers index a separate
  map, not necessarily their texture slot. Unload during recording defers texture
  destruction but removes a font's lookup immediately. See [resource lifetime](resource_lifetime.md)
  for the distinction between command references and GPU completion.

### Optional UI

Slices S1 to S6 of P10 to P13, 2026-12-23, tested with a recording backend, on a graphics device only in part. The dependency has one direction:

```text
application ──> ui.h ──> renderer.h, input.h, drawing.h      never the other way
                 └─> ui_style.h
```

It lives in the same static library in object files of its own. No core file names it, `flashgui.h` does not include it and it has no global with a
constructor, so a program without the UI links nothing of it (`tests/header_checks.py` checks the link map). It uses the public headers of the core only,
no backend, font or resource header, and owns no GPU object.

| File | Content |
| --- | --- |
| [ui.cpp](../flashgui/ui.cpp) | Context, frame, scopes, the table of entries kept between frames, reported problems |
| [ui_route.cpp](../flashgui/ui_route.cpp) | Events to controls, focus, keys, wheel, cancel |
| [ui_color.cpp](../flashgui/ui_color.cpp), [ui_keybind.cpp](../flashgui/ui_keybind.cpp) | Color field with its picker; shortcut field and names of keys |
| [ui_text.cpp](../flashgui/ui_text.cpp) | Label; measuring with a cache, cutting, breaking lines (tooltips and notifications use it too), drawing text |
| [ui_window.cpp](../flashgui/ui_window.cpp), [ui_layout.cpp](../flashgui/ui_layout.cpp) | Window, group, scroll area; row, check row, columns |
| [ui_basic.cpp](../flashgui/ui_basic.cpp), [ui_choice.cpp](../flashgui/ui_choice.cpp), [ui_nav.cpp](../flashgui/ui_nav.cpp) | Button, check box, own controls; toggle, radio, list, combo, keyed table; tabs, navigation, tree |
| [ui_popup.cpp](../flashgui/ui_popup.cpp) | Popup, dialog, menu |
| [ui_slider.cpp](../flashgui/ui_slider.cpp), [ui_values.cpp](../flashgui/ui_values.cpp) | Slider, range slider; stepper and typing into value boxes |
| [ui_edit.cpp](../flashgui/ui_edit.cpp), [ui_text_field.cpp](../flashgui/ui_text_field.cpp) | One line of text with caret and selection; keys, mouse, clipboard, text field |
| [ui_style.cpp](../flashgui/ui_style.cpp), [ui_paint.cpp](../flashgui/ui_paint.cpp) | Presets and metrics; the default look of every part |
| [ui_notice.cpp](../flashgui/ui_notice.cpp) | Tooltip, notification, progress, badge, section |
| [ui_state.h](../flashgui/ui_state.h) | Everything a context holds, shared by the files above. It includes `ui_layout_state.h`, `ui_popup_state.h`, `ui_edit.h`, `ui_capture_state.h` and `ui_notice_state.h`, one struct each for the slices |

`ui.begin_frame` routes all events of the frame to the controls of the last completed one, then the application calls its controls, and each takes
its own events ([ADR-012](decisions.md)). Windows are [layers](public_api.md#layers) of the renderer ([ADR-011](decisions.md)). Calls and limits: [public API](public_api.md#ui).

## Audit findings and constraints

These are source observations and failure hypotheses to test, **not reproduced
runtime failures**. They explain where to put regression coverage before moving code.

| Observed constraint | Risk or cost to check |
| --- | --- |
| Global dispatch and input, DX12 reads global window state, window and renderer both participate in resize. Frame and backend recording flags are distinct. | Another HWND, repeated initialization, lost devices or interleaved resize/abandon can expose stale state. A valid HWND is not proof of a drawable target. |
| Public image/font handles are typed and generation-checked (P03); the raw `texture_handle` slot is still a recycled 16-bit index and backend slots are untracked by last use. | Stale public handles are rejected; native reuse still relies on deferred release and queue waits, not completion proof. Whole-queue waits on destruction and synchronous DX12 uploads can stall the host. |
| DX12 execution precedes fence signaling. In external and caller-window modes some flush results and event wait results are ignored and upload staging is local (standalone differs since slice 1a). `create_targets` uses allocator presence as a frame initialization check. | Failed signals/waits are not evidence of completion. Exercise partial allocation/retry, submitted-but-untracked work, descriptor reuse and shutdown under failure. |
| DX12 `upload_static` in `create_quad_geometry` transitions both `quad_vb` and `quad_ib` from `COPY_DEST` to `VERTEX_AND_CONSTANT_BUFFER`. `end_upload` and `end_frame` issue separate `ExecuteCommandLists` calls. | This is not a proven defect. On GPU completion of the upload, buffers decay to `COMMON`, allowing implicit promotion to `INDEX_BUFFER` on the later index read. No decay occurs between lists in one call. Before combining uploads and draws, verify the promotion assumptions and first indexed draw in a D3D12 debug-layer fixture. |
| Factory and system-collection acquisition are guarded (P08-001.a). Texture-free count controls retry of upload failures, while raster failures are cached. | Transient raster failures may persist. Repeated distinct keys can grow CPU caches. |
| Geometry and raw-image size arithmetic precede full validation. Vector growth and cache inserts can allocate. DX11 can skip an oversized/failed upload; DX12 can draw a prefix after heap growth failure. | Exercise extreme inputs and allocation failure. Do not infer `noexcept`, all-or-nothing submission or identical fallback behavior from the convenience API. |
| Duplicated input layouts, quad constants, slot conventions, presentation logic and build inventories; demo polling is repeated. DX11 uses field offsets, DX12 includes literal offsets. | Check CPU/HLSL layouts and both embedded outputs together. Share invariants and fixtures, not native synchronization code. PCH dependencies can mask missing includes. |
| One instance per accepted nonblank glyph or primitive, even for large sparse bounding boxes. Alternating textures/clips split draws; idle targets can still incur CPU work. | Measure overdraw, upload bytes, command count, cold atlas builds and waits, not only `get_fps()`. See [performance](performance.md). |

## Target architecture

**Approved direction, not installed classes or a proposed file move.** Arrows mean
“uses”; the context assembles and owns each lifetime once. The concrete legacy
facade representation is undecided.

```text
application ──> explicit c_context  <── default-context convenience API
                    ├─ c_window + per-HWND routing ──> c_input <── input providers
                    ├─ c_renderer ──> c_input (frame boundary)
                    │             ├─> c_draw_list (ordered ranges, clips, state)
                    │             ├─> c_fonts ──> c_resources
                    │             └─> c_resources + c_backend (submission)
                    └─ c_resources ──> c_backend (allocation and completion)
                                        ↑ implemented by DX11 or DX12

optional c_ui_context ──> input snapshot + renderer; behavior separate from style
optional vectors / persistent lists ──> ordered drawing and resource contracts
optional effects / embedded 3D ──> offscreen targets ──> ordered image composition
optional profiling ──> frame, resource and backend measurements
```

- `c_context` coordinates setup, per-window dispatch, failures and teardown. Route
  legacy convenience calls through one default lifetime without two owners. A
  resettable owning global cannot simply become a borrowed pointer. Preserve
  working reset sequences or explicitly version and document a transition.
- `c_renderer` coordinates frames and drawing, not platform dispatch, image
  decoding, resource retirement, text shaping or widget state. Evolve today's
  `s_draw_list` into a command recorder (`c_draw_list`) with specialized ranges
  for indexed geometry and passes. Preserve the compact primitive path and never
  reorder across clips, transparency, target changes or read/write dependencies.
- `c_resources` validates typed, generational identities and tracks recorded uses
  separately from submitted GPU uses. Retire allocations, descriptors and upload
  storage only after final completion; abandonment cancels only unsubmitted uses.
  Keep native synchronization, barriers and interoperability inside the backend.
  `c_fonts` should use DirectWrite shaping, face-aware glyph caches and shared
  layout results for measurement and drawing. Keep basic text available without
  the optional layout facilities.
- Optional UI owns interaction, layout and styling state per context, not inside
  the renderer. Effects and 3D consume offscreen rendering, not the other way
  around. Embedded viewports produce UI images, not a general scene engine.
  See [design system](design_system.md). Core must remain usable without them.

### Incremental migration

Phase IDs refer to the [roadmap](roadmap.md), not a mandatory serial schedule.
Use [testing](testing.md) for evidence and [coding standards](coding_standards.md)
for implementation conventions.

1. **P00 audit, P01 regressions and benchmarks, P02 build/modules.** Capture
   calls, pixels, lifetime behavior and costs on both backends. Check consumers
   and both shader variants as responsibilities move behind existing headers.
2. **P03 context and lifetime.** Establish submission outcomes and reliable
   completion before removing waits. Move dispatch and identity behind existing
   calls. Exercise two windows, partial setup, rebind, stale handles, resize,
   abandonment and shutdown before enabling longer-lived lists.
3. **P04 drawing, P05 transforms/lists.** Add explicit geometry and descriptors.
   Compare order, clips and primitive cost as indexed ranges are introduced.
   **P06 vectors** and **P07 targets** can then use that stream independently.
   **P08 typography** needs safe atlas updates and consistent coordinates, not
   a completed vector renderer.
4. **P09 effects** and **P15 embedded 3D** depend on safe offscreen targets,
   not widgets. **P10–P14 UI** build on routed input and shared geometry, not
   effects. **P16 release** verifies the supported combinations, including the
   renderer alone.
