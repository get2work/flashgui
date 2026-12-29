# Building FlashGUI on Windows

Use **Visual Studio / MSBuild, x64**, from the repository root. The normal renderer build targets the static library and the application demos. The solution now has ten x64 projects (five at the original baseline); see the [clean checkout results](#clean-checkout) for all ten in Debug. A 2026-12-21 locked build of `/t:flashgui_tests,ansi_jp,exe_demo,hosted_demo,flashgui_benchmarks,owned_pixels` (with `flashgui`: 7 projects), Debug and Release x64, with the existing properties below, reported 0 warnings and 0 errors; it is neither a clean nor a whole-solution build, and `dll_demo`, `injector_demo` and CMake were not part of it. Build success alone does not establish [runtime or rendering correctness](testing.md).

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
| `flashgui_tests`, `ansi_jp` | `flashgui_tests.exe`, `ansi_jp.exe` | Regression runner and its ANSI-window variant; commands in [tests/README.md](../tests/README.md). Not part of the original 2026-12-21 build. |
| `owned_pixels` | `owned_pixels.exe` | Test-only pixel readback of library-owned swapchains; compiles private copies of both backends with a test macro. See [tests/owned_pixels/README.md](../tests/owned_pixels/README.md). |
| `flashgui_benchmarks` | `flashgui_benchmarks.exe` | Seeded workload runner, x64 only; time Release. See [benchmarks/README.md](../benchmarks/README.md). |
| `dll_demo`, `injector_demo` | `dll_demo.dll`, `injector_demo.exe` | Existing integration and support projects, outside the renderer subset |

## Visual Studio, CMake and vcpkg

### Visual Studio

1. Run `vcpkg integrate install` once, open `flashgui.sln`, set the platform to `x64` and build. vcpkg's MSBuild integration installs `directx-headers` into `vcpkg_installed\`, adds its include dir and links its libs (`DirectX-Guids` provides `IID_ID3D12Device` for `d3dx12.h`).
2. From a command line:
   - `MSBuild flashgui.sln /t:Build /p:Configuration=Debug /p:Platform=x64`
   - outputs land in `x64\Debug` (`flashgui.lib`, `exe_demo.exe`, `hosted_demo.exe`, `ui_demo.exe`, `dll_demo.dll`, `injector_demo.exe`, plus the test and benchmark programs listed above)

### CMake

The local package check is described further down under [maintenance](#project-maintenance-and-exclusions).

- CMake builds the static library (same sources, defines, language standard and system libs as `flashgui.vcxproj`) and installs it with a config package. `exe_demo`, `hosted_demo` and `ui_demo` are available behind `-DFLASHGUI_BUILD_EXAMPLES=ON`.
- With vcpkg (toolchain file of a vcpkg root, e.g. the one bundled with Visual Studio):
  ```
  cmake -S . -B build -DCMAKE_TOOLCHAIN_FILE=<vcpkg-root>/scripts/buildsystems/vcpkg.cmake -DVCPKG_TARGET_TRIPLET=x64-windows-static
  cmake --build build --config Release
  cmake --install build --config Release --prefix <prefix>
  ```
  Add `-DVCPKG_MANIFEST_INSTALL=OFF -DVCPKG_INSTALLED_DIR=<repo>/vcpkg_installed` to reuse an existing `vcpkg_installed` instead of installing into the build dir.
- C runtime: CMake's default, the dynamic CRT (`/MD`, `/MDd`), unless `CMAKE_MSVC_RUNTIME_LIBRARY` is set. `-DFLASHGUI_STATIC_RUNTIME=ON` switches to the static CRT (`/MT`, `/MTd`) without a toolchain. The vcpkg toolchain file does not pick the CRT from the triplet in your own builds (only vcpkg's port builds do), so with a `-static` triplet also pass `-DFLASHGUI_STATIC_RUNTIME=ON` or set `CMAKE_MSVC_RUNTIME_LIBRARY`. `flashgui.vcxproj` stays on the static CRT.
- Consumers:
  ```
  find_package(flashgui CONFIG REQUIRED)
  target_link_libraries(app PRIVATE flashgui::flashgui)
  ```
  The installed tree is self-contained: headers are everything under `flashgui/include/`, and `d3d11`, `d3d12`, `dxgi`, `dcomp`, `d3dcompiler`, `dwrite`, `dxguid` and C++17 come with the target. The library works with either CRT, but the consumer has to use the same one it was built with (a mismatch fails to link with `LNK2038 ... RuntimeLibrary`). For a direct, non-flat install use one prefix per CRT. Install both Debug (`lib/Debug`) and Release (`lib`) there before configuring a [multi-configuration consumer](../tests/package/README.md). With `FLASHGUI_INSTALL_FLAT_ARCHIVES=ON`, use a separate prefix per configuration to avoid overwriting the archive.

### FlashGUI through vcpkg

The overlay port has not been restored from a release yet, there is no release tag.

- `ports/flashgui` is an overlay port: it downloads a tagged source archive of `get2work/flashgui` from GitHub and builds the CMake package. `REF` and `SHA512` in `portfile.cmake` are placeholders until a release is pushed.
1. Release: commit, push and tag it. Keep the tag, `project(flashgui VERSION ...)` in `CMakeLists.txt` and `version-string` in `ports/flashgui/vcpkg.json` in step.
   ```
   git push origin master
   git tag v1.0.0
   git push origin v1.0.0
   ```
2. Hash: in `portfile.cmake` set `REF v1.0.0` and `SHA512 0`, run the install from step 3 once. The download fails and vcpkg prints the archive's actual hash, copy it into `SHA512`. Every new tag needs both updated.
3. Consume it as an overlay port:
   - manifest mode (also the vcpkg bundled with Visual Studio): the consumer's `vcpkg.json` lists `"dependencies": [ "flashgui" ]`, its `vcpkg-configuration.json` has a `default-registry` with a baseline (copy the one from this repo) and `"overlay-ports": [ "<path to flashgui>/ports" ]`. Then `vcpkg install --triplet x64-windows-static` or let the CMake toolchain install it on configure.
   - classic mode (a standalone vcpkg clone, the Visual Studio copy has none): `vcpkg install flashgui:x64-windows-static --overlay-ports=<path to flashgui>/ports`.
   - CMake, configured with `-DCMAKE_TOOLCHAIN_FILE=<vcpkg-root>/scripts/buildsystems/vcpkg.cmake -DVCPKG_TARGET_TRIPLET=<triplet>`:
     ```
     find_package(flashgui CONFIG REQUIRED)
     target_link_libraries(app PRIVATE flashgui::flashgui)
     ```
     With `x64-windows-static` the consumer also needs `set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")` (or the cache variable), CMake's default is the dynamic CRT.
4. While developing, `vcpkg install flashgui --head --overlay-ports=<path to flashgui>/ports` builds the tip of `master` without a REF / SHA512 (classic mode only, so a standalone vcpkg clone).
5. Sharing it wider: either keep a git registry of your own (a repo with `ports/` plus a `versions/` database, consumers add it under `"registries"` in `vcpkg-configuration.json`), or send the port as a PR to `microsoft/vcpkg` so it ships in the default registry.
6. Triplets: `x64-windows-static` (`/MT`), `x64-windows-static-md` and `x64-windows` (`/MD`) all build and pass vcpkg's post-build checks. flashgui is always a static library (`vcpkg_check_linkage(ONLY_STATIC_LIBRARY)`), `x64-windows` just gets a static `flashgui.lib` on the dynamic CRT. x64 only.

## Portable setup

The root [manifest](../vcpkg.json) has one dependency, `directx-headers`; [vcpkg-configuration.json](../vcpkg-configuration.json) pins the registry baseline. Use vcpkg MSBuild integration with manifest restore enabled. [Visual Studio](#visual-studio) above describes `vcpkg integrate install` for a developer managing their own setup; do not change shared machine settings to reproduce the local workaround.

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

For a **whole-solution Debug** build from the [standing brief](standing_brief.md):

```bat
"C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe" flashgui.sln /m:1 /p:CL_MP=true /p:CL_MPCount=4 /t:Build /p:Configuration=Debug /p:Platform=x64 /p:VcpkgManifestInstall=false /p:ForceImportAfterCppProps=%CD%\_scratch\vcpkg_include.props
```

`/m:1` builds one project at a time. `CL_MP=true` enables parallel compilation within that project; `CL_MPCount=4` limits it to four compiler workers but does not enable it on its own. For a library or test edit, replace `/t:Build` with `/t:flashgui_tests` to build the library and runner without the other programs.

For Release change only `/p:Configuration=Debug` to `/p:Configuration=Release`. Keep `LinkTimeCodeGeneration` set to `UseLinkTimeCodeGeneration` in Release programs: MSVC 14.52 produced incorrect unwind data with `/LTCG:incremental`. This is separate from ordinary Debug incremental linking, which supports Edit and Continue (`/ZI`).

If invoking a `.vcxproj` directly, **also pass `/p:SolutionDir=%CD%\`**, including the trailing backslash. Otherwise the output, include and library search paths can resolve relative to the project instead of the solution. Build the matching library first; the solution normally orders these dependencies.

## Phase 0 build evidence — 2026-12-21

Core used `5886689` with seven pre-existing working-tree changes (README and integration/support files), VS 18 Community, VCTools `14.52.37025`, `cl.exe` file version `19.52.37029.0`. From the repository root, with `lock: "msbuild"` on each call, Debug x64 `/t:ValidateSolutionConfiguration` returned 0 (configuration check only). The **only builds** were these incremental solution targets, with the log directory already present:

```bat
"C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe" flashgui.sln /t:flashgui,exe_demo,hosted_demo /p:Configuration=Debug /p:Platform=x64 /p:VcpkgManifestInstall=false /p:ForceImportAfterCppProps=%CD%\_scratch\vcpkg_include.props /fl /flp:logfile=_scratch\core-phase0\debug.log;verbosity=normal /nologo /v:m
"C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe" flashgui.sln /t:flashgui,exe_demo,hosted_demo /p:Configuration=Release /p:Platform=x64 /p:VcpkgManifestInstall=false /p:ForceImportAfterCppProps=%CD%\_scratch\vcpkg_include.props /fl /flp:logfile=_scratch\core-phase0\release.log;verbosity=normal /nologo /v:m
```

Both exited **0**. The tails of `_scratch/core-phase0/debug.log` and `release.log` each report `Build succeeded.`, `0 Warning(s)`, `0 Error(s)`. Library compilation and archiving were already up to date. This was neither a clean rebuild nor a whole-solution build. The DLL and support projects were neither built nor run; `hosted_demo` was built only. For future runs use your own `_scratch/<agent-name>/` log directory and check the actual targets, diagnostics and artifact freshness.

## Clean checkout

**2026-12-29 · P00-005 and P01-001.a accepted by Core.** Offline local Git clone, detached at `62802cfd56aeffcb42e6f5b4da4d8f9b88a08054`, initially clean including ignored files (415 tracked files, no previous build outputs). MSBuild 18.13.2.60702, tools 14.52.37025, SDK 10.0.26100.0. Both x64 builds exited 0 with **0 warnings and 0 errors**. Each number below is the fresh object count for a successful project with its [primary output](#solution-and-prerequisites) verified. A dash means not built.

| Project | Debug solution | Release runner and dependency |
|---|---:|---:|
| `flashgui` | 42 | 42 |
| `dll_demo` | 9 | — |
| `exe_demo` | 2 | — |
| `hosted_demo` | 3 | — |
| `ui_demo` | 12 | — |
| `injector_demo` | 1 | — |
| `flashgui_tests` | 49 | 49 |
| `ansi_jp` | 3 | — |
| `owned_pixels` | 7 | — |
| `flashgui_benchmarks` | 5 | — |
| **Total** | **133** | **91** |

To repeat from the repository root in `cmd.exe`, choose a fresh destination under `_scratch/`:

```bat
git clone --local --no-hardlinks --no-checkout --no-recurse-submodules . _scratch/checkout-repeat
git -C _scratch/checkout-repeat checkout --detach 62802cfd56aeffcb42e6f5b4da4d8f9b88a08054
git -C _scratch/checkout-repeat status --porcelain=v2 -b --ignored -uall
```

1. Confirm only detached branch metadata. Stage only the [local shim](#local-setup-with-an-existing-install) and installed `vcpkg_installed/x64-windows-static/` headers and DirectX libraries (43 include files and four libraries across `lib/` and `debug/lib/`) at matching paths in the clone. Verify byte identity.
2. From the **clone root**, use the whole-solution Debug command above with `"/p:VcpkgInstalledDir=%CD%\vcpkg_installed" /nr:false /nologo /v:normal /clp:Summary` appended. Separately set `set "_LINK_=/CGTHREADS:4"` in a fresh prompt there and repeat with `/t:flashgui_tests /p:Configuration=Release` replacing the Debug target and configuration. Check diagnostics and output freshness before the [selected CPU cases](testing.md#checkout-runner-checks).
3. Confirm unchanged tracked and staged inputs. Ignored local evidence: `_scratch/dec29b/checkout/report.md` and adjacent `logs/` (`clone.log`, `stage.log`, `build-Debug.log`, `build-Release.log`, `check.log`, `after.log`, input and artifact hashes). This tested installed dependencies, not restore, CMake or a hermetic build. Only the runner was executed; no demo, integration or benchmark runtime coverage.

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
