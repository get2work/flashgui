# FlashGUI CPU regressions

These are deterministic **CPU** regressions. The renderer cases (`draw_order`, `renderer_clips`) drive the real `c_renderer` with a **fake recording backend**: they check recorded commands, runs and scissors only. **No GPU device, shader, swapchain or presentation runs**, so they are not rendering, parity or resource-lifetime evidence. `legacy_consumer` checks a C++17 consumer compiles and links without the library PCH. Status and next steps: [handoff](../docs/handoff.md).

Other cases have their own scope and prerequisites: [gpu_tests.md](gpu_tests.md) (external-swapchain WARP cases, which do use real D3D11/D3D12 devices) and [ansi_tests.md](ansi_tests.md) (ANSI window input; also builds `ansi_jp.vcxproj`, with `/t:flashgui_tests,ansi_jp` from the root). Also see [dx11_wait_tests.md](dx11_wait_tests.md) (real-device DX11 blocking waits: `gpu_wait_host_dx11`, `gpu_wait_unload_dx11`), [lifecycle_tests.md](lifecycle_tests.md) (**scripted** failures with a fake backend, plus separate WARP lifetime cases on real devices), [stats_tests.md](stats_tests.md) (frame statistics) [owned_tests.md](owned_tests.md) (library-owned swapchain lifecycle; each case runs in a child process on a private desktop) and [owned_pixels](owned_pixels/README.md) (library-owned pixel readback through a test-only private backend variant, a separate executable). `gpu_watchdog.h` and `owned_process.h` support them; all are registered in `flashgui_tests.vcxproj`.

**Latest integrated run (2026-12-21, `5886689` plus local changes; final logs in ignored `_scratch/p01-current/all-*`):** `/t:flashgui_tests,ansi_jp,exe_demo,hosted_demo,flashgui_benchmarks,owned_pixels` with the `flashgui` library (7 projects), Debug and Release x64, locked, 0 warnings and 0 errors. Each configuration ran twice. `flashgui_tests`: 40 cases, 39 pass, 1 skip (`ansi_japanese_layout`, no loaded CP 932 layout). `ansi_jp`: 2 cases, 1 pass, 1 skip (`ansi_layout_fallback`, no loaded layout with ANSI code page zero). Both exit **3** in every run. `owned_pixels`: 3 cases, 3 pass, 0 skips, exit 0 ([README](owned_pixels/README.md)). The skips mean those layouts were not loaded in this session, not that they are uninstalled; no system setting was changed. Not covered: hosted runtime, simulated native faults, CMake, whole solution. Skips exit 3 and are not passes. Benchmarks are measurements, not tests: [benchmarks/README.md](../benchmarks/README.md); diagnostic control studies: [benchmarks/controls](../benchmarks/controls/README.md) (not acceptance).

**Later targeted checks (2026-12-21; the whole suite was not rerun, so the counts above are not updated):** `gpu_wait_host_dx11` and `gpu_wait_unload_dx11` passed twice in Debug and Release; `ansi_decode_932`, `ansi_decode_1252`, `ansi_decode_fallback` (deterministic, `flashgui/ansi_input.h`) and the original `ansi_acp_932` passed; `ansi_japanese_layout` and `ansi_layout_fallback` still skip. A separate [source-copy build check](../tools/verify_clean/README.md) built the seven projects with 0 errors/warnings and ran no tests.

**P02 checks (candidate, Core final gate pending):** [header_checks.py](header_checks.py) is a Python tool, not a registered case. From x64 Native Tools run `python -B tests/header_checks.py <absolute path to flashgui.lib>` (add `--debug` for the Debug library). It compiles each of the 13 public headers alone as C++17 in two modes, checks the 16-source and header inventories, links a standalone consumer and runs seven negative controls. The installed-package consumer and CRT-mismatch negative are in [package/README.md](package/README.md); that consumer renders nothing. Image decoding is covered through a recording backend (`image_decoder`, `image_upload`, `image_decode_failure`), so real decoding plus GPU upload is exercised only by the GPU, owned-pixel and demo runs. The counts above predate these and are not updated.

<a id="p08-001-text-guards"></a>**P08-001 text guards (accepted 2026-12-21, local evidence).** Four permanent CPU selectors in `renderer_tests.cpp`, run with the usual `--case`: `utf8_valid`, `utf8_recovery`, `utf8_overlong`, `utf8_invalid_scalars` (strict decoding, one U+FFFD per maximal invalid subpart, draw and measure agree; they use the fake recording backend). [font_initialization.py](font_initialization.py) is a Python harness, not a registered case: from x64 Native Tools run `python -B tests/font_initialization.py`. It builds a private variant of `fonts.cpp` that redirects only the `DWriteCreateFactory` and `GetSystemFontCollection` calls, then runs seven cases against the real renderer with a scripted backend (factory and collection failure, null and non-null results, cached-font guard, cleanup retry). Unchanged production code fails 0 of 7; the fixed code passes 7 of 7. It writes under ignored `_scratch/p08-init`. The counts above predate these cases and are not updated.

