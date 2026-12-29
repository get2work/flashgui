# Standalone DX12 resize controls (CPU only)

Opt-in controls for [P03-003.b](../../docs/roadmap.md#p03--contexts-generations-and-gpu-retirement), separate from `flashgui_tests`. [prepare.py](prepare.py) checks whole source hashes (checkout CRLF normalized) and extracts selected C++ bodies by unique anchors. The driver exercises context release/recreate, renderer begin/abandon, window size handling, backend resize, retry and byte accounting, **not** the linked library.

The fixture supplies context wiring, a two-buffer swapchain, device, command objects, immediately completing fences, client sizes and a retry clock. Allocation sizes and retained pressure are synthetic; the latter sets a comparison value, not a second live context. No window, GPU, submission or Present. These checks do not establish native synchronization, pixel correctness or a production fix.

The baseline uses the checkout renderer. Managed target swaps, producer clears and target submissions abort the fixture; frame statistics are disabled. Paired runs compile separately pinned v2 renderer bodies for the candidate and its mutations, not the baseline. Neither path tests hosted rendering.

## Run the checkout baseline

Use Python 3 and an x64 Visual Studio Native Tools command prompt with the Windows SDK. Start at the repository root. No candidate or Git history required.

```bat
python -B tests\resize_behavior\test_prepare.py -v
python -B tests\resize_behavior\prepare.py --out _scratch\resize-example
cd _scratch\resize-example
call build.cmd Debug && Debug.exe
call build.cmd Release && Release.exe
```

Stop if preflight, preparation or a build fails. Use a new output directory below `_scratch` each run; build each configuration once there. The staged batch file rechecks inputs against the checkout, compiles C++17 and requires `dumpbin /dependents` to list only `KERNEL32.dll`. Read the two executable exits separately.

## Read the results

- **Exit 1, baseline only:** `green=2 expected-red=12 unexpected=0` in both Debug and Release. `before/normal` and `before/backoff` pass. Each `RED` must match the exact first failed check below. `before/heap_failure` is **UNREACHED**, not a red: the baseline has no replacement heap call. Candidate and mutation checks are also unreached.
- **Exit 0, paired only:** `green=25 expected-red=41 unexpected=0` in both configurations. This adds 23 candidate passes and 29 expected failures from [single-site mutations](mutations.py). To reproduce, add `--candidate _scratch\candidate` to preparation with a fresh, separate output. This requires the separately supplied reviewed v2 tree at that path (exact 129-file inventory, paths and bytes). It is not bundled or available for download.
- **Executable exit 2:** unexpected result, including a different first failure or a false green. Compare `expected` and `observed` in [driver.cpp](driver.cpp) output. A hard guard abort (e.g. a leaked fixture object or unexpected wait) is a separate error, never an expected red.

| `before` case | First failure | `before` case | First failure |
|---|---|---|---|
| `refused` | `extra-flush` | `latch_only` | `same-latch` |
| `deadline_only` | `readmission` | `pending` | `pending-repeat` |
| `held_refusal` | `refused-cache` | `stale` | `early-stale` |
| `nested` | `nested-cache` | `late` | `prefix-write` |
| `liability` | `excess-stop` | `growth_late` | `growth-prefix` |
| `growth_refused` | `refusal-flush` | `resize_failure` | `fallback-prefix` |

## Five growth and refusal checks

[Cases](cases.inc) start at 800×600. A is 1024×768; C is 1280×960. Times are simulated milliseconds. A baseline red stops that case before later assertions.

| Case | Required behavior |
|---|---|
| `growth_late` | Resize to A succeeds but `GetBuffer(1)` fails. Drop temporary buffers without RTV writes, retain A's charge and the replacement heap. Skip at 49; retry and bind a fresh generation at 50 without readmission or another heap. |
| `growth_refused` | After the same failure, request C at 10. Refuse only the C−A byte delta once under retained pressure. Skip that frame, reacquire A on the replacement without another flush or resize, keep C cached and bind A later without the old retry. |
| `heap_failure` | Replacement returns `E_OUTOFMEMORY` and null. Undo overlap in total and descriptor bytes; preserve the old heap and targets without resizing. |
| `resize_failure` | `ResizeBuffers` fails after replacement. Undo growth before `GetDesc1`; reacquire the unchanged generation on the replacement. Both rollback cases return true, bind old targets at 49 and retry A with fresh admission and heap at 50. |
| `held_refusal` | Clear only the size latch, without releasing targets. Context recreate passes zero dimensions, resolves A and rejects growth once. Return true with old targets and A cached. Restoring room must not trigger a retry, flush, acquisition, heap creation or resize. |
