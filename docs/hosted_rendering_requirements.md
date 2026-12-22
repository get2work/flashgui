# Hosted rendering: owner requirements

Recorded by Core from the owner's brief of 2026-12-21. Condensed, not verbatim; every requirement is kept and numbered. This is the contract for design, implementation and review. It is not evidence that anything exists.

**Objective.** FlashGUI can be embedded in an application that already owns its device, command recording, render targets, synchronization and presentation, and records its UI into the host's existing pass. Permanent, documented, tested, on DX11 and DX12. Additive: standalone rendering, external ownership contracts, compatibility and public drawing APIs are preserved.

## H1 Current state first
Inspect the repository before proposing anything: existing caller-owned device, swapchain and external paths, frame lifecycle, completion guarantees, reusable resource management, related roadmap tasks. Extend existing abstractions; no duplicate functionality. The owner's example APIs express intent, not current code.

## H2 Architecture
1. A distinct hosted mode, clearly separate from standalone and from existing external device/swapchain rendering. Prefer a typed mode over several booleans.
2. Integrates with `c_context` and independent renderers: several contexts, different devices, hosted and standalone together in one process, explicit initialization and shutdown, independent ownership, deterministic frame lifecycle.
3. No new global mutable rendering state or singletons. The global convenience API is preserved.
4. Hosting behavior is isolated behind the backend abstraction, not scattered as conditionals. Batching and fast paths are preserved.

## H3 Public API
1. Minimal, C++17, D3D types only in the backend-specific headers, configuration structs for initialization and frame parameters. Adapt names to FlashGUI conventions.
2. Intended shape: `s_hosted_dx12_config` (device, frame count, render target format; graphics queue and RTV heap only if really needed), `s_hosted_dx11_config` (device, immediate context), `s_hosted_dx12_frame` (command list, render target handle, width, height, frame index), `s_hosted_dx11_frame` (RTV, width, height), `begin_frame_hosted(frame)`, `end_frame_hosted()`, and equivalents of `hosted_resize(width, height)`, `shutdown_hosted()`, `is_hosted()`, `get_render_mode()`.
3. Integrate with checked APIs and the frame outcome model. Initialization, recording and shutdown failures are observable; no `void` where it hides a meaningful failure.
4. Do not require host objects FlashGUI does not need. Ordinary drawing stays simple; no unnecessary duplicate API.

## H4 Ownership
1. In hosted mode FlashGUI never creates: devices, DXGI factories for presentation, swapchains, host back buffers or RTVs, command queues, command allocators, command lists, private completion fences, presentation infrastructure, windows.
2. It never assumes ownership of the host's window, device, swapchain, queue, command list, immediate context, render targets, descriptor heaps or synchronization objects.
3. Follow documented COM conventions; distinguish borrowed from retained references; balance every `AddRef`; never release a reference FlashGUI did not acquire; document required lifetimes; keep no frame-scoped pointer beyond its validity.

## H5 FlashGUI-owned resources
Atlases, images, buffers, uploads, SRVs, internal descriptor storage, PSOs, root signatures, input layouts, states and samplers may be created on the supplied device. Reuse the resource manager, generation-checked handles and cross-context validation. Resources stay valid for all GPU access. No needless duplication; no per-frame GPU resource creation in steady state.

## H6 DX12 recording
1. The host supplies an open graphics command list; FlashGUI records into it.
2. FlashGUI never calls `ExecuteCommandLists`, `Present`, `Present1`, `ResizeBuffers`, `ResizeBuffers1`, list `Reset` or `Close`, allocator `Reset`, queue `Signal` or `Wait`. No own submissions, no hidden synchronization.
3. The host owns allocators, list lifetime, submission, completion tracking, presentation, back-buffer transitions and the swapchain.
4. FlashGUI binds the supplied target, viewport, scissors, its pipeline state and resources, and records the ordered draw list with batching and transparency order kept. It never clears the target. The target may be offscreen; never assume a swapchain.

