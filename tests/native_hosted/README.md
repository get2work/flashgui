# DX11 call tracer

Records what the DX11 backend does natively: every D3D11, DXGI and DirectComposition call in order with its arguments, uploaded bytes, last references, debug output, frame results, statistics counts and pixel digests. It has two uses:

1. **Seam proof** ([hosted design](../../docs/hosted_rendering_design.md) §3.5): traces before and after a refactoring have to be byte-identical.
2. **Ownership rules** (§13.3): inside a scope with `rules::hosted`, the first call that a hosted context may not make ends the case **before** the native call.

It does not judge whether the recorded behavior is right. The hosted backend is tested by the `hosted_*_dx11` cases of [flashgui_tests](../hosted_dx11_tests.cpp), not here.

## Run

Repository-root `cmd.exe` with x64 MSVC, `vcpkg_installed\x64-windows-static`, Verdana, WARP and Graphics Tools (D3D11 debug layer). Every output folder must be new.

```bat
python -B tests\native_hosted\test_run.py
call "%ProgramFiles%\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat"
python -B tests\native_hosted\run.py build . --configuration Debug --out _scratch\<label>\build
python -B tests\native_hosted\run.py run _scratch\<label>\build --out _scratch\<label>\traces
python -B tests\native_hosted\run.py compare _scratch\<before>\traces _scratch\<label>\traces --source .
```

Tool lock `msbuild` for `build`. `run` takes about 60 s for 83 cases. `SOURCE` is any tree with `flashgui/`; the test runner is always the one beside the harness. `run` needs an [agreed time slot](../../docs/testing.md#tests-that-touch-the-desktop) and starts the cases through the [batch](../README.md#desktop), all on one private desktop. The 38 cases that make no window run without a desktop; if one tries, it ends with `REFUSED` and exit 5. `--max N` takes only the first cases. **Keep BEFORE**: `run BUILD --against BEFORE --out NEW` checks it before anything starts, then compares. **Debug is enough**, both configurations write the same traces; Release once before a release. Exit 0 is green or identical, 1 failed or different, 2 a refused input, 3 the debug layer is missing. `compare` refuses sides recorded by different harness files, so record "before" again after changing one. **Traces depend on the machine** (fonts, WARP version): record both sides on one. `--source DIR` also refuses an "after" that was not recorded from exactly the present files of `DIR` with the present harness. Debug and Release leave the same traces.

**Recorded on 2026-12-22 after slice C:** "before" is the frozen tree of slice 1a step 1d, with the DX11 backend from before the seam and the same `window.cpp` as the live tree. All 82 traces of that version are identical in Debug and in Release. `compare` names the inputs that differ: the seam, slice C and nothing else.

## How it observes

- **No library source is edited.** All sources compile from a private copy with [seam.h](seam.h) force-included, which redirects free functions. [trace.cpp](trace.cpp) hooks COM vtables.
- [methods.inl](methods.inl) lists **every** method of the interfaces in vtable order, and the worker checks at start that there is no gap. An interface that is not listed stops the case, so no call can pass unseen. The launcher also refuses DX11 sources that call something unknown (`census`).
- Only calls that return into the executable, on the test's thread and inside a `c_scope`, are the library's.
- **The debug layer is required, not optional.** Without it the D3D11 runtime keeps a context's vtable on the heap and rewrites entries in `ExecuteCommandList`, so hooks silently disappear. With it the tables are static, and every scope ends with a check that all hooks are still there.
- Made repeatable: hardware requests get WARP, Verdana is loaded from memory into an isolated DirectWrite factory (the coverage bytes of an installed font change while the system-wide font cache warms up, for an isolated factory too), `GetData` waits for the result and returns fixed timestamps, `GetTickCount64` is a test clock, `Sleep` is only logged, and discarded buffers are filled with a pattern before the library writes.
- One process per case on a private, non-input desktop. The user sees no window.

## Cases

| Cases | Modes | Content |
| --- | --- | --- |
| `frames` | all four | shapes, images, text, clips, empty frame, loads and unloads inside and outside a frame, wait, two lifetimes |
| `stats` | all four | off, on, off, on; late, full and arriving timestamps; without vsync; abandoned |
| `growth` | all four | instance buffer below, at and above its capacity |
| `resize` | all four | sizes, open frame, minimized, release and recreate, failed resize and retry, other format and count |
| `abandon` | all four | explicit, repeated, forgotten, shutdown with an open frame |
| `fault_init` | all four | every native call of a setup fails once |
| `replay`, `textures` | window, external | commands and texture calls the renderer never makes |
| `fault_frame`, `fault_other` | window, external | each native call of a frame, abandon, load or wait fails once, then drawing goes on |
| `lost_frame`, `lost_other` | window, external | the same with device-loss results |
| `contexts` | mixed | two external contexts on one device next to a window |

The modes are `standalone`, `window` (caller window), `composition` (per-pixel alpha) and `external`. Every case ends with zero library references and a clean debug layer.

## Controls

- **`rules_external`, `rules_frame`:** today's external backend under the hosted rules. Found at `CreateDeferredContext` and, with setup exempt, at `CreateRenderTargetView`.
- **`guard_*` (43):** the test itself makes each forbidden call, or asks for an unknown interface. Each must be found at its own call. They say nothing about the library.
- **`rules_allowed`:** the reads, uploads and bindings that a hosted frame needs do not trip a rule.
- **`build --mutant NAME`:** ten one-line changes to the backend, such as a missing blend state, two swapped calls or another release order. `compare` must report each as different.

The rules also forbid clears other than `ClearRenderTargetView`, `ResizeTarget`, `SetFullscreenState`, `MakeWindowAssociation`, `CreateSoftwareAdapter` and window changes, which §13.3 does not name but requirements H4 and H10 exclude.

For slice C: name the host's objects with `name_host`, wrap each public call in `c_scope scope("end_frame_hosted", rules::hosted)`, and compare `state()` before and after. `state()` does not cover all of §8.2 yet.

## Limits

WARP only. Refused calls never reach the runtime, so they show how the library reacts, not how a driver fails. `Present` returns `DXGI_STATUS_OCCLUDED` on the private desktop. Pixel digests prove equality, not correctness. Calls on a deferred context are recorded, not their effect on a GPU. DX12 is not traced. Nothing here covers the lookup of installed fonts.
