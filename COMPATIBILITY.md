# Compatibility · AccelPool 0.6 preview

| Path | Verified boundary |
|---|---|
| Windows 11 x64 build 26200, NVIDIA 32.0.16.1062, AMD 31.0.12027.9001 | Two physical DXGI adapters. Both created native D3D11 and D3D12 devices. [Topology](results/native06/probe.log). |
| D3D12, explicit client | Owned command recording, GTX raster, local or RX lighting, GTX composition, full-frame comparison and windowed DXGI smoke test. No arbitrary PSO or command-list translation. |
| D3D11, explicit client | Native GTX D3D11 immediate-context draw. Shared GTX texture and fence hand off to D3D12 for the remaining passes. Requires `ID3D11Device5` and `ID3D11DeviceContext4`. No general deferred-context or D3D11 game translation. |
| 0.5 application discovery | Process enumeration and foreground matching retained without an executable allowlist. Local automatic switching still passes. Discovery identifies windows; it does not obtain a render graph. |
| [Background router](ROUTING.md) | Tested default D3D11 and D3D12 device creation on both adapters. Ordinary desktop apps that honor Windows preferences can select the RX on relaunch. Existing choices, elevated processes, packaged apps and system processes are excluded. |
| Kushview Element 1.1.1 | Verified preference write, removal and automatic selection. [After relaunch](results/routing06/element-restart.csv), both GPUs showed 3D activity. The largest RX counter was copy activity. No audio engine change. |
| Missing worker or tight budget | Local route for known work. Physical RX removal during execution was not tested. The application-local recovery test exercises a drained device. No recovery of arbitrary client state. |
| Other hardware | The renderer still looks for the GTX 1660 SUPER and optionally the RX 580 by vendor and model. Other combinations, WARP, 32-bit clients, HDR, protected content, fullscreen transitions and multi-monitor timing were not validated. |
| Unmodified D3D11 and D3D12 applications | An application can honor a Windows preference or explicitly select its own device. No pre-execution command stream into AccelPool has been established. |
| Rust | Not launched, modified or measured. Renderer/API selection, anti-cheat compatibility, input latency and game FPS unknown. |
| Bodycam | Not launched, modified or measured. Renderer/API selection, anti-cheat compatibility, input latency and game FPS unknown. |

### Validation requirements for a future game test

First prove a supported pre-execution path, adapter selection and correctness in an owned application. Obtain separate authorization before launching either game. Record the executable build, API, driver versions, selected adapter, resolution, quality, scaling, frame caps, sync settings, scene or replay and background load. Disable generated frames for both controls. Use identical warmed inputs with alternating GTX-only and combined runs; confirm the offloaded result contributes to each counted render. Record native completion intervals, average FPS, slowest-one-percent mean interval and reciprocal, p50/p95/p99, invalid or dropped frames, engine utilization, transfer costs and stalls. Pair identical input events with observed responses using an independent latency measurement. Compare matching rendered frames and inspect visual errors. Report both wins and regressions. Capture, desktop presentation, duplication or sharpening rates alone cannot establish a native game result.
