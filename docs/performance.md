# Performance

## Observed baseline: demo readouts only

2026-12-21, revision `5886689` plus seven pre-existing dirty documentation/demo files. Incremental Release x64 build, Windows 11 Pro 10.0.26300, AMD Ryzen 9 9950X3D2. System inventory listed NVIDIA GeForce RTX 4070 Ti, driver 32.0.16.2147; **not proof of the adapter used**. Standalone [exe_demo test card](../exe_demo/winmain.cpp), 96 DPI, nominal 800 × 600 client.

| Launch | Input label visible in screenshot | `get_fps()` readouts |
| --- | --- | --- |
| `exe_demo --dx12` | Window messages | 5881, 5689 |
| `exe_demo --dx11` | Polled `GetAsyncKeyState` after F2 | 4562 |

Core read these values from screenshots, **not a benchmark**. [c_renderer::begin_frame](../flashgui/renderer.cpp) increments `m_frame_count` before resize/skip decisions and backend recording. When at least a second has elapsed since `m_last_fps_update`, it publishes the raw count and resets the counter and timestamp. It does not divide by elapsed time. The label counts frame **starts**, not completed, presented or displayed frames. F2 can change the label within a counting interval. The captures establish neither a constant input mode throughout each interval nor GPU speed, effective vsync, a backend ranking, an average or a regression threshold.

## Where work and memory go

The following are implementation costs and size calculations, **not measurements**. See [architecture](architecture.md) and the [rendering contracts](rendering_contracts.md).

- **CPU recording:** input publication takes a lock and expands key state. `s_draw_list::push` appends to `instances` and checks the last command only. Same-scissor untextured shapes join a textured run or let a later texture upgrade it. Alternating nonzero textures or scissors can force a draw per instance. Empty clips suppress appends, not all upstream layout work. Vector clears preserve capacity; growth of instances, commands, clips and deferred releases can allocate. Demo polling, string formatting and message processing are not renderer costs.
- **Text and images:** `layout_text` walks UTF-8 each time, including separate measure and draw passes. Handle lookup avoids a family-key lookup, not traversal. A cold `get_font` or family-based measurement can rasterize and pack an entire [atlas](../flashgui/fonts.cpp), allocate bitmaps and upload a texture. Image load copies raw data or decodes, then premultiplies. Measure cold work separately from cached drawing.
- **Submission:** one contiguous instance copy on normal nonempty submit; each surviving run issues an indexed draw. [DX11](../flashgui/dx11_backend.cpp) recreates an RTV, maps dynamic buffers with `WRITE_DISCARD`, records on a deferred context and restores immediate-context state for external targets. [DX12](../flashgui/dx12_backend.cpp) waits on the frame slot being reused, resets its list and writes a mapped heap. Texture uploads on DX12 and destruction on both can block on earlier work. Separate these waits from `Present` and from actual GPU execution; see [resource lifetime](resource_lifetime.md).
- **GPU:** the quad geometry is shared, but every instance covers two raster triangles. Analytic line and triangle tests shade bounding boxes, so long diagonals and skinny triangles can be expensive despite little visible ink. Vary pixel coverage independently of draw count: rotations, overlapping transparent layers, glyph/image sampling, blending and scissor area affect cost. A single batch is not necessarily cheap.

For `N` submitted instances the payload is **`76 × N` bytes**, not 16-byte rounding per instance. CPU vector capacity, commands, static quad, textures, staging and driver allocations are additional. The shared quad has four `float2` vertices and six 16-bit indices; `N` instances reference `6N` indices and submit `2N` triangles, not `N` copies of the index buffer.

| Storage | Source-derived sizing |
| --- | --- |
| DX11 `prepare_instances` | Dynamic buffer grows to fit, with a 64 KiB floor and doubling subject to `UINT` limits. Growth/map failure can skip the whole stream. |
| DX12 [s_frame_resource](../flashgui/dx12_frame_resource.h) | Initially 1 MiB per actual back buffer. Align the block start to 16 bytes. Growth rounds the larger of double capacity and requested payload plus alignment to 64 KiB; replaced heaps survive until slot reset. Failed growth can truncate to a fitting prefix. |
| Images and atlases | Single-mip RGBA8 payload `4 × width × height` bytes; a 4096-square atlas alone is 64 MiB before temporary copies, row padding or allocation granularity. Payload is not measured GPU residency. |

## Instrumentation needed

`get_fps()` and internal list sizes/free counters are not a profiler.

