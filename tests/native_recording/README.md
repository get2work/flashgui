# Frame finish and Reset faults before execution (P03-001.b / P03-003.a)

Private WARP test, not part of the shipped library or normal test executable. From the repository root in `cmd.exe`, with x64 MSVC, `vcpkg_installed\x64-windows-static`, WARP and Graphics Tools installed. Run each invocation separately with tool lock **gpu** and a 600 s outer timeout. Supply matching solution sources (including `tests/`) and freshly built `x64\<configuration>\flashgui.lib`; `.` also works after an in-place build. The launcher checks archive timestamps, not provenance.

```bat
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat"
python -B tests\native_recording\run.py _scratch\night1\source --configuration Debug
python -B tests\native_recording\run.py _scratch\night1\source --configuration Release
```

**Current source (2026-12-22):** `_scratch/merge1/source` (`inputs.tsv` `3dc354ed…`), the source after Phase 3 slice 1a. In Debug and Release the default gate passes 12 of 12 (DX11 and DX12) and `--reset` 14 of 14; no red is expected. **Hosted slice D** moved the draw loop and the pipeline description to `dx12_pipeline.*` ([hosted design](../../docs/hosted_rendering_design.md) §3.5, step 4). The anchors follow, and the frozen `_scratch/hosted-d/source` (`5db90376…`, `--reviewed-inputs`) gives the same result in every case, Debug and Release. So does hosted slice E and F (`_scratch/hosted-e/source`, `c2306be5…`), whose `dx12_custody.cpp` includes `dx12_hosted_inventory.h`: that header is copied beside the private custody, otherwise it would bring in the original one. With `--reviewed-inputs SHA256` a frozen `_scratch/<label>/source` is checked against its `inputs.tsv` before and after the build, instead of the library pins below.