## H7 DX12 resource states
Explicit contract: the host supplies the target in `RENDER_TARGET` (or equivalent) and gets it back in that state; no transition to `PRESENT`; no assumed initial states. FlashGUI handles barriers for its own resources. Document responsibilities for targets, uploads, SRV access, reuse, transitions and render-pass boundaries. Record nothing illegal inside a native render pass; provide a separate preparation or upload-recording stage if needed.

## H8 DX12 graphics state
Document every state category modified (pipeline state, root signature, descriptor heaps and tables, root constants, vertex/index buffers, topology, viewports, scissors, render targets, blend factor, stencil reference). Do not claim restoration of state D3D12 cannot query. The caller rebinds affected state; an optional restoration mechanism must add no mandatory cost. The host can keep drawing in the same list afterwards.

## H9 GPU completion (critical)
1. Hosted mode must not weaken Phase 3 guarantees. A frame index alone does not prove completion.
2. Design an explicit host-coordinated completion contract. Evaluate: host fences and values, completed submission tokens, explicit completion notification, checked slot availability, caller-confirmed abandonment. Choose what fits the existing completion and lifetime architecture.
3. Distinguish: recording; recorded but unsubmitted; submitted; abandoned; completed; failed submission; unknown completion; device removal.
4. `end_frame_hosted` never means the GPU is finished. Never reuse, overwrite or destroy anything a recorded or submitted list references, including before submission.
5. Several frames in flight without needless serialization. If completion cannot be established return an explicit failure or busy state. No hidden waits. Never silently discard unresolved work.
6. Integrate retention limits, quarantine and shutdown contracts. Independent review of this design comes before any production change to resource lifetime.

## H10 DX11
1. Use the caller's device and immediate context; create neither; no private deferred context for ordinary hosted rendering; no `Flush`; no `ClearState` as restoration.
2. Bind the supplied RTV, set viewport, scissors and own state, draw the list, keep the target's contents.
3. Preserve and restore all modified state: render targets and depth view, input layout, vertex and index buffers, topology, rasterizer, viewports, scissors, blend state/factors/mask, depth-stencil state and reference, shader stages with class instances, constant buffers, SRVs, samplers. Account for hazard-induced unbinding. Restore even after a recoverable failure. Balance captured references.
4. Document unavoidable restrictions; measure the cost.

## H11 Fonts and images
Existing APIs and behavior are preserved: atlases, measurement, images, destruction, invalidation, uploads during active frames. On DX12, uploads are recorded through host-provided recording infrastructure, never private allocators, lists, queues or fences, and stay alive until the GPU work completes. Define behavior for loads outside a frame; deferred uploads have explicit pending readiness and correct drawing; cancellation and failure are safe. Existing shaders and bytecode are reused.

## H12 Resize and targets
The host resizes. Hosted resize only updates FlashGUI dimensions, projection and internal resources. No stale RTVs across frames. Support changing dimensions and targets between frames, zero-size or minimized, fractional coordinates, DPI, snapping, clipping. Validate before recording; reject invalid configurations safely. Handle format and sample-count compatibility without assuming `R8G8B8A8_UNORM`; document supported formats and samples; pipelines replaced after a format change stay alive while in flight.

## H13 Lifecycle and input
1. No window creation, window procedures, message pumping, input polling, cursor changes, presentation or event loop. Pushed input is preserved; the host may supply input and timing.
2. Draw-list clearing and abandonment semantics are kept.
3. Deterministic results for: begin before initialization, nested begin, end without begin, shutdown or resize during recording, repeated shutdown, initialization after a failure, mixing hosted and standalone calls, invalid or mismatched devices, unavailable frame resources. No partial state after a failure.

## H14 Shutdown and recovery
Release only what FlashGUI owns or retained. The host stays fully usable. Support normal shutdown, partial initialization failure, repeated shutdown, abandoned recording, pending submission, outstanding work, device removal, reinitialization. If safe destruction needs the host, provide a checked shutdown. Never silently free unresolved resources; no unconditional waits. Identity and invalidation guarantees hold.

