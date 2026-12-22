# accel-virt source review

Reviewed on 2026-12-22 at [4212e2ed6c53c5b65e33e6a6356fc3364ebbbe25](https://github.com/acceleration3/accel-virt/tree/4212e2ed6c53c5b65e33e6a6356fc3364ebbbe25). The checkout is under .upstream and is excluded from the source package. The upstream license is Apache-2.0.

## Where the two architectures diverge

[Upstream architecture](https://github.com/acceleration3/accel-virt/blob/4212e2ed6c53c5b65e33e6a6356fc3364ebbbe25/README.md#how-it-works) puts guest Windows user-mode drivers and a WDDM miniport in front of QEMU/KVM. A Linux executor consumes the protocol and runs Direct3D through DXVK or vkd3d-proton. Native Windows games on the physical GTX have no such submission path to AccelPool. A second D3D12 device created by a standalone process can schedule only work made available to it.

| Upstream code | Finding and consequence |
|---|---|
| [CommandHeader](https://github.com/acceleration3/accel-virt/blob/4212e2ed6c53c5b65e33e6a6356fc3364ebbbe25/src/proto/submission/command_header.cpp#L48) and [CommandStream](https://github.com/acceleration3/accel-virt/blob/4212e2ed6c53c5b65e33e6a6356fc3364ebbbe25/src/proto/submission/command_stream.cpp#L14) | An 8-byte header carries an ID and a 24-bit total size with high-byte flags. Reject malformed lengths and unsupported flag bits before reading a payload. AccelPool consumes the inner stream only. Transport pieces, ring slots and batch headers are outside this parser. |
| [Generated client](https://github.com/acceleration3/accel-virt/blob/4212e2ed6c53c5b65e33e6a6356fc3364ebbbe25/src/proto/generated/d3d12/d3d12_dispatch_client.cpp#L846) and [decoder](https://github.com/acceleration3/accel-virt/blob/4212e2ed6c53c5b65e33e6a6356fc3364ebbbe25/src/proto/generated/d3d12/d3d12_dispatch_server.cpp#L1342) | Dispatch12 carries a list ID and three group counts. Shader access, aliasing, descriptors and lifetime information are absent. The inspector keeps bindings unknown. Logic tests use the actual upstream WireWriter and command ID when present. |
| [D3D12 recording](https://github.com/acceleration3/accel-virt/blob/4212e2ed6c53c5b65e33e6a6356fc3364ebbbe25/src/executor/d3d/d3d12_session_recording.cpp#L399) and [D3D11 dispatch](https://github.com/acceleration3/accel-virt/blob/4212e2ed6c53c5b65e33e6a6356fc3364ebbbe25/src/executor/d3d/d3d_backend.cpp#L1896) | Both depend on previously bound state. A future backend must reconstruct state at submission and prove every read and write. D3D11 immediate-context state needs a distinct decoder. |
| [ExecuteCommandLists12](https://github.com/acceleration3/accel-virt/blob/4212e2ed6c53c5b65e33e6a6356fc3364ebbbe25/src/executor/d3d/d3d12_session.cpp#L1451) and [queue progress](https://github.com/acceleration3/accel-virt/blob/4212e2ed6c53c5b65e33e6a6356fc3364ebbbe25/src/executor/d3d/d3d12_queue_progress.cpp#L27) | Upstream validates list types and allocator state, holds resources through submission and tracks completion with fences. AccelPool pre-records single-purpose lists and keeps each allocation alive through queue completion. |
| [PagingRequest](https://github.com/acceleration3/accel-virt/blob/4212e2ed6c53c5b65e33e6a6356fc3364ebbbe25/src/miniport/memory/paging_request.cpp#L36) | Guest aperture mappings, virtual transfers and page table operations belong to the miniport. AccelPool's page test owns both D3D12 buffers and can release its own GTX allocation. It cannot remap an arbitrary game's resources. |

## Reproducing the optional source check

On a fresh copy without .upstream, run the following from the project directory. Skip this step for the standalone build.

```powershell
git clone --no-checkout https://github.com/acceleration3/accel-virt.git .upstream
git -C .upstream checkout --detach 4212e2ed6c53c5b65e33e6a6356fc3364ebbbe25
.\build.cmd
.\build\Release\pool_tests.exe
```

The test target compiles the upstream wire writer and checks its output for a known dispatch against the offline reader. No upstream guest or host binary runs. Full transport interoperability remains untested.
