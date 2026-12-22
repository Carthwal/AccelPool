# Native D3D12 split · AccelPool 0.5

**This is a Windows 11 application that owns both GPU queues.** There is no virtual adapter for other applications to select. No game workload has been redirected. Windows and the installed drivers manage residency.

## Reproduce the test

1. Open **AccelPool Menu.cmd**, choose **S** and press Enter. Keep other GPU activity steady. The test uses the GTX 1660 SUPER and Radeon RX 580 2048SP. It draws offscreen and does not need a running game.
2. Wait for **PASS**. The times include queue fill and drain, synchronization, readback, verification and per-frame logging. Lower milliseconds per frame is faster. A missing PASS invalidates the run.
3. Inspect the new runs directory. The summary is in split.txt. Each blocks.csv row measures a whole block. Each split.csv row records its frame index, slot, readiness before draw, GPU stage durations in microseconds, CPU consumer time and validation. GPU timestamps use each queue's own frequency. Consumer time excludes reference checking and work queued ahead.
4. For a scripted run from the package use `.\bin\accelpool.exe split runs\pair01`. Use a fresh folder each time. For correctness testing with the D3D12 debug layer already present, use `.\bin\accelpool.exe split-check runs\debug01`. This does not install Windows components.

## What crosses the GPU boundary

1. Both routes draw the same 1024 × 576 integer scene on the GTX. The scheduler checks declared dependencies before allowing the independent field generator and bilateral filter to run ahead. Their inputs are known in advance. The final pass depends on both the scene and the filtered result.
2. On the split route the Radeon reads its own 4 MiB lookup table, generates a 128 × 128 field and runs a 33 × 33 bilateral filter. The table and intermediate remain on the worker. The benchmark keeps a separate GTX table for the control. There is no pooled VRAM budget.
3. Each of three slots has separate resources and a fence. At startup the Radeon queues jobs 0, 1 and 2. After the GTX completes job i, the worker can reuse that slot for i + 3. A single 64 KiB result per frame crosses via shared system memory. The GTX can draw before waiting on that result. It then waits on the slot's published fence, copies in the field and composites it into the scene.
4. The control performs both compute passes on the GTX with identical data and no cross-adapter copies. In both cases the CPU checks all 16,384 field words and the first 16 rows of the final scene. This checks a sample of the composite. A mismatch ends the run. See [implementation](split.hpp).
5. Each run excludes one warmup pair, then alternates the order of the two routes across 12 pairs of 24 frames. Throughput change is the total GTX-only time divided by the mixed time, minus one. Readiness is sampled before GTX draw submission. A result still in flight at that point may arrive before composition.

## Measurements · 2026-12-22

[Hardware and drivers](RESULTS.md) · Ryzen 7 3800X · Windows 11 Pro build 26200. Each release run verified 288 frames per route.

| Release run | GTX ms/frame | GTX + RX ms/frame | Throughput change | Faster mixed blocks | RX ready before draw |
|---|---:|---:|---:|---:|---:|
| [1](results/split-1/split.txt) · [blocks](results/split-1/blocks.csv) | 6.006 | 5.986 | +0.337% | 8/12 | 276/288 |
| [2](results/split-2/split.txt) · [blocks](results/split-2/blocks.csv) | 6.093 | 6.030 | +1.050% | 11/12 | 276/288 |
| [3](results/split-3/split.txt) · [blocks](results/split-3/blocks.csv) | 6.155 | 6.076 | +1.314% | 9/12 | 276/288 |

The mixed route saved 0.020 to 0.079 ms per frame in these runs. The GTX baseline varied by 0.149 ms across runs. These measurements demonstrate overlap and correct data consumption. They do not establish a reliable performance gain outside this test. The separate [debug-layer test](results/split-check/split.txt) passed both device checks and measured −0.159%.

The paired test forces both placements. The [adaptive three-filter regression](results/quick-05/pipeline.txt) selected the GTX for all 32 choices. That workload transfers larger buffers and has different dependencies. The [page migration experiment](RESULTS.md) covers application-owned buffers only.

## What a transparent adapter would require

Microsoft describes [multi-adapter execution](https://learn.microsoft.com/en-us/windows/win32/direct3d12/multi-engine) through an application that targets multiple adapters or through driver support. AccelPool uses the first path for its own frames. Foreground detection supplies a window handle. Capture delivers finished images without the shader bindings, queue ordering or future inputs needed to schedule another process's work. An [indirect display driver](https://learn.microsoft.com/en-us/windows-hardware/drivers/display/indirect-display-driver-model-overview) receives desktop images for output.

The unresolved step is a supported rendering interface that receives an unmodified application's work before execution and preserves resource, synchronization and presentation semantics. The [upstream guest/host design](SOURCE.md) does not provide that interface for a native Windows host. No WDDM render driver is included or installed. Rust, Bodycam, anti-cheat compatibility and game FPS are unverified.