**Desktop:** `run.py` starts the workers through the [batch](../README.md#desktop) and needs an [agreed time slot](../../docs/testing.md#tests-that-touch-the-desktop). The workers are linked with the present test runner, not that of the frozen source, which also keeps them [off the graphics card](../README.md#graphics-card). A private copy of `gpu_fixture.cpp` takes `DXGI_STATUS_OCCLUDED`. Exit 2 with `STOPPED` is the desktop, no result of a case.

## Candidate gate (default)

Each configuration runs all 12 cases. Append `--case <name>` for one worker. Each case runs in a fresh process (60 s watchdog, 75 s parent timeout). Exit 0 requires every selected case to pass; 1 indicates failure, 3 a WARP or layer skip without failures. A skip is not a pass.

| Renderer action | Stats off | Stats on |
| --- | --- | --- |
| `end_frame()` | `end_dx11`, `end_dx12` | `end_dx11_stats`, `end_dx12_stats` |
| `abandon_frame()` | `abandon_dx11`, `abandon_dx12` | `abandon_dx11_stats`, `abandon_dx12_stats` |
| Forgotten end → `begin_frame()` | `forgotten_dx11`, `forgotten_dx12` | `forgotten_dx11_stats`, `forgotten_dx12_stats` |

`cl` builds private copies of both backend implementations, the DX12 frame resource header and the entry point including it. Other renderer code comes from the supplied archive. Temporary output stays in `_scratch/qa-native-recording/`. Changed native call sequences or instrumented spellings are a stop for review, not a reason to relax the guards. The DX12 discard uses `saved->command_list->Close()` in the candidate, `recording->command_list->Close()` in the baseline.

The [external WARP fixture](../gpu_tests.md) supplies a hidden 96 × 64 RGBA8, two-buffer host. Attempt 1 must execute, report external handoff, and read back solid white. DX12 stats-on also advances the host to slot 1 after that control; stats-off stays on slot 0. No host Present occurs during the fault or retry. Attempt 2 draws an image, queues its unload and carries a key press/release. The chosen real frame `Close` or `FinishCommandList` must return `S_OK` before the probe returns **one synthetic `E_FAIL`**. DX11 leaves the real list with the caller's `ComPtr`. No upload, wait, signal or post-issue result is falsified.

- Both APIs: require correct end/discard origin, attempt, signed HRESULT, issue and presentation fields in the private backend outcome, independent of stats. Check input and deferred-free ordering at finish (forgotten frames drain first), one input finish and physical free, profiler flags when enabled, untouched host pixels and present count, DX11 host bindings, and device and D3D/DXGI diagnostics through teardown. Resize the actual host to 128 × 80, three buffers.
- **DX12:** `frame_result()` and `last_finish_failure()` must keep the terminal failure, including slot, with zero target size and no reported loss. Retry, release, host `ResizeBuffers`, rejected public recreation, rejected same-backend active initialization, direct renderer resource recreation and a further begin/end must not revive recording. After detach a **fresh backend** on the same host must discard normally, execute, signal and draw white with no failure history.
- **DX11:** nonterminal failure, one fresh deferred context on the same backend, successful retry recording/discard, successful recreation and white draw after resize. `last_finish_failure()` must still describe attempt 2 even when the current attempt succeeds.

Guards hold suspect COM identities through detach and stop before deferred-context reuse, another DX12 target acquisition or frame reset on the quarantined backend, forbidden list use, unexpected frame Execute/Signal or any renderer Present. Frame signals are distinct from host, upload and cleanup flushes. A guard exit does not unwind; no later readback or debug check is claimed. This is not proof of a real driver fault, owned presentation behavior, Reset failure, device loss, uncertain completion, GPU retirement, or a live-object census.

## Before controls and evidence

Use `--before` only on the original pre-contract sources. It selects the original six stats-off scenarios with the original same-slot retry, not the candidate outcome checks. Do not overwrite the original red logs.

```bat
python -B tests\native_recording\run.py _scratch\p03clear\source --configuration Debug --before
python -B tests\native_recording\run.py _scratch\p03clear\source --configuration Release --before
```

The byte-exact pre-adaptation launcher and probe are preserved separately on the evidence machine. To replay those originals instead, in the same prompt:

```bat
python -B _scratch\qa-native-recording-before\run.py _scratch\p03clear\source --configuration Debug
python -B _scratch\qa-native-recording-before\run.py _scratch\p03clear\source --configuration Release
```

Historical `p03clear` red, 2026-12-21: Debug and Release each exited 1 (three DX11 passes, three DX12 failures, no skips). Each DX12 failure reported `blocked DX12 allocator reuse before Reset; injections=1 executions=1` — the sole execution was the healthy control. These are historical results, **not** results of the expanded matrix. Original commands and backend/archive pins: `_scratch/qa-native-recording/red.md`. Raw SHA-256 for that evidence:

```text
probe.cpp       A6DF97AA07D0D7CD975B22B4887B7E809C1D171EF517C57EDF8D774BC98661B8
probe.h         79726F6508E41C0F363710893853110D79BB2505599DF08A54BDC4BE1AF0795F
run.py          A2F8A1F3E9A74100856FDD446BFAD236F6B3FE057F9FB1C5667102C4AD3CD14D
red.md          384407B3C421A3A8DE0226E1D6628104186B1127AC423DDCC06F6EFF7D273B0E
red-debug.log   2B33AEB4320D4D61399E9E94F1925E7457AF56837EC158EE2D86AE4C7A8A4B6D
red-release.log A13F998C68959FCE14714758A912A3A62B8B8A07B5A0058B0A7E813C7323F55F
```

## DX12 Reset red controls only (`night1`)

`--reset-before` is separate from both Finish modes. Use the same root x64 prompt, **gpu** lock and 600 s timeout, one configuration at a time. This mode checks raw SHA-256 of the reviewed DX12 backend, frame-resource header and host fixture before instrumenting. Do not repin it for a candidate.

```bat
python -B tests\native_recording\run.py _scratch\night1\source --configuration Debug --reset-before
python -B tests\native_recording\run.py _scratch\night1\source --configuration Release --reset-before
```

Eight workers per configuration. Use `--case` with one exact name:

| Synthetic `E_FAIL` before | Cleanup | Stats off | Stats on |
| --- | --- | --- | --- |
| allocator `Reset` | end | `reset_allocator_end` | `reset_allocator_end_stats` |
| allocator `Reset` | abandon | `reset_allocator_abandon` | `reset_allocator_abandon_stats` |
| list `Reset` | end | `reset_list_end` | `reset_list_end_stats` |
| list `Reset` | abandon | `reset_list_abandon` | `reset_list_abandon_stats` |

Each worker executes one healthy frame. Before arming, it checks a white readback, host clear and host-color readback on the same queue using the fixture's own fence, plus completion of the actual frame fence. No Present rotates the slot. The next begin must use the same slot, fence, allocator and closed list. A failed real wait, incomplete or removed fence, or unexpected native Reset failure stops the worker; none is converted to an injected result. Both stages **skip** the selected native call, not its result. Only the list case first performs a successful allocator Reset on the idle slot. The current reset helper has already cleared retired heaps and reset its cursor at the point of substitution.

The probe checks cleanup, input advancement and optional stats, then retries begin. It guards list commands (including timestamps), Close, Execute, frame Signal and renderer Present, and stops a retry before target acquisition with a second guard at reset entry before heap/cursor mutation. `night1` Debug and Release each exited 1: **0 passed, 8 failed, 0 skipped**. All reported `attempt=2 skipped=1 terminal=0` then `blocked DX12 retry at GetBuffer after Reset failure, before reset entry`. This proves an attempted continuation, **not** a subsequent native Reset. No post-failure readback or teardown diagnostics on these fail-stop exits. Logs, pins and replay copy: `_scratch/night-reset-red/` (see `red.md`). No actual driver, wait or completion failure was induced.

## DX12 Reset candidate (`--reset`)

Use the same x64 developer prompt, tool lock **gpu** and 600 s outer timeout for each configuration. Set `SOURCE` to the matching candidate tree (not `night1`); `.` below assumes a fresh in-place build. The default Finish suite accepts either reviewed Reset signature. `--reset`, `--reset-before` and `--before` are mutually exclusive; `--case` must belong to the selected mode.

```bat
set "SOURCE=."
python -B tests\native_recording\run.py "%SOURCE%" --configuration Debug --reset
python -B tests\native_recording\run.py "%SOURCE%" --configuration Release --reset
```

14 cases per configuration. The 12 external workers use the eight exact names in the red table plus `reset_allocator_forgotten`, `reset_allocator_forgotten_stats`, `reset_list_forgotten` and `reset_list_forgotten_stats`. The two owned workers are `reset_owned_allocator` and `reset_owned_list`. Temporary builds go in `_scratch/night-reset-green/`. Raw source pins in `run.py` are separate for red and candidate. Review changes to any pinned command path before adapting the private substitutions. They do **not** verify the archive; use the matching integration manifest and build.

`--reset` admits only these **paired** raw SHA-256 values under `flashgui/`. Mixed revisions or any drift require review. The `night1` red pins and all other input checks are unchanged.

| Reviewed source | `dx12_backend.cpp` | `dx12_backend.h` |
| --- | --- | --- |
| `night2` | `e04a8561f1f1081dee3df978663e7650c4d2773db2f4a9ccf6fb71910fe85f78` | `8636d4b9c1574591891494e7ef1a19b6e9d08646efc769eea92d59e82c50cf46` |
| P03-003.a upload quarantine | `31d0c1c92dfdb1e305f25b60c27c80aa1199cf3a870c3848954a127b1e929c7a` | `608ff1dd246080750871da474c91f405d9e019f11ea28eb33b04e0b8225d0e59` |
| Phase 3 slice 1a (`merge1`), with its own `dx12_frame_resource.h` pin | `6cd7d1b430feaebca1117256348da02bd667791c82f5e9805059e0b8281e8133` | `870e5da2e44b605fab808bf0822c56ed97796c7a564fa13d3adc6f30914b0055` |

The upload-only change leaves the frame sites, native call order, 17 guarded `cmd` uses and separate upload/flush observers intact. The private backend layout changes: `flashgui.cpp` (allocation), `dx12_backend.cpp` and the Reset probe all use the same staged header and instrumented `dx12_frame_resource.h`. Do not mix objects across revisions. This source and staging review is not a native test result.

- **External:** stats off uses slot 0. Stats on first clears and presents from the host to move to slot 1. The healthy white control and Reset fault use the **same** slot, including the completed fence, allocator and closed list. A host clear and readback after the control prove completion on the same queue. No subsequent host Present. Compare host pixels and present counts across the fault/retry and again around the cold retry after host resize.
- **Both:** check real upload and frame fences (non-sentinel), successful real slot wait, slot attribution at Reset entry and the same single pre-call substitution as red. Require the correct diagnostic once, after quarantine and target release. The sticky outcome contains the exact failed stage, signed `E_FAIL`, attempt 2 and slot, zero unrelated errors, no issue or presentation, and unchanged empty Finish history. Reject target acquisition/recreation, slot wait, Reset entry, sampling, list use, frame Close/Execute/Signal and renderer Present before the forbidden operation. Count completed queue flushes separately from frame signals. Check press/release edges, one queued image unload, CPU frame finishes, repeated calls, skipped/abandoned stats and healthy device/window. Reject active reinitialization without changing bindings.
- **External recovery:** check release, host resize to three 128 × 80 buffers, index refresh, rejected recreation/reinitialization, direct renderer resize, cold begin/end, explicit waits and shutdown. A fresh backend on that host must discard, then execute and signal a white frame with no failure history. Check device and debug queues through teardown.
- **Owned:** isolated non-input desktop child via `owned_process.h`, hidden caller HWND, renderer-owned swapchain. Only the private backend selects WARP instead of the preferred hardware adapter. The child requests the D3D12 layer before device creation in both configurations and requires DXGI diagnostics. With stats enabled, require white [pre-Present readback](../owned_pixels/README.md) with its own queue marker, one real timed Present attempt and a checked post-Present flush. If Present rotated, the selected slot is the other initialized, closed list at fence 0; the prior slot must still show completion of fence 1. Require no second readback hook or Present and unchanged `GetLastPresentCount` across end and retries. Check messages after renderer teardown.

The owned probe saves the **actual return value** of that one `Present` before the backend classifies it. `owned native Present=…` logs it alongside the recorded HRESULT and stats. Both allowed results require an exact HRESULT match, a closed and issued frame, one submitted quad, nonzero Present time and no skip or abandon. `S_OK` requires `presented` and `m_presented=true`. Only directly observed `DXGI_STATUS_OCCLUDED` (`0x087a0001`, possible on an [inactive desktop](../stats_tests.md#library-owned-swapchains)) requires `other_status` and `m_presented=false`. This is not a successful presentation. Every other HRESULT fails. No additional status probe or Present is issued.

These are required outcomes, not recorded passes. Removing the Reset `quarantine_frame` call in `c_dx12_backend::begin_frame` leaves the outcome nonterminal and fails `check_reset`; the frozen red workers separately demonstrate attempted retry. The controls do not simulate driver internals, failed waits/signals, device loss, in-flight retirement, hardware presentation, or partial resize failures. They do not replace ordinary-library regressions.
