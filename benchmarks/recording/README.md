# P01 CPU recording diagnostic

Supplementary **benchmark-only explicit build**, not a Visual Studio target. This is not a replacement for the [controlled study](../controls/README.md), a profiler-overhead estimate, an A/A acceptance test, a GPU or presentation benchmark, or a phase gate. No comparison or inference follows from a successful validation.

## Build and run

From the repository root in cmd.exe, with Python 3.9+, VS 18 Community x64 Native Tools and installed `vcpkg_installed/x64-windows-static` dependencies. First create a fresh [verify_clean](../../tools/verify_clean/README.md) build of the renderer to test (tool-level `msbuild` lock). Require exit 0; `--prepare-only` is insufficient. Skip this first command if using an already verified, intact build you have selected.

```bat
python -B tools\verify_clean\verify_clean.py baseline01 --msbuild "%ProgramFiles%\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe"
```

`build.py BUILD --clean LABEL` requires that build's **label**, not a path (letters, digits, underscores or hyphens, starting with a letter or digit). No default snapshot. The private build calls `vcvars64.bat` and `cl.exe` (`/std:c++17 /MT /O2 /GL /W4 /WX`) using FlashGUI headers and `x64/Release/flashgui.lib` from the same `_scratch/LABEL/source/`, plus local `recording.cpp`, [workloads.cpp](../workloads.cpp) and [alloc_counter.cpp](../alloc_counter.cpp). It doesn't rebuild the library or solution. Native import libraries satisfy static link dependencies; no graphics backend is initialized.

Use fresh labels every time. Obtain an idle test slot from Core **before** `test_recording.py` or `run.py` collection. Serialize with the tool-level `gpu` lock, not a CLI option; no concurrent GPU, capture, build or other benchmark load. `--check` reads an existing result without launching the executable.

```bat
python -B benchmarks\recording\build.py repeat01 --clean baseline01
python -B benchmarks\recording\test_recording.py repeat01 smoke
python -B benchmarks\recording\run.py repeat01 grid01 alt_clips 512 42 ab 1001 100
python -B benchmarks\recording\run.py repeat01 grid01 alt_clips 512 42 ab 1001 100 --check
python -B benchmarks\recording\run.py repeat01 batch01 quads_large 20000 42 aa_off 0110 100
python -B benchmarks\recording\run.py repeat01 floor01 empty 0 42 aa_on 0110 100
```

After changing the renderer, repeat `verify_clean` above with a new label such as `candidate01`, then use a separate private build. Keep the harness and workloads unchanged. `test_recording.py` checks each row against the ordered checksums below as well as the independent stream model; no historical directory is needed.

```bat
python -B benchmarks\recording\build.py repeat02 --clean candidate01
python -B benchmarks\recording\test_recording.py repeat02 smoke
```

Keep the selected tree (including Release objects), `inputs.tsv` and `release.log` intact. Before and after the private build, and on each run or check, the scripts verify snapshot hashes, Release build path and freshness, matching object bytes in the archive, and that local shared workload inputs match the selected snapshot. `build.json` pins the label and repository-relative hashes, including the library, FlashGUI sources and headers, build script, harness, installed DirectX libraries and `d3dx12.h`. Use trusted local builds: these checks do not authenticate the tree or pin the entire SDK/toolchain.

`run.py BUILD RUN WORKLOAD COUNT SEED MODE ORDER FRAMES [--check]` starts one process, limit 120 s. `BUILD` and `RUN` are each 1–40 lowercase letters/digits/underscores/hyphens, starting with a letter/digit. `SEED` is an unsigned 64-bit integer. `FRAMES` is 1–10000 **per block**. Supported scenes, fixed 800×600, untextured, unchanged within each run:

- `quads_large`: 2–100000 seeded 6×6 quads, one command.
- `alt_clips`: 2–100000 seeded 12×12 quads on a wrapping grid, alternating overlapping scissors, one command per instance. Includes clip stack operations. Not the same geometry as `quads_large`.
- `empty`: count 0, no commands, separate floor; do not subtract from other scenes.

All builds and runs use `_scratch/reboot-record/BUILD/`. Preserve `build.json` (exact command and input/executable SHA-256), executable and each `RUN/` directory together. `frames.csv` is raw, **not** evidence of success. Use only exit 0 plus `validated.json` (expected job, row count, build manifest, validator and CSV SHA-256) and a passing `--check`. Failure, timeout, missing or malformed rows, changed inputs, mismatched job and existing output fail closed. Retain failed directories; never resume or overwrite. The C++ program writes stdout after the loop; **do not bypass `run.py`**: the independent stream model and complete row checks live there.

## What each row means

