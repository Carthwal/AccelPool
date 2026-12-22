# AccelPool 0.6 developer preview

**Mixed-vendor rendering works for an opt-in Windows renderer. Rust and Bodycam receive no acceleration from this build.** The GTX can draw and compose while the RX computes independent lighting. There is no installed virtual adapter or transparent game submission path.

[Architecture and client contract](ARCHITECTURE.md) · [Driver investigation](DRIVER.md) · [Compatibility](COMPATIBILITY.md) · [Results](RESULTS.md) · [Roadmap](ROADMAP.md) · [Changes](CHANGELOG.md)

### Background GPU routing

Open [Background GPU Routing.cmd](Background%20GPU%20Routing.cmd) for the Windows GPU preference manager. **S** scans, **A** applies once, **W** watches and applies, **M** measures managed apps for ten seconds, **L** lists managed preferences, and **U** rolls them back. Eligible desktop apps can request the Radeon on their next launch. Windows still selects the GTX by default on this machine. The router leaves existing choices intact and never closes open sessions. [Scope, rules, tests and rollback](ROUTING.md).

**E** enables the quiet watcher at Windows sign-in, **T** stops the current watcher, and **D** stops it and disables sign-in launch. Stop it before using **U**. The older Auto display launcher remains separate.

### Build and validate 0.6

From PowerShell in this directory, use Visual Studio 2022 x64 C++, CMake and the Windows 11 SDK with `d3d12umddi.h` and `d3dkmthk.h`. Debug checks require the Direct3D debug layers already available on this machine. No driver installation or elevation is needed. Each suite requires a new output directory.

```powershell
.\build.cmd
.\native\Validate.ps1 -Output runs\hardware06 -Bench
```

The first command builds Release and runs CPU tests. The second checks real hardware, including two brief test windows and an application-local device removal after draining the worker. It runs three pairs of standard and heavy synthetic benchmarks with `-Bench`. Omit that switch for just correctness. The recovery test intentionally records a failed original session and requires a verified GTX-only restart in a second directory.

Individual programs are in `build\native\Release` after building and in `bin\0.6` in the preview. `pool_probe.exe` reports live topology and exercises both directions. `pool_pages.exe` tests the auxiliary store. `pool_client.exe` exercises the client interface. `.\bin\0.6\pool_render.exe bench runs\trial06 4 heavy` benchmarks with four slots. `check`, `present`, `interop` and `recovery` select correctness modes. Use `local` to skip RX creation for a single-device control. `bench` includes forced controls and an adaptive arm. It never attaches to an application.

## Preserved AccelPool 0.5

The existing launchers and recorded results below are separate from the 0.6 tools. From a Git checkout, run `.\build.cmd` once for the legacy executable. The 0.6 routing menu can run directly from the included `bin\0.6` folder.

**The GTX and Radeon share work inside AccelPool's native D3D12 test. Rust and Bodycam remain untested.** The application creates two devices. It does not register a Windows virtual GPU, redirect another process's command lists or add Radeon memory to a game's VRAM budget. The separate live display operates on completed frames and may reduce FPS.

[Native split and results](NATIVE.md) · [Live display and discovery](DISPLAY.md) · [Three-pass results](PIPELINE.md) · [Initial measurements](RESULTS.md) · [Upstream analysis](SOURCE.md) · [Development roadmap](ROADMAP.md)

## Start here

1. After building or extracting the original 0.5 package, double-click **AccelPool Menu.cmd** and type **S** then Enter for the native two-GPU test. Wait for PASS. Check the GTX-only and GTX + RX times in the console or the new runs folder.
2. Reopen the menu and use **L** to list running processes and flag those with app windows. **D** tests detection and switching. **T** checks pixels. These tests use local DirectX windows.
3. **Run AccelPool.cmd** starts Auto immediately. This follows the foreground window, including ordinary desktop apps, and displays a Radeon-filtered copy. It has no game list. It cannot split a game's rendering workload. Use **Ctrl+Alt+F10** to pause or resume and **Ctrl+Alt+F9** to exit. Nothing is installed at Windows startup.
4. The menu also offers **R/B** as manual Rust and Bodycam window selectors. Neither command starts the game. See [display limitations](DISPLAY.md).

## Benchmark menu

1. Press **1** for the quick comparison. **2** runs the full D3D12 suite and **3** measures 1,000 frames per route. Pressing Enter without a selection starts Auto.
2. Wait for **PASS**. Read the median column in milliseconds. Lower is faster. GTX is the single-card baseline, RX-each returns every filter result, RX-chain returns only the last result, and Adaptive chooses between GTX and RX-chain. Press Enter to close.
3. Open the new timestamped folder under **runs** for pipeline.txt and pipeline.csv. The launcher uses its own folder as the working directory. The executable alone uses the current working directory. Nothing stays running after exit.

For unattended comparisons use `quick` or `sustain` with a new directory, for example `.\bin\accelpool.exe quick runs\quick01` from an extracted package. The quick test checks correctness and gives a short timing sample. Use sustained runs to compare timing distributions.

## Build and run

