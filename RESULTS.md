# AccelPool hardware results · 2026-12-22

## 0.6 developer preview

### Background GPU routing · Windows 11

- The [default-device probe](results/routing06/verify.log) confirmed GTX → RX → GTX → restored GTX in four fresh processes. D3D11 and D3D12 both used default device creation, with no explicit adapter argument. All three CTest targets passed, including the [classification checks](results/routing06/policy.log).
- The 12-second automatic scan grouped 248 session processes into 90 groups. It added five per-user RX preferences including Kushview Element. The five pre-existing Windows entries were preserved. Element's manual assignment and rollback had already been verified before automatic selection. Local app lists are excluded from the published results.
- The ten-second observation after writing preferences still covered the original open Element PID 19256. Element showed 35.1 MiB GTX, 4.0 MiB RX, 6.60% machine CPU and no measurable GPU engine activity. Desktop Window Manager showed GTX activity.
- The per-user startup shortcut launched a single windowless watcher and the first automatic scan completed. A duplicate start was rejected. Disabling and re-enabling the shortcut retained the five preferences. The shortcut was tested within the current session without rebooting or signing out.
- After the user restarted Element, PID 17300 retained the RX preference and showed 25.0 MiB GTX and 25.7 MiB RX. A separate [per-engine sample](results/routing06/element-restart.csv) reports the nonzero Windows GPU Engine utilization counters over ten one-second samples. The RX copy engine averaged 6.36%, RX 3D 0.38% and GTX 3D 1.49%. The earlier session was idle, so these observations cannot establish reduced GTX load, the source or direction of copies, audio performance or a speedup.

### Cooperative rendering

**No game measurements.** In the final offscreen test, moving lighting to the Radeon increased heavy-workload throughput 1.54–1.93% across three runs. The standard workload lost 0.50–2.60%. The adaptive arm stayed on the GTX for all 2,304 measured decisions. The positive differences were below the scheduler's 5% entry threshold. Heavy run 2 also had a worse mixed 1% low. These results support keeping the local default.

### Matched synthetic controls

Windows 11 x64 build 26200, Ryzen 7 3800X, GTX 1660 SUPER 32.0.16.1062 and RX 580 2048SP 31.0.12027.9001. [Probe](results/preview06/probe.log) · [Release build](results/preview06/build-public.log) · [reproduction](README.md). The GTX-only control submits all rendering to the GTX with the worker allocated and idle. `local` separately tested operation without creating the Radeon.

Each run rotates GTX, mixed and adaptive block order, excludes block zero per route and measures 12 × 32 frames per route at depth four. All three routes use the same sequence of 1024 × 576 draws, 128 × 128 light fields, composition and readback. Standard uses 1,024 scene iterations and 512 lights; heavy uses 2,048 and 1,024. No window, debug layer, capture, generated frames or external presentation enters timing. Throughput = frames / sum of block wall seconds, including submission, queue startup/drain, synchronization and the GPU readback copies. After timing, a CPU reference checks all 589,824 packed pixels per frame. All 6,912 measured frames passed, plus warmups. No input events or scanout were measured.

| Run | GTX frames/s | Mixed frames/s | Change | Faster mixed blocks | Adaptive frames/s | 1% low GTX / mixed | p95 ms GTX / mixed | p99 ms GTX / mixed |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| [Standard 1](results/preview06/standard-1/summary.txt) | 537.58 | 523.58 | −2.60% | 1/12 | 531.63 | 359 / 357 | 2.336 / 2.445 | 2.684 / 2.790 |
| [Standard 2](results/preview06/standard-2/summary.txt) | 528.44 | 518.43 | −1.89% | 0/12 | 527.20 | 372 / 340 | 2.434 / 2.469 | 2.577 / 2.827 |
| [Standard 3](results/preview06/standard-3/summary.txt) | 506.75 | 504.20 | −0.50% | 4/12 | 513.65 | 241 / 344 | 2.474 / 2.630 | 2.661 / 2.829 |
| [Heavy 1](results/preview06/heavy-1/summary.txt) | 306.01 | 311.03 | +1.64% | 10/12 | 303.36 | 228 / 225 | 4.051 / 4.046 | 4.339 / 4.310 |
| [Heavy 2](results/preview06/heavy-2/summary.txt) | 302.01 | 307.83 | +1.93% | 10/12 | 303.36 | 224 / 185 | 4.074 / 4.047 | 4.385 / 4.340 |
| [Heavy 3](results/preview06/heavy-3/summary.txt) | 301.09 | 305.74 | +1.54% | 10/12 | 301.13 | 213 / 224 | 4.163 / 4.122 | 4.577 / 4.370 |

