# Testing FlashGUI

Build, runtime, visual inspection, pixel parity, GPU validation and performance are **separate results**. Report exactly which ones ran. A successful link does not exercise a backend, and two good-looking screenshots do not establish parity.

## Recorded baseline, not a test suite

**Phase 0, 2026-12-21:** `5886689` plus seven pre-existing README and integration/support changes. See [build evidence](build.md) for the two incremental x64 builds, targets, tools and logs.

| Path | Evidence | Limits |
| --- | --- | --- |
| Debug and Release x64 | `flashgui`, `exe_demo`, `hosted_demo` built; each build exited 0 with zero warnings and errors | Not clean builds or the whole solution. No Debug runtime result. |
| Release `exe_demo --dx12` and `--dx11` | Core launched each and inspected its window via desktop screenshots at 96 DPI, 816 × 639 **outer** pixels. F2 showed polled input on DX11. Both windows were closed. | Session-only inspection; no saved goldens, pixel comparison, GPU validation or general input test result. |
| `hosted_demo` | Built only | Neither mode run. No external-swapchain runtime evidence. |
| DLL and support projects | Excluded; neither built nor run | The DLL integration path cannot be run in this environment. |

**Separate Phase 0 QA check, 2026-12-21:** Both `cpp` examples in the [public API guide](public_api.md) compiled without warnings using x64 MSVC `/std:c++17 /EHsc /permissive- /W4 /MT /utf-8 /Iflashgui\include` without a precompiled header. QA linked the standalone example against `x64\Release\flashgui.lib` and Windows SDK libraries; the LTCG message was informational. The second example compiled only, inside `draw_outlines()` with `#include <flashgui.h>`. Neither example was executed. Artifacts: `_scratch/phase0-snippets/`.

No obvious unintended visual defect was seen on the navy test card: thin/thick strokes, rotations, triangle tips, accented Latin and descenders in red measurement outlines, logo, clipped panel and green blending were visible. The two `?` fallbacks are intentional. This observation does not certify other scales or scenes. See [performance](performance.md) for the FPS observations and their limitations.

The Phase 0 baseline above predates tests. P01 has since added tracked `tests/` (`flashgui_tests`, `ansi_jp`, `owned_pixels`) and `benchmarks/` (`flashgui_benchmarks`); see [tests/README.md](../tests/README.md) for commands and [handoff](handoff.md) for results. Case groups differ in what they exercise: the renderer cases use a fake recording backend (CPU command recording only); the lifecycle failure cases use a **scripted** backend (caller behavior, not native faults); the GPU cases use real D3D11/D3D12 devices on external WARP hosts, and the owned cases real library-owned swapchains (`owned_pixels` adds exact selected-pixel readback on hardware through a test-only private backend variant; see [its README](../tests/owned_pixels/README.md)). Real-device DX11 blocking-wait cases are in [dx11_wait_tests](../tests/dx11_wait_tests.md) (each passed twice per configuration; no latency threshold, not a device-loss test). Deterministic ANSI decoder cases need no layout ([ansi_tests](../tests/ansi_tests.md)); since 2026-12-23 the Japanese-layout case runs here and only the zero-page layout case skips. A [source-copy build check](../tools/verify_clean/README.md) covers build inputs only: it runs nothing and is not a Git checkout. None is arbitrary-scene or cross-adapter parity evidence, and the benchmarks are measurements, not gates. Diagnostic control studies ([benchmarks/controls](../benchmarks/controls/README.md)) are not acceptance runs. The local scratch programs below are not shipped or CI gates. The rest of this guide describes how to verify a change and what permanent coverage to add, **not** additional runs or implemented roadmap features.

## Checkout runner checks

