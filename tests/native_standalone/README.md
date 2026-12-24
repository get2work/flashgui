# DX12 standalone fault controls

Private WARP workers for the mode where FlashGUI creates its own window, device and swapchain. They do two jobs:

- show what the pinned library does wrong today (**red baseline**);
- check a candidate for slice 1a or 1b of the [completion design](../../docs/dx12_completion_design.md) (**acceptance gate**), one step at a time.

`--step 1` and `2` are the steps of slice 1a. `--step 3`, `4` and `5` mean slice 1b after its budget, its recovery and its limits; each includes the cases before it.

A pass here is not the whole acceptance: the design also asks for reviews, the healthy suites and the other modes.

**Desktop:** `run.py` starts the workers through the [batch](../README.md#desktop) and needs an [agreed time slot](../../docs/testing.md#tests-that-touch-the-desktop). All cases share one private desktop, each has its own process. `--max N` takes only the first cases. `STOPPED` and exit 2 mean that the desktop or a device changed, not that a case is wrong.

## Replay

Repository-root `cmd.exe`, Python, x64 MSVC, `vcpkg_installed\x64-windows-static`, WARP, Graphics Tools (D3D12 and DXGI debug layers) and the ignored `_scratch\upload-candidate\source`. Choose a **fresh** root. Check each exit separately (no `&&`).

```bat
python -B tests\native_standalone\test_run.py
call "%ProgramFiles%\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat"
set "OUT=_scratch\standalone-replay-01"
python -B tests\native_standalone\run.py build _scratch\upload-candidate\source --configuration Debug --out %OUT%\build-debug
python -B tests\native_standalone\run.py run %OUT%\build-debug --out %OUT%\debug
python -B tests\native_standalone\run.py watchdog %OUT%\build-debug --out %OUT%\watchdog
```

Repeat with `Release`. `--case NAME` runs one case. `build` compiles with at most four `cl` processes, fewer if `PINNED_WORKERS` says so. Locks and the launcher for Python jobs: see the project's testing guide.

**A candidate:** a frozen `_scratch\<label>\source` with its own reviewed `inputs.tsv`, and the step it implements. Never the live tree.

**A tree with budgets needs `--step 3` or higher.** From then on a wait without a limit is red in every case, and `module_pin` expects the pin at the handover instead of at the failure. The library before slice 1b is therefore red in about 30 older cases there.

**Judge a step 2 tree with `--step 2` only.** Six cases expect different end states per step (`upload_signal_opened`, `upload_memory_opened` and the four `unwind_*`), so `--step 1` reports them red on a correct step 2 tree. The merged tree of 2026-12-22 contains step 2.

```bat
python -B tests\native_standalone\run.py build _scratch\<label>\source --reviewed-inputs SHA256 --configuration Debug --out %OUT%\build-new
python -B tests\native_standalone\run.py run %OUT%\build-new --step 1 --out %OUT%\new
```

| Launcher exit | Meaning |
| --- | --- |
| 0 | Every case passed or was a guard check. **Required of a candidate.** |
| 1 | Complete, with red or unreached cases. **The baseline result.** |
| 2 | Unsafe, timeout, crash, abort or assertion, unexpected evidence, changed file, incomplete run, or a broken stand-in that nobody noticed. Never a red. |
| 3 | A prerequisite is missing. |

## How it observes

- **No library source is edited.** All sources compile from a private, hash-checked copy with [seam.h](seam.h) force-included. It redirects the DXGI, D3D12, DirectWrite, event, wait, window, class, module and lock calls. [trace.cpp](trace.cpp) hooks the COM vtables and counts only references taken or dropped by library code. `copy.dll` holds a second linked copy.
- The launcher refuses a source that uses a native call the hooks cannot see (`census` in [run.py](run.py)).
- One file is exempt, `dx12_hosted_backend.cpp`, which records into a host's lists. In return neither it nor `hosted.cpp` is linked (`not_linked` in `build.json`), so a library window that reaches hosted code does not build. Every other file stays checked, the hosted headers too, because custody includes one.
- **Gated** means the test put a `Wait` on the context's own queue just before the chosen `ExecuteCommandLists`. Only the test can open it. A private fence, signaled after every issue, says what is still in flight.
- An object counts as in flight only if an unfinished command list really refers to it.
- **Refused objects** (`backend_object`, `renderer_*`, `startup_shared`, `budget_reused`): a recorded setup shows which place in the library allocates the object, by the return address of `operator new`. That place is refused in later setups. If it allocates more than one block the case is unsafe, and if a later setup never gets there it opens and the case is red.
- Each case is a separate process on a private, non-input desktop, so the user sees no window.

## What is judged

[expected.py](expected.py) is written from the design, not from a run. [judge.py](judge.py) compares every line of a log with it.

- **Fault site:** call, object kind, role, queue, public call, gate and pending work. A fault anywhere else is an error, not a result.
- **State:** each case prints `STATE` lines with everything the library still holds by kind and count, open events, windows, visible windows, classes, module references, quits, presents, checked pixels and blocked waits. The last one comes after all static destructors.
- **After a failure:** Signals, waits, registrations, Executes and Presents on that queue are counted and must stay 0 where the design says so.
- **Unknown events:** after a registration refused with `E_FAIL`, a failed wait or a wake without completion, registering, waiting on or closing that event is a finding, even when the fence has long passed ([5.3](../../docs/dx12_completion_design.md#53-event-delivery), [2.7](../../docs/dx12_completion_design.md#27-collecting-retained-entries)). `E_OUTOFMEMORY` leaves the event idle.
- **Fence values:** offering a value again whose Signal failed, and registering for a value that was never signaled, are findings ([5.1](../../docs/dx12_completion_design.md#51-proof)). Both hold in step 1 too, because collection already relies on them.
- **Device check in a proof:** `proof_*` let the fence pass and make the device report removal right after that read or wake, for an upload, a frame slot and a flush. With `--step 2` the traces of `healthy` and `exit_*` must also show the device being asked after every fence that has passed, before anything else happens.
- **Waiting in disguise:** after a failure, more than eight reads of one fence in one public call are a finding, and so is `Sleep` during teardown ([4.4](../../docs/dx12_completion_design.md#44-calls-by-state)). `Sleep` in a frame that draws nothing is allowed. Other ways to wait are refused when building.
- **Budgets** (from step 3): the log has the limit of every wait. The first wait of a call must get the whole budget, a later one what the slow waits before it left, and a wait that ran out leaves nothing. The tests use budgets of 2 and 4 s with waits of 0.3 s, so a busy machine does not decide.
- **Late wakes** (from step 3): registering, closing or releasing something while its wake is still owed is a finding ([5.3](../../docs/dx12_completion_design.md#53-event-delivery)).
- **`try_recover`** may send one Signal and nothing else: no wait, registration, Execute, Present or resize. `get_context_status` makes no native call at all.
- **Public results of a stopped context:** `is_device_lost()` only after a removal reason from the device, no credit in `texture_free_count()` for an unproven texture, no timestamps of the failed frame or a later one. Those of frames before it are allowed.
- **A stopped context** ([4.4](../../docs/dx12_completion_design.md#44-calls-by-state)): after an earlier failure with the gate closed, release, recreate, `post_present`, a resized window, images and fonts may not issue, wait, release, call `ResizeBuffers` or rasterize a glyph. Recreate and `post_present` may not make any swapchain call; elsewhere reading its description, index or buffers is allowed. A loaded font still measures.
- **Removal that only a call reports** ([4.1](../../docs/dx12_completion_design.md#41-three-separate-records), row 6): the context stops, `is_device_lost()` stays false, shutdown hands over without a drain. What is left of the object whose creation failed is free.
- **Healthy cases** draw and check exact pixels, and must match the recorded native call order. A difference names the first call. A missing `.trace` file is an error.
- **Later contexts** must open, draw and go away completely after nearly every fault.

Where the design leaves a choice, every allowed result is accepted: object numbers and fence values; when a closed window is destroyed; whether factory and adapter stay with a retained context; how many window classes exist; whether an EXE takes a module reference; where DirectWrite is released; one more fence read after a wait.

## Safety

- A guard runs **before** the native call. It prints `FINDING … native=not_called` and the case ends there.
- The test owns one reference to every tracked object until each queue that could use it is proven idle, so even a missed early release destroys nothing. `guard_missed_release` proves it. A mapped write is the exception, see limits.
- An `INFINITE` library wait on a closed gate opens it, is counted in `blocked`, and may take 10 s. For any other blocked call a separate thread opens every gate after 20 s and the process ends after 50 s. Both make the case **unsafe**, exit code 43.
- An abort or CRT assertion ends the worker at once with exit code 4 and a line in the log, without a dialog and without running destructors, in `copy.dll` too. It is **unsafe** whatever else the log says, never red or skipped.
- `run.py watchdog` provokes both watchdog ways and three crashes and records how each one ends.
- Every end opens the gate, reaches the proof value on the same queue and requires device `S_OK` and clean debug queues.
- Device removal is a WARP `RemoveDevice` in its own process, and only after all work was drained: WARP still runs queued lists afterwards. No TDR, no hardware adapter.

## Cases and today's result

*Today* is the pinned library, Debug and Release identical. The step is the one whose rules ask for the case. `--step 1` also runs the step 2 cases that pass today, because step 1 may not break them.

### Step 1 (55)

| Cases | What happens | Today |
| --- | --- | --- |
| `healthy`, `blocked` | two full lifetimes; five gated waits | green |
| `window_creation`, `window_binding`, `backend_object`, `renderer_object`, `renderer_member` | setup fails nine times at that point, then a context must work | green |
| `module_refused` | module reference refused | **needs a candidate**: today takes none |
| `ninth_context` | no window, `initialize` fails | red: opens |
| `close_idle`; `close_then_frame`, `close_open_frame`; `close_window` | `WM_CLOSE` idle; with later or open frames; with work in flight | green; red: Execute; red: `DestroyWindow` |
| `close_shutdown`, `close_restart`, `close_capture` | a message sent by `WM_CLOSE` shuts the context down, or restarts it at the same address | green |
| `shutdown_{signal,register,global}`, `shutdown_statistics`, `frame_custody`, `shutdown_interleaved` | failed shutdown flush: twice, by `render.reset()`, with timestamps, with a grown heap, with a context starting between the two resets | red: release texture |
| `sibling_healthy`, `sibling_shutdown` | the other context draws, resizes and shuts down while the first stays gated | green; red: release texture |
| `foreign_window`, `window_user_data`, `owner_ended`, `owner_reused` | retained window destroyed by others; user data refused; owner thread gone; its thread ID reused | red: release texture |
| `thread_reset` | renderer reset on a worker, window on its owner, nine times | green |
| `thread_destroy`, `thread_destroy_eight`, `thread_destroy_quit`, `thread_ended` | healthy context destroyed on another thread: GPU objects go, only the window waits for its owner | red: window call |
| `thread_destroy_failed` | the same with a failed Signal: transfers | red: release texture |
| `destroy_vetoed`, `destroy_failed` | `DestroyWindow` refused | red: window stays visible, no later retry |
| `memory_collected` | `E_OUTOFMEMORY`, then collection with two contexts starting inside it | red: release texture |
| `event_unknown`, `event_unknown_{wait,early}` | shutdown flush: registration refused with `E_FAIL`, wait failed, wake too early. The gate opens, the fence is proven, a new context starts: nothing is collected | red: release texture |
| `upload_{signal,register,memory}_opened` | copy finishes before shutdown. In step 1 normal disposal, but after `register` (`E_FAIL`, unknown event) everything stays, as in [10.2](../../docs/dx12_completion_design.md#102-slice-1a-step-1); in step 2 always handed over | red: release staging buffer |
| `unwind_{vertices,indices,white,transparent}` | startup upload and unwind flush fail | red: release staging buffer |
| `removed_signal` | lost device whose last Signal fails: released at shutdown | green |
| `mixed_windows` | DX11 legacy window next to an enrolled one | green |
| `module_copies`, `module_unload` | two linked copies; `FreeLibrary` with a live context | red: second copy refused; red: Signal while unloading |
| `module_exit_{legacy,context}`; `exit_{legacy,context}` | process exit with a DLL copy; with an EXE | red: Signal; green |

### Step 2 (87)

| Cases | What happens | Today |
| --- | --- | --- |
| `shutdown_{wait,early,sentinel}`, `unload_*` (six), `unload_{deferred,two}` | flush fails | red: release texture |
| `upload_{signal,register}`; `upload_{wait,early,sentinel}` | upload fails | red: release staging buffer; red: SRV published |
| `upload_framed`, `upload_framed_wait` | upload fails while a frame is open: that frame is not executed, signaled or presented ([4.2](../../docs/dx12_completion_design.md#42-closing-the-latch)) | red: release staging buffer; red: SRV published |
| `resize_*`, `release_*`, `recreate_*` (five each) | target flush fails: by itself, by public release, by public recreate | red: release back buffer |
| `slot_{wait,early,sentinel}`, `frame_{signal,statistics}`; `frame_retired` | slot comes round again | red: allocator Reset; red: release retired heap |
| `slot_register`; `slot_memory` | registration refused | red: registers the unknown event again; red: draws on |
| `upload_{wait,early}_opened` | copy finishes before shutdown, event unknown: everything stays | red: SRV published |
| `latched_wait`, `latched_initialize` | `wait_for_gpu` and `initialize` on a stopped context: returns at once; `false`, same renderer and window ([4.4](../../docs/dx12_completion_design.md#44-calls-by-state)) | red: Signal; red: returns `true` |
| `latched_{release,recreate,resize}`; `latched_present`; `latched_images`; `latched_fonts` | the same for public release and recreate and a resized window; `post_present`; load and unload; fonts | red: Signal; red: reads the swapchain; red: Execute; red: rasterizes |
| `present_removed`, `resize_removed`; `resize_{target,desc}_removed`; `statistics_{query,readback}_removed`, `load_{texture,staging}_removed` | `Present`, `ResizeBuffers`; `GetBuffer`, `GetDesc1` in a resize; creating a timestamp pair or an image reports removal, the device does not | red: reported as lost; red: drains; red: draws on |
| `startup_{buffer,staging,map}_removed` | the same for creating or mapping the second quad buffer at startup: no drain | red: drains |
| `proof_{device,slot,flush}_{read,wake}` | fence passed, then the device reports removal: upload, frame slot, flush | red: image published; red: removal not reported |
| `latched_removed`, `latched_removed_late` | the device goes after the context stopped, with and without another frame: noticed, released, a later context works ([4.4](../../docs/dx12_completion_design.md#44-calls-by-state), [6](../../docs/dx12_completion_design.md#6-device-loss)) | red: reuses a fence value; red: Signal |
| `startup_{vertices,indices,white,transparent}` | startup upload fails: no drain | red: release staging buffer |
| `thread_{destroy,reset}_latched` | another thread tears down after an earlier failure | red: Signal |
| `growth_lost`, `close_upload`, `lost_wake` (closes the unknown event), `removed_unlisted`, `two_contexts` | see [expected.py](expected.py) | red |
| `upload_exhausted` | the issue counter is at its limit, with a frame in flight: a copy that could no longer be signaled is not recorded or executed, its resources go, the context stops with `counter_exhausted` and is handed over ([4.1](../../docs/dx12_completion_design.md#41-three-separate-records), row 4) | **needs a candidate**: today counts nothing |
| `module_pin` | pinning fails | **needs a candidate**: today never pins |
| `module_pin_collected` | the same, then everything else of that context goes: its module reference stays ([2.5](../../docs/dx12_completion_design.md#25-module-lifetime)) | red: release texture |
| `slot_never`, `close_failed`, `removed` | nothing uncertain | green |

`signal`, `register`, `memory`, `wait`, `early`, `sentinel` mean: Signal refused, registration refused with `E_FAIL` or `E_OUTOFMEMORY`, `WAIT_FAILED`, `WAIT_OBJECT_0` without completion, a fence reading `UINT64_MAX`.

### Step 3: one budget for each call (30)

*Today* is the library as slice 1a left it.

| Cases | What happens | Today |
| --- | --- | --- |
| `sibling_present`, `sibling_signal`; `sibling_drain` | the device goes while a frame is open, or right after its Signal: no `Present`; both contexts release | red: presents; green |
| `slot_timeout`, `flush_timeout_{unload,release,recreate,resize,shutdown}`, `upload_timeout`, `upload_framed_timeout`, `startup_timeout_*` (four), `sibling_timeout`, `thread_reset_timeout`, `module_timeout`, `legacy_restart` | each wait runs out: stopped, handed over, pinned; a startup unwinds without a Signal; eight stops use up the entries | red: wait without a limit |
| `unload_twenty` | 20 unloads and a resize after a forgotten frame: one wait in the whole call | red |
| `budget_shared`, `budget_spent`, `budget_held`, `startup_shared`, `budget_reused` | waits of one call share its budget; a wait that ran out spends it; one that a debugger held costs nothing; the drain of a failed setup gets the rest; another thread takes the entry before that setup ends | red |
| `rearm_passed*` (five) | that wake never comes, but the new point passes meanwhile, for a frame and an upload: used without a registration, the event stays owed up to shutdown. A removed device is no such proof | red |
| `rearm_{late,withheld,upload}`, `shutdown_{late,withheld}` | the fence passed at the last look, the wake is still owed: awaited before the event is used again, handed over if it does not come | red |

### Step 4: recovery and status (50)

They need `try_recover`, so the launcher compiles them only if `flashgui.h` declares it. Today: **unreached**.

| Cases | What happens |
| --- | --- |
| `recover_{slot,polled}` | one Signal, any number of questions, back once it is proven, twice in a row |
| `recover_flush*` (four), `recover_upload*` (two), `recover_ring` | after each kind of failure: textures and bytes are returned once, no Signal if a point exists, no fence value twice |
| `recover_burned_*` (eight) | a Signal reported failure and arrives all the same, before or after the attempt: only a fresh value proves |
| `recover_signals`, `recover_signals_once` | every attempt fails: exhausted, never signaled again |
| `recover_{late_wake,unknown,refused,unlisted}` | a wake that is owed, one that is lost, an unknown event, an undocumented removal reason |
| `recover_{poisoned,poisoned_again,upload_poison}` | a failed frame list or upload list stays out of use for good, and each stop has its own attempts |
| `recover_{removed,healthy_removed}` | the device goes meanwhile |
| `recover_closed_*` (four), `recover_window_reset`, `recover_thread` | closed or destroyed window, wrong thread, open frame |
| `handover_pinned` | passes today: the module is pinned while the entry still is `active`, looked at inside the pinning call. With the message that follows every handover, the harness also checks in all cases that no wait scope is open any more |
| `recover_{same_size,resized,resize_flush,no_targets,release_flush}` | targets are kept, or rebuilt once |
| `recover_{fonts,unload_reload,statistics,calls,abandoned}`, `recover_reported_*` (seven), `module_recovered` | what was asked for meanwhile; timestamps; other calls; shutdown instead; removal that only a call reports; a DLL unloads again |

### Step 5: limits (18)

The test itself says how many bytes the retained entries hold, so most cases show without the new calls. Today: red, but `limit_overshoot` green and `limit_bytes*`, `limit_font_{raised,size,replaced,slots,starved}`, `retention_window_alive` and the last six unreached.

| Cases | What happens |
| --- | --- |
| `limit_{image,exact,retained,retained_setup,setup}` | refused before anything is created, exactly at the limit or one byte over it; frames, unload, recovery and shutdown go on |
| `limit_overshoot` | what stops over the limit is kept all the same |
| `limit_resize*` (three) | larger is skipped before the flush, once for each size; smaller works; released targets are rebuilt from the buffers that exist |
| `limit_{growth,statistics}` | the prefix is drawn; the sample is missing; both work again later |
| `limit_setup_steps` | one byte less than each step of a setup needs: nothing over the limit is ever created. The harness counts the bytes of the native objects itself |
| `limit_bytes*` (five) | the bytes a context shows equal those of its native objects through resizes in both directions, growth, timestamps and images, and after a refused enlargement that is rebuilt, with other sizes in between or minimized, or after `window.reset()` |
| `limit_font_raised` | the limit is raised while a refusal is being remembered |
| `limit_font_{size,replaced,slots,starved}` | a refused font is tried again once exactly its bytes are left, not for a little more room and not for every image that is replaced. A font that waits for a slot, or that real memory failed, is not lost beside it |
| `retention_window_alive` | the renderer is gone and somebody still has the window: no later setup collects it |
| `limit_font`, `limit_font_{retained,heap,unasked}` | rasterized once, and once more when its bytes are left, also if a huge image is refused in between |
| `limit_{extreme,entries}`, `retention_{stats,handover,window,reader}` | values near `UINT64_MAX`; the ninth context; numbers equal to what was handed over, read by another thread during disposal |

The 27 `guard_*` cases make the forbidden call themselves and prove that each guard fires first. They say nothing about the library.

Totals of steps 1 and 2: 164 cases, 20 green, 119 red, 3 unreached, 22 guards. With `--step 3`, `4` and `5`: 172, 225 and 268 passed, 27 guarded (the last with five `window_reset_*` cases: the globals lose their window before the renderer). The last one ran in full on 2026-12-23, Debug and Release, WARP 10.0.26100.10248 (`_scratch/slice1b-work/step7d`, `aa17085a…`). A step 1 candidate must reach **58 passed, 22 guarded** with `--step 1` and a step 2 candidate **142 passed, 22 guarded** with `--step 2`, each with exit 0, `not_run` 0 and its own `manifest` in `summary.json`. A run with `--case` can exit 0 too and accepts nothing. A red case stops at its **first** violation, so later rules in it are not reached today.

## Stand-ins

`build --control NAME` patches the private copy with [control.py](control.py). None is a proposed fix, and passing says nothing about a real implementation.

| Stand-in | Must |
| --- | --- |
| `step1`, `step2` | pass their step: the rules can be met together |
| `wrong` | fail: after a fault it keeps everything and never draws again |
| `drain` | fail: Signals and waits after a known failure |
| `exit` | fail: a static destructor releases what was kept |
| `thread` | fail: thread ID instead of identity |
| `shown` | fail: window of a retained context stays visible |
| `unknown` | fail: collects despite an unknown event |
| `nested` | fail: goes on after a nested shutdown in `WM_CLOSE` |
| `foreign` | fail: keeps a healthy context destroyed on another thread |
| `lost` | fail: keeps a lost device |
| `skipped` | fail: a failed or early wait counts as settled once the fence passes |
| `reused` (step 1) | fail: offers a value again whose Signal failed |
| `device` | fail: a passed fence is proof without asking the device |
| `answers` | fail: a stopped context still signals in `wait_for_gpu` and accepts `initialize` |
| `framed` | fail: executes and presents the frame in which an upload failed |
| `partial` | fail: asks the device for uploads only |
| `credit` | fail: counts an unproven texture as freed |
| `blamed` | fail: reports every wait without proof as a lost device |
| `deaf` | fail: never asks the device again once stopped |
| `stamps` | fail: reports timestamps that were never proven |
| `refused` | fail: goes on after `E_OUTOFMEMORY` for a slot |
| `polling` | fail: polls the fence before it hands over |
| `dropped` | fail: public release lets go of the buffers of a stopped context |
| `trusting` | fail: ignores removal that only a call reports |
| `touching` | fail: `post_present` and recreate read the swapchain of a stopped context |
| `unpinned` | fail: forgets that pinning was refused |
| `eager` | fail: a stopped context rasterizes a font |
| `resizing` | fail: a frame of a stopped context calls `ResizeBuffers` |
| `reading` | **pass** step 2: a frame of a stopped context reads the swapchain's description and index, which the design allows |

No stand-in counts issues, so `upload_exhausted` is left out for all of them (`counted` in [expected.py](expected.py)).

`caught` in [control.py](control.py) lists the cases that have to notice each one; a missed one ends with exit 2.

## Evidence (2026-12-22)

Ignored `_scratch/standalone-v6/final/` belongs to this version: both baselines and the correct stand-ins `step2` and `reading` in Debug and Release, and in Debug the broken stand-ins that call a stopped context (`touching`, `resizing`, `dropped`, `eager`, `answers`, `polling`) and the reviewer's copy described next. `MANIFEST.sha256` covers everything except object files; its digest is `018dbaa81ad45975399a65be6699636d165e536164465c4a64a8888a6777a96e`. `_scratch/standalone-v6/installed/` has the merged tree in both configurations, run with the installed files. The previous version differs only in refusing every swapchain call of a stopped context.

Its evidence in ignored `_scratch/standalone-v5/final/` still stands for everything else: builds and logs of both baselines, the correct stand-ins and the candidates below in Debug and Release, the watchdog, and a reviewer's copy of `slice1a-step2` with six departures that the previous version had passed, whole and one at a time. The broken stand-ins ran in Debug, only the cases listed in `caught`. `MANIFEST.sha256` covers everything except object files; its digest is `c24c9d4816f9eedae2f12e3cb1a4fc6d9a7982369b32cc092ed858fd4af3aa22`. Baseline logs and traces are byte-identical between Debug and Release; `dev3/record-*` has the three sweeps they were recorded from.

| Input | Pin | Result |
| --- | --- | --- |
| `_scratch/upload-candidate` | `1a848878…`, 107 files | as in the tables above |
| `_scratch/slice1a-step1d` | `ea163bc6…`, 109 files | `--step 1`: 58 of 58 green |
| `_scratch/slice1a-step2` | `a663e237…`, 109 files | `--step 2`: 135 of 141 green. Red: `resize_desc_removed`, `statistics_*_removed`, `startup_*_removed` |
| `_scratch/slice1a-step2b` | `a6799f19…`, 109 files | `--step 2`: 140 of 141 green. Red: `startup_map_removed`, to be fixed in the merged tree |
| `_scratch/merge1` (merged tree) | `3dc354ed…` | `--step 2`: 141 of 141 green, 22 guarded. `--step 1`: 52 green and the six expected red above. Accepted on 2026-12-22 |

**`upload_exhausted`** was added with hosted slice D. Evidence in ignored `_scratch/hosted-d0/a1-final/`, Debug and Release: `_scratch/merge1` 141 of 142 green with `--step 2`, red only in this case (`execute counter_exhausted during load, work=pending`); `_scratch/hosted-d` (`5db90376…`) 142 of 142, 22 guarded, exit 0. A copy of slice D that resets the allocator before it checks the counter is red too (`_scratch/hosted-d0/a1/mutant`).

**Hosted slices E and F** (`_scratch/hosted-e/source`, `c2306be5…`): 142 of 142, 22 guarded, exit 0, Debug and Release, as is slice D with the same harness (ignored `_scratch/hosted-e-tools/standalone/`). Four altered copies are refused in both configurations (`_scratch/hosted-e-tools/mutants/`): `CopyTextureRegion` added to `dx12_custody.cpp` or to `dx12_hosted_inventory.h`, a library window that creates the hosted backend, and a context whose shutdown calls a function of `hosted.cpp`.

The older `_scratch/standalone-final`, `-v2`, `-v3` and `-v4` stay as they were; their case tables are smaller. `live_drift` in `build.json` lists live files that differ from the pinned copy. Never repin on drift. [baseline.json](baseline.json) and the three `.trace` files are recorded from the pinned library; change them only together with the harness, after three identical runs.

## Limits

- Gated work is queued, **not executing**. This proves order, ownership and lifetime, not behavior during a shader's memory access.
- WARP and injected results do not show real driver failures, hangs, hardware timing or driver memory use.
- **Siblings:** the cases judge what the *library* waits for. WARP itself also stalls when an object is destroyed while another queue is gated, before and after slice 1a. The test's own references put that destruction off, so it does not show here.
- `Present` returns `DXGI_STATUS_OCCLUDED` on the private desktop, so nothing here covers visible output, vsync, a blocking `Present` or the compositor.
- A mapped-heap rewrite is found at the next observed call, after the CPU write; the queue is still closed and the bytes are restored first.
- In flight ends at the test's proof. That a library releases without its own proof shows only through the counters and the inventory.
- Use after free is detected for the `c_window` object only: writes, and in `recover_window_reset`, `limit_bytes_window_reset` and `window_reset_*` reads too.
- **Time is simulated** from step 3 on: a wait that runs out returns at once. `context_wait_timeout_dx12` and `context_recovery_dx12` in `tests/context_tests.cpp` use the real clock and a queue that really stands still.
- That Windows does not count the time a debugger holds the process is not tested here, only that the library charges nothing for it.
- `retention_reader` can only find a torn read if the threads happen to meet.
- A wait scope that is still open at the handover inside a failed `initialize` is not a finding, that scope outlives what it unwinds.
- `owner_reused` simulates the reused ID; Windows cannot be made to reuse one.
- `module_exit_*` see calls through the seam and the COM hooks. Another call into the system from a destructor would go unnoticed.
- The device check uses a simulated reason. For a flush it is provoked through an unload only; release, resize and shutdown show it only in the healthy trace.
- Reading a mapped timestamp is no call. It shows only if the library reports the value.
- A shutdown that spins on a clock without reading a fence or calling `Sleep` would go unnoticed.
- `E_OUTOFMEMORY` is not provoked for public release, public recreate and resize.
- Reported removal is always `DXGI_ERROR_DEVICE_REMOVED`. A failed `Map` for an image cannot be judged: `UpdateSubresources` hides its result.
- `latched_fonts` sees glyphs only through `IDWriteFactory2::CreateGlyphRunAnalysis` and needs Segoe UI. Whether a refused font is remembered as a failure shows in `recover_fonts`.
- No public call brings a counter near its limit, so `upload_exhausted` writes the issue counter itself, the only case that touches a private member. The same limit for a frame, a flush and the fence values is not judged.
- Not covered: text atlases, `Reset` failures, more than one unknown event, two threads inside the library at once.
