# DX12 upload recording before Execute (P03-003.a)

These private controls check whether a failed recording stops **that backend's upload allocator/list pair** without stopping frames or queue flushes. They are separate from `flashgui_tests`.

**Current source (2026-12-22):** `_scratch/merge1/source` (`inputs.tsv` `3dc354ed…`), the source after Phase 3 slice 1a: 10 of 10 pass in Debug and Release with the transcripts of the recorded candidate unchanged. Run it like the candidate below; another frozen `_scratch/<label>/source` needs `--reviewed-inputs SHA256`. No red is expected here. **Hosted slice D** moved the draw loop and the pipeline description to `dx12_pipeline.*` ([hosted design](../../docs/hosted_rendering_design.md) §3.5, step 4). The anchors follow, and the frozen `_scratch/hosted-d/source` (`5db90376…`, `--reviewed-inputs`) gives the same result in every case, Debug and Release. So does hosted slice E and F (`_scratch/hosted-e/source`, `c2306be5…`), whose `dx12_custody.cpp` includes `dx12_hosted_inventory.h`: that header is copied beside the private custody, otherwise it would bring in the original one. The probe reads the prior image's descriptor from what the draw loop binds, not from `get_texture_srv`, so a source without that function builds and passes too. Slice 1b (`_scratch/slice1b-work/step7c`, `e1be345d…`) moved the wait of the library's own window in front of `prove()` and its texture release into a function; the anchors take the source before and after it, with the same results in Debug and Release on Windows build 26300.10251.

**Desktop:** `run.py` starts the workers through the [batch](../README.md#desktop) and needs an [agreed time slot](../../docs/testing.md#tests-that-touch-the-desktop). The workers are linked with the present test runner, not that of the frozen source, which also keeps them [off the graphics card](../README.md#graphics-card). All cases share one private desktop.

## Replay from the repository root

A fresh checkout lacks the ignored snapshots. The CPU suite needs all three; each native mode needs its matching snapshot.

`python -B tests\native_upload\test_run.py -v` runs 17 CPU tests of staging, pins, dispatch and transcript checks. Compiler and worker calls are mocked; no native execution.

For WARP use `cmd.exe`, x64 MSVC, `vcpkg_installed\x64-windows-static`, Verdana and both D3D12 and DXGI debug layers. Run each command separately under tool lock **gpu** in an initialized prompt. Use a **new** output directory per invocation. Check each exit before continuing; both full `--before` runs intentionally exit 1.

```bat
call "%ProgramFiles%\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat"
python -B tests\native_upload\run.py _scratch\night2\source --configuration Debug --before --out _scratch\upload-replay\before-debug
python -B tests\native_upload\run.py _scratch\night2\source --configuration Release --before --out _scratch\upload-replay\before-release
python -B tests\native_upload\run.py _scratch\upload-candidate\source --configuration Debug --out _scratch\upload-replay\candidate-debug
python -B tests\native_upload\run.py _scratch\upload-candidate\source --configuration Release --out _scratch\upload-replay\candidate-release
```

`cl` builds an instrumented worker. Each case gets a fresh process and external WARP host. `--case NAME` selects one; `--build-only` runs none. Check `summary.json`, `summary.sha256`, `compiler.log` and case logs. Require `stage=complete`, compiler exit 0, exact ordered transcripts and object identities, no skips or unrun cases. Launcher 3 means prerequisite skip; 2 means error, including unsafe stop (child 43), crash, timeout or unexpected evidence.

## Expected and recorded per configuration

| Mode | Child results | Launcher | Queue proofs / exact readbacks |
| --- | --- | --- | --- |
| `--before` | 2 passed (0), 4 red (42) | 1 | 124 / 8 |
| Candidate | 10 passed (0) | 0 | 428 / 36 |

- `healthy` and `update_only` pass in both. Candidate also rejects invalid width before recording. Skipping `UpdateSubresources` to return zero with one successful cleanup Close leaves the pair reusable. Retry succeeds; both images draw.
- `allocator_reset`, `list_reset`, `normal_close`, `cleanup_close`: upload 6 returns an empty handle without Execute, Signal, wait, SRV or texture publication. On `night2`, the retry hits `would_reuse` **before** native allocator Reset (not actual reuse or clean teardown). Candidate injects during frame 2 with stats off, not idle. The first stage/HRESULT sticks before diagnostics. Six image retries and two uncached font attempts stop before native allocation; atlas maps roll back. Prior pixels, discard, forgotten end, flush and size-only resize are checked. Active initialization does not clear the stop.
- Candidate only: `startup_vb`, `startup_ib`, `startup_white`, `startup_transparent` fail uploads 1–4 respectively at allocator Reset, normal Close, list Reset and cleanup Close. Initialization unwinds unpublished. All eight terminal cases require destruction, a fresh backend with a distinct pair on the surviving host, a new image draw and clean teardown.

## Safety and provenance

The probe omits the selected Reset (`E_FAIL`) and masks only successful native Closes (`E_FAIL`, except candidate cleanup: `E_INVALIDARG` after skipped Update). Guards check identities and order before reuse, issue or publication. A separate later Signal on the same DIRECT queue, bounded poll, exact non-sentinel reread and live-device check cover each real Execute and ordinary Signal while owners live. These serialized software controls do **not** induce driver failures, slow waits or loss, or prove retirement after uncertain execution. A false upload result alone does not prove non-issue.

Original ignored bundles: `_scratch/upload-red/` and `_scratch/upload-green/`. Each contains `debug/`, `release/`, `check.md`, `MANIFEST.sha256` and `controls/tests/`. See `_scratch/upload-recording/final.md` for independent GPU review. The original red used the archived before-only scripts, **not** today's dual-mode [launcher](run.py). For historical classification use the matching archived controls and recorded child exits. Do not run archived scripts in place: they derive the project root from their location. A current `--before` run is new evidence.

[Before pins](../native_resize/run.py) cover 105 inputs; [candidate pins](run.py) cover 107. Both check `inputs.tsv`, every row and both fresh x64 `flashgui.lib` SHA-256s. Never repin on drift. For a separate candidate [verify_clean](../../tools/verify_clean/README.md) build only, use `_scratch/<new-label>/source` with the identical candidate manifest and append `--reviewed-archives DEBUG_SHA256 RELEASE_SHA256` to each invocation. Require independent review of build provenance, logs and both lowercase digests. Use `--build-only` in separate fresh directories and recheck staged guards before GPU launch. `--reviewed-archives` checks supplied hashes, not provenance; this is new evidence, never a frozen replay or a `--before` option.
