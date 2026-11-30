# Secret Project — NULL-VI

NULL-VI is an experimental Windows host and Xbox Series compatibility project targeting the RTX 3050 Ti 4 GB laptop configuration.

## Project layers

- **Native engine (engine/native)** — original C++20 DirectX 12 host code: DXGI/NVIDIA adapter selection, D3D12 device creation, live VRAM budget telemetry, conservative 4 GB memory policy, DXC HLSL-to-DXIL compilation and SHA-256 shader cache.
- **Runtime supervisor (engine/nullvi)** — Rust command-line manager for native/upstream builds, hardware profile selection, preflight, shader preparation, game launch and memory telemetry.
- **Xbox compatibility runtime (engine/vendor/vice-tay)** — a recursively pinned Vice-Tay/VIctory-derived project that currently supplies the title loader, Xbox HLE, D3D12 compatibility implementation and proprietary Xbox shader translation.

The native host is independently authored. The Xbox-specific compatibility implementation is still the upstream Vice-Tay submodule; this project is not yet a clean-room Xbox emulator.

## Documentation

- [NULL-VI engine guide (English)](./engine/README.md)
- [NULL-VI engine guide (Azerbaijani)](./engine/README_AZ.md)
- [Native D3D12 host scope and build guide](./engine/native/README.md)
- [Native host third-party notices](./engine/native/THIRD_PARTY_NOTICES.md)
- [Legacy compatibility launcher](./NULL-VI-Emulator/README.md)

## Build (Windows 10/11)

Install Visual Studio 2022 C++ Build Tools, CMake, Rust stable/MSVC and Git. Then:

~~~powershell
git clone --recurse-submodules -b null-vi-engine-3050ti https://github.com/MrNullbyte01/Secret-Project.git NULL-VI
Set-Location NULL-VI
cargo build --release --manifest-path .\engine\nullvi\Cargo.toml
.\engine\nullvi\target\release\nullvi.exe build
~~~

nullvi build builds the native D3D12 host and the pinned Xbox compatibility runtime. GitHub Actions builds/tests both layers and packages Windows x64 binaries as an artifact.

## Hardware and FPS limits

The low-memory policy observes DXGI's current local memory budget and does not count shared RAM as VRAM. A 24 GiB system RAM setup is not equivalent to 24 GiB of VRAM. No 30 FPS result has been verified on the RTX 3050 Ti; CI results only prove the code builds/tests on Microsoft's hosted Windows runner, not that GTA VI runs on the user's laptop.

No game dumps, firmware, keys or proprietary game assets are included. The project uses only files already available to the user and does not bypass or modify DRM, account or license protection.
