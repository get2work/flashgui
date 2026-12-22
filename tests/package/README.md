# Installed C++17 consumer

Run from the repository root in a clean x64 VS developer `cmd.exe` with CMake, Ninja and [local dependencies](../../docs/build.md#local-setup-with-an-existing-install). Use a **new** scratch folder for each run. Use tool lock `msbuild` for agent builds, including through CMake. Stop at the first unexpected failure. No toolchain, restore or network is needed.

```bat
set "work=%CD%\_scratch\package_check"
mkdir "%work%\temp"
set "TEMP=%work%\temp"
set "TMP=%TEMP%"
set "CMAKE_TOOLCHAIN_FILE="
set "deps=%CD%\vcpkg_installed\x64-windows-static"
set "configs=Debug;Release;RelWithDebInfo;MinSizeRel"
cmake -S . -B "%work%\mt" -G "Ninja Multi-Config" "-DCMAKE_CONFIGURATION_TYPES=%configs%" -DCMAKE_PREFIX_PATH="%deps%" -DFLASHGUI_BUILD_EXAMPLES=ON -DFLASHGUI_STATIC_RUNTIME=ON
cmake --build "%work%\mt" --config Debug
cmake --build "%work%\mt" --config Release
cmake --install "%work%\mt" --config Debug --prefix "%work%\static"
cmake --install "%work%\mt" --config Release --prefix "%work%\static"
cmake -S tests/package -B "%work%\consumer" -G "Ninja Multi-Config" "-DCMAKE_CONFIGURATION_TYPES=%configs%" -Dpackage_prefix="%work%\static" "-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded$<$<CONFIG:Debug>:Debug>"
cmake --build "%work%\consumer" --config Debug
cmake --build "%work%\consumer" --config Release
cmake --build "%work%\consumer" --config RelWithDebInfo
cmake --build "%work%\consumer" --config MinSizeRel
"%work%\consumer\Debug\package_consumer.exe"
"%work%\consumer\Release\package_consumer.exe"
"%work%\consumer\RelWithDebInfo\package_consumer.exe"
"%work%\consumer\MinSizeRel\package_consumer.exe"
```

Expect `exe_demo` and `hosted_demo` in the build, not the package. **Install both configurations before configuring the consumer.** A shared archive path fails configuration. Each consumer must exit 0 after two expected missing-swapchain diagnostics; the null inputs exercise both entry points without creating devices. This is not a rendering test.

### Archive selection

With only Debug and Release installed, `RelWithDebInfo` and `MinSizeRel` must link **Release**, not the first archive CMake finds (often Debug). The consumer checks the selected archive path after linking. The package supplies this fallback only if Release exists, the requested configuration is absent and the caller has not set the corresponding `CMAKE_MAP_IMPORTED_CONFIG_*` variable.

Test caller precedence before adding any more archives. Deliberately select Debug and match its CRT (`MultiThreadedDebugDLL` instead for a dynamic CRT package). `expected_config` sets the test expectation only.

```bat
cmake -S tests/package -B "%work%\mapped" -G "Ninja Multi-Config" "-DCMAKE_CONFIGURATION_TYPES=RelWithDebInfo;MinSizeRel" -Dpackage_prefix="%work%\static" -DCMAKE_MAP_IMPORTED_CONFIG_RELWITHDEBINFO=Debug -DCMAKE_MAP_IMPORTED_CONFIG_MINSIZEREL=Debug -Dexpected_config=Debug -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreadedDebug
cmake --build "%work%\mapped" --config RelWithDebInfo
cmake --build "%work%\mapped" --config MinSizeRel
"%work%\mapped\RelWithDebInfo\package_consumer.exe"
"%work%\mapped\MinSizeRel\package_consumer.exe"
```

Install all four configurations together into another prefix. With no mapping, each newly installed archive must now be selected by name, not redirected to Release. Omit the runtime argument for a dynamic CRT package.

```bat
cmake --build "%work%\mt" --config RelWithDebInfo
cmake --build "%work%\mt" --config MinSizeRel
cmake --install "%work%\mt" --config Debug --prefix "%work%\all"
cmake --install "%work%\mt" --config Release --prefix "%work%\all"
cmake --install "%work%\mt" --config RelWithDebInfo --prefix "%work%\all"
cmake --install "%work%\mt" --config MinSizeRel --prefix "%work%\all"
cmake -S tests/package -B "%work%\exact" -G "Ninja Multi-Config" "-DCMAKE_CONFIGURATION_TYPES=%configs%" -Dpackage_prefix="%work%\all" "-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded$<$<CONFIG:Debug>:Debug>"
cmake --build "%work%\exact" --config RelWithDebInfo
cmake --build "%work%\exact" --config MinSizeRel
"%work%\exact\RelWithDebInfo\package_consumer.exe"
"%work%\exact\MinSizeRel\package_consumer.exe"
```

### CRT compatibility

Negative control against the original `/MT` Release package, in a separate consumer build using default `/MD`:

```bat
cmake -S tests/package -B "%work%\mismatch" -G "Ninja Multi-Config" -Dpackage_prefix="%work%\static"
cmake --build "%work%\mismatch" --config Release
```

Expect configuration success and **link failure** `LNK2038` for `RuntimeLibrary` (`MT_StaticRelease` vs `MD_DynamicRelease`), not a missing file. For the core-only positive test repeat the first block in another fresh folder, omitting both `-DFLASHGUI_*` options and the consumer `-DCMAKE_MSVC_RUNTIME_LIBRARY=...` argument. The default is a static library with dynamic CRT (`/MDd`, `/MD`), no examples.

Keep separate prefixes for different CRTs. Direct installs keep Release under `lib` and use `lib/<config>` for other named configurations. Use `flashgui::flashgui` rather than hard-coding paths. `FLASHGUI_INSTALL_FLAT_ARCHIVES=ON` requires a separate install prefix per configuration: the vcpkg port opts in because its helper already separates Release and Debug (`lib`, `debug/lib`). This local check does not test the release port.