**P03 selectors:** `resource_validation`, `resource_capacity`, `resource_generations`, `context_*`, `gpu_recycled_image_{dx11,dx12}`, `gpu_image_lifetime_{dx11,dx12}`, `legacy_consumer` and the model-only `frame_outcomes` (plus `context_external_dx12`; [resource_owners.py](resource_owners.py) is a Python harness, not a registered case: `python -B tests/resource_owners.py` from x64 Native Tools); scope, commands and the pre-P03 failure evidence are in [docs/testing.md](../docs/testing.md#p03-selectors). The counts above predate them.

<a id="hosted-frame-selectors"></a>**Hosted frame selectors (P17 slice A, accepted on 2026-12-22):** `hosted_frames_table`, `hosted_frames_idle`, `hosted_frames_tickets`, `hosted_frames_slots`, `hosted_frames_points`, `hosted_frames_uploads`, `hosted_frames_sequences` in [hosted_frames_tests.cpp](hosted_frames_tests.cpp): CPU only, on the ticket state machine `flashgui/hosted_frames.h`. The points and uploads cases use a stand-in backend, so these cases test no hosted backend, fence proof or upload. The counts above predate them.

<a id="hosted-dx11-selectors"></a>**Hosted DX11 cases (P17, the DX11 half of slice G; hosted slices B and C accepted on 2026-12-22):** 34 `hosted_*_dx11` cases in [hosted_dx11_tests.cpp](hosted_dx11_tests.cpp) on the application side `hosted_fixture.*`: setup and its faults, lifecycle misuse, pixels against external mode, formats and samples, every captured state of [design section 8.2](../docs/hosted_rendering_design.md#82-capture-and-restore-set), hazards, swapped context states, stream output, simulated device loss. WARP with the debug layer, whose warnings fail a case; only `hosted_hardware_dx11` uses a real driver (leave it out where no hardware adapter may be used). Every case runs in a child on a private desktop and is stopped after 60 seconds. **`missing isolated result, exit N` means the child crashed**, whatever the exit code of the runner says; 4 is an abort or CRT assertion. `hosted_out_of_memory_dx11` needs the debug heap and skips in Release. `hosted_parity_dx11` compares with external pictures taken before the first hosted frame and prints `restart N` whenever new glyphs of external mode did not match each other (Windows filling its font cache); its last line has the total. Real device removal, native call rules ([DX11 call tracer](native_hosted/README.md)) and performance are not covered here. The counts above predate these cases.

<a id="hosted-dx12-selectors"></a>**Hosted DX12 cases (P17, the DX12 half of slice G; the findings of two reviews are closed; the last three were checked by the test author only):** 80 `hosted_*_dx12` cases and `combined_hosted_dx12` in [hosted_dx12_tests.cpp](hosted_dx12_tests.cpp) (setup, order of checks, recording, pixels), [hosted_dx12_lifetime_tests.cpp](hosted_dx12_lifetime_tests.cpp) (reports, uploads, custody, loss, bytes, random sequences), [hosted_dx12_recovery_tests.cpp](hosted_dx12_recovery_tests.cpp) (who collects what a dropped context left, a new device after a loss) and [hosted_dx12_limit_tests.cpp](hosted_dx12_limit_tests.cpp) (memory limits, retained bytes, status). `hosted_dx12_fixture.*` is the application and holds an independent model of [design sections 5.2 and 6.2](../docs/hosted_rendering_design.md), which it compares after every call. WARP with the debug layer, whose warnings fail a case; the four `hosted_hardware_*_dx12` cases use a graphics card.

- **Enforcement:** [hosted_dx12_watch.cpp](hosted_dx12_watch.cpp) hooks the COM tables and the import table of the test program and judges every call that returns into it outside of a `c_host_scope`. Any case fails on a forbidden call and on a release or a rewrite of memory that an unresolved frame uses. Newer device and list interfaces are followed. **A method that is not on its list fails, even if a later version of the library may call it for a good reason:** then extend `allowed` and, for a creating method, `creator` and the injected faults.
- **Skips:** only the names in `may_skip` of [hosted_dx12_cases.h](hosted_dx12_cases.h) may skip: the four `hosted_hardware_*_dx12` cases unless `FGUI_HARDWARE=1` is set, and `hosted_out_of_memory_dx12` in Release, which has no debug heap. Any other skip, for example without a debug layer, is a failure with exit 1. Six cases need a second device on the WARP adapter and so a `d3d12.dll` with `ID3D12DeviceFactory`; without it they fail and say that.
- **Removal:** after a real one the host releases its queue before the library shuts down. WARP goes on with queued draws after `RemoveDevice` and can crash when they lose their resources.
- **DLL:** `python -B tests/hosted_module/run.py . Debug _scratch/<new folder>` from x64 Native Tools, also for Release: process exit, `FreeLibrary`, a census of the imports of the hosted sources, and that a crash in the exe or the dll shows no dialog. It runs on a private desktop.
- **Not covered:** hardware beyond the [graphics card runs](../docs/handoff.md#first-graphics-card-run), performance, GPU-based validation, and C++ allocations during setup, which end the process in the debug containers of the compiler.

The counts above predate these cases.

**Graphics card runs (2026-12-23):** the four `hosted_hardware_*_dx12` cases and `hosted_hardware_dx11` passed on one card, first in a Debug build without slice 1b, then with it installed in Debug and Release. `context_wait_timeout_dx12`, `context_recovery_{,error_,reset_}dx12`, `context_limits_modes` and `context_status_close_dx12` passed on it too, in both ([conditions and limits](../docs/handoff.md#first-graphics-card-run)).

<a id="slice-1a-selectors"></a>**Slice 1a selectors** (accepted on 2026-12-22; standalone DX12 on WARP): `context_windows_dx12`, `context_user_data_dx12`, `context_forwarded_dx12`, `context_close_reentered_dx12`, `context_off_thread_dx12`, `context_worker_reset_dx12`, `context_split_reset_dx12`, `context_custody_limit_dx12`, `context_foreign_class_dx12`, `context_unknown_event_dx12`, `context_stopped_dx12`, and the CPU case `font_uploads_stopped`. The unknown-event and stopped cases change bookkeeping; no native call fails. Injected failures are only in `native_standalone --step 5`. No hardware adapter, real device removal, visible window or performance was tested. Since slice 1b an entry of which only the window is left counts as retained, so `context_worker_reset_dx12` and `context_split_reset_dx12` expect one.

<a id="slice-1b-selectors"></a>**Slice 1b selectors** (standalone DX12 on WARP unless named otherwise): `context_config` (every mode), `wait_budget` (CPU only), `context_wait_timeout_dx12` and `context_recovery_dx12` (real clock, a queue that really stands still), `context_recovery_error_dx12`, `context_recovery_reset_dx12`, `context_status_{modes,failures_dx11,failures_dx12,recording_dx12,close_dx12,hosted_loss_dx12}`, `context_limits_modes`, `context_window_alive_dx12` (only the window is left, and somebody still has it). Some of these make a native call fail through a hook. Injected waits and wakes are in `native_standalone --step 5`. Not tested: the other selectors on a graphics card, real hangs and driver resets, a visible window whose `Present` blocks, a debugger that really holds the process.

**Final run of slice 1b (2026-12-23, the installed source, WARP, Windows 26300.10251):** the complete suite without the two cases that open a real adapter by themselves, 256 cases. Debug: 250 passed, 6 skipped. Release: 248 passed, 8 skipped. These totals are from before the Japanese layout was installed, so `ansi_japanese_layout` is among the skips. `native_standalone --step 5`: 268 passed, 27 guarded, 0 red in both.

<a id="combined-selectors"></a>**Combined selectors:** six cases in [combination_tests.cpp](combination_tests.cpp) with contexts of different kinds in one process.

| Case | Covers |
| --- | --- |
| `combined_latch_dx12` | a DX12 context stops before or during an open hosted DX11 frame |
| `combined_reuse_dx12` | a stopped context object becomes hosted, then opens a window in each mode, then is hosted again |
| `combined_loss_dx12` | hosted device loss (simulated) beside DX12, and real removal of the DX12 WARP device beside a hosted context |
| `combined_refusal_dx12` | the older initializers and swapchain calls on a hosted context: refused, nothing taken |
| `combined_interleaved_dx11` | two hosted contexts on one device, in every begin and end order |
| `combined_render_mode_dx12` | every way to start a context reports its mode, `none` before and after |

They use WARP in **any** build: each case redirects the library's own device creation, so no option or special build is needed. Build `flashgui_tests` as below, then run them one at a time; each runs in a child on a private desktop, so no window appears:

```bat
x64\Debug\flashgui_tests.exe --case combined_latch_dx12
```

The debug layers must be installed, otherwise a case skips (exit 3). The counts above predate these cases.

[P03-003.a DX12 upload recording controls](native_upload/README.md), [P03-003.b DX12 resize controls](native_resize/README.md) and [P03-001.b / P03-004 DX12 completion controls](native_completion/README.md) and [standalone-mode DX12 fault controls](native_standalone/README.md), the [DX11 call tracer](native_hosted/README.md) for refactorings of the DX11 backends and the [DX12 call tracer](native_dx12/README.md) for those of the DX12 backend are separate private WARP workers. The resize and completion controls are red for external swapchains and caller windows until later Phase 3 slices, not passing regression runs. [Retention policy controls](retention_policy.md) are a separate CPU-only simulation with no renderer or GPU.

Captured-frame and clangd analysis is not a test result; see [MCP integrations](../docs/mcp.md). `runner.cpp` and `ansi_tests.cpp` have two compilation database entries because of the `FGUI_ANSI_JP` variant ([compdb](../tools/compdb/README.md#duplicate-tus)).

Build `tests/flashgui_tests.vcxproj` through the solution from the repository root in `cmd.exe`. Use tool-level `lock: "msbuild"` on **every** MSBuild invocation, not as a command-line switch. Follow the [build prerequisites](../docs/build.md). With vcpkg integration and manifest restore on a fresh checkout, use:

```bat
MSBuild.exe flashgui.sln /t:flashgui_tests /p:Configuration=Debug /p:Platform=x64
```

For the local preinstalled dependencies and `_scratch\vcpkg_include.props` shim only:

```bat
"C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe" flashgui.sln /t:flashgui_tests /p:Configuration=Debug /p:Platform=x64 /p:VcpkgManifestInstall=false /p:ForceImportAfterCppProps=%CD%\_scratch\vcpkg_include.props
"C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe" flashgui.sln /t:flashgui_tests /p:Configuration=Release /p:Platform=x64 /p:VcpkgManifestInstall=false /p:ForceImportAfterCppProps=%CD%\_scratch\vcpkg_include.props
```

## Run

After a successful build, list the cases, select one exact, case-sensitive name from that list, or run all in sorted order. Substitute `Release` for `Debug` throughout to test the release build.

```bat
x64\Debug\flashgui_tests.exe --list
x64\Debug\flashgui_tests.exe --case draw_order
x64\Debug\flashgui_tests.exe
```

Each run reports `PASS`, `FAIL` or `SKIP` per case and totals. Check `%ERRORLEVEL%` immediately after the command:

| Exit | Meaning |
| --- | --- |
| 0 | All selected cases passed, or listing succeeded. |
| 1 | A case failed (even if another skipped), or the runner failed. |
| 2 | Invalid arguments, unknown or missing name, empty registry, or empty or duplicate case name. |
| 3 | At least one skip and no failures. |
| 4 | The process aborted or hit a CRT assertion. The message is on stderr, no dialog opens. |

**Exit 3 alone is not a skip.** Several threads that abort together can also end with 3, because the CRT resets the abort handler before it calls it. A script may count 3 as skipped only if the output has the case's `SKIP` line; otherwise it is a crash. Results are flushed after each case, so a crash does not lose the earlier ones.

Exercise the runner itself separately. These probes use the normal result path but are never registered, listed or run by default. Expect exits **0**, **1**, **3**, **4**, **4**, respectively (`assert` needs a Debug build to test the assertion itself):

```bat
x64\Debug\flashgui_tests.exe --self-test pass
x64\Debug\flashgui_tests.exe --self-test fail
x64\Debug\flashgui_tests.exe --self-test skip
x64\Debug\flashgui_tests.exe --self-test abort
x64\Debug\flashgui_tests.exe --self-test assert
```

## Add a case

Include `test.h` in a C++17 source compiled directly into the test executable. Register new files in the project and filters. Use a unique bare identifier at namespace scope, one definition per line. For example:

```cpp
#include "test.h"

FGUI_TEST(check_evaluates_once) {
	int calls = 0;
	FGUI_CHECK(++calls == 1);
	FGUI_CHECK(calls == 1);
}
```

`FGUI_CHECK(expression)` evaluates its argument once, even with `NDEBUG`. Parenthesize expressions containing top-level commas. A false check stops the case and reports file, line and expression. Use `FGUI_SKIP("specific missing prerequisite")` only for an unavailable prerequisite, never a known defect. A blank reason fails. Both macros unwind via C++ exceptions; use RAII for cleanup, invoke them on the runner thread and don't intercept them or use them in `noexcept` functions. Other uncaught C++ exceptions fail the case. See [regression acceptance](../docs/testing.md#regression-cases-and-acceptance-gates) for negative controls and coverage requirements.
