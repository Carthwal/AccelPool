# AccelPool 0.6 · developer preview

The separate [background router](ROUTING.md) acts before application device creation. It observes session processes, window state and GPU counters, checks the default DirectX device in fresh child processes and assigns a Windows adapter preference by executable path. This works independently of the renderer below. It cannot move an existing context.

The implemented boundary is an **opt-in C++20 renderer**. An owned client submits a bounded description before GPU work exists. The renderer can put independent work on either installed adapter. The current command vocabulary covers one lighting workload. See [driver feasibility](DRIVER.md) for the missing boundary between an unmodified DirectX application and this renderer.

```text
owned client → record12 → validated snapshot → four-entry inbox → scheduler
                                                             │
GTX direct queue    raster → scene ───────────────────────────┬→ composite → readback / DXGI
                                                            │
RX compute queue    lights → resolve → 64 KiB shared buffer ──┘
                                       signal → wait → GTX copy
```

### Submission and ownership

`pool_submission` is a static library. `native/recording.cpp` drives typed DDI callbacks from an offline fixture, using private handles and four synthetic address ranges. The client supplies constants and a known binding layout. The callback implementation records pipeline, root views, draw and dispatch arguments, closes the list and commits one snapshot on execute. Neither these handles nor these addresses ever cross into a vendor driver. D3D11 immediate dispatch is tested independently. The real D3D11 draw uses the public device context API.

`record12(inbox, frame)` returns `ok`, `invalid`, `stale` or `full`. Successful submission copies all data. Producers share a short mutex and can retry a full inbox; they never wait on a GPU. One owner thread consumes FIFO, records lists and updates policy. The hardware executor, page manager and policy are single-owner components. The application owns the devices longer than all users of their queues.

### Cooperating renderer interface

The `accelpool_native` CMake target exposes `renderer.hpp`. [The client example](native/client.cpp) supplies its own GTX command recorder, light table and GPU outputs directly via `Inbox::submit`. This application interface does not require the offline callback fixture.

1. Construct a renderer on the GTX direct queue with 2–4 slots, a nonzero generation and exactly 1,024 packed `UINT` light entries. The low seven bits of bytes 0 and 1 are x and y. Bits 16–24 add to the squared radius (base 64); bits 25–31 add to intensity (base 1). `lightCount` selects the active prefix. The renderer snapshots the table. Attach an RX compute worker only when available. Create an inbox for the same generation.
2. Submit frame constants and the fixed resource layout. Leave independence false if work must stay ordered after the scene. The only movable work is the known lighting pair. The application retains its ordinary rendering path for rejected submissions.
3. The owner pops accepted jobs, retires the oldest when full, and calls `issue` with a route, a distinct GTX output and optionally a client recording callback. The callback runs synchronously before submission. Record into the supplied open GTX list, filling the supplied COMMON buffer with 589,824 unsigned intensity values in [0,255]. Keep referenced resources alive through retirement. Do not close or execute the list. The test uses a GPU copy from a client-owned scene. The built-in path uses rasterization. Callback mode and the D3D11 fixture are mutually exclusive.
4. Supply a separate committed 2,359,296-byte GTX DEFAULT buffer in COMMON or a READBACK buffer in COPY_DEST per pending output. Never alias live resources. The renderer retains the output until `retire`. The returned completion means the packed RGBA8 buffer is ready. A DEFAULT output stays on the GTX and returns to COMMON. The client is responsible for synchronizing further use with reuse. The queue owner must drain on exit and discard the entire renderer after a submission exception.

The 1024 × 576 scene, immutable 4 KiB light table, 128 × 128 energy field and resolved map have distinct identities. A submission selects 1–1024 lights, 1–4096 scene iterations, sequence, version and independence. The draw writes the scene. Energy reads the table. Resolve depends on energy. Composition reads the map and updates the scene in place. The graph checks the two-stage chain, external readers, hazards and both join dependencies. A known job marked dependent stays on the GTX. Invalid dimensions, unknown bindings and stale versions are rejected before submission. Only the submitting application could implement a fallback for an arbitrary unknown program.

### Execution

