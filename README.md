# Secret Project — NULL-VI

NULL-VI is an experimental, independently authored Windows 10/11 native D3D12 host and compatibility-research project. The current branch focuses on building and validating host-side GPU infrastructure; it is **not a working Xbox emulator and does not launch GTA VI**.

## Current components

- **Native engine (`engine/native`)** — C++20 DXGI/D3D12 host, adapter and VRAM-budget telemetry, resource/residency management, shader compilation and reflection, host pipeline validation, guest GPU-VA mapping, and the internal NVC1 command-stream test ABI.
- **Upload and command infrastructure** — fence-retired upload-ring allocations, batched retirement, queue synchronization, resource-state tracking, and CPU/GPU smoke-test code.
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

## GPU smoke tests

After a successful local build on a D3D12-capable Windows machine, run a host-side test such as:

```powershell
.\engine\native\build\Release\nullvi-host.exe --nvc1-upload-ring-smoke
```

This exercises an internal NULL-VI command format, upload-ring lifetime, D3D12 queue fences, and readback. It is not an Xbox command decoder. CI compiles the GPU code but does not execute this smoke test on the user's RTX 3050 Ti.

## Hardware and compatibility limits

The low-memory policy observes DXGI's local-memory budget; system RAM is not equivalent to GPU VRAM. The RTX 3050 Ti target has not yet been validated by a recorded hardware smoke run. No GTA VI launch, frame rate, title compatibility, or 30 FPS result is claimed.

No game dumps, firmware, keys, or proprietary game assets are included. The project does not bypass DRM, account, or license protection. Use only game files lawfully available to you.