**Implemented, experimental (P01-005 open):** opt-in `c_renderer::set_frame_stats` / `get_frame_stats` ([public API](public_api.md#frame-statistics-flashguiframe_statsh-experimental)) report per-frame CPU phases, waits, `Present`, upload bytes, draw and state-change counts, and delayed GPU timestamps (DX12 timestamp queries with delayed readback; DX11 disjoint and timestamp queries). Six cases ([stats tests](../tests/stats_tests.md)) pass in Debug and Release, four on external WARP chains and two on library-owned swapchains. Not done: fault injection, a hardware adapter outside the owned cases, owned pixel readback, frame-ID correlation with captures and a trustworthy off-versus-on overhead measurement, so **no overhead or timing figure exists**. Known limits (sample latency, DX11 external mode, buffer-count shrink) are in the public API section. The [benchmark runner](../benchmarks/README.md) exists; its first observations are below.

Still proposed beyond the implemented set ([roadmap](roadmap.md) P01-005):

- Assign frame IDs. Distinguish started, skipped, abandoned, submitted, completed and presented work. Count recorded versus executed draw calls, instances, vertices, indices and triangles. Label logical counts separately from hardware invocations. Track texture, scissor and pipeline changes at actual binds, separating initial binds from switches.
- Track uploaded bytes by stream/texture, staging footprint, capacity growth, allocation counts and bytes, live/retired resource counts, descriptor occupancy and estimated GPU memory including high-water marks. Count failed loads, dropped instances and missing timing samples.
- Use a monotonic CPU clock for full frame, input, layout/record, upload, submit, `Present` and time waiting for GPU completion. Avoid double-counting nested waits. Timestamp GPU work asynchronously: DX11 timestamp/disjoint queries or DX12 timestamp queries resolved to delayed readback with queue frequency. Read older completed frames only, reject disjoint/invalid samples and report missing ones. Never flush or wait per frame just to profile.

## Captures and timing

Frame captures ([MCP integrations](mcp.md)) are correctness and state evidence, not timing. Capture tools add instrumentation, change pacing and may retain or replay work. Never report FPS, frame time, GPU duration or a capture's "0 ms" as a result. No renderer markers exist. A deterministic stats-on replay now agrees with a capture on counts (313 instances, 9 draws, 23,788 bytes; see [mcp](mcp.md#renderdoc-dx11-and-dx12)), but statistics and captures remain uncorrelated per frame ID. PIX replay runs and, since the 2026-12-21 restart, its event list returns counters with nanosecond values (one frame, overlapping, many 0; see [mcp](mcp.md#pix-dx12-only)). Those are not production GPU cost or profiler overhead; PIX timing captures need administrator rights and were not requested. RenderDoc returned no timing samples. PIX invocation and primitive counts are not timing. Benchmark runs are uninstrumented and separate, with captures taken in other runs. Marker evaluation (P01-007.d): DX11 annotation is possible but not added. Raw DX12 `BeginEvent` metadata is an internal SDK format, and WinPixEventRuntime would be an extra dependency, so neither is used. No new dependency and no per-primitive markers; any future ranges stay coarse and disabled by default.

## P01 benchmark observations (diagnosis only)

`flashgui_benchmarks` ([README](../benchmarks/README.md), experimental, untracked) ran 20 **uncaptured** Release x64 observations: 5 workloads (`ui_scroll`, `test_card`, `alt_textures`, `quads_large`, `image_churn`) × DX11 and DX12 × 2 sessions. Seed 42, 120 warmup frames, 4 blocks (statistics off, on, on, off) of 500 measured frames (100 for `image_churn`), revision `5886689` plus P01 changes, one RTX 4070 Ti, hidden owned window, vsync off. Every run had 0 invalid and 0 unresolved frames among the statistics-on frames (v1 measures on-frames only; statistics-off frames carry only the benchmark's own timers, not every frame's GPU data), and `workload_signature`, instance and draw totals matched across backends and sessions. Raw CSVs stay in ignored `_scratch/`; rerun to regenerate.

Median CPU work (`cpu_ns` minus `gpu_wait_ns` and `present_ns`, statistics on), session 1 / session 2, in µs:

| Workload | DX11 | DX12 |
| --- | --- | --- |
| `test_card` (313 instances, 9 draws) | 40 / 39 | 74 / 73 |
| `ui_scroll` | 46 / 43 | 77 / 79 |
| `alt_textures` (512 draws) | 52 / 48 | 86 / 53 |
| `quads_large` (20,000 instances) | 252 / 255 | 307 / 288 |
| `image_churn` (cold image per frame) | 149 / 141 | 1,234 / 1,169 |

The `alt_textures` DX12 pair shows the run-to-run spread to expect; the table is **not a backend ranking**. Medians of the delayed GPU interval are 7–20 µs for the small scenes and about 100 µs for `quads_large`, quantized (see below).

Observations that block conclusions. Each needs the named follow-up in [roadmap P01-006](roadmap.md); none has a known cause:

- **DX11 idle waits (confirmed).** Two consecutive idle-check runs (`_scratch/p01-idle-check/run1.log`, `run2.log`) each showed a wait of about 3.98 s, outside any frame: no frame record exceeds 437 ms. It is time the calling thread waited with nothing newly submitted, not GPU drawing time. An independent `Sleep(1)` median of 15.53 ms is a timer period, not a GPU cost. The benchmark's duplicate wait is removed. **Superseded for the marker:** after the blocking poll changed to `GetData` flags 0, the same event marker took 15.17–15.45 ms (from 3966–3992 ms; see the Present-delay checkpoint below); broader retirement and wait-failure handling stay in P03-004. P01-006.a is a completed investigation only.
- **Statistics on minus off is negative on hidden DX11.** DX11 pooled median on-minus-off was negative in 9 of 10 runs for both `bench_total_ns` and `bench_end_ns`; DX12 total differences were mixed in sign (+596 µs to −228 µs). In the warmed runs (8 runs, two off/on pairs each) `bench_end_ns` was negative in 14 of 16 pairs and in both pairs of 6 of 8 runs; `bench_total_ns` in 13 of 16 pairs and both pairs of 5 of 8 runs. Pooling and pairing answer different questions (`_scratch/p01-overhead/evidence.md`, sections 2 and 5). `begin` differences are −9 to +5 µs; `record` differences are under 5 µs except DX12 `image_churn`, whose median record delta was −68.2 µs in session 1 and −45.9 µs in session 2; neither supersedes the other. No overhead is claimed. P01-006.b (D1 age study stopped NO-GO; see [checkpoint](#p01-006b-present-delay-checkpoint); no result).
- **Presentation-inclusive timing is not trustworthy.** The window is never shown, and `Present` sits inside `end_ns`, `bench_total_ns` and `cpu_ns`. Core policy: exclude Present-inclusive deltas from overhead and ranking; quantify only diagnostics. Use CPU work and phase fields; read `present_ns` and `gpu_wait_ns` only as this configuration's blocking. P01-006.c is a reporting decision only; a visible or composited window remains unmeasured.
- **GPU ticks are coarse.** Valid `gpu_ns` samples are multiples of 32 ns at best; all samples of DX11 `alt_textures` (both sessions) and DX11 `test_card` and `quads_large` (session 1) are multiples of 1,024 ns (a 1,024 ns lattice in 8 of 8 warmed DX11 runs). Intervals under about 10 µs are poorly resolved. P01-006.d.

These are P01 diagnosis, not thresholds, budgets or a regression baseline. They do not close P01-006.

**Final P01 controlled-measurement checkpoint (2026-12-21; diagnosis only, no overhead result).** Core verified a controlled scratch-copy `test_card` study (`_scratch/p01-ab-control/plan.md`, `results.md`); it is never production evidence.

- **Session 1:** 236 processes: 232 timing, 4 raw tick. The DX12 A/A record and Present controls failed, so the session is not an overhead result.
- **Session 2:** the managed run hit the real 1,200 s total limit. `runs/s2/schedule.csv` records 209 of 236: 206 exit 0, three DX11 exit 4 with `truncated_by_time_limit=1`, `measured_frames` 1937, 1964 and 2000, `device_lost=0`. Raw QPC ticks from `t_present_entry` to `t_present_return` reach 30,155,869 at 10 MHz (about 3.016 s). That does not establish a root cause.
- Failures were not rerun silently or dropped, the limits were not weakened, and no overhead was derived from either session.
- **P01-006.b stays open** until two fresh complete controlled sessions have a valid A/A. Next: isolate the intermittent hidden `Present` delays without weakening limits.
- **P01-006.d, narrow scope accepted:** four samples of 2,000 at a reported 1 GHz timestamp frequency show a 1,024 ns lattice in the raw delivered timestamps (some DX12 starts are 32 ns only). This is not a conversion artifact. Values under 10 µs cannot support fine comparisons. Hardware versus driver as the source is unresolved.

**Format 2 verification (2026-12-21).** 24 successful processes (`test_card`, `ui_scroll`, `alt_clips`, `text_handles`, `quads_large`, `image_churn`, both backends, two sessions; seed 42, warmup 40, 4 blocks of 100 frames): 4,800 valid measured statistics-on frames and 4,800 off; signatures and counts repeat; 90 drain-only frames stay unresolved (not in any distribution). DX11 `image_churn` final wait 3,977 and 3,973 ms, total teardown 27 and 21 ms. This shows the format 2 runner works and repeats; the sections above come from format 1 runs with other settings (120 warmup, 500 frames) and remain the classification basis. See [benchmarks](../benchmarks/README.md#verification-status).

### P01-006.b Present-delay checkpoint

2026-12-21, diagnosis only; evidence in ignored `_scratch/p01-age/`, `p01-stall-probes/`, `p01-wait-fixed/`. Not an overhead result, a phase gate or a threshold.

- **Two thresholds, kept apart.** Historical session 2 (105 DX11 processes): `>=100 ms` Present, **319 calls in 12 processes** (0 of 104 DX12); `>=250 ms`, **308 calls in 10 processes**, all `S_OK`, first occurrences at begin index 2058-2213 of 2248, peak 3.016 s. Counts are not independent samples and do not prove a cause.
- **Age landmark.** First `>=100 ms` entry fell 2.663-2.710 s after the first `t_begin` in all nine processes with a `>=1 s` Present. Descriptive only: a stall can itself extend process lifetime.
- **Short hidden-window controls** (native clear, owned `test_card`, flags and latency variants; 5,448 ordinary calls, one 2,248-frame `1001` run): no call reached 250 ms (max 17.6 ms). Nothing reproduced.
- **D1 age study: NO-GO.** Pairs `0000` and `1111` completed (max Present 10.9-19.9 ms). Pair 3 (`0110`) failed on both APIs and stopped the study: DX11 exit 4, 16 calls `>=100 ms`, max 954.9 ms; DX12 exit 4, 39 calls, max 719.9 ms; both truncated by time. All long calls were in statistics-off rows, but order, time and API are confounded. **No pilot and no sessions ran; no attribution to statistics toggling, hidden-window state, driver or GPU; no overhead or A/A conclusion.** Passing pairs outlived both age landmarks, so elapsed age alone does not explain it.
- **Separate cause: idle event wait.** The roughly 3.98 s DX11 idle wait is distinct from `Present`. The blocking completion poll now uses `GetData` flags 0; the nonblocking timestamp polls keep `DONOTFLUSH`. Two new cases ([dx11_wait_tests](../tests/dx11_wait_tests.md)) pass in both configurations. Older benchmark waits above were measured before this change and are not re-baselined; the marker check below (3966–3992 ms before, 15.17–15.45 ms after) measures the correction itself. Broader retirement and wait-failure work stays in P03-004.
- **13 s native follow-up** (ignored scratch findings, one cohort, five arms, 75,957 `Present` calls): no call `>=100 ms`; the stall did not reproduce. The owned `0110` run never reached the stats-off block at frame 24217 or later, so it did not match the failing phase. Thread CPU timings (15.625 ms lattice) are inconclusive. No attribution, no overhead.
- **Old versus fixed wait, hardware** (`_scratch/p01-wait-fixed/results.md`, adapter `10de:2782`, hidden 96x64 popup, one run per mode, stats off and on): the original second idle marker took 3966–3992 ms (257–259 polls) and the fixed one 15.17–15.45 ms (2 polls); the second in-frame unload took 4802–4953 ms versus about 15.2 ms. Markers 1, 3 and 5 stayed near 9–15 ms, except one old marker 5 at 200 ms. A native immediate device with no HWND, swapchain or GUI reproduced marker 2 at 3953 ms (255 sleeps, about 3951 ms), so the wait is not specific to FlashGUI, and no hardware is blamed. Timings include instrumentation and sleeps; not GPU execution time, not `Present`, no production baseline or latency guarantee.
- **Final count-matched pair** (ignored scratch, one serial pair; not a gate, resolution or overhead result). Native immediate clear and owned FlashGUI `test_card` `0110` (seed 42, stats schedule as D1) each ran 32,248 frames; 64,496 `Present` calls all `S_OK`, none `>=100 ms`, no truncation, exit 0. Same hidden 800x600 popup, adapter and driver; workloads, caller instrumentation and pacing differ and neither used the A/B harness.

| Case | Loop s | Index 24217 age s | Index 31313 age s | Peak Present ms | `>=0.5 ms` share (calls under 100 ms) |
| --- | ---: | ---: | ---: | ---: | ---: |
| Historical D1 DX11 `0110` (31,937 frames, exit 4) | 20.034 | 8.541 | 12.261 | 954.9 | 11.98% |
| Native, no FlashGUI | 3.483 | 2.422 | 3.346 | 9.11 | 2.41% |
| Owned FlashGUI `0110` | 7.748 | 5.259 | 7.434 | 9.25 | 6.69% |

  Age is `Present` entry minus first begin (time since first begin). FlashGUI fully off reached the tail indices at 5.259 s and 7.434 s, earlier than D1, so this is a negative result at matching index, not at matching age and treatment. Both shares fall below the old [10%, 20%) pacing band. Peak thread-cycle deltas show no coarse thread-time increment; cycles are not converted to time and give no cause. No preflight pass, pilot, new session, attribution, remedy, ranking or overhead inference; P01-006.b stays open with its original criteria (two fresh complete controlled sessions with a valid A/A).
- **Prerequisites for the next controlled study:** match the stats-off block and time since first begin together (not only index) with a native baseline; capture DWM/DXGI and scheduler traces under affected conditions; require a reliability preflight before two full sessions. No elevation or settings changes.
- **Next:** same exposure with child-creation, first-pump and first-`Present` QPC marks, and order/treatment rotated independently of time. Do not repeat the failed pair as a substitute or relax limits. Controls: [benchmarks/controls](../benchmarks/controls/README.md) (diagnostic resume, not acceptance).

### Post-reboot simultaneous diagnostic (2026-12-21)

Ignored scratch `_scratch/reboot-present/findings.md`; diagnosis only, no gate result; not accepted as a P01-006.b pass.

- **Result: no reproduction.** One artificially paced cohort: DX11 native/owned and DX12 owned/native, 4 × 32,248 frames, 128,992 `Present` all `S_OK`, none `>=100 ms`. Exact indices met their D1 elapsed-age floors (DX11 24217/31313 at about 8.54/12.26 s, DX12 1606 at about 2.505 s) with the requested phase and owned treatment. Pacing was imposed, **not** the natural backpressure of D1: `>=0.5 ms` shares 1.85% / 1.39% (DX11 native/owned), 1.58% / 2.21% (DX12 owned/native), below the old [10%, 20%) band.
- **Metrics and limits.** DWM/DXGI frame statistics, DX12 fences, thread/process CPU and own-process/LUID PDH 3D-engine samples were recorded. They are periodic observations, not inside `Present`: not queue depth, visibility, display evidence, scheduler attribution, system utilization or per-frame GPU time. Thread cycles are not converted to time. PDH medians are exploratory.
- **Build note.** The DX12 diagnostic at `/W4` failed on existing C4458 (parameter shadowing) in the library; the library used the established `/W3`, diagnostics `/W4`. The final build was clean. Not a change to the project warning level.
- **Still open.** A naturally affected pacing run with comparable exposure; no preflight pass, pilot, session, ranking, cause or overhead. Original two-session gates and failed evidence are unchanged.

### Unpaced watch follow-up (2026-12-21)

One authorized, bounded diagnostic after the short statistics-on watch (DX11 11/72, DX12 13/72 in `[0.5, 100) ms`). **Do not repeat this cohort.** Four serial runs of 32,248 Presents each: 128,992 `S_OK`, none `>=100 ms`. Overall `[0.5, 100) ms` shares among calls below 100 ms, in run order: DX11 owned **14.72%**, DX11 native **14.00%**, DX12 native **16.38%**, DX12 owned **17.01%**. The historical `[10%, 20%)` pressure band persisted through both owned stats-off blocks and appeared in native clear too.

Neither API matched D1's failing index, phase and elapsed age together. DX11 ended before the first-stall age (12.261 s); DX12 reached 2.504 s only after D1's last recorded index. No scheduler trace, reliability preflight pass, pilot, session, causal attribution or overhead result. The [NO-GO and re-entry requirements](handoff.md#p01-006b) stand. Evidence: `_scratch/p03-natural/findings.md` (ignored).

### CPU-only recording diagnostic

[benchmarks/recording](../benchmarks/recording/README.md): a benchmark-only, presentation-free recorder (message-only HWND, no device, swapchain, GPU work or `Present`) with a separate test script. It times begin, recording and a CPU sink, with allocation counts and ordered-stream checks. It bounds only a changed execution model; it does not clear the owned-window failure, estimate profiler overhead or compare anything. GPU overhead stays unknown.

### Conversion cost (P04-003, unverified)

[benchmarks/conversion](../benchmarks/conversion/README.md) was added on 2026-12-21 as a CPU recording comparison. Three v1 timing sessions stopped under their predeclared host-load rule; their timings are kept unviewed, so conversion cost is still **UNVERIFIED**. The v2 load controller and resumable runner are implemented and reviewed (PASS WITH NOTES), with synthetic self-tests. No timed session has been collected because the machine was busy with unrelated programs. The pinned core's limit may be hard to meet on a desktop. To collect: `python -B benchmarks\conversion\run.py --collect` once on a quiet system with the `cpu` lock, then `--check`. Protocol: ignored `_scratch/p04-conversion/protocol-v2.md`.

Code reading, checked in the Release binary (not a timing result): scale is frozen once per frame, descriptor coordinates convert once per call, text scales once per call rather than per glyph, and `push_instance` does not rescale. `record_box` also multiplies a zero stroke width by scale for filled shapes; this arithmetic is unneeded and not a measured hotspot. No change was made.

The physical multi-DPI monitor check is still unverified (one 96-DPI monitor here).

### Post-restart PIX and methodology for a future study (2026-12-21)

Diagnosis and planning only; the P01-006.b gate above is unchanged and no result or waiver follows.

- **PIX counters.** Fixed-content `exe_demo --dx12 --stats` capture: 44 events, 9 draws, earliest draw start to last top-of-pipe plus duration 11,936 ns, summed end-of-pipe deltas 12,288 ns (the unprofiled capture gave 10,624 and 10,240 ns). Different definitions, overlapping and often 0; one frame each, so no GPU cost, no overhead and no on-versus-off comparison. Details and limits: [mcp](mcp.md#pix-dx12-only).
- **Independent review: no-go under the current gate.** Original failures stay as evidence. Any new design needs a separately named, prospectively approved experiment, not a reinterpretation of old results.
- **Choose the claim first.** Detection (95% interval excludes zero) says nothing about importance. Noninferiority rejects `effect >= delta` when the one-sided 95% upper limit is below delta. Equivalence (TOST at 0.05) needs the two-sided 90% interval inside `(-delta, +delta)`. Crossing a boundary is inconclusive, not proof of zero or harm. Publish two-sided 95% intervals as well.
- **Margin from an owner budget, not from data.** `delta = min(q * 1,000,000 / (F * K), r * B)` microseconds per call, from target frequency F, profiled calls per frame K, frame fraction q and fraction r of an independently budgeted simple-renderer call B. Never derive it from historical deltas, noise or the smallest recovered pulse. Without a budget report precision only.
- **Replication and sizing.** Replicate over processes in balanced, randomized groups, not frames; keep sessions, orders and backends separate. Size from a discarded pilot (starting estimates `6.18 (s/delta)^2` noninferiority, `8.56 (s/delta)^2` TOST per group, then recompute with finite n and joint pass probability). Freeze counts, seeds, stopping rules, analysis and executable hashes before confirmation. If precision does not fit the budget, narrow the question.
- **Limits.** A `0110` order cancels linear drift in block position, not necessarily in elapsed time; toggle carryover, queue depth and scheduler shifts can remain. A 24-run cell using historical A/A noise gives illustrative detectable shifts of roughly 0.9 µs (DX11) and 2.1 µs (DX12) per cell, before dependence penalties, and joint power across required cells is much lower. These are not budgets.
- **Presentation-free diagnostics** (CPU-only negative control, then native offscreen) bound only a changed execution model; they cannot clear the owned-window failure. GPU overhead needs a separate matched timing method and stays unknown. No retrospective threshold or waiver.

<a id="rounded-quad-shader-cost"></a>

## Rounded quads: cost for the other shapes (2026-12-23)

GPU time of existing drawing with the shaders that know rounded quads, against `80248ba`. RTX 4070 Ti, driver 621.47, hosted mode, 1920 × 1080 offscreen, RGBA8, no multisampling. Same picture, instances and pixel shader invocations in both versions.

| Drawing | DX12 | DX11 |
| --- | ---: | ---: |
| Ordinary UI | +1.3 %, about 0.65 µs per screen | no difference |
| Filled quads | no difference | no difference |
| Outlines | +8.5 % | within about 1 % |
| Ellipses | +7.4 % | within about 1 % |
| Triangles | +9.0 % | -1.4 % |
| Images | +9.1 % | +2.2 % |
| Text | +1.0 % | no difference |
| Lines | -16.4 % | within about 1 % |

- **Limits:** one card and one driver, shared with other programs, clocks not fixed. The timer counts in steps of 1.024 µs, 0.4 to 1.3 % of a scene. Standalone mode was not timed. WARP showed the opposite, every existing shape got cheaper there, so WARP times say nothing about a card.
- **Decision (Core):** accepted, one pixel shader stays for all shapes. A separate one for rounded quads would add a pipeline change and a draw call at each switch between boxes and text. That price was not measured.
- **Keep `nointerpolation`** on `inst_uv` and `inst_params`. Without it, outlines and ellipses cost up to 68 % more on DX12 as long as the shader has the rounded quad. Measure every later change of the shared pixel shader on a card, with DX12.

<a id="draw-batches"></a>

## Draw batches: recording against repeating (2026-12-23)

CPU time to record one frame, with draw calls and with one [`c_draw_batch`](public_api.md#draw-batches) that gives the same instances and draws. From [benchmarks/replay](../benchmarks/replay/README.md), Release x64, on a backend that only copies the stream: **no window, no device, nothing about uploads, the graphics card or `Present`.** Lowest and highest median of three runs, in µs per frame.

| Scene | Instances | Draw calls | Batch |
| --- | ---: | ---: | ---: |
| 40 rows of plate, icon and two texts | 840 | 13.2 to 17.3 | 1.9 to 3.1 |
| 200 rows | 4,200 | 71.8 to 96.4 | 11.4 to 15.3 |
| 952 rows | 19,992 | 358 to 473 | 61 to 75 |
| 200 rows, two short texts change in every frame | 4,200 | 75.0 to 99.1 | 10.9 to 15.5 |
| 952 rows, two short texts change | 19,992 | 368 to 500 | 55 to 80 |
| Plain quads alone | 840 | 16.5 to 19.7 | 5.9 to 11.5 |
| Plain quads alone | 4,200 | 75.4 to 95.8 | 35.3 to 62.3 |
| Plain quads alone | 20,000 | 368 to 488 | 200 to 302 |
| 300 texts, none changes | 4,200 | 59.0 to 94.6 | 5.6 to 7.8 |
| 300 texts, 30 change | 4,200 | 56.4 to 92.8 | 13.0 to 19.1 |
| 300 texts, 150 change | 4,200 | 59.6 to 93.3 | 43.1 to 64.2 |
| 300 texts, all change | 4,200 | 55.6 to 93.3 | **80.0 to 118.6** |

- **Gain:** about 5 to 8 times for rows with text, 10 to 12 times for unchanged text, 1.5 to 3 times for plain quads. In absolute terms an ordinary screen of 840 instances saves 11 to 14 µs per frame, which nobody sees.
- **Break-even:** with half of the texts changing a batch still saves about a quarter to a third. With all of them changing, or a batch filled anew in every frame, it costs more than draw calls (about 1.3 to 1.5 times).
- **Not visible:** 100,000 quads of which 122 are in view cost 0.2 to 0.3 ms, for the test of each area.
- **Allocations:** none in a warm frame, also while texts change. Only a batch filled anew allocates, once per text here.
- **Programs without batches (2026-12-24):** 48 alternating runs against the commit before, with a copy of the old program as the control, which stayed within 0.6 %. The same or faster: quads, lines, triangles, handle text; rounded quads take 8 % less, images 33 % less. A little slower: texts by descriptor 2 % (about 2.5 ns per call of 13 glyphs), a scrolling UI scene of 641 instances 1 to 2 % (under 0.1 µs per frame), the demo card under 1 %. No allocations in a warm frame, as before.
- **Limits:** one machine, shared with other programs, clocks not fixed; the runs differ by up to a factor of two. Two of the three runs are from before the `__forceinline` in `renderer.cpp`, so their draw calls of quads are about 8 % too high. Read the ratios as orders of magnitude.

## Proposed benchmark matrix

The runner implements a subset of this matrix; rows without a workload (resize, minimize, abandoned frames, composition, external swapchains, overdraw and rotation sweeps) are proposals. Construct UI-like scenes with draw calls; no widget framework is assumed.

| Workload | Vary or isolate |
| --- | --- |
| Empty frame, then standalone test card | Fixed input and labels; distinguish framework overhead from demo formatting, polling and presentation. |
| Settings panel and scrolling list | Repeated labels, icons, nested clips, changing values, hover highlights and translucent popups. Compare static and scrolling content with identical assets. |
| Primitive and batch stress | Sweep homogeneous instance counts through buffer growth. Hold area fixed while alternating textures/scissors; hold count fixed while varying overdraw, rotation, thin lines and triangle bounds. |
| Typography and assets | Warm handle versus family lookup, measure plus draw, multiline/fallback text, cold font sizes, decoded versus raw images, repeated unload/reload and atlas pressure. |
| Host and lifecycle | Separate owned HWND, composition and external presentation. Isolate host waits, resize/minimize/restore, abandoned frames and in-flight resource churn from steady state. |

## Reproduction and regression tracking

1. Record revision and dirty state, [build](build.md) configuration, toolchain and shader artifacts, OS, CPU, actual adapter/LUID or WARP, driver, power conditions and background load. Fix resolution, DPI, format, buffer count, presentation mode, sync interval, tearing, input source, fonts, assets and scene seed. Record profiling/debug settings. Do not pool unlike configurations.
2. Check equivalent pixels and workload counts first ([testing](testing.md)). A truncated, skipped or missing draw is not a speedup. Predeclare warm-up, sampling window and repeat count. Capture startup separately, warm caches/capacities for steady state, then repeat interleaved baseline and candidate runs. Keep validation and timed runs separate. Compare profiling off/on to quantify overhead.
3. Save raw frame records keyed by revision, configuration, run, scene and frame. Compare only matched baselines; retain outliers and annotate disruptions. Report sample counts, elapsed time, median and tail frame times (p95/p99), worst spikes, run-to-run spread, CPU/GPU/wait breakdowns and counter deltas. Normalize throughput by actual elapsed time and identify the event counted. Investigate repeatable changes beyond measured noise; budgets and acceptance thresholds remain undecided.

**Priorities:** protect correctness and predictable frame times first. Measure stalls and allocation spikes before tuning batching, shader instructions, register pressure, sampling or overdraw. Reuse capacities and cached resources; pursue asynchronous retirement without weakening lifetime guarantees. Preserve the 76-byte instanced path. Future indexed geometry, offscreen effects and embedded content should use specialized commands in the same ordered stream, not expand every basic instance or shader. See [roadmap](roadmap.md).

## P03 profiling budget protocol (prospective only)

**Owner limits, additional per frame:** disabled CPU ≤2 µs; enabled CPU ≤10 µs and GPU ≤20 µs; zero added steady-state heap allocations, blocking synchronization or drops. These are profiler limits, not general regression thresholds. P01-005/006 remain open. Require the [natural-pressure re-entry gate](handoff.md#p01-006b) and [original two-session controls](../benchmarks/controls/README.md) unchanged before a separately authorized study. No historical run, capture, pilot, offscreen or CPU sink result qualifies.

**Reference and treatments.** Archive the pre-P03 source manifest separately for renderer regressions. For each candidate freeze three matched Release x64 arms: R = reviewed private copy of that candidate with all profiler state, hooks, branches, counters, timers and queries compiled out, retaining normal FPS, safety and fence logic; D/E = same candidate binary, statistics disabled from launch / enabled before first begin and left on. Keep harness probes identical across arms; bound observer effects before transferring results to production. Neither D nor an older renderer is R. Test D−R CPU and E−R CPU/GPU; also report E−D separately, never add medians. Verify identical ordered work, issued counts and pixels per backend first, outside timing.

- **Fixed cells:** DX11 and DX12 separately, same verified adapter/driver and settings above, hidden owned 800×600 HWND, four buffers, vsync off, no input, capture or imposed pacing. [Workloads](../benchmarks/README.md#workloads) seed 42: `empty`, `test_card`, `ui_scroll` (200 rows), `alt_textures` (512), `quads_large` (20,000). One fresh process per arm and scene: 240 warmup, 1,000 identical scene indices starting at zero, 64 drain frames. No extrapolation to churn, other hosts or display latency.
- **CPU:** symmetric profiler-independent QPC marks from begin through end return excluding only actual `Present`, retaining ordinary waits and deferred work. Charge E one post-end snapshot copy separately timed and included in its frame total. Report phases, nested waits, Present and inclusive latency separately; removing Present time cannot remove pacing effects.
- **GPU:** separate runs require independent identical asynchronous brackets around all frame commands including profiler queries and resolves, excluding presentation. Validate IDs, coverage, frequency, disjoint handling without overlapping DX11 disjoint scopes, and sensitivity despite the 1,024 ns lattice. On-only timestamps cannot measure this delta; GPU proof is currently unavailable.
- **Zero gates:** audit paths and count per-frame allocation sites/bytes across renderer threads, waits/flushes and drops in every arm; check actual submission, `S_OK`, zero lost draws/instances and complete valid measured sample IDs where expected after drain. No offsetting additions by savings. Frame-thread `new` alone cannot prove zero heap activity; incomplete coverage stays unresolved.

**Statistical screen, not a maximum guarantee.** In each of two fresh sessions randomize balanced chronological groups containing both process orders per contrast. Per backend, scene, endpoint, order and session estimate the mean of group medians of scene-index-paired frame deltas. Use independent groups, not frames, for Student t intervals. For cap Δ reserve b = Δ/4 for measurement bias. Require 90% intervals strictly inside ±b for each arm’s A/A and zero-pulse sham, and inside Δ±b for independently calibrated endpoint pulses of size Δ (TOST). Noninferiority requires the one-sided 95% upper bound + b < Δ in every treatment cell; no pooling rescue or selectable claims. Publish two-sided 95% intervals, raw ticks, p50/95/99, maxima and all excursions. Investigate apparent gains and drift. Finite noisy pairs cannot prove a hard per-frame maximum or universal absence of events; even a passing typical-frame screen cannot waive those limits.

**Cost and stop rule.** At zero effect, historical DX12 work SD 3.599 µs would imply roughly 444 independent groups for 80% power in just one ±0.5 µs A/A cell (`8.56(s/b)²`), not a forecast. Use a discarded pilot and contiguous-group resampling to size for ≥80% joint power with finite samples (true treatment effects Δ/2, unbiased controls). Freeze source and binary hashes, seeds, schedule, counts, deadlines and analysis before confirmation; stop unresolved if precision, systematic error or dependence cannot be bounded within authorized cost. Stop on first invalidity, zero-gate violation, timeout or any Present ≥100 ms in any phase. Preserve failures and outliers; no resume, selective rerun, optional extension or retrospective change of claim.
