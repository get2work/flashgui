# Frame statistics regressions

Build `flashgui_tests` as in [README](README.md). Run the following exact cases from the root, check each exit code and repeat in Release. A prerequisite skip (3) is not a pass. These are correctness checks, not performance measurements.

```bat
x64\Debug\flashgui_tests.exe --case frame_stats_samples
x64\Debug\flashgui_tests.exe --case frame_stats_lifecycle
x64\Debug\flashgui_tests.exe --case frame_stats_dx11
x64\Debug\flashgui_tests.exe --case frame_stats_dx12
x64\Debug\flashgui_tests.exe --case frame_stats_owned_dx11
x64\Debug\flashgui_tests.exe --case frame_stats_owned_dx12
```

[Source](stats_tests.cpp) and [public counters](../flashgui/include/flashgui/frame_stats.h). `frame_stats_samples` calls the CPU resolver directly: invalid IDs, disjoint clocks, zero frequency, reversed ticks, overflow, conversion and a valid zero duration. `frame_stats_lifecycle` uses a real renderer with a scripted **CPU backend**. It exercises opt-in, snapshot and toggle boundaries, skipped and abandoned work, clipping, capacity and deferred release. Its wait is a sleep, not a GPU measurement. Dropped instances are those offered to backend submit but not recorded in a draw; they do not include pre-submit abandonment or prove anything about execution.

## External swapchains

[WARP fixture](gpu_tests.md) requirements and layer checks apply. The host controls `Present` and advances the buffer even when profiling is off. Require zero renderer presentation count/time. Check abandon against the clear, instance growth, exact batches, uploads and bindings, final pixels, release skips and empty submissions after resize. Growth counts are not comparable: DX11 counts its first lazy instance buffer allocation; DX12 preallocates 1 MiB per slot and counts successful growth separately for each slot.

- DX11 deliberately does not start timestamp/disjoint queries on the borrowed immediate context. Require no valid sample, zero tag/time and **one additional missing sample per profiled submission** (25 total), none for disabled, skipped or abandoned work.
- DX12 requires zero missing and the previous profiled tag for each reused slot, not simply a monotonic ID. The fixture checks one slot advance per present. On this flip chain creation and successful `ResizeBuffers` start at slot zero. Keep slot tags across resize, even when a slot temporarily disappears. These are fixture expectations, not a fixed latency guarantee.

| Renderer frame IDs | Expected DX12 GPU frame IDs (`-` = no result) |
| --- | --- |
| 1 abandoned; 2; 3 disabled; 4, 5 | `-`, `-`, no snapshot, `2`, `-` |
| 6–16; 17 disabled; 18–20 | `id - 2`, no snapshot, `16, 15, 18` |
| 21, 25, 28 between release and recreation | `-` on each skip |
| 22–24, grown to 3 | `20, 19, -` |
| 26–27, shrunk to 2 | `22, 23` |
| 29–31, regrown to 3 | `26, 27, 24` (slot two now has a different frame fence) |

## Library-owned swapchains

