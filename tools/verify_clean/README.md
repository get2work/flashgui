# P01 clean source-tree check

Run from the FlashGUI root in `cmd.exe` with Python 3.9+ (standard library). This checks the **files on disk**, including untracked project sources, not what a Git checkout would contain. It never stages, checks out or commits files. With `.git` present, Git on PATH is required for a read-only `check-ignore --no-index` check. An archive without `.git` uses the same input rules but cannot verify ignore status.

Choose a **new** `_scratch` directory name for each invocation (letters, digits, `_` and `-`, starting with a letter or digit). Keep it short for MSVC path limits. The name is not a path. An existing run is never cleaned, resumed or overwritten. A failed run can leave partial results; do not use its binaries.

## Prepare only

```bat
python -B tools\verify_clean\verify_clean.py build-check-inputs --prepare-only
```

This does not invoke MSBuild or need an installed triplet. It writes `_scratch\build-check-inputs\source\` and `inputs.tsv` next to `source` (relative path, tab, SHA-256 of the exact bytes). Repeat the same command to check that reuse fails. To compare runs, compare their manifests. `--prepare-only` is not a prerequisite for the build command.

- The solution, eight projects and matching filters, C/C++ sources and headers, ANSI manifest, vcpkg manifests, embedded shader arrays and declarations, HLSL, shader scripts and project metadata are copied byte-for-byte. Source directories and project names are explicit in `inventory()` and `projects`. Keep those lists in sync if adding a directory or project. New `.cpp` and `.h` files in the selected directories must be registered in both project and filters; `flashgui/images/stb_image.h` is the existing unlisted include.
- Missing, duplicate, redirected, unexpected or unregistered build inputs and mismatched project/filter items or x64 solution mappings fail preparation. No recursive copy of ignored workspaces, previous objects, binaries, `.cso`, local IDE settings, dependency trees or the two unrelated demo projects. The solution itself is unchanged, so it still **names** those projects. Do not use `/t:Build` here.

## Build and verify Debug and Release x64

Use a trusted local Windows source tree and the [VS 18 / v145 prerequisites](../../docs/build.md). Populate `vcpkg_installed\x64-windows-static` first, including `include\directx\d3dx12.h` and both `debug\lib` and `lib` DirectX libraries. No restore or downloads. Pass the installed absolute path to `MSBuild.exe`; for example:

```bat
python -B tools\verify_clean\verify_clean.py core-p01-clean --msbuild "%ProgramFiles%\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe"
```

**Agents: set tool-level `lock: "msbuild"` on the entire command**, covering both serial invocations. Do not pass the lock on the command line. Do not overlap IDE builds or source edits.

The script prepares a new tree, then invokes MSBuild from the repository root on `_scratch\core-p01-clean\source\flashgui.sln` for `/t:flashgui_tests,ansi_jp,exe_demo,hosted_demo,ui_demo,flashgui_benchmarks,owned_pixels` plus their `flashgui` dependency. It sets `/p:VcpkgManifestInstall=false`, `/p:VcpkgInstalledDir=%CD%\vcpkg_installed` and imports [deps.props](deps.props) via `ForceImportAfterCppProps` for the matching include/library paths. No ignored `_scratch` shim is needed. It disables automatic response files and `Directory.Build.props`/`targets` imports. Normal toolchain, SDK and user property sheets still apply; this is not a hermetic build.

- Exit 0 in build mode requires both builds and checks. The script requests English output, treats warnings as errors and requires the English zero-warning/zero-error summary. It stops at the first failure. See `debug.log` and `release.log` in the run directory. Root and home paths are redacted from these logs; keep native MSVC intermediates, tracker files and symbols local as they can contain absolute paths.
- Outputs are in `source\x64\Debug` and `source\x64\Release`. Checks cover input identity, nonempty fresh objects, library and seven executables, MSVC tracked reads of sources, headers, manifest, objects and installed DirectX dependencies, each link's isolated `flashgui.lib`, and the legacy consumer's C++17/no-PCH/static CRT command. Repository-local tracked reads must be in the isolated tree or installed triplet. Missing tracker evidence fails verification.
- No executable is run. This does not regenerate shaders, verify embedded bytes against HLSL, run [tests](../../tests/README.md), validate rendering, prove a clean checkout, or check the whole solution, CMake or the compilation database.
