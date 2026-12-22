# Compilation database for clangd

`generate_compdb.ps1` derives `compile_commands.json` from MSBuild's CL tracking logs. It does not edit sources, project files or compiler metadata. Run from the repository root in `cmd.exe`. Every invocation evaluates projects with MSBuild, even without `-Build`: agents need the tool-level `lock: "msbuild"` for **each** invocation. Use a populated static triplet and the [build prerequisites](../../docs/build.md). The `PROPS` example uses the local include shim; adapt or omit `-Properties` for a normally integrated installation.

## Isolated generation and mixed-root recovery

Use a new run directory per configuration. These commands leave the ignored repository-root database and ordinary build outputs alone:

```bat
set "MS=%ProgramFiles%\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe"
set "PROPS=VcpkgManifestInstall=false;ForceImportAfterCppProps=%CD%\_scratch\vcpkg_include.props"
set "DB=_scratch\p02-provider\release"
set "TARGETS=flashgui,flashgui_tests,ansi_jp,exe_demo,hosted_demo,flashgui_benchmarks,owned_pixels"
powershell -NoProfile -ExecutionPolicy Bypass -File tools\compdb\generate_compdb.ps1 -Configuration Release -Targets %TARGETS% -MSBuild "%MS%" -Properties "%PROPS%" -compile_dir %DB% -Build
```

- `-compile_dir _scratch\<agent>\<run>` accepts two simple names (letters, digits, `_`, `-`). With `-Build` the run must not exist. The script evaluates solution mappings, runs each project's `ClCompile` target using the same properties and follows project references separately. [isolated.props](isolated.props) gives each real project its own intermediate and output directories, including when MSBuild evaluates a reference. Warnings fail the isolated build. **No linking, installation or execution** is verified. Use the [normal build](../../docs/build.md) separately.
- Without `-Build`, `-compile_dir` reads that run's tlogs. Keep configuration, toolchain and properties the same. By default the database goes in the run directory. `-OutFile` overrides the destination; use an existing parent directory.
- **Without `-compile_dir`** the original workflow uses ordinary tlogs, defaults to **replacing the root database**, and `-Build` runs `flashgui.sln /t:<Targets>` with ordinary outputs. Defaults: Debug x64 and `flashgui_tests,ansi_jp,exe_demo,hosted_demo` plus references. x64 only. `dll_demo` and `injector_demo` are excluded. Pass the exact `-MSBuild` used for compilation; `vswhere -latest` can select a different installation.
- Regenerate after changing sources, settings or configuration. A single project's incremental read log can contain both `Hostx86\x64` and `Hostx64\x64` even for the same MSVC version. Tracking doesn't record an attributable compiler for every TU. **Do not pick one, delete logs or merge paths.** Use a new isolated build as above. A failed run may leave intermediate files; do not reuse it as a successful build.

### Which source tree is indexed?

The generator resolves `flashgui.sln`, `SolutionDir` and project paths from the directory two levels above **the script**, not the shell's current directory. `-compile_dir` relocates intermediates only; `-OutFile` relocates JSON only. Neither points at another source tree. A full checkout containing this tooling can run its **own** script with matching dependencies and a fresh run name. The [verify_clean](../verify_clean/README.md) materialization is different: it omits `tools/compdb`, embeds the copy's source paths in its tlogs and uses its own dependency properties. This generator has no alternate source-root argument. Do not point the working-tree script at those logs, remap their paths or claim it verified the copy. For working-tree indexing use the isolated commands above; keep clean-source verification separate.

## Sources of truth and failure checks