Intervals are successive GTX output-copy end timestamps; the first uses draw start through output end. Percentiles use nearest rank. The 1% low is the reciprocal of the mean of the four slowest intervals per route, so a single stall can move it substantially. GPU intervals and wall throughput have different boundaries. Each linked directory also contains `frames.csv` and `blocks.csv` including warmups, placement reasons, paces, load and budgets. Clock frequencies and background load were uncontrolled.

| Mixed controls, range of three run means | Standard | Heavy |
|---|---:|---:|
| RX busiest engine, PDH, including other clients | 59.1–59.8% | 51.6–53.5% |
| RX lighting + resolve | 335–350 µs | 750–789 µs |
| RX send + GTX receive, 64 KiB | 24.4–26.6 µs | 25.7–26.1 µs |
| GTX end of scene to start of receive | 111–115 µs | 27–38 µs |

The join gap includes queue overhead and stalls. The longer GTX draw left a smaller gap on the heavy workload. These timing pairs measure commands, not PCIe link throughput. The separate probe includes submission and fence completion; its single transfers are functional checks. Input latency remains unknown.

An earlier [development series](results/native06/) before the client output changes measured −2.93% to −1.75% standard and +2.22% to +3.37% heavy. Its results are retained separately. A [windowed debug run](results/native06/present/frames.csv) had a 2,006 ms frame, with 2,003 ms between draw end and receive start. A repeat also stalled. After adding a DXGI frame-latency event and limiting the presentation queue to two, four [paced checks](results/paced06/) had maxima of 8.77, 9.40, 8.95 and 9.54 ms across 72 frames each. The root cause was not isolated. The validation script now rejects windowed intervals of 500 ms or more. Debug timing is excluded from the table.

### Correctness and recovery

- [Offline callback and concurrent submission checks](results/preview06/contracts.log), [custom GPU client](results/preview06/client.log), [D3D12 depth 2](results/preview06/check.log), [D3D11 interop depth 3](results/preview06/interop.log), [DXGI presentation depth 4](results/preview06/present.log) and [GTX-only](results/preview06/local.log) passed. The graphics checks reported no debug-layer warnings. The oracle compares the pre-presentation buffer; it cannot validate displayed colors or input response.
- [Page tests](results/preview06/pages.log) verified data, dirty generations, cancellation, four in-flight transfers, clean eviction and LRU selection under an artificially high requested reserve. Four 64 KiB evictions took 22.04 ms and four prefetches 16.87 ms in a single debug run including allocations. The store has no demonstrated speed advantage or game integration.
- [Application-local removal](results/preview06/recovery.log) deliberately produced `DXGI_ERROR_DEVICE_REMOVED` on the drained RX device. The [GTX retry](results/preview06/recovery-recovered/summary.txt) passed. Physical driver failure, OS reset and lost in-flight resources were not tested.
- The preserved [0.5 automatic switching](results/preview06/legacy-auto06/auto.txt) and [split regression](results/preview06/regression06/split.txt) passed on local fixtures. Neither test redirects a game's rendering commands.

## Historical hardware results · 2026-12-22

**Mixed execution and data integrity passed. A repeatable speedup remains unproven.** The first release run selected the Radeon for 84 of 336 adaptive frames. The second selected it for zero. Both runs used the same scheduling policy. On each run 120 additional frames intentionally exercised the Radeon during warmup, calibration and refresh.

Windows 11 Pro build 26200, Ryzen 7 3800X, ROG STRIX B450-F GAMING. The drivers reported the following devices. Memory figures are DXGI observations at startup, in MiB.

| Adapter | Driver | Dedicated | Local budget | Direct queue clock |
|---|---|---:|---:|---:|
| NVIDIA GeForce GTX 1660 SUPER | 32.0.16.1062 | 5966 | 5198 | 1 GHz |
| AMD Radeon RX 580 2048SP | 31.0.12027.9001 | 8170 | 7402 | 25 MHz |

## Transfer cost

Median end-to-end microseconds. Parentheses show the repeat run's p95. Each direction and size had three excluded warmups and 21 measured transfers. Source and destination were device-specific default buffers. The two GPU copies used a cross-adapter system-memory heap and a shared fence. Timings include host submission through destination completion. Uploading the varying test pattern and checking every word on the CPU were outside the timer.

