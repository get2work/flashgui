# Lifecycle and static quad regressions (P01-004)

[Cases](lifecycle_tests.cpp) use the [test runner](README.md). Run from the repository root through the [batch](README.md#desktop); the scripted cases may share a process; repeat with `Release`. Use Verdana, Windows WARP and Graphics Tools. Success is 0, failure 1, invalid selection 2, missing GPU capability/layer 3. A missing font fails the cache test.

```bat
x64\Debug\flashgui_tests.exe --case lifecycle_setup_resize
x64\Debug\flashgui_tests.exe --case lifecycle_record_submit
x64\Debug\flashgui_tests.exe --case lifecycle_unknown_completion
x64\Debug\flashgui_tests.exe --case gpu_first_indexed_dx12
x64\Debug\flashgui_tests.exe --case gpu_image_lifetime_dx11
x64\Debug\flashgui_tests.exe --case gpu_image_lifetime_dx12
x64\Debug\flashgui_tests.exe --case gpu_stress_dx11
x64\Debug\flashgui_tests.exe --case gpu_stress_dx12
```

## Scripted failures, real CPU calls

The first three cases use a message-only host, the actual [renderer](../flashgui/renderer.cpp), input frame counter, [font cache](../flashgui/fonts.cpp) and public release/recreate helpers. `c_scripted_backend` substitutes for **all** native graphics work. `submit:N` means the renderer offered N instances, not that they executed. One available slot (2) makes an early destroy immediately observable: a second load in the same frame must fail, and drawing/unloading that zero handle must add neither instances nor destroy requests.

- `lifecycle_setup_resize` (P03-003): throw during the initial width query after font setup. Check renderer unwind via exactly one shutdown and destructor, then attach a fresh renderer. Return zero extent on recreation: require false, unchanged window size, no submitted instances and deferred unload drained. Retry the same `(0,0)` request; require true and the new 48 × 24 extent in the window and recorded scissor. The test publishes its own renderer; this is **not** an exception inside `fgui::initialize`.
- `lifecycle_record_submit` (P03-001/003): refuse recording with valid dimensions, then fail close before execution. Both still receive `submit:1` then end before `destroy:2 free:2`. Explicit double abandonment sends just one abandon before destroy. A missing end drains the previous unload before the next backend begin and does not replay the list. Five CPU frames must close. This does not certify native allocator/list recovery.
- `lifecycle_unknown_completion` (P03-004/007): model execution followed by failed signal. The renderer still requests destruction after end; a subsequent abandon cannot undo execution. The **script**, not a production guarantee, retains slot 2. A real Verdana atlas upload attempt hits `full`. Failed wait must not trigger another upload on lookup. Only `completed free:2` permits the real cache to retry and reuse slot 2. Unloading the font leaves the first glyph queued and suppresses a later lookup by dead ID. Check subsequent out-of-frame image destruction too. The transient font diagnostic is expected.

`c_backend` frame, destroy and wait calls return void. These traces freeze caller behavior, not a safe response to native faults. [P03](../docs/roadmap.md) still needs native failure injection and object identities around partial construction, Close/Reset, PSO/target publication, Execute/Signal, fence/event and DX11 query results. Observe allocator, descriptor, staging and texture retention until independently confirmed completion or loss, including through resize and shutdown. In particular, [DX12 destroy](../flashgui/dx12_backend.cpp) currently ignores a false `flush_queue`; the scripted retention policy **cannot** verify or excuse that gap. See [resource lifetime](../docs/resource_lifetime.md).

## Real external devices

Use the [existing WARP fixture and diagnostic policy](gpu_tests.md), including the 60 s watchdog, pre-present RGBA8 readback, debug queues through teardown, hidden host, two flip-discard buffers and host `Present(0,0)`. All pixels and channels must be exact. This complements `gpu_abandon_*` and `gpu_external_*` (including real blocked resize); it does not run the historical interactive harness.

- `gpu_first_indexed_dx12`: one translucent quad as the first FlashGUI draw. The 48 × 48 square `[11,59) × [7,55)` must be `[72,54,0,189]` **once**, including the shared diagonal. Red 216 with alpha 1/3 contributes 72 red and 85 alpha over the host `[0,81,0,156]` scaled by 2/3. All other 3,840 pixels stay host-colored.
- `gpu_image_lifetime_*`: reject a null external chain, then initialize with valid inputs. Unload a queued red image and upload blue mid-frame. Both must survive as adjacent opaque 8 × 8 blocks. Next frame the **unrecycled** dead ID and `UINT16_MAX` leave host pixels intact; check the neighboring untextured quad and valid blue draw too. Recycled handles are a separate failure below.
- `gpu_stress_*`: resize to 600 × 500. Draw 300,000 individual 1 px quads, one per pixel, with R and G set by odd column and row respectively, B and A full. The 22,800,000-byte instance stream exceeds the initial 1 MiB DX12 frame upload heap. Draw only a bottom-right marker for two rotations through the buffers, then resize to 1 × 1 and check blue. Synchronous readback serializes the frames; this is **not** a benchmark or proof of multiple in-flight frames.

## DX12 trace and state review (P01-004.b/c)

[Backend](../flashgui/dx12_backend.cpp), [geometry](../flashgui/dx12_backend.h), legacy barriers on one DIRECT queue. The following combines source review with a separate Debug run of `gpu_first_indexed_dx12` using a logging **scratch copy** of the backend. The production-linked test checks output and diagnostics, not the exact API calls.

| Order | Calls observed in the instrumented copy | Interpretation |
| --- | --- | --- |
| 1 | `create_quad_geometry`: DEFAULT `0x0`, UPLOAD `0xac3`; VB `CopyBufferRegion` 32 B; barrier `0x400 → 0x1`; `end_upload` executes one list, fence target/observed `1/1` | DEFAULT starts COMMON; first copy promotes to COPY_DEST. Staging stays GENERIC_READ. Explicit transition to VERTEX_AND_CONSTANT_BUFFER. |
| 2 | Same initial states, IB copy 12 B, **same** `0x400 → 0x1` barrier; separate execution, fence `2/2` | Not an INDEX_BUFFER barrier. Buffer decays to COMMON on GPU completion of its execution, **even after explicit transition**. |
| 3–4 | Two more upload executions targeting 3 and 4 | White and transparent fallback textures per `initialize`. The fixture then submits its own clear before the first renderer frame. |
| Frame | Target `0 → 4`; VB 32 B stride 8, IB 12 B R16_UINT, one 76 B instance; `DrawIndexedInstanced(6,1,0,0,0)`; target `4 → 0`; frame execution index 0 | PRESENT → RENDER_TARGET → PRESENT. First IA reads promote the decayed DEFAULT buffers to vertex and index states respectively. |

[Microsoft Learn: promotion and decay](https://learn.microsoft.com/en-us/windows/win32/direct3d12/using-resource-barriers-to-synchronize-resource-states-in-direct3d-12#implicit-state-transitions) permits this separate-execution path. **No decay between lists in one `ExecuteCommandLists` call.** Before combining submissions, require the IB transition to include `INDEX_BUFFER` before first use (e.g. COPY_DEST → INDEX_BUFFER), inspect the new trace and rerun the frozen pixel and layer checks. CPU command logging does not observe implicit GPU transitions. Correct pixels and quiet queues alone cannot prove barrier placement, execution boundaries or failure handling.

## Reproduction and local evidence

2026-12-21, `5886689` plus local tests. Windows 10.0.26300, WARP Microsoft Basic Render Driver `d3d10warp.dll` 10.0.26100.9818, 96 DPI, D3D11/D3D12 layers and DXGI queue available. Targeted x64 MSVC 19.52 C++17 `/W4 /WX` no-PCH builds linked existing matching `flashgui.lib`. Eight cases above and five [external cases](gpu_tests.md) passed twice each Debug and Release (13/13, no skips; all four logs byte-identical). No hardware adapter, native failure injection, GPU-based validation, PIX capture or live-object audit. Local `_scratch/p01-lifetime/{Debug,Release}/{a,b}.log`; instrumented Debug traces `trace/indexed.log` and `trace/indexed2.log` matched.

For a targeted build use the [scratch compile command](gpu_tests.md#reproducing-negative-controls) with `tests\runner.cpp tests\gpu_fixture.cpp tests\gpu_tests.cpp tests\lifecycle_tests.cpp` as the source list and a fresh output directory. For each control change only a scratch copy in place of the final source, keep `/Itests`, rebuild and run `--case` as above. The following exited **1** in both configurations:

- Change expected first-quad red 72 to 73: 2,304 changed pixels, maximum error 1. Omit the final stress draw (`i < 299999`): one changed pixel at `(599,499)` on each API.
- Insert `render->wait_for_gpu()` before setting `fault::close`: unexpected `completed` in the trace. Omit the successful wait before `const auto font = lookup()`: the retry fails.
- **Open P03-006 defect, not a passing stale-handle test:** in `image_lifetime`, insert `const auto reused = render->load_image(blue.data(), 1, 1); FGUI_CHECK(reused);` immediately before the dead-slot frame. Both APIs returned old ID 2 for the replacement. Against a stale-rejection oracle the old ID drew replacement blue instead of leaving host content: first mismatch `(0,0)`, 64 pixels, 192 channels, max error 255. This is an isolated scratch reproduction, not a supported way to reuse handles. Discard IDs on unload. Promote to mandatory rejection coverage when generations land.

Additional Debug-only sensitivity checks used separate scratch implementation objects linked ahead of the library (private files `/std:c++latest`, test objects C++17). In a renderer copy, adding `destroy_released_textures()` immediately before `m_backend->submit` broke the CPU order trace and both deferred-image checks (64 pixels each). In a DX12 copy reducing the first draw to three indices broke 1,128 pixels, first `(11,8)`. All four exited 1. No production source or baseline assertion was changed.
