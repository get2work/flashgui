# ANSI window input (P01-002.b/c)

[ansi_tests.cpp](ansi_tests.cpp) runs in two processes because the process ANSI code page (ACP) is fixed at launch. The normal runner covers the inverse control. Only [ansi_jp](ansi_jp.vcxproj) embeds the [ja-JP manifest](ansi_jp.manifest), defines `FGUI_ANSI_JP` and registers the ACP 932 cases. Both use the same [runner](runner.cpp) and link FlashGUI.

## Run

From the repository root in `cmd.exe`, use the [test build instructions](README.md) and tool-level lock `msbuild` on **each** invocation. Local commands with the existing [include shim](../docs/build.md#local-setup-with-an-existing-install):

```bat
"C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe" flashgui.sln /t:flashgui_tests /p:Configuration=Debug /p:Platform=x64 /p:VcpkgManifestInstall=false /p:ForceImportAfterCppProps=%CD%\_scratch\vcpkg_include.props
"C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe" tests\ansi_jp.vcxproj /p:Configuration=Debug /p:Platform=x64 /p:VcpkgManifestInstall=false /p:ForceImportAfterCppProps=%CD%\_scratch\vcpkg_include.props /p:SolutionDir=%CD%\
```

Run each case separately after its build succeeds. Repeat builds and cases with `Release` in place of `Debug`.

```bat
x64\Debug\ansi_jp.exe --case ansi_acp_932
x64\Debug\flashgui_tests.exe --case ansi_japanese_layout
x64\Debug\ansi_jp.exe --case ansi_layout_fallback
```

Check `%ERRORLEVEL%` after **each** invocation: 0 pass, 1 failure, 2 invalid selection, **3 skipped, not verified**. No-argument runs include the cases registered in that binary; missing prerequisites still produce skips. Use a preconfigured test environment, not changes to the user's installed layouts or settings.

## Deterministic decoder cases

`ansi_decode_932`, `ansi_decode_1252` and `ansi_decode_fallback` (in `flashgui_tests` only) exercise the production decoder in [ansi_input.h](../flashgui/ansi_input.h) directly with explicit code pages, including zero and absent pages. They need no loaded layout and do not run a window, so they do not replace the layout cases below. 2026-12-21: all three and `ansi_acp_932` passed; the two layout cases skipped. 2026-12-23, with the Japanese layout installed: `ansi_japanese_layout` passed (HKL `04110411`, code page 932, U+3042) and `ansi_acp_932` passed, both in Debug and Release; `ansi_layout_fallback` still skips, because no loaded layout reports code page zero. The complete suite was not repeated.

## What the traces mean

The worker creates a message-only ANSI HWND, attaches `c_win32_input`, and uses synchronous `WM_CHAR` sends. It may activate an **already loaded** layout only on that thread, with flags zero, and restores it. The original ANSI procedure records the window thread, actual layout (HKL) and forwarded `WPARAM`. The test reports the layout's ANSI page, expected effective page and `c_input` text published in a separate frame per send. No physical keyboard, IME composition, posted message pump or renderer is exercised.

`SendMessageW` asks Windows to convert U+3042 for the ANSI window. `SendMessageA` explicitly supplies CP 932 bytes `82 A0`, packed low byte first (`0xA082`) and then split across frames. The latter is a synthetic byte stream, **not** evidence that the layout produced those bytes.

- **`ansi_acp_932`** requires `GetACP() == 932` and a loaded single-byte layout to reproduce both invalid `rv5` assumptions. On CP 1252, Windows sends `3F` (U+003F); the packed ACP bytes decode to U+201A U+00A0, and separate sends publish U+201A then U+00A0. Expecting an empty lead frame then U+3042 ignores the layout. The test checks the actual page with `MultiByteToWideChar`, not just inequality with U+3042.
- **`ansi_japanese_layout`** requires an ACP other than 932 and a loaded CP 932 layout. The W conversion and packed A send must each publish U+3042; the split A sends must publish nothing then U+3042. The ACP encoding is printed for comparison, not used to generate the Japanese bytes.
- **`ansi_layout_fallback`** requires ACP 932 and a loaded layout reporting ANSI page **zero**. This is distinct from substitution with `?`. The test checks the provider's ACP fallback on explicit A bytes. It checks decoding of the observed W conversion without assuming that Windows itself uses the process manifest for that conversion. It does not simulate a failed locale lookup.

Negative control: in a scratch copy only, replacing `ansi_code_page(m_hwnd)` in `c_win32_input::add_ansi_char` with `CP_ACP` must fail `ansi_acp_932` on the CP 1252 layout: the packed result becomes U+3042 and the lead is wrongly held. See the [historical probe](../docs/testing.md#local-scratch-evidence-and-traps).