| Payload | GTX to RX first | GTX to RX repeat (p95) | RX to GTX first | RX to GTX repeat (p95) |
|---|---:|---:|---:|---:|
| 64 KiB | 371 | 352 (468) | 365 | 377 (1066) |
| 256 KiB | 398 | 360 (838) | 351 | 591 (2031) |
| 1 MiB | 995 | 2053 (2362) | 2368 | 2015 (3373) |
| 4 MiB | 7735 | 6902 (7795) | 7112 | 6916 (8437) |
| 1920 × 1080 × 4 bytes | 14683 | 14730 (15696) | 6513 | 6933 (9891) |
| 16 MiB | 19687 | 20939 (24368) | 9410 | 12429 (17399) |

The two repeat medians for a 1080p payload sum to 21.66 ms. This is an estimate from separate directions. It excludes shader time and is already above a 16.67 ms frame interval. Full-image synchronous round trips are a poor first target. These measurements establish no direct PCIe peer path.

## Adaptive scheduling

Each cell under a run shows the GTX-only and mixed **median wall times in milliseconds** during calibration, 12 frames per route. Both include the same GTX raster workload. Only the final column counts automatic RX selections, out of 42 eligible frames per row per run. Four warmups and two refresh probes per row are excluded here. Draw load is the number of integer mixing iterations per pixel.

| Job and crop | Draw load | First GTX / mixed | Repeat GTX / mixed | RX selections first / repeat |
|---|---:|---:|---:|---:|
| Noise 128 × 128 | 8 | 1.796 / 6.529 | 1.768 / 6.542 | 0 / 0 |
| Noise 128 × 128 | 640 | 2.530 / 5.912 | 2.222 / 5.801 | 0 / 0 |
| Noise 128 × 128 | 4096 | 9.406 / 8.848 | 5.903 / 5.880 | 42 / 0 |
| Noise 256 × 256 | 4096 | 9.019 / 11.917 | 8.999 / 14.480 | 0 / 0 |
| Bilateral 256 × 144 | 8 | 0.300 / 1.553 | 0.307 / 1.510 | 0 / 0 |
| Bilateral 256 × 144 | 640 | 1.106 / 3.123 | 1.031 / 2.017 | 0 / 0 |
| Bilateral 256 × 144 | 4096 | 8.040 / 7.021 | 8.137 / 7.895 | 42 / 0 |
| Bilateral 448 × 192 | 4096 | 10.078 / 9.912 | 8.306 / 7.976 | 0 / 0 |

The two heavy-draw cases that passed the first run's threshold showed only 0.4% and 3.0% median savings in repeat calibration. Changes in draw time and queue delay are visible in the raw profiles. No clock controls were applied. The adaptive samples occur after calibration and lack a simultaneous GTX-only control. Comparing those two phases as a speedup would be misleading.

## Buffer migration

Median milliseconds across ten evictions and ten restores per size per run. These times include new allocation, command setup, copies, completion and source release. Verification is separate. Each eviction releases the GTX buffer before checking the Radeon copy. Restoration allocates fresh GTX storage, then verifies all original words.

| Page | First evict / restore | Repeat evict / restore |
|---|---:|---:|
| 1 MiB | 9.483 / 7.951 | 8.397 / 7.131 |
| 8 MiB | 26.794 / 23.587 | 19.403 / 18.439 |

The Radeon default heap held the logical backing allocation. No physical residency guarantee, automatic memory-pressure handling, OS page faults or unified VRAM capacity were tested. An 8 MiB restore alone exceeded a 60 Hz interval in both runs.

## Checks and evidence

- The [Release build and tests](results/build-public.log) passed 46 checks with the upstream writer present. The standalone test build omits the two upstream comparisons.
- All three suites passed. Each verified 252 timed transfers, 20 page round trips and 576 paired draw and compute iterations. The [debug-layer run](results/validation.log) recorded zero warnings or errors on both devices. Debug timings are excluded from the performance tables.
- [First release](results/release-summary.json), [repeat release](results/repeat-summary.json) and [debug validation](results/validation-summary.json) contain timing distributions. The matching folders under results contain transfer.csv, paging.csv and frames.csv with every measured sample. For p95 the summary uses nearest rank. For even counts it averages the two middle samples for the median.
- The first release and validation console logs used the lower middle observation for ten-sample paging medians. This display discrepancy was fixed before the repeat. The tables and JSON above use the corrected calculation from the raw CSVs. The scheduler already used midpoint medians on all three runs.
- Rust and Bodycam were never launched or instrumented. No claims about game support, frame rate, latency, anti-cheat compatibility or native D3D11 operation follow from this test.