## H15 Performance
No per-frame pipeline or heap creation, unjustified device queries, needless allocation, redundant geometry, draw-list copies, hidden submissions or synchronization. Instanced fast path and ordered batching stay. Measure and document initialization, empty frame, representative UI recording, DX11 capture and restore, upload cost, steady-state allocations, GPU behavior, with the existing benchmark method. No claims from theory; acceptance criteria are not weakened.

## H16 Permanent tests
Real D3D execution where supported plus deterministic fault controls.
1. **Initialization and ownership:** success; invalid device or context; mismatched device; partial cleanup; repeated init and shutdown; context isolation; host object lifetime.
2. **Rendering:** primitives, text, images, alpha, overlapping transparency, order, nested clips, DPI, fractional positions, several target sizes, empty list.
3. **Host integration:** host content stays visible; host draws before and after; DX11 restoration; documented DX12 rebinding; host-controlled present, resize and transitions; host keeps rendering after shutdown.
4. **GPU lifetime:** frames in flight, delayed completion, slot exhaustion, abandoned recording, destruction during recording and before submission, deferred uploads, descriptor reuse, shutdown with outstanding work, removal and failure paths.
5. **Ownership enforcement:** instrumentation proves no prohibited creation, submission, resize or present call; not only source searches or pictures. Debug layers and live-object reports where available. Every fixed defect gets a regression where practical.

## H17 Demo
`hosted_demo` or a new standalone example, DX11 and DX12: an ordinary host creates its device and presentation, manages synchronization, begins its work, draws a visible background, calls FlashGUI, draws a visible foreground, restores or rebinds state, submits and presents, handles resize, shuts FlashGUI down and continues rendering. Shows text, shapes, images, clipping, transparency, resize. Simple enough to serve as integration documentation.

## H18 Build and verification
C++17 public headers, static CRT, Debug and Release x64, no new dependencies, existing conventions, MSBuild (lock `msbuild`) as the authority. Register sources in projects, filters and supported CMake targets. Library, `exe_demo` and `hosted_demo` build and run; existing and new suites pass; headers compile alone; package and consumer compatibility hold; zero warnings and errors. Visually verify both backends with screenshots; use PIX and RenderDoc where available; no administrator rights. Close test applications.

## H19 Documentation
Architecture, minimal DX11 and DX12 integration, initialization and shutdown, recording, completion duties, frames in flight, ownership, transitions, state preservation, uploads, resize, formats, errors, threads, performance, complete examples, plus a concise integration guide readable without internals knowledge. Update README, roadmap, handoff, architecture, resource lifetime, public API and changelog where applicable.

## H20 Review
Independent review of ownership contracts, completion guarantees, retention, state preservation, failure handling and API compatibility. All blocking findings are resolved before acceptance.

## H21 Restrictions
Do not: change the `s_draw_list` public API; remove or change owned-device initialization; break external ownership contracts; redesign fonts; modify shaders or bytecode; add dependencies; change the CRT; require an engine; add global singletons; add hidden waits or submissions; weaken GPU safety; rewrite unrelated code; touch unrelated projects; commit, stage or push.

## H22 Execution
A permanent roadmap feature with dependency-aware tasks and acceptance criteria. Identify overlap with Phase 3 completion, lifetime work and render targets. Implement independent work immediately; resolve prerequisite lifetime work before dependent runtime behavior. Continue through architecture, implementation, integration, tests, review and documentation without stopping at a plan and without needless approval requests. Keep the handoff current.

## H23 Done when
Both backends are verified; drawing APIs unchanged; standalone and external behavior preserved; no prohibited infrastructure, submission, presentation or resize; lifetime demonstrably safe; frames in flight, textures and fonts work; host state requirements met; Debug and Release and all regressions pass; demos visually verified; architecture and GPU safety reviews pass; documentation complete. The final report covers: summary, final API, ownership table, minimal examples, build and test results, lifetime evidence, performance, limitations, remaining dependencies, and separates implemented, compiled, executed, independently verified and unverified.