**P01-001.a, 2026-12-29.** The [clean checkout](build.md#clean-checkout) built the tracked C++17 runner and legacy consumer without a PCH in Debug and Release x64. From that clone root, run `x64\Debug\flashgui_tests.exe` with one row's arguments at a time, then repeat with `x64\Release\flashgui_tests.exe`. Both configurations gave the same single-case result and exit code per invocation:

| Arguments | Result | Exit |
|---|---|---:|
| `--self-test pass` | PASS | 0 |
| `--self-test fail` | FAIL (deliberate) | 1 |
| `--self-test skip` | SKIP (deliberate, not a pass) | 3 |
| `--case legacy_consumer` | PASS | 0 |
| `--case draw_batch_order` | PASS | 0 |

`draw_batch_order` uses the recording backend without a window. It was selected **instead of** `draw_order`, which creates a message-only HWND. This checks case selection, not a repeat of P01-001.c's texture and scissor assertions or the full suite. Ignored logs: `_scratch/dec29b/checkout/logs/` (`cpu-Debug.txt`, `cpu-Release.txt` and individual case logs).

## Choose the checks

Use the [build instructions](build.md) from the repository root with tool-level `lock: "msbuild"` for **every** MSBuild call. Keep temporary fixtures, logs and window captures in `_scratch/<agent-name>/`. Verify the binary is from the intended configuration and includes the latest sources, embedded shaders and linked library. An existing executable or an earlier successful build is not enough. Close stale demos before relinking.

| Change | Minimum relevant checks |
| --- | --- |
| Documentation only | Check claims, commands, links and status against code and evidence. No rebuild of unchanged code required. |
| C++ implementation | Build affected targets, resolve introduced errors and warnings, run focused tests through the changed code and a real caller, inspect the diff. |
| Public API or header | Also build affected consumers and usage examples; check an independent C++17 consumer without the library PCH, source compatibility and [API documentation](public_api.md). |
| Rendering, shaders or visual output | Build both backends and `exe_demo`, regenerate both shader sets for HLSL edits, inspect actual frames, compare equivalent scenes, exercise interactions and validate resource lifetimes and available debug layers. |
| Lifecycle, resource or architectural change | Also test partial initialization, repeated setup, shutdown, abandonment, resize, failure and recovery in affected ownership modes. Request independent architecture / GPU review. |
| Performance-sensitive path | Establish a before baseline, repeat equivalent workloads after the change, measure and investigate meaningful regressions. Keep visual and correctness checks. |

Choose the affected combinations; record omissions and reasons. Run Debug x64 for diagnostics and Release x64 for shipping behavior and measurements. For each graphics change cover **DX12 and DX11**, not two runs of the default backend. Record actual adapter, hardware vs WARP, OS/driver, fonts, client/back-buffer size, DPI, format, buffer count, sync interval, layer status and scene/input sequence. Include small, normal and large targets, non-integral DPI scales and multiple frames in flight when relevant.

## Standalone and visual checks

Run separately, closing each before the next. Substitute `Debug` for diagnostics. With no argument the demo selects DX12; use the explicit flags for comparisons.

```bat
x64\Release\exe_demo.exe --dx12
x64\Release\exe_demo.exe --dx11
```

1. Confirm initialization succeeded, the **FlashGUI** window draws successive frames, and the console/debug output has no unexplained failures. Check the Verdana and Impact fonts are available before interpreting text differences.
2. Capture the application window, not unrelated desktop content. Inspect the actual screenshot with Vision at native scale. Check alignment, spacing, clipping, text legibility, coverage, blending and draw order against [the test card source](../exe_demo/winmain.cpp).
3. Inspect the eight-direction 1 px and 2 px lines, thin bars, inside borders, rotated boxes and ellipses, circles and unclipped triangle tips. Check logo scaling and the tinted white texture. The orange circle and text stop at the panel edge; the nested translucent green rectangle is restricted to `[600,780) × [320,360)` in client pixels when fully visible.
4. Check the red outlines around measured multiline text, tabs, accents and `gyjpq`. The current atlas covers U+0020–U+00FF; the euro sign and Japanese example deliberately display as `? ?`. The demo's typed-text readout separately maps non-ASCII input to `?`; inspect `s_input_state::text_input` for Unicode input tests.
5. Move, click, hold, release, scroll and type; compare counters and one-shot transitions. Hold Insert for the large logo. Toggle F2 between window messages and polling; the demo's polled source supplies no typed text or wheel events. Check focus loss while pressed and return to the message path. Exercise any changed controls, resize repeatedly, minimize and restore, then close the demo and check shutdown.
6. Reproduce and correct unexpected visual or interaction defects, rebuild and repeat the affected checks. Keep before/after captures with identical conditions. Do not replace a reference merely because the current output differs.

## Integration matrix

| Ownership | DX12 | DX11 | What to establish |
| --- | --- | --- | --- |
| Library window and swapchain | `exe_demo --dx12` | `exe_demo --dx11` | Window messages, frame submission, owned presentation, resize and close. |
| Application HWND, library device and swapchain | `hosted_demo a` (composition); fixture for plain HWND | Application fixture with `initialize_dx11(hwnd, …)` | Transparent clear, correct plain vs premultiplied composition, client-size polling, host input, minimize/restore, no destruction of the caller's window. |
| Application swapchain | `hosted_demo b` plus fixture with the creating queue | Fixture with a deferred-context-capable device; serialize immediate-context access | Host content preserved, no library clear/present, caller presents once then calls `post_present()`. Verify state restoration, buffer release and format/count changes. |

For an authorized hosted test, launch `x64\Release\hosted_demo.exe a` or `x64\Release\hosted_demo.exe b` individually in a dedicated test desktop. Both are **DX12**, not backend selectors. Check the client-edge outline, centered crosshair, 50% alpha quad over a known background and mode label. End exits. Use an application-owned fixture for cases the [hosted demo](../hosted_demo/winmain.cpp) does not expose.

For external resize, follow [Resize, loss and shutdown](resource_lifetime.md#resize-loss-and-shutdown). Verify that no FlashGUI references block a valid resize and no draws reach released targets during the skipped interval or after a failed resize. After recovery, check every back buffer: the outline must meet the new edges, the crosshair must be centered and untouched host pixels must remain intact.

## Tests that touch the desktop

Tests that create many windows or devices can disturb the desktop compositor. So **everything that creates a window, a desktop, a swapchain or a device, WARP included,
runs in one [batch](../tests/README.md#desktop), watched, and only when whoever uses the PC agrees.** The batch stops by itself when the compositor restarts, Windows
reports an error of the desktop or the card, a `Present` fails or a device is lost; then report the case and do not start again. **Tests run on WARP.** The [graphics card](../tests/README.md#graphics-card) needs `FGUI_HARDWARE=1`, a marked case and the permission of whoever uses the PC; benchmarks need `--hardware`.

- **Only what the change needs.** Name the cases in a file for `--batch`. No loops over `--case`, no mutants through real windows.
- **Do not record "before" again.** Keep the traces of an accepted state with their `summary.json`. `native_dx12` and `native_hosted` compare a new run with them: `run BUILD --against KEPT --out NEW` checks the kept ones before it starts anything. Only a changed harness file needs one new recording.
- **`native_hosted` in Debug only.** Its traces are byte for byte the same in both configurations. Run Release once before a release: only the optimizer can make a difference.
- `fault_init_*` of `native_dx12` only after a change to setup code: they create 60 of its 162 windows.
- Private desktops never show anything. Visible checks need the user’s agreement and someone to inspect the result.

## Drawing mode regressions

Select by `render_mode`, not by the word “hosted” in an older test name. Each row covers DX11 and DX12. See the [commands](../tests/README.md#drawing-modes) and [batch rules](#tests-that-touch-the-desktop).

| Mode | Executable | `--case` | Target and presentation |
|---|---|---|---|
| `standalone` | `owned_pixels` | `pixels_standalone` (opaque), `pixels_transparent` (premultiplied) | FlashGUI owns window, swapchain and presentation. |
| `caller_window` | `owned_pixels` | `pixels_hosted` (opaque), `pixels_composition` (premultiplied) | Caller supplies the HWND; FlashGUI owns the swapchain and presents. |
| `external` | `flashgui_tests` | `gpu_mode_parity` | Caller owns the swapchain and presents after readback. |
| `hosted` | `flashgui_tests` | `hosted_mode_dx11`, `hosted_mode_dx12` | Host supplies an offscreen target and context or command list. No presentation. |

[The shared scene](../tests/pixel_scene.h) draws the same 96 × 64 pixels twice, including indexed paths and a rotated image tile. The first frame uses immediate calls at scale 1. The mixed frame at scale 2 records a transformed path and an offset `c_draw_batch` on layer 2 before immediate draws on layer 1, which must appear underneath. Both frames must match expected translucent overlaps, whole images, nested clips, shape spans and Verdana glyph coverage, then match one another byte for byte. Only `gpu_mode_parity` also compares **both mode frames across APIs**. The owned cases check clear margins after resize; their separate cross-API comparison uses the original scene.

Hosted DX12 starts fresh for each path: ordinary recording (`hosted_pass::none`) and a native render pass (`hosted_pass::native`, uploads recorded before the pass). Each expects three uploads on the first frame (two images and the font atlas), zero on the second. This is not the batch-first upload test, an image atlas filtering test or a [UI pixel test](#ui-cases). WARP readback does not verify graphics-card behavior, compositor output or performance.

Three additional `flashgui_tests` cases check hosted indexed replay:

- `hosted_indexed_dx11` checks host state restoration, including input layout, topology, vertex and index buffers. Forcing the second `Map` (packed geometry) to return `E_OUTOFMEMORY` leaves host pixels and state unchanged. Retry draws both paths and the intervening quad.
- `hosted_indexed_dx12` checks host rebinding, not state restoration. With `none` and `native`, both the host and the next FlashGUI frame draw beyond the previous scissor.
- `hosted_indexed_limit_dx12` caps the context at 2 MiB. A packed upload of 1 MiB + 8 bytes cannot grow the buffer: neither the quad nor the indexed path draws. Removing one tile brings the retry to 1 MiB − 48 bytes; both draw without growth.

**2026-12-29 · Debug x64 WARP:** All seven selectors passed without skips on each of two builds: `8beae51` plus the five test fixture changes, and the same tree plus the unpublished three-file DX12 repair. Each build covered 16 owned swapchain lifetimes and 152 readbacks across the four `owned_pixels` cases, including the original scenes. Owned DX11 ran without its D3D debug layer. The seven case logs matched byte for byte between builds, but contain no pixel hashes. Exact pixel comparisons were within each test, not between builds.

A separate CPU control matched 14 draws after accounting for the reordered non-overlapping draws, checked both backgrounds and rejected two source mutations and 13 frame mutations. These controls did not run shaders. The matrix did not test Release or inject failures; it closes no roadmap phase and does not establish repair readiness.

## Regression cases and acceptance gates

Keep deterministic regressions in [`tests/`](../tests/README.md) as coverage is added. For each bug show the failure without the fix and success with it, preserving the triggering inputs. Do not weaken valid assertions or delete cases to turn a run green. Unit tests can isolate math or state transitions; also run the public entry point with real messages, resources, submission and cleanup. Label mocks and the paths they bypass. [Roadmap P01](roadmap.md) calls for individually runnable cases with nonzero failure exits, explicit skips and negative controls. For example, under one scissor the texture sequence `0, A, 0, B, A` must give three runs of lengths `3, 1, 1` in that order. A regression test must fail if the last two runs merge or swap.

- **CPU geometry and commands:** intersect nested, empty, touching and disjoint clips; pop back to the parent and reset next frame. Check negative sizes, mirrored images, degenerate triangles, zero/negative strokes, fractional widths, odd/even line centers, rotations and edges off target. Check transforms, fractional positioning, snapping and DPI against [rendering contracts](rendering_contracts.md) wherever supported. Assert command ranges and order across scissor and texture changes. An untextured instance can share a textured run; do not reorder overlapping translucent draws to batch them.
- **Initialization and frames:** exercise invalid HWNDs, null external inputs, unsupported configurations, partial failure followed by valid retry, same-backend reinitialization without rebinding, other-backend rejection and clean shutdown/restart. Abandon explicitly and by starting the next frame after a missing `end_frame()`. Abandoned work must not appear. Check for lingering input edges, stuck allocators and retained back buffers; verify subsequent draw, resize and shutdown. Test a destroyed host window separately from a living minimized or zero-size one and from device loss.
- **Images, fonts and handles:** exercise null/empty and corrupt data, raw RGBA, file and memory uploads, alpha/tint filtering, mid-frame unload, destruction on abandonment, replacement, shared-slot exhaustion and retry after a real free. Test invalid, dead, foreign and recycled handles separately; stale handles must be rejected ([P03 selectors](#p03-selectors)). Check queued work retains its original resource through final GPU use.
- **Typography:** compare measurement with drawing for empty/multiline text, tabs, accents, descenders, missing glyphs, malformed UTF-8 and changing sizes/DPI. Verify cache hits, unavailable families, oversized atlases, transient texture exhaustion versus permanent failure, and unload/reload. As dynamic atlas updates and shaping arrive, test growth during in-flight draws, fallback faces, combining sequences, ligatures, international scripts and wrapping. Today's fixed atlas is not proof of those features.
- **Input:** cover edges between frames, held and released states, one long press versus a click, raw deltas, fractional wheel accumulation, surrogate pairs split across frames, focus loss with a pending character, source switching, input blocking expiry and capture teardown. Distinguish Unicode and ANSI windows and message pumps. Check published state on the render thread.
- **Optional widgets** (what exists: [UI cases](#ui-cases)): replay pointer and keyboard sequences across stable IDs, overlapping controls, disappearing/disabled captured widgets, Tab and reverse traversal, popups, outside clicks, Escape, focus loss and nested clipping. Check visible focus, scale changes, reduced motion and return to a usable state against the [design system](design_system.md).
- **Stress:** cross instance-buffer growth boundaries, alternate textures and scissors, vary buffer count, repeat uploads, resize/minimize cycles and shutdown with work pending. Check first and last draws, ordering, diagnostics, bounded resource use and recovery, not just survival.

## P03 selectors

For P03-003.b, run the [CPU resize controls](../tests/resize_behavior/README.md) separately from the runner. The checkout baseline expects exit 1, not a passing regression run.

Identity and context binding.

Run from the repository root after a locked build of `flashgui_tests` ([tests README](../tests/README.md)), one selector per call: `x64\Debug\flashgui_tests.exe --case <name>` (Release likewise), or several with `--batch FILE` ([rules](#tests-that-touch-the-desktop)). `--list` shows what is registered. Accepted results for this slice are in [resource lifetime](resource_lifetime.md#p03-lifetime-freeze). Owner identities are covered separately by `python -B tests/resource_owners.py` from x64 Native Tools (CPU only, no renderer or GPU). DX12 upload `Close`/`Reset` recording failures (P03-003.a) have private WARP controls: [tests/native_upload/README.md](../tests/native_upload/README.md).

| Selector | Scope |
| --- | --- |
| `resource_validation`, `resource_capacity` (`renderer_tests.cpp`) | CPU, scripted backend: stale, foreign, wrong-kind and empty handles, shared exhaustion, retry after free. |
| `resource_generations` (`context_tests.cpp`) | CPU table: generations, owner epochs, near-wrap through the production increment helper. |
| `context_pair_dx11`, `context_default_dx11`, `context_mixed_dx12`, `context_resources_dx11`, `context_external_dx11`, `context_external_dx12` | Two live contexts, interleaved input/resize/stats, both teardown orders, sibling survival after failed init or close, default manual reset and reinitialization, invalid capacity, external host. Workers opt into the DX12 debug layer before their first device; the library does not (P03-002.a). |
| `legacy_consumer` | Old and new overloads link; zero and wrong-kind/integer rejection controls. |
| `gpu_recycled_image_dx11`, `gpu_recycled_image_dx12` (`lifecycle_tests.cpp`) | Real WARP devices: after unload and slot reuse, a stale image handle must draw nothing. **Pre-P03 both failed**: `changed pixels=64 channels=192 max_error=255` (96x64), assertion `changed == 0` (`_scratch/qa-p03/red/dx11.log`, `dx12.log`, ignored scratch). |
| `gpu_image_lifetime_dx11`, `gpu_image_lifetime_dx12` | Old pixels survive within the recorded frame; later use is rejected. |
| `frame_outcomes` (`frame_outcome_tests.cpp`) | **Model only (P03-001.a):** a synthetic state-table oracle for ready, skipped, abandoned, submitted, completion unknown, reclaimable and lost transitions, with rejected edges. It exercises no backend or runtime code, so it supports no claim about native failure handling. |

Existing evidence stays valid: the `core-p08-guard` anchor and `font_initialization.py` (7 cases) are P08-001 regressions and must still pass with the P03 `c_fonts` signatures. No overhead or performance conclusion follows from these selectors.

<a id="ui-cases"></a>

## UI cases

353 cases, `ui_*` (334 without a window or device), all in [tests/README.md](../tests/README.md#ui-selectors). Most push real `c_input` events into a real `c_renderer` and `c_ui_context` on a recording
CPU backend and check results and recorded draws. This includes the 13 `ui_table_*` and six `ui_plot_*` cases; they do not verify native rendering. 19 (`ui_pixels_*`, `ui_look_*`) draw through hosted contexts on WARP and read pixels. They open no visible window and need no
graphics card. `ui_pixels_tools_{dx11,dx12}` passed on WARP in Debug and Release (2026-12-29): default and light themes at 100 and 150 %, with variable-height rows, plot hover, notice dismissal and a combined control row. This checks each backend against scene expectations, not whole-frame cross-API identity.
`tests/header_checks.py` also compiles the program of the [README](../README.md#quick-start), between its
`code:readme` comments; run it after a change to that program or to a call it uses. For a change in `flashgui/ui*` run all of them, and `tests/header_checks.py`, which also proves that a program without the UI links none of it, compiles the examples of the [UI guide](ui.md) and fails if its text differs from them.

**They do not replace a look at a real window** with a real mouse at 100 and 150 %. One trial by hand is [recorded](handoff.md#ui-port), without the display scale.

<a id="desktop-tests"></a>**Only when whoever uses the PC agrees:** everything that creates a window, a private desktop, a swapchain or a graphics device, WARP included, because tests that
create many windows or devices can disturb the desktop compositor. Each run needs that agreement and is watched. Then: one process at a time, only the needed
cases, no loops, stop at the first `Present` or device error.

On the tree with the UI (2026-12-23) the cases without window or device pass (Release skips one), and 70 with a window or device ran once through the
[batch](#tests-that-touch-the-desktop), on WARP and in Debug only: 47 with hidden windows and no device (`input_*`, `descriptor_*`, `dpi_*`, `lifecycle_*` and others) and
23 with a device (some of `gpu_*`, `context_*`, `hosted_*`, `rounded_*`, `shape_*` and `frame_stats_*`, and `ui_pixels_dx11`, `ui_look_dx11`). `ui_demo` was
[tried by hand](handoff.md#ui-port). **These have not run, or only in part:**

| Cases | Known |
| --- | --- |
| `ui_pixels_*`, `ui_look_*` and `win32_mouse_capture` | `ui_pixels_dx11` and `ui_look_dx11` passed before the 2026-12-24 color changes. See the Tools results above for newer coverage; full UI parity remains open |
| The other cases of `flashgui_tests` with a window or device: `gpu_*`, `context_*`, `hosted_*`, `combined_*`, `rounded_*`, `shape_*` and others | No core source changed when the UI was added. The cases for input, window, context, renderer, text and hosted passed on the same core without the UI on that day. **Those runs were not WARP only:** they were normal builds, and where the library makes its own device (`context_*`, `frame_stats_owned_*`, `input_event_close_dx12`, `window_cursor_dx12` and others, about 40 cases) it took the graphics card |
| `native_standalone`, `native_dx12`, `native_hosted` | As above |
| `exe_demo`, `hosted_demo` with this library | Built only |
| `window_live_*` (10 cases: setters, close request, message hook, sent messages, fullscreen, pacing, refusals, child, fixed and borrowed windows) | Ten passed on 2026-12-24, hidden, after a wrong expectation in `window_live_messages` had been corrected. Real windows on the private desktop, but **no device**: their backend only records. The pure rules (`window_*`) and the pacing (`pace_*`) ran without a window |
| `window_chain_*` (7 cases: frames, a new size and closing on both APIs, plain and transparent; on DX12 also a transparent window destroyed in an open frame, a shutdown without proof, a lost device) | Seven passed on 2026-12-24, Debug. Not run on a graphics card or in Release. Hidden windows with a swapchain on WARP, 8 in all |
| `window_show_*` (8 cases) | Seven passed on WARP on 2026-12-28, on `9191dd8` before the Notes redesign. `window_show_full_dx12` and graphics-card steps 9–10 remain open ([scope](handoff.md#december-28-integration)). **They open on the desktop of the user**, so they need `FGUI_SHOW=1` and one name each, see [tests/README.md](../tests/README.md#shown-cases) |

**A case that creates a window of the library turns the pacing off** ([unpaced.h](../tests/unpaced.h)), unless it is about pacing: on a private desktop every window counts as covered and
would make 10 frames per second.

## Pixel parity and GPU diagnostics

Test empty and partial frames separately. The demo paints a full background, hiding untouched-pixel behavior. The P03-002.b contract is a transparent black clear of every owned target, empty frames included, never an external swapchain. Test unbacked sparse scenes and empty frames on both standalone APIs, before and after resize; the old standalone DX12 behavior is undefined and exists only as historical fixture evidence.

For parity, render a fixed scene through both backends into matching targets. Fix time, assets, fonts, scale, input and clear color. Remove or narrowly mask dynamic FPS/cursor fields; compare equal client regions, not window chrome. For alpha-sensitive cases use test-only readback at the same completed frame, accounting for pitch, RGBA/BGRA, alpha and color space. Compare with an independent expected result as well as the other backend. Agree tolerances **before** the run; require exact values for deterministic interiors and document any justified edge tolerance. Assert dimensions and the difference budget, report differing pixel/channel counts and maximum error, and inspect the diff image. Matching bugs can pass a two-way comparison.

Check available Windows Graphics Tools and capture debugger output and relevant D3D/DXGI info queues through teardown. In `_DEBUG` the library **tries** the DX12 debug layer before creating its own device; DXGI debug factory creation can fall back. Use an isolated fixture: enabling the DX12 layer after another device already exists risks device removal. External DX12 instrumentation belongs to the host **before** device creation. Owned DX11 requests BGRA support, not the debug flag; use a suitable test host with `D3D11_CREATE_DEVICE_DEBUG` for layer coverage. Record unavailable layers as untested, not clean.

Check for unexpected warnings/errors, live objects, device-removal reasons and hangs. On DX12 check PRESENT/render-target transitions, allocator and upload reuse against completed fences, descriptor validity and abandoned lists. On DX11 check deferred command discard, restoration of host bindings including displaced views, query completion and back-buffer release. Test failed uploads, command-list close/reset, resize, submission and device loss in controlled fixtures. Force failure after execution but before a successful fence signal and verify uncertain work cannot be recycled. A failed wait or signal is not proof of completion. See [resource lifetime](resource_lifetime.md). Keep debug-layer and readback overhead out of timed runs.

## Local scratch evidence and traps

If present, `_scratch\harness\build_all.bat` expects a fresh `x64\Debug\flashgui.lib` and local VS tool paths. From the root, build that library first, then run the build script and only after success run `_scratch\harness\run_all.bat` in a separate shell. The scripts change directories. Inspect individual `logs\<name>.txt` under the harness and the failure-count exit status. Do not run a leftover executable after a failed or partial build. Preserve earlier logs separately before repeating.

- The D3D12 probes link the Debug library. Input probes compile `window.cpp`, `input.cpp` and `win32_input.cpp` directly with a test window procedure; they do not test the full renderer. The runner checks completion markers, failures, diagnostic lines and some expected output, not every printed measurement. Older scratch copies can target obsolete APIs.
- The historical 2026-12-01 result was **16/17 passed, one failure**. `rv5_jp` had two DBCS assertions fail with process ACP 932 and a non-Japanese keyboard layout. The probe encodes U+3042 using `CP_ACP`; [the provider](../flashgui/win32_input.cpp) decodes ANSI `WM_CHAR` using the window thread's layout code page, falling back to ACP. The explicit `00000411` variants are useful controls, not a waiver. Investigate both paths, record the actual layout at delivery, bytes, code pages and decoded text, and distinguish skipped checks. This is not a current green run.
- `_scratch/review_dx11_backend/review.cpp` and `_scratch/review_dx11_fix2/review.cpp` check readback size but **print** differing channel bytes and `maxerr` without asserting a parity threshold. A zero exit is not a parity pass. They exercise internal paths, not a substitute for application tests.

## Captures and MCP analysis

Frame captures (PIX, RenderDoc) and clangd or `cpp` queries inspect state; they are not regression gates, parity proofs or benchmarks. Workflows, verified results and gaps are in [mcp](mcp.md). Reopen a RenderDoc capture fresh before pixel queries, and keep capture runs out of timing.

## Performance and reporting

Use equivalent hardware, build, workloads and presentation settings; separate cold creation from warmed frames. Measure CPU/GPU frame times, distributions, waits, allocations, memory and submission counters as applicable; use asynchronous GPU timing. `get_fps()` counts frame starts, not completed presents or vsync compliance. Follow the [performance protocol](performance.md); reproducible permanent workloads live in [`benchmarks/`](../benchmarks/README.md); its first observations are diagnostic only ([performance](performance.md#p01-benchmark-observations-diagnosis-only)).

Record revision and local changes, commands, configurations, observed versus expected results, evidence location, failures and untested cases. Resolve conflicting measurements before drawing conclusions. Never report a compile as a run or invent screenshots, tests or timings. Carry unresolved regressions and missing coverage into the [roadmap](roadmap.md).
