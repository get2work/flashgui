# P01-006.b: hidden Present control study

`session.py` schedules **experimental** `ab_control.exe` and `ab_ticks.exe`, not [flashgui_benchmarks](../README.md). `p01-ab-session-2` is the collection protocol; native CSV format remains `p01-ab-control 1`. There is no overhead estimate or acceptance decision here. See [the open investigation](../../docs/performance.md#p01-benchmark-observations-diagnosis-only). Isolate the intermittent stalls before commissioning two fresh sessions; do not retry until the data look good.

## CPU-only preflight

From the repository root with Python 3.9+ (standard library), e.g. in `cmd.exe`:

```bat
python -B benchmarks\controls\session.py --session 1
python -B benchmarks\controls\session.py --session 2
python -B benchmarks\controls\test_session.py
```

With no mode the scheduler prints JSON only, even with binary paths. Tests run the CLI with synthetic frame data, fake executable files, a Python child returning 4, injected timeouts/deadline and actual supervisor exits. They use private temporary directories inside `_scratch/p01-ctrl-corrections/`, not historical files or GPU executables. Run `python -B benchmarks\controls\test_session.py c_controls.test_stall_boundary` for the threshold and altered-flag controls alone, or select `c_controls.test_schedule_deadline` for the publication and interruption boundaries.

## Build the two private variants

**2026-12-23:** `variant.delta` pins the DX12 backend after slice 1b ([review below](#slice-1b-overlay-build-only)). Any later change to that file makes `prepare.py` refuse the tree (`flashgui/dx12_backend.cpp changed`) until the next reviewed re-pin.

Use a new directory under `_scratch` for each preparation. `prepare.py` without `--build` stages only. For compilation use an x64 Native Tools prompt with [the project's prerequisites](../../docs/build.md), including `vcpkg_installed\x64-windows-static` (DirectX-Headers/Guids), and a trusted compiler PATH. No solution outputs or ignored study inputs are used. Example:

```bat
python -B benchmarks\controls\prepare.py _scratch\p01-resume-verify\candidate01 --build
```

`variant.delta` contains only the probe header and changed lines for the two backends and runner. `@@ start:stop` replaces a zero-based half-open range in the original LF-normalized input. Verify the before/after hashes; a mismatch requires review, not skipping a guard. DX11 hashes cover the region **before** `flush_queue`; its uninstrumented suffix is copied from the current tree (including the flags-0 event poll, not a profiler change). `win32_input.cpp` and `ansi_input.h` also come from the current tree. This is not a byte-identical historical build. Preserve `sources.sha256`, toolchain details and both executable hashes. Staging creates an `ab_main.cpp` from `benchmarks/main.cpp`; only the former is compiled. Both use private Release-style x64 MSVC `/O2 /Oi /GL /Gy /MT`, library `/std:c++latest`, runner `/std:c++17`, `/LTCG /OPT:REF /OPT:ICF`; only the tick variant defines `P01_AB_RAW_GPU`.

Pin **both distinct lowercase SHA-256 values** printed by that reviewed build. The following PowerShell preflight reads those binaries but never launches them. Replace the example revision with a unique source/build label (1–100 ASCII letters, numbers, `.`, `_`, `-`). Keep these pins fixed for both sessions and every continuation. Do not recompute expected hashes from potentially changed inputs on resume.

```powershell
$bin = '_scratch/p01-resume-verify/candidate01/bin'
$control = Read-Host 'Pinned ab_control.exe SHA-256'
$ticks = Read-Host 'Pinned ab_ticks.exe SHA-256'
$pins = @('--bin-dir', $bin, '--control-sha256', $control, '--ticks-sha256', $ticks, '--revision', 'candidate01-dirty')
python -B benchmarks/controls/session.py --preflight --session 1 @pins
```

### P03 overlay review (build only)

Only the DX12 pair in `variant.delta` changed. LF-normalized SHA-256 for `flashgui/dx12_backend.cpp`:

| Source | Before overlay | After overlay |
|---|---|---|
| `core-p08-guard/source` (historical only) | `e33e964ed3e35e73a9537546e2f422196c1e5d387cb62dfdb00efadd94b2b4fc` | `4f37251d817625babbe277ff226c13de397838512f10b01d0d3e4e9cebb5339c` |
| P03 | `f83665861d9b10294a701eea0a652a3fcfc3e1deb247a9cfbead40eaf05278a0` | `e85995af82ae7f82377764b57194e9f6617a4e2ba0adb38cc45d8c5f2b2b38a6` |

Replaying the original spans against `_scratch/core-p08-guard/source` reproduced all four historical pairs. Before and after overlay the only DX12 differences were the same 11 line substitutions: narrower window include, bound `m_window` for swapchain setup and begin/resize, and removal of two global-window null checks. DX11 (including its unpinned suffix), absent probe input and runner were unchanged. Crossed revisions and a displaced Present probe were rejected in staging.

Both backends still tap raw samples immediately before conversion. The delay precedes the stats Present timer; QPC brackets only the call inside that timer. The six marks, post-interval snapshot read, frame stats, CSV and on-minus-off definition are unchanged. P03 changes the work inside those intervals (context binding, frame guards and image/font validation). **New build identity:** no pooling, historical continuation or inference of equal costs. Counters and timing still require fresh validation. These controls do not measure the [P03 profiler budget](../../docs/performance.md#p03-profiling-budget-protocol-prospective-only).

Local `_scratch/p03-repin` x64 build (VS 18.13.2), not session defaults or a runtime result:

| Artifact | SHA-256 |
|---|---|
| `sources.sha256` (51 staged files) | `744f32e10167be587bf904643de4458b1607c27e41e3ceb0ef619b694562a266` |
| `bin/ab_control.exe` | `089318528e96b2a3bbbe210c6bffb89968a06f9b10995b87467bb0a7d148e54e` |
| `bin/ab_ticks.exe` | `746944831be144f4907537f0a3a400666b7c94e157fca19002078f40e7d4925e` |

### P03-002.a overlay review against P04 DPI (build only)

Replayed all four prior pairs against `_scratch/p04dpi/source` and matched the P03 staged outputs. In DX12, the six lines under `_DEBUG` at owned-device setup became two: the application now requests the D3D12 layer; the debug DXGI factory flag remains. The include insertion stays at 2. The five later span starts moved from 603, 605, 989, 991, 992 to 599, 601, 985, 987, 988. The staged backend differs from the prior overlay only by that same debug edit. Staging rejected the old backend and each individually restored stale span.

The first build below preceded the benchmark fix. The second adds the same two `_DEBUG` blocks to `main.cpp` and its overlay: headers after original line 13 (+4), then the DX12-only request before `c_environment` and device creation after original line 388 (+8 more). Staging rejected stale runner pins and a displaced runner span. No probe body changed. Release timing boundaries, stats and delta definitions remain unchanged; neither build is interchangeable with earlier evidence. Do not pool or resume across identities.

| LF-normalized input | Before overlay SHA-256 | After overlay SHA-256 |
|---|---|---|
| `flashgui/dx12_backend.cpp` (both) | `72235e69169f1e298dba66c5d17d71ab15f74aed92ed49d078e4dd1e278045e5` | `aea4011a7910183ce4f277a578ef60a88cb66bba2db72950fbe0a1611c6a0d1d` |
| `benchmarks/main.cpp` (first only) | `c554da41168d8c3dd3a0ff34ea1674387feb725aecd19b0f507def2dc85a15f9` | `72e5012ff352f7cb1adcc64049b76c55cc4e4c7b739f70143cbe00646d658ef6` |
| `benchmarks/main.cpp` (second) | `4731a1bf3d93cef196fa74f4b80ca174efcb16615ca180b126cf8836730a1238` | `16717128fb5578123d126b192a421f7f76543bdcc89baf4ab66d8d657905dedc` |

Local SHA-256, VS 18.13.2 x64. Both builds are **Release-style**, despite the second directory name. Only `main.cpp` and `ab_main.cpp` differed among the 52 staged files. Binary preflight only; no GPU launch or timing result.

| Artifact | `_scratch/p04-controls` (first) | `_scratch/p04-controls-debug` (second) |
|---|---|---|
| `sources.sha256` | `577d20ce7e84d37f9cd05ea67916bdf7da250cf832625e315b2ec50decb5da05` | `4b7505a6d0c971abbc1d0819015a80a1377c68609ca3e57af10a17e6508562c9` |
| `bin/ab_control.exe` | `0cf9e1fde4fc5dd5abf117ba462a2d1b652aba6a536a2c797fe5204d07c3aba1` | `546e451c875754570f8dbb13ea7820f21c28ceaa41156e7332887781913b9c21` |
| `bin/ab_ticks.exe` | `17a2418b206f98739206db566237e8038ec895b4a7d13d212b23ca80174742be` | `deaf70116666a452217064823799e8b9499340f6669eaee680aa2cc363b51e6c` |

### P03-002.b owned clear review (build only)

Replaying all four prior pairs against `_scratch/p04integrated/source` matched the `_scratch/p04-controls-debug` overlays. Before and after overlay, only the DX12 clear guard and its comment changed in `dx12_backend.cpp`: `!hooked` replaces `backend_desc.hwnd`. Standalone owned buffers now clear too; the benchmark's caller-HWND path already cleared. No external swapchain clear was added. Only the DX12 hashes changed in `variant.delta`. Staging rejected both crossed revisions and each of the six DX12 spans shifted one line independently.

The 52-file manifest also differs from `_scratch/p04-controls-debug` in two polling comments (`dx12_backend.h`, `flashgui.cpp`) and `benchmarks/report.cpp` (Present reporting in `report_outcome`, not called by `ab_main.cpp`). Keep this build separate. VS 18.13.2 x64 Release-style build and binary preflight only; no launches or sampling.

| `_scratch/p03-clear-controls` | SHA-256 |
|---|---|
| `flashgui/dx12_backend.cpp` before overlay (LF) | `d453dbac24a7f35f0cb6a80bc4b904ceb0bbec78bbdc45b2436a24081288ef3f` |
| `flashgui/dx12_backend.cpp` after overlay (LF) | `3bd64ce6e46e279a785a042ca6fcb17cebd14d720cc3ac08f5e8b00878f6ba01` |
| `sources.sha256` | `5510764ebc76f9ecd513ef0e094121c17be7adb6b4efca731faed357f0271905` |
| `bin/ab_control.exe` | `919f48a637dfcfa04722be074771ad22934852135653ade59821806e69f74e1b` |
| `bin/ab_ticks.exe` | `5cc03f06c3a3d922da05a2204a454c935b875a53298e78ced4941be8f8a2e1b7` |

### P03 frame results and DX12 reset (build only)

- `night1` vs `_scratch/p03clear/source`: frame results and Finish/Close handling moved DX11 Present spans `487,489,490` to `500,502,503`. DX12 sample spans `599:600,601` moved to `613:614,615`; Present spans `985,987,988` to `1034,1036,1037`. DX11 suffix unchanged.
- `night2` vs `_scratch/night1/source`: DX12 distinguishes allocator and list Reset failures. Only the DX12 hash pair and Present spans changed in `variant.delta` (`1050,1052,1053`). The build also includes renderer cleanup changes. Prior delta copies: `_scratch/night1-overlay-review/old.delta` (owned clear) and `_scratch/night2-controls/review/night1.delta`.

Both reviews reproduced all four prior overlay pairs and matched backend changes before and after overlay. Staging rejected crossed pins and each affected backend span shifted one line independently on both revisions. Probe and runner unchanged: raw samples precede conversion, delay precedes the stats timer, QPC brackets only Present, and native result stores follow the timer.

Local SHA-256, VS 18.13.2 x64. Both builds and binary preflights exited 0. No launches, counter validation or timing; do not pool, interpolate or resume across builds.

| Artifact | `_scratch/night1-controls` | `_scratch/night2-controls` |
|---|---|---|
| DX12 before overlay (LF) | `385ce5991e02d196236fbde17228e51909ef6291dc04f021c17cd4bc60791278` | `3469648d7310906cdff545c28f04d7d641b15426aa01373d314da23f68a21e66` |
| DX12 after overlay (LF) | `a897f3e69b6cd3eeac0c2efec82649cf5f55e81c141f20ef2f0aaeffc5ab27be` | `1d26dc50678472f95ab44c57b45f211720804ee13a94c408ce059cd9700b96d0` |
| `sources.sha256` (52 files) | `3b9f1d42d6c5b27d2ccc2361ddfe42c8d683fda17dec6ffba2459eb7c5c17738` | `4ae1a8af32898f84bd0f296656b827e284fc14602a8ef9b00509e547b90e7957` |
| `bin/ab_control.exe` | `3fd59bb344a7c39757c93efbccde1bde0e2f3adac874de2177338c4214df397e` | `c894216032ade4da072ed7c0321851e3e125b68dae4d4df40ee6b17862a0881a` |
| `bin/ab_ticks.exe` | `0f5c7078413cda7d834e7c4f944f3a8f8e8776b247553a81e5a391fb72923dc1` | `f9bf319c5af9d5eecc2abdf035dce4cd22bcaa944a7654a97e0a3a97e3a91a9b` |

Commands used from root (`cmd.exe`, tool lock `msbuild`), with `label` = `night1-controls` or `night2-controls` at its own revision and `control` / `ticks` set to the corresponding printed hashes. Use a fresh label for any new build.

```bat
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat"
python -B benchmarks\controls\prepare.py _scratch\%label% --build
python -B benchmarks\controls\session.py --preflight --session 1 --bin-dir _scratch\%label%\bin --control-sha256 %control% --ticks-sha256 %ticks% --revision %label%
```

### P03-003.a DX12 upload recording (staging only)

Replayed all four `night2` pairs and matched all 52 historical staged files. Only the DX12 hash pair changed in `variant.delta`: the upload quarantine edits follow the last probe and are identical before and after overlay. Only `dx12_backend.cpp` and its private header differ in staging. Both crossed revisions and all six individually shifted DX12 spans on each revision were rejected. New identity; do not pool or resume across builds. No timing or acceptance result.

| Artifact | SHA-256 |
|---|---|
| DX12 before overlay (LF) | `8d2f122e18b46a6210c55a91c6b22dba542fd56165276e04459bfe65c5ff1035` |
| DX12 after overlay (LF) | `4d46c8333f5a469a029b437bd29096f89b2a18e7bb0b49783a22dea372e6b677` |
| `sources.sha256` (52 files) | `92381dc8923d04b8203e5b6f0a8fee4c1e27baa536106d6d99800a16a7eb1a90` |

<a id="slice-1a-overlay-build-only"></a>
### Phase 3 slice 1a overlay (build only)

The old pair replayed on `_scratch/upload-candidate/source`. Only the DX12 hash pair and span starts changed in `variant.delta`: `613:614,615` to `802:803,804` and `1050,1052,1053` to `1271,1273,1274`. The overlay adds and removes the same lines as before, and the backend change is the same before and after it. Raw samples are still read right before the conversion, the delay comes before the stats timer, and the clock is read directly around `Present`. Slice 1a counts the issue after the second read, outside the timer. Staging took `_scratch/merge1/source` and the working tree with equal results and refused the old delta, the old source and each of the six spans shifted by one line.

Release-style x64 build and binary preflight only, neither program was started. New identity: do not pool or resume across builds.

| `_scratch/hosted-d0/controls-build` | SHA-256 |
|---|---|
| DX12 before overlay (LF) | `313cf0a00e93f1c9f76aa82812e84efb5d73408b6b2aaa4fc157e6e135f25717` |
| DX12 after overlay (LF) | `4e5767c00ac49576032147639abb5e2ec5e79348491c4a28667309ae691578e5` |
| `sources.sha256` (62 files) | `cd09bb18ead66915cdfb8c385314b00da474b1a42506e6bec0e7e24bfcdfe3cf` |
| `bin/ab_control.exe` | `051a146c4f88b5389ed24d336f31714df177e080fa85adac4f3ec25054ed1742` |
| `bin/ab_ticks.exe` | `83c6f0464267bd6c48680949272d75afbf868a1964f5b23e94cbbed4651a7078` |

<a id="hosted-slice-d-overlay-build-only"></a>
### Hosted slice D overlay (build only)

The old pair replayed on `_scratch/merge1/source`. Only the DX12 hash pair and span starts changed in `variant.delta`: `802:803,804` to `773:774,775` and `1271,1273,1274` to `1204,1206,1207`. The overlay adds and removes the same lines as before, and the backend change is the same before and after it. `prepare.py` compiles the new `dx12_pipeline.cpp`. Staging took `_scratch/hosted-d/source` and refused the old delta there, the new one on `merge1` and each of the six spans shifted by one line.

Release-style x64 build only, neither program was started. New identity: do not pool or resume across builds.

| `_scratch/hosted-d0/controls-d` | SHA-256 |
|---|---|
| DX12 before overlay (LF) | `8735f0f9c65a098d9a5bf4111c578e2790f0add9a191195e8266516ee71e5bac` |
| DX12 after overlay (LF) | `c86b00da5f277846ad69b1859198cdb63eab644075da2bc26ab09e348c37cbed` |
| `sources.sha256` (64 files) | `0d00ccc99c8e757ad8d13abc30e969c9f6002e71945218261a4a6dd55b91306f` |
| `bin/ab_control.exe` | `ce491ecb774fbebb939d0a6a6b3c643568492801950003992614fe2f55b00c67` |
| `bin/ab_ticks.exe` | `75b468066ad077ed2f3c816f0b24ed5570730612c0d601ded4f47bede3af78af` |

<a id="slice-1b-overlay-build-only"></a>
### Slice 1b overlay (build only)

Only the DX12 hash pair and span starts changed in `variant.delta`: `773:774,775` to `1002:1003,1004` and `1204,1206,1207` to `1445,1447,1448`. The overlay adds and removes the same lines as before. The pair was renewed the same day after a last fix in the backend; an independent review checked its hashes and positions. Release-style x64 build only, neither program was started. New identity: do not pool or resume across builds.

| `_scratch/slice1b-tests/bench/_scratch/ab` | SHA-256 |
|---|---|
| DX12 before overlay (LF) | `c21e056cc1641f8970623edce0b1bf2b9b249a6648fdd5381019acdee572949e` |
| DX12 after overlay (LF) | `e4daea54f08e033480846d1c097b9d9310261f4440fc635c457028014f6056f8` |
| `sources.sha256` (68 files) | `a58c6c001bce4a66a928c60329d7505a77b2a84773f8f615348f8f1ae1041736` |
| `bin/ab_control.exe` | `b395a9d652cdf84b4dc18fc6559853b4902e5170cddc7fd275ec7fc534e63936` |
| `bin/ab_ticks.exe` | `565d77d9e2d19bd57d8a6187e7bc695d8a525eb30388fecf04ca8ad71e4c6bb5` |

## Collection (GPU, explicit opt-in only)

Use one idle machine, no capture or parallel GPU work, same hardware, driver, display, power, fonts (Verdana and Impact), build and environment. Use a trusted local directory supporting atomic hard links and OS file locks (e.g. NTFS), ASCII relative output paths on the same drive. Choose a new study root in advance and preserve it including failures. The lock is per session, **not** a machine-wide GPU lock. Run one invocation at a time. The supervisor passes a fixed argv list without a shell. It verifies both hashes before creating evidence and the selected hash again before every start.

```powershell
# Diagnostic example only. Each invocation attempts at most two new jobs, in order.
python -B benchmarks/controls/session.py --fresh --root _scratch/controls-diag01 --session 1 --max-jobs 2 @pins
python -B benchmarks/controls/session.py --inspect --root _scratch/controls-diag01 --session 1
python -B benchmarks/controls/session.py --resume --root _scratch/controls-diag01 --session 1 --max-jobs 2 @pins
```

For an authorized full experiment use `--fresh` **without** `--max-jobs` in a different new study root for session 1, then session 2 back to back, stopping on any failure. `--fresh` refuses an existing `s1` or `s2` respectively. `--inspect` audits a session read-only without requiring binaries. `--resume` checks identity and history and attempts only the unstarted suffix. After killing a supervisor, ensure its child has exited before resuming. No executable launched on an already completed session. Exit 0 means plan/preflight success or a complete fresh collection pending analysis; 1 means invalid, incomplete, diagnostic or refused; 2 means CLI usage error. Forced termination may have no exit status.

- A start consumes a job even if launch failed or no result was committed. A dangling last start is interrupted even with both CSVs. Inspect reports it; resume seals it as interrupted. Failed or interrupted attempts are never replaced. Missing interior records, orphan or altered evidence, identity mismatch and lock conflicts fail closed.
- **Stop at the first new failed job**, including nonzero or timed-out process, bad CSV, device loss, truncation, unexpected counters or a Present stall. **Any Present ≥100 ms** (integer QPC comparison, including warmup, settle, measure, drain and tick runs) disqualifies the session. The result records the first such frame, phase, duration ticks and frequency, also for readable truncated/nonzero outputs. Missing clocks or unreadable rows are not evidence of no stalls. No override. This is a collection guard, not a change to the statistical tests.
- Original limits: 120 s loop, 180 s native watchdog, 300 s subprocess, 1,200 s supervisor budget including validation and final schedule publication. Expiry during publication invalidates the schedule; an interrupted `.schedule-*` staging file blocks replay. Child timeout is capped by remaining time. Process creation, file I/O and cleanup are not hard real-time bounded; retain the external 1,200 s cutoff. Any diagnostic continuation gets its own bounded invocation, **never** a clean session. Supplying any `--max-jobs` (1–236), or continuing an incomplete session, permanently excludes the collection even if it reaches 236/236.
- `manifest.json` freezes the full schedule and binary identity. Each `<run>.start.json` links to the previous result or manifest; `<run>.result.json` binds the start and any `<run>_{meta,ticks}.csv` by SHA-256. JSON and the final schedule are flushed then linked without replacement. Native CSVs are written directly by the variant, may be partial and are never sufficient alone. Ignore `.pending-*` staging debris; leave `writer.lock` in place. The journal protects against accidental mixing, not malicious rewrites, file deletion, concurrent external writers or storage failure.
- Only a full, non-diagnostic, structurally valid `--fresh` collection can commit. `schedule.csv` retains the historical column order but **is not proof of completion**. After linking the schedule, removing its staging name and checking the deadline, the supervisor stages and flushes canonical `completion.json` (`schedule_sha256`, `result_sha256` of the last linked result, `deadline_met: true`).
- **Deadline observation:** immediately before linking the proof, after its flush and close, the monotonic clock must still be strictly below the original 1,200 s deadline. **Commit:** the atomic, no-replace hard link to `completion.json`. This attests the last observation, not the return time of the link, staging cleanup or supervisor exit. Interruption before the link leaves no commit, even if the schedule survived; interruption after it does not revoke the commit.
- Audit before use. `--inspect` and `--resume` require both the exact schedule and matching canonical proof for a clean session. Missing, malformed or mismatched proof (including older schedule-only output) is invalid; neither mode recreates it. `start_s` is relative wall-clock time; `wall_s` uses the monotonic clock. Validating and hashing between processes adds unmeasured inter-run overhead. No measurements are pooled across protocols or builds.

## Frozen design and interpretation

Reference: original `_scratch/p01-ab-control/plan.md` and `run_session.py`, with `source_diff.txt`, `src/benchmarks/ab_main.cpp` and `build.bat`. These are provenance only, not runtime dependencies. The original sessions are **not** resumable under this protocol. Session 1 failed DX12 controls; session 2 stopped at 209/236 with three exit-4 runs. Do not append to them, drop failures or use a new run to fill their gaps.

Per session, `random.Random(session)` shuffles 232 `test_card` jobs (DX11 then DX12 input order). Both seed-1 and seed-2 schedules including run names and the fixed tail are pinned by canonical JSON hashes. Per backend: A/A `0000` and `1111` ×16 each; A/B `0110` and `1001` ×24 each; statistics off with a pre-Present delay of 5, 20 or 200 QPC ticks × both patterns ×6 each (2,001 calibration waits). Last, four `1111` raw-tick runs: `test_card`, `quads_large`, each DX11 then DX12; not timing comparisons. Seed 42, hidden 800×600, 4 buffers, vsync off. Warmup 60 on + 60 in first mode, four blocks each 16 settle + 500 measured + 16 drain. Require intact frame sequences, measured S_OK Present, no measured allocation, matching submitted/presented snapshots when enabled, fixed workload/backend counters (including zero dropped instances) on measured statistics-on frames, and full measured raw sample coverage in tick jobs. Tick jobs must submit and present successfully on every frame. Require matching valid, non-disjoint raw and snapshot results with exact integer ns conversion: DX11 consumes one FIFO head at most per begin (eight slots, variable delay); DX12 delivers the prior use of the same slot exactly four begins later. Compare environment and counters across sessions separately.

**Analysis is separate, not implemented here.** Preserve the original per-backend, per-field rules. Six raw clock reads delimit begin, record (negative control), end before Present, Present and end after Present. `work` sums the four non-Present intervals; waits outside Present remain. Present is diagnostic, never overhead. Pair by scene frame: mean of two treatment blocks minus mean of two controls; per-run median M, secondary 20% trimmed mean and difference of block medians. Replicate by run, not frame. Report mean M, SD, 95% t interval, range and signs; examine within-block SD/MAD, spread of block medians and across-run A/A SD. A/A uses `0110` (`0011` drift diagnostic), interval containing zero and exact two-sided sign test not rejecting at 0.05. Check positive controls against calibration and requested ticks; require recovery within ±25% at the reported size. A/B on minus off, each order and each session separately before pooling: require intervals excluding zero in both orders and both sessions. Without every original validity and control criterion, report unresolved, not an overhead. The tick study checks raw timestamp frequency, lattice/GCD and conversion separately.