* The GTX draws a full-screen triangle into R32_UINT. The independent light pass accumulates integer radial contributions from animated centers. A second dispatch resolves accumulated energy to brightness after a UAV-to-SRV transition. The GTX combines brightness and scene into packed RGBA8. The GTX-only control uses the same kernels, inputs and output.
* The Radeon owns a compute queue, a copy of the static table and private per-slot scratch. One 65,536-byte light map crosses per offloaded frame via a cross-adapter heap. The GTX submits the draw before queuing a wait on the RX fence. Each slot has its own link and monotonic timeline. Timestamps from distinct GPU clocks are never subtracted.
* Two to four submissions may be outstanding. Each uses its own allocators, queries, output and temporary storage. The producer supplies future constants explicitly. The GPU queues advance independently. The owner waits on the oldest GTX completion only at slot reuse or drain. That fence follows the RX join, GTX composition and output copy. A CPU oracle checks every output pixel after the timed block. Buffer promotion and decay apply across separate `ExecuteCommandLists` calls. Command allocators are reset only after retirement.
* `interop` creates an additional native D3D11 GTX device, opens the GTX texture with an NT handle, and alternates ownership with D3D12 via odd/even fence values. The texture is shared with simultaneous-access capability; actual use is ordered. D3D12 returns the texture in COMMON. `present` and `interop` copy packed pixels into a GTX flip-discard swap chain. In interop the D3D12 draw timestamp covers the history copy, excluding D3D11 raster time.
* The windowed checks use a [DXGI frame latency event](https://learn.microsoft.com/en-us/windows/win32/api/dxgi1_3/nf-dxgi1_3-idxgiswapchain2-getframelatencywaitableobject) before every frame, with maximum latency two. This caps the presentation backlog separately from the resource slots. Offscreen timing does not wait on DXGI.
* A missing or unusable worker at attachment leaves local rendering active. Failed devices invalidate the session. A detected removal triggers one fresh GTX-only run in a separate directory, preserving the failed run. The `recovery` test calls `ID3D12Device5::RemoveDevice` only on this process's drained Radeon device. It does not simulate a hardware hang, hot unplug or interrupted page transfer. A fence timeout fails closed; failure to drain a still-live queue ends the tool process to avoid early resource release.

### Placement and measurements

Only the benchmark forces GTX and RX controls. A policy instance covers one workload configuration. It records up to 12 homogeneous block times per route, block p95 intervals, and recent observations of worker, copy and join costs. Adaptive placement requires four samples per route, valid dependencies, budget headroom on both cards, fewer than `depth − 1` unpublished results and a previous RX engine reading below 97% when available. A saturated bridge or large p90 join gap vetoes offload. The mixed median must beat local by more than 5% or 15 µs, whichever is larger; once enabled it retains 40% of that margin. Tail checks compare p90 block costs and median block p95 intervals. No mixed-route advantage is assumed at startup.

PDH sums processes per GPU engine by adapter LUID and reports the busiest engine per adapter. A missing reading is −1. This includes other processes and is sampled over short blocks. DXGI local usage and budgets are process-specific. Queue timestamps measure list duration, including any descheduling. `gtx_join_gap_us` includes synchronization, query resolution and queue gaps. Copy times are a transfer cost proxy; no PCIe bus counters or direct peer bandwidth are inferred. `host_retire_us` includes the host's completion check and any wait. See [results](RESULTS.md) for test boundaries.

### Auxiliary storage

`PageStore` manages 16 logical 64 KiB pages, at most four migrations in flight. An explicit whole-page write publishes a new generation after upload. A generation differing from the Radeon backing version is dirty. Dirty eviction holds both allocations through the destination fence, then releases the GTX allocation. Prefetch reverses the transfer and retains the clean RX copy. Clean eviction skips transfer. Cancellation suppresses publication after GPU completion; it never frees in-flight buffers early. Busy pages reject competing writes. The owner polls `retire`, or waits on demand.

`trim` checks DXGI budgets and a 64 MiB cushion. It releases redundant backing under RX pressure or chooses the least recently used available GTX page for eviction under GTX pressure. The test raises the requested reserve to exercise the pressure branch without exhausting memory. This separate store uses its own finite allocations, copies and fences. The renderer does not automatically page its hot resources. There is no OS page-fault handler, foreign VRAM access, physical residency guarantee, unified address space or pooled VRAM figure.
