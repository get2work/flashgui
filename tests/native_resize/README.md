# DX12 resize failure controls (P03-003.b)

**Red controls, not a fix or an acceptance run.** Private WARP workers exercise target reconstruction after proven completion. They are separate from `flashgui_tests` and the shipped backend.

**Desktop:** `run.py` starts the workers through the [batch](../README.md#desktop) and needs an [agreed time slot](../../docs/testing.md#tests-that-touch-the-desktop). The workers are linked with the present test runner, not that of the frozen source, which also keeps them [off the graphics card](../README.md#graphics-card). All cases of a run share one private desktop, the `--owned` ones as well, where `Present` answers `DXGI_STATUS_OCCLUDED`.

## Current source (2026-12-22)

They run on `_scratch/merge1/source` (`inputs.tsv` `3dc354ed…`), the source after Phase 3 slice 1a, and still on `night2` as history: use the commands below with either source. Another frozen `_scratch/<label>/source` with the same layout needs `--reviewed-inputs SHA256` (digest of its `inputs.tsv`). Slice 1b (`_scratch/slice1b-work/step7c`, `e1be345d…`) moved the wait of the library's own window in front of `prove()` and its texture release into a function; the anchors take the source before and after it, with the same results in Debug and Release on Windows build 26300.10251. Slice 1a changed only windows the library owns, so the external and caller-window results had to stay the same, and did, case by case, in Debug and Release:

| Mode | Passed | Expected red | Belongs to |
| --- | ---: | ---: | --- |
| External | 4 | 21 | Phase 3 slice 5 |
| `--owned` (caller window) | 26 | 13 | Phase 3 slice 3 |

`expected()` in [instrument.py](instrument.py) and [owned_instrument.py](owned_instrument.py) derives each result from `create_targets`: it replaces count, heap, slots and format in place, counts a slot as complete once it has an allocator, stores the format before its pipeline exists, and writes view *i* before it asks for buffer *i + 1*. **Exit 1 with `unexpected=0` is the known red. Exit 2 means that a case did something else, a green one included,** and needs a review. Standalone windows: [native_standalone](../native_standalone/README.md). Call order without faults: [native_dx12](../native_dx12/README.md). **Hosted slice D** moved the draw loop and the pipeline description to `dx12_pipeline.*` ([hosted design](../../docs/hosted_rendering_design.md) §3.5, step 4). The anchors follow, and the frozen `_scratch/hosted-d/source` (`5db90376…`, `--reviewed-inputs`) gives the same result in every case, Debug and Release. So does hosted slice E and F (`_scratch/hosted-e/source`, `c2306be5…`), whose `dx12_custody.cpp` includes `dx12_hosted_inventory.h`: that header is copied beside the private custody, otherwise it would bring in the original one. One log line differs: `input_layout` is now allocated inside the function whose failure `create_pipeline` reports, so its fault block has one line more. `fault_lines` expects that line only for such a source.

## Reproduce locally

From the repository root in `cmd.exe`, with Python, x64 MSVC, `vcpkg_installed\x64-windows-static`, WARP, Graphics Tools (D3D12 and DXGI debug layers) and the preserved `_scratch\night2\source` including both x64 libraries. Use tool-level `lock: "gpu"` for each native invocation, one at a time. Choose a **fresh** output root under `_scratch` outside `night2`; never overwrite evidence. Check each exit independently, not with `&&`.

```bat
call "%ProgramFiles%\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat"
set "OUT=_scratch\resize-replay-01"
python -B tests\native_resize\run.py _scratch\night2\source --configuration Debug --out %OUT%\external-debug
python -B tests\native_resize\run.py _scratch\night2\source --configuration Release --out %OUT%\external-release
python -B tests\native_resize\run.py _scratch\night2\source --configuration Debug --owned --out %OUT%\owned-debug
python -B tests\native_resize\run.py _scratch\night2\source --configuration Release --owned --out %OUT%\owned-release
```

Append `--case NAME` from the corresponding `summary.json` `selected` list for one case. [run.py](run.py) checks the pinned inputs and matching archive, builds instrumented copies with `cl` and launches a fresh process per case (75 s parent timeout). Stop for review on source, call-site or archive drift.

Separate CPU parser/launcher tests (synthetic logs, temporary fixtures and mocked subprocesses; no compiler or GPU):

```bat
python -B tests\native_resize\test_run.py
```

## Matrix and guards

- **External** ([instrument.py](instrument.py), [probe.cpp](probe.cpp)): public release, host `ResizeBuffers`, public recreate. From 96×64 two-buffer RGBA8 to 128×80: grow to three (RTV heap, vector growth, slot 2 allocator/list/initial Close/fence/upload heap/Map/event), switch to BGRA8 at two (VS/PS blobs, root serialization/creation, input layout/copy, graphics PSO), or change both (PSO). Regrow 2→3→2→3 with a pending slot 2 timestamp (list/allocator). One healthy case per path; two more faults go straight to teardown after skipped end (event, PSO). Initial Close masks a real successful Close; the other injections substitute a failure before the selected operation.
- **Owned** ([owned_instrument.py](owned_instrument.py), [owned_probe.cpp](owned_probe.cpp)): hidden caller HWND on a private desktop, renderer-owned swapchain, 128×80→160×96 via `begin_frame`. Two or three buffers × healthy, assignment failure or each `GetBuffer(i)` × end/abandon × stats off/on. Retry after the resize backoff. Three additional no-retry shutdowns: assignment and index 0 at two buffers, index 2 at three.
- Both check independent same-queue completion, backend flushes, device health and diagnostics. Guards stop on uncertain completion or forbidden native use. An injected failure must leave the frame skipped, with no frame Execute, Signal or Present. External checks unchanged host pixels and retries the same description unless shutting down. It draws and reads every index **only** after validating the full ring and pipeline; `false_ready` means recreation returned success but validation prevented another begin, not that an unsafe draw occurred. Owned checks all buffer acquisitions and RTV writes before selection; `slots` counts validated buffers, not drawn indices.

## Local v2 evidence (2026-12-21)

| Directory (each contains `summary.json`, logs and `work/`) | Cases | Passed | Failed |
| --- | ---: | ---: | ---: |
| `_scratch/night-resize-v2/external-debug` | 25 | 4 | 21 |
| `_scratch/night-resize-v2/external-release` | 25 | 4 | 21 |
| `_scratch/night-resize-v2/owned-debug` | 39 | 26 | 13 |
| `_scratch/night-resize-v2/owned-release` | 39 | 26 | 13 |

Per configuration:

- **External:** four healthy passes. All 21 injected cases left partial state (neither retained the prior set nor fully invalidated it). Of these, 15 retries were false-ready (7 incomplete slots, 8 pipeline mismatches), 4 verified safely on retry despite the earlier partial state, and 2 shut down without retry.
- **Owned:** eight healthy passes and 31 injections. The 13 failures are ordering violations: the reused RTV heap received a prefix of writes before a later `GetBuffer` failed. All 28 injected retries verified (12 still failed ordering); three went directly to shutdown (one ordering failure). Exact pre-Present pixels at index 0 only; real Present returned `DXGI_STATUS_OCCLUDED` (`0x087a0001`). No visible output or owned ring traversal claimed.

All four native runs exited **1**, expected red, **not a pass**. Check `results[].status` and each log: `failed` identifies the control assertion with the expected fault diagnostic. The aggregate `failed` count can also include `unsafe`, `error` or `timeout`; none occurred. No skips or `not_run`; all compiler exits were 0. Exit 0 requires all selected cases to pass; 3 means skips without failure. Setup or build errors are not control evidence. These synthetic, pre-drained cases do not prove driver failure handling, uncertain Signal/wait safety, device loss, asynchronous retirement or hardware behavior.

**Separate guard checks (Debug x64 WARP):** Two deliberate mutations in private test copies called observers directly. The external `GetBuffer` observer stopped `UNSAFE` before native frame `GetBuffer`; the owned `select_target` observer stopped `UNSAFE` before target selection. Neither was a real backend attempt or part of the v2 counts. See `_scratch/night-resize-guard/results.md`.

**SHA-256 anchors:** `_scratch/night2/inputs.tsv` (105 source inputs) `0250a328beafd1a8dea8aa934e50e51ceeb55896e6142164bcf7d3b9043c41b9`. `_scratch/night-resize-v2/MANIFEST.sha256` `0799680a92b3e96ed9df80849528cdf5a9d799fdc85e1ad8c00d8a548ead80c3` covers only the four summaries and eight `controls/` source copies. Compare those copies with `tests/native_resize` before replay; run from the project layout, not the archive. The four summaries contain 194 `sha256` entries including `flashgui.lib`, `work/probe.exe` or `work/owned_probe.exe`, instrumented files and logs.

**Historical v1:** `_scratch/night-resize-red/MANIFEST.sha256` anchors `controls-v1/` and the original four summaries. Per configuration: external 2 passed / 16 failed, owned 24 passed / 12 failed. This smaller matrix predates combined changes, regrowth, direct shutdown and stricter diagnostic checks. Do not pool it with v2.
