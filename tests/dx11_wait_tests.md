# DX11 blocking event waits

## Hardware and WARP cases

Build `flashgui_tests` as in [README](README.md). From the repository root in `cmd.exe`, run each case separately and repeat with `Release` in place of `Debug`:

```bat
x64\Debug\flashgui_tests.exe --case gpu_wait_host_dx11
x64\Debug\flashgui_tests.exe --case gpu_wait_unload_dx11
```

Both cases use the public API with an external DX11 swapchain and a hidden 96 × 64 HWND. They run with statistics off and on, with a fresh renderer each time. The [60-second watchdog](gpu_watchdog.h) covers the entire case including teardown. It fails the process on a hang; there is **no latency threshold** for an individual call. A failure exits 1; a missing prerequisite exits 3, not a pass.

- `gpu_wait_host_dx11` needs the [graphics card](README.md#graphics-card) and skips without `FGUI_HARDWARE=1`. It creates a hardware FL11_0 device, immediate context and flip-discard chain directly. Unsupported device or chain is a skip. This case needs the host context, not the usual fixture readback (which can flush and retry). Wait twice before drawing, submit a quad and wait twice again. Now **only the caller** queues a 64 KiB update and copy. Call `wait_for_gpu()` and immediately require `S_OK` from one staging [`Map(READ, DO_NOT_WAIT)`](https://learn.microsoft.com/windows/win32/api/d3d11/ne-d3d11-d3d11_map_flag), then exact bytes. No fixture flush, retry or Present. The two passes use different bytes in the same staging buffer. Verify the chain was never presented and the caller still owns a healthy device and hidden window after shutdown. No debug layer is requested here.
- `gpu_wait_unload_dx11` uses the [WARP host and debug queues](gpu_tests.md). Wait twice before any draw. Draw and unload red, then allocate, draw and unload blue **in the same frame**. The second handle must be distinct. After `end_frame()` allocate the swapped colours into the same two slots before any host readback. Wait twice, check the original halves exactly, present, draw with the replacement images, wait twice again and require the swapped halves. Statistics must report two submitted draws and no renderer Present when enabled, a wait in the unload frame only and no snapshot when disabled. Here the fixture's ordinary readback checks pixels and restored host bindings, not readiness of a host copy. First-free numeric slot reuse freezes current behaviour, not a stale-handle safety guarantee.

## What a pass shows

These exercise actual completion-dependent callers, not a scripted backend. The host test guards against skipping a public wait merely because FlashGUI has submitted nothing since the last drain: that would miss additional immediate-context work. A fast copy may nevertheless finish on its own. Neither case sees the internal query flags or guarantees that an older, slowly progressing driver path will fail the watchdog. `wait_for_gpu()` itself has no success return. This is not a device-loss, compositor or throughput test.

The blocking event wait retains `End`, explicit `Flush`, device checks, `S_OK` as completion, and `Sleep(1)` on a pending query. `GetData` flags 0 allow continued progress; [DONOTFLUSH](https://learn.microsoft.com/windows/win32/api/d3d11/ne-d3d11-d3d11_async_getdata_flag) is still appropriate for the **nonblocking** profiler, which can check again on a later frame. See [resource lifetime](../docs/resource_lifetime.md) for remaining failure-path limits.

## Deterministic CPU control

From the repository root in an **x64 Native Tools Command Prompt** with Python 3, MSVC `cl` and Windows SDK headers:

```bat
python -B tests\dx11_wait_policy.py
```

This [standalone check](dx11_wait_policy.py) needs no solution build, prior scratch artifacts or GPU. It extracts `wait_for_gpu`, `flush_queue`, `frame_failed`, `create_texture` and `destroy_texture` verbatim from the current [backend](../flashgui/dx11_backend.cpp). It compiles two temporary C++17 executables under `_scratch/dx11_wait_policy/` and requires **both** outcomes:

- **Current (exit 0):** two idle waits must issue markers even with no submission. The double requires `End` → `Flush` → status polls with device checks. Marker two returns `S_FALSE` once, then `S_OK` only if polling allows flushing. Each pending result must cause one simulated `Sleep(1)`. A separate `E_FAIL` during destroy must retain slot 2, the submitted bit and the free count; the next allocation gets 3. A successful wait clears the bit but only an explicit destroy retry frees 2. `DXGI_ERROR_DEVICE_REMOVED` must latch loss, reject allocation and prevent another marker.
- **Negative (exit 17):** change only the blocking event poll in the temporary copy to `D3D11_ASYNC_GETDATA_DONOTFLUSH`. The same double keeps returning `S_FALSE`. On the fourth poll require `blocked: marker=2 flags=1 pending=3 sleeps=3`. A timeout, build failure or unrelated failure is **not** an expected rejection.

The script exits 0 only for the expected exits and messages. Extraction assumes unique top-level tab-indented definitions and one exact mutation site; a mismatch fails the check rather than using cached code. Device, query, slots, uploads, timing and teardown are doubles. This checks backend control flow, not the public renderer, profiler, COM lifetimes, physical removal, driver progress or elapsed time.

## Separate hardware diagnostics

Use scratch **copies** of `dx11_backend.cpp` and a separate test executable, never production fault switches. For a host control, make `c_dx11_backend::wait_for_gpu()` return early on `!m_submitted`. Run `gpu_wait_host_dx11`: an unfinished copy must fail the single `Map` check, not be retried. For a deterministic progress control, instrument only the completion query in `flush_queue`. On the second pre-draw wait force one `S_FALSE`, then keep returning `S_FALSE` while the poll forbids flushing, stopping with failure after three pending sleeps; otherwise forward to real `GetData` until completion. Require the old poll to fail and the new one to complete. Never fake `S_OK` for in-flight work. For failure handling, after real completion substitute `E_FAIL` during unload and verify the slot remains occupied; separately substitute `DXGI_ERROR_DEVICE_REMOVED` and verify loss is latched and further loads fail. These controls simulate return values, not physical GPU faults. They are separate from the permanent cases.

## Scoped verification

2026-12-21, `5886689` plus working-tree changes: both GPU cases passed twice each in Debug and Release x64. `gpu_wait_host_dx11` used hardware without a requested debug layer; only `gpu_wait_unload_dx11` used WARP with D3D and DXGI debug queues. Also passed once per configuration: `gpu_abandon_dx11`, `gpu_external_dx11`, `frame_stats_dx11`, `frame_stats_owned_dx11`. This was a targeted run, not the whole suite.

Local diagnostic copies in `_scratch/p01-wait-fixed/` (not build inputs): the early-return control failed on the single hardware `Map`. The forced-pending control failed before and completed after. The two simulated errors retained the busy slot on `E_FAIL` and latched loss on removal respectively. In separate, unscripted hardware traces (adapter `10de:2782`, library-owned chain on a hidden caller HWND), the second idle marker needed 259/257 polls before and 2/2 after, and the second in-frame unload 321/311 before and 2/2 after (statistics off/on). Counts are observations, not invariants. Nothing here diagnoses the separate hidden `Present` delays or proves a driver-independent latency bound.
