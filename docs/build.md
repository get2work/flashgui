# Building FlashGUI on Windows

Use **Visual Studio / MSBuild, x64**, from the repository root. The normal renderer build targets the static library and the application demos. The solution now has ten x64 projects (five at the original baseline); a whole-solution build has wider scope. A 2026-12-21 locked build of `/t:flashgui_tests,ansi_jp,exe_demo,hosted_demo,flashgui_benchmarks,owned_pixels` (with `flashgui`: 7 projects), Debug and Release x64, with the existing properties below, reported 0 warnings and 0 errors; it is neither a clean nor a whole-solution build, and `dll_demo`, `injector_demo` and CMake were not part of it. Build success alone does not establish [runtime or rendering correctness](testing.md).

**Every MSBuild invocation by an agent requires the tool-level `lock: "msbuild"`**, including configuration validation, single projects, incremental builds, rebuilds and both configurations below. This is a tool parameter, **not** an MSBuild argument. If the tool cannot lock, coordinate through Core and run only one build at a time. Don't overlap IDE builds, shader generation or other writers to the same outputs. See [agent coordination](agents.md).

## Solution and prerequisites

- Windows 10/11, Visual Studio 2026 (18) with the x64 C++ desktop tools, MSVC **v145**, and a Windows 10/11 SDK (`WindowsTargetPlatformVersion` is `10.0`). Use a VS developer command prompt or resolve the installed MSBuild path. The Community path below is machine-specific.
- [flashgui.sln](../flashgui.sln) defines Debug and Release on x64 and x86. x86 maps to Win32 project configurations; their settings differ from x64. Preserve them, but do not infer Win32 support or test coverage from these commands.
- On x64 the library uses `/std:c++latest`, `/utf-8`, `/W3`, `NOMINMAX`, Unicode and the static CRT: `/MTd` (Debug), `/MT` (Release). Match configuration, architecture and runtime at the consumer; mixing CRTs can produce `LNK2038`. The [public API](public_api.md) must remain C++17-compatible.
- Both backends are in the same library. For runtime testing use a D3D12 device/driver capable of the embedded SM6 shaders or D3D11 feature level 11_0 or better for SM5. Owned DX12 creation tries 12_1, 12_0, 11_1, then 11_0; device creation alone doesn't guarantee shader support. Owned DX11 creation tries hardware then WARP. No runtime HLSL compilation is needed.

| Solution target | Normal output under `x64\Debug\` or `x64\Release\` | Role |
| --- | --- | --- |
| `flashgui` | `flashgui.lib` | Static renderer |
| `exe_demo` | `exe_demo.exe` | Standalone DX12 / DX11 test card |
| `hosted_demo` | `hosted_demo.exe` | DX12 application-owned window / swapchain examples |
| `ui_demo` | `ui_demo.exe` | The optional UI in a library window, DX12 / DX11. x64 only, C++17, `/W4`, no precompiled header, public headers only |
| `flashgui_tests`, `ansi_jp` | `flashgui_tests.exe`, `ansi_jp.exe` | Regression runner and its ANSI-window variant; commands in [tests/README.md](../tests/README.md). Not part of the Phase 0 evidence below. |
| `owned_pixels` | `owned_pixels.exe` | Test-only pixel readback of library-owned swapchains; compiles private copies of both backends with a test macro. See [tests/owned_pixels/README.md](../tests/owned_pixels/README.md). |
| `flashgui_benchmarks` | `flashgui_benchmarks.exe` | Seeded workload runner, x64 only; time Release. See [benchmarks/README.md](../benchmarks/README.md). |
| `dll_demo`, `injector_demo` | `dll_demo.dll`, `injector_demo.exe` | Existing integration and support projects, outside the renderer subset |

## Portable setup

The root [manifest](../vcpkg.json) has one dependency, `directx-headers`; [vcpkg-configuration.json](../vcpkg-configuration.json) pins the registry baseline. Use vcpkg MSBuild integration with manifest restore enabled. The [README](../README.md) describes `vcpkg integrate install` for a developer managing their own setup; do not change shared machine settings to reproduce the local workaround.

The x64 renderer projects select `x64-windows-static` under `$(SolutionDir)vcpkg_installed`. With integration configured, select the targets in Visual Studio or use these `cmd.exe` commands, separately:

```bat
MSBuild.exe flashgui.sln /t:flashgui,exe_demo,hosted_demo,ui_demo /p:Configuration=Debug /p:Platform=x64
MSBuild.exe flashgui.sln /t:flashgui,exe_demo,hosted_demo,ui_demo /p:Configuration=Release /p:Platform=x64
```

Do not assume a fresh checkout has the dependencies, shim or logs. Do not disable manifest install until the triplet is populated. The include shim below does **not** restore packages or add linker inputs. If `IID_ID3D12Device` is unresolved, check vcpkg's `DirectX-Guids.lib` auto-link and the configuration's library paths, not just the headers. The demos include `flashgui/include` and request `flashgui.lib` from their `pch.h`; the projects also rely on Windows SDK libraries, including D3D11/12, DXGI, DirectComposition, D3DCompiler and DirectWrite.

## Local setup with an existing install

Here the missing include path causes [pch.h](../flashgui/pch.h) to fail on `<directx/d3dx12.h>` without the workaround. Check for `vcpkg_installed\x64-windows-static\include\directx\d3dx12.h`. The shared, untracked `_scratch\vcpkg_include.props` prepends that include directory without replacing other paths. Its effective contents are:

```xml
<?xml version="1.0" encoding="utf-8"?>
<Project xmlns="http://schemas.microsoft.com/developer/msbuild/2003">
  <PropertyGroup>
    <IncludePath>$(MSBuildThisFileDirectory)..\vcpkg_installed\x64-windows-static\include;$(IncludePath)</IncludePath>
  </PropertyGroup>
