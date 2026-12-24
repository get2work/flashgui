# DX12 completion: decisions for the owner

**Status: answered by the owner 2026-12-21; the revised design passed independent
architecture and GPU safety review (PASS WITH NOTES) for starting slice 1a, which was
accepted on 2026-12-22.** Recorded 2026-12-21 from the
working tree. All recommended options are accepted, with refinements to
[5](#5-budgets) and [6](#6-deadlines-and-retries); see the [answer table](#answer-table)
and the [decision entry](decisions.md#2026-12-21--owner-answers-on-dx12-completion). The
options below are kept as the record of what was considered. This brief
covers the open choices in the [completion design](dx12_completion_design.md) and its
independent review. Slice 1a (P03-001.b, P03-004) was accepted on 2026-12-22 for standalone DX12; P03-003.b waits for
slice 2 and P03-007 comes last. **Every number is proposed, not measured.**

## The problem in current code

FlashGUI can lose track of whether the GPU has finished, then carry on as if it had.

- `dx12_frame_resource.h`: the frame wait is `INFINITE`, ignores the OS wait result
  and accepts `UINT64_MAX`, the value every fence shows after device removal.
- `dx12_backend.cpp`: the upload wait has the same faults. If Signal or event
  registration fails after Execute, the upload path returns and its local buffers are
  released while the GPU may still use them.
- `flush_queue()` returns a result, but `wait_for_gpu`, `release_resources`,
  `destroy_texture` and `shutdown` ignore it.
- `end_frame`, `post_present`, `wait_for_gpu`, `release_resources` and
  `release_swapchain_buffers` return `void`, so a host cannot learn that it is unsafe
  to present, resize or destroy. `hosted_demo` presents if the device is not reported
  lost and its window exists; "unknown" passes that check.
- `window.cpp`: `WM_CLOSE` destroys the standalone window immediately, before any
  GPU cleanup.

Three terms: **freeze** = stop all new GPU work but keep everything alive;
**custody** = the private record that keeps it alive; **ticket** = a host-held object
that says whether one specific action is allowed.

## 1. Checked API and legacy calls

**Question:** How does a host find out that it may present, resize or destroy?

- **A. Add an opt-in checked C++17 API; keep the old calls.** Tickets, typed status
  and explicit retry, with `[[nodiscard]]` results.
- **B. Change the existing `void` calls to return a status.** Smaller surface, but
  results are easy to ignore, and one status cannot separate present, resize and
  destroy permission.
- **C. Refuse borrowed swapchains without a checked host.** Safest; breaks every
  current external DX12 host.

**Recommend A, with one condition.** The design says an unchecked host must be
rejected, which conflicts with simply keeping the old calls. Proposed compromise: old
external calls keep their old contract, are documented as *not* covered by the new
guarantee, and never obtain a ticket. Choose C at a later major version if wanted.

**Tradeoffs:** Safe for hosts that opt in, with source compatibility for the rest. Two
paths to test and document. **Unsolved:** old external hosts keep today's risk.
**Blocks:** external-swapchain parts of all four items.

## 2a. Host lease and owner thread

**Question:** What must the host promise while FlashGUI may still be using its objects?

- **A. Exclusive lease, one owner thread.** The host keeps the swapchain, queue, device
  and window alive until FlashGUI confirms disposal. Lifecycle, rendering and recovery
  stay on one thread, which must outlive the lease.
- **B. Lease with calls from any thread.** More flexible; needs locks around GPU calls
  and cannot remove Win32 window-thread rules.
- **C. Documentation only.** No code cost, but nothing detects a violation.

**Recommend A**, for checked hosts only. The host must also supply the queue that
created the swapchain: matching devices do not prove matching queues.

**Tradeoffs:** Clear and testable, with no locking on the frame path. Hosts that render
and pump windows on different threads must adapt or stay on the old calls.
**Unsolved:** FlashGUI cannot stop a host from breaking its promise or ending the
thread. **Blocks:** external release and resize, rebind and caller-window modes.

## 2b. Window and composition close

**Question:** What happens when a window closes before the GPU work is proven finished?

- **A. Hide now, destroy later.** Stop drawing, hide the standalone window and report
  it closed; destroy it only after GPU and composition clearance. If proof never comes,
  keep the hidden window until exit.
- **B. Leave it visible until cleanup finishes.** Simple, but looks hung.
- **C. Keep immediate destruction.** No behavior change, but the safety gap remains.

**Recommend A.** Caller-owned windows stay the caller's responsibility under 2a.

**Tradeoffs:** The user sees a normal close. `is_window_alive()`, which now only calls
`IsWindow`, and quit-message timing need care so existing loops still end.
**Unsolved:** Windows destroys a window when its thread exits.
`WaitForCommitCompletion()` has no timeout parameter, so composition cleanup conflicts
with finite deadlines. The re-review must settle a bounded method; until then,
composition windows stay out of the first slice. **Blocks:** standalone shutdown;
composition modes.

**Amendment, accepted by the maintainer on 2026-12-24:** for windows of the library, transparent or
not, composition clearance means: content and root detached and committed, GPU work proven or
retained. The compositor's own confirmation is not awaited. Ordinary windows have always closed
this way; the sentence covers both on purpose. Caller-owned windows with a composition swapchain
stay as described above. Details: [design 8.2](dx12_completion_design.md#82-composition-slice-4).

## 3. Several EXEs or DLLs in one process

**Question:** Must separate copies of FlashGUI know about each other?

FlashGUI is a static library (ADR-001), so each EXE or DLL has its own copy and state.

- **A. Constrain deployment.** One copy per swapchain/window. Each copy polices itself.
- **B. Resident shared authority.** A shared DLL or named shared state enforces limits
  process-wide. Adds versioning, deployment and shutdown problems and strains ADR-001.
- **C. A plus a best-effort marker on the swapchain.** May catch accidental sharing;
  it is not a lock and cannot enforce process-wide limits.

**Recommend A, plus unload protection:** pin the containing DLL in memory once it has
unresolved work. Documentation alone is not enough: static cleanup or a leftover window
procedure could otherwise run during or after unload.

**Tradeoffs:** Small, with no new dependency. A DLL with unresolved work will not
unload until exit. **Unsolved:** two copies sharing a target go undetected, and limits
apply per copy, not per process. **Blocks:** custody and quota design in every mode.

## 4. GPU work that never resolves

**Question:** What do we do with resources if we can never prove the GPU is done?

- **A. Keep and count them until process exit.** End earlier only on proof or confirmed
  loss. Refuse new work when full; never evict.
- **B. Free them after a timeout.** Bounds memory, but risks GPU use-after-free.
- **C. Terminate the process.** Clear state, but unacceptable for a library in a host.

**Recommend A.** Time passing is not proof. Exit performs no final blocking wait.

**Tradeoffs:** Safe, at the cost of deliberate, bounded retention. Retained references
can keep a host's device alive and appear in debug-layer leak reports.
**Unsolved:** a stuck target cannot be reused; the app may need a restart.
**Blocks:** all four items.

## 5. Budgets

**Question:** How much may one FlashGUI copy hold, including live and retained work?

What the code implies:

- `DXGI_MAX_SWAP_CHAIN_BUFFERS` is 16. Two overlapping rings plus one upload event
  give `2 x 16 + 1 = 33` events. The default 4 buffers use 5, or 9 while overlapping.
- Each frame starts with a 1 MiB upload heap: 4 MiB by default, 32 MiB for two
  16-buffer rings, before growth.
- There are 256 texture slots: 2 internal and 254 for images and fonts.
- A 3840x2160 RGBA8 buffer is about 32 MiB before alignment: about 127 MiB for four,
  506 MiB for 16.

| Limit | Proposed | Why |
| --- | --- | --- |
| **N** entries per copy | **8** | Active windows count too; 4 could reject reasonable tools. |
| **B** bytes per entry | **512 MiB** | Fits four 4K buffers plus uploads and textures. |
| **H** event handles per entry | **33** | Exact worst case above; new events require a new count. |

Worst case per copy: 4 GiB and 264 events. These are ceilings, not preallocation.
Driver-private memory is not included.

- **A. Fixed limits.** Simple, but some valid programs will not fit.
- **B. These defaults, with B adjustable before setup.** One additive config field.
- **C. No limits.** No compatibility cost, but stuck work can grow without bound.

**Recommend B.** Keep N and H fixed.

**Tradeoffs:** Predictable memory and early, clean refusal. This can reject programs
that work today: over 8 contexts, 16 buffers at 4K, or very large images (one
16384x16384 image is 1 GiB before staging). Calls without a config get the default.
**Unsolved:** N x B may exceed a small GPU's memory. **Blocks:** custody reservation,
P03-003.b overlap and P03-007.c.

**Owner refinement (2026-12-21, verbatim; adds to the above):**

> Retain the proposed limits of 8 entries, 512 MiB per entry and 33 event handles per
> entry. Additionally introduce a configurable aggregate retained-memory limit per library
> copy, with a proposed default of 1 GiB. Validate these limits against representative
> workloads before final acceptance. Capacity exhaustion must reject new work safely and
> predictably. Never release potentially in-flight resources to satisfy a limit. Reserve
> sufficient recovery capacity before submitting GPU work. Expose retained resource
> counts, memory usage and capacity exhaustion through appropriate diagnostics.

## 6. Deadlines and retries

**Question:** How long do we wait, and how often may recovery try again?

- **A. 5 s total per blocking operation, then freeze.** Recheck the fence at the
  deadline. Allow at most **3** recovery Signal attempts, each by an explicit host call.
  Stop signalling after one succeeds; non-blocking polls are not limited.
- **B. Shorter, such as 2 s.** Less hanging, but it equals the default Windows GPU
  timeout and could freeze just before Windows reports the loss.
- **C. Keep `INFINITE`.** Never freezes a slow GPU, but can hang the host forever.

**Recommend A.** The Windows default (`TdrDelay`) is 2 s; 5 s leaves time for its reset
to be reported. A deadline must never free anything.

**Tradeoffs:** Bounds these waits, though not time inside a driver or `Present`. GPU
debuggers or heavy hosts may exceed 5 s and cause a freeze, so test overrides are
needed. **Unsolved:** a legacy caller cannot request recovery and stays frozen
until loss or exit. **Blocks:** P03-001.b and P03-004.b.

**Owner refinement (2026-12-21, verbatim; adds to the above):**

> Accept the proposed 5-second timeout and 3 recovery attempts as initial configurable
> defaults. A timeout must transition the affected rendering context into an explicit
> recoverable or terminal failure state. Do not freeze the application, silently block
> indefinitely, or unnecessarily affect independent healthy contexts. Provide actionable
> failure diagnostics and ensure recovery attempts remain bounded. Never interpret
> timeout expiration as proof of GPU completion.

## 7. What counts as a lost device

**Question:** Which errors prove the device is gone, so teardown may proceed?

- **A. A named list, read only from the original device's `GetDeviceRemovedReason()`:**
  `DEVICE_HUNG`, `DEVICE_REMOVED`, `DEVICE_RESET`, `DRIVER_INTERNAL_ERROR` and
  `INVALID_CALL` (all `DXGI_ERROR_*`).
- **B. The same list without `INVALID_CALL`.** Stricter, but if a bad command causes
  removal with that reason, resources stay stuck until exit.
- **C. Today's rule.** Any failed reason, or a removal code from any operation.

**Recommend A.** `INVALID_CALL` from an ordinary operation does not count. Any other
reason, or `UINT64_MAX` with a healthy device, means unknown: freeze and retain.

**Tradeoffs:** Clear and testable. An unlisted driver code causes retention, not unsafe
cleanup. Microsoft's D3D12 page does not enumerate the reasons, so the re-review must
confirm the list. **Unsolved:** loss permits teardown only; event, host and window
duties remain and the device is not recreated. **Blocks:** P03-004.b/.c, terminal
shutdown.

## 8. Order of work

**Question:** Do we start with windows FlashGUI fully owns, or do every mode at once?

- **A. Standalone DX12 first.** Then caller-owned windows and composition, then external
  swapchains through the checked API.
- **B. Everything together.** One final contract, but a large, risky change.
- **C. Tighten the waits now.** Smallest diff, but **unsafe alone**: an early return can
  release upload buffers the GPU is still using.

**Recommend A.** "Owned swapchain" is too broad for the first slice: in caller-window
mode the host can still destroy the window. Proposed order:

1. Answer this brief, revise the design and pass independent re-review.
2. Standalone only: reserve custody and pin upload and frame resources **first**; add
   private results and the freeze gate; then replace the waits and window close.
3. Transactional resize (P03-003.b) for that mode.
4. Caller-owned windows, then composition, once 2a and bounded detachment are settled.
5. Checked API and external swapchains. Until then they keep the old contract.
6. P03-007 asynchronous retirement last, after a separate safety review.

**Tradeoffs:** Smallest useful, reviewable step, with no new public calls at first.
Shared backend code must branch by mode for a while. **Unsolved:** external hosts
remain exposed, and P03-001.b and P03-004 cannot be ticked after step 2 alone.
**Blocks:** the start and scope of all four items.

## Answer table

Answered by the owner on 2026-12-21.

| # | Decision | Recommendation | Main alternative | Your answer |
| --- | --- | --- | --- | --- |
| 1 | Checked API | A: add opt-in API; old external calls stay, without the guarantee | C: refuse unchecked external hosts | A accepted |
| 2a | Host promises | A: exclusive lease, one owner thread | C: documentation only | A accepted |
| 2b | Window close | A: hide now, destroy after clearance | B: keep visible until finished | A accepted, with [amendment](#2b-window-and-composition-close) of 2026-12-24 |
| 3 | Several copies | A: one copy per target; pin a DLL with unresolved work | B: shared process-wide authority | A accepted |
| 4 | Unresolved work | A: keep and count until exit | C: terminate the process | A accepted |
| 5 | Budgets (proposed) | B: N=8, B=512 MiB adjustable, H=33 | A: same values, all fixed | B accepted, with [refinement](#5-budgets) |
| 6 | Waits (proposed) | A: 5 s, then freeze; 3 explicit recovery Signals | C: keep infinite waits | A accepted, with [refinement](#6-deadlines-and-retries) |
| 7 | Confirmed loss | A: five named reasons, original device only | B: exclude `INVALID_CALL` | A accepted |
| 8 | Order | A: standalone, caller window/composition, external | B: all modes together | A accepted |

Accepting the recommendations accepts three visible costs: old external hosts remain unprotected,
some very large workloads are refused, and stuck work may hold memory until exit.