Use the [isolated worker](owned_tests.md#isolation-and-prerequisites) and a hidden nonactivating 96 × 64 caller HWND. No font or composition dependency. Call `initialize_dx11(hwnd, 3)` or `initialize(hwnd, 3)` and disable vsync. Check 24 profiled one-quad submissions, CPU timer bounds, drawing, first allocation, zero missing and nonzero `Present` time. Only independently identified unavailable device/factory or private desktop prerequisites can skip. Missing timestamps, loss, inconsistent status, failed initialization without such evidence and absent worker results fail.

After the sequence, `Present owned` summarizes the 24 existing `m_present_ns` timings, excluding DX11 abandon polls and the reference probe. It reports the `>=100 ms` count and `S_OK` subset, first peak with one-based frame index and status, and `[0.5, 100) ms` count over all calls under 100 ms (`0/0` means unavailable). As in the [benchmark watch](../benchmarks/README.md#outputs), this is diagnostic only; no timing threshold affects the verdict.

An inactive desktop can return `DXGI_STATUS_OCCLUDED`. That is a **timed attempt, not a successful presentation**. All 24 flags must agree with an independent same-HWND, same-API flip chain's `Present(0, DXGI_PRESENT_TEST)` after teardown. Only `S_OK` and `DXGI_STATUS_OCCLUDED` are accepted. The reference checks desktop status without queuing another frame, not the original HRESULT or visible output. A stable desktop is required. Hardware adapter local bytes are per-process DXGI diagnostics before the reference device exists, not a direct identification of the renderer device.

- DX11 polls at most one FIFO entry per profiled begin. A test-only wait after each four submissions bounds the backlog below eight. Four final begin/abandon pairs poll without adding more samples. Require every tag 1–24 exactly once, in order, strictly older than its reporting frame. A wait alone does not establish readiness.
- DX12 must report no result on frames 1–3 and `id - 3` thereafter. The final three tags remain pending at teardown. Disabling collection does not drain either backend. Shutdown does not publish pending samples or count them as missing.

## Negative controls and local evidence

Use separate scratch copies, never change the shared library. A focused x64 developer-prompt build against a matching prebuilt Release library is:

```bat
mkdir _scratch\p01-005-stats\local
cl /std:c++17 /permissive- /EHsc /W4 /WX /sdl /utf-8 /MT /O2 /DNDEBUG /DNOMINMAX /DUNICODE /D_UNICODE /Iflashgui\include /Itests /Fo_scratch\p01-005-stats\local\ /Fe_scratch\p01-005-stats\local\stats.exe tests\runner.cpp tests\gpu_fixture.cpp tests\stats_tests.cpp /link /LTCG x64\Release\flashgui.lib /LIBPATH:vcpkg_installed\x64-windows-static\lib DirectX-Guids.lib d3d11.lib d3d12.lib dxgi.lib dxguid.lib dcomp.lib d3dcompiler.lib dwrite.lib user32.lib gdi32.lib
_scratch\p01-005-stats\local\stats.exe
```

For Debug use `/MTd /Od /D_DEBUG`, `/OPT:NOICF /OPT:NOREF`, `x64\Debug\flashgui.lib` and `debug\lib` dependencies. To substitute one backend, compile its mutated copy separately with matching CRT/defines, `/std:c++latest /EHsc /permissive- /Iflashgui /Iflashgui\include /Ivcpkg_installed\x64-windows-static\include` and link its object before the library. For resolver controls call a uniquely named scratch copy of the inline helper in the CPU case only.

**2026-12-21, targeted runs** (Windows 10.0.26300.9974, RTX 4070 Ti driver 32.0.16.2147): all six passed twice each in Debug and Release; external WARP D3D and DXGI layers reported on. Private workers reported 24 attempts, zero `S_OK`, status probe `0x087a0001`, DX11 24 samples including drain, DX12 21 samples, neither missing any. Separate authorized scratch-only hidden HWND runs on the default desktop, one fresh process per API with an added `S_OK` requirement, passed with 24/24 successful Presents per API in both configurations. No desktop switching. Separate instrumented Debug worker builds logged the owned adapter directly (NVIDIA `10de:2782` on both) and checked both D3D device queues through the frame loop without warnings or worse; only the scratch DX11 copy requested `D3D11_CREATE_DEVICE_DEBUG`. This is not layer evidence for the normal owned DX11 build.

All seven Debug controls failed (exit 1) as intended: offset DX11 query IDs by one; omit external DX11 missing increments; ignore the previous DX12 tag on fence replacement (frame 31 lost 24); disable the DX12 Present timer; equate `SUCCEEDED` with `S_OK` on the occluded desktop; ignore disjoint; ignore tick reversal. The last control needs 1 GHz because the earlier 3 Hz input also fails the overflow check. Local artifacts: `_scratch/p01-005-stats/` (`Debug/`, `Release/`, `*-active2/`, `Debug-hardware-*/` and controls).

Not covered: owned pixel readback, exact GPU duration, native fault injection (including disjoint, query failures, loss and failed signals), non-coherent readback, shutdown retention, capture correlation, overhead or solution integration. See [P01-005](../docs/roadmap.md).