- `CL.command.1.tlog` supplies actual commands. Restore upper-cased paths from disk and resolve relative paths from each project. For each active `ClCompile`, require a command and read record. Ignore and report unregistered command entries.
- `CL.read.1.tlog` identifies the compiler through `<compiler dir>\<lcid>\clui.dll`. Require exactly one compiler directory per project, `cl.exe` present and its directory on evaluated `ExecutablePath`. Use the compiler file version for `-fms-compatibility-version`.
- Check required project defines (including case), includes and additional options against recorded arguments; compare language standard, CRT, warning level and PCH mode. This is not a full proof of command equivalence.
- Use evaluated `IncludePath` for `/imsvc` and `/X` to prevent clang from adding another MSVC or SDK. Reject tracked reads outside the repository, compiler directory, `%SystemRoot%` and project `/I` and `/imsvc` roots. Replace MSVC-only `/Yc`, `/Yu`, `/Fp` with `/FI<absolute pch.h>` for clangd.
- Validation failures return 1 without replacing the database. Invocation, build and evaluation exceptions return 2. Check the exit code before using any existing file.

## Duplicate TUs

Keep **every** command. `-Targets` order, then references, determines the first entry clangd selects for each file. Put `flashgui` first for production `dx11_backend.cpp` and `dx12_backend.cpp`; otherwise `owned_pixels` can win with `FLASHGUI_TEST_OWNED_PIXELS`. `runner.cpp` has three entries (including `owned_pixels`), `ansi_tests.cpp` two. `flashgui_tests` comes before `ansi_jp` above. To index the `/DFGUI_ANSI_JP` variants without rebuilding, generate a second complete database and start a separate clangd session:

```bat
mkdir %DB%\jp
powershell -NoProfile -ExecutionPolicy Bypass -File tools\compdb\generate_compdb.ps1 -Configuration Release -Targets flashgui,ansi_jp,flashgui_tests,exe_demo,hosted_demo,flashgui_benchmarks,owned_pixels -MSBuild "%MS%" -Properties "%PROPS%" -compile_dir %DB% -OutFile "%CD%\%DB%\jp\compile_commands.json"
clangd --enable-config=false --compile-commands-dir="%CD%\%DB%" --check="%CD%\tests\runner.cpp"
clangd --enable-config=false --compile-commands-dir="%CD%\%DB%\jp" --check="%CD%\tests\runner.cpp"
```

Repeat for `tests\ansi_tests.cpp`. Check the compiler command, not just the diagnostic count: `--check` includes refactoring-tweak failures. For LSP, open both files, `flashgui/renderer.cpp`, `flashgui/image_decoder.cpp` and `flashgui/dx11_backend.cpp`, wait for background indexing, then request `textDocument/definition` and `textDocument/references` (include declarations; count distinct project file:line pairs) at `c_renderer::begin_frame`, `s_draw_list` in `submit`, `s_registration` in the runner and `verify` in the ANSI test. The last one's callers depend on the active branch. No test executable runs here.

## Negative control

With the same `MS` and `PROPS`, reproduce mixed compiler roots using **real** VS 18 Release compilations in a disposable directory. Requires both host toolchains. Stop if either compilation fails. The second generator invocation should report two compiler directories (exit 1), not a new database; `fc` should show no differences. Use a fresh directory for recovery.

```bat
set "DB=_scratch\p02-provider\negative"
powershell -NoProfile -ExecutionPolicy Bypass -File tools\compdb\generate_compdb.ps1 -Configuration Release -Targets hosted_demo -MSBuild "%MS%" -Properties "%PROPS%;PreferredToolArchitecture=x64" -compile_dir %DB% -Build
copy /b %DB%\compile_commands.json %DB%\before.json
"%MS%" hosted_demo\hosted_demo.vcxproj /t:ClCompile /p:Configuration=Release /p:Platform=x64 /p:SolutionDir=%CD%\ "/p:%PROPS%" /p:flashgui_compile_dir=%CD%\%DB% /p:ForceImportBeforeCppTargets=%CD%\tools\compdb\isolated.props /p:BuildProjectReferences=false /p:PreferredToolArchitecture=x86 /p:SelectedFiles=user_swapchain.cpp /nologo /v:m /warnaserror
powershell -NoProfile -ExecutionPolicy Bypass -File tools\compdb\generate_compdb.ps1 -Configuration Release -Targets hosted_demo -MSBuild "%MS%" -Properties "%PROPS%" -compile_dir %DB%
fc /b %DB%\before.json %DB%\compile_commands.json
```

