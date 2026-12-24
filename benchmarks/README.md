# FlashGUI benchmarks

`flashgui_benchmarks` is the [P01-006](../docs/roadmap.md) workload runner: one process renders one seeded workload on one backend and writes raw per-frame records, distributions and the run's settings as CSV. It uses the public API only: `initialize(hwnd, …)` / `initialize_dx11(hwnd, …)` on a window it creates and **never shows**, a library-owned swapchain, `set_vsync(false)`, and the opt-in frame statistics of [frame_stats.h](../flashgui/include/flashgui/frame_stats.h). No injection, no input, no desktop capture, no readback, and no wait or flush added for profiling. The protocol follows [performance](../docs/performance.md).

A run is a measurement of one machine in one state. Nothing here is a budget, a ranking of the backends or an acceptance threshold, and most of the timing fields are diagnostics rather than baselines: read [Baselines and diagnostics](#baselines-and-diagnostics) before quoting a number.

Related: [conversion](conversion/README.md) is a CPU recording comparison for P04-003; the v2 runner is implemented, but no timed session has been collected and conversion cost is still unverified ([status](../docs/performance.md#conversion-cost-p04-003-unverified)).

## Build

x64 only, C++17, `/W4`, static CRT, no PCH. Prerequisites, the MSBuild location, the local include shim and the tool-level `lock: "msbuild"` rule are those of [build](../docs/build.md). From the repository root in `cmd.exe`:

```bat
MSBuild.exe flashgui.sln /t:flashgui_benchmarks /p:Configuration=Release /p:Platform=x64
```

Time **Release** only. The library does not enable the DX12 debug layer. Only the **Debug DX12** runner requests it before device creation, if available. `build_configuration` records the build, not layer availability. The project is registered in `flashgui.sln` for x64 Debug and Release; x86 solution configurations map to x64 and do not build it. CMake does not know this project.

## Run

From the repository root in `cmd.exe`. The two variables are examples: any output directory, and the commit and dirty state of the tree that was built.

```bat
set OUT=_scratch\bench\session1
set REV=5886689 dirty
x64\Release\flashgui_benchmarks.exe --list
x64\Release\flashgui_benchmarks.exe --backend dx12 --workload ui_scroll --out %OUT% --revision "%REV%" --hardware
```

`--backend`, `--workload`, `--out` and a final `--hardware` are required. **It opens the graphics card and a window, so it needs an [agreed time slot](../docs/testing.md#tests-that-touch-the-desktop)**; without `--hardware` it ends with 2 before anything. Everything else has a default that is written to the outputs, so a run is reproduced from its meta file alone. In the table a word in capitals stands for a value.

| Argument | Default | Meaning |
| --- | --- | --- |
| `--run LABEL` | backend, workload and seed, as in `dx12_ui_scroll_seed1` | Prefix of the three output files, letters, digits, `.`, `_` and `-`. Existing outputs are never overwritten (exit 2). |
| `--revision TEXT` | `unspecified` | Recorded verbatim. The executable cannot know the commit or dirty state. |
| `--seed N` | 1 | Seeds positions, colours, image pixels and text. |
| `--count N` | per workload | Workload size; `--list` gives its unit, default and limit. Rejected where it does not apply. |
| `--warmup N` | 240 | Frames before the first block, statistics on. |
| `--frames N` | 1000 | Measured frames per block. |
| `--blocks N` | 4 | Even. Statistics off, on, on, off, repeating. |
| `--settle N` | 16 | Unmeasured frames after each statistics toggle. |
| `--drain N` | 64 | Most extra frames an on-block renders to collect delayed GPU samples. |
| `--buffers N` | 4 | Swapchain buffer count passed to the initializer (2 to 16). |
| `--width N`, `--height N` | 800, 600 | Client size of the hidden window. |
| `--max-seconds N` | 120 | Limit of the frame loop. |

Run one process at a time and nothing else that uses the GPU. The whole matrix, typed at the prompt (double each `%b` and `%w` to `%%b` and `%%w` in a batch file):

```bat
for %b in (dx11 dx12) do for %w in (empty ui_static ui_scroll text_handles text_family image_churn font_churn alt_textures alt_clips quads_large rows_single rows_batch rows_single_change rows_batch_change test_card) do x64\Release\flashgui_benchmarks.exe --backend %b --workload %w --out %OUT% --revision "%REV%" --hardware
```

| Exit | Last line | Meaning |
| --- | --- | --- |
| 0 | `DONE` | The loop completed and every measured frame with statistics was submitted whole **and presented by the library**. Frames without statistics cannot be checked. A preceding `NOTE` line reports faulted warmup, settle or drain frames, which are in no distribution. |
| 1 | `FAIL` | Initialization or a workload asset failed, the device was lost, the outputs could not be written, or at least one measured frame with statistics has a [fault](#run_framescsv). After device loss and for faulted frames the outputs are still written, with every raw field of the faulted rows. |
| 2 | | Invalid arguments, unknown workload, or the outputs already exist. Nothing ran. |
| 3 | `SKIP` | A prerequisite is missing (a font family is not installed). Not a pass. |
| 4 | `LIMIT` | `--max-seconds` ended the frame loop: partial outputs, `truncated_by_time_limit` is 1. Also the exit of the watchdog, which ends the process without outputs when the run exceeds `--max-seconds` + 60 s. |

An initialization failure is exit 1: the public initializers do not say whether an adapter is unsupported or something is broken. A system on which the hidden window's `Present` does not return `S_OK` fails every measured frame and exits 1; it cannot be measured with this runner.

## Workloads

Every scene is a function of the seed, the arguments and the frame index. No clock, input or `get_fps()` reaches a frame, text is formatted during setup, and the draw functions allocate nothing, so per-frame allocations belong to the renderer. Fonts are Verdana, plus Impact for `test_card`.

| Name | `--count` | What it isolates |
| --- | --- | --- |
| `empty` | | `begin_frame` and `end_frame`: frame overhead, the owned clear and Present. |
| `ui_static` | list rows, 200 | A settings screen: title bar, eight icon and label navigation entries, a clipped panel holding a clipped list (icon, label, measured right-aligned value, toggle per row), a scrollbar and a translucent popup. Identical every frame. |
| `ui_scroll` | list rows, 200 | The same assets with the list scrolling 3 px a frame, the hover row and values changing, the selection moving every 240 frames and the popup opening and closing every 180. Instance counts vary by frame. |
| `text_handles` | source lines, 48 | Warmed text: the target filled with measured multi-line UTF-8 lines in three cached fonts through font handles; the leading line rotates every frame. |
| `text_family` | source lines, 48 | The same frame through the family-name overloads, which look the font up by key on every call. |
| `image_churn` | image edge, 64 px | Cold images: one raw RGBA `load_image` and one `unload_image` inside every frame, eight images live. |
| `font_churn` | | Cold text: `get_font` at a size not cached, four lines drawn, `unload_font`, inside every frame. |
| `alt_textures` | instances, 512 | A fixed grid of image quads whose neighbours never share a texture: one draw call and bind per instance. |
| `alt_clips` | instances, 512 | The same grid untextured, neighbours alternating between two clip rectangles that both contain them. |
| `quads_large` | instances, 20000 | One homogeneous batch of 6 × 6 untextured quads, one draw call. Past the initial instance buffers of both backends; the growth happens in warmup. |
| `rows_single`, `rows_batch` | rows, 200 | Rows of a plate, an icon and two texts, 21 instances each, by descriptor calls and as one `c_draw_batch`. Identical every frame. |
| `rows_single_change`, `rows_batch_change` | rows, 200 | The same with another active row in every frame: two short texts of the batch change. |
| `test_card` | | The frame of [exe_demo](../exe_demo/winmain.cpp) with its FPS, mouse, click, wheel and typed labels frozen to fixed strings and INSERT not held. It decodes the demo's embedded logo. |

`ui_static` against `ui_scroll`, `text_handles` against `text_family` and each `rows_single` against its `rows_batch` are matched pairs; the last ones are also measured [without a window](replay/README.md). The churn workloads create and retire a texture every frame, the worst case; each frame then contains a completion wait of the backend, and that wait, not drawing, sets their frame time (see `gpu_wait_ns` below). Keep them apart from the warmed ones. A sweep over `--count` on `quads_large`, `alt_textures` and `alt_clips` covers the growth and batch rows of the proposed matrix. Not covered: overdraw, rotation and thin-line sweeps, decoded-image and atlas-pressure cases, resize, minimize, abandoned frames, composition and external swapchains.

## Protocol

1. The adapter inventory and the first memory checkpoint are taken, then the hidden window is created and the backend initialized. The runner times five `Sleep(1)` calls for the meta file. Assets are built outside any frame.
2. **Warmup** frames run with statistics on, so buffer growth and first-use costs are in the raw rows and out of the distributions.
3. Each **block** sets the statistics mode, runs `--settle` unmeasured frames, then `--frames` measured ones. Every block replays the same frame indices from 0, so the off and on blocks draw the same sequence. The off, on, on, off order gives each mode an early and a late block.
4. After an on-block's measured frames, **drain** frames continue the sequence until every measured frame's GPU sample has been delivered or `--drain` is reached. They exist only to carry delayed samples and count in no distribution.
5. The window message queue is pumped, the device and window are checked and the time limit is tested between frames, outside the timed intervals. No output is written and nothing is printed until the loop has ended.
6. After the loop, including a time limit, the runner calls `wait_for_gpu()` unless the device or window was lost. Nothing submits after this final wait. Close calls `abandon_frame()`, waits only if the final call never returned or was skipped (including exception cleanup with a renderer), then resets the renderer before the window wrapper. The public wait returns no success status. Backend shutdown is unchanged: DX11 waits if work is still marked submitted, DX12 attempts its own flush. These steps are outside every distribution.

GPU samples arrive in a later frame's statistics, at most one per frame, identified by `m_gpu_frame_id`. The runner matches each to the row of the frame it measured and never assumes a delay or an order; a sample for an earlier block can arrive after statistics were off for a whole block. A frame whose sample did not arrive before the run ended is `unresolved` with an **empty** `gpu_ns`. The backend reports discarded samples only as a running total (`gpu_missing_total`), so the runner cannot say which unresolved frame was discarded and which was still pending.

## Outputs

Three files per run in `--out`, named after the run label. Fields that were not measured are empty, never 0. `format_version` is 2; [format 1](#format-1) files differ in a few names.

**Console only (P01-006.b).** Before the final status, `Present` summarizes positive `present_ns` from matching statistics-on snapshots across warmup, settle, measure and drain, including unsuccessful attempts. It gives the count at `>=100 ms` (and how many returned `S_OK`), the first peak in ns with phase, `begin_index` and `S_OK` flag, and the count in `[0.5, 100) ms` over all attempts under 100 ms (`0/0` means no denominator). Without timings it prints `no timed stats-on attempts`; off-frame totals cannot reveal `Present`. This is a post-run diagnostic, not an exit condition, performance comparison or [study gate](../docs/performance.md#p01-006b-present-delay-checkpoint).

### run_frames.csv

One row per `begin_frame`, in order, all phases.

| Column | Meaning |
| --- | --- |
| `run`, `backend`, `workload`, `seed` | The run's key. |
| `block`, `phase`, `stats` | Block index; `warmup`, `settle`, `measure` or `drain`; `on` or `off`. Warmup rows carry block 0. |
| `scene_frame` | Frame index the workload drew. |
| `begin_index` | Count of `begin_frame` calls so far, from 1. Must equal `frame_id`. |
| `bench_begin_ns`, `bench_record_ns`, `bench_end_ns`, `bench_total_ns` | This program's `steady_clock` around `begin_frame`, the workload's draw calls, `end_frame`, and all three. Present in both modes. `bench_end_ns` contains submission, Present and deferred texture destruction. |
| `allocs`, `alloc_bytes` | `operator new` calls and requested bytes on the frame thread between `begin_frame` and the return of `end_frame`. See the limits below. |
| `valid`, `fault` | Statistics on: `valid` is 1 and `fault` empty for a frame that counts. Otherwise `valid` is 0 and `fault` names the first check that failed: `no_snapshot` (the renderer had no statistics for it), `frame_id` (not equal to `begin_index`), `abandoned`, `not_submitted` (skipped, or ended without a submission), `dropped_instances`, `not_presented` (submitted, but the library's `Present` did not return `S_OK`). A faulted row keeps every field the renderer reported. Both are empty with statistics off: such a frame cannot be checked. |
| `frame_id` … `draw_list_capacity_bytes`, `submitted`, `presented`, `abandoned`, `skipped` | `s_frame_stats` as the renderer reported it for this frame, field for field without the `m_` prefix. See the header for definitions; `gpu_wait_ns` and `present_ns` are parts of `cpu_ns`, inside whichever phase they happened in, not additions. `cpu_ns` also covers `begin_frame`, which has no phase field of its own. |
| `delivered_gpu_frame_id`, `delivered_gpu_ns` | The older frame's sample this frame's statistics carried, if any. Raw, before matching. |
| `gpu_missing_total` | The renderer's cumulative count of unavailable or discarded samples. |
| `gpu_state`, `gpu_ns` | For **this** frame after matching by ID: `off` (statistics off), `none` (no snapshot), `valid` with the frame's own GPU interval, or `unresolved` with `gpu_ns` empty. |

`gpu_ns` is the interval between the two timestamps the backend places: DX11 around `ExecuteCommandList`, DX12 from the start of the frame's command list to before its close. Presentation is outside both. `scissor_sets` is one higher on DX12, which sets the target scissor in `begin_frame`; `buffer_growths` is not comparable across backends.

### run_summary.csv

`metric, unit, stats, block, count, excluded, min, mean, median, p90, p95, p99, max, stddev` for the measured phase: per mode over all its blocks (`block` = `all`) and per block. With statistics on, only frames without a fault contribute; `excluded` counts the measured frames left out, including, for `gpu_ns`, frames without their own sample. `p90`, `p95` and `p99` are nearest-rank, the median averages the two central samples of an even count, `stddev` is the sample deviation. A row with `count` 0 has empty value fields.

Metrics: the six `bench_`/`alloc` columns in both modes; every numeric `s_frame_stats` column, `gpu_ns` and `cpu_work_ns` with statistics on. `cpu_work_ns` is `cpu_ns - gpu_wait_ns - present_ns`: the frame thread's time outside the two places the statistics time as blocking.

### run_meta.csv

`key,value` rows.

| Keys | Meaning |
| --- | --- |
| `format_version`, `run`, `revision`, `backend`, `workload`, `workload_summary`, `seed`, `count`, `count_unit`, `warmup_frames`, `measured_frames_per_block`, `blocks`, `settle_frames`, `drain_frames_limit`, `max_seconds`, `buffers_requested`, `width`, `height` | The arguments in effect. |
| `vsync`, `window`, `swapchain` | What this program requested. |
| `source_swapchain_format`, `source_swap_effect`, `source_present` | **Read from the backend sources when the runner was written, not queried**: the owned initializers expose neither the swapchain nor the device. Recheck them when the backends change. |
| `build_configuration`, `compiler`, `language`, `clock`, `alloc_scope` | The benchmark executable. |
| `os_version`, `cpu`, `logical_processors`, `power_ac_line`, `power_scheme`, `priority_class`, `qpc_frequency_hz`, `window_dpi`, `dpi_awareness`, `system_allows_tearing` | The machine and process. `power_scheme` is the active scheme GUID. |
| `sleep_1ms_observed_median_ns` | Median of five `Sleep(1)` calls in this process after initialization. The DX11 backend polls for GPU completion with `Sleep(1)`, so its `gpu_wait_ns` comes in steps of this size. |
| `adapter_count`, `adapter<i>_description`, `_vendor_device_subsys_revision`, `_luid`, `_software`, `_dedicated_video_bytes`, `_driver_version` | Every DXGI adapter, from this program's own factory. |
| `adapter_rule`, `adapter_expected` | The library's adapter choice reproduced here and the index it yields (-1 if it could not be reproduced). |
| `adapter_most_local_growth`, `adapter_expected_matches_growth` | The adapter on which this process's video memory grew most during the run, and whether it is the expected one. Corroboration, not proof: an owned DX11 device can fall back to WARP without this program seeing it, and software adapters may report no usage. |
| `memory_<checkpoint>_private_bytes`, `_working_set_bytes`, `_peak_working_set_bytes`, `memory_<checkpoint>_adapter<i>_local_bytes`, `_non_local_bytes` | Process counters and `QueryVideoMemoryInfo` current usage at `start`, `initialized`, `setup`, `warmup`, `block<k>` and `end`. |
| `initialize_elapsed_ns`, `setup_elapsed_ns`, `loop_elapsed_ns` | Wall time of initialization, asset creation and the frame loop. |
| `final_wait_elapsed_ns`, `teardown_wait_elapsed_ns` | Wall time of the explicit final and fallback `wait_for_gpu()` calls respectively, not proof of GPU completion. Empty means no call, not a zero-duration wait. A normal run has an empty fallback field. Earlier format 2 builds timed `abandon_frame()` and a second wait together and timed the skipped final wait branch even on loss. |
| `teardown_release_elapsed_ns`, `teardown_elapsed_ns` | Renderer and window wrapper reset (including backend shutdown); total teardown from before `abandon_frame()` through session and watchdog destruction, including any fallback wait but excluding the final wait. |
| `block<k>_stats`, `block<k>_measure_elapsed_ns` | The block's mode and the wall time from its first measured `begin_frame` to its last measured `end_frame` return, including the work between frames. Divide measured frames by it for frames **started and ended** per second; it is not a presentation rate. |
| `frames_run`, `truncated_by_time_limit`, `device_lost`, `window_visible_at_end` | Run status. `device_lost` includes a lost window during the loop or device loss detected through the final wait, not a check of shutdown. |
| `measured_frames_off`, `measured_frames_on` | Measured frame counts per mode. |
| `invalid_frames_on`, `frame_id_mismatches_on`, `not_presented_frames_on` | Measured frames with a fault, and how many of them have the fault `frame_id` or `not_presented`. They are excluded from the distributions and make the run exit 1. |
| `faulted_frames_unmeasured_on` | Warmup, settle and drain frames with a fault. Reported by the `NOTE` line; they do not change the exit code. |
| `gpu_valid_frames`, `gpu_unresolved_frames`, `gpu_no_snapshot_frames`, `gpu_samples_unmatched`, `gpu_missing_reported_total` | GPU sample accounting for the measured on-frames; samples that named no eligible row; the renderer's final cumulative total. |
| `gpu_ns_common_values`, `gpu_ns_common_samples`, `gpu_ns_common_step` | How coarse the GPU samples are: the number of distinct `gpu_ns` values that each hold at least 1% of the valid measured samples, how many samples they hold together, and the greatest common divisor of the gaps between them (0 with fewer than two). An observation of this run, not the timestamp frequency, which the library does not expose. Absent without samples. |
| `sum_instances_on`, `sum_draw_calls_on`, `workload_signature` | Totals over measured on-frames without a fault, and an FNV-1a hash of (`scene_frame`, `instances`, `commands`) over the first on-block. Equal arguments must give equal values on both backends and on every run; compare them **before** comparing times. |
| `median_bench_total_ns_off`, `median_bench_total_ns_on`, `median_cpu_ns_on`, `median_cpu_work_ns_on`, `median_gpu_ns_on` | Convenience copies of summary medians. |
| `stats_on_minus_off_median_bench_<phase>_ns` | Median with statistics on minus median with them off, for `begin`, `record`, `end` and `total`, pooled over blocks. **A difference between two modes, not the cost of the statistics**; see below. |
| `stats_on_minus_off_median_bench_<phase>_ns_blocks_<off>_<on>` | The same difference for one off block and one on block, in run order. |

### Format 1

The original files say `format_version,1`. They have no `fault` column, `sleep_1ms_observed_median_ns`, `teardown_wait_elapsed_ns`, `teardown_release_elapsed_ns`, `faulted_frames_unmeasured_on` or `gpu_ns_common_*` keys, and per-block-pair differences only for `total`. Their difference keys start with `stats_overhead_median_`. A format 1 run counted a submitted but unpresented frame as valid and reported it only through `not_presented_frames_on`; check that key is 0 before using one.

## Baselines and diagnostics

Before anything else, check equivalence: `invalid_frames_on` must be 0 and `workload_signature`, `sum_instances_on` and `sum_draw_calls_on` must match between the runs compared. A frame that drew less is not faster. Compare a baseline build with a candidate build in the same statistics mode, never one mode against the other.

The classification below rests on two sessions of 2026-12-21 (format 1, Release, seed 42, 120 warmup frames, 4 blocks of 500 measured frames, 100 for `image_churn`; `ui_scroll`, `test_card`, `alt_textures`, `quads_large`, `image_churn` on both backends; one machine, NVIDIA GeForce RTX 4070 Ti). "Spread" is the largest block median divided by the smallest, over the four blocks of one mode across both sessions. Two sessions on one machine show which fields repeat **there**; they are not a baseline for another machine, driver or revision. [Performance](../docs/performance.md) keeps the observations.

**Usable as a baseline for one build on one machine**

- **Counters and allocation counts** (`instances`, `commands`, `draw_calls`, `drawn_instances`, `texture_binds`, `scissor_sets`, `pipeline_binds`, `upload_bytes`, `dropped_instances`, `buffer_growths`, `draw_list_capacity_bytes`, `allocs`, `alloc_bytes`). Identical for every measured frame between the two sessions. `allocs` was 0 in every measured frame of the four warmed workloads and 1 in every `image_churn` frame.
- **`bench_record_ns` and `record_ns`**: the caller's draw calls into the renderer, no driver call. Spread at most 1.06 for the four warmed workloads on both backends. The clock resolves 100 ns, so medians of 5 to 7 µs (`ui_scroll`, `test_card`, `alt_textures`) carry about 2%.
- **`submit_ns`**: spread at most 1.15, except 1.28 for DX11 `alt_textures`.
- **`cpu_work_ns`**: spread at most 1.12 in nine of the ten backend and workload cases, 1.75 for DX12 `alt_textures`, whose slower blocks were also the ones with the longest `present_ns`. It is what remains of `cpu_ns` after the two timed blocking calls, so it still contains driver calls that can block; repeat sessions before trusting a difference.
- **`gpu_ns`, median only, and only when it is many steps**. See GPU time below.

**Diagnostic only**

- **Everything that contains Present: `present_ns`, `bench_end_ns`, `bench_total_ns`, `end_ns`, `cpu_ns`.** The window is never shown, so this is not the presentation of a visible, composited or independently flipped window, and nothing about it transfers to one. Block medians of the same workload and mode differed by up to 8.6× for `present_ns`, 5.5× for `bench_end_ns` and 4.8× for `bench_total_ns`. Use them to see where a frame blocked, not how much work it did.
- **`gpu_wait_ns` is time the frame thread was blocked, not time the GPU worked.** On DX11 the wait polls with `Sleep(1)`: in both DX11 `image_churn` sessions 98% and 99% of the measured waits were within 8% of a whole multiple of 15.625 ms (66% and 76% of them one period) while the same frames' median `gpu_ns` was 17 µs. A separate process on that machine measured `Sleep(1)` at 15.3 to 15.6 ms. The roughly 15.5 ms DX11 churn frame is therefore the timer period, and the DX12 figure for the same workload (median wait 4.7 ms, an event wait) is not comparable with it. Compare `gpu_wait_ns` against the run's `sleep_1ms_observed_median_ns`.
- **Final wait and teardown.** `final_wait_elapsed_ns` was 3.97 and 3.98 s in the two DX11 `image_churn` runs and 2 to 11 ms in the other eight DX11 runs; `teardown_elapsed_ns` was 3.98 to 4.05 s in all ten DX11 runs and 36 to 96 ms on DX12. In both places the slow step contains a `wait_for_gpu()` issued when nothing had been submitted since the previous wait (in `image_churn` the last frame already ended with one). Two separate hidden DX11 probes timed the repeated explicit call at 3.978–3.981 s, versus 6–8 ms after draws and 18–19 ms for renderer reset after a drain. The runner no longer repeats that call at teardown. A final wait after `image_churn` can still take seconds: deferred unload already attempts a flush, but neither the workload name nor a measured in-frame wait proves completion. The runner keeps the final wait. The cause of the DX11 delay itself is unknown; these are wall times outside all frame distributions.
- **Statistics on minus off is not an overhead measurement.** In the four warmed DX11 workloads the `bench_end_ns` median of the on-block was **lower** than that of its paired off-block in 14 of 16 block pairs (by 5 to 122 µs; the two exceptions were +1 and +19 µs), while the mean and p90 of the same pairs moved in both directions by up to 0.8 ms. A repeated sign is not noise: with statistics on, DX11 `end_frame` blocks differently, so the two modes are not the same frame plus a cost. The cause is not established. On DX12 the same 16 pairs split 8 to 8 between −517 and +708 µs. Do not derive a statistics cost, or its absence, from any `end` or `total` difference. The `begin` difference, which contains no Present, was positive in 15 of 16 DX11 pairs (0.8 to 2.7 µs) and 13 of 16 DX12 pairs; the `record` difference stayed within 250 ns, about two clock ticks, for the three small workloads. The copy made by `get_frame_stats()` happens after the timed interval and is in neither.
- **Off-blocks cannot be validated.** With statistics off no renderer field exists for the frame, so a skipped or unpresented off-frame is invisible; the device and window checks between frames are the only guard. Off-block timings are trusted only through the identical frame sequence of the on-blocks.

**GPU time.** `gpu_ns` covers the frame's own commands as the backend brackets them, on the GPU's clock; it says nothing about presentation or about a frame without a `valid` sample. Two limits:

- *Coarse ticks.* In 17 of the 20 runs the common sample values were 1,024 ns apart (`gpu_ns_common_step`; the three others, all `image_churn`, were 32 ns). The medians of the three small workloads are 7 to 12 such steps on DX12 and 12 to 20 on DX11, about 100 for `quads_large`. A median of 7 steps cannot resolve a change under 14%; a difference of one step between two runs is not a result. The `empty` workload measured one step in the earlier smoke runs.
- *DX11 tails.* In the eight warmed DX11 runs 10% to 34% of the valid samples exceeded ten times the run's median (p95 of 2.2 to 3.4 ms against medians of 12 to 104 µs); on DX12 at most 4.6% did. The DX11 interval spans whatever the GPU did between two timestamps on the immediate context, so its mean, upper percentiles and maximum are not the workload's GPU cost. Use the median.

**Allocations** are `operator new` calls of code linked statically into the executable: the benchmark, the C++ runtime and `flashgui.lib`. `malloc` (including the image decoder), `HeapAlloc`, COM, DirectWrite, the D3D runtimes and drivers are **not** counted, nor is any other thread. A count of 0 means the renderer made no C++ allocation on the frame thread in that frame, not that the process allocated nothing.

**Memory** is checkpoints, not a per-frame trace or a high-water mark of GPU residency. Video memory is the process's usage as DXGI reports it for an adapter.

Keep raw outputs with the revision and configuration that produced them, repeat sessions, interleave a baseline and a candidate build, and report distributions with sample counts as [performance](../docs/performance.md) requires. Captures and debug layers belong to separate runs ([MCP integrations](../docs/mcp.md)).

## Verification status

**Format 2 sessions, 2026-12-21.** Six workloads (`test_card`, `ui_scroll`, `alt_clips`, `text_handles`, `quads_large`, `image_churn`) on both backends in two sessions, seed 42, `--warmup 40 --blocks 4 --frames 100`: 24 successful processes (`_scratch/p01-current/format2-1`, `format2-2`, ignored). 4,800 valid measured statistics-on frames and 4,800 off, no invalid frames; signatures and counts repeat across sessions; 90 drain-only frames are unresolved and in no distribution. DX11 `image_churn` final wait 3,977 and 3,973 ms, teardown 27 and 21 ms. These runs verify the format 2 runner and repeatability, not performance. The classification in [Baselines and diagnostics](#baselines-and-diagnostics) still rests on the format 1 sessions (different warmup and block sizes); its numbers are not re-derived from format 2. A DX11 wait of about 3.98 s with nothing submitted also appeared in independent idle checks, so it is a library-side stall (P03-004), not a runner artifact. Present-inclusive deltas are excluded from overhead and ranking (Core policy). See also [tests/README.md](../tests/README.md) for the correctness gate.

**Format 2 teardown smoke, 2026-12-21.** `5886689` plus local changes, x64 MSBuild `flashgui_benchmarks` Debug and Release, 0 warnings and errors. Release, hidden window, one run per pair with `--seed 42 --warmup 8 --blocks 2 --frames 16 --settle 2`, other settings at defaults. All four exited 0, `teardown_wait_elapsed_ns` empty, no faulted frames or unresolved measured samples. Signatures, instance and draw totals matched across backends. Wall times in ms, not a baseline:

| Backend | Workload | Final wait | Release | Total teardown |
| --- | --- | ---: | ---: | ---: |
| DX11 | `test_card` | 7.1894 | 20.3425 | 20.4348 |
| DX11 | `image_churn` | 3978.6999 | 18.1571 | 18.2461 |
| DX12 | `test_card` | 1.6907 | 36.7106 | 36.7917 |
| DX12 | `image_churn` | 0.0037 | 42.3075 | 42.3993 |

The final DX11 `image_churn` frame recorded 15.3306 ms of in-frame waiting. The 3.979 s above came **after** the frame loop. Raw outputs: `_scratch/p01-bench-drain/` (ignored).

Earlier checks on 2026-12-21:

- **Format 1 executable, hardware runs.** A smoke pass (all 11 workloads, both backends, 150 measured frames per block) and the two sessions above. Every run exited 0 with no invalid, unpresented or unresolved frame, and signatures and instance and draw totals matched across backends and sessions. Controls then: a repeated run gave identical per-frame counters, another seed a different signature, existing outputs and eight malformed argument lists exit 2, `--max-seconds 1` exit 4 with partial outputs, `--drain 0` left the last four measured frames of the final DX12 on-block `unresolved` with empty `gpu_ns`. These show the runner works and supply the diagnostics above. They are **not** performance results.
- **Earlier format 2 sources, no device.** All five sources compiled alone with `cl /std:c++17 /permissive- /W4 /WX /sdl`, linked against an existing Release library, and that executable was run with `--list` and one malformed argument list only.
- **Fault control, no device.** A scratch program links the unchanged `report.cpp` and feeds it recorded and synthetic rows; it calls the functions the runner calls after its loop, including the one that decides the exit code. Replaying all 20 recorded runs gave exit 0, a summary **byte-identical** to the recorded one and identical frame rows plus an empty `fault` column. With `presented` cleared on one measured on-frame of each, every replay exited 1, marked that row `valid` 0 and `fault` `not_presented` with its other fields unchanged, and excluded it once, from its own block only. Synthetic rows produced each of the six faults (exit 1), a fault outside the measured phase (exit 0 with the `NOTE`), device loss (1) and the time limit (4): 144 checks, 0 failed. Built against a copy of `report.cpp` whose fault check ignores presentation, the same control failed 8 of 24 checks and the mutant printed `DONE` for the unpresented frame. Sources and logs are in the ignored `_scratch/p01-bench-review/`; `python _scratch\p01-bench-review\run_control.py` rebuilds and reruns it.

Not covered by the device runs: a faulted frame or `NOTE` line, device loss, fallback wait on early exit, the watchdog, the missing-font skip (3), Debug execution, a fresh checkout, WARP or another adapter.
