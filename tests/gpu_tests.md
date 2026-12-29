# External swapchain regressions

The twelve cases in [gpu_tests.cpp](gpu_tests.cpp) use the public FlashGUI entry points with **real D3D11 and D3D12 WARP devices**, not the CPU recorder. Each host owns its hidden, non-activated 96 × 64 popup, device, flip-discard swapchain and (DX12) creating direct queue. No desktop capture, input capture or hooks. Run in a separate test process, not alongside unrelated GPU work in the same process. Use Windows with WARP, Graphics Tools and Verdana installed.

Build `flashgui_tests` as in [README](README.md), then run from the repository root in `cmd.exe`. Each command goes through the [batch](README.md#desktop), on a private desktop: `Present` may answer `DXGI_STATUS_OCCLUDED`. Choose only an approved case, check its exit code and log, and stop on any anomaly. For Release substitute `Release` in the path.

```bat
x64\Debug\flashgui_tests.exe --case gpu_abandon_dx11
x64\Debug\flashgui_tests.exe --case gpu_abandon_dx12
x64\Debug\flashgui_tests.exe --case gpu_external_dx11
x64\Debug\flashgui_tests.exe --case gpu_external_dx12
x64\Debug\flashgui_tests.exe --case gpu_external_parity
x64\Debug\flashgui_tests.exe --case gpu_mode_parity
x64\Debug\flashgui_tests.exe --case gpu_descriptors_dx11
x64\Debug\flashgui_tests.exe --case gpu_descriptors_dx12
x64\Debug\flashgui_tests.exe --case gpu_dpi_dx11
x64\Debug\flashgui_tests.exe --case gpu_dpi_dx12
x64\Debug\flashgui_tests.exe --case gpu_in_flight_dx11
x64\Debug\flashgui_tests.exe --case gpu_in_flight_dx12
```

- `gpu_abandon_*`: abandon before begin, twice, after queuing an image unload and eight times with 2,000 draws each. Check unchanged host pixels, next empty submission, input edges, frame counts and current first-free texture-slot reuse. This tests deferred destruction, **not** stale-handle safety. Omit `end_frame` both with and without host index rotation. Check that the clip and draws disappear, that subsequent submissions reach the last pixel and that resize succeeds after abandonment without an extra release helper.
- `gpu_external_*` (per API): empty then partial frame. Hold one host buffer through a deliberate resize attempt after `release_swapchain_buffers()`. Require `DXGI_ERROR_INVALID_CALL`; neither abandoned nor ended work may draw in the released interval. Retry with no retained buffer, changing from two RGBA8 to three BGRA8 buffers, and call `recreate_swapchain_buffers()`. Verify four successive 129 × 129 targets, then shut down, resize back, reinitialize and rerun the scene. The growth workload checks all 16,384 checkerboard instances, an extra blue bottom-right marker and untouched margins (16,385 × 76 bytes exceeds the initial DX12 1 MiB heap). It is not a benchmark.
- `gpu_external_parity`: independently check each API's partial scene and compare the complete pre-present RGBA arrays, **zero differing pixels or channels**. No dynamic fields or masks. Failures print the first mismatch, pixel and channel counts and maximum absolute byte error.
- `gpu_mode_parity`: check `render_mode::external` and the [immediate and mixed frames](../docs/testing.md#drawing-mode-regressions) against the host clear color and each other on each API. Then compare the complete DX11 and DX12 arrays for each frame separately, with zero differing bytes. Assets stay loaded until the pair has been checked. This is not `hosted_mode_dx11` or `hosted_mode_dx12`, which use offscreen targets.
- `gpu_descriptors_*` checks descriptor-based draws and fractional clipping; `gpu_dpi_*` checks scaled drawing against physical pixels.
- `gpu_in_flight_*`: ten consecutive submissions to three RGBA8 buffers. Each frame draws 64 opaque full-target images from one preloaded texture and places a moving white marker. Nine host presents wrap the ring three times before the final frame. No host clear, fence wait, flush, map, readback or texture churn between submissions. Check DX12 index rotation and DX11 host state on every present. Only the tenth frame is copied and waited for, before its present. Require green everywhere except `(9,63)`, then unload and tear down. This exercises slot reuse without forced host serialization; DXGI presentation and renderer waits may still throttle. It does **not** measure GPU overlap or prove a particular number of pending frames.

## Pixel contract

Except for the opaque burst, the host clears to `[0,81,0,156]`. Check dimensions and format, copy using the GPU pitch and normalize BGRA to RGBA. Compare UNORM bytes before display conversion. DX11 checks buffer 0, immediate-context VS and CS shader views aliasing the target, viewport and primitive topology. DX12 reads the current index, brackets host clear and copy with transitions from/to PRESENT and checks rotation. The renderer must not present; compare the present count before readback. The host calls `Present(0,0)` then `post_present()` on presented frames.

The partial scene draws `0,A,0,B,A` (quad, raw green image, quad, raw yellow image, green again) in 16 × 16 boxes starting every eight pixels. The translucent sources have alpha 85/255, so each retains 2/3 of destination RGBA and adds 72 to the selected color channel and 85 to alpha. Yellow is opaque. The chosen values divide exactly. Require exact bytes for each stripe, nested and restored clip regions, axis-aligned interiors, boundaries and unchanged background. In the original partial scene (not `gpu_mode_parity`), both images and the font are unloaded **before** submission.

For the white Verdana 24 px `H`, `[4,36) × [28,60)` must contain at least 16 fully white pixels, at least one intermediate coverage and at least 600 untouched pixels. Red and blue equal coverage, since their underlying values are zero. Check green and alpha against source-over from that coverage within one byte for UNORM rounding versus integer division. Font versions may differ, so this is not a bitmap golden; cross-backend equality still applies to every glyph pixel.

## Failure and diagnostics policy

A failure exits 1. A missing WARP capability or missing debug layer is an explicit skip (exit 3 absent failures), never a pass. A missing font or unexpected initialization failure fails. DX11 requests the debug flag at creation, DX12 enables its layer before the first fixture DX12 device, DXGI requests a debug factory when its queue is available. Missing layers are reported after the available rendering checks. If both devices are available, parity captures and compares both arrays **before** reporting any missing-layer skip. A mismatch or unexpected diagnostic fails even without full layer coverage. Device queues are checked after renderer teardown and before device release, DXGI after device/window teardown. Unexpected warnings, errors, corruption, discarded messages or device removal fail. The blocked resize alone must emit exactly one DXGI `ResizeBuffers_UnreleasedReferences` error (#19 here) when that queue is present. On a setup or test exception, the fixture attempts to dump both available queues independently without overriding the original failure. This is not debugger output capture, live-object reporting or GPU-based validation.

Before host readback, `gpu_mode_parity` requires issued work, `frame_present::external` and no renderer signal error. Failure stops the worker immediately; a later host fence cannot establish renderer signal success.

Host readback/fence polling has a ten-second limit. The [DX12 fixture](gpu_fixture.cpp) reserves `UINT64_MAX` for device removal and refuses to signal it. Its private fence requires `Signal` and `GetDeviceRemovedReason` to return exactly `S_OK` and completion to equal the requested value before the deadline, measured from before `Signal`. Overshoot (including the removal sentinel) or timeout fails even if the fence has reached the target.

A 60-second watchdog per fixture also covers opaque library waits. The batch defaults to 65 seconds for the whole child, including both APIs in a parity case. The watchdog or an uncertain host DX12 completion exits the test process with failure rather than releasing potentially in-flight objects. Both paths flush stdout and stderr with a case or operation label before `_Exit(1)`; there is no exception unwinding, queue dump or runner summary on a forced exit. Run cases individually for isolation.

## Reproducing negative controls

These are historical procedures, not part of the mode commands. Follow the [current restrictions](../docs/testing.md#tests-that-touch-the-desktop) on modified fixtures. Use separate scratch **copies** of [gpu_tests.cpp](gpu_tests.cpp) and the shared [pixel_scene.h](pixel_scene.h) in the same scratch directory, and fresh executables. For example, in an x64 Visual Studio developer prompt at the repository root, after building the matching Release library:

```bat
mkdir _scratch\p01-external\control
copy tests\gpu_tests.cpp _scratch\p01-external\control\wrong.cpp
copy tests\pixel_scene.h _scratch\p01-external\control\pixel_scene.h
```

In the scratch `pixel_scene.h` only, replace the first expected stripe `{ 72, 54, 0, 189 }` by `{ 73, 54, 0, 189 }`. Build and run:

```bat
cl /std:c++17 /permissive- /EHsc /W4 /WX /sdl /utf-8 /MT /O2 /DNDEBUG /DNOMINMAX /DUNICODE /D_UNICODE /Iflashgui\include /Itests /Fo_scratch\p01-external\control\ /Fe_scratch\p01-external\control\wrong.exe tests\runner.cpp tests\gpu_fixture.cpp _scratch\p01-external\control\wrong.cpp /link /LTCG x64\Release\flashgui.lib /LIBPATH:vcpkg_installed\x64-windows-static\lib DirectX-Guids.lib d3d11.lib d3d12.lib dxgi.lib dxguid.lib dcomp.lib d3dcompiler.lib dwrite.lib user32.lib gdi32.lib
_scratch\p01-external\control\wrong.exe --case gpu_external_dx11
_scratch\p01-external\control\wrong.exe --case gpu_external_dx12
```

Each must exit 1 at `(0,0)`, 128 changed pixels, maximum error 1. Separately start with an unchanged copy, reverse only the final two `draw_image` calls in `draw_scene` in the scratch header (keep their positions), rebuild and run both: expect exit 1 at `(32,0)`, 128 pixels, maximum error 85. For Debug use `/MTd /Od /D_DEBUG` instead of `/MT /O2 /DNDEBUG`, `/OPT:NOICF /OPT:NOREF` instead of `/LTCG`, `x64\Debug\flashgui.lib` and the `debug\lib` dependency directory. Do not edit production or baseline test expectations for these controls.

To exercise the missing-layer branch without uninstalling anything, use a scratch copy of [gpu_fixture.cpp](gpu_fixture.cpp) instead of the original in the command above. In that copy replace `auto hr = create(D3D11_CREATE_DEVICE_DEBUG);` with `HRESULT hr = DXGI_ERROR_SDK_COMPONENT_MISSING;`. With unmodified `gpu_tests.cpp`, `--case gpu_external_parity` must print both captures, zero difference and then skip (3). In a scratch test copy make `reference` mutable and insert `reference.m_frame.back()[3] ^= 1;` immediately after the DX11 capture. Rebuild with the same simulated missing layer. Require failure (1) at `(95,63)` with exactly one differing channel. For the burst control, move only the marker draw from `{ i, 63 }` to `{ i + 1, 63 }`; expect two changed pixels on both APIs.

## Scope and evidence

2026-12-21, local x64 targeted `cl` builds (runner, fixture, GPU and lifecycle tests), C++17 `/W4 /WX`, no PCH, linked to existing Debug and Release `flashgui.lib`. Windows 10.0.26300, Microsoft Basic Render Driver WARP (`d3d10warp.dll` 10.0.26100.9818), 96 DPI, both D3D layers and DXGI queue available. All seven plus eight lifecycle cases (five WARP, three simulated) passed twice per configuration, byte-identical logs within each pair. Parity: 0 pixels, 0 channels, maximum 0. Glyph counts: 56 solid, 68 fractional, 900 blank. The wrong stripe, reversed images, moved marker and submitting instead of abandoning 2,000 draws (1,314 pixels) each failed on both APIs in both configurations. Simulated missing DX11 debug capability returned 3 for equal arrays and 1 for one changed alpha bit. Injected D3D and DXGI application warnings printed during a wrong-stripe unwind without replacing the original pixel failure. A shortened watchdog and simulated host Signal failure both retained redirected output and exited 1. These last checks use scratch variations, not a real driver hang, missing installation or device fault. Local logs: `_scratch/p01-external/review/{Debug,Release}/main/{runa,runb}.log` and sibling `negative`, `order`, `missing`, `missingbad`, `dump`, `watch`, `wait` directories.

This covers **two external modes** of [P01](../docs/roadmap.md), not standalone or caller-HWND/library-swapchain modes. The external host owns presentation and resizing. No visible minimize/restore, standalone window messages, hardware adapter, injected device loss, submission/fence faults, timing, compositor output or six-mode parity claim. See [testing](../docs/testing.md) and [resource lifetime](../docs/resource_lifetime.md) for remaining coverage.
