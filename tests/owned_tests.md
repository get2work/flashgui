# Library-owned swapchain regressions

[owned_tests.cpp](owned_tests.cpp) covers the four library-swapchain cells in the [integration matrix](../docs/testing.md#integration-matrix). Each caller-HWND cell has two independently selectable variants. The [external tests](gpu_tests.md) cover the other two cells. **These owned tests check lifecycle, not pixels;** library-owned pixels are covered by the separate [owned_pixels](owned_pixels/README.md) target.

Build `flashgui_tests` as in [README](README.md) with the owned source included. From the repository root in `cmd.exe`, run each case twice, checking each exit code. Repeat for `Release`:

```bat
x64\Debug\flashgui_tests.exe --case gpu_standalone_dx11
x64\Debug\flashgui_tests.exe --case gpu_standalone_dx12
x64\Debug\flashgui_tests.exe --case gpu_hosted_dx11
x64\Debug\flashgui_tests.exe --case gpu_hosted_dx12
x64\Debug\flashgui_tests.exe --case gpu_composition_dx11
x64\Debug\flashgui_tests.exe --case gpu_composition_dx12
```

## Isolation and prerequisites

Use a Windows test environment with permission to create a desktop and a child process, suitable DX11/DX12 adapters, Verdana and (for the composition cases) DirectComposition. Use only the console runner, not a live application. [owned_process.h](owned_process.h) starts the same executable with one exact `--case`, no console window, `NUL` input and a diagnostics pipe. It supplies a unique desktop through `STARTUPINFO` and as the child command's first token, with the executable path supplied separately. The parent and child check the desktop name and `UOI_IO` before testing. There is **no switch to that desktop** and no fallback to the user's desktop. No input automation, desktop capture or window search.

The child owns its message queue, global input counter and process-wide graphics settings. This matters because the public input API has no full reset and Debug DX12 can enable a layer at initialization. The parent checks the worker result against its exit code, caps the worker at 60 seconds, and checks its own FlashGUI globals after success. A skip (3) requires a reported missing prerequisite, not just an exit code of 3. Recognized desktop access/heap limits, missing Verdana and independently detected unsupported graphics capabilities can skip. Unexpected initialization failures, loss, stray quit messages, diagnostic `[flashgui]` output on a nominal pass, timeouts and incomplete results fail (1).

Only the child disables stdout/stderr buffering. The last phase printed before a stall identifies what the worker was attempting, not a completed operation. On timeout the parent drains available bytes, prints up to the last 8 KiB of child output to stderr and terminates the child. Truncation is labeled and fails even a nominally successful case because earlier errors might be missing.

## Assertions and limits

- `gpu_standalone_*` uses the public count-only initializer. FlashGUI shows its own Unicode window **only on the private desktop**. The first lifetime posts `WM_CLOSE`, consumes the expected zero-status `WM_QUIT` and checks window death; the second requires teardown itself to destroy the window.
- `gpu_hosted_*` and `gpu_composition_*` supply a hidden, nonactivating 96 × 64 popup; composition adds `WS_EX_NOREDIRECTIONBITMAP` and passes `per_pixel_alpha=true`. The fixture checks window identity, style retention and survival across both resets on that same HWND. An independent [DirectComposition target](https://learn.microsoft.com/en-us/windows/win32/api/dcomp/nf-dcomp-idcompositiondevice-createtargetforhwnd) request for the same topmost layer must return `DCOMPOSITION_ERROR_WINDOW_ALREADY_COMPOSED` during composition and succeed after teardown. No visual is attached by the probe.
- Each worker initializes twice, requesting two then three buffers, and disables vsync. Same-backend initialization must preserve the binding, and a different backend must be rejected. A Unicode message pump accompanies real resize, minimize and restore. `SW_SHOWMINNOACTIVE` and `SW_SHOWNOACTIVATE` are immediately followed by `SW_HIDE` for caller windows before the frame checks. Both `IsIconic` and `window->minimized()` must agree. Check the standalone `WM_SIZE` latch versus hosted polling at 332 × 192 and 419 × 237, plus a distinct non-iconic 0 × 0 caller client retaining its cached dimensions.
- Exercise empty, partial and opaque-background frames; overlapping translucent quads and a raw 1 × 1 RGBA image; an opaque yellow quad, Verdana 24 px `H` and a last-pixel marker. Assert successful image/font creation, stable font lookup and measurement, mid-frame unload deferral, current first-free slot reuse after explicit and implicit abandonment, and device health around frame calls and the final wait. Submit the held image between abandonments and again when retiring it. After image unload draw text, then after font unload draw a quad before waiting. This separates consecutive DX11 event-query waits with real work. Ended input counts including abandoned and skipped work are 19/20 for standalone and 20/21 for hosted variants. These are **not present counts** or generation-safety checks.
- If available, inspect the DXGI info queue after teardown for warnings or worse and discarded messages. Queue availability does not establish that all factories or devices used debug layers. No D3D device queue, debugger stream, live-object check, forced device loss, GPU completion proof, hardware selection assertion or performance measurement.

### Pixels: see owned_pixels

The public owned initializers expose neither the swapchain nor a pre-`Present` callback, so these cases cannot prove submitted pixels, buffer size, clear, abandoned-draw absence or presentation success. That gap is closed for exact selected pixels by [tests/owned_pixels/README.md](owned_pixels/README.md): a test-only private backend variant copies the right buffer after drawing and before owned presentation, on hardware, for all three owned modes on both backends. It is not arbitrary-scene parity, and these cases remain lifecycle-only. Standalone DX12 lacks the DX11 clear; do not assert shared untouched pixels for sparse frames. See [P01-003](../docs/roadmap.md).

## Targeted build and negative controls

To reproduce just these six cases with a matching Release library already built, use an x64 Visual Studio developer prompt from the root. The source uses `gpu_fixture.h` for shared types, not `gpu_fixture.cpp`:

```bat
mkdir _scratch\p01-owned\control
cl /std:c++17 /permissive- /EHsc /W4 /WX /sdl /utf-8 /MT /O2 /DNDEBUG /DNOMINMAX /DUNICODE /D_UNICODE /Iflashgui\include /Itests /Fo_scratch\p01-owned\control\ /Fe_scratch\p01-owned\control\owned.exe tests\runner.cpp tests\owned_tests.cpp /link /LTCG x64\Release\flashgui.lib /LIBPATH:vcpkg_installed\x64-windows-static\lib DirectX-Guids.lib d3d11.lib d3d12.lib dxgi.lib dxguid.lib dcomp.lib d3dcompiler.lib dwrite.lib user32.lib gdi32.lib
_scratch\p01-owned\control\owned.exe
```

For Debug substitute `/MTd /Od /D_DEBUG`, `/OPT:NOICF /OPT:NOREF`, `x64\Debug\flashgui.lib` and the dependency `debug\lib` directory. For controls, use **separate scratch copies** of `owned_tests.cpp` in the compile command and fresh output directories. Remove just the two adjacent `render->abandon_frame()` calls in `abandon()`: all six should fail the first ended-frame check. In another clean copy force `composition = false;` on entry to `initialize_owned()`: each `gpu_composition_*` should fail the occupied-layer check. Do not modify the original expectations.

For a timeout control, in a scratch copy only insert `std::printf("owned timeout marker\n"); Sleep(INFINITE);` directly before `render->wait_for_gpu()`. Run `--case gpu_hosted_dx11` with an outer limit above 65 seconds. Require exit 1, the 60-second watchdog failure, `wait-for-gpu` and the marker even without an explicit child flush.

**2026-12-21 initial targeted evidence:** x64 C++17 `/W4 /WX` console builds against existing Debug and Release `flashgui.lib`; Windows 10.0.26300, 96 DPI. System inventory: NVIDIA GeForce RTX 4070 Ti, driver 32.0.16.2147; actual owned device/driver, buffer count and format are not exposed. All six passed twice per configuration with byte-identical logs within each pair, DXGI queue checked. Omitted abandon failed all six in both builds, and the plain substitution failed both Release composition cases. Separate Debug controls: unexpected `WM_QUIT` failed, a deliberate runner skip propagated 3, and a bare child exit 3 failed. Local logs in `_scratch/p01-owned/`: `Debug/` and `Release/` (`a.log`, `b.log`), `Debug-lost/`, `Release-lost/`, `Release-plain/`, `Debug-status/`. These runs do not verify solution wiring or visual output.

**Review rerun (same existing libraries):** All six cases passed twice per configuration with matching logs. Release `gpu_hosted_dx11` wall time including child startup went from 32.356 s to 0.567 and 0.506 s. Vsync was already off. A scratch timing probe localized four roughly 4 s delays per lifetime around implicit abandonment, paired image retirement, font unload and the final wait, not each frame. Interleaving draws removed these delays here; the driver cause is unproven. This changes only the fixture, not production waits or the watchdog. Logs: `_scratch/p01-owned/{Release-probe,Debug-review,Release-review}/elapsed.txt`. The real 60 s timeout printed the marker and failed (`Release-timeout/timeout-final.log`). Shortened scratch controls checked tail retention on overflow, rejection of truncated success, skip versus bare exit 3 and omitted abandonment (`proof/controls.log`).
