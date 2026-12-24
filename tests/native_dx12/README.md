# DX12 call tracer

Records what the DX12 backend does natively: every D3D12, DXGI and DirectComposition call in order with its arguments, root constants, uploaded bytes, descriptor slots, barriers, last references, debug output, frame results, statistics counts, byte accounting and pixel digests. Its only use is the **seam proof** of the [hosted design](../../docs/hosted_rendering_design.md) §3.5: traces before and after a refactoring have to be byte-identical.

It does **not** judge whether the recorded behavior is right or safe. Known defects of the caller-window and external modes are recorded like everything else. [native_standalone](../native_standalone/README.md), [native_completion](../native_completion/README.md), [native_resize](../native_resize/README.md), [native_upload](../native_upload/README.md) and [native_recording](../native_recording/README.md) judge. The DX11 counterpart is [native_hosted](../native_hosted/README.md).

## Compare a change

Repository-root `cmd.exe` with x64 MSVC, `vcpkg_installed\x64-windows-static`, Verdana, WARP and Graphics Tools (D3D12 debug layer). Every output folder must be new. Locks and the launcher for Python jobs: see the project's testing guide.

```bat
python -B tests\native_dx12\test_run.py
call "%ProgramFiles%\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat"
python -B tests\native_dx12\run.py build SOURCE --configuration Debug --out _scratch\<label>\build
python -B tests\native_dx12\run.py run _scratch\<label>\build --out _scratch\<label>\traces
python -B tests\native_dx12\run.py compare BEFORE _scratch\<label>\traces --source SOURCE
```

`SOURCE` is any tree with `flashgui/`; the test runner is always the one beside the harness. `run` needs an [agreed time slot](../../docs/testing.md#tests-that-touch-the-desktop) and starts the cases through the [batch](../README.md#desktop), all on one private desktop; `--max N` takes only the first cases. **Keep BEFORE**: `run BUILD --against BEFORE --out NEW` checks it before anything starts, then compares, so nobody records it twice. Repeat with `Release` and its own BEFORE. A build takes about 30 s, a run about 30 s. Exit 0 is green or identical, 1 failed or different, 2 a refused input, 3 the debug layer is missing.

`compare` refuses an AFTER that was not recorded from exactly the present files of `SOURCE` with the present harness, sides recorded by different harness files or configurations, incomplete or red runs, and traces edited after the run. It names every input that differs and the first differing line of each trace. **After changing a harness file, record BEFORE again. Traces depend on the machine** (WARP version, font files): record both sides on one.

**Recorded on 2026-12-22 for hosted slice D** from `_scratch/merge1/source` (`inputs.tsv` `3dc354ed…`), 66 cases each:

| Configuration | BEFORE | `traces.sha256` | Second run |
| --- | --- | --- | --- |
| Debug | `_scratch\hosted-d0\before\debug` | `e915ba89…` | 66 identical |
| Release | `_scratch\hosted-d0\before\release` | `842bb06d…` | 66 identical |

## How it observes

- **No library source is edited.** All sources compile from a private copy with [seam.h](seam.h) force-included, which redirects free functions. [trace.cpp](trace.cpp) hooks COM vtables.
- [methods.inl](methods.inl) lists **every** method of the interfaces in vtable order, and the worker checks at start that there is no gap. An interface that is not listed stops the case. The launcher also refuses DX12 sources that call something unknown (`census`), such as `CreateHeap1` or a numbered `ID3D12` interface.
- Only calls that return into the executable, inside a `c_scope`, are the library's. Every scope ends with a check that all hooks are still there.
- Addresses become names: `DescriptorHeap#1:2` is slot 2, `Resource#4+464` an offset into a buffer. Mapped instance bytes are digested when they are bound **and** when the list executes, so a later write shows.
- **Everything the library queues is finished before it goes on.** Fence reads therefore never depend on the machine, and no injected failure can touch work in flight. `hold_fences` lets the next reads see a finished fence one value behind, which leads through registration and wait.
- Also made repeatable: the preferred hardware adapter becomes WARP (a device on anything else stops the case), Verdana is loaded from memory, `GetTickCount64` is a test clock and `Sleep` is only logged.
- One process per case on a private, non-input desktop. The user sees no window.

## Cases

| Cases | Content |
| --- | --- |
| `frames_*` | shapes, images, text, clips, empty frame, loads and unloads inside and outside a frame, wait, two lifetimes |
| `stats_*` | off, on through the whole ring, a busy slot, off, on, without vsync, abandoned |
| `growth_*` | instance heap below, at and above its capacity, with and without statistics |
| `resize_*` | sizes, open frame, minimized, release and recreate, failed resize and retry; for the host's swapchain also other format and count and a change without notice |
| `abandon_*` | explicit, repeated, forgotten, shutdown with an open frame |
| `replay_*` | commands the renderer never makes: dead and unknown textures, empty scissors, missing instances, two submits in one frame, a second one that needs a bigger heap |
| `textures_*` | invalid sizes, double and unknown destroys, all slots full, reuse |
| `fault_init_*` | every native call of a setup fails once |
| `fault_{frame,draw,upload,flush}_*` | one native call of a frame, growth, timestamp pair, load, unload, abandon, release or recreate fails, then drawing goes on |
| `lost_{frame,draw,upload,flush}_*` | the same with device-loss results |
| `contexts` | two external contexts on one device and queue, one caller window and one library window, leaving one after the other |

The modes are `standalone`, `window` (caller window), `composition` (per-pixel alpha) and `external`. The `fault_*` and `lost_*` groups leave out `composition` except for `fault_init`. A stopped standalone context keeps what it cannot prove, and one process has room for eight, so those cases come in parts. All others end with zero library references. Every trace ends with a clean debug layer where the device goes away.

## Sensitivity

`run.py mutants BUILD BEFORE --out NEW` changes one line at a time in a private copy, builds it, runs four cases and compares. On 2026-12-22 all 17 were reported: two swapped calls, a root constant, the descriptor table of a dead texture, a barrier's subresource, a view description, instance bytes, bytes written after binding, alignment, heap growth, a fence value, the place of the frame's Signal, a release order, topology, first instance, an extra scissor call, culling and a statistics counter. The patterns look in all `dx12_*` sources except hosted ones, so they still apply after code moved to `dx12_pipeline.*`. If one no longer matches exactly one place, that is an error, never a pass.

The mutants do not touch the copies of textures and quad geometry. Two edited source trees did, through the normal `build`, `run` and `compare`: a wrong row pitch differed in 53 of 66 traces (the other 13 load only images one row high, or none), a copy four bytes short in all 66.

## Limits

WARP only, no hardware adapter. Refused calls never reach the runtime, so they show how the library reacts, not how a driver fails. Nothing is ever in flight, so a missing wait shows only as a missing call. `Present` returns `DXGI_STATUS_OCCLUDED` on the private desktop. Pixel digests prove equality, not correctness. GPU times and the contents of timestamps are not recorded, only whether they arrived. Debug and Release differ in the DXGI factory flag. Lookup of installed fonts, DLL copies and message handling of windows are not covered. DX12 hosted contexts are not traced.