</Project>
```

Keep the shim at that depth. Both `_scratch/` and `vcpkg_installed/` are ignored. `%CD%` below is **cmd.exe** syntax; in PowerShell invoke a quoted executable with `&` and expand the repository path with `$PWD` instead. Quote expanded arguments containing spaces or PowerShell metacharacters.

Known-good **whole-solution Debug** command from the [standing brief](standing_brief.md) (historical baseline: exit 0, zero warnings; **not** the Phase 0 run):

```bat
"C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe" flashgui.sln /t:Build /p:Configuration=Debug /p:Platform=x64 /p:VcpkgManifestInstall=false /p:ForceImportAfterCppProps=%CD%\_scratch\vcpkg_include.props
```

For Release change only `/p:Configuration=Debug` to `/p:Configuration=Release`. Prefer the solution's named targets for narrower work. If invoking a `.vcxproj` directly, **also pass `/p:SolutionDir=%CD%\`**, including the trailing backslash. Otherwise the output, include and library search paths can resolve relative to the project instead of the solution. Build the matching library first; the solution normally orders these dependencies.

## Phase 0 build evidence — 2026-12-21

Core used `5886689` with seven pre-existing working-tree changes (README and integration/support files), VS 18 Community, VCTools `14.52.37025`, `cl.exe` file version `19.52.37029.0`. From the repository root, with `lock: "msbuild"` on each call, Debug x64 `/t:ValidateSolutionConfiguration` returned 0 (configuration check only). The **only builds** were these incremental solution targets, with the log directory already present:

```bat
"C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe" flashgui.sln /t:flashgui,exe_demo,hosted_demo /p:Configuration=Debug /p:Platform=x64 /p:VcpkgManifestInstall=false /p:ForceImportAfterCppProps=%CD%\_scratch\vcpkg_include.props /fl /flp:logfile=_scratch\core-phase0\debug.log;verbosity=normal /nologo /v:m
"C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe" flashgui.sln /t:flashgui,exe_demo,hosted_demo /p:Configuration=Release /p:Platform=x64 /p:VcpkgManifestInstall=false /p:ForceImportAfterCppProps=%CD%\_scratch\vcpkg_include.props /fl /flp:logfile=_scratch\core-phase0\release.log;verbosity=normal /nologo /v:m
```

Both exited **0**. The tails of `_scratch/core-phase0/debug.log` and `release.log` each report `Build succeeded.`, `0 Warning(s)`, `0 Error(s)`. Library compilation and archiving were already up to date. This was neither a clean rebuild nor a whole-solution build. The DLL and support projects were neither built nor run; `hosted_demo` was built only. For future runs use your own `_scratch/<agent-name>/` log directory and check the actual targets, diagnostics and artifact freshness.

## Source-copy build check

Since 2026-12-23 the check covers eight projects, `ui_demo` included. The numbers below are from earlier runs.

[tools/verify_clean](../tools/verify_clean/README.md) copies the 99 declared build inputs byte-for-byte into a new `_scratch/<name>/source` tree and builds the seven P01 projects (`flashgui_tests`, `ansi_jp`, `exe_demo`, `hosted_demo`, `flashgui_benchmarks`, `owned_pixels` plus `flashgui`) in Debug and Release x64. 2026-12-21 run `core-p01-clean` (locked `msbuild`): 39 fresh objects per configuration, 0 errors, 0 warnings, the library and six executables produced. It checks **files on disk**, including untracked sources, with preinstalled `vcpkg_installed` dependencies; it is **not a Git checkout**, not hermetic, runs no executable itself (tests were run separately from its outputs, see [handoff](handoff.md)), does not verify shader bytes and covers neither the whole solution, CMake nor the compilation database. A later candidate copy of 101 inputs (adding the private image decoder) built 40 fresh objects per configuration with the same seven projects and 0 warnings/errors; both snapshots stand, and the same limits apply.

## Compilation database

For clangd and the `cpp` MCP, [tools/compdb](../tools/compdb/README.md) writes the ignored root `compile_commands.json` from an MSBuild run (locked, never edits projects). It is an analysis aid, not build verification. The gateway's patched `mcp-cpp-server` build reads it as a component; the stock cargo 0.2.2 build does not. P02-004 was accepted by Core 2026-12-21 after independent review (PASS WITH NOTES), local evidence, within its [accepted limits](../tools/compdb/README.md#accepted-limits): [mcp](mcp.md#cpp-semantic-analysis), [P02-004](roadmap.md).

## Regenerating the embedded shaders

[The library project](../flashgui/flashgui.vcxproj) excludes both HLSL `FxCompile` items from Debug and Release x64. MSBuild can succeed with stale arrays. After changing [vertex.hlsl](../flashgui/shaders/vertex.hlsl) or [pixel.hlsl](../flashgui/shaders/pixel.hlsl), assign one writer to regenerate **both** sets. From the root in a Windows SDK developer `cmd.exe`, enter the shader directory, run each step separately and stop on failure:

```bat
cd flashgui\shaders
hlsl_to_c_files.bat
powershell.exe -NoProfile -File .\dx11_compile.ps1
cd ..\..
```

- **D3D12 / SM6:** [hlsl_to_c_files.bat](../flashgui/shaders/hlsl_to_c_files.bat) uses the local `dxc.exe` (`main`, `ps_6_0` and `vs_6_0`), then `bin2c.exe`. Keep `quad_ps.cso`, `quad_ps.c`, `quad_ps.h`, `quad_vs.cso`, `quad_vs.c`, `quad_vs.h` together. The `.c` arrays compile without the C++ PCH. `dx12_shader_loader.h` copies them into blobs using `D3DCreateBlob`. The batch file **pauses** on success and DXC failure; it checks DXC but not the two conversions. `Done.` isn't sufficient evidence. Compare each array's bytes, length and declaration against the newly compiled object.
- **D3D11 / SM5:** [dx11_compile.ps1](../flashgui/shaders/dx11_compile.ps1) resolves SDK `fxc.exe` on PATH or accepts `-fxc` with the compiler path. It compiles `main` with `/WX /O3`, `vs_5_0` and `ps_5_0`, stages `dx11_quad_vs.cso` and `dx11_quad_ps.cso` under `_scratch/dx11/shaders/`, and writes both arrays to **`flashgui/shaders/dx11_shaders.h`**. `dx11_backend.cpp` includes it directly. Check both arrays against those objects; the scratch objects are not deliverables.

Never hand-edit bytecode. Inspect the generated diff, CPU instance packing, input layouts, interpolation, resource bindings, submission and blending on both backends. Rebuild the affected library and consumers, then [test both paths](testing.md). No shader regeneration is implied by the build logs above.

## Project maintenance and exclusions

Register each source/header in the appropriate `.vcxproj` **and** `.vcxproj.filters` with matching item type (`ClCompile` / `ClInclude`) and logical filter. Preserve configurations, PCH rules, outputs and the shader workflow. See [coding standards](coding_standards.md).

**CMake is not part of the reference build** and is verified only when explicitly assigned. P02-003 repaired it and a local Ninja check passed (status in [roadmap P02](roadmap.md#p02--modular-structure-and-build-parity), accepted for local evidence only). Defaults: static core, dynamic CRT (`/MD[d]`), no examples. `FLASHGUI_STATIC_RUNTIME=ON` selects `/MT[d]` unless `CMAKE_MSVC_RUNTIME_LIBRARY` is set; keep one install prefix per CRT. Direct installs put Release in `lib` and other configurations in `lib/<config>`, so install both before configuring a consumer. `FLASHGUI_INSTALL_FLAT_ARCHIVES=ON` is the vcpkg-port layout and needs a prefix per configuration. Procedure and the CRT-mismatch negative: [tests/package](../tests/package/README.md). Not verified: the vcpkg port restore, archive and fixup; the port `REF`/`SHA512` are unresolved. CMake runs by agents also take the `msbuild` lock.
