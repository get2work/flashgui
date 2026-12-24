# Batches against draw calls, CPU only

`replay.cpp` measures what recording a frame costs with the draw calls and with one `c_draw_batch`, on a backend that only copies the stream. **It creates no window and no
device**, so it needs no time slot, and it says nothing about uploads, drawing or `Present`. For those run the workloads `rows_single`, `rows_batch`, `rows_single_change` and
`rows_batch_change` of [flashgui_benchmarks](../README.md) in a time slot.

It is not a Visual Studio project. After a Release build of the library, from the repository root in an x64 Native Tools prompt (tool lock `msbuild`):

```bat
cl /nologo /std:c++17 /O2 /MT /EHsc /W4 /DNDEBUG /DNOMINMAX /DUNICODE /D_UNICODE /I flashgui\include benchmarks\replay\replay.cpp benchmarks\workloads.cpp benchmarks\alloc_counter.cpp /Fo_scratch\ /Fe_scratch\replay.exe /link x64\Release\flashgui.lib user32.lib gdi32.lib advapi32.lib d3d11.lib d3d12.lib dxgi.lib dxguid.lib dcomp.lib d3dcompiler.lib dwrite.lib
_scratch\replay.exe
```

- Both sides of a pair record the same number of instances and draws, or the program ends with 1. `tests/draw_batch_tests.cpp` compares the streams themselves.
- Each pair runs in the order a, b, b, a. `record` is the median of block means, because one tick of the clock (100 ns) is too coarse for a small scene.
- `allocs` counts `operator new` in the second half of the measured frames of a side (600 in a pair). A warm frame has none. "Filled anew" allocates, since each text is copied again.
- The strings exist before the measurement. What a program saves because it no longer walks its data and formats text is not in here.

Results and what follows from them: [performance](../../docs/performance.md#draw-batches).
