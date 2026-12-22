# Three-pass benchmark · 2026-12-22

**Keep the two intermediate results on the Radeon whenever all three passes are offloaded.** In two sustained tests, this reduced median wall time by about 35% compared with returning after each pass. The GTX alone still completed this workload about a millisecond faster than the grouped Radeon route. The adaptive median was near the GTX baseline. These synthetic measurements do not establish a game speedup.

## Measured times

Both trials used the [same Windows 11 configuration](RESULTS.md) and 1,000 timed frames per row. All values are milliseconds. Each pair shows first run / repeat.

| Route | Median | p95 | p99 |
|---|---:|---:|---:|
| GTX alone | 6.007 / 6.140 | 8.366 / 8.450 | 9.174 / 10.245 |
| RX-each | 10.775 / 10.989 | 13.698 / 14.042 | 14.620 / 15.864 |
| RX-chain | 6.965 / 7.092 | 8.452 / 8.636 | 9.773 / 10.230 |
| Adaptive | 6.005 / 6.009 | 8.407 / 8.454 | 9.293 / 9.314 |

The scheduler chose the RX chain on 35 and 38 of the 1,000 adaptive frames. Both runs verified every measured output, 8,000 frames combined. A separate [debug validation](results/chain-debug-public.log) passed the short comparison and the full original suite with zero D3D12 warnings or errors. The logic suite passed 55 checks with the upstream checkout.

## Method and limits

- Each block rotates four routes through a balanced order. The first 12 blocks train the scheduler and are excluded. The GTX renders a new 1024 × 576 procedural image at 4,096 mixing iterations per pixel. Three sequential bilateral filter passes operate on a 256 × 144 crop of the preceding frame.
- RX-each crosses adapters six times for 864 KiB total payload. RX-chain crosses twice for 288 KiB. Each crossing uses the shared system-memory bridge. These counts describe logical payload, excluding the separate GPU copies on either side of the bridge. The first path also waits for the GTX draw before returning its first intermediate, so the timing difference includes changes in overlap.
- Grouping requires a contiguous sequence with resolved reads and writes, a single input and output per pass, no outside intermediate readers and no dependency on the independent draw. The intermediate buffers stay private to the executing device. Windows controls physical residency.
- The GTX and RX-chain controls refresh both timing histories every block. The adaptive case uses their latest observations and never selects RX-each. This is a controlled comparison that includes periodic information about both alternatives. A production scheduler would have to budget for probes.
- Wall time includes submission, the draw, filter work, any bridge transfers and the completion wait. Separate GPU timestamps cover the draw and filters. The history snapshot, CPU reference and verification readbacks are outside the wall timer. All filter outputs and render crops are checked against CPU results at the end of each frame. No presentation, game process or clock controls are involved. The 12 warmup blocks do not establish thermal equilibrium.
- [First summary](results/chain-long-summary.json) and [repeat summary](results/chain-repeat-summary.json) include GPU durations. [First raw CSV](results/chain-long/pipeline.csv) and [repeat raw CSV](results/chain-repeat/pipeline.csv) include the route, crossings, memory budgets and verification for each sample.
