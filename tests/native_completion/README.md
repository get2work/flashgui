# DX12 completion controls (P03-001.b / P03-004)

**Red controls, not a fix or an acceptance run.** Private WARP workers exercise the external swapchain and the renderer-owned chain on a caller HWND. They are separate from `flashgui_tests`. Production and transactional resize remain on hold; see the [proposed contract](../../docs/dx12_completion_design.md).

**Desktop:** `run.py` starts the workers through the [batch](../README.md#desktop) and needs an [agreed time slot](../../docs/testing.md#tests-that-touch-the-desktop). The workers are linked with the present test runner, not that of the frozen source, which also keeps them [off the graphics card](../README.md#graphics-card). All cases of a run share one private desktop, the `--owned` ones as well.

## Current source (2026-12-22)

They run on `_scratch/merge1/source` (`inputs.tsv` `3dc354ed…`), the source after Phase 3 slice 1a, and still on `night2` as history. Another frozen `_scratch/<label>/source` needs `--reviewed-inputs SHA256`. Slice 1b (`_scratch/slice1b-work/step7c`, `e1be345d…`) moved the wait of the library's own window in front of `prove()` and its texture release into a function; the anchors take the source before and after it, with the same results in Debug and Release on Windows build 26300.10251. Per configuration, status and guard marker of every case equal the recorded `night2` ones:

| Mode | Healthy | Blocked correctly | Expected red | Belongs to |
| --- | ---: | ---: | ---: | --- |
| External | 5 | 1 | 19 (7 `ignored`, 12 `false_success`) | Phase 3 slice 5 |
| `--owned` (caller window) | 4 | 0 | 20 (8 `ignored`, 12 `false_success`) | Phase 3 slice 3 |

They have to stay red: slice 1a's proof, latch and custody act only where `m_contained` is set, which is for the library's own window. These modes still wait with the result ignored and go on. An unsafe stop is a different result and never counts as red. Standalone windows: [native_standalone](../native_standalone/README.md). **Hosted slice D** moved the draw loop and the pipeline description to `dx12_pipeline.*` ([hosted design](../../docs/hosted_rendering_design.md) §3.5, step 4). The anchors follow, and the frozen `_scratch/hosted-d/source` (`5db90376…`, `--reviewed-inputs`) gives the same result in every case, Debug and Release. So does hosted slice E and F (`_scratch/hosted-e/source`, `c2306be5…`), whose `dx12_custody.cpp` includes `dx12_hosted_inventory.h`: that header is copied beside the private custody, otherwise it would bring in the original one.

## Replay locally

Use repository-root `cmd.exe`, Python, x64 MSVC, `vcpkg_installed\x64-windows-static`, WARP, D3D12 and DXGI debug layers and a private desktop for owned cases. [run.py](run.py) uses the [resize helper](../native_resize/run.py) to verify the preserved `night2` inputs and both x64 `flashgui.lib` archives, compile instrumented copies and isolate each case (75 s launcher timeout). Stop on drift. Replace `night2` below with `merge1` for the current source.

The recorded output root was `_scratch\completion-red`. Choose a **fresh** root for each replay. Run one native command at a time under tool-level `lock: "gpu"`, checking each result separately (no `&&`).

```bat
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat"
set "OUT=_scratch\completion-replay-01"
python -B tests\native_completion\run.py _scratch\night2\source --configuration Debug --out %OUT%\external-debug
python -B tests\native_completion\run.py _scratch\night2\source --configuration Release --out %OUT%\external-release
python -B tests\native_completion\run.py _scratch\night2\source --configuration Debug --owned --out %OUT%\owned-debug
python -B tests\native_completion\run.py _scratch\night2\source --configuration Release --owned --out %OUT%\owned-release
```

Append `--case NAME` from `summary.json` → `selected` for a single case in a new directory. Separately, `python -B tests\native_completion\test_run.py -v` checks the parser and launcher with synthetic traces and mocked processes (22 tests; 20 at the time of the correction below).

## Recorded evidence (2026-12-21)

| Per x64 configuration (Debug and Release alike) | Cases | Healthy | Blocked correctly | Logical failures |
| --- | ---: | ---: | ---: | ---: |
| [External](instrument.py) | 25 | 5 | 1 | 19 |
| [Owned](owned_instrument.py) | 24 | 4 | 0 | 20 |

All four summaries: `stage=complete`, compiler exit 0, launcher exit **1** (expected RED); no unsafe stops, errors, timeouts, skips or unrun cases. Check `results[]`, `<case>.log` (`INJECT`, diagnostics, `COMPLETION`) and `work/<case>.trace` together. A logical failure requires the expected worker exit **42** and evidence at the first guard, not just a nonzero exit. Launcher 0 means all selected passed; 2 indicates an error or unsafe/incomplete run, 3 a skip. Stop on missing or unexpected evidence.

Each worker independently drains real submissions on the creating DIRECT queue. Check the same queue and private fence, increasing `need=done`, `Signal=S_OK` and `device=S_OK`. `physical=1` protects the probe, **not** proof available to the backend. The probe substitutes Signal or registration `E_FAIL`, or exposes a low value and simulates `WAIT_FAILED` or an early wake without arming an event. `*_removed` exposes `UINT64_MAX` (`observed=sentinel`): unknown, **not physical device loss**.

The 39 failures per configuration split into 15 `ignored` (Signal/registration errors) and 24 `false_success` (wait/early/sentinel). Guards stop **before** the named action:

- [External](probe.cpp): after a submitted frame loses its Signal, the old point remains; same-slot retry reaches `reacquire` before `GetBuffer`, not reset. Separate slot false successes reach `reset` before clearing heaps or resetting the allocator. `slot_register` passes only because the attempt skipped without reset or submission (`observed=unknown`), not because completion was proved.
- Runtime image upload: `upload_unwind` means the helper **returned failure**, but submitted staging and destination would unwind. `publish_srv` means false success would allow publication. Neither action ran.
- `explicit` (`wait_return`) and `recreate` (`create_targets`) show missing propagation only. The host resized after a healthy release **before** the injected internal recreate flush. No proof of host resize under uncertainty, destruction or public recreate success.
- [Owned](owned_probe.cpp): failed or falsely successful flushes would reach `back_buffers_clear` on release/automatic resize, `textures_clear` on renderer shutdown, or `texture_reset` on deferred unload of a sampled image. `allowed=0` proves the decision, not actual destruction, free credit or resize. Exact pre-Present pixels at slot 0; Present was occluded (`0x087a0001`).

These controls do not establish in-flight retention, real driver failures, recovery, hardware behavior or performance.

## Local SHA-256 anchors

`_scratch/completion-red/MANIFEST.sha256` (`063469bcb9c5755ca18cbd7c3d0f77672698a81c1d6f93e3237a6e478952ddfc`) covers the four original summaries and 12 byte copies under `controls/` in repository layout: eight completion sources, the resize helper, design and two historical reviews. Run from the project, not the archive. Only `run.py` and `test_run.py` differ from the archived test files. `review-v2.md` predates the probes' `sentinel` label.

The four `sha256` maps contain 262 entries. Resolve `inputs.tsv` under `_scratch/night2` (105 inputs; digest `0250a328beafd1a8dea8aa934e50e51ceeb55896e6142164bcf7d3b9043c41b9`), `x64/` under its `source/`, logs and `work/` under each summary directory, and control paths relative to `controls/tests/native_completion/`.

## Trace parser correction (CPU only)

The archived validator checked physical markers but accepted contradictory intermediate records. The current validator checks the ordered trace for each case, including object identities, injected values and guard decisions.

| SHA-256 | Archived at native run (16/16 CPU tests) | Current (20/20 CPU tests) |
| --- | --- | --- |
| `run.py` | `ca9637a18e2920e8f497837eef84b8a25116ab34d160d6cb9a10665ba210e585` | `3c439fc1581ff28e9eae999979952dbea2732889a96533e40c13077ce742751f` |
| `test_run.py` | `c21f788e118cb4d2c127f6aeca767ed6863ce145ed077913dd2291f73f4a6572` | `2f662d3c8470e17fddf8374d85fdc0684be28124678e95426af8eda599adba15` |

- `_scratch/completion-check/red-before.json`: substituting the archived `valid_trace` made all four contradictory-trace subcases fail to report an error.
- `_scratch/completion-check/replay.json`: `run.main()` with verification, instrumentation, compiler and workers mocked reproduced all 98 original classifications (20 passes, 78 logical failures). With stdout and worker exit unchanged, it rejected 98/98 altered traces as `error` (launcher exit 2); the archived validator accepted all 98. Native workers and the original manifest are unchanged. No GPU rerun.
