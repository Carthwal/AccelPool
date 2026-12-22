# Changelog

## 0.6 developer preview · 2026-12-22

- Added per-user sign-in launch for the background GPU router, a single watcher per session, scan status, and independent stop and disable controls.
- Added [background GPU routing](ROUTING.md), a separate command menu, per-process GPU monitoring, game and demand checks, new-process Direct3D verification and reversible per-user application preferences.

- Added a native C++20 submission library, an offline DDI callback fixture, a DXGI/KMT capability probe and an explicit GPU client example.
- Added versioned frame descriptions, bounded concurrent submission, per-slot command reuse, a Radeon compute queue, shared fences, a two-stage light pass and GTX composition.
- Added native D3D11-to-D3D12 interop on the GTX, windowed DXGI checks with frame pacing and full-frame integer validation.
- Added a bounded auxiliary page store, budget-aware placement, per-engine telemetry and GTX-only session reconstruction after detected removal.
- Added automated hardware validation and interleaved offscreen benchmark controls. The [driver review](DRIVER.md) records the unresolved transparent submission dependency. No game integration or installable display driver ships in this preview.

## 0.5 · preserved

The existing split test, copy and paging benchmarks, offline wire inspector, display path, automatic discovery, launchers and historical evidence remain available. The original packaged executable continues to run 0.5.
