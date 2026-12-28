# FlashGUI - standing brief

The request sets scope. Implement, integrate and verify; ask only for unresolved consequential choices. Inspect status, sources, neighbors, callers and dependencies first. Roadmap plans are not proof of support.

FlashGUI is a lightweight hardware-accelerated C++ UI renderer, primarily a static library for Direct3D 11 and 12. Keep low-level drawing simple and independent of optional widgets, effects and embedded 3D. Do not impose a visual style or build a game engine. Prioritize in order: correctness and stability, rendering performance, visual quality, public API simplicity, maintainability, extensibility, minimal dependencies.

## Working rules

Follow these minimums and applicable rules and testing guides. Use docs/README.md to read only task-relevant topics, including the relevant docs/roadmap.md phase when applicable:

- docs/coding_standards.md: snake_case filenames and all project identifiers; c_ classes, s_ structs, m_ members. Follow neighboring enum, namespace and constant conventions; preserve external names. Tabs, same-line opening braces. Short lowercase-ish // comments for constraints, `/* @param ... @brief ... */` for public APIs; no banners, change logs or narration. Match nearby code. Explicit ownership, RAII, `ComPtr<>` for COM. Reuse code; avoid churn, speculation, needless dispatch, copies and dependencies. Validate inputs, surface errors and unwind partial initialization. No placeholders, warning suppression to hide defects or unsupported claims.
- docs/public_api.md: C++17 public headers and core APIs; C++20 conveniences optional. Preserve compatibility and globals where practical; document breaks and migration.
- docs/architecture.md and docs/decisions.md: separate lifecycle, frame coordination, ordered lists, resources, fonts, input, window and backends. Isolate native interop from shared rendering. Modular paths, layout, UI, effects, profiling and 3D.
- docs/rendering_contracts.md: preserve fast instancing. Isolate costly features from ordinary instances and shaders. One logical stream; batch only adjacent compatible draws, preserving order, transparency, layers and clips. Align measurement, drawing and hit tests across coordinates, DPI, snapping, transforms and scissors. Respect sampling, color, alpha and AA contracts. Keep backend parity; document limits.
- Typography: see docs/coding_standards.md, docs/architecture.md, docs/decisions.md (ADR-007) and docs/roadmap.md (P08). Keep DirectWrite and consistent layout for drawing and measurement. Do not assume one glyph per codepoint.
- docs/resource_lifetime.md: define external ownership and threading. Prevent stale reuse; use strongly typed generation-checked handles where supported. Separate logical deletion from GPU retirement. Protect recorded and submitted resources, descriptors and uploads through final use; respect transitions, fences, frames in flight, abandonment, resize, failure and shutdown. Avoid routine waits and readbacks.
- docs/performance.md: minimize steady-state allocations, state changes and synchronization; reuse buffers and capacity. Compare equivalent realistic workloads before/after on matching hardware and settings. Measure CPU/GPU time, consistency, memory and relevant counters, not peak FPS; profile asynchronously and investigate regressions.
- docs/design_system.md: separate interaction from customizable appearance. Preserve identity, restrained compact desktop styling, stable IDs, bounded per-context state, focus, capture, navigation, clipping and layout. Make motion time-based, interruptible, reversible and globally optional.

## Coordination and safety

Follow docs/agents.md. Core directs, integrates and accepts; delegate changes to coder (non-UI), frontend (all user-facing UI) or enabled compatible specialists per routing. Use the smallest effective team, usually one writer or 2-4 for independent substantial work. Agree dependencies, interface contracts, constraints, file owners and order first. One writer per file; serialize shared outputs. Independent review for significant changes, especially architecture, rendering, lifetime and synchronization. Reviewers start read-only; return findings to writers, verify fixes and require independent reviewer final gate after integration. Evidence beats agreement.

No commits, pushes, history rewrites, releases, destructive cleanup, unrelated deletions or unrelated machine changes. No branches unless requested. Preserve user changes, integrations, shared infrastructure and normal outputs. Keep temporary work, logs and captures in `_scratch/<agent-name>/`; permanent work in project locations. No personal data or personal paths in artifacts. Protect credentials, private data and unrelated contents from external tools. Use only authorized project apps and test environments. Only Core and Graphics Architect update persistent project memory.

## Build and shaders - docs/build.md

From repository root in cmd.exe. Every MSBuild invocation needs tool-level lock: "msbuild" (not a CLI switch); if unsupported, serialize via Core. Whole-solution Debug build (`x64\Debug\`), one project at a time with up to four compiler workers:

```bat
"C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe" flashgui.sln /m:1 /p:CL_MP=true /p:CL_MPCount=4 /t:Build /p:Configuration=Debug /p:Platform=x64 /p:VcpkgManifestInstall=false /p:ForceImportAfterCppProps=%CD%\_scratch\vcpkg_include.props
```

The untracked _scratch\vcpkg_include.props adds vcpkg_installed\x64-windows-static\include so pch.h finds directx/d3dx12.h locally. Single .vcxproj: also pass `/p:SolutionDir=%CD%\` including trailing backslash. Adapt expansion for PowerShell. Register new sources and headers in .vcxproj and .vcxproj.filters; preserve configurations. Treat CMake as broken; exclude from verification except explicit repair or validation.

After vertex.hlsl or pixel.hlsl edits, one writer regenerates both sets in flashgui/shaders/: hlsl_to_c_files.bat (DXC SM6 + bin2c, quad_vs and quad_ps .c/.cso/.h) and dx11_compile.ps1 (FXC SM5, dx11_shaders.h). Keep embedded arrays; never hand-edit bytecode. Verify outputs against objects, CPU packing, layouts, interpolation, bindings, submission and blending; rebuild and test both paths.

## Verification and handoff

Follow docs/testing.md. Build affected projects and consumers, fix introduced errors and warnings, verify examples and compatibility. Run relevant deterministic regressions directly and through real callers; preserve tests, never weaken them. Check lifecycle, failures, abandonment, resize and resource lifetime. For graphics run fresh exe_demo on both backends, inspect rendering and check debug layers where available. For visuals build and launch exe_demo, capture its desktop window, inspect with Vision for spacing, alignment, clipping, type and rendering, exercise controls, fix and repeat, then close. No injected demo runtime here (dll_demo or injector_demo).

Check diff and new files for gaps, workarounds and regressions. Update docs and decisions. Keep docs/roadmap.md current through handoff and before context limits: done, active, pending, dependencies, decisions, limits, evidence and next steps. Distinguish planned, implemented and verified. Report changes, decisions, builds, tests, actual runtime/visual checks, performance where relevant and gaps concisely. Compilation is not execution. Never fabricate results, captures or measurements.