1. Use Windows 11 x64 with Visual Studio 2022, the Desktop development with C++ workload, the Windows SDK and CMake. The build here used MSVC 19.44 and SDK 10.0.26100.0. No WDK or driver installation is required.
2. Open PowerShell in this directory. Build and run the logic tests.

   ```powershell
   .\build.cmd
   .\build\Release\pool_tests.exe
   ```

   CMake builds with C++20, /W4 and /WX. CTest must report zero failures. When the optional upstream source is present the suite runs two additional wire checks. The native application has no upstream runtime dependency.
3. Run the full hardware suite with an unused directory name. It allocates temporary GPU buffers and runs short offscreen workloads. Close other GPU workloads for comparable timings.

   ```powershell
   .\build\Release\accelpool.exe bench runs\session01
   .\Summarize.ps1 runs\session01
   ```

   Expect two hardware names, the three-pass comparison, copy and paging measurements, eight scheduling cases and PASS. A nonzero exit or missing PASS invalidates the run. The summary rejects incomplete sample sets. Output directories are never reused.
4. For just the frame cases use `frames` in place of `bench`. For a separate correctness pass use `validate` with a fresh directory. This enables the already installed D3D12 debug layer in this process and checks both info queues for warnings, errors and discarded messages. If the layer is unavailable validation stops. Keep debug timings separate.
5. To inspect an offline accel-virt command payload use `accelpool.exe inspect stream.bin`. Supply unwrapped command records, up to 16 MiB and 65,536 records. The inspector reads only. It decodes Dispatch12 dimensions and labels other commands opaque. It does not replay them or infer bindings.

## How the single-pass suite runs

- An offscreen 1024 × 576 R32_UINT full-screen triangle generates a procedural image. Two alternating seeds make stale results detectable. The compute input is a crop of the preceding image. The job either generates procedural noise or applies a 33 × 33 integer bilateral filter.
- The graph records last writers and outstanding readers by storage ID. It computes transitive read-after-write, write-after-read and write-after-write dependencies. Multiple readers can overlap. Unresolved passes serialize the graph. Each graph is bounded at 256 passes. The harness knows the storage IDs for its own shaders.
- The GTX path submits the draw and dispatch in order. The mixed path sends the old image through one shared heap, signals a cross-adapter fence and queues the new draw. The RX waits, copies in, runs the dispatch, copies out through a separate heap and signals the GTX. The GTX waits before copying back. One frame is in flight. Completion covers both queues through the return fence.
- D3D12 timestamp pairs measure individual lists on their own queues. A CPU monotonic clock times submission through GTX fence completion, including both directions and synchronization. The history crop, validation, shader compilation and allocation are outside the frame timer. Each iteration checks every returned word and every pixel of the next input crop against CPU calculations.
- Each kernel, shape and draw load gets its own cost history. Four warmups precede 24 balanced calibration frames. Two refresh probes interrupt 42 adaptive choices. Forced probes are marked separately. A full history holds the 12 latest observations per route. The scheduler stays local until both routes have four samples. It requires median savings above the greater of 15 microseconds and 5% of the local median. Once active the threshold drops to 40% of that margin. The remote p90 must stay within the full margin of the local p90. A low Radeon budget blocks offload. The benchmark itself requires both named GPUs and a working bridge.
- The cold-page experiment allocates a destination, transfers the whole buffer, waits for completion and releases the source. Restore uses a new GTX allocation. The test reads back and compares the data at both stops. The local budget query reserves 64 MiB of headroom. Windows retains control of physical residency.

## Files

| File | Responsibility |
|---|---|
| [live.cpp](live.cpp) | Window selection, capture, Radeon D3D11 filtering, presentation and local pixel checks |
| [live_queue.hpp](live_queue.hpp) | Three-slot queue and completion order |
| [split.hpp](split.hpp) | Three-slot lookahead, cross-adapter result transfer, composition and paired measurements |
| [scheduler.hpp](scheduler.hpp) | Pass dependencies, rolling timings and route policy |
| [gpu.hpp](gpu.hpp) | DXGI selection, queues, timestamps, fences, shared heaps and copies |
| [workloads.hpp](workloads.hpp) | HLSL, raster and compute pipelines, CPU reference |
| [frames.hpp](frames.hpp) | Frame execution, validation and profile logging |
| [pipeline.hpp](pipeline.hpp) | Chained filters, interleaved controls and timing distributions |
| [main.cpp](main.cpp) | CLI, directional transfers and page migration |
| [wire.hpp](wire.hpp) | Offline command decoder |
| [tests.cpp](tests.cpp) | Logic tests and optional upstream interoperability checks |
| [Summarize.ps1](Summarize.ps1) | CSV integrity checks and timing summaries |

The implementation uses Microsoft's [shared heap restrictions](https://learn.microsoft.com/en-us/windows/win32/direct3d12/shared-heaps), [queue synchronization](https://learn.microsoft.com/en-us/windows/win32/direct3d12/user-mode-heap-synchronization), [state promotion and decay](https://learn.microsoft.com/en-us/windows/win32/direct3d12/using-resource-barriers-to-synchronize-resource-states-in-direct3d-12) and [queue timestamp rules](https://learn.microsoft.com/en-us/windows/win32/direct3d12/timing).
