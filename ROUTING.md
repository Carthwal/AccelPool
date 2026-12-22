# Windows 11 background GPU routing

`pool_route.exe` configures the per-user Windows graphics preference for ordinary desktop executables. A program must create a new graphics device and honor Windows adapter selection for the preference to work. The best time to check is after a full normal exit and relaunch, including any tray helpers. AccelPool never shuts down a running program. Save any active audio project before closing the host.

## Start at sign-in

Open **Background GPU Routing.cmd** and choose **E** to enable the quiet watcher now and at future Windows sign-ins. This installs a copy of `pool_watch.exe` in `%LOCALAPPDATA%\AccelPool` and creates **AccelPool GPU Routing** in the current user's Startup folder. The shortcut runs the native Windows app directly. No elevation, driver, scheduled task or Windows service is required. The menu can close while the watcher runs. Re-enable after updating the packaged binary to refresh the installed copy.

- **L** reports whether the watcher has completed a scan and lists managed preferences. A second watcher in the same Windows session exits automatically.
- **T** stops the watcher for this session. **D** stops it and moves its shortcut out of Startup. Both retain existing GPU preferences. Use **U** after stopping to remove AccelPool's unchanged assignments.
- The watcher verifies both adapters at startup and when their identities change. It retries transient errors after 18 seconds and exits after four consecutive failures. If Windows Startup Apps has been used to disable the entry, enable it there again.

## Use

Open **Background GPU Routing.cmd** or run these commands from PowerShell in the AccelPool folder:

```powershell
$router = '.\bin\0.6\pool_route.exe'
& $router scan
& $router verify
& $router apply
& $router status
```

- `scan` samples for five seconds and prints groups with a desktop window or GPU counters. `inspect PID` limits the report to the group containing that live process ID. Run a new scan after a relaunch because Windows assigns new PIDs.
- `monitor` (**M**) samples managed applications and Desktop Window Manager for ten seconds without changing preferences. Exercise the app UI during the sample. It reports observed engine activity, not the requested adapter. Below 0.005% on both cards is inconclusive. For Element, compare the same editor activity before and after a normal relaunch. Engine counters include copies and do not isolate plugin rendering.
- `apply` takes one 12-second sample, then writes eligible next-launch choices. `watch` runs the same policy in the console with 18-second pauses until Ctrl+C. It remembers demanding apps for the life of the watcher. `stop` stops either version. Settings persist across exits. Stop the watcher before undoing settings.
- `rx PID` and `gtx PID` set one supported executable manually, including a foreground app. These commands respect existing preferences. Use `undo PID` before switching a managed route. Existing Windows choices can be changed in Settings → System → Display → Graphics.
- `undo PID` removes one matching AccelPool preference. `undo` restores all matching paths, including closed apps. `status` lists this user's managed filenames. The router skips conflicts when a setting has changed outside AccelPool. A new preference never overwrites an existing value, including unrelated HDR settings on the same path.

## What gets routed

The tool enumerates the current session using Windows Terminal Services APIs, groups processes by full image path and samples GPU Engine and GPU Process Memory counters by PID and DXGI adapter LUID. The PID column is a representative process, N is the group size. MiB columns show summed peak dedicated allocations. Each GPU percentage sums per-process mean busiest-engine percentages; it can exceed 100% across processes. CPU is the process group's average fraction of total logical processor time. Zero activity can mean the app was idle. Protected process CPU times may be unavailable. Memory allocations alone do not establish which GPU rendered a frame.

Automatic routing requires a stable current-user desktop app, an observed window, at least 4 MiB of dedicated GTX allocation and less RX allocation than GTX allocation. A foreground app is skipped. Fullscreen windows, Windows GameConfigStore matches, Steam common and XboxGames paths, active compute or video encoding, 512 MiB or more combined allocation, at least 15% summed peak GPU activity, or at least 12.5% machine CPU use protect an app from automatic RX selection. Automatic RX preferences are removed when a later automatic scan recognizes demanding work. This returns the app to the verified GTX default for its next launch. Manual preferences persist. These thresholds are heuristics; an idle windowed game may not be recognized.

Windows components, packaged apps, elevated or inaccessible processes, other users, temporary installs and NVIDIA software paths are excluded from automatic changes. A desktop window is required for automatic selection, so standalone services and unseen helpers are not automatically assigned. Shared executables get one setting for every instance. User preferences, explicit application adapter choices, CUDA, Vulkan, OpenGL and plugin-specific graphics paths can affect where actual work runs.

The active monitor is connected to the GTX. The Desktop Window Manager, scanout and protected Windows services are outside this routing mechanism. The router cannot migrate existing GPU contexts, move audio DSP or other CPU work onto a GPU, pool VRAM, or accelerate a game directly. Cross-adapter presentation can add cost. Use the measurements and rollback if a route makes a workload worse.

## Verification and recovery

Windows provides [per-app graphics settings](https://devblogs.microsoft.com/directx/navigating-the-redesigned-graphics-settings-page/). The exact registry serialization is an implementation detail, not a stable Microsoft programming contract. Both cards are discrete, so the router avoids inferring adapter identity from [power preference order](https://learn.microsoft.com/en-us/windows/win32/api/dxgi1_6/nf-dxgi1_6-idxgifactory6-enumadapterbygpupreference). It constructs an exact hardware identifier from the local DXGI vendor, device and subsystem IDs.

Before applying preferences, the router runs fresh copies of **itself** with `D3D11CreateDevice` and `D3D12CreateDevice` using null adapter arguments. It requires the GTX as default, the Radeon under its temporary RX preference, the GTX under its GTX preference, and the GTX after cleanup. A different topology or a failed probe prevents application assignments. These tests establish default-device selection in the probe only.

Windows preferences are `REG_SZ` values named by absolute executable path under `HKCU\Software\Microsoft\DirectX\UserGpuPreferences`. The rollback journal is `HKCU\Software\AccelPool\Routes`. It holds the setting AccelPool added and whether it was automatic. Only previously absent values are eligible. After a forced interruption, use `status` and `undo` to clean up outstanding records. No boot settings, game files, vendor driver settings or audio devices are changed.
