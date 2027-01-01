# Library-owned swapchain pixels (P01-003)

`owned_pixels` is a separate x64 regression executable, **not** a library feature. It exercises both public initializers in each [owned mode](../owned_tests.md). The existing [external tests](../gpu_tests.md) use application-owned WARP devices and swapchains; they share [pixel_scene.h](../pixel_scene.h), not the instrumented backend objects.

Each of the four mode cases covers DX11 and DX12. `pixels_standalone` and `pixels_transparent` use `render_mode::standalone`; `pixels_hosted` and `pixels_composition` use `render_mode::caller_window`. In each pair the first window is opaque, the second uses premultiplied alpha. For `render_mode::hosted` without a swapchain see the [drawing mode matrix](../../docs/testing.md#drawing-mode-regressions).

## Build and run

Use the [build prerequisites](../../docs/build.md), Windows, a desktop-capable test session, Verdana, DirectComposition and adapters supporting both backends. From the repository root in `cmd.exe`, with tool-level `lock: "msbuild"` for every MSBuild invocation. Select only an approved `--case` under the [batch rules](../README.md#desktop):

```bat
MSBuild.exe tests\owned_pixels\owned_pixels.vcxproj /t:Build /p:Configuration=Debug /p:Platform=x64 /p:SolutionDir=%CD%\
x64\Debug\owned_pixels.exe --list
x64\Debug\owned_pixels.exe --case pixels_import_dx11
x64\Debug\owned_pixels.exe --case pixels_standalone
x64\Debug\owned_pixels.exe --case pixels_transparent
x64\Debug\owned_pixels.exe --case pixels_hosted
x64\Debug\owned_pixels.exe --case pixels_composition
```

For the existing local install only, add `/p:VcpkgManifestInstall=false /p:ForceImportAfterCppProps=%CD%\_scratch\vcpkg_include.props`. For Release substitute `Release` throughout. Each `--case` is a batch of one. They draw on WARP; the [graphics card](../README.md#graphics-card) needs `FGUI_HARDWARE=1`. Check each [runner result](../README.md#run). The [batch launcher](../desktop_batch.h) runs each case in a non-input desktop child without switching desktops. Initialization, asset, pixel, diagnostic and timeout failures fail (1). The parent defaults to 65 s per child, checks the runner result against its exit status and rejects missing results. An isolated pass also requires no `[flashgui]` errors and at most 8 KiB of output besides the isolation marker. No desktop capture or input simulation.

### Build isolation

The project privately compiles [dx11_backend.cpp](../../flashgui/dx11_backend.cpp), [dx12_backend.cpp](../../flashgui/dx12_backend.cpp) and [dx12_custody.cpp](../../flashgui/dx12_custody.cpp) with `FLASHGUI_TEST_OWNED_PIXELS`, `/std:c++latest`, `/W3`, `_LIB` and no PCH. The [fixture](owned_pixels.cpp), [readback](readback.cpp) and [runner](../runner.cpp) use `/std:c++17 /W4`. All use `/MTd` in Debug or `/MT` in Release. Keep the library reference as an archive, not a list of objects or `/WHOLEARCHIVE`: the three explicit objects satisfy those definitions, so the linker extracts only the other needed objects from `flashgui.lib`. In `tests\owned_pixels\x64\<configuration>\owned_pixels.map`, check that both backend `end_frame` symbols come from local `dx11_backend.obj` and `dx12_backend.obj`, not `flashgui:dx*_backend.obj`, and that `flashgui:renderer.obj` is present.

**Drift checks** after any backend edit: rebuild `flashgui` and `owned_pixels` together, rerun the map check above, and confirm the readback symbol names are absent from the normal `flashgui.lib` and its consumers. The private objects compile the same backend sources, so only the guarded block differs; a change to submission or the frame signal order must be re-inspected there.

Never define the test macro on the library or a consumer. Each backend has one guarded declaration and one guarded call, after submission (and the DX12 frame signal), before the owned `Present` timer. External targets return before this point. No header, object layout or entry-point changes. Normal builds have no readback dependency, branch, wait or callback.

## Scope and oracle

`pixels_import_dx11` alone uses one standalone DX11 window and one submitted frame. Import the resolved texture before a 4x MSAA clear and resolve. Reject null, multisampled, sRGB and mid-frame imports. Drop caller references, record an 8 × 4 image, unload it before submission and require its exact premultiplied pixels over transparent black, then check stale-handle rejection after replacement. The readback serializes work; this is not an in-flight retirement test.

For the four mode cases, each worker runs DX11 twice, then DX12 twice, requesting two then three buffers per API with vsync off. No live DX12 device is deliberately carried across initialization. The standalone initializer shows its own window on the private desktop. Caller-window cases reuse one hidden, nonactivating popup (`WS_EX_NOREDIRECTIONBITMAP` for composition); each API starts at 128 × 81. The test verifies the caller still owns a hidden HWND after shutdown. It checks actual buffer and swapchain dimensions against both the client and FlashGUI dimensions, requested count, single sampling, format and alpha mode. Composition requires premultiplied alpha. Normalize pitched rows to RGBA8 UNORM; DX11 composition is BGRA8, the rest RGBA8.

- DX11 copies buffer 0 to a staging texture on the immediate context, flushes, then polls [read mapping](https://learn.microsoft.com/windows/win32/api/d3d11/nf-d3d11-id3d11devicecontext-map) with `DO_NOT_WAIT`. Only `S_OK` permits CPU access.
- DX12 copies the **current** buffer via a separate direct list on the supplied creating queue, transitioning `PRESENT → COPY_SOURCE → PRESENT`. Use `GetCopyableFootprints` and a [readback buffer](https://learn.microsoft.com/windows/win32/direct3d12/readback-data-using-heaps) in `COPY_DEST`. A new zero-initialized fence must signal and complete value 1 on that queue before mapping. Signal failure, removal, `UINT64_MAX` or timeout terminates only the worker without unwinding in-flight resources. Both APIs bound readback polling to 10 s and release local back-buffer references before returning.
- Submit a full black-backed scene once per requested buffer, abandon explicitly and by omitting `end_frame`, then end an empty frame. Neither abandonment may produce a sample. Next check partial rendering, real resize (331 × 193 then 419 × 237 on the second lifetime), partial rendering at the new size, the immediate and mixed frames, minimize, restore and a full scene. Caller windows are rehidden immediately after both show commands. No sample while iconic or on the standalone resize-latch frame. Expect exactly one sample per normal submission: eight then nine per API for caller windows; both standalone cases add two black-backed partial samples (before and after resize), so ten then eleven. The original scene has a changing bottom-right marker. The [mode pair](../../docs/testing.md#drawing-mode-regressions) instead requires transparent black everywhere outside its 96 × 64 region.
- The top-left 96 × 64 region uses the same `0,A,0,B,A` transparent overlaps, raw images, nested and restored clips and Verdana 24 px `H` as the external tests. Require **exact** six stripe colors, clip boundaries and background. Alpha 85/255 retains 2/3 of the destination and contributes 72 on the selected channel. Over transparent black a double overlap has alpha `round(85 + 85 × 2/3) = 142`; over opaque black alpha stays 255. Require at least 16 solid, one fractional and 600 blank glyph-region pixels, equal grayscale channels, and alpha equal to coverage on clear or 255 on opaque black. This allows font-version variation without a fixed glyph bitmap. For the original scene the **entire** region including glyphs must also equal the first DX11 result for that background within the case: zero differing pixels/channels, maximum error 0. This is not a tolerance for arbitrary scenes.
- Require transparent black for every untouched pixel in all modes on both APIs, including empty frames (P03-002.b). Standalone keeps the two black-backed partials and adds unbacked partials before and after resize; each background's first DX11 result passes `check_scene` before becoming the reference, then whole-target comparisons use it. The owned DX12 clear is integrated (accepted P03-002.b); the old exemption (no standalone clear, black-backed region, undefined margins) survives only in the historical evidence below. Full scenes check the complete target.
- Check available DX12 device and DXGI queues after renderer teardown for warnings or worse and discarded messages. Owned DX11 does not request the debug layer. Queue availability is not proof of factory debugging. Submitted frames require issued work and `Present` returning `S_OK` or `DXGI_STATUS_OCCLUDED`; skipped frames require neither issue nor presentation attempt. A DX12 frame signal failure ends the worker immediately. No compositor output, visible presentation or rotation, live-object check, forced device loss, multi-frame concurrency, timing or comparison against a different adapter is established. Readback serializes the work; do not use this target for benchmarks.

## Negative controls

These are historical procedures, not part of the mode commands. Follow the [current restrictions](../../docs/testing.md#tests-that-touch-the-desktop) on modified fixtures. Use fresh scratch copies only and the matching built project objects. Example, x64 Visual Studio developer prompt from the root, Release:

```bat
mkdir _scratch\p01-owned-pixels\control
copy tests\owned_pixels\owned_pixels.cpp _scratch\p01-owned-pixels\control\owned_pixels.cpp
copy tests\owned_pixels\readback.cpp _scratch\p01-owned-pixels\control\readback.cpp
copy tests\pixel_scene.h _scratch\p01-owned-pixels\pixel_scene.h
```

Apply **one** change below per clean copy, then build and run (expect exit 1):

```bat
set work=_scratch\p01-owned-pixels\control
set obj=tests\owned_pixels\x64\Release
cl /std:c++17 /permissive- /EHsc /W4 /WX /sdl /utf-8 /MT /O2 /DNDEBUG /DNOMINMAX /DUNICODE /D_UNICODE /Iflashgui\include /Itests /Itests\owned_pixels /Fo%work%\ /Fe%work%\control.exe %work%\owned_pixels.cpp %work%\readback.cpp %obj%\runner.obj %obj%\case_needs.obj %obj%\dx11_backend.obj %obj%\dx12_backend.obj %obj%\dx12_custody.obj /link /LTCG x64\Release\flashgui.lib /LIBPATH:vcpkg_installed\x64-windows-static\lib DirectX-Guids.lib d3d11.lib d3d12.lib dxgi.lib dxguid.lib dcomp.lib d3dcompiler.lib dwrite.lib user32.lib gdi32.lib
%work%\control.exe --case pixels_composition
```

For Debug use `/MTd /Od /D_DEBUG`, `/OPT:NOICF /OPT:NOREF`, Debug objects and library, and the dependency `debug\lib` directory. For the first two controls, repeat with the worker's API loop restricted to `gpu_api::dx12` to reach DX12 independently of the DX11 failure.

1. In the scratch header change `{ 72, 0, 0, 85 }` to `{ 73, 0, 0, 85 }`: first disagreement `(0,0)`, 128 changed pixels/channels, maximum error 1.
2. In `abandon` call `end_frame()` instead of `abandon_frame()`: fail the immediate unchanged-sample assertion.
3. On entry to the DX12 caller-window branch of the API loop, flip `reference.m_black.back()[3] ^= 1;`: parity fails at `(95,63)` with one changed channel.
4. Simulate the removal sentinel **only after actual completion**: in `wait_for_copy` replace `const auto value = fence->GetCompletedValue();` with `const auto completed = fence->GetCompletedValue(); const auto value = completed == 1 ? UINT64_MAX : completed;`. Require `DX12 readback completion failed` and a missing isolated result, never a pass.

### Targeted evidence

2026-12-21, Windows 10.0.26300, NVIDIA GeForce RTX 4070 Ti (driver 32.0.16.2147), 96 DPI. Locked direct MSBuild Debug and Release x64, 0 warnings/errors. Local maps showed private backend objects only; neither normal library contained the readback symbol names. All three cases passed twice per configuration with matching logs, zero parity differences and 56 solid / 68 fractional / 900 blank glyph-region pixels. DXGI queues available; DX12 device queue available only in Debug. All four controls failed as specified in both configurations. Separate C++17 `/W4 /WX` scratch builds of the external WARP fixture passed `gpu_external_dx11`, `gpu_external_dx12` and `gpu_external_parity` after the shared scene extraction. Logs under `_scratch/p01-owned-pixels/{Debug,Release}/`. No solution-build claim here.

**P03-002.b pre-fix evidence (2026-12-21, fixture only):** a strengthened private copy of this test failed against the frozen old DX12 backend on both standalone and passed with a clear-guard candidate; a seeded-magenta control and an unconditional-clear external control also behaved as specified. Logs in `_scratch/p03-clear-proof/`. No product edit, integrated result, performance or flip-retention claim; readback before `Present` shows nothing about rotation or compositor output.

**Integrated gate (2026-12-21):** built through the solution with the other six targets and the library (7 projects), Debug and Release x64, locked, 0 warnings and errors; `owned_pixels` 3 pass, 0 skips, twice per configuration (logs in ignored `_scratch/p01-current/all-*`). Scope: exact selected pixels in all six mode-by-API combinations of the owned modes, the private variant on the hardware adapter, the external fixture on WARP; **not** arbitrary-scene parity, a tolerance policy, performance or the 46 of 480,000 full-scene capture difference noted in [mcp](../../docs/mcp.md).
