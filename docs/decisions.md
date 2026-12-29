# FlashGUI architecture decisions

Recorded **2026-12-21** against `5886689` plus the pre-existing working-tree
edits to the README and integration demos. Dates are recording dates, not claims
about when the choices were first made. **Retained** identifies a baseline choice;
**accepted direction** describes the target, not an available API. Alternatives
explain the constraint, not a history of experiments or benchmark results.

See [architecture](architecture.md) for the source audit and dependency graph,
[roadmap](roadmap.md) for sequencing and [public API](public_api.md) for calls
that exist today.

## ADR-001 — Static library and C++17 consumers

**2026-12-21 · Retained**

- **Context and options.** Consumers include value types and call a small drawing
  API. Requiring a shared runtime or the implementation's newest C++ dialect
  would change adoption and deployment for every application.
- **Decision and rationale.** Keep the static library as the primary distribution
  and C++17 as the public language baseline. Allow newer implementation features
  privately. Keep native D3D interop in opt-in headers so ordinary calls need not
  name a device, command queue or swapchain.
- **Tradeoff and compatibility.** This is not a portable ABI. Win32, DirectWrite
  and DirectXMath still appear in current headers. Match CRT and configuration;
  compile consumers separately from the library PCH. Package declarations alone
  do not establish a working install. See [build](build.md) and
  [coding standards](coding_standards.md).

## ADR-002 — One renderer contract, two backends, three ownership modes

**2026-12-21 · Retained**

- **Context and options.** A standalone app, an app with an HWND, and an app with
  a complete graphics pipeline need different ownership. Separate drawing APIs
  would duplicate layout and clipping; taking over every swapchain would conflict
  with host presentation.
- **Decision and rationale.** Keep DX12 as the default and DX11 explicit. Share
  recording through `c_backend`, but leave execution, state and synchronization
  native. Present only a library-owned chain. A borrowed HWND does not imply a
  borrowed chain. The external owner presents and reports presentation afterward.
- **Tradeoff and compatibility.** Maintain both paths and their distinct failure
  modes. External DX12 needs the actual creation queue; DX11 needs deferred
  context support and serialized immediate access. Preserve all six entry points.
  A successful same-backend initialization is not a rebind; shut down to switch.

## ADR-003 — Embed both shader variants

**2026-12-21 · Retained**

- **Context and options.** Compiling HLSL on startup or shipping loose shader
  files adds runtime dependencies and lookup failures to a library used inside
  other applications.
- **Decision and rationale.** Keep shared HLSL sources and embed separate
  precompiled SM5 and SM6 outputs. Deployment does not require the HLSL compiler
  toolchain or a shader search path.
- **Tradeoff and compatibility.** Generated artifacts can drift. Regenerate both
  sets and check bindings, instance packing and both consumers together. A C++
  rebuild is insufficient. DX12 still uses `D3DCreateBlob`; embedding does not
  remove all system library dependencies. See [build](build.md).

## ADR-004 — Preserve order and the compact primitive path

**2026-12-21 · Retained fast path; accepted direction for additional passes**

- **Context and options.** Sorting by texture can move translucent content across
  intervening draws. A universal instance carrying path, effect and target data
  would charge every simple quad for optional features.
- **Decision and rationale.** Keep the 76-byte instanced quad path. Merge only
  adjacent compatible work in one logical order. An untextured primitive may
  share a run because it never samples. Use specialized ranges or passes for
  future indexed vectors and effects, not global resorting or a larger default
  shader. Evolve `s_draw_list` toward `c_draw_list` without confusing the two.
- **Tradeoff and compatibility.** State changes can still split many runs. Compare
  overlapping content, nested clips and alternating textures on both backends;
  track bytes and GPU work alongside draw counts. Preserve straight-alpha caller
  colors and premultiplied composition. See [rendering contracts](rendering_contracts.md)
  and [performance](performance.md).

## ADR-005 — Explicit ownership behind convenient calls

**2026-12-21 · Accepted direction**

- **Context and options.** Today's global `window`, `render` and `input` couple
  messages to one renderer. More global state cannot isolate two HWNDs. Removing
  the convenience path would force even single-window programs to migrate.
- **Decision and rationale.** Introduce `c_context` as the lifecycle owner, route
  messages per HWND and keep a default-context convenience path. `c_renderer`
  coordinates drawing and frames, not window routing, caches and every optional
  service. Each object has one owner, including on partial initialization.
