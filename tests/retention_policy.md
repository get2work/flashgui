# Retention policy controls (CPU only)

Executable controls for the retention rules proposed in [dx12_completion_design.md](../docs/dx12_completion_design.md) (P03-001.b / P03-004). They exercise a **simulated policy model**, `retention_policy.h`, driven by scripted operations and fixed inputs. **No FlashGUI renderer, backend, D3D device, fence, event, swapchain, window or GPU runs.** Passing proves only that the model denies, accepts and counts as the scripts expect. It is not evidence about native behavior, drivers, hardware or performance, and not design approval.

Implemented here: model, 17 cases, build and mutation drivers. **Not implemented and not shipped:** any production ticket, lease, quota, retention or checked-result code, public API, ownership change or budget. The design stays on HOLD; see [handoff](../docs/handoff.md) and [roadmap](../docs/roadmap.md).

## Files

| File | Role |
| --- | --- |
| `retention_policy.h` | Model `c_authority`: two entries, queues 5 and 6 on device 1, queue 7 on device 2, `apply(ticket, owner, action, point, grant)` returns `deny`, `accept`, `failed`, `pending`, `complete` or `terminal`. |
| `retention_policy_tests.cpp` | 17 `retention_*` cases. Each prints one `RETENTION key=value ...` line per operation, then asserts the expected decision. |
| `retention_policy.py` | Builds a private copy with `cl` and runs `--list` and the full trace. Needs an x64 Native Tools prompt. |
| `retention_mutations.py` | Edits the staged model once per variant and requires an exact, predicted behavioral failure. |

The two sources are also listed in `flashgui_tests.vcxproj` and its filters. Only XML parity was checked for the Visual Studio entries; **the solution was not built or run for them**.

## Run

From the repository root, in `cmd.exe`. The output directory must be new and under `_scratch`; an existing one is refused, so pick an unused `OUT` for each replay. Both drivers take `--configuration Debug` or `Release` (exact case).

```bat
call "%ProgramFiles%\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat"
set "OUT=_scratch\retention-replay-01"
python -B tests\retention_policy.py --configuration Debug --out %OUT%\debug
python -B tests\retention_mutations.py --configuration Debug --out %OUT%\mut-debug
python -B tests\retention_policy.py --configuration Release --out %OUT%\release
python -B tests\retention_mutations.py --configuration Release --out %OUT%\mut-release
```

Builds use `/std:c++17 /W4 /WX /permissive-`, `/MTd /Od` or `/MT /O2`. Each writes `summary.json` or `manifest.json` with SHA-256 of the inputs and outputs and fails if an input changed during the run. Logs are redacted of the repository path and user profile. A single case: `retention_policy.exe --case retention_loss`.

## What the cases cover

| Case group | Rule exercised in the model |
| --- | --- |
| `retention_setup`, `retention_unpublished` | Failed or unpublished setup stays teardown-only; unwind retains custody once (single transfer); no release or resize before transfer. |
| `retention_recovery` | Frozen prefix, same-queue direct recovery proof only, no admission until cleared. |
| `retention_limits` | Counter saturation is denied; at most 3 recovery attempts, then the entry stays frozen and retained. |
| `retention_destroy` | Unload request, handoff, slot free and replace in order with stale grants denied, including interrupted unload across resize. |
| `retention_loss`, `retention_device_*` | Sentinel or inconclusive reads are `failed`, never completion or loss; confirmed loss is terminal for every entry on the same device, not other devices; no new lease on a lost device. |
| `retention_events` | A registered event blocks disposal until its single matching delivery; an ambiguous event (wait failure, bad delivery) blocks it for good in the model, also after loss. |
| `retention_revoke_*`, `retention_host_replay` | Host proofs are bound to purpose and attempt, single-use, and revoked by new uncertainty; a consumed resize proof is not valid for shutdown. |
| `retention_quota` | Out-of-range requests and a full table are rejected; retained entries are never evicted; disposal and acknowledgement happen once; stale or repeated returns are denied. |

## Results (2026-12-21)

Primary evidence is the reviewed ignored `_scratch/retention-policy/{final-debug,final-release,mut-debug,mut-release}`. A later replay into new directories produced the same results. x64, same inputs:

| Check | Debug | Release |
| --- | --- | --- |
| Cases | 17 of 17 pass, 0 failed, 0 skipped | 17 of 17 pass |
| Trace | 604 operations; `trace.log` SHA-256 `5ade414a9aef84993b7abe51eb00ce88a4db7d2b256f201bbfb770435460a2cd` | identical bytes and hash |
| Mutations | 6 clean selected baselines pass; 17 of 17 variants rejected at the predicted check | same |

`dumpbin /dependents` on both executables lists `KERNEL32.dll` only.

**Mutation scope.** Each variant changes one expression in the staged header. The driver derives the expected trace from the clean one (same prefix, declared fields changed) and requires exit 1 with the exact failing line, so an unrelated failure or a no-effect edit is an error. 17 variants are a selection of rules, not all of them.

**Pre-fix regressions (Debug).** An independent trace review (`first.md` in ignored `_scratch/retention-review/`) found four High findings in the first model. Ten selectors pin them. Built against the first header (SHA-256 `4ae52c777679...`) all 10 fail; against the current header all 10 pass (ignored `_scratch/retention-regress/{red,green}`).

| Selector | Gap |
| --- | --- |
| `retention_unpublished` | A failed setup could release for resize before any transfer. |
| `retention_revoke_cleared`, `_release`, `_resize`, `_detach` | New inconclusive health left release, resize, recreate or disposal grants valid. |
| `retention_host_replay` | A consumed resize proof was accepted again at shutdown. |
| `retention_device_scope`, `_loss`, `_reservation`, `_events` | Loss was entry-local: a peer queue on the same device still began, drew, recovered or reserved. |

The Medium finding (trace realism) is covered separately: the final trace uses a reachable `2/2` target/observation for the failed-draw prefix, with the failed draw's slot point staying `1`, and a later-work rejection of that proof. It is not one of the ten pairs.

**Recovery and grants.** Recovery clearance admits cleanup only; drawing needs an explicitly successful recreation. A ticket and its grant are used together; a bare grant is not a credential (the model's identical bare grants on distinct generations are a known limit, below).

## Limits

- **Simulation.** Time, threads, COM, fences, events and removal are enumerations and counters. Concurrency, memory ordering and real `ID3D12Fence` or `ID3D12Device::GetDeviceRemovedReason` behavior are not modeled. The `UINT64_MAX` observation is a scripted sentinel.
- **Placeholder numbers.** Two entries, 8 to 12 bytes, 2 to 3 handles and 3 recovery tries are model constants for the scripts. They are **not** proposed budgets, deadlines, retry limits or an allowlist.
- **Fixed topology.** Two leases, three queues, two devices, one copy and one event per lease, a single texture slot sequence. Window, HWND and DirectComposition teardown, host notifications and unload/module custody are not modeled beyond one host-proof flag.
- **Rejected inputs are chosen.** The scripts cover the listed paths; paths not scripted are unexamined. Mutation rejection shows the listed checks guard their rules in these traces, not completeness.
- **No shipped contract.** No ticket, lease, status type, migration of `hosted_demo`, owner or ownership decision follows from these cases.
- **Independent re-review: PASS, scoped to the CPU model and negative controls only** (ignored `_scratch/retention-review/final.md`). It resolved the four High findings and the Medium one. It covers no real in-flight lifetimes, event reuse, removal, COM ownership or compositor teardown. **Production and transactional resize remain on HOLD; actual hardware evidence, production approval and the owner decisions in the design are outstanding.**
