# MCP integrations

Source of truth for the `cpp`, `pix` and `renderdoc` MCP servers and the tools behind them. Evidence is from a P01 session on 2026-12-21 at `5886689` plus local changes; the [cpp](#cpp-semantic-analysis) results are from a later P02-004 retest that day. A connection is not proof that the underlying tool works; each section separates what ran from what did not. MSBuild remains the only build authority ([build](build.md)). MCP output never replaces [testing](testing.md) gates.

## Status

| Server | Reported | Tools | Verified | Not available or not established |
| --- | --- | --- | --- | --- |
| `cpp` | `C++ MCP Server` 0.1.0 | 3: `get_project_details`, `search_symbols`, `analyze_symbol_context` | Handshake, tool discovery; through the gateway's patched build, the root MSBuild database as a `compdb` component, symbols and references ([cpp](#cpp-semantic-analysis)) | Portability beyond the patched gateway ([accepted limits](../tools/compdb/README.md#accepted-limits)) |
| `pix` (`pix-mcp`) | 0.1.1, `is_admin=false`; PIX 2612.15. DX12 only | 18 | CLI `pixtool` launch, capture, static export and `perform-single-playback`; MCP `pix_status`, `pix_get_screenshot`, `pix_get_event_list`, `pix_list_counters` (see [PIX](#pix-dx12-only)) | Debug-layer assertion result, PIX timing captures (administrator only, not requested), high-frequency counters. No DX11 expectation |
| `renderdoc` (`renderdoc-mcp`) | `initialize` 1.26.0; `renderdoc_get_server_status` 0.1.0 | 45 | Capture, open, pixel, history, buffer, shader and pipeline queries on one D3D12 frame; one static DX11 frame (counts, state, pixel history) | Debug-layer status, GPU timing, parity, deterministic stats-on comparison |

- Each server negotiated MCP protocol `2025-06-18`. That revision is the protocol, **not** the package or application version. RenderDoc reports three distinct versions: `initialize` `serverInfo` 1.26.0, `renderdoc_get_server_status` server version 0.1.0 and the replay application `qrenderdoc` 1.47. Cite each by name.
- The first P01 session had no direct MCP tools. A local stdio client, using the user's enabled configuration (see [configuration](#configuration-and-portable-examples)), ran scratch-only diagnostics. The client and its output are not versioned: schemas are in `_scratch/p01-mcp/discovery/{cpp,pix,renderdoc}.json`, summaries in `_scratch/p01-semantic/`, `_scratch/p01-rdc/` and `_scratch/p01-pix/`. Regenerate them rather than citing them as permanent. The PIX resume below used the direct `pix` MCP tools instead (`_scratch/core-p01-resume/pix-*.csv`, ignored).
- Run only authorized project apps (`exe_demo`). Never capture `dll_demo` or `injector_demo`.

## Tool discovery and scope

Before using a server, list its tools and read their schemas. Do not infer capability from the server name. Request bounded results: a limit, a pixel, an event ID, a region. Do not load full event lists, resource dumps or whole captures into context.

| Question | Use | Scope |
| --- | --- | --- |
| Where is a symbol defined or used | `cpp`, or the clangd LSP path below | Source structure only; not a build result |
| Does it compile or link | MSBuild with tool lock `msbuild` | The authority |
| What did the DX12 frame record (API stream, state, barriers) | `pix` static export (CLI) | Recorded stream; replay results are in the PIX section |
| What reached a pixel, draw, buffer or shader (DX12 verified; DX11 not yet) | `renderdoc` | One captured frame |
| How long did it take | Neither yet | [Capture versus benchmark](#capture-versus-benchmark), [performance](performance.md#captures-and-timing) |

Roles from [agents](agents.md): `coder` and `agent-21` (Build System Engineer) own the compilation database and clangd; `agent-8` (Graphics Architect) uses `cpp` and captures to check module boundaries and frame structure; `agent-9` (DirectX Engineer) and `agent-15` (GPU Validation Reviewer) read RenderDoc and PIX evidence; `agent-10` (Shader Engineer) reads shader, binding and pixel evidence; `agent-11` (Performance Engineer) owns timing methodology; `agent-14` (QA) owns captured-frame regression criteria; `reviewer` gates the integrated result. Core assigns writers. Reviewers and analysts stay read-only.

## cpp: semantic analysis

**Prerequisite:** a `compile_commands.json` that clangd can load. The repository does not track one. [tools/compdb/README.md](../tools/compdb/README.md) generates the ignored root file from the MSBuild tlogs (locked MSBuild; it never edits projects or sources) and describes its fail-closed checks and duplicate entries.

**Current result (2026-12-21, about 19:18–19:35):** **Accepted by Core 2026-12-21 after independent review (PASS WITH NOTES), local evidence** (P02-004, P01-007.a; [accepted limits](../tools/compdb/README.md#accepted-limits)). Through the Flashpoint gateway's patched build, `cpp_get_project_details` lists `<repository>` as a `compdb` component; pass it as `build_directory`. MCP and direct clangd 23.1.7 used the same root database (43 entries, 38 files):

| Symbol | References excluding declarations, MCP / direct | Including declarations (distinct `file:line`) | Definition |
| --- | --- | --- | --- |
| `s_draw_list` | 19 / 19, identical locations | 20, equal to source scan | `draw_list.h:66` |
| `c_renderer::draw_quad` | 81 / 81, identical locations (benchmarks, demos, tests; 33 caller entries) | 83, equal to source scan | declared `renderer.h:92`, defined `renderer.cpp:559` |
| `c_renderer` | 123 / 122 | 108 in source scan and complete index builds; 107 without the `friend` line | `renderer.h:25` |

- The source scan has comments and strings stripped. The one `c_renderer` difference is `friend class c_renderer;` at `flashgui/backend.h:111`. Clangd's background index is not deterministic for that line: three clean direct builds of the same database gave 123, 123 and 122, and each result persisted when its index was reused. It is not an MCP error; 123 is complete.
- Cross-TU: `fgui::detail::decode_image_file` resolves to its definition `image_decoder.cpp:25`, declaration `image_decoder.h:17` and references at `flashgui/renderer.cpp:873` and `tests/renderer_tests.cpp:1021`, with callers and callees.
- Server requirement, database regeneration, duplicate TUs, limits and dated history: [tools/compdb](../tools/compdb/README.md#genuine-component-discovery-versus-symbol-calls).
- **Flashpoint forwarder:** the tools are `cpp_get_project_details`, `cpp_search_symbols` and `cpp_analyze_symbol_context`. Of the separate `clangd_*` helpers, `clangd_check_file` runs clangd; on `dx12_backend.cpp` it reported 106 "errors", and all lines shown (output is truncated) were refactoring-tweak failures, not compile diagnostics. `clangd_find_symbol` is a text search, not semantic references. MSBuild remains the build authority.
- **Symbol names:** pass workspace `cpp_search_symbols` the unqualified name (`c_renderer`); `fgui::c_renderer` returned zero matches there. `cpp_analyze_symbol_context` accepts qualified names.
- Do not hand-edit `compile_commands.json` or fabricate component metadata.

**Permanent gateway setup (2026-12-21 19:45, outside this repository):** `%USERPROFILE%\mcp-gateway-v21` holds `gateway.py`, `clangd_provider.py`, `cpp_bridge.py`, `bin\mcp-cpp-server.exe` (SHA-256 prefix `e3656f28b8bbe9b0`), patched source, patch and build notes in `src\`, and a backup in `backups\20261221-193658`. It is started with the owner's desktop launcher, non-elevated (it refuses to run elevated), with 60 s startup discovery. Two launcher restarts each passed `tools\verify_gateway.py`: 74 tools (cpp 3, clangd 5, pix 18, renderdoc 45, learn 3), cpp discovery, references and cross-TU, `clangd_check_file` positive and negative controls, PIX, RenderDoc, Microsoft Learn and access checks. The disallowed-source-address check ran in-process only, not over the network. A full PC restart is not yet tested. Rollback: `tools\rollback.ps1` (needs the kept temporary folders).

**Direct clangd LSP (fallback; not the MCP).** The table below is history from the previous database (`a601b569…`) and older source; do not compare it with the counts above. It used clangd 23.1.7 over stdio, explicit root, user configuration disabled. It showed that database was usable, not that `cpp` worked.

| Item | Result |
| --- | --- |
| Database | 59,488 bytes, 27 entries, 25 unique files; SHA-256 `a601b569ade902fb02e84d2c06efea14b90fdb9f2602778b2dd139b954ad17ed`, identical before and after the session |
| Load | 25 files enqueued, index progress ended, exit 0 |
| Flags | Debug x64 `/MTd`, Unicode, `NOMINMAX`, `/X`, ten `/imsvc` roots, `d3dx12` reachable. Library and demo use `/std:c++latest` with `/FI` PCH; tests use `/std:c++17` without PCH |
| `fgui::c_renderer` | Defined `flashgui/include/flashgui/renderer.h:20`; 45 reference lines, equal to a source scan |
| `s_draw_list` | Defined `flashgui/include/flashgui/draw_list.h:66`; 15 reference lines, equal to a source scan |
| `c_draw_list` | 0 hits in LSP and source. **The class is `s_draw_list`; no `c_draw_list` exists** |
| `c_renderer::draw_quad` | Via `exe_demo/winmain.cpp:142` to `flashgui/renderer.cpp:254`; 42 reference lines, 40/40 direct calls matched |
| `c_renderer::begin_frame` | Via `exe_demo/winmain.cpp:126` to `flashgui/renderer.cpp:135`; 34 reference lines, 32/32 direct calls matched |

Reference counts are distinct `file:line` pairs including declarations and definitions. Calls were matched on `render->` or `renderer.`. Compared with the database sources and selected project headers.

**Limits and clang-only artifacts (same historical session)**

- Diagnostics on `renderer.cpp`, `dx11_backend.cpp`, `exe_demo/winmain.cpp` and `tests/renderer_tests.cpp` included one error, `too_few_args_in_macro_invoc` at `flashgui/renderer.cpp:7`, from `flashgui/images/stb_image.h:735` (`__cpuid(info,1)`; this was measured when the include lived in `renderer.cpp`, and it now appears in `image_decoder.cpp`) and clang's `cpuid.h:266`. This is a **clang-only macro conflict** that MSVC does not report. It is not a project defect, and not a clean parse or MSVC build check. Also seen: three unused-include warnings and four `pragma pack` notes.
- `tests/runner.cpp` and `tests/ansi_tests.cpp` each have two entries, one with `/DFGUI_ANSI_JP`, so each is indexed once. One indexed variant does not establish the other. Duplicate ANSI entries conflict by design; see [compdb](../tools/compdb/README.md#duplicate-tus).
- The database is regenerated after registering sources or changing configuration. A stale database yields stale references.

**Checks**

```bat
"%CLANGD_PATH%" --compile-commands-dir=%CD% --check=%CD%\flashgui\renderer.cpp
```

`CLANGD_PATH` is the clangd executable you configured.

Read the `[diagnostic_code]` lines, not the total. Separate from MSBuild: direct clangd 23.1.7 with the previous root database on `flashgui\win32_input.cpp --check` exited 3 with 13 refactoring-tweak failures and zero non-tweak `E` lines. It is not a build result. Prefer a targeted symbol query to reading whole sources; verify any `c_` or `s_` name against the headers before querying.

## PIX (DX12 only)

**Prerequisites:** PIX installed (verified 2612.15, with `pixtool`), a standalone `exe_demo` build, an **absolute** scratch output path (a relative path failed with access denied). Do not run RenderDoc against the same process.

```bat
pixtool launch %CD%\x64\Release\exe_demo.exe take-capture --open save-capture %CD%\_scratch\agent_name\test_card.wpix
```

PIX here is DX12 only; `exe_demo` defaults to DX12, and no PIX DX11 capture is expected. Working: CLI launch and capture, `export-to-cpp` (recorded API stream and initial resource data; the export itself does not replay), a saved screenshot (byte-identical through CLI and MCP `pix_get_screenshot`) and MCP `pix_status`. Other MCP tools were not established beyond the refusals below.

**Resume 2026-12-21 (direct `pix` MCP, same `test_card.wpix`, sha256 prefix `4d760b48d8caee35`, reused rather than recaptured).** Developer Mode registry value observed as 1 and `pix_status` reported 2612.15, ready, non-admin. No elevation or setting was changed by this work. This **supersedes the Developer Mode refusals below** for the items listed here; the older paragraph records the earlier run.

- CLI `perform-single-playback`: exit 0. MCP `pix_run_analysis`: exit 0, but its "Getting title warnings" line is progress text parsed as a warning. It is **not** a DX12 info-queue export and **not** a clean-debug-layer assertion; no debug-layer result exists.
- `pix_list_counters` returned 28 rows, 2 of them progress lines; `pixtool list-counters` lists 26 names. Use the CLI list as the counter inventory.
- `pix_get_event_list` succeeded without counters and with `IA*` and `*Invocations`: 41 events; global IDs 2 to 10 are the nine `DrawIndexedInstanced`, plus 5 scissor sets, 9 descriptor binds and 2 barriers. Summed across draws: 612 IA primitives, 1,836 IA vertices, 1,224 VS invocations, 668,100 PS invocations. These are counts, not timing. 612 primitives equal 306 instances × 2 triangles, which matches the static export (306); it is **not** the RenderDoc 312 (dynamic) or 313 (stats-on) frames, which are different strings and runs, not one workload.
- `pix_get_screenshot`: the recorded screenshot and the replayed global ID 10 RTV 0 are both 800 × 600 PNG with the same SHA-256 prefix `e47ef2259c9e8630`; visually the complete `FPS: 1` card.
- Before the restart below, full `--counters=*` failed with `E_PIX_MISSING_PERFORMANCE_LOGGING_PERMISSIONS`, and the PIX command wrapper refused `--dx12 --stats`, so this session had no counter durations and no fixed-content PIX capture. Both are superseded by the post-restart section.

**Post-restart (2026-12-21, Windows restart 07:31:48 local; Developer Mode 1, Performance Log Users membership true, non-admin PIX 2612.15).** Nothing was elevated or changed by this work. Two captures, both DX12, both single-frame:

- **Old:** the unprofiled `test_card.wpix` above (41 events), replayed.
- **Fixed:** a fresh deterministic Release `exe_demo` copy (`fixed.wpix`, sha256 prefix `9a5fe8797f43d250`), captured with `pixtool launch <exe> --command-line="--dx12 --stats" take-capture --frames=1 --open save-capture <absolute path>`. The `--command-line` form is what lets the arguments through; it removes the earlier `--dx12 --stats` refusal.

Results, old / fixed:

| Item | Old | Fixed |
| --- | ---: | ---: |
| Events | 41 | 44 (adds 2 `EndQuery` and `ResolveQueryData`) |
| Draws | 9 | 9 |
| IA primitives | 612 | 626 |
| IA vertices | 1,836 | 1,878 |
| VS invocations | 1,224 | 1,252 |
| PS invocations | 668,100 | 668,760 |
| Earliest draw Execution Start to last TOP + duration, ns | 10,624 | 11,936 |
| Sum of per-draw EOP deltas, ns | 10,240 | 12,288 |

- `pix_get_event_list` with `counters: *` now returns 26 counter columns including nanosecond values. Many values are 0, draws overlap, and the two span figures are different definitions, **not interchangeable**. They are neither production GPU cost nor profiler overhead, from one frame and one capture each.
- Fixed: `perform-single-playback` exit 0; `pix_run_analysis` exit 0 with the same progress-line "Getting title warnings" text, **not** a debug-message inventory or a debug-layer assertion result.
- Fixed RTV 0 at global ID 10 has the same PNG hash (`c26038e2dd5e1131`) as the recorded screenshot.
- Shader evidence (ignored scratch): all streams are 313 instances, 23,788 bytes, equal to the earlier RenderDoc stream. 19 pixels differ, explained by 15 changed glyph texels. This is **not** exact parity and gives no cause for the atlas change.
- **Timing versus overhead.** The nanosecond figures above are replayed GPU event spans from one capture each. They are not profiler overhead, not production GPU cost and do not compare statistics on versus off; the fixed capture also has extra query events. The 19 differing pixels correspond to 15 changed glyph texels; the cause is not established and the captures are not exact pixel parity. No P01-007 status changes; timing captures (administrator), high-frequency counter plugins and debug-layer assertions remain open.
- Still failing: CLI `save-high-frequency-counters --counters=*` on the old capture exited 7 with `E_PIX_GPU_PLUGINS_NOT_SUPPORTED`. PIX timing captures are administrator-only; they were not requested and no elevation was done. Capture-to-statistics frame correlation and debug-layer assertions remain open.

**Earlier run, replay unavailable (historical, before Developer Mode was on):** every replay-dependent operation failed with `PIXTOOL7 Engine request failed: E_PIX_FEATURE_REQUIRES_DEVELOPER_MODE` (the log reports Developer Mode off in local settings, group policy and WCOS). CLI exit 7: `perform-single-playback`, `run-debug-layer`, `list-counters`, `save-event-list`, `save-resource`, `save-high-frequency-counters`. MCP refused: `pix_list_counters`, `pix_get_event_list`, `pix_analyze_frame`, `pix_run_analysis`, `pix_analyze_capture`, `pix_get_screenshot` with `rtv_index`. Not obtained: replay validation, debug-layer replay, GPU event durations, counters, replayed render-target contents; timing capture also needs administrator rights. Developer Mode and administrator state were **not** changed. Machine settings are an owner decision.

**Verified from the static export** (`test_card.wpix`, one frame, unprofiled Release, 800 × 600 R8G8B8A8_UNORM):

- 9 `DrawIndexedInstanced` calls, 6 indices each, 306 instances (`306 × 76 = 23,256` bytes); 5 scissor sets, 2 barriers, no clears or copies, no texture uploads or descriptor writes in the frame.
- State matches `c_dx12_backend`: 76-byte instance layout, point and linear clamp static samplers, `ONE / INV_SRC_ALPHA` blend, no cull or depth, one root-constant set, captured shaders equal `quad_vs.cso` and `quad_ps.cso`.
- Draw order, instance counts and scissors match `exe_demo/winmain.cpp` through `s_draw_list::push`.
- Observations (not measurements): `submit` repeats the full-target scissor already set by `begin_frame`; the whole instance stream is copied each frame; the 976 × 966 logo is single-mip and sampled at 120 × 120.

**Caveats:** one frame, one back buffer. `FPS: 1` reflects launch under capture. The export is PIX's reconstruction, so object IDs, fence values and `Present(1, 0)` may be scaffolding. The exported project was not compiled. Whether the `.cso` files match the current HLSL was not checked. Replay and counter results are in the sections above (the static export itself does not replay).

## RenderDoc (DX11 and DX12)

**Prerequisites:** RenderDoc with `qrenderdoc` and `renderdoccmd`, the MCP bridge running, an absolute scratch stem. Capture by CLI; trigger with **F12** in the target window.

```bat
renderdoccmd capture -c %CD%\_scratch\agent_name\test_card %CD%\x64\Release\exe_demo.exe --dx12
```

**Diagnostics:** the first open of `test_card_frame3423.rdc` hit `bridge_handshake_timeout`; reopening through the same configured stdio MCP succeeded. The bridge handshake can be slow, so check `renderdoc_get_server_status` before concluding that the capture is bad. `closed: true` records the capture was closed after use.

**Verified on `test_card_frame3423.rdc`** (D3D12, frame 3423, Release `exe_demo --dx12`, `qrenderdoc` 1.47):

- 13 actions, 9 draws, no dispatches, copies or clears. 0 debug messages.
- 9 draws, 312 instances (`312 × 76 = 23,712` bytes; 1,872 index references; 624 triangles). Shapes: 270 glyph, 16 line, 9 quad, 7 quad outline, 3 ellipse, 3 ellipse outline, 2 triangle, 2 image. 8 texture switches, 0 pipeline switches, 3 source-clip changes (nested clips `[570,240,780,360]` and `[600,320,780,360]`).
- Pipeline: one PSO, 64-byte root constants, one SRV table, static samplers, `TriangleList`, no depth. VS and PS DXIL hashes equal the CSO HASH chunks and the `quad_*.c` arrays.
- Pixel values at 12 sampled points and per-event pixel history agree with the scene order, with scissor-clipped events marked.
- Not readable: sampler filters and blend factors (taken from source, point/linear and `ONE / INV_SRC_ALPHA`); the RTV binding reports Typeless while the resource is UNorm.

**Query-order hazard:** pixel and history results can go stale after pipeline or shader inspection. At `692,340`, the first overview read gave `[66,158,76,255]` with events `[16,20,26]`; after inspecting shader 16 a repeat gave the same color with only `[16]`, and a separate session's first pixel read after that sequence gave `[13,13,25,255]`. Use a **fresh** capture open before any event inspection, read pixels before shaders, and do not infer a renderer fault from later probes.

**Timing:** the capture-level timing query reported `EventGPUDuration` available but 0 timed events and a 0.0 ms total. That is "no samples", not "0 ms measured". Read buffers before timing (index bytes went from 12 to 0 after the timing call). No CPU timing, transfer bytes, waits, initialization uploads, first-use barriers, debug-layer status, presentation completion or DX11 parity were established.

**DX11 static result** (`_scratch/p01-rdc11/summary.json`, `card11_frame40804.rdc`, frame 40804, Release `exe_demo --dx11` launched by Core, RenderDoc 1.47; stats were not enabled):

- 14 actions, 9 draws, 1 clear, no dispatches or copies; 0 debug messages.
- 309 instances (`309 × 76 = 23,484` bytes; 1,854 index references; 618 triangles). Shapes: 267 glyph, 16 line, 9 quad, 7 quad outline, 3 ellipse, 3 ellipse outline, 2 triangle, 2 image. 8 texture switches after the first.
- One shader pair; embedded DXBC hashes match the capture. Vertex stream 76-byte stride, `TriangleList`, no depth output, 800 × 600 target.
- Selected pixel history agrees with draw order and scissor clipping. Source scissors and first instances are **inferred** from `exe_demo/winmain.cpp`, counts and the decoded stream.
- Not read: blend, filter and rasterizer values, debug-layer assurance, transfer timing. No timing was taken and none is claimed.
- Target counts differ between the DX11 (309) and DX12 (312) captures because dynamic text (FPS and mouse strings) differs per run: a glyph delta of -3, not a backend difference. The deterministic stats-on replay below supersedes this comparison; parity is still not claimed.

**Deterministic stats-on replay** (2026-12-21, `5886689` plus local changes; `_scratch/p01-fixed/summary.json`, `pixel_diff.json`, ignored scratch, regenerate rather than cite). Fresh Release `exe_demo --dx12 --stats` and `--stats --dx11`, separate processes, one RenderDoc 1.47 capture each (D3D11 frame 18046, D3D12 frame 13567). Reopened fresh before pixel queries.

- **Window title** (statistics, frame 4, both backends): 313 instances, 9 indexed calls, 23,788 bytes (`313 × 76`), texture binds 9, pipeline binds 1, dropped 0. Scissor sets: **DX12 5, DX11 4**.
- **Capture** (a different frame of each process, not the titled frame): 14 actions, 9 indexed draws of 58, 1, 2, 18, 1, 69, 26, 52 and 86 instances, 0 debug messages; DX11 has 1 clear, DX12 none. The 23,788-byte instance stream has the **same SHA-256** on both. Textures 0, 1, 2, 3, 4, 5, 3, 5, 8 by order of use: 8 switches plus the first bind. One pipeline, no switch.
- **Scissors** are source-inferred from `exe_demo/winmain.cpp`: full, panel `[570,240,780,360)`, nested `[600,320,780,360)`, full, so three changes plus the first set. DX12 `begin_frame` sets the full target once more before submit, giving 5; `m_scissor_sets` counts the initial set and every backend call. The PIX figure of 5 is the DX12 count.
- **Pixels:** ten fresh points (including both edges of each clip) equal the expected values on both backends. Full-frame RGBA8 readbacks differ in **46 of 480,000 pixels**, all on the rotated ellipse edge: 14, 23 and 19 differing R, G and B channels, each by 1, alpha exact. The DDS hashes differ. This is a small rasterization or blend difference, not full parity, and no tolerance has been agreed.
- **Still not established:** timing, transfer cost, CPU record or API-call counts, debug-layer assurance and per-frame ID correlation between a capture and statistics. PIX single playback and event-list counters work (see the PIX section); PIX timing captures need administrator rights and were not requested.

## Reading both captures

The captures are **different runs of different processes**, not one frame seen by two tools. Do not run both tools on one instance.

| | PIX `test_card.wpix` | RenderDoc `test_card_frame3423.rdc` |
| --- | --- | --- |
| Frame | First, under launch (`FPS: 1`) | Frame 3423 |
| Draws | 9 | 9 |
| Instances | 306 (23,256 bytes) | 312 (23,712 bytes) |
| Text instances, draw 1 and draw 8 | 21, 48 | 23, 52 |
| Scissor changes | 5 sets reported (DX12) | 3 source-clip changes inferred, plus the full-scissor set (4 on DX11, 5 on DX12) |

The draw split, order, shapes other than text, textures and clip rectangles match, and `exe_demo/winmain.cpp` draws the test card the same way. The 6-instance difference is exactly the glyph difference in two draws (2 + 4). It is consistent with the live strings that change per frame (FPS value and mouse coordinates; draw text counts equal non-space glyphs), **not** with a renderer difference. The captures did not record the string contents, so this is a source-based explanation and not proven. The scissor counts use different units: PIX counts `RSSetScissorRects` calls, including `begin_frame` and the redundant `submit` set; RenderDoc's figure counts source clip changes inferred from `s_draw_list::push`. Neither is a fault.

Compare draw structure and recorded state across captures. Compare pixels only from the same deterministic scene. Use fixed content, not the live demo overlay, for any future numeric comparison.

## Capture versus benchmark

Captured workloads change timing, and neither capture holds a performance result. Opt-in frame statistics exist ([public API](public_api.md#frame-statistics-flashguiframe_statsh-experimental)) but the first three captures above predate them and ran with stats off. Only the deterministic replay reads statistics from the window title, and it does not correlate frame IDs with a capture. Keep these separate:

- **Capture runs:** debug or diagnostic work with instrumentation overhead. Use for correctness and state.
- **Benchmark runs:** [`flashgui_benchmarks`](../benchmarks/README.md) with no capture attached; [P01-005 and P01-006](roadmap.md). Report CPU phases, waits and delayed GPU timestamps; do not use `get_fps()` or a capture's frame time.

**Markers: none exist** in the renderer. P01-007.d evaluation:

- DX11: annotation is possible but was not added.
- DX12: do not emit raw `BeginEvent` metadata; its format is internal SDK detail. WinPixEventRuntime would be an extra dependency.
- No new dependency and no per-primitive markers. Any future range is coarse, disabled by default and around real submitted work; no imaginary passes, since the renderer records one ordered stream.

Correlation of capture event IDs with frame IDs is reserved, not designed.

## Workflows

1. **Navigate:** query `fgui::` symbols with clangd or `cpp` ([limits](#cpp-semantic-analysis)), verify names against headers, then read only the needed range. Check the symbol's neighbors and callers before a change.
2. **Build:** MSBuild with lock `msbuild`, never MCP output.
3. **Inspect a frame:** run a fresh release `exe_demo` once, capture with one tool, close it. Open the capture fresh. Query one pixel, event or buffer at a time with limits.
4. **Report:** state revision and local changes, tool and version, command, backend, what ran, what was refused, the capture's location under `_scratch/<agent>/`, and the gap. Never commit captures or machine-specific configuration.

## Configuration and portable examples

Server configuration is user- and machine-specific and is **not** committed. The enabled entries are stdio servers; the file format depends on your MCP client:

```json
{
	"mcpServers": {
		"cpp": { "command": "mcp-cpp-server", "args": ["--root", "<repository>"], "env": { "CLANGD_PATH": "<clangd executable>" } },
		"pix": { "command": "pix-mcp" },
		"renderdoc": { "command": "renderdoc-mcp" }
	}
}
```

The `cpp` results above need the patched `mcp-cpp-server` build ([requirement](../tools/compdb/README.md#cpp-mcp-discovery)); the stock cargo 0.2.2 build does not work here. Substitute the repository root and the clangd path; the executables must be resolvable by the client. `pix-mcp` and `renderdoc-mcp` need PIX and RenderDoc installed. Use absolute scratch paths for captures and exports. No personal paths, user names or credentials belong in repository files.

## Troubleshooting

| Symptom | Check |
| --- | --- |
| `cpp`: "No valid project component found" or `components: []` | Check that the gateway launches the patched build and pass `build_directory=<repository>` with a current root database ([details](../tools/compdb/README.md#genuine-component-discovery-versus-symbol-calls)) |
| `cpp`: URI panic, or 0 matches and 0 indexed files | Seen with the unpatched cargo 0.2.2 build; check which binary runs |
| `cpp`: symbol call times out | Client 30 s limit ([MCP-F5](#gaps)); call serially with `wait_timeout` 5-10 on a database's first call |
| `cpp`: 0 matches | Not proof of absence. A component under `_scratch` has that directory as source root; use `<repository>`, or check with direct clangd or grep |
| clangd reports a macro error at `renderer.cpp:7` | Known clang-only `__cpuid` conflict, not an MSVC defect |
| Stale or missing references | Regenerate the database (locked MSBuild) |
| `E_PIX_FEATURE_REQUIRES_DEVELOPER_MODE` | Check Developer Mode; a machine change needs owner approval |
| `E_PIX_MISSING_PERFORMANCE_LOGGING_PERMISSIONS` | Seen before the restart; check Performance Log Users membership (needs a new logon or restart) and Developer Mode. Event-list counters worked afterwards |
| `E_PIX_GPU_PLUGINS_NOT_SUPPORTED` | `save-high-frequency-counters --counters=*` on the old capture; use the event list counters |
| `pix_run_analysis` "warnings" | Progress lines are parsed as warnings; not a debug-layer result |
| PIX relative-path "access denied" | Use an absolute scratch path |
| `bridge_handshake_timeout` | Reopen; check server status |
| Pixel values changed after inspecting a shader | Reopen the capture fresh and query pixels first |
| Timing returned 0 | No samples; not a measurement |

## Gaps

The `cpp` evidence (P02-004, P01-007.a) is accepted within its [limits](../tools/compdb/README.md#accepted-limits). PIX debug-layer assertion and administrator-only timing captures (not requested: P01-007.b), RenderDoc debug-layer evidence and per-frame capture-to-statistics correlation remain open. Tracked in [P01-007](roadmap.md).

Follow-ups for the third-party gateway and C++ server (outside this repository). MCP-F1 to F5 are a tooling backlog, deferred by the owner and not gating the roadmap; P02-004 stays closed:

- **MCP-F1:** namespace-qualified names return zero matches in `cpp_search_symbols`; workaround: search the unqualified name.
- **MCP-F2:** a compilation database in a subdirectory gets that directory as source root, so workspace search misses project symbols; workaround: use the repository-root database, or pass `files`.
- **MCP-F3:** `clangd_check_file` counts refactoring-tweak failures with real compiler diagnostics; workaround: read each `[diagnostic_code]` line and confirm with MSBuild.
- **MCP-F4:** concurrent gateway sessions share one backend session per provider and are not isolated; workaround: run gateway calls from one session at a time.
- **MCP-F5 (client limit and server lock):** The calling client (Enma) has a fixed 30 s request limit, read in its installed code. The server's clangd start, index wait and LSP waits can add up past that, and calls queue on one workspace lock. Raising the gateway's discovery timeout does not help. Workaround: make `cpp` calls serially and use a smaller `wait_timeout` (5-10) on the first call to a database. That the server keeps working after a client abort is inferred from code, not tested.