- **Tradeoff and compatibility.** The current `unique_ptr` globals expose `reset()`;
  a non-owning alias is not a transparent replacement. Preserve existing teardown
  semantics, test them and document any unavoidable migration before changing the
  surface. The concrete representation is open. No second owner or implicit rebind.

## ADR-006 — Validate identity separately from GPU retirement

**2026-12-21 · Accepted direction; CPU identity implemented, native retirement planned**

- **Context and options.** Integer aliases (pre-P03) allowed wrong-kind access and slot reuse.
  A global wait on each free can stall unrelated work; a fixed frame delay cannot
  prove a queue has completed. Simply invalidating a handle can break a list
  recorded before the unload.
- **Decision and rationale.** Put typed generational identity and resource policy
  in `c_resources`. Invalidate logical access separately from retaining recorded
  references and tracking actual submissions through native completion. Abandon
  drops unsubmitted references only. Include descriptors and staging memory, not
  just textures. Avoid routine synchronous waits.
- **Tradeoff and compatibility.** More bookkeeping and temporarily higher residency
  buy safe reuse. Keep already-recorded draws valid. A bare legacy number cannot
  reconstruct a generation; plan an explicit compatibility boundary. Handle layout
  and native retirement mechanisms are not decided here. See [resource lifetime](resource_lifetime.md).

## ADR-007 — Keep DirectWrite; shape before caching glyphs

**2026-12-21 · Retained foundation; accepted direction for typography**

- **Context and options.** Extending the fixed codepoint atlas alone cannot
  represent contextual substitutions, ligatures or fallback faces. Replacing the
  Windows text stack would add another platform dependency.
- **Decision and rationale.** Retain DirectWrite. Move toward shared shaped layout
  for drawing and measurement, caching rasterized glyphs by face, glyph ID and
  rasterization parameters. Keep fractional advances distinct from snapped ink
  positions. A character is not necessarily a glyph.
- **Tradeoff and compatibility.** Shaping and atlas updates need cache policy and
  GPU lifetime tracking. Keep simple family/handle calls. Test changed metrics,
  fallback, line breaks and DPI explicitly rather than claiming the current
  U+0020–U+00FF path already performs shaping.

## ADR-008 — Add advanced drawing without reinterpreting legacy calls

**2026-12-21 · Accepted direction**

- **Context and options.** Positional floats already mean different things in
  `draw_quad_outline` and `draw_circle_outline`. Swapping names or defaults can
  compile old code with different output. Parallel integer/float overloads can
  make calls with `{x, y}` ambiguous.
- **Decision and rationale.** Retain compact existing calls and their parameter
  order. Use explicit geometry, backend-independent colors and named descriptor
  fields for advanced cases. Add distinct, unambiguous entry points where needed;
  do not require C++20 syntax.
- **Tradeoff and compatibility.** More than one spelling may need documentation.
  Verify both source resolution and rendered meaning of old calls. Descriptor
  names and representation are proposals, not commitments. See [public API](public_api.md).

## ADR-009 — Optional UI above the renderer

**2026-12-21 · Accepted direction**

- **Context and options.** Building controls into the renderer would require
  state, input routing and style policy even for applications drawing only
  primitives. Baking visuals into behavior would make custom widgets duplicate
  focus, navigation and capture logic.
- **Decision and rationale.** An optional immediate-mode `c_ui_context` consumes
  input and rendering, never the reverse. Separate reusable behavior from layout
  and customizable presentation. Keep interaction state per context.
- **Tradeoff and compatibility.** Stable identity, disappearing controls and focus
  loss require explicit tests. No widget, theme or effects package may be required
  to initialize or draw with the core. See [design system](design_system.md) and
  [testing](testing.md).

## ADR-010 — Offscreen composition for effects and embedded 3D

**2026-12-21 · Accepted direction**

- **Context and options.** Running optional effects or a 3D scene directly inside
  every UI pass would couple ordinary draws to extra pipelines, state and depth
  requirements. A general game engine is out of scope.
- **Decision and rationale.** Build on render targets and explicit pass dependencies.
  Compose optional effects and embedded 3D viewport results as images at their
  intended position in the UI stream. This preserves surrounding order and clips
  while isolating specialized rendering.
- **Tradeoff and compatibility.** Intermediate targets cost memory and bandwidth;
  track resize, transitions, read/write hazards and completion before reuse.
  Keep both modules optional. No public render-target or viewport API exists at
  this baseline.

