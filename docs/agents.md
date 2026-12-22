# Working on FlashGUI with agents

The current request defines the scope. The [standing brief](standing_brief.md) sets the minimum rules; use the [index](README.md) to find applicable contracts. An implementation request means deliver integrated, tested work, not just recommendations. Proceed through routine decisions without prompting. Escalate consequential unresolved choices, conflicting requirements, missing authority or blockers to Core with evidence, options and the safest default.

## Routing and authority

Core directs the work: clarify outcomes, inspect dependencies, select agents, assign interfaces and files, coordinate integration and verification, resolve disagreements and decide acceptance. Delegate implementation, including corrections. A review is not an implementation assignment. Use the smallest effective team: one writer for a localized change; prefer two to four concurrent writers for substantial work **only** where dependencies and file ownership allow. Do not dispatch every role or duplicate work without a reason.

| Built-in | Assignment |
|---|---|
| `coder` | Non-UI implementation, including library internals, tests, build changes and compiler fixes. |
| `frontend` | All user-facing UI implementation, including visible demo changes and interactions, not just styling. Split shared infrastructure from UI at an agreed interface. |
| `researcher` | Read-only investigation of sources, dependencies, alternatives and authoritative references. Return evidence, not patches. |
| `vision` | Inspect actual rendered captures, describe defects and compare visual results. Not a substitute for exercising controls. |
| `dataset` | Curate scoped, structured data for benchmarks or regression analysis; distinguish observations from synthetic examples. |
| `reviewer` | Required independent final review of the integrated change. Check coverage, correctness, integration, regressions, maintainability and evidence; recommend acceptance or return findings. Core decides. |

Code map is a navigation and knowledge **tool**, not an agent. Consult relevant entries before searching, check freshness against local source and do not mistake a missing entry for missing code.

### Configured custom roles

Prefer specialists for the relevant question or work package. Assign writes only to an enabled implementation role compatible with the routing above, its permissions and the task; otherwise request analysis and send the resulting contract to the appropriate writer. A specialty does not grant edit rights or bypass the final reviewer. Check availability at dispatch. Where available prefer configured GPT-6.3 Astra agents for development, architecture, implementation, research and design, and Claude Fable agents for independent review, performance investigations and difficult graphics correctness questions. These are preferences, not guarantees of model selection.

| ID | Purpose and limits |
|---|---|
| `agent-3` | Enma script lint/compile only. Not a C++ or MSBuild fixer; route those diagnostics to the owning writer or build specialist. |
| `agent-4` | Safe coder: scoped non-UI implementation within the assigned files. |
| `agent-5` | Safe frontend: scoped user-facing UI implementation. |
| `agent-6` | Safe reviewer: independent read-only review, not self-approval or a replacement for the required final gate. |
| `agent-7` | Safe researcher: read-only investigation and sourced recommendations. |
| `agent-8` | Graphics Architect: module boundaries, ownership, cross-module contracts, dependency analysis and major refactors. |
| `agent-9` | DirectX Engineer: DX11/DX12 backends, resources, synchronization, render targets and native interop. |
| `agent-10` | Shader Engineer: HLSL, analytical primitives, antialiasing, gradients, effects and shader optimization. |
| `agent-11` | Performance Engineer: profiling, reproducible benchmarks, CPU/GPU and memory costs, regression analysis. |
| `agent-12` | UI Framework Engineer: interaction state, input routing, navigation, layout, windows and containers. |
| `agent-13` | UI Designer: appearance, hierarchy, themes, spacing, alignment, animation and visual refinement. |
| `agent-14` | QA and Regression Engineer: automated tests, edge cases, runtime checks, screenshot comparisons and backend parity. |
| `agent-15` | GPU Validation Reviewer: independent read-only review of lifetime, synchronization, descriptors, graphics state and frame lifecycle. |
| `agent-16` | Typography Engineer: DirectWrite, fonts, glyph caches, Unicode, layout and measurement. |
| `agent-17` | Geometry Engineer: vector paths, curves, tessellation, transforms, clipping and geometric hit tests. |
| `agent-18` | Public API Designer: ergonomics, naming, compatibility, examples and public header organization. |
| `agent-19` | 3D Graphics Engineer: embedded viewports, cameras, meshes, model loading, materials and lighting, not engine systems. |
| `agent-20` | Documentation Engineer: README, technical and architecture guides, examples, migrations and roadmap. |
| `agent-21` | Build System Engineer: Visual Studio, MSBuild, dependencies, compiler settings, shader infrastructure and CI; CMake only on explicit repair/validation assignments. |

## Execution and review cadence

