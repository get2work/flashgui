# FlashGUI documentation

Read only the guides relevant to the task, including the applicable [roadmap](roadmap.md) phase for planned work. The [project README](../README.md) introduces the library. Check local headers, implementations and examples before relying on a behavior. A design target or roadmap checkbox is not a runtime result.

## Choose a path

| I want to... | Read |
|---|---|
| Start using the library: initialization, drawing, demos, troubleshooting | [Getting started](getting_started.md) |
| Feed mouse, keyboard and text into the library | [Input](input.md) |
| Draw inside your own command list or context | [Hosted rendering](hosted_rendering.md) |
| Build with MSBuild, CMake or vcpkg, diagnose missing headers or regenerate both shader sets | [Build](build.md) |
| Integrate a window, submit a frame or change a public call | [Public API](public_api.md), then [resource lifetime](resource_lifetime.md) for ownership, resize and teardown |
| Trace a frame, split a subsystem or understand a trade-off | [Architecture](architecture.md) for current and target boundaries; [decisions](decisions.md) for rationale and alternatives |
| Change drawing, clipping, blending or HLSL | [Rendering contracts](rendering_contracts.md), [build](build.md) and [testing](testing.md) |
| Investigate stale handles, synchronization or GPU retirement | [Resource lifetime](resource_lifetime.md) and [testing](testing.md) |
| Write a settings window or another UI with `flashgui/ui.h` | [UI guide](ui.md), then [public API](public_api.md#ui) |
| Design a control, layout, theme or animation | [Design system](design_system.md); check [roadmap](roadmap.md) before assuming an API exists |
| Evaluate an optimization | [Performance](performance.md) for baselines, counters and comparable workloads; [benchmarks](../benchmarks/README.md) to run and read the P01 workloads |
| Prepare a change or check a regression | [Coding standards](coding_standards.md) and [testing](testing.md) |
| Decide the gated Phase 3 (DX12 completion) questions | [Owner decisions required](dx12_completion_decisions.md) (answered 2026-12-21; slice 1a accepted on 2026-12-22), with the [completion design](dx12_completion_design.md) |
| Embed FlashGUI in a host that owns recording and presentation (DX11 and DX12 accepted on 2026-12-22 on WARP, plus short [runs on one graphics card](handoff.md#first-graphics-card-run); the [hosted rendering guide](hosted_rendering.md) has examples, the full integration guide does not exist yet; [P17](roadmap.md#p17--hosted-rendering)) | [Hosted rendering requirements](hosted_rendering_requirements.md), then the [hosted rendering design](hosted_rendering_design.md) (public API frozen; slices A–F accepted) |
| Assign implementation, review or verification | [Agents](agents.md) for routing, tools, safety and acceptance |
| Resume a phase or record evidence and gaps | [Roadmap](roadmap.md) for stable task IDs, dependencies, status and next steps |
| Continue P01 or find current state and next steps | [Handoff](handoff.md), then [roadmap](roadmap.md) and [tests](../tests/README.md) |
| Use `cpp`, PIX or RenderDoc MCP, clangd, or a graphics capture | [MCP integrations](mcp.md), then [compdb](../tools/compdb/README.md) for the compilation database |
| Set up a new session | Copy the **entire contents** of [standing brief](standing_brief.md) as plain text. Keep the active request separate. Follow applicable minimums and open only the relevant detailed guides. |

## Standing brief coverage for handoff

This crosswalk maps the original 1,029-line brief by section to the versioned instructions that carry its detail. The short brief retains the common constraints. Keep it and these guides in sync; the table records responsibility, not feature completion.

| Original section(s) | Detailed coverage |
|---|---|
| Project identity; Repository | [Architecture](architecture.md), [standing brief](standing_brief.md) |
| Coding style - owner requirements; Engineering standards | [Coding standards](coding_standards.md) |
| Architecture | [Architecture](architecture.md), [decisions](decisions.md) |
| Rendering standards | [Rendering contracts](rendering_contracts.md) |
| GPU resource management | [Resource lifetime](resource_lifetime.md) |
| Performance requirements | [Performance](performance.md) |
| Shader development; Shader compilation | [Rendering contracts](rendering_contracts.md), [performance](performance.md), [build](build.md) |
| Typography | [Coding standards](coding_standards.md), [architecture](architecture.md), [ADR-007](decisions.md) on shaping and caching, [public API](public_api.md), [roadmap](roadmap.md) (P08) |
| UI framework; Visual design preferences | [Design system](design_system.md), [roadmap](roadmap.md) (P10-P14) |
| Public API design | [Public API](public_api.md), [coding standards](coding_standards.md) |
| Agent orchestration; Agent responsibilities; Multi-agent coordination; Tool usage | [Agents](agents.md) |
| Build - Visual Studio | [Build](build.md), [standing brief](standing_brief.md) |
| Verification requirements; Testing priorities | [Testing](testing.md), [performance](performance.md) |
| Documentation and continuity | [Roadmap](roadmap.md), [decisions](decisions.md), this index |
| Repository safety; Task execution; Completion requirements | [Agents](agents.md), [testing](testing.md), [standing brief](standing_brief.md) |
