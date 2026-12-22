# AccelPool development roadmap

Updated 2026-12-22. The long-term target is a virtual adapter serving unmodified DirectX applications on a Windows 11 host. The 0.6 preview has an explicit submission path for cooperating renderers. The transparent integration path is unresolved.

## 0.6 gates

| Area | Current evidence | Next gate |
|---|---|---|
| Background app placement | [Windows preferences](ROUTING.md) selected the intended adapters in new D3D11 and D3D12 processes. Element showed RX copy and 3D activity alongside GTX 3D after relaunch. | Compare identical active editor workloads with the GTX default and RX preference. Check copy overhead, GTX usage and audio stability. DWM stays outside the router. |
| Submission | Typed offline callback subset, bounded snapshots and an owned renderer. [Architecture](ARCHITECTURE.md) | Broader commands need validated shader access, descriptor changes, alias generations and indirect/deferred ordering. Decline unknown work. |
| Execution | Independent D3D12 queues, 2–4 outstanding jobs, 64 KiB per mixed frame, GTX composition, native D3D11 texture handoff | Validate varied input readiness and predict deadlines before queuing a cross-adapter wait. Measure sustained windowed latency separately. |
| Placement | Budget, queue, PDH, copy, stall, throughput and tail checks. [Matched controls](RESULTS.md) | Hold thresholds fixed on new workloads. Require repeated improvements including the adaptive arm and stable tails before enabling a default offload. |
| Auxiliary storage | Four in-flight transfers, 16 versioned pages, clean/dirty eviction, restore and cancellation in an isolated test | Compare against system memory, test true pressure and recovery of authoritative data, then evaluate integration with cold client allocations. |
| Transparent device | [WDDM findings](DRIVER.md): these two single-node devices offer explicit sharing. No documented third-party pre-execution feed was found. | Obtain a supported backend or vendor interface for a separately selected render adapter. Prove enumeration, complete UMD semantics, kernel/device ownership, isolation, signing and reset handling on a dedicated target before seeking installation approval. |
| Games | Blocked by the previous gate and separate launch authorization | [Validation protocol](COMPATIBILITY.md). Require repeatable native rendering gains with correct images and input latency. |

## Historical 0.5 status

| Stage | State | Evidence or exit criterion |
|---|---|---|
| 1. Upstream boundary | Complete for initial analysis | [Source review](SOURCE.md), bounded offline Dispatch12 inspector, optional interoperability check with upstream WireWriter |
| 2. Transfer and profiling | Measured | Both directions, six sizes, per-queue GPU timestamps, CPU completion latency and byte validation on the target hardware |
| 3. Dependency model | Working for declared passes | Storage hazards, transitive ordering, unknown-pass serialization, synthetic render and history graph |
| 4. Adaptive placement | Working in harness | Both GPU paths verified with independent CPU references. [Repeatability](RESULTS.md) remains open |
| 5. Radeon backing | Single-page proof | Whole-buffer eviction and restoration verified at 1 and 8 MiB. No OS paging |
| 6. Stable performance | In progress | [Interleaved controls](PIPELINE.md), memory budgets, median, p95 and p99 now recorded for 1,000 samples per route. Add load telemetry, thermal stabilization and repeat trials on additional workloads. Require a repeatable win over GTX before adopting a default offload |
| 7. Reduce transfer demand | Three-pass chain verified | Keeping both intermediates on the RX reduces six crossings to two. [0.5 tested a 64 KiB return with three slots](NATIVE.md). Test input-dependent jobs, variable readiness and late-result handling before selecting lookahead automatically |
| 8. Broader command model | Planned | Replay self-authored D3D12 workloads offline. Resolve descriptors at execution, subresource versions, placed-resource aliases, UAV barriers, indirect operations, fences and object lifetimes. Reject ambiguous placement. Compare replay output and ordering with a single-device run. Model D3D11 separately |
| 9. Residency manager | Planned | Add a bounded store, per-page generations and dirty tracking, budget notifications, asynchronous prefetch, cancellation and recovery under allocation failure. Measure fault stalls against system-memory staging before enabling any policy |
| 10. Transparent adapter | Unresolved | Identify a supported Windows submission boundary, prove an end-to-end path with an owned sample and verify recovery, presentation and multi-process isolation. Upstream's Linux host executor would need a distinct backend. A standalone process cannot redirect existing game command lists |
| 11. Native game acceleration | Blocked on stage 10 | Test each target separately only after a supported integration exists. Record game and driver builds, selected API, render correctness, stability, frame-time distribution and repeatable GTX-only controls |
| 12. External post-processing | [Local DirectX test passed](DISPLAY.md) | Three GPU slots, event-driven completion and newest-ready presentation. Game-window compatibility, input behavior, real capture latency and native FPS impact are unverified. Test a borderless menu before drawing gameplay conclusions |
| 13. Automatic selection | [Local switch test passed](DISPLAY.md) | Process enumeration and foreground window discovery use no list or engine rules. Local fixtures checked release, pause and resume. Verify real borderless game focus, recreation and multi-monitor switching in a later game test |

### Original integration milestone

Establish where a Windows renderer could submit work to AccelPool before execution. A display-only driver cannot supply that interface. First demonstrate device creation, draw, compute, resource lifetime, presentation and recovery with an owned client. Keep other applications on their existing path until a supported submission mechanism exists. Gate any performance claim on repeated, matched render workloads with frame-time and latency measurements.

### Original compatibility register

| Target | Status |
|---|---|
| AccelPool D3D12 offscreen suite on GTX 1660 SUPER + RX 580 2048SP | Verified on the [recorded configuration](RESULTS.md) |
| [GTX primary draw and composition with asynchronous Radeon compute](NATIVE.md) | Verified for known inputs in AccelPool only. Small timing differences require further testing |
| Native Windows virtual adapter | Unimplemented |
| Unmodified D3D11 and D3D12 games | Unverified |
| Local GTX window to Radeon display | Verified on a generated SDR test pattern |
| Rust | External window selector implemented. Game untested |
| Bodycam | External window selector implemented. Game untested |

The live display reads only the selected window through Windows Graphics Capture. No game injection, proprietary driver modification, security changes, experimental driver installation or restart is included. Any later work requiring one of those actions needs separate permission.