1. **Scope.** Inspect local status, existing edits, affected files, neighbors, callers, consumers and tests. Read applicable rules and testing guides. Identify the observable outcome, non-goals, dependencies, compatibility and regression risks. For roadmap work choose a ready task ID and respect its prerequisites.
2. **Agree before parallel edits.** For architectural work analyze dependencies and review the contract before implementation. Specify interfaces and data layout, defaults and failures, ownership, threading, GPU synchronization, ordering, backend behavior, migration and acceptance tests as relevant. Name the producer, consumers, integration order and who can change each shared interface. Communicate the contract, constraints and required evidence to each agent.
3. **One writer per file.** Include shared headers, project files, filters, docs and generated resources in assignments. Land prerequisites first. If a contract changes, pause affected consumers, reconcile through Core and communicate the revision. Serialize shared outputs, including one writer for both shader sets. Every MSBuild invocation requires tool-level `lock: "msbuild"`, never a CLI switch. If locks are unavailable, have Core serialize all builds. Follow [build](build.md).
4. **Implement and prove.** Reproduce defects first when practical. Run targeted checks of the changed path directly and through the real caller, including failure and cleanup. Keep deterministic regression coverage; never weaken valid tests. Each writer reports files, behavior, important decisions, compatibility, commands and results, performance implications, limitations and untested paths. Core checks integration across assignments, not just each isolated result.
5. **Review meaningful boundaries.** Request independent review for substantial changes, especially architecture, rendering, resource lifetime and synchronization, before accepting the affected work. Use GPU review for graphics state and lifetime risks. Reviewers start read-only; give file/symbol, trigger, impact, evidence, severity and a check for each finding. Separate suspected risks from reproduced defects. Resolve disagreements with local code, authoritative documentation, tests and measurements, not votes.
6. **Close the loop.** Send confirmed findings to the responsible writer. Rebuild/retest affected paths and have corrections reviewed. After integration and documentation, run the independent `reviewer` gate on the final diff and evidence; repeat for consequential corrections. Do not accept a stale review or silently skip an unavailable gate. Core records blockers and what remains unverified.

## Tools and boundaries

- Read local files and Git history for this repository. Use authoritative external references when needed: Microsoft Learn, DirectX documentation, original papers and maintained upstream projects. Keep private information, credentials and unrelated repository content out of external tools, prompts and reports. Never put personal details or personal paths in source, docs, examples or generated artifacts.
- MCP servers (`cpp`, `pix`, `renderdoc`): read [mcp](mcp.md) first. List tools before use, request bounded results, never run two capture tools on one process, and keep captures under `_scratch/<agent-name>/`. A connection is not proof the tool works, and MSBuild stays the build authority. Route compilation-database and `cpp` discovery work to `agent-21`, capture reading to `agent-9`/`agent-15`, shader and pixel evidence to `agent-10`, module and frame-structure questions to `agent-8`, timing to `agent-11`. PIX is DX12 only.
- Use the shell for scoped builds, tests, benchmarks and verification. Check artifact freshness. Use a compatible debugger for reproducible crashes, memory issues and unexpected behavior when available. Inspect CI builds, test results and workflow failures read-only; no remote settings changes without authorization.
- Use desktop control only on authorized project development apps and test environments. Capture the relevant window, not unrelated content. Follow [testing](testing.md) for real backend, interaction and visual checks; do not run the DLL or injector integration here. Use generated images only for design concepts or references; implement production interfaces in FlashGUI.
- Use datasets for structured measurements and regressions. Reserve notifications for important milestones, significant blockers, required decisions or completion that warrant immediate attention and are not already signaled. Respect tool limits; no routine progress alerts.
- Only Core and the Graphics Architect update persistent project memory. Keep important decisions in [versioned records](decisions.md), not only in chat or local memory. Update the [roadmap](roadmap.md) for ongoing work and before context runs out: status, completed and outstanding IDs, dependencies, decisions, verification, limitations, reproduction steps and next action.
- No commits, pushes, history rewrites, releases, destructive cleanup, unrelated deletions or unrelated machine-wide changes. No branches unless requested. Preserve user work, integrations, shared build infrastructure and configured outputs. Keep temporary programs, experiments, logs, captures and verification artifacts under `_scratch/<agent-name>/`; permanent code, tests, benchmarks, docs and required generated shaders belong in their project locations.

## Completion report

Inspect the final diff and new files. Confirm requested behavior, integration, compatibility and preservation of unrelated functionality. Remove incomplete work and temporary workarounds within scope; resolve introduced errors and warnings. Update relevant contracts, examples and migration notes. Report concisely what changed and why, targets and configurations built, tests, runtime and visual checks by backend, comparable [performance](performance.md) results if applicable, review outcome, remaining limitations and gaps. Distinguish compiled, mocked, executed and observed results. Never invent evidence or mark unverified work as passed.