## ADR-011 — Layers sort draw commands

**2026-12-23 · Implemented, tested on WARP**

- **Context and options.** The content of a popup is called in the middle of its window, and windows are called in program order. Paint order is another
  one. A draw list per layer copies all instances at the end. Stored popup content needs a second way to draw. Asking the user to call popups last
  breaks the short calls. A depth value does not work with blending.
- **Decision and rationale.** Record into one instance stream as before and sort the draw **commands** before submission. A command already names its
  range of instances, so no backend, shader or upload changes. The calls belong to the renderer and work without the UI.
- **Tradeoff and compatibility.** A window or popup that interrupts another run can cost draw calls. After sorting, `first_instance` need not
  increase from command to command. A frame without layers stays as it was. See [layers](public_api.md#layers).

## ADR-012 — Events go to the controls of the last completed frame

**2026-12-23 · Implemented in slice S1, reviewed**

- **Context and options.** A control could look for events inside its own rectangle while it is being called. Then a press, a release and a key within one
  frame reach controls in call order, not in the order of the events, and what lies on top is only known at the end.
- **Decision and rationale.** `ui.begin_frame` routes all events, in their order, by the records of the last completed frame, before anything new is drawn.
  A click lands on what the user saw, nothing below a popup flashes, and each event has one recipient.
- **Tradeoff and compatibility.** A control takes its first press one frame after it appeared. The UI has to run in every open renderer frame. See
  [frame order](public_api.md#ui).
- **Keyed table (2026-12-28, CPU slice).** Resolve both ends of a click against the visible row keys in the corresponding pictures. A delayed release carries a key, not text or an index. Recheck it through the caller's inverse index. Keep the top key and a double-precision offset, not an entry per row. This requires fixed heights and an application-owned index; no full scan on reorder. See [keyed tables](ui.md#keyed-tables).

## ADR-013 — The first text field comes before shaped text

**2026-12-23 · Accepted and built (`text_field`, value boxes)**

- **Context and options.** P13-003 waits for shaped text (P08-004). Until then no value could be typed and no name entered.
- **Decision and rationale.** The first text field and the value boxes ship earlier, for U+0020 to U+00FF, moving by code point. The dependency on
  P08-004 is waived for them alone. Edits never split a code point, and other characters stay in the value although they show as `?`.
- **Tradeoff and compatibility.** No clusters, no composition window, no undo, one line. P08-004 later replaces the step functions, the public
  signature stays. [ADR-007](#adr-007--keep-directwrite-shape-before-caching-glyphs) still holds for everything else.

## ADR-014 — Windows of the library slow down when nobody sees them

**2026-12-23 · Accepted, implemented, not yet seen in a real window**

- **Context and options.** A minimized window looped about 64 to 100 times per second, a covered or hidden one at full rate, and every program had to
  write its own frame limit. Off by default would have changed nothing for existing programs, and helped none of them.
- **Decision and rationale.** Windows that the library creates start with 10 frames per second while minimized or hidden and 10 while covered. An unfocused one
  keeps its rate, because it is often watched. Windows and swapchains of the host and hosted contexts start with everything off: their loop is not
  ours. Covered is found by looking at the windows above, because flip swapchains do not report it. The wait lies in `end_frame`, after `Present`.
- **Tradeoff and compatibility.** A deliberate change for existing programs: other work in the same loop slows down too, and recordings of covered windows
  show it. One line, `set_frame_pacing(s_frame_pacing::off())`, brings the old behavior back. Tests and measurements in a window of the library
  need it, because on a private desktop every window counts as covered. See [public API](public_api.md#frame-rate-and-slowdown).
- **Limits of the wait.** It never dispatches a message, so no code of the program runs inside `end_frame` because of it. Nothing waits longer than 0.1 s without looking at messages, `wake`
  and closing, so a program that reads its messages between two frames is never taken for a hanging one.

## ADR-015 — A batch keeps descriptors and converts itself again

**2026-12-24 · Implemented, reviewed (pass with notes), tested on a CPU backend at that point.** See the later [hosted WARP results](handoff.md#draw-batch-checks).

- **Context and options.** Large content that stays the same is laid out and converted in every frame. P05-003 asked for immutable lists that reject a replay after a change of scale, font or
  context, which leaves the repair to every program. A buffer that stays on the GPU would also save the copy, but it needs versions, fences and memory limits on both backends, and it cannot
  leave out what is not visible.
- **Decision and rationale.** `c_draw_batch` keeps the descriptors and the instances made of them. The draw copies the visible ones into the frame's stream. After another scale, another renderer
  or an unloaded font it converts again by itself. No backend, shader or lifetime rule changes, and everything can be tested without a device. After a copy both batches take the ids from before it, and
  each alone those of its later items.
- **Tradeoff and compatibility.** The copy and the upload remain. A buffer on the GPU is worth another look when a real program spends more than about 100 µs per frame on repeating unchanged
  batches; the public calls would stay. Left out: tint, scale and rotation of a whole batch, automatic batching.
- **Single items (2026-12-28).** `remove` keeps the replay arrays dense and in paint order. Ids keep their original numbers, not the current array positions. Removal takes linear time so that
  replay needs no extra lookup and repeated additions and removals do not leave a growing list of holes.

## Gate decisions

### 2026-12-29 — P00 complete and P01-001 accepted

Core accepted P00-005 on the [whole Debug x64 solution](build.md#clean-checkout) and P01-001.a on the [tracked runner checks](testing.md#checkout-runner-checks) in the same checkout. This closes P01-001 with its previously accepted children, not P01. The conditional P02 gate below is unchanged.

### 2026-12-21 — Phase 1 conditionally accepted for behavior-preserving P02

- **Decision (Core, on owner authorization).** Phase 1 is conditionally accepted
  for **behavior-preserving P02 only**. P02 is active. This is not performance
  acceptance and not a P01 closure.
- **Unchanged.** The original P01-006.b NO-GO remains open; no overhead figure
  exists or is implied. No P03 until its dependencies land or a separate owner
  decision. Earlier limits stand as limits, not passes: P01-001.a (no Git
  checkout), P01-002.b/c (no CP932 or zero-page layouts), P01-005, P01-007.a–c
  (`cpp` discovery, PIX timing and debug-layer assertion), P00-005, and P03-004
  (broader DX11 retirement).
- **P02-003 / P02-004.** CMake repair (P02-003) is explicitly authorized as P02
  work. P02-004 (`cpp` discovery) is independent of CMake and P02-001. Status
  is kept in the [roadmap](roadmap.md#p02--modular-structure-and-build-parity);
  at this decision neither was proven. Later the same day Core accepted
  P02-003 for local evidence (below); P02-004 stays open.
- **2026-12-21 acceptance (Core, after independent PASS).** P02-001.a/.b,
  P02-002 and P02-003 are accepted for local evidence: 16 archive paths and CRT
  flags matched, 4 pre-fix failures reproduced, and a deliberate CRT mismatch
  gives LNK2038 (one MT vs MD) with an incorrect-expectation negative. Not
  release-port validation, not a performance result. P02 stays open only for
  P02-004. P03 was still gated by P01-005/006 at this point.
- **2026-12-21 acceptance (Core, after independent review, PASS WITH NOTES).**
  P02-004 and P01-007.a are accepted for local evidence, within the
  [accepted limits](../tools/compdb/README.md#accepted-limits). Every P02 item is
  checked; the phase is not declared closed or release-validated. P01
  acceptance stays conditional.
- **P08-001.a/.b accepted.** Core selected only the initial guards, ready
  independently through accepted P01-004, and accepted them on 2026-12-21 after
  independent reviewer PASS. UTF-8 decoding is now strict (maximal invalid
  subpart to U+FFFD, then the `?` fallback); no public API or ABI change.
  Not a P03/P04 or performance waiver; P08-002 and later stay gated.
- **P03 authorized despite open P01-005/006 (owner, 2026-12-21).** Scope is
  P03-001.a (state-table model test only), P03-005 and P03-006 initial
  implementation: per-context binding, typed CPU identity, validation and
  context-local configuration and statistics. Core accepted this first slice
  after independent review for healthy-path recorded retention only.
  Handle representation changed (rebuild, no
  numeric persistence); legacy zero maps to the empty handle. P01-005/006 stay open and are not
  accepted by this decision; no budgets apply retroactively. **Deferred:**
  P03-001.b and P03-003/004/007. No change to native destruction timing,
  waits, fences, command submission or retirement, and no claim of recovery from
  native faults. Logical-ID validity is not GPU-completion evidence. Contract:
  [resource lifetime](resource_lifetime.md#p03-lifetime-freeze).
- **Natural pressure re-entry gate (owner: Performance Engineer).** Performance
  work resumes under natural pressure only after one reliability preflight
  matches the stats-off block and time since first begin together, includes a
  native baseline, and records DWM/DXGI, scheduler and native-comparison traces
  during the affected interval; then two fresh complete controlled sessions with
  a valid A/A. Core accepts. No elevation or setting changes.

## 2026-12-21 — P03-002.b GO: owned DX12 clear parity

- **Authority.** The owner authorized all independently safe P03 slices despite
  open P01-005/006 (not accepted, no retroactive budgets). Graphics Architect and
  GPU Validation Reviewer assessed the scope as a conditional GO for the clear
  alone. This extends the first slice above. Core separately accepted P03-002.a
  (caller opts in before device creation; hardware `context_existing_dx12` passed).
- **Only production change.** In `c_dx12_backend::begin_frame`, change the
  existing clear guard to `!hooked`: one full RTV clear, RGBA (0,0,0,0), no rects,
  on the existing list after target validation, slot wait/reset, the
  `PRESENT -> RENDER_TARGET` transition and `OMSetRenderTargets`, before any draw.
  Not in `submit` (empty lists return early); not the polling guard. Update the
  stale comments in `dx12_backend.h` and `flashgui.cpp`.
- **Unchanged.** No extra execution, barriers, submissions, waits, fences,
  uploads, descriptors, draws, stats, native lifetime or retirement; no DX11,
  shader, draw-list or ABI change. HWND, alpha and drawable count are not ownership
  predicates. External targets (`hooked`) are never cleared (ADR-002).
- **Observable change.** Standalone DX12 margins, empty frames and unbacked sparse
  regions become transparent black; this matches DX11. Cost is unmeasured; no
  overhead or fault-safety claim.
- **Preconditions before acceptance.** (1) Strengthen `tests/owned_pixels` first:
  remove the standalone DX12 empty-frame and margin exemptions, compare the whole
  sparse target, add unbacked sparse samples; the old code must fail. (2) Run the
  identical oracle on original and candidate, unseeded and with a scratch-only
  seeded opaque RTV, Debug and Release, 2 and 3 buffers. (3) `gpu_external_dx11/dx12`,
  `gpu_external_parity`, `gpu_abandon_dx12`, `context_external_dx12` and both demos
  pass; a scratch unconditional-clear mutant must fail the external case.
  (4) Repin `benchmarks/controls/variant.delta` only after review. (5) Update the
  public, architecture, rendering, lifetime and testing docs; independent GPU and
  integrated review before Core acceptance.
- **Status (2026-12-21).** Core accepted P03-002.b and parent P03-002 after
  GPU PASS and independent reviewer PASS WITH NOTES. See [roadmap evidence](roadmap.md#p03--contexts-generations-and-gpu-retirement)
  for the original failures, candidate passes, host negative and integrated checks.
  P03-001.b and P03-003/004/007 still require verifiable safety (no result
  propagation, quarantine, failure-wait or retirement change is authorized here).

## 2026-12-21 — Owner answers on DX12 completion

- **Decision (owner).** All eight [completion decisions](dx12_completion_decisions.md)
  are accepted as recommended, with the owner's refinements to
  [budgets](dx12_completion_decisions.md#5-budgets) (adds a configurable aggregate
  retained-memory limit per library copy, proposed default 1 GiB) and
  [deadlines](dx12_completion_decisions.md#6-deadlines-and-retries) (5 s and 3
  recovery attempts as initial configurable defaults). Limits are not yet
  validated against representative workloads.
- **Authority.** Implementation is authorised without another owner confirmation
  once the revised [design](dx12_completion_design.md) passes independent review
  and no material design change is introduced. Until then P03-001.b, P03-003.b,
  P03-004 and P03-007 stay on HOLD.
- **Follow-up (2026-12-21).** The design passed both reviews for starting slice
  1a, so the HOLD above is superseded for slice 1a only.
- **Constraint.** Waits must not be tightened before the matching lifetime
  protections are implemented and verified.
- **Order.** Standalone, caller windows, composition, checked API and external
  swapchains, then P03-007.

## 2026-12-21 — Hosted rendering requested

- **Decision (owner).** Hosted rendering is a permanent feature
  ([requirements](hosted_rendering_requirements.md), roadmap
  [P17](roadmap.md#p17--hosted-rendering)). It is additive and bound by the
  [H21 restrictions](hosted_rendering_requirements.md#h21-restrictions).
- **Status.** Design in progress; nothing is implemented or accepted.
