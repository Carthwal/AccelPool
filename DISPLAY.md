# External Radeon display · 0.5

The live path accepts already-rendered frames from a running window. The RX 580 scales and sharpens the captured image in a separate Direct3D 11 process. The [native split test](NATIVE.md) is a separate application workload. Neither mode can take jobs from another application's render queue.

## Automatic operation

1. **AccelPool Menu.cmd** then **L** takes a process snapshot. Each row shows a PID, a window marker and the executable name. A marker means at least one eligible top-level window exists. It does not prove Windows will supply frames.
2. **Run AccelPool.cmd** or menu **A** starts Auto. While running, it can display any foreground app, including private desktop windows. The console prints executable names. Auto writes numerical session counts under runs, without saving the process list, window titles or pixels.
3. Switch to an app. The watcher refreshes on focus changes and about every 1.5 seconds. It waits 250 ms for stable focus and window bounds. The click-through output follows the window's bounds. Focus loss, minimization, closure, movement or pausing ends the current session. An unavailable capture is retried after five seconds.
4. Use **Ctrl+Alt+F10** to pause or resume and **Ctrl+Alt+F9** to exit. Exit if the output is black, delayed or misaligned. There is no startup entry or service.

### Discovery limits

- There is no allowlist, engine check or minimum game resolution. Old Apps.txt entries, including exclusions, have no effect. The manual R and B shortcuts do not affect Auto.
- Process enumeration includes background processes. Only one foreground window can be processed at a time. It must be visible, non-minimized, uncloaked and have a nonempty client area. AccelPool excludes its own windows, the desktop, taskbars, menus and tooltips. Enumeration stops with an error above 4,096 candidate windows.
- The capture and output limits are 8,192 pixels on either axis and 16,777,216 total pixels. Protected surfaces, exclusive fullscreen and other unsupported windows may fail or return black. There is no whole-monitor fallback.
- Direct options include `list`, `menu`, `auto` and `auto-test NEW_DIRECTORY`.

## Discovery tests · 2026-12-22

The 0.5 build passed 71 checks with the optional upstream checkout. A separate 400 × 220 Windows Forms program with no matching rule was flagged as a window in list mode. The snapshot contained 376 processes and 14 eligible windows. No capture was started by the list command.

The [switch test](results/any-app/auto.txt) used simulated foreground changes and two real local GTX windows. Four sessions presented 32 frames and checked source colors through switching, pause, resume and closure. The [display test](results/any-app/display.txt) checked 62 GPU outputs and recaptured 53 displayed frames. These tests used fixed output positions. Following an unrelated active app during normal desktop use remains unverified.

## Manual operation

1. Open **AccelPool Menu.cmd**. Type **T** and press Enter. Two small test windows should briefly show a moving color pattern. Wait for **PASS** and press Enter to close. If this fails, read the console error before trying a game.
2. Start the game normally. Use SDR and a borderless window on the monitor you want to play on. A window smaller than the monitor is enlarged to fit, which can shift the visual location of mouse targets. Borderless at monitor size keeps coordinates aligned. Exclusive fullscreen and HDR are unverified.
3. With the game open, open **AccelPool Menu.cmd** again. Type **R** for Rust or **B** for Bodycam and press Enter. Return focus to the game. The program selects the largest visible unowned window from RustClient.exe, Bodycam.exe or Bodycam-Win64-Shipping.exe according to your choice. A missing match ends the session. There is no desktop capture fallback.
4. The processed window appears on the game's monitor while the selected game has focus. It lets pointer events reach the underlying window. Windows may show its capture indicator. Press **Ctrl+Alt+F10** to toggle the display. If the image is black, the game loses focus or input feels delayed, use **Ctrl+Alt+F9** to exit. Capture restrictions are respected. Start a new session after changing monitors or recreating the game window.
5. The launcher writes counters and timings to runs under a timestamped folder. Only numerical metadata and the mode are saved in display.txt. No screenshots, audio or video are recorded.

The command line also accepts `display-test`, `rust` or `bodycam` followed by an unused results directory. The test needs no game. None of the three commands starts a game.

## Queue and latency

[Windows Graphics Capture](https://learn.microsoft.com/en-us/windows/win32/api/windows.graphics.capture.interop/nf-windows-graphics-capture-interop-igraphicscaptureiteminterop-createforwindow) supplies frames for a single HWND. The [free-threaded capture pool](https://learn.microsoft.com/en-us/uwp/api/windows.graphics.capture.direct3d11captureframepool) signals arrivals. AccelPool copies each accepted frame into an owned texture on the RX 580, filters it into a separate render target and signals a [D3D11 fence](https://learn.microsoft.com/en-us/windows/win32/api/d3d11_4/nf-d3d11_4-id3d11device5-createfence). The display thread wakes on capture, completion or user messages. It retires slots in order and presents the newest completed image. It can skip excess capture frames and discard superseded results. The live path has no CPU pixel readback.

Three is a capacity limit. Live mode presents as soon as an image is ready. It never waits for three frames to fill the queue. The local diagnostic holds the first presentation until all three slots have been exercised. Submit-to-present timings exclude game rendering, capture delivery and physical scanout. The diagnostic also performs CPU readbacks, so its timing does not measure gameplay latency.

## Historical 0.4 rule tests · 2026-12-22

The 0.4 build passed 76 logic checks with the optional upstream checkout. **D** exercised two real local GTX windows with simulated foreground changes to avoid taking desktop focus. The test isolates those two HWNDs and checks a source-specific color on each RX output. [Four sessions](results/auto/switch.txt) presented 32 frames through detection, a direct switch, pause, resume, a switch back and both windows disappearing. The [pixel test](results/auto/pixels.txt) also verified 62 GPU frames and 53 recaptured output frames.

The normal watcher [stayed idle](results/auto/idle.txt) with no matching windows and exited with zero presentations after programmatic pause, resume and stop messages. A separate local application was detected by executable name in list mode and disappeared after its exclusion rule was applied. Real game capture and physical hotkeys in a game remain unverified.

## Initial display test · 2026-12-22

The GTX 1660 SUPER rendered a 320 × 180 test window. The RX 580 2048SP captured it, scaled it to 640 × 360 and applied a bounded four-neighbor sharpening filter. The verifier compared every pixel to a CPU reference with a tolerance of three channel values in red and green. Blue carried a changing frame marker. A second capture checked AccelPool's own displayed output.

| Run | GPU frames checked | Presented | Output window checks | Peak slots | Exit |
|---|---:|---:|---:|---:|---|
| [1](results/display/run-1.txt) | 62 | 60 | 55 | 3 | Clean |
| [2](results/display/run-2.txt) | 62 | 60 | 56 | 3 | Clean |
| [3](results/display/run-3.txt) | 62 | 60 | 55 | 3 | Clean |

The initial dual-capture test hung during shutdown. The fix disconnects both capture sessions before destroying their windows. All three repeat runs above exited normally. Both missing-game checks returned an error without capturing another window. The logic suite passed 62 checks with the optional upstream source available.

**No game was started.** Rust and Bodycam window detection on an actual game, focus transitions, hotkeys during play, anti-cheat compatibility, performance and game image quality remain unverified.