- `begin_index` is 1-based. 120 `warmup` frames (60 on then 60 off, block 0, label −1), then blocks 1–4, each with 16 `settle` frames then `FRAMES` `measure` frames. `scene_frame` starts at 0 each block including settle. `order` gives the placebo/treatment `label` per block (`0110` or `1001`). `ab` maps 0/1 to statistics off/on. For `aa_off` and `aa_on` both labels mean the same actual `stats_on` throughout all four blocks; the setter still runs at each boundary. `stats_id` must equal `begin_index` on and be zero off (no snapshot).
- Real production `c_renderer`, global input, `window` and `render`; a message-only HWND supplies the renderer's window dependency as in [renderer_tests.cpp](../../tests/renderer_tests.cpp). DirectWrite initialization outside timing. No regular window, swapchain, device, GPU work, pixels, wait or `Present`. The CPU sink marks only its own successful receipt as submitted, never presented. No native draw or upload counts.
- `t_begin`, `t_recording`, `t_recorded`, `t_end` are outer QPC marks immediately around begin, scene recording and end in **both** modes. `begin_ticks`, `record_ticks`, `end_sink_ticks` are consecutive differences. `elapsed_ticks` is `t_end - t_begin`; `loop_ticks` from `loop_start` spans all rows **including** validation and inter-frame gaps. Divide ticks by `qpc_hz` for seconds. These are elapsed intervals, not thread CPU time. Subphases can round to zero. Clock overhead, cache effects and preemption remain.
- `end_sink_ticks` **includes** count guards and copying the ordered list into a pre-sized sink before the renderer clears it. This is not native submit. Recording-only throughput, if reported, is total measured recorded instances divided by the sum of their frame `record_ticks / qpc_hz` within the same run and block, not FPS. Report raw phase distributions separately; never sum medians. No rankings, budgets or on/off conclusions.
- `capacity_bytes` covers reserved renderer instance and command vectors, not sink storage. `allocs`/`alloc_bytes` sample render-thread C++ `operator new` requests around the four marks. Not malloc, COM, OS, other threads or live memory. Nonempty first warmup requires counter activity; later allocations or capacity changes fail. Rows are preallocated. No snapshot retrieval, comparison, hashing or CSV I/O in timed intervals.
- Every frame must reach the sink exactly once with expected `instances`/`commands`. After timing, all instance bytes and command fields must match the first frame in order; on-mode snapshots independently confirm counts, capacity and state. `stream_hash` repeats that verified reference's FNV-1a 64-bit checksum, not an in-frame timing probe. Python independently reconstructs the seeded scene and compares the ordered little-endian 76-byte instances followed by commands (16-bit texture, four signed scissor coordinates and two unsigned 32-bit range fields, no padding). Inter-frame verification touches memory and can affect subsequent frames. A matching checksum is a diagnostic, not pixel validation.

## P02 reference versus candidate

For P02 a reference and a candidate were each built with `build.py BUILD --clean LABEL` from separate verified clean sources. The same three smoke workloads produced the same three ordered checksums and the same allocation counts (zero measured `operator new` requests) in both. This is an equivalence check of recorded streams, not a timing comparison or overhead claim.

## Pre-change reference: functional smoke only

Historical P01 evidence retained locally at `_scratch/reboot-record/build01/`, built against `_scratch/core-p01-clean/source/`. **Old scripts only** (the old manifest has no `clean` label; current scripts reject it rather than reinterpret it). Original commands: `python -B benchmarks\recording\build.py build01` and `python -B benchmarks\recording\test_recording.py build01 smoke` (serialized). VS 18.12 x64 environment, seed 42, QPC 10 MHz. The three real processes each produced 196 rows, 12 measured, with no measured `operator new` requests. Rechecked each stored result. Duplicate output, altered expected count/workload, seed relabeling, incomplete/extra rows and mutations of schedule, IDs, count, hash, allocation and timing fields rejected. The negative CSV checks modify copies in memory, not the renderer.

| Run | Mode/order | Instances / commands | Ordered checksum |
|---|---|---:|---:|
| `smoke_quads_large` | `ab 0110` | 20000 / 1 | 595105101905827895 |
| `smoke_alt_clips` | `aa_on 1001` | 512 / 512 | 4304387827527625076 |
| `smoke_empty` | `aa_off 0110` | 0 / 0 | 14695981039346656037 |

SHA-256: library `bd74aeb5981e86eca7900badb05bd6bf9202393c45a28120cc04f22a4d92db45`, executable `0c0607143823150579b0f4ab91a0ef6f3594571f0107bb0220b49918d9ee18eb`, `build.json` `cea2eb23e58eeff545c06001b30b321bcbea148e99a3fa56658aa531dd2aa2f4`, `run.py` `c11771607a6261e0576191bd080f829b1342d9f125596f63275081c1605acde5`. These identify this materialization, not a clean Git checkout or a portable timing baseline. Preserve the snapshot, benchmark sources and scripts. For a future study build each revision separately as above, verify equal ordered work first and predeclare hardware, environment, repetitions, settings and exclusions under the [performance guide](../../docs/performance.md).
