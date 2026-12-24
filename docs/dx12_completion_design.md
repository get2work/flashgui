# DX12 completion and retention design (P03-001.b, P03-003.b, P03-004, P03-007)

**Status (2026-12-21 20:40): the independent architecture review and GPU safety review both returned PASS WITH NOTES for starting slice 1a. This was the third round; the first two failed, and their findings are in [§12](#12-review-findings). Neither result makes a material change to the owner's decisions. Slices 1b onward keep their entry gates.**

**Implementation: slice 1a, both steps, accepted on 2026-12-22 (local evidence, WARP only). Slice 1b accepted on 2026-12-23 ([limits](handoff.md#slice-1b-cpu-cost); mainly WARP evidence, short runs on one graphics card).** The standalone evidence is mainly from WARP, with short [runs on one graphics card](handoff.md#first-graphics-card-run). No real device removal or visible window was tested, and no performance beyond that CPU cost. The [benchmarks/controls](../benchmarks/controls/README.md) pin is renewed: staged and built, not started. The owner accepted the [completion decisions](dx12_completion_decisions.md) on 2026-12-21, with refinements to decisions 5 and 6.

**Conditions from the final reviews:**

- Callback teardown is serialized, and destruction on the wrong thread unlinks the binding list.
- Enrolled windows use a module-specific class identity.
- Each context holds its own root signature reference, although D3D12 returns one shared object.
- Healthy sibling shutdown is tested while the other context is still gated.
- Before 1b, check removal before `Present`: after device removal, a peer's `Close` and queue `Signal` still returned `S_OK` with the fence at `UINT64_MAX` (WARP evidence, ignored `_scratch/review-design-gpu/warp_peer.log`).
- Before 1b, an ending budget scope must not touch an entry that was reused (met by [5.4](#54-one-budget-per-call-slice-1b): the entry cuts the link first).

This replaces the version with SHA-256 `3353129294a9b3388f0c498a5562996b380fc99b18e379202fe6000346157715`. [§12](#12-review-findings) maps every finding to its resolution. Statements about current code refer to these files in `flashgui/` as they were before slice 1a:

| File | SHA-256 |
| --- | --- |
| `dx12_backend.cpp` | `31d0c1c92dfdb1e305f25b60c27c80aa1199cf3a870c3848954a127b1e929c7a` |
| `dx12_backend.h` | `608ff1dd246080750871da474c91f405d9e019f11ea28eb33b04e0b8225d0e59` |
| `dx12_frame_resource.h` | `b962cf214104e2e558f31c20ae5c9cc9feff8ff61ef58400a414df9d7bee6194` |
| `window.cpp` | `1f0022d52384eee15b952fb4369df42da30d6fe2e7f636e56ab9f802a87d74b8` |
| `flashgui.cpp` | `25623d71bcbb7cc64457c581a290dd689c629000e020c7fc9116824f7e2d6fbc` |
| `renderer.cpp` | `d1c4856ee9139868864d8630c41233b1841b23470572b4f944c97d433c348f94` |
| `fonts.cpp` | `71e7f31fd2ab044cd442c66cde5c9d3bb30094dcef0131f77051a7b07499be80` |
| `fonts.h` | `a9afd35d32c28fcbb1c365e31cd8b9cfc73ed8af3d214dab27f00376728980a8` |
| `include/flashgui/renderer.h` | `ec638299df531b4e4e886b61827b1f387ed401cf434d4fc7dc54eb87998f78a8` |

## 0. Against the owner's decisions

**No material change is proposed.** These costs follow from the decisions and should be visible to reviewers:

| Decision | Cost or limit |
| --- | --- |
| 5, aggregate limit | It is an **admission threshold, not a ceiling**. The default is 1 GiB, but the worst case stays 8 x 512 MiB = 4 GiB ([§3](#3-limits-and-accounting)). |
| 6, bounded waiting | FlashGUI bounds its own waits. Time inside `Present`, `ResizeBuffers`, allocation or a driver is not bounded. |
| 6, 5 seconds | Windows calls a window [not responding](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-ishungappwindow) after about 5 s without message processing, so one full timeout can reach that. |
| 3, unload protection | A DLL with an enrolled context stays loaded until that context is shut down, even while healthy ([§2.5](#25-module-lifetime)). |
| 3, unload protection, from slice 1b | **Refined, the owner has to know:** a stop that can still recover no longer pins the DLL at once. Its entry keeps an ordinary reference, which has the same effect, and pins when unproven work is handed over ([§2.5](#25-module-lifetime)). |
| 4 and 7, retention | D3D12 has [one device per adapter](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-d3d12createdevice), and creation fails while a removed device is referenced. An unlisted removal reason is retained. So is work that was unproven at shutdown and whose owner thread has ended since. Either can block that adapter until exit ([§2.2](#22-entries), [§6](#6-device-loss)). |

## 1. Scope and terms

DX12 only; DX11 is unchanged. Modes are **enrolled** one at a time ([§9](#9-slices)). In a mode that is not enrolled, **behavior is preserved**, including its risks; [§9](#9-slices) says how that is checked.

| Term | Meaning |
| --- | --- |
| **Issue** | An `ExecuteCommandLists` or owned `Present` call, counted in `m_last_issue` as soon as it returns, whatever it returned. |
| **Committed point** | A fence value whose `Signal` returned `S_OK`, plus the last issue it covers. |
| **Proof** | The strict test in [§5](#5-proof-waits-and-events). Nothing else is completion, least of all a timeout. |
| **Inventory** | Every native object the GPU, a fence or the window system may still use for one context. |
| **Entry** | A fixed slot in this library copy that accounts for one inventory and its window until final disposal. |
| **Owner thread** | The thread that reserved the entry, identified by a value Windows does not reuse ([§2.2](#22-entries)). |
| **Orphan** | An entry whose owner thread has ended. |
| **Latch** | The per-context admission state. Once it leaves `healthy`, the context stops issuing GPU work and keeps its inventory. |

## 2. Custody

### 2.1 Inventory

New private files `flashgui/dx12_custody.h` and `.cpp`. `s_dx12_inventory` is a move-only struct with what `c_dx12_backend` owns today: device, queue, `own_swapchain`, back buffers, heaps, textures, root signature, PSO, quad geometry, frame resources with retired heaps, upload objects and timestamp samples. It adds:

- one pinned-copy record: destination, staging, issued flag;
- a pending-destroy bit per texture slot;
- `m_last_issue` and the newest committed point;
- per fence: the highest value ever reserved, kept apart from the last committed value;
- from slice 1b, per frame slot: up to which reserved value its work is known to be done, whatever the fence shows.

`c_dx12_backend` derives from it, so member names stay. Transfer is one `noexcept` move of that base into an empty inventory allocated at reservation. Nothing the GPU references depends on the C++ object's address. Both raw event owners (`fence_event`, `upload_event`) are exchanged on move, so each handle has exactly one owner. `s_frame_resource` becomes move-only; vector relocation then moves instead of copying, with no change for other modes.

### 2.2 Entries

One table per linked library copy: eight entries in constant-initialized storage with raw pointers, so **no static destructor releases anything**. One `SRWLOCK` protects phases and counters. It is never held across a D3D, DXGI, window, module or logging call. A steady-state frame never takes it.

| Phase | Holds | Collectable |
| --- | --- | --- |
| free | nothing | – |
| reserved | module reference, empty inventory, handle count, window record | no |
| active | the backend uses the inventory | no |
| **detached** | the backend is gone; what it left, possibly nothing, is in the entry; the window has **not** been handed over | **no** |
| retained | what remains: any of inventory, unsettled event handles and window | by the owner thread only |
| **disposing** | as retained, claimed by one disposal | **no** |

An entry becomes free only when **nothing** remains. An empty inventory alone is not enough: unsettled handles (event-only) or a surviving window (window-only) keep the entry.

**Owner thread.** Reservation stores the calling thread's identity: a LUID from [`AllocateLocallyUniqueId`](https://learn.microsoft.com/en-us/windows/win32/api/securitybaseapi/nf-securitybaseapi-allocatelocallyuniqueid), which `c_resources` already uses for its owners. It is unique until Windows restarts. A [thread ID](https://learn.microsoft.com/en-us/windows/win32/api/processthreadsapi/nf-processthreadsapi-getcurrentthreadid) is unique only until its thread ends, and `HWND` values are reused too. The LUID lives in a plain `thread_local` integer without a destructor and is allocated at the thread's first enrolled setup; if that fails, setup is refused.

- Only a thread with the stored identity may dispose of an entry or use its `HWND`. Any other thread skips it. No code needs to know whether the owner is still running.
- **Teardown on another thread.** The [current contract](resource_lifetime.md) binds standalone windows to their owner thread, but lets the renderer be reset on another one. So the backend half ([§2.3](#23-handover)) works on any thread, as today: a healthy context drains there and, once the drain is established and no event is unknown or unsettled, releases its GPU objects there. Confirmed loss releases them too. **Only window calls and the entry itself stay bound to the owner thread.**
- If completion is not established, because the drain failed or, from step 2, a failure was latched before, everything moves to the entry without a further Signal, wait or release of the inventory, on any thread.
- If the window half also runs on another thread, for example in an EXE's static destructors after its render thread ended, it only disconnects the record. The entry stays with the window until the owner thread's next collection.
- **What the user sees then:** the window **stays visible** and is no longer drawn. Its close button hides it if the owner thread still dispatches messages. Only the owner thread's next enrolled setup destroys it and frees the entry. Without one, each such teardown costs one of the eight entries. If the owner thread has ended, Windows removed the window with it, but the entry stays until exit.
- **What the host must do:** run `context.shutdown()`, or with the globals `window.reset()`, on the owner thread. Only `render.reset()` may run elsewhere.

**Orphans** stay as they are until process exit. Each one uses one of the eight entries for good, keeps whatever GPU memory and event handles it still holds, and keeps counting them towards the retained limit. After device loss its references can also prevent a new device on that adapter until exit. Hosts avoid this by shutting down on the owner thread and keeping that thread alive while entries are retained.

### 2.3 Handover

1. **Reserve.** `initialize_renderer` creates a move-only guard before `c_window`. If window construction or backend allocation throws, no backend destructor exists; the guard then returns the reservation and module reference, unless a window still exists.
2. **Create the window.** The enrolled `c_window` passes the entry's window record as creation parameter, and `WM_NCCREATE` stores its address as user data. If that fails, creation fails, as today. It is the **only** `SetWindowLongPtrW` call; no later step needs one. A constructor that throws disconnects the record first.
3. **Attach.** The guard moves into the constructed `c_window`, which outlives the backend in every existing path: `c_context::shutdown`, `render.reset()` then `window.reset()`, implicit destruction and unwinding in `initialize_renderer`.
4. **Backend half.** On whichever thread calls it, `c_dx12_backend::shutdown()` either disposes of the inventory or moves it, together with any unsettled event handles, then sets `detached`. While an event is unsettled on a live device, including unknown delivery, the **whole** inventory is moved and retained. Event-only disposal, releasing the D3D objects and keeping only the handles, is for confirmed loss only ([§5.3](#53-event-delivery)). A second call does nothing. If `m_last_issue` is 0, nothing was submitted and the inventory is released directly. A transparent window (`s_window_desc::m_transparent`, 2026-12-23) presents through a DirectComposition visual: the root is detached and committed and the three composition objects are released right before the inventory moves, so a retained swapchain is no longer shown by any window. *Not run yet, needs its own review:* [8.2](#82-composition-slice-4).
5. **Window half.** `~c_window`, in this order: disconnect the record; on the owner thread only, hide the window if GPU objects remain, otherwise destroy it (on another thread it stays as it is, [§2.2](#22-entries)); set `free` if nothing remains and this is the owner thread, otherwise `retained`. This happens **exactly once**, and no other context can collect the entry before it ends.

An unpublished failure unwinds through steps 4 and 5 before `initialize` returns `false`, so no visible orphan window remains. The gap between `render.reset()` and `window.reset()` shows the window, as today.

**Window record.** Each entry contains one record in the same static storage: the `HWND` and an atomic pointer to the `c_window`. The module reference keeps that storage mapped. Each entry has its own window class and class procedure, so the procedure knows its record without reading the window, and the record knows its window by `HWND`. The record's address in the window's user data is only compared, never followed. DX11 windows keep `hk::window_procedure` and its user data routing.

- **Connected:** messages go to the `c_window` as today.
- **Disconnected:** `WM_CLOSE` only hides the window, which is safe because the procedure always runs on the owner thread. The rest goes to `DefWindowProcW`. Messages that hiding or destroying sends synchronously can therefore not reach a dying `c_window`.
- `WM_NCDESTROY` clears the `HWND`. It is **not guaranteed when the owner thread exits**: a WARP probe (`_scratch/review-design-gpu/warp_owner.log`) saw the window disappear without it. The stale value is harmless, because only the owner thread may use it.
- Before any window call, the owner thread checks that the window's user data is still the record's address. If not, it makes no call.

**The window counts as gone only when the record has received `WM_NCDESTROY`**, not when `DestroyWindow` returns. If `DestroyWindow` fails, or a [CBT hook](https://learn.microsoft.com/en-us/windows/win32/winmsg/cbtproc) vetoes it, the window is hidden and the **entry, record and module reference stay**; the next collection pass tries again. A record is reused only together with its entry, so never while a window can reach it.

### 2.4 Standalone close

From the first issue, `WM_CLOSE` no longer destroys the window. It:

1. sets a permanent closed flag, so `begin_frame` skips and an **already open frame is discarded** at `end_frame` instead of executed and presented;
2. hides the window and stops forwarding its input;
3. sets the public `handle` to `nullptr`; the window record keeps the value. The current destroy path also leaves it null, so `is_window_alive()` and existing loops behave the same;
4. runs the existing `detach()`, which posts `WM_QUIT` only for the sole legacy window on that thread.

The record stays connected, because `c_window` is still alive. The closed flag is separate from the latch: **recovery never clears it**, shows the window or resumes frames.

Since 2026-12-23 closing also hides the windows that it owns (`s_window_desc::m_owner`), and a window that is destroyed by its owner, the message hook or the program sets the same flag at `WM_NCDESTROY`. Before that the next frame was still executed and presented to it.

The window is destroyed by step 5 of the handover. A host that saved its own `HWND` sees `IsWindow` stay true until then. DX11 windows keep immediate destruction.

### 2.5 Module lifetime

FlashGUI registers its window class on the EXE's instance (`flashgui.cpp` passes `GetModuleHandleW(nullptr)`), while the procedure can live in a DLL. Classes are [not unregistered when a DLL unloads](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-unregisterclassw). Therefore:

- **Before class registration**, reservation takes an ordinary module reference with [`GetModuleHandleExW(FROM_ADDRESS)`](https://learn.microsoft.com/en-us/windows/win32/api/libloaderapi/nf-libloaderapi-getmodulehandleexw). If that fails, setup is refused.
- The reference is released as the last disposal step, after the window is gone and class unregistration was tried. It is kept if unregistration fails, except when another window of the class exists or the class is already unregistered.
- The module is also pinned: on rows 1–5 when the latch closes, and whenever an unproven inventory is handed over ([§4.2](#42-closing-the-latch)). A context that recovers leaves no pin, and until then its ordinary reference keeps the DLL loaded. Slice 1a pinned on row 6 as well, because nothing recovered. **If pinning fails, that entry never releases its ordinary reference**, which has the same effect.
- **Releasing its own reference is safe only while the host holds another one.** The host must keep its own reference until the FlashGUI call, and any DLL code that made it, has returned. Otherwise the running code can be unmapped. `public_api.md` must say so.
- While any entry is in use, `FreeLibrary` cannot unload the DLL, so its static destructors can find an enrolled context only at process exit.
- Apart from that case, initializing, shutting down or destroying a context is unsupported in `DllMain`, in any other code under the loader lock and in `thread_local` destructors. A context must not be `thread_local`.

**DLL at process exit.** Static destructors then run under the loader lock, after the other threads were ended. Microsoft [advises](https://learn.microsoft.com/en-us/windows/win32/dlls/dllmain) leaving cleanup to the OS. An early return from `shutdown()` is not enough, because C++ still destroys the members afterwards. When the context is enrolled, FlashGUI is not in the EXE and [`RtlDllShutdownInProgress`](https://learn.microsoft.com/en-us/windows/win32/devnotes/rtldllshutdowninprogress) returns true:

| Owner | What it does before its members are destroyed |
| --- | --- |
| `~c_renderer` | Asks the backend whether this case applies and calls nothing else on it. Gives up `m_fonts` and `m_backend` with `unique_ptr::release()`, so neither destructor runs. That covers the DirectWrite factory and font collection, and **every** native member of `c_dx12_backend`: inventory, DXGI factory, adapter, shader blobs, quad buffers, samples and any member added later. |
| `~c_window` | Disconnects its record and returns before `detach()`, which takes a lock, and before any window or class call. |
| Entry | Left as it is. No lock, wait, handle or module call. |

What is left to normal destruction owns CPU memory only, as for any static C++ object. The function has no SDK header, so it is resolved at reservation; a DLL without it is refused setup.

**A plain EXE** never evaluates this test. Its static destructors run before the loader shuts down and take the normal path, so a healthy context drains and releases its GPU objects as today, on any thread. The window goes with it on the owner thread only. Setup costs one module query and one identity per thread.

### 2.6 Reserved before the first Execute

Before the first upload: the entry, window record, owner identity, empty inventory, module reference, handle count, all frame and upload events, the pinned-copy record, the pending bits and a fixed first-failure record. A recovery Signal goes to the upload fence, so slice 1b adds no object. Failure handling allocates nothing and throws nothing.

Heap growth reserves tracking space before creating the new heap. Today `grow()` replaces the heap first and then calls `push_back`, which can throw.

Diagnostics on these paths use a stack buffer, `sprintf_s` and `OutputDebugStringA`, as `quarantine_upload` does, and run only **after** the state is set and ownership is secured. `failed()`, `log_error()` and `frame_failed()` build strings and are not used there.

### 2.7 Collecting retained entries

`initialize` first makes one pass over the `retained` entries of the calling thread. It never signals and never waits on a fence or event, but releasing finished objects can block inside a driver: on WARP it took 3.0 s while another queue was gated, on hardware about 9 ms. For each entry:

1. **Claim.** Set `disposing` under the lock, before the first native call, including the checks in step 2. Fence, DXGI and window calls can run hooks or dispatch messages that call `initialize` again; that inner pass skips the entry.
2. **Check.** The GPU objects may go only if
   - the newest committed point covers `m_last_issue` and is proven, and every event is idle or settles in a zero-time wait. On a live device, **one unknown or undelivered event blocks the whole entry**; or
   - device loss is confirmed.
3. **Release** textures and frame resources, back buffers, swapchain, queue and device, then settled handles, and return the byte charge once. After loss, unsettled handles stay in the entry.
4. **Window.** If no GPU objects remain, destroy it as in [§2.3](#23-handover).
5. **Publish.** If nothing remains, set `free` and then release the module reference. Otherwise return to `retained`.

A hosted setup (`initialize_hosted`) runs this pass over hosted entries only, from any thread, and skips window entries: they need window calls and their events, which the [hosted design](hosted_rendering_design.md#102-use-of-the-phase-3-custody-table) forbids there. If they fill the table it returns `limit_reached`. External and caller-window setups never collect entries.

A registered handle left after loss can settle in a later pass. An unknown one is never waited on, so its entry stays until process exit.

## 3. Limits and accounting

| Limit | Default | Configurable | Counts |
| --- | --- | --- | --- |
| Entries per library copy | 8 | no | every phase except free |
| Event handles per entry | 33 | no | that entry. No mode needs more than 17 before slice 5, so nothing is refused for it and a compile-time check guards it |
| Bytes per entry | 512 MiB | per context, before setup | that context's own bytes, live or retained |
| Retained bytes per library copy | 1 GiB | process-wide setter for this copy | `detached`, `retained` and `disposing` entries **only** |

All values are initial defaults pending [validation](#11-validating-the-defaults).

### 3.1 What counts as bytes

- Committed resources: `GetResourceAllocationInfo`. This covers upload heaps including retired ones, textures, staging, quad and readback buffers.
- Swapchain buffers: the same query on an equivalent description, an **estimate**.
- Descriptor heaps: descriptor count x `GetDescriptorHandleIncrementSize`, an **estimate**.
- Not counted: allocators, lists, PSOs, fences, query heaps, driver-private memory and borrowed buffers.

Per-entry bytes are charged before the allocation they describe and returned if it fails. The check cannot wrap: test `used <= limit`, then `request <= limit - used`.

**One function compares, `s_byte_account::admit`,** in the base that standalone and hosted inventories share. It asks the retained total first, charges nothing and is called before anything is created, flushed or released. A context without an entry has no limit there, so caller windows, composition and external swapchains are never refused. Setup asks the retained total through the same helper when it reserves the entry, before a window exists.

What counts as one request:

- **Image or font:** texture and staging together, asked before either is created. A refusal therefore creates nothing, and "it would fit now" is one comparison.
- **Swapchain:** the new buffers **replace** the old ones, because DXGI has none of the old ones left when it creates the new. The request is the difference, and a resize that needs no more than before is never refused, by either limit.
- **Instance heap:** the new one, the old one stays charged. Both exist until the slot is reused.

The retained total is **recomputed** from the entries under the lock whenever it is needed, saturating at `UINT64_MAX`. It is not a running counter, so it cannot overflow or underflow whatever the configured limits are, and retention never depends on it.

### 3.2 The retained limit is a threshold

**New work is refused while retained bytes are at or over the limit.** Healthy contexts do not count, so healthy programs above 1 GiB are not refused by this limit.

**Retention itself always succeeds** and contains no limit check. Up to eight admitted contexts can still fail after the limit is reached, so the worst case is the sum of the admitted per-entry limits: **4 GiB by default, 3 GiB over the threshold**. Raising a per-entry limit raises that worst case. Nothing is ever freed, evicted or left unretained to satisfy a limit.

### 3.3 What the caller sees

"New work" means a call that would create native memory. Existing frames, cleanup and recovery are never refused.

| Call | On either limit | Context stays |
| --- | --- | --- |
| Create a context | `initialize` returns `false`. Entry count and retained limit are checked before the window exists; a later per-entry refusal unwinds. | inactive |
| Load an image | empty handle | healthy |
| Load a font, also through text drawing or measurement | empty handle or zero extent; retried once the smallest refused request can fit, not every frame | healthy |
| Grow the instance heap | existing fallback: draw the prefix that fits, count `m_dropped_instances`, log once | healthy |
| Resize an owned target to more bytes | `ResizeBuffers` is skipped **before anything is flushed or released**. Drawing continues at the old size, stretched by DXGI, until the next size change. If no targets exist, they are rebuilt from the swapchain's existing buffers, which needs no new memory. **The charge always equals the size of the buffers the swapchain really has**, never the size that was asked for. | healthy |
| Create a timestamp pair | that sample is reported missing; the slot is not marked failed for good | healthy |
| Begin, submit, end, unload, shutdown, `try_recover` | never refused | – |

Every refusal is counted with its limit and logged once per context. A setup that is refused leaves no context, so only `get_retention_stats` shows it.

**Font retry.** After a refused image or font the context remembers the **size of the smallest refused request**. The first time that much room is left (none while the retained limit refuses, otherwise the limit minus its bytes), `texture_free_count()` advances by one for good and the memory is cleared. The room at the moment of the refusal is not used: a limit that is raised right after the check would then never count as more room. An admitted request does not clear it, because a small image that fits says nothing about the font. The table lock is taken for this only while a refusal is remembered. Hosted contexts follow the same rule, and a program without refusals sees the old numbers. Every image or font that is really freed also advances the count, as before 1b, **except while a refusal by a limit is remembered and no texture failed for another reason**. Otherwise a program that replaces an image in every frame would rebuild a refused font in every frame (2.7 to 15.8 ms measured on WARP, Release). A texture that failed for any other reason (a full slot table, or a native creation that failed without device loss) is remembered separately; the next freed texture advances the count once and clears that. So no font stays lost behind a refusal that never fits.

### 3.4 Programs that work today and would be refused

A 3840x2160 RGBA8 buffer is about 32 MiB. An image upload needs its texture and staging together, about twice its size.

- More than eight enrolled DX12 contexts in one library copy.
- By the per-entry limit: 16 buffers at 4K (about 522 MiB with upload heaps); an 8192x8192 image (512 MiB for the copy alone). Four buffers at 7680x4320 use about 510 MiB and leave no useful room for images.

The per-entry limit can be raised in the configuration of a `c_context`; the globals always use the default. The eight entries cannot be raised. Four buffers at 1080p start near 36 MiB before fonts and images.

## 4. State

### 4.1 Three separate records

| Record | Lifetime |
| --- | --- |
| **Permanent poison**: failed frame Close/Reset; failed upload Close/Reset; unknown event; lost device; counter exhausted | Set once, never cleared on this context. Recovery never resurrects a poisoned list or allocator. |
| **First diagnostic**: stage, error, slot, target and observed fence value | The first failure since the context was last healthy. Later errors never overwrite it. Public as `m_first_failure`. |
| **Deciding failure**, with its error | The highest row that applies now. Public as `m_failure`: after a timeout and then a lost device it says `device_lost`, while the first diagnostic still says `wait_timeout`. |
| **Admission state** | Computed as the highest applicable row below. |

Total order, highest first. A higher condition always wins, whenever it appears:

| # | Condition | State after 1a | State from 1b | Failure |
| --- | --- | --- | --- | --- |
| 1 | A listed removal reason from the original device | `terminal` | `terminal` | `device_lost` |
| 2 | Any other failing removal reason | `terminal` | `terminal` | `device_unconfirmed` |
| 3 | `WAIT_FAILED`, unexpected wait result, wake without proof, or an ambiguous registration failure | `terminal` | `terminal` | `event_unknown` |
| 4 | Fence or issue counter would wrap | `terminal` | `terminal` | `counter_exhausted` |
| 5 | The last allowed recovery Signal failed | – | `terminal` | `recovery_exhausted` |
| 6 | Signal failed after an issue | `terminal` | `recoverable` | `signal_failed` |
| 6 | Registration refused with `E_OUTOFMEMORY` | `terminal` | `recoverable` | `wait_setup_failed` |
| 6 | Fence reads `UINT64_MAX`, or a call reports removal, while the device reports `S_OK` | `terminal` | `recoverable` | `completion_unknown` |
| 6 | Deadline passed without proof | – | `recoverable` | `wait_timeout` |
| 7 | Frame recording poison alone | `terminal`, may drain | `terminal`, may drain | `recording_failed` |
| 8 | None | `healthy` | `healthy` | – |

A failed proof or call reads the removal reason **before** it is classified, so removal is always row 1 or 2, never row 3 or 6. A closed window is not in this table; it stops frames separately ([§2.4](#24-standalone-close)).

A call **reports removal** when it returns `DXGI_ERROR_DEVICE_REMOVED`, `DXGI_ERROR_DEVICE_RESET`, `DXGI_ERROR_DEVICE_HUNG` or `DXGI_ERROR_DRIVER_INTERNAL_ERROR`. This holds for resource creation during setup, `GetDesc1` in a resize and a timestamp pair too, not only for frames. `DXGI_ERROR_INVALID_CALL` from a call is an ordinary error; only as the device's own reason does it confirm loss ([§6](#6-device-loss)).

Rows 1–6 mean GPU completion is uncertain or moot. Row 7 is the existing P03-003.a behavior: no frames, but uploads, waits and shutdown still work. If an upload then fails to signal, row 6 overrides row 7 and everything stops. Upload recording poison alone keeps the context `healthy` with uploads stopped, as today.

**After slice 1a only `inactive`, `healthy` and `terminal` exist.** Any latched failure is final until 1b adds recovery. `recovering` is row 6 with a committed point that covers `m_last_issue`. A flush that times out starts there, a slot wait that times out starts at `recoverable`, because nothing covers the last `Present`.

### 4.2 Closing the latch

1. Set poison, state and first diagnostic.
2. Clear `targets_ready`, `width` and `height`. Close an open, unissued list once and clear `recording`; if that Close fails, add frame poison. Keep back buffers and all other inventory.
3. For rows 1–5, pin the module, also when the context was already stopped on row 6 or 7. Row 6 alone can still recover and row 7 can still drain. **Every handover of an unproven inventory pins as well, whatever the row, and before the entry's phase changes:** from then on the owner thread can finish the entry, and it reads whether pinning failed. Hosted entries are not pinned, as before: they keep their ordinary reference.
4. Write the diagnostic.

`c_backend` gains two non-virtual queries: `stopped()`, which replaces every admission use of `frame_result().terminal()` in `renderer.cpp` and `flashgui.cpp`, and `accepts_uploads()`. The second is false in rows 1–6 and also after upload recording poison alone, while frames go on: a font that is not cached yet then returns empty without being rasterized. For DX11 and modes not enrolled they return exactly today's result.

### 4.3 Recovery (slice 1b)

`try_recover` is the only call that recovers a context, and **the only place a recovery Signal is ever sent**. Shutdown, destructors and unwinding never send one. It never waits for the GPU, but releasing finished objects can block inside a driver, as in [§2.7](#27-collecting-retained-entries). It needs the owner thread, no open frame and a `c_window` that still exists (`m_record.m_window`); otherwise it returns `false` and changes nothing, **also on a healthy context**. With the globals `window.reset()` can come before `render.reset()`, and the backend's window reference is then dangling. A program that draws on another thread than the one that called `initialize` would get `false` for ever without a hint, so the first call from a wrong thread is written to the debug output, once per context.

1. Check the device, also on a healthy context. A failing reason moves to row 1 or 2 and returns `false`.
2. If no committed point covers `m_last_issue`, signal the **upload fence** with a fresh value on the original queue. Its values are burned whether or not their Signal failed, so whenever a late one arrives, the fence then reads less than the fresh value, which proves nothing. **Every such Signal counts as an attempt**, three by default. On failure return `false`; when none are left, `recovery_exhausted`. Never signal again after a success. If a point already covers everything, for example after a timed-out flush, no Signal is needed.
3. Test for proof. If absent, return `false`. The host may poll as often as it likes.
4. Settle every registered event with a zero-time wait. If one is not delivered, return `false`. If a wait fails, its event is unknown from then on: row 3.
5. Discharge covered work: record every slot as done up to its highest reserved value, **without touching its fence values**, because those must never repeat. The mark belongs to the slot's fence and is cleared with it, otherwise a new ring would count as done once it reaches the old value; drop the pinned copy and return the bytes of both its buffers; release pending-destroy textures and credit each slot once. A failed upload is never published. Timestamp pairs keep their points; only a pair whose creation reported removal may be created again.
6. Restore targets, unless the window was closed. If the back buffers are still held, mark them ready at their recorded description. If they are missing, or the window size differs from the target, latch a window resize so the next `begin_frame` rebuilds. The renderer clears `needs_resize` even on a skipped frame, so recovery must set it again. The frame that rebuilds is skipped, as in every resize. If the host had called `release_swapchain_buffers`, recovery ends that too.
7. Recompute the state from the poison records, and whether uploads are accepted from the upload poison. Return `true` only if it is `healthy`; with frame poison it is row 7 and drains normally at shutdown. A closed context can become `healthy` and then drain normally at shutdown, but draws no more frames.

The end of a stop resets the attempt count for the next incident: a return to `healthy`, or a recovery after which only `recording_failed` remains, because an upload can still cause the next stop.

**What does not recover:** a fence that keeps reading `UINT64_MAX` while the device stays `S_OK`. A point on it is never proven, `try_recover` keeps returning `false` without using attempts, and the host shuts down.

### 4.4 Calls by state

"Uncertain" means rows 1–6, including `recovering`.

| Call | Uncertain | Row 7, `recording_failed` |
| --- | --- | --- |
| `begin_frame`, `end_frame`, `abandon_frame` | CPU frame and input advance; nothing is drawn. Unless already lost, begin checks the device once, without waiting. | same |
| draw calls | ignored | ignored |
| load image, get font, draw or measure text by family | cached fonts still measure; anything needing an upload returns empty or zero **before rasterizing and is not cached as a failure** | normal |
| unload image or font | handle dies at once; the texture gets its pending bit; no flush | normal |
| `wait_for_gpu` | returns at once | normal |
| `release_swapchain_buffers`, `release_resources` | no flush; owned buffers are **kept** | normal, proven drain first |
| `recreate_swapchain_buffers` | `false`, swapchain untouched | `false`, as today |
| `post_present` | returns without touching the swapchain | normal |
| `set_vsync`, statistics, `is_valid`, resource queries | normal, no GPU access | normal |
| `initialize` on this context | `false` | `false`, as today |
| `try_recover` | [§4.3](#43-recovery-slice-1b); `false` in rows 1–5 | `false` |
| shutdown, reset, destruction | **transfer directly: no Signal, drain or wait**. Confirmed loss releases instead. | normal drain, then release, or transfer if it fails |

The shutdown row holds on every thread, and so does the drain of a healthy context: teardown on another thread differs only in making no window call ([§2.2](#22-entries)).

`try_recover` returns `true` on a healthy context and `false` on an inactive one, inside an open frame, and for a standalone context on another thread. It asks the device in standalone and hosted contexts. In every other mode it makes no native call. In enrolled modes `is_device_lost()` is true for rows 1 and 2 only. Today it is also true when a call reports removal while the device reports `S_OK`; that becomes `completion_unknown`.

### 4.5 A program that never calls `try_recover`

It sees skipped frames and empty handles, never an exception or a repeated stall. It stays frozen until it shuts down or closes. It can shut down and call `initialize` again. That gives a **new, working context if** an entry is free, the retained limit allows it and the device can be created. The old inventory stays retained, usually until exit, because nothing covers its last Present. Repeating this ends in refusal: at eight entries, or once retained bytes reach the limit. The frozen loop is not throttled by Present, as after device loss today.

A host that wants the memory back calls `try_recover` until it succeeds **before** shutting down.

### 4.6 Other contexts

Each context has its own queue, fences, events, budget and latch; a failure in one never changes another. They share only the entry count and the retained total, so a large retained entry can refuse another context's *new* work but never its existing frames.

**Contexts on one adapter share a device**, so removal hits all of them, but each one observes it itself:

- Once a context has observed removal, it issues nothing more.
- Removal can always arrive between a check and an Execute, so a sibling that is recording may still execute once. On WARP its Close, Execute and Signal all succeed, so an owned swapchain asks the device once more **between the Signal and `Present`** and does not present. Without that, its fence or next proof fails and the reason is read. Removal between that check and `Present` stays possible: `Present` then fails, counts as an issue and closes the latch. Either way it lands in row 1 or 2. Nothing is reset, reused or released in between. Caller windows and composition present in the same function without this check until their slices.
- A sibling that is draining in shutdown gets no proof, reads the reason and releases as confirmed loss, or transfers for an unlisted reason.
- Each context releases only its own objects. The device can be recreated only after **all** of them have, and no retained or orphaned entry still refers to it.

## 5. Proof, waits and events

### 5.1 Proof

A point is proven only if all of these hold, on the fast path and after a wake alike:

- its `Signal` returned `S_OK` on the context's own DIRECT queue;
- `0 < target <= GetCompletedValue() < UINT64_MAX`. The [maximum](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12fence-getcompletedvalue) means removal;
- the originating device's `GetDeviceRemovedReason()` then returns `S_OK`.

Evaluating a point never adds a wait that could hang forever where today's code would not:

1. A slot that was **never issued** needs no proof and is reusable at once.
2. An issued slot **without a committed point** is never waited on; the latch closes.
3. Test for proof. If it holds, continue. If the fence reads `UINT64_MAX` or the device reports a failure, latch without waiting.
4. Register the event and wait **once**.
5. Test for proof once more. If it fails, latch. A stale or early wake is **never** answered with another wait.

With the `INFINITE` duration of slice 1a, a GPU that never finishes still blocks step 4, as today, until 1b.

Only FlashGUI signals its fences, from one thread at a time. Every attempted value is burned, even if its Signal failed, and never waited on or reused. A slot's point covers that slot; only a point signaled after `m_last_issue` covers the context, including the last Present. A queue Signal says nothing about the compositor. The predicted values that `end_frame` stores in a timestamp sample before Signal are **not** proof; a sample takes a point only after `S_OK`.

### 5.2 Where proof is required

| Path | Without proof |
| --- | --- |
| Reuse of an issued slot in `begin_frame` | no heap clear, cursor rewind or allocator Reset; latch |
| Upload end | copy stays pinned, no SRV or slot published; latch |
| `flush_queue` in release and in both resize adapters | buffers kept, no `ResizeBuffers`; latch |
| Texture destroy | pending bit, no release or credit; latch |
| Growth fallback | the prefix is drawn only if the state is still `healthy` after the failure |
| Timestamp read or reuse | not read, not rebound |
| Shutdown | transfer |

[Resetting an allocator whose list is still executing is undefined behavior](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12commandallocator-reset), so the slot check is as important as the upload pin.

Texture destroy sets its pending bit before any fallible call and cannot throw, so the renderer never replays the request against a replacement in the same slot.

### 5.3 Event delivery

GPU completion and event delivery are separate facts.

| Event | Rule |
| --- | --- |
| Idle | May be registered. |
| Refused | Registration returned `E_OUTOFMEMORY`, the only failure [documented](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12fence-seteventoncompletion) to mean that the event could not be stored. Back to idle. |
| Registered | Registration returned exactly `S_OK`. Event, fence and point are kept, also after a timeout and **also after the fence is proven**, until a wait on that handle returns `WAIT_OBJECT_0`. |
| Settled | Woken, with proof or after confirmed loss. Back to idle. |
| Unknown | Any other registration result, `WAIT_FAILED`, an unexpected wait result, or a wake without proof on a live device. Never waited on, reset, reused or closed. |

On a live device a registered event must be settled before its handle is rearmed or closed, its fence released, its ring destroyed or its entry disposed of. Disposal uses a zero-time wait and otherwise keeps the entry. The shutdown of a **healthy** context first awaits every late wake within its budget, as for a rearm; if one does not arrive, the latch closes with `wait_timeout` and the context is handed over. A stopped one still never waits.

**Rearm (from 1b).** This concerns healthy contexts only: a wait ran out, the last look at the fence proved the point, and the wake is still on its way. The slot is then reusable, but before its event is registered again, the old wake is awaited within the current budget. If it does not arrive, nothing is registered and the old registration stays. The fence is then read once more, as at the end of every budget ([5.4](#54-one-budget-per-call-slice-1b)): if the new point has passed, that is proof, and the context goes on with the old wake still owed. Otherwise the latch closes with `wait_timeout`; `try_recover` settles it later. In 1a this cannot happen, because every registration is followed by its one wait in the same call.

After confirmed loss, D3D objects are released and unsettled handles stay as an event-only entry. A software-only WARP probe (`_scratch/review-design-gpu/warp_loss.log`, 4 of 4) supports this: a new device could not be created while a peer reference or fence was held, and could with only the event left.

`SetEventOnCompletion` is never called with a null event, which would block.

### 5.4 One budget per call (slice 1b)

`m_wait_timeout_ms`, 5000 by default, limits the **total time spent waiting** in one outermost call. At the end of the budget the fence is read once more; proof at that moment is success, otherwise the latch closes. With nothing left, a point is still tested but no event is registered. Slice 1a keeps `INFINITE`.

The budget is an object **on the stack of the outermost call**. The entry only points to it, so everything inside finds it, also during unwinding, when the window and the backend are already gone. A backend member would be destroyed there, and its destructor would start a fresh budget. **An entry that becomes free first cuts this link.** The outer scope then ends without touching the entry, which another thread may have taken by then. So reuse does not have to wait for the scope.

Only calls that can wait more than once open a scope. Every other call has at most one proof, and the proof opens a budget itself if it finds none:

| Scope opens | Covers |
| --- | --- |
| First statement of `c_renderer::begin_frame` | forgotten-frame cleanup (`finish_frame(drain::forgotten)`), **which runs before the backend's begin**, then resize and slot wait |
| `c_renderer::finish_frame` when called by end or abandon | submission and all deferred unloads |
| In `initialize_renderer`, before the window and backend are created; closed after publish or after unwinding ends | the four uploads, and a drain only if setup unwinds while still `healthy`, for example when renderer allocation throws. **After a startup timeout the latch is closed, so unwinding transfers without a Signal, drain or wait.** |
| Shutdown of a healthy enrolled context, around its flush and the late wakes. **Closed before the handover**, because from then on the window's thread can finish the entry | flush and late wakes |
| The proof itself, if no scope is open | one load, unload, measurement, release, resize or wait |

So 20 deferred unloads share one budget. After the first failure the rest only set their pending bits.

Not bounded: time inside `Present`, `ResizeBuffers`, resource creation and drivers. `Present` needs no extra gate for lifetime safety, but it can block and this is documented for hosts. **DXGI lets three frames queue.** On a stuck queue every further `Present` blocked for 2.0 s and then returned `S_OK` (WARP, composition swapchain, 2, 3, 4 and 8 buffers with sync 1, 4 with sync 0). So with 4 buffers the stop comes after about 2 + 5 s, with 16 after about 26 + 5 s, and the state is `healthy` until then. A visible window was not measured; the harness cannot show it, because its `Present` is occluded.

Each context has its own budget. A thread that draws several contexts on one stuck GPU can stand still once per context.

**Clock.** Only time inside FlashGUI's waits counts, not the time since the call began. A wait that ran out uses up the budget. A delivered wait costs what it took. **While a debugger holds the process, a wait did not run out** (measured on 10.0.26300 only: a wait of 2000 ms, held for 3000 ms, ended after 5026 ms; Microsoft does not document it, but documents the same for sleep since Windows 8), while a clock goes on. If another Windows counts held time, a breakpoint stops the context and `try_recover` brings it back; nothing is taken for completion. So a delivered wait that ended more than 50 ms after its limit was held, and costs nothing. A smaller overrun is an ordinary late wake (timer ticks are up to 15.6 ms apart) and uses up the budget. A deadline computed from the start of the call would turn a breakpoint into a stopped context and must not be used.

A GPU capture, a shader debugger or a slow software adapter does use up the budget, because the process keeps running. On WARP one flush of an ordinary UI at 3840x2160 took 3.0 s. Raise `m_wait_timeout_ms` there. That needs a `c_context`: the globals always use the defaults, and no value waits for ever.

## 6. Device loss

These reasons, read from the context's original device, confirm loss: `DXGI_ERROR_DEVICE_HUNG`, `DXGI_ERROR_DEVICE_REMOVED`, `DXGI_ERROR_DEVICE_RESET`, `DXGI_ERROR_DRIVER_INTERNAL_ERROR` and `DXGI_ERROR_INVALID_CALL`. An error from an ordinary call is never enough: if it reports removal while the device returns `S_OK`, it is `completion_unknown` ([§4.1](#41-three-separate-records)).

| Claim | Status |
| --- | --- |
| A failing reason means the D3D12 device is removed | **Confirmed.** [`D3D12CreateDevice`](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-d3d12createdevice) defines the removed state as "`GetDeviceRemovedReason` returns a failing HRESULT". All five therefore qualify. |
| The five are the complete set for D3D12 | **Not documented.** Microsoft lists them for [D3D11](https://learn.microsoft.com/en-us/windows/win32/api/d3d11/nf-d3d11-id3d11device-getdeviceremovedreason) as "possible return values include"; the [D3D12 page](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12device-getdeviceremovedreason) lists none. |
| Reason after `RemoveDevice()` | Not documented. The WARP probe read `DXGI_ERROR_DEVICE_REMOVED`; tests must record it. |

Loss permits teardown, never reuse: no Signal, wait, timestamp read or recovery. GPU objects are released at shutdown. The host must shut down **every** context on that adapter and drop its own references before a new device can be created. Even then creation can fail until exit, if an orphan or an entry with an unlisted reason still refers to the removed device.

**Unlisted reasons stay retained**, as decision 7 was approved. *Possible later amendment, not adopted:* the `D3D12CreateDevice` text would justify treating any failing reason from the original device as loss. That would remove `device_unconfirmed` and its blocked adapter. It needs the owner.

## 7. Public surface

**Slice 1a adds nothing public**, matching "no new public calls at first" in decision 8. Until 1b, a latched context is visible only as skipped frames, empty handles and a debug-output line. Tests read state and accounting through the private `s_backend_access`.

Slice 1b adds the following to existing headers, in C++17.

```cpp
// handles.h
/*
* @brief Used by every initialization on the context, in every mode. One value out of range makes it fail. The globals
* always use the defaults.
*/
struct s_context_config {
	uint32_t m_resource_capacity = texture_capacity; // live images and fonts together, 1..254

	// standalone D3D12 only: what one call may wait for the gpu in total, 1..600000. after that the context stops and draws
	// nothing until try_recover brings it back. with your window or your swapchain the waits have no limit, and hosted
	// contexts never wait. time inside Present or a driver is not limited. holding the process in a debugger normally
	// does not count
	uint32_t m_wait_timeout_ms = 5000;
	uint32_t m_recovery_attempts = 3; // standalone D3D12: queue signals that try_recover may send per stop, 1..16

	// standalone and hosted D3D12: bytes of one context, not 0. over it initialize fails, new images and fonts are empty,
	// the last draws of a frame can be missing and a resize keeps the old size. s_context_status::m_rejections counts these
	uint64_t m_memory_limit = 512ull * 1024 * 1024;
};

enum class context_state : uint8_t {
	inactive,    // not initialized
	healthy,     // no stop is known. a closed window does not change it, see is_window_alive
	recoverable, // stopped, call try_recover after end_frame
	recovering,  // the same, but only the gpu still has to finish. try_recover sends nothing any more
	terminal     // stopped for good, shut down
};

// a later one outranks those before it
enum class context_failure : uint8_t {
	none,
	recording_failed,   // a command list, shutdown still waits for what was queued
	wait_setup_failed,  // out of memory while preparing a wait
	wait_timeout,       // m_wait_timeout_ms passed, the gpu may still be working
	completion_unknown, // standalone D3D12: a call or a fence reported removal, the device did not
	signal_failed,
	recovery_exhausted, // the last of m_recovery_attempts failed
	counter_exhausted,
	event_unknown,      // a wait failed or woke up too early
	device_unconfirmed, // the device gave an undocumented reason, or, hosted only, just a call reported the removal
	device_lost         // outside standalone D3D12 and hosted contexts also a loss that only a call reported
};

enum class capacity_limit : uint8_t {
	none,
	contexts,      // s_retention_stats::m_entry_limit
	context_bytes, // s_context_config::m_memory_limit
	retained_bytes // set_retention_limit
};

/*
* @brief D3D11, your window and your swapchain are only ever healthy or terminal, and with D3D12 a failed wait goes
* unnoticed there. Counts and bytes are for standalone and hosted D3D12, 0 otherwise. Bytes are what flashgui asked D3D12
* for, swapchain and descriptors are estimates, driver memory is missing.
*/
struct s_context_status {
	context_state m_state = context_state::inactive;
	context_failure m_failure = context_failure::none;       // what decides m_state
	context_failure m_first_failure = context_failure::none; // what stopped the context first, none again once it recovered

	// new images and fonts come back empty. possible while healthy. after a device loss they always do, but only standalone
	// D3D12 sets it then
	bool m_uploads_stopped = false;
	bool m_recording_failed = false;  // permanent, try_recover cannot make this context draw again
	int32_t m_error = 0;              // HRESULT of m_failure, or a win32 code after a failed wait. 0 if none is known, as for a timeout
	uint32_t m_attempts_left = 0;     // standalone D3D12 only
	uint32_t m_events = 0;            // fence events, standalone D3D12 only
	uint32_t m_native_resources = 0;  // buffers and textures, not images and fonts
	uint64_t m_bytes = 0;
	uint64_t m_peak_bytes = 0;        // with upload buffers and replaced heaps
	uint64_t m_descriptor_bytes = 0;  // part of m_bytes
	uint64_t m_memory_limit = 0;
	uint64_t m_rejections = 0;        // new memory refused by a limit
	capacity_limit m_last_rejection = capacity_limit::none;
};

/*
* @brief The D3D12 contexts of this linked library copy that are standalone or hosted, and what earlier ones left
* because the gpu may still use it: that is retained.
*/
struct s_retention_stats {
	uint32_t m_entries = 0;           // contexts, live and retained
	uint32_t m_entry_limit = 0;
	uint32_t m_retained_entries = 0;  // earlier contexts that still take one of m_entry_limit, also if only their window is left
	uint32_t m_retained_events = 0;
	uint32_t m_retained_resources = 0;
	uint64_t m_retained_bytes = 0;
	uint64_t m_peak_retained_bytes = 0;
	uint64_t m_retained_limit = 0;    // see set_retention_limit
	uint64_t m_rejections = 0;        // by any limit, in every context and failed initialize. compare it before and after a call
	capacity_limit m_last_rejection = capacity_limit::none;

	// of the newest one that left gpu objects or events, also once those are freed. none if that was hosted
	context_failure m_last_failure = context_failure::none;
};

// flashgui.h
/*
* @brief Never waits and never asks the device. Call it on the thread that renders.
*/
s_context_status get_context_status() noexcept;
s_context_status get_context_status(const c_context& context) noexcept;

/*
* @brief Brings a stopped standalone D3D12 context back once the gpu has finished what was queued. Never waits for it. Call it
* after end_frame on the thread that called initialize, until it returns true, the state is terminal or you do not want to
* wait any longer: a gpu that never finishes keeps it false for good. Go on calling begin_frame and end_frame meanwhile,
* and sleep a little: nothing is presented then, so nothing slows the loop down.
* Images, fonts and handles stay valid, only an upload that was interrupted is lost. A closed window stays closed.
* Shutting down before it returned true keeps the memory until a later initialize can free it, possibly until exit.
* @return true if the context is healthy, also when it was before. Always false inside an open frame, and for standalone
* D3D12 on another thread, which the debug output reports once. No other mode comes back, there it only tells whether
* the context is healthy.
*/
bool try_recover() noexcept;
bool try_recover(c_context& context) noexcept;

/*
* @brief For every context of this library copy, from any thread.
*/
s_retention_stats get_retention_stats() noexcept;

/*
* @param bytes - 1 GiB by default.
* @brief New D3D12 memory of standalone and hosted contexts is refused while retained ones hold this much or more. Not
* a ceiling: retention always succeeds, and shutdown and try_recover are never refused. Existing frames go on, but draws
* that need a larger instance buffer can be missing. From any thread.
* @return false for 0. A lower value frees nothing.
*/
bool set_retention_limit(uint64_t bytes) noexcept;
```

- `s_context_config{}`, `s_context_config{ 64 }` and `c_context(s_context_config{ 2 })` compile unchanged. The struct grows, so consumers rebuild; a structured binding of it would break. A list without inner braces changes its meaning without an error: `s_context_config configs[] = { 64, 32 }` becomes one element.
- An invalid value fails `initialize`, like `m_resource_capacity` today. The global binding uses the defaults.
- `try_recover` belongs to the owner thread. The retention functions may be called from any thread. **They read only what the entry itself holds under the lock:** phase, bytes, event and resource counts and the failure, copied in when the phase changes. They never look into an inventory or `m_events`, because the owner thread empties those in `disposing` without the lock.
- **`m_wait_timeout_ms` and `m_recovery_attempts` apply to standalone D3D12 only.** Caller windows, composition and external swapchains keep their `INFINITE` waits until their slices. `m_memory_limit` also applies to hosted D3D12. All values are checked in every mode, so a context does not become invalid by changing its mode.
- **Status by kind of context:**

  | Context | `get_context_status` | `try_recover` |
  | --- | --- | --- |
  | never initialized, failed setup, after shutdown | `inactive`, all zero | `false` |
  | standalone DX12 | every state, real counts. A closed window changes nothing here: `healthy` is possible | [§4.3](#43-recovery-slice-1b) |
  | caller window, composition, external DX12 | `healthy`, or `terminal` with `device_lost` or `recording_failed`; zero counts. **A failed wait or Signal goes unnoticed, as before.** `m_uploads_stopped` is true once a failed upload recording refuses every further one | whether it is healthy, no native call |
  | DX11 except hosted | `healthy`, or `terminal` with `device_lost`; zero counts; `m_error` stays 0. A failed command list is made again | the same |
  | hosted DX11 | `healthy`, or `terminal` with the device's reason in `m_error`; zero counts | device check |
  | hosted DX12 | the same with real counts and no events | device check |

  For hosted contexts an unlisted reason is `device_unconfirmed`, and so is a loss that only a call reported while the device itself still says `S_OK`, because then `shutdown_hosted` can refuse and memory can stay until exit. A later device check that finds a listed reason makes it `device_lost`. `is_device_lost()` is true for both.
- `m_failure` can change during a recovery, for example from `wait_timeout` to `signal_failed`; `m_first_failure` does not.
- `context_failure` moves from the private header to `handles.h` ranked like the table in [§4.1](#41-three-separate-records), lowest first. The latch compares it. Inside row 6 the order has no meaning.
- `s_retention_stats` replaces the private `s_custody_stats`.
- `s_frame_stats` and `s_resource_stats` do not change.

Each diagnostic names the stage, slot, target and observed values, error, retained bytes and what to do: call `try_recover`, or shut down.

## 8. Later modes

### 8.1 Caller-owned windows (slice 3)

A failed setup leaves no active context, so a host cannot ask one whether its window is free. Before setup the host therefore obtains a durable, move-only `[[nodiscard]]` **lease** backed by an entry. It survives failed setup, shutdown and context destruction, and reports when the window may be destroyed or rebound. Until then the host keeps the window and its thread alive. Dropping the lease object does not end the obligation.

Only leased setup is enrolled, following decision 2a ("for checked hosts only"). The existing `initialize(HWND, ...)` keeps today's contract and risk. FlashGUI never hides or destroys a caller's window.

### 8.2 Composition (slice 4)

[`WaitForCommitCompletion`](https://learn.microsoft.com/en-us/windows/win32/api/dcomp/nf-dcomp-idcompositiondevice-waitforcommitcompletion) has no timeout, no bounded alternative was found, and a GPU fence does not prove that the compositor has detached. A helper thread only moves the unbounded wait. **If no reviewed bounded method exists when slice 4 is reached, work stops there and returns to the owner.** Later slices do not go around it.

**Amendment of 2026-12-24, accepted by the maintainer as part of [decision 2b](dx12_completion_decisions.md#2b-window-and-composition-close), reviewed (PASS WITH NOTES), not run yet:** a transparent window *of the library* (`s_window_desc::m_transparent`) is enrolled now, with the guarantee of the ordinary standalone window and no more. Caller windows with a composition swapchain stay as they are. The stop is the same code, so the closed flag, the latch, the drain, the transfer and the hidden window need no second version:

| | Ordinary window | Transparent window |
| --- | --- | --- |
| Before anything is released | A flush fence behind the last `Present` and settled events | The same |
| Without that proof | Device, queue, swapchain, buffers, frame slots and the hidden window stay in the entry | The same. The three DirectComposition objects are released all the same, so no window shows the retained swapchain |
| Order at the end | release the swapchain, destroy the window | content and root detached, `Commit`, composition objects released, then the same |
| What stays open | The compositor shares the buffers. That it no longer reads them is not proven, hiding the window is not waited for | The same. `Commit` only queues: the compositor takes the change at its next frame. Nobody waits for it |
| New failure | - | `SetContent`, `SetRoot` or `Commit` fails: one line in the log, unless the window was destroyed before. The teardown goes on as before this check existed. What the window shows then is not documented |

**What the open point means.** The gap lasts until the compositor's next frame, normally one screen refresh. Our release ends only our use of the memory, the operating system keeps an allocation that another process has open; a wrong last picture for about one frame is possible. That a faulty driver cannot do worse is not proven, and Microsoft promises nothing about these buffers. Every resize of an ordinary window replaces shared buffers under the same conditions.

If more is ever wanted, the best documented bounded check is [`DCompositionGetFrameId`](https://learn.microsoft.com/en-us/windows/win32/api/dcomp/nf-dcomp-dcompositiongetframeid) (Windows 11): note the newest created frame after the `Commit` and poll for at most 100 ms until a later one is completed, then go on in any case. Not built: it would cover neither ordinary windows nor resizes, and its behavior for a hidden window is unknown.

### 8.3 External swapchains (slice 5)

Existing external calls keep their current contract, are documented as not covered, and never obtain a permission. The checked API needs its own signature review. Required semantics:

- A lease as in [§8.1](#81-caller-owned-windows-slice-3), taken before setup, on the swapchain, creating DIRECT queue, device and window, with one owner thread that outlives it. The host vouches that the queue created the swapchain; a matching device does not prove it.
- Each permission matches one binding, target epoch, buffer and attempt and is used once. A missing, stale or replayed permission is refused.

| Permission | Granted when |
| --- | --- |
| Present this buffer | This frame returned the buffer to `PRESENT`, executed, signaled and finished CPU cleanup while healthy. Not after a skip, discard or latch. |
| Resize | FlashGUI's drain is proven for this epoch **and** the host proves its own final use on **every** queue. Used up even if the resize fails; drawing resumes only after a successful recreate. |
| Destroy or rebind | FlashGUI disposed of its inventory **and** the host proves final use on **every** queue, then acknowledges. Confirmed loss replaces only the GPU part. |

Excluded while leased: `ResizeTarget`, [per-buffer queues](https://learn.microsoft.com/en-us/windows/win32/api/dxgi1_4/nf-dxgi1_4-idxgiswapchain3-resizebuffers1) and any queue change. `!is_device_lost()`, a live window or a returned `void` call is not a permission.

## 9. Slices

Strictly in order. A private `m_contained` flag, set in `initialize`, selects the new private functions. Each slice needs Debug and Release builds, healthy suites with unchanged expectations, red-then-green fault evidence, and independent architecture and GPU safety review before the next begins.

**Other modes: behavior preserved.** Shared code may change, for example the move-only frame resource or the window procedure's record check. What must not change, for caller-window, composition, external and DX11 modes, is checked against the pinned pre-slice source:

- the ordered native calls with their arguments and results, healthy and under the existing fault controls, which must stay red or green in the same places. This includes unpinned upload copies and today's waits;
- public results and pixels in the existing suites.

Any difference fails the slice.

### 1a. Standalone custody and fail-closed latch

- **Entry gate:** this design passes both re-reviews.
- **Files:** new `dx12_custody.*`; `dx12_backend.*`, `dx12_frame_resource.h`, `backend.h`, `flashgui.cpp`, `renderer.*`, `fonts.cpp`, `window.*` (private members only), `public_api.md` (close and `FreeLibrary` behavior), project files.

Two ordered steps with **one acceptance gate. Step 1 is never shipped or accepted alone.**

**Step 1, lifetime protection.** Entries, guard, module reference, inventory move, window handover, deferred close, copy pinning, growth reservation and private accounting. The eight-entry limit applies from here because the table is fixed; byte limits are only recorded. Module pinning waits for step 2, because it belongs to the latch. Collection is new code and follows the proof and event rules of [§5](#5-proof-waits-and-events) from the start; existing waits and frame reuse stay as today. Shutdown transfers if its existing flush reports failure. One consequence of pinning: while an issued copy is unresolved, the single record is occupied and further uploads are refused.
*Known unsafe:* frame reuse after a failed Signal and ignored wait results remain. Step 1 is therefore tested only with the faults in its matrix.

**Step 2, only after step 1's tests pass, in particular the frame custody case.** Stricter proof makes more paths end in a transfer, so the transfer must be shown to keep an in-flight frame alive first. Step 2 adds the latch, pinning and the [§5.1](#51-proof) proof on every path in [§5.2](#52-where-proof-is-required), event states, and direct transfer after a known failure. Wait **duration stays `INFINITE`**.

- **Accept when:** both matrices pass; each context is disposed of or transferred exactly once; healthy traces match today's native call order except for accounting queries, deferred window destruction, the module and identity calls at setup, one `GetDeviceRemovedReason` per proof, or two if it has to wait (before and after), and the fence read of a never-issued slot, which is gone ([§5.1](#51-proof), rule 1).

### 1b. Deadlines, recovery and public diagnostics

- **Entry gate:** 1a accepted; byte defaults checked against 1a's measurements; and re-review of these rules with their tests in [§10.4](#104-slice-1b): retained total independent of the threshold ([§3.1](#31-what-counts-as-bytes)), startup budget ownership and no drain after a startup timeout ([§5.4](#54-one-budget-per-call-slice-1b)), rearm timeout ([§5.3](#53-event-delivery)), close surviving recovery ([§2.4](#24-standalone-close)) and removal seen by siblings ([§4.6](#46-other-contexts)).
- **Files:** `handles.h`, `flashgui.h`, `backend.h`, `resources.h`, `dx12_backend.*`, `dx12_frame_resource.h`, `dx12_custody.*`, `renderer.cpp`, `flashgui.cpp`, `hosted_backend.h`, `dx12_hosted_backend.*`, `hosted.cpp`, two comments in `hosted.h`; `exe_demo/winmain.cpp`, `public_api.md`. No new file. `window.*` and `fonts.cpp` need no change.
- **Changes:** budgets, settlement after timeout, `recoverable` and `recovering`, `try_recover`, the device check before `Present`, byte-limit enforcement and [§7](#7-public-surface). `exe_demo` shows the state and calls `try_recover`.
- **Hosted entries** share the table, the per-entry byte limit and the retained threshold with standalone ones. The two limit checks are functions in `dx12_custody.*`, so there is one implementation. **Whoever lands second adds the calls in the hosted files:** hosted DX12 (slices E and F, 2026-12-22) landed first, so that is the author of 1b. A refused image or font gives an empty handle, a refused extra copy destination a missing draw in that frame, refused heap growth the prefix that fits, and refused initialization `hosted_status::limit_reached`, also when `m_memory_limit` is too small for the setup itself. A hosted setup does not collect windows ([§2.7](#27-collecting-retained-entries)), so finished window entries can keep the total at the threshold for it. The next standalone setup on their thread frees them. Begin, end, reports and shutdown are never refused.
- **Nothing else of 1b applies to hosted contexts.** They never wait, signal or register events, so they have no budget, recovery or latch, and `m_wait_timeout_ms` and `m_recovery_attempts` have no effect. `get_context_status` reports `healthy`, or `terminal` with `device_lost` or `device_unconfirmed`, with real byte and resource counts and no events ([§7](#7-public-surface)). `try_recover` makes no native call beyond the device check and returns `true` only on a healthy context.
- **One 1a expectation changes on purpose:** a failed frame Signal alone no longer pins, so `module_pin` sees the refused pin in the shutdown instead of in the frame.
- **Healthy traces** may differ from 1a in: the timeout argument of a wait; one `GetDeviceRemovedReason` between a frame's Signal and its `Present`; the size query of an upload buffer, now before its texture is created.
- **Accept when:** the 1b matrix passes, no contained path uses `INFINITE`, a second context keeps drawing during a freeze, and warmed-frame CPU cost shows no regression beyond session noise.
- **Without hardware evidence 1b is not accepted.** It then ends as "implemented and reviewed, not accepted".
- **Met:** accepted on 2026-12-23 ([CPU cost and limits](handoff.md#slice-1b-cpu-cost)).

### 2. Standalone transactional resize (P03-003.b, standalone part)

- **Files:** `dx12_backend.*`.
- **Changes:** build heap, buffers and description in a candidate, then publish with `noexcept` moves. After `ResizeBuffers` succeeds the old buffers no longer exist, so a later failure means "not ready", with bounded retry backoff like the caller-window path.
- **Unchanged:** other modes keep `create_targets`. Standalone never changes buffer count or format, so ring and PSO staging is **not** proven here; the roadmap item stays open until slice 5.
- **Accept when:** no injected failure publishes a partial set and the next eligible frame retries.

### 3 to 6

| Slice | Entry gate | Files | Accept when |
| --- | --- | --- | --- |
| 3. Leased caller windows | slice 2; lease signature review | `dx12_backend.*`, `dx12_custody.*`, `flashgui.*`, `hosted_demo`, `public_api.md` | leased completion and resize controls are green; a failed setup still reports clearance; a window destroyed early leads to retention |
| 4. Composition | slice 3; a reviewed bounded method, otherwise **stop and ask the owner** | `dx12_backend.*` | detachment and commit are proven on the owner thread before disposal |
| 5. Checked API, external | slice 4; API and lease review | public headers, `flashgui.cpp`, `dx12_backend.*`, `hosted_demo` mode b | controls are green through the checked API; stale or replayed permissions are refused; full ring and PSO staging, up to 33 events |
| 6. Asynchronous retirement (P03-007) | slice 5; own design and safety review; DX11 separate | to be designed | textures retire by last use without a queue drain; matched workloads show the removed waits |

## 10. Tests

### 10.1 Rules for every fault control

**Gated** means genuinely in flight: the test makes the context's queue `Wait` on a fence that only the test signals.

1. **Intercept before the forbidden action.** The guard sits in front of the Reset, release, reuse, publish, `ResizeBuffers` or window destruction it checks. On a red baseline it records the violation and stops the worker *before* the action runs. No control ever releases or resets in-flight objects.
2. **Independent gate release.** A separate thread opens the gate from the CPU after a fixed time, so a baseline stuck in `INFINITE` continues. A process watchdog backs it up.
3. **Final proof while owners are alive.** The test holds its own references to device, queue and guarded objects, opens the gate, signals its own fence on the same queue and applies [§5.1](#51-proof). Only then may anything be torn down. Without proof the worker ends with `TerminateProcess` and reports *unsafe*, not red.
4. Every case records state, inventory, public results and the native trace, and must be red on the baseline first. Presents per gated case stay few, because `Present` itself can block.

**Standalone coverage.** `native_completion` and `native_resize` use external and caller-HWND chains, and `native_upload` an external host. They also edit exact text of a frozen baseline. `tests/native_standalone` was written separately for the pinned baseline; its results are in [its README](../tests/native_standalone/README.md). Names below are the closest existing pattern. The existing red runs stay as evidence.

### 10.2 Slice 1a, step 1

| Case | Expected | Pattern |
| --- | --- | --- |
| Healthy: init, frames, images, resize, close, twice | nothing retained; same native order | `gpu_standalone_dx12`, `owned_pixels` |
| **Frame custody:** a gated frame is in flight, a heap was grown, the shutdown Signal fails | after transfer the entry holds the same native objects: allocator, list, fence, mapped and retired heaps, back buffers, PSO, descriptor heaps, textures; none released, unmapped or reset | new |
| Window creation, backend allocation or renderer allocation throws | entry and module reference returned; no window | new |
| Module reference refused | `initialize` false; class never registered | new |
| Ninth context | `initialize` false, no window flash | new |
| Upload Signal or registration fails, gated; gate opened before shutdown | pair pinned, empty handle, later uploads refused, then normal disposal. A registration that fails with anything other than `E_OUTOFMEMORY` instead leaves the event unknown, so everything is retained ([§5.3](#53-event-delivery)). From step 2 the context is always handed over, so judge a step 2 tree by step 2 expectations only | `upload_signal`, `upload_register` |
| Shutdown Signal fails, gated; `render.reset()`, **another context initializes**, then `window.reset()` | entry `detached`, not collected; then `retained` once, window hidden | `shutdown_signal` |
| Each startup upload and the unwind flush fail to signal, gated | `initialize` false; one retained entry; no visible window | new |
| `WM_CLOSE` idle and inside an open frame | hidden at once, open frame discarded, one `WM_QUIT` | extend `gpu_standalone_dx12` |
| Retained window destroyed by foreign code on the owner thread | identity cleared, no later window call, inventory kept | new |
| **Owner thread ends** with a retained entry; another thread then creates windows and contexts | entry untouched by any other thread, its `HWND` value never used, slot and bytes still counted, new context works. `WM_NCDESTROY` is **not** expected or required. | `warp_owner.cpp` |
| Healthy `render.reset()` on another thread, then `window.reset()` on the owner thread, more than eight times | each cycle drains and releases the GPU objects on that thread; nothing retained and the entry free after each cycle | new |
| Whole healthy context destroyed on another thread | GPU objects released there, no window call; the entry keeps only the window, its class and the module reference, and the window stays visible until the owner thread's next setup destroys it and frees the entry | new |
| Eight contexts of one owner thread, all destroyed on another thread; then a setup on a third thread, then one on the owner thread | refused; then all eight entries collected and the setup succeeds | new |
| The same with a failing drain Signal, gated | transfer without a further Signal, wait, window call or inventory release | new |
| `SetWindowLongPtrW` made to fail at creation; made to fail always afterwards | creation fails and the entry returns; no effect afterwards, because it is not called | new |
| `DestroyWindow` vetoed by a CBT hook, and made to fail, on a healthy shutdown | window hidden; entry, record and module reference stay; late messages never reach the old `c_window`; freed by the first pass after the hook is removed | new |
| Shutdown registration refused with `E_OUTOFMEMORY`, gate opened, then collected; a hook calls `initialize` while the swapchain is released and the window destroyed | the inner pass skips the `disposing` entry; each object is released once | new |
| DLL: `FreeLibrary` with a live context, then shutdown while the host holds its own reference | stays loaded until shutdown, then unloads | new, extends `resource_owners.py` |
| DLL: process exit without shutdown, with legacy globals and with a static `c_context` | exits without hang; **zero** D3D, DXGI, DirectWrite, window, handle, lock or module calls from the destructors, `ComPtr` releases included | new |
| EXE: process exit without shutdown | same drain and releases as the baseline | new |

### 10.3 Slice 1a, step 2

All gated unless noted. Expected state is `terminal` with the full inventory kept.

| Case | Must not happen | Pattern |
| --- | --- | --- |
| Frame Signal fails; the same slot comes round again | heap clear, cursor rewind, allocator Reset, Present | `frame_signal` |
| Slot registration refused; `WAIT_FAILED`; early wake; sentinel on a healthy device | slot reset; handle reuse when unknown | `slot_*` |
| Upload: the same five faults | SRV or slot publication, pair release | `upload_*` |
| Destroy, direct and deferred; two unloads after one failure | texture release, credit, slot reuse | `destroy_*` |
| Release, automatic resize, public recreate | buffer release, `ResizeBuffers` | `release_*`, `resize_*`, `recreate_*` |
| Heap growth fails with a removal error while the device reports `S_OK` | drawing the prefix | new |
| Statistics on across a failed Signal | reading or rebinding the sample | new |
| Failed frame Close, then a failed upload Signal | any further upload; row 7 treatment | new |
| Shutdown after each failure, **gate still closed** | any Signal, drain or wait: it returns before the gate opens | `shutdown_*` |
| Renderer reset on another thread after a latched failure, **gate still closed** | any Signal, drain, wait, window call or release: it returns before the gate opens | new |
| Each startup upload alone fails to signal | drain during unwind | new |
| Never-issued slots; an issued slot without a committed point; a stale wake before the real one | any wait for the first two; a second wait for the third | new |
| Retained live-device entry with a proven fence and an unknown event | collection of any part of it | new |
| `RemoveDevice` while the test withholds a registered wake, then shutdown (isolated process) | freeing the entry or closing the handle (expect GPU objects released, event-only entry) | new |
| Pinning fails when the latch closes (DLL) | release of the ordinary reference | new |
| `RemoveDevice` (WARP, isolated process, not gated) | – (expect `device_lost`, nothing retained, new `initialize` works once all references go) | new |
| Simulated unlisted reason | release (expect `device_unconfirmed`) | new |

### 10.4 Slice 1b

**No case removes a device while work is queued:** WARP runs it anyway and can crash. Where a row says "before proof", the work is finished and the harness hides that from the library.

| Case | Expected |
| --- | --- |
| Slot wait passes the deadline, gated | `recoverable`, `wait_timeout`; returns within the budget plus scheduling delay |
| Gate opens, then `try_recover` | `healthy`; next frame has exact pixels |
| Gate stays closed, 100 polls | `recovering`; false each time; exactly one recovery Signal |
| Flush times out after a good Signal, then recovery | `recovering` at once; no recovery Signal, no attempt used |
| Recovery Signal fails three times | `recovery_exhausted`; everything kept |
| **Delayed wake:** the fence is proven, the test holds back the event | no rearm, close, disposal or success until it is delivered; then `healthy` |
| **Loss during recovery:** `RemoveDevice` after the recovery Signal, before proof | `device_lost`; no further Signal; GPU objects released at shutdown |
| Recovery with frame poison | returns false; `recording_failed`; shutdown drains normally |
| Recovery without targets; with a size change made while frozen | next `begin_frame` rebuilds at the current size |
| Forgotten frame with 20 unloads, then resize and slot wait, gated | one shared budget for the whole `begin_frame` |
| Startup upload times out | `initialize` false within one budget; **no** Signal, drain or wait during unwinding; one retained entry |
| Renderer allocation throws after a slow but successful startup upload | the unwind drain uses only what is left of the same budget |
| Slot proven, old wake withheld past the budget at rearm | `wait_timeout`; nothing registered; the old registration is kept, then settled by `try_recover` |
| `WM_CLOSE` before, during and after recovery | hidden and closed throughout; no frame or Present; `try_recover` may return true; normal drain at shutdown |
| Per-entry limits near `UINT64_MAX`, retained threshold at `UINT64_MAX`, injected byte counts | retained total saturates; retention succeeds; no wrap when entries are freed |
| `RemoveDevice` seen by one context while a sibling (a) has an open list, (b) is draining in shutdown | sibling executes at most once more and **never presents**, ends in `device_lost`, resets and reuses nothing; new device only after both have released |
| Slot whose Signal failed, recovery, then two rounds of the ring | the slot is used without a wait, no fence value is offered twice |
| **A Signal that reports failure and still arrives**: of a frame, an upload, a flush and the first recovery attempt, each gated | the burned value proves nothing, also once its fence shows it; `healthy` only after the fresh value; exact pixels; no value offered twice |
| A settle wait fails inside `try_recover` | `event_unknown`, `terminal`, everything kept |
| Stopped context with the globals: `window.reset()`, gate opens, `try_recover`, `render.reset()` | `false`; no read or write of the freed `c_window`; handed over like any stopped context |
| `try_recover` twice on another thread, once inside an open frame, then on the owner thread | `false` three times without a native call, one line in the debug output; then `true` |
| Upload that timed out, then recovery | the bytes of both buffers are returned, the total equals the one before the load |
| DLL: stop on row 6, recovery, shutdown, `FreeLibrary`; the same with shutdown before recovery | unloads; stays loaded |
| Setup fails while the context is still healthy, so its entry becomes free, and another thread takes it before the outer scope ends | the other context has its own whole budget, and its link stays |
| A wait that is held by a debugger, two waits in one call | both proven, context `healthy` |
| Resize to fewer bytes and to more, both limits reached | done; skipped before the flush, old size goes on drawing |
| Font refused by each limit, 100 frames, then bytes fall or the limit is raised | rasterized once, then once more |
| Font refused, a smaller image is admitted, then bytes fall without an unload; the same with an image that is too large tried again in every frame. Standalone and hosted | loaded; rasterized twice in all, not in every frame |
| Finished **window** entry over the threshold, then a hosted setup, then a standalone one on the owner thread | `limit_reached`; collected, both modes work |
| Measuring uncached text while frozen, then after recovery | zero extent without rasterizing; then a real extent |
| Unload interrupted, recovery, replacement load | the replacement draws exactly; each slot credited once |
| `release`, `recreate`, `post_present`, `wait_for_gpu` while frozen | as in [§4.4](#44-calls-by-state); no native call |
| Legacy program: freeze, shutdown, `initialize`, repeated, device healthy | new context works; refusal at the entry or retained limit |
| Shutdown while frozen, later `initialize` with a covering point proven | retained count 1 → 0 |
| Every row of [§3.3](#33-what-the-caller-sees), for both byte limits | as in that table; existing frames continue |
| Active context fails while retained bytes are over the limit | **still retained**; total exceeds the threshold |
| Two contexts on one device, one gated | the other keeps exact pixels and normal waits |
| Status and `try_recover` of every row in the table of [§7](#7-public-surface) | as there |
| Healthy shutdown while a wake is late, delivered within the budget, and withheld | everything released, no pin; `wait_timeout`, handed over after one budget |
| Hosted context at its per-entry limit: load an image and a font, need a second copy destination, grow the heap, then begin, end, report and shut down | empty handles; counted missing draw; drawn prefix; the last four unaffected |
| Retained **hosted** entry over the threshold, then new hosted and standalone contexts, then its last fence point passes | `limit_reached` and `false`; an existing standalone context keeps drawing; the next setup collects the entry and succeeds |
| Hosted context: `get_context_status` and `try_recover` with frames unreported, in flight and unknown | `healthy`, real counts, `true`; no Signal, wait or registration |

### 10.5 Later slices

| Slice | Cases |
| --- | --- |
| 2 | Fail assignment, each `GetBuffer(i)`, RTV heap creation and `ResizeBuffers`; end and abandon; statistics off and on; direct shutdown. Adapt the caller-HWND `native_resize` matrix. |
| 3 | All 1a and 1b rows on a leased window; failed setup, then clearance; window destroyed early |
| 4 | The same, plus commit and detachment failures |
| 5 | The same on external chains; wrong queue; stale, replayed or dropped permissions; missing host proof on a second queue for destroy and rebind; count and format changes |
| 6 | Delayed completion with unload and reload, atlas replacement and abandon |

### 10.6 What these tests cannot prove

- Gated work is submitted but **not yet executing**. It proves ownership, deadlines and state, not behavior during a shader's memory access.
- WARP and injected errors do not prove real driver hangs, Windows GPU resets, hardware timing or driver memory use. `RemoveDevice` is not a hang.
- Injected `WAIT_FAILED` does not prove that real handle corruption is handled.
- Nothing here observes the compositor.

## 11. Validating the defaults

The defaults are provisional until these peaks are recorded, in Release, from 1a's private accounting. The benchmark runner uses a **caller-owned window**, so a standalone fixture is needed for the enrolled path.

| Workload | What it checks |
| --- | --- |
| The 11 `flashgui_benchmarks` workloads in a standalone fixture at 800x600, 1920x1080 and 3840x2160, 4 buffers | typical bytes per context |
| Empty frames at 3840x2160 with 2, 4 and 16 buffers | swapchain estimate, handle count |
| `quads_large` over its `--count` range | growth and retired peaks |
| `image_churn` up to its 1024 px limit; a new fixture for larger images and many font atlases | texture plus staging peaks |
| `exe_demo`, including maximize on a 4K display | resize |
| 1, 2, 4 and 8 contexts, each forced to retain | aggregate total and overshoot |
| [Hosted](hosted_rendering_design.md#62-one-copy-per-unreported-frame) contexts with 3 and 16 slots: warmed frames, and many new images and fonts drawn in every frame before the first report. Needed before the limits apply to hosted entries. | per-entry default against up to `(m_frame_count + 1)` times the new textures' bytes |
| `m_gpu_wait_ns` maxima on hardware, Debug WARP stress and under a capture tool | the 5 s budget |

Compare charged bytes with DXGI's reported process usage. Proposed rule: a per-entry default is final if every representative workload peaks at or below 75% of it. If one exceeds that, return to the owner instead of changing the number.

**Measured on 2026-12-22 (WARP, Release):** every benchmark workload stays below 60%. Three rows of the table exceed the rule and are with the owner: 16 empty buffers at 4K (108%), one image of 8192 px (102%) and eight retained 4K contexts (103% of the retained limit). Until the owner answers, 512 MiB and 1 GiB stay.

## 12. Review findings

G = GPU safety review, A = architecture review, both 2026-12-21. None is rejected. The [second round](#second-round) replaces parts of G2, G3, A1 and A2.

| # | Finding | Resolution | Section |
| --- | --- | --- | --- |
| G1 | Custody without admission control still reuses in-flight slots, uploads and buffers | 1a step 2: latch and strict proof on every path; duration unchanged; predicted sample values are not proof; ownership before diagnostics | [4.2](#42-closing-the-latch), [5](#5-proof-waits-and-events), [9](#9-slices) |
| G2 | Ownership gaps: throws before a backend exists, collection before the window arrives, visible orphan, callbacks into a dead `c_window`, stale `HWND`, close during a frame | Guard, `detached` phase, hide during unwind, window record, deferred close from the first issue | [2.3](#23-handover), [2.4](#24-standalone-close) |
| G3 | DLL fallback unsafe | Ordinary reference before class registration, setup refused without it, kept if pinning fails; no teardown under the loader lock; the `DefWindowProc` substitution is removed | [2.5](#25-module-lifetime) |
| G4 | A red control can really release in-flight objects or hang | Intercept first, independent gate release and watchdog, final proof while owners live | [10.1](#101-rules-for-every-fault-control) |
| G5 | A wake can arrive after the fence is proven | Registered until consumed; required before disposal, ring destruction or rearm; only a documented refusal returns to idle | [5.3](#53-event-delivery) |
| G6 | Overlapping failures; automatic recovery Signal | Poison, diagnostic and state separated with a total order; recovery Signal only in `try_recover`, counted, after a device check | [4.1](#41-three-separate-records), [4.3](#43-recovery-slice-1b) |
| G7 | Slices 3 and 5: no one to acknowledge after failed setup; destroy and rebind need host proof | Durable lease before setup; host final-use proof on every queue; `ResizeTarget` and queue changes excluded | [8.1](#81-caller-owned-windows-slice-3), [8.3](#83-external-swapchains-slice-5) |
| A1 | Handover gap; rollback before the backend; exactly-once window detach | As G2 | [2.3](#23-handover) |
| A2 | Failed upload, then shutdown, still drains with `INFINITE`; pinning must not touch other modes; reuse may stay only in a non-shipping step | Direct transfer after a known failure; pinning enrolled only, behavior preserved elsewhere; two steps, one gate | [4.4](#44-calls-by-state), [9](#9-slices) |
| A3 | Automatic shutdown recovery and going around composition contradict the decisions; keep unlisted reasons retained | Both removed; retention kept, amendment recorded | [4.3](#43-recovery-slice-1b), [8.2](#82-composition-slice-4), [6](#6-device-loss) |
| A4 | The retained limit is a threshold; define gates, checked sums, descriptor estimates, counts and peaks | Stated with its worst case; gate list; increment-based estimate; new fields | [3](#3-limits-and-accounting), [7](#7-public-surface) |
| A5 | Failure order, frozen release/recreate/post-present, measurement uploads, recovery without targets, budget scope, missing tests | All specified and tested | [4](#4-state), [5.4](#54-one-budget-per-call-slice-1b), [10.4](#104-slice-1b) |

The six earlier blockers (`_scratch/night-completion/design-review.md`): 1 permission recipient → [8.1](#81-caller-owned-windows-slice-3), [8.3](#83-external-swapchains-slice-5). 2 custody before publication → [2](#2-custody). 3 persistent gate → [4](#4-state). 4 event delivery → [5.3](#53-event-delivery). 5 raw-slot retry → [5.2](#52-where-proof-is-required). 6 peak ownership → [3](#3-limits-and-accounting).

### Second round

G and A as above; findings on version `3353129294a9…`. None is rejected.

| # | Finding | Resolution | Section |
| --- | --- | --- | --- |
| G8 | `WM_NCDESTROY` is not delivered reliably at thread exit; thread IDs and `HWND` values are reused | Per-thread LUID; other threads never touch an entry; orphans and their cost defined; the test requires safe orphaning, not a callback | [2.2](#22-entries), [10.2](#102-slice-1a-step-1) |
| G9, A7 | Handover and collection assume that `SetWindowLongPtrW` and `DestroyWindow` succeed; disposal can be reentered | Record installed at creation and disconnected before hiding; gone only after `WM_NCDESTROY`; entry kept otherwise; `disposing` claimed before the first native call | [2.3](#23-handover), [2.7](#27-collecting-retained-entries) |
| A7 | An empty inventory with unsettled handles would be freed | An entry is free only when nothing remains; handles move at handover | [2.2](#22-entries), [2.3](#23-handover) |
| G5 | Unknown events must block collection on a live device; registration needs exact `S_OK` | Both stated and tested | [2.7](#27-collecting-retained-entries), [5.3](#53-event-delivery) |
| A6, G3 | At DLL process exit, member `ComPtr`s and DirectWrite owners are still destroyed | `~c_renderer` releases `m_fonts` and `m_backend` unowned; `~c_window` returns first; EXE path unaffected | [2.5](#25-module-lifetime) |
| A6, G3 | Releasing one's own module reference; loader lock and `thread_local` teardown | Host reference required through return; both teardown cases excluded | [2.5](#25-module-lifetime) |
| A8 | Pin failure tested before pinning exists; frame custody unverified before stricter proof; "bodies unchanged" is too literal | Test moved to step 2; frame custody case gates step 2; behavior preserved, with its check | [9](#9-slices), [10.2](#102-slice-1a-step-1), [10.3](#103-slice-1a-step-2) |
| G1 | Strict proof with `INFINITE` must not add a hang | Never-issued slots exempt; only committed points; one wait per point | [5.1](#51-proof) |
| A4, A5 | Before 1b: aggregate overflow, startup budget ownership, no drain after a startup timeout | Recomputed saturating total; budget in the entry (later moved to the stack, [5.4](#54-one-budget-per-call-slice-1b)); direct transfer | [3.1](#31-what-counts-as-bytes), [5.4](#54-one-budget-per-call-slice-1b) |
| G10 | Before 1b: rearm timeout, close through recovery, removal seen by a sibling, unconditional restart wording | Each specified and tested; wording now conditional here and in `resource_lifetime.md` | [5.3](#53-event-delivery), [2.4](#24-standalone-close), [4.6](#46-other-contexts), [4.5](#45-a-program-that-never-calls-try_recover) |

Whether these resolutions are sufficient is for the re-reviewers to decide.

### Later amendments

Made on 2026-12-21 after the third round. Architecture and Direct3D re-checks of version `af385f3b7b4c...`: PASS WITH NOTES. The three wording corrections from the step 1 reviews resolve those notes. The step 2 rows were added on 2026-12-22, after the GPU safety review of step 2 (PASS WITH NOTES).

| Source | Change | Section |
| --- | --- | --- |
| Step 1 GPU review, N3: resetting a healthy renderer off the owner thread retained one entry per cycle, and the ninth setup was refused | The rule in G8 is narrowed. Any thread may drain and release GPU objects; only window calls and the entry stay with the owner thread. Transfer without a Signal or wait needs a failed drain or a latched failure. | [2.2](#22-entries), [2.3](#23-handover), [2.5](#25-module-lifetime), [4.4](#44-calls-by-state), [5.1](#51-proof), [10.2](#102-slice-1a-step-1), [10.3](#103-slice-1a-step-2) |
| Hosted rendering, architecture review 3: 1b did not cover hosted entries | Limits, who enforces them in hosted files, and what does not apply | [9](#1b-deadlines-recovery-and-public-diagnostics), [10.4](#104-slice-1b) |
| Direct3D re-check, R2-6: what remains after destroying a whole context on another thread was not said | The window stays visible and the entry stays until the owner thread's next setup; what the host must do; exhaustion test | [2.2](#22-entries), [2.3](#23-handover), [10.2](#102-slice-1a-step-1) |
| Direct3D re-check, R2-7: the table in section 0 still had the old orphan rule | Only work that was unproven at shutdown | [0](#0-against-the-owners-decisions) |
| Architecture re-check, 1: no hosted workload validates the byte defaults | Row added | [11](#11-validating-the-defaults) |
| Step 1 reviews, wording correction: the window procedure was said to recognize a record by its user data | Each entry has its own class procedure and knows its window by handle; user data is only compared | [2.3](#23-handover) |
| Step 1 reviews, wording correction: collection was said never to block | It never waits on a fence or event, but a driver can block while finished objects are released | [2.7](#27-collecting-retained-entries) |
| Step 1 reviews, wording correction: a failed upload registration was said to end in normal disposal | Only after `E_OUTOFMEMORY`; any other failure leaves the event unknown and everything is retained | [10.2](#102-slice-1a-step-1), [5.3](#53-event-delivery) |
| Step 2 GPU review, point 1: closing the latch was said to pin the module always | Only on rows 1–6; a failed frame Close or Reset alone can still drain | [2.5](#25-module-lifetime), [4.2](#42-closing-the-latch) |
| Step 2 GPU review, point 2: the allowed trace differences were incomplete | Up to two device checks per proof that waits; no fence read for a never-issued slot | [9](#9-slices) |
| Step 2 GPU review, point 3: the results that count as reported removal were not named | Four codes, including `DXGI_ERROR_DRIVER_INTERNAL_ERROR` | [4.1](#41-three-separate-records), [6](#6-device-loss) |
| Step 2 GPU review, point 4: `accepts_uploads()` was not defined for upload recording poison | False then too, so new fonts return empty | [4.2](#42-closing-the-latch) |
| Entry gate of slice 1b, on the code after hosted slices E and F: the recovery fence added nothing; the budget could not live in an entry that is reused; a debugger does not use up a wait; a removed device was still presented to; one failure field could not name both the first and the deciding failure; a transient stop pinned a DLL for good | Upload fence used; budget on the stack; clock rule; device check before `Present`; two fields; row 6 pins at handover. Limits defined per request | [2.1](#21-inventory), [2.5](#25-module-lifetime), [3](#3-limits-and-accounting), [4](#4-state), [5.4](#54-one-budget-per-call-slice-1b), [7](#7-public-surface), [10.4](#104-slice-1b) |
| Reviews of the slice 1b package, GPU safety and API with architecture, both PASS WITH NOTES: recovery after `window.reset()`; statistics that race with the owner thread; a failed Signal that still arrives had no test; the font rule could lose text for good; status not defined for every mode; owner decisions incomplete | All worked in. One limit check for both kinds of context, a budget for the shutdown of a healthy context | [2.5](#25-module-lifetime), [3](#3-limits-and-accounting), [4](#4-state), [5](#5-proof-waits-and-events), [7](#7-public-surface), [9](#1b-deadlines-recovery-and-public-diagnostics), [10.4](#104-slice-1b), [11](#11-validating-the-defaults) |
| Step 2 GPU review, A-L1 and A-L2: removal reported while creating the quad buffers, by `GetDesc1` in a resize or by a timestamp pair did not latch | Candidate step2b latches as row 6 says; the quad buffers no longer drain first. The merged tree also latches a removal reported by `Map` of a quad upload buffer | [4.1](#41-three-separate-records) |