## `cpp` MCP discovery

[P02-004](../../docs/roadmap.md), 2026-12-21, about 19:18–19:35: **Accepted by Core 2026-12-21 after independent review (PASS WITH NOTES), local evidence.** Counts are in [MCP integrations](../../docs/mcp.md#cpp-semantic-analysis).

**Server requirement:** the Flashpoint gateway must launch the patched `mcp-cpp-server` build (the owner states that the Windows URI defect is corrected), which has a `compdb` provider that recognizes a genuine `compile_commands.json`. It is a third-party tool, not vendored in this repository. The unpatched cargo 0.2.2 build has neither change: it panics on Windows file URIs and accepts only CMake or Meson. These results do not apply to it.

### Accepted limits

- The result depends on the patched third-party server that the gateway launches, which is outside this repository, so it is not a portability guarantee.
- The `components: []` reproduction is historical evidence, not repeated on the patched gateway.
- Direct clangd is the fallback.
- The working gateway setup was made permanent on 2026-12-21 19:45 outside this repository; location, checks and rollback are in [MCP integrations](../../docs/mcp.md#cpp-semantic-analysis). A full PC restart is not yet tested.

### Genuine component discovery versus symbol calls

`cpp_get_project_details` lists `<repository>` itself as a component (`provider_type` `compdb`, generator `Compilation database`). Pass `build_directory=<repository>`. No CMake, synthesized metadata or hand edits are involved.

The ignored root database must be current. A stale one (27 entries, 25 files, 13 registered solution sources missing, including `image_decoder.cpp`) was regenerated, Debug x64, with `MS` and `PROPS` as above (locked MSBuild for both calls):

```bat
set "DB=_scratch\p02-mcp\debug"
set "TARGETS=flashgui,flashgui_tests,ansi_jp,exe_demo,hosted_demo,flashgui_benchmarks,owned_pixels"
powershell -NoProfile -ExecutionPolicy Bypass -File tools\compdb\generate_compdb.ps1 -Configuration Debug -Targets %TARGETS% -MSBuild "%MS%" -Properties "%PROPS%" -compile_dir %DB% -Build
powershell -NoProfile -ExecutionPolicy Bypass -File tools\compdb\generate_compdb.ps1 -Configuration Debug -Targets %TARGETS% -MSBuild "%MS%" -Properties "%PROPS%" -compile_dir %DB% -OutFile "%CD%\compile_commands.json"
```

Result: 43 entries, 38 files, no registered source of the seven projects missing and none extra; MSVC 19.52.37032, SHA-256 `51571845476914974be2730c97803c101702ad67fcfb6716f2cb6065f9c806a4`. `dll_demo` and `injector_demo` remain excluded. The previous database (`a601b569…`) is preserved at _scratch/pre-p02/compdb; historical counts that cite it refer to older source. Evidence (ignored): _scratch/core-p02-004/generate.cmd, generate.log, compare.json.

**Duplicate TUs:** clangd takes the first entry. The root order (`flashgui`, `flashgui_tests`, `ansi_jp` first) indexes the non-JP variant: direct clangd gives `verify` in `ansi_tests.cpp` at lines 158 and 302, and 112 `s_registration` lines. The `ansi_jp`-first database in _scratch/p02-mcp/debug/jp gives 158, 237, 248 and 110. Through MCP only a file-scoped `verify` search on the JP component was made (found line 158).

**Limits**

- A `compdb` component under `_scratch` takes its own directory as source root, so a workspace search there returned 0 matches for real project symbols. Use `<repository>`, or pass `files`.
- Calls can time out while several clangd sessions index at once; the same call succeeded when rerun alone. The calling client (Enma) has a fixed 30 s request limit, read in its installed code. The server's clangd start, index wait and LSP waits can add up past that, and calls queue on one workspace lock. Raising the gateway's discovery timeout does not help. Workaround: make `cpp` calls serially and use a smaller `wait_timeout` (5-10) on the first call to a database. That the server keeps working after a client abort is inferred from code, not tested. See [MCP-F5](../../docs/mcp.md#gaps).
- `analyze_symbol_context` labels data members as `method`, and its `definitions` field may show the declaration while `symbol.location` shows the definition.
- After regeneration new symbols appeared in the running session, but `index_status` still reported 25 of 25 files. Do not use that figure as proof of coverage.
- Zero matches is not proof of absence. Check with direct clangd (the fallback) or grep.

**Comparing counts:** `search_symbols` returns symbol matches, not reference counts. Compare references on the same database, source scope and variant, normalize declaration inclusion and deduplicate `file:line` pairs.

**Reviewer check:** live location sets agreed (`c_renderer` 122/122, `s_draw_list` 19/19, `draw_quad` 81/81, independently chosen `draw_triangle` 6/6) and both duplicate-TU orders confirmed first-entry selection; Core's earlier 123 for `c_renderer` comes from the `backend.h:111` index inconsistency [already described](../../docs/mcp.md#cpp-semantic-analysis).

**History, 2026-12-21 (all superseded)**

- P01 and first P02-004 probes: the then-installed server found no component for the MSBuild database (`components: []`).
- P02-003 probe: generated CMake components were discovered, but symbol calls timed out.
- About 18:37: the cargo 0.2.2 build panicked on the Windows root URI; a forward-slash root returned 0 matches and 0 indexed files (logs: _scratch/core-p02-004/server.stderr.log, forward-slash.stderr.log).
- 18:53: a different gateway binary answered symbol calls on the ignored CMake component _scratch/p02-package/ninja-debug (13 library translation units only).

## Direct clangd checkpoint (not MCP)

Historical: older source and databases than the MCP results above. 2026-12-21, `5886689` plus local changes including `image_decoder.cpp`, VS 18, MSVC 19.52.37029. The isolated Release commands above compiled 40 objects across seven projects; 40 entries for 35 distinct files in each order. Re-reading the same logs in the same order produced byte-identical JSON. The alternate order had exactly the same entry set by output. The 21 conventional Release CL logs and frozen root database compared unchanged across generation. A focused Debug build with `-Targets ansi_jp` also compiled its `flashgui` reference (14 objects total). The mixed-root control failed closed and the fresh `hosted_demo` recovery produced three commands.

clangd 23.1.7, two independent stdio LSP sessions, `--enable-config=false --background-index --pch-storage=memory -j=4` with the respective `--compile-commands-dir`. Both enqueued 35 files, reported indexing complete and exited 0. Results include declarations, definitions and macro expansion sites:

| Query | `flashgui_tests` first | `ansi_jp` first |
|---|---:|---:|
| `c_renderer` (`renderer.h:21`) | 49 | 49 |
| `s_draw_list` (`draw_list.h:66`) | 18 | 18 |
| Runner `s_registration` (`test.h:10`) | 56 | 54 |
| ANSI-local `verify` (definition and callers) | 158, 302 | 158, 237, 248 |

`c_renderer` and `s_draw_list` line sets matched a source scan in each session; no `c_draw_list` symbol. Both duplicate files' selected commands lacked `FGUI_ANSI_JP` in the first session and contained it in the second. `--check` exited 0 on the runner and 3 on the ANSI source (12 tweak failures only) in each order. **Not a clean parse**: LSP reported `too_few_args_in_macro_invoc` in `image_decoder.cpp` (the stb include, now there instead of `renderer.cpp`), unused includes and pragma-pack notes. MSBuild is the build authority.
