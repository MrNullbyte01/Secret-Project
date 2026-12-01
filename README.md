# Secret Project — NULL-VI

NULL-VI is an experimental, independently authored Windows 10/11 native D3D12 host and compatibility-research project. The current branch focuses on building and validating host-side GPU infrastructure; it is **not a working Xbox emulator and does not launch GTA VI**.

## Current components

- **Native engine (`engine/native`)** — C++20 DXGI/D3D12 host, committed/placed resource allocation for buffers and multi-mip array/3D textures, live allocation telemetry, cumulative local-VRAM safety headroom, multi-queue fence-safe residency, queue-fenced guest GPU-VA/resource retirement, shader compilation/reflection, pipeline validation, and internal NVC1 command-stream processing.
- **Diagnostics and safety** — opt-in D3D12 Debug Layer/GPU validation, aggregate upload/transient budgets, queue command-list type validation, and CPU/GPU smoke-test code.
- **Runtime supervisor (`engine/nullvi`)** — Rust command-line supervisor and hardware/runtime policy checks.

The Xbox-specific compatibility layer is not implemented as an independently working clean-room runtime. The historical Vice-Tay submodule is not checked out, built, or bundled by the current native CI workflow. No proprietary title loader, Xbox kernel/HLE, Xbox shader decoder, or complete Xbox command semantics are claimed.

## Build on Windows

Install Visual Studio 2022 with the Desktop development with C++ workload, CMake, and Rust stable with the MSVC target.

```powershell
git clone --branch null-vi-engine-3050ti https://github.com/MrNullbyte01/Secret-Project.git NULL-VI
Set-Location NULL-VI
cmake -S engine/native -B engine/native/build -A x64
cmake --build engine/native/build --config Release --parallel
ctest --test-dir engine/native/build -C Release --output-on-failure
cargo fmt --manifest-path engine/nullvi/Cargo.toml
cargo test --manifest-path engine/nullvi/Cargo.toml
cargo build --release --manifest-path engine/nullvi/Cargo.toml
```

GitHub Actions runs the native Windows build, native tests, Rust formatting/tests/build, and assembles a Windows x64 artifact. The workflow uses `submodules: false`; it validates the native host and supervisor only.

The native resource allocator now covers multi-mip Texture2DArray and Texture3D resources under live DXGI budgeting, with per-class allocation telemetry and move-safe RAII release. The `--resource-smoke` command exercises these paths on a real local D3D12 adapter.

## GPU smoke tests

After a successful local build on a D3D12-capable Windows machine, run a host-side test such as:

```powershell
.\engine\native\build\Release\nullvi-host.exe --nvc1-upload-ring-smoke
```

This exercises an internal NULL-VI command format, upload-ring lifetime, D3D12 queue fences, and readback. It is not an Xbox command decoder. CI compiles the GPU code but does not execute this smoke test on the user's RTX 3050 Ti.


## D3D12 diagnostics

The host can enable Microsoft's D3D12 debug layer before device creation. On Windows, install the **Graphics Tools** optional feature, then run a focused smoke:

~~~powershell
$env:NULLVI_D3D12_DEBUG = "1"
.\engine\native\build\Release\nullvi-host.exe --queue-smoke
Remove-Item Env:NULLVI_D3D12_DEBUG
~~~

For deeper validation, set `NULLVI_GPU_VALIDATION=1`. This also enables the debug layer and synchronized command-queue validation; it has substantial CPU/GPU overhead and should be used for a single diagnostic run, not normal gameplay:

~~~powershell
$env:NULLVI_GPU_VALIDATION = "1"
.\engine\native\build\Release\nullvi-host.exe --nvc1-upload-ring-smoke
Remove-Item Env:NULLVI_GPU_VALIDATION
~~~

When the debug layer is active, the native host enables D3D12 InfoQueue breaks on corruption and error severity. If the optional Windows Graphics Tools feature is unavailable, the program reports that explicitly rather than silently pretending validation is enabled.

The `--resource-smoke` command also reports live committed default/upload/transient allocation bytes and the refreshed local-memory plan. It checks move-only allocation ownership and verifies that the ledger returns to zero after RAII release.

## Run the native validation suite

After a local build, run all core D3D12 smoke tests with one command:

```powershell
.\scripts\run-native-smokes.ps1
```

To configure/build the host, run CTest, then execute the GPU smoke tests in one pass:

```powershell
.\scripts\run-native-smokes.ps1 -Build
```

For validation diagnostics, add `-DebugLayer` or `-GpuValidation`. The latter has high overhead and requires the Windows Graphics Tools optional feature. The runner stops at the first failure and restores its process environment variables when it exits.

## Hardware and compatibility limits

The low-memory policy observes DXGI's local-memory budget; system RAM is not equivalent to GPU VRAM. The RTX 3050 Ti target has not yet been validated by a recorded hardware smoke run. No GTA VI launch, frame rate, title compatibility, or 30 FPS result is claimed.

No game dumps, firmware, keys, or proprietary game assets are included. The project does not bypass DRM, account, or license protection. Use only game files lawfully available to you.
