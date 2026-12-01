# NULL-VI Engine

NULL-VI is an experimental Windows host and Xbox Series compatibility project. It has two distinct layers:

1. **Our native D3D12 host (engine/native)** — independently authored C++20 code for DXGI adapter selection, D3D12 device creation, Shader Model/Mesh Shader capability probes, live VRAM-budget inspection, a 4 GB-class memory policy, DXC HLSL-to-DXIL compilation with SHA-256 cache, diagnostic graphics PSO creation, and an off-screen draw/readback test.
2. **Xbox compatibility runtime (engine/vendor/vice-tay)** — a recursive submodule pinned to Vice-Tay commit cf15675e544645fe566e57f946ae4771a6378755. Its Xbox title loader, HLE, D3D12 compatibility path and proprietary game-shader translation are upstream components based on VIctory. The Rust supervisor profiles the laptop, builds both layers, prepares shaders/pipelines, records memory telemetry and starts the runtime.

The C++ host is our own source. We use public Vice-Tay and AnyXboxX repositories as architecture references; notices are in engine/native/THIRD_PARTY_NOTICES.md. The Vice-Tay submodule keeps its own license and history.

## Build on Windows 10/11

Install Visual Studio 2022 with the Desktop development with C++ workload, CMake, Rust stable/MSVC and Git.

~~~powershell
git clone --recurse-submodules -b null-vi-engine-3050ti https://github.com/MrNullbyte01/Secret-Project.git NULL-VI
Set-Location NULL-VI
cargo build --release --manifest-path .\engine\nullvi\Cargo.toml
.\engine\nullvi\target\release\nullvi.exe probe
.\engine\nullvi\target\release\nullvi.exe build
~~~

nullvi build compiles our native C++/D3D12 host first, then compiles the full pinned Vice-Tay runtime. The GitHub Actions workflow also uploads the built Windows x64 executables as an artifact when all tests/builds pass.

## Native shader compile, pipeline and render smoke tests

Microsoft DirectX Shader Compiler (DXC) must be installed and available as dxc.exe on PATH, or set NULLVI_DXC_PATH to its full path. Run:

~~~powershell
.\engine\nullvi\target\release\nullvi.exe compile-hlsl --source .\engine\native\shaders\diagnostic.hlsl --profile ps_6_0 --entry ps_main
.\engine\nullvi\target\release\nullvi.exe pipeline-smoke --source .\engine\native\shaders\diagnostic.hlsl
.\engine\nullvi\target\release\nullvi.exe render-smoke --source .\engine\native\shaders\diagnostic.hlsl
~~~

The render smoke test submits a real off-screen D3D12 triangle draw, waits on a GPU fence and checks the CPU readback for non-clear pixels. This validates our native shader and command-submission path on the active adapter. It does not render GTA VI and does not translate proprietary Xbox shader containers or RDNA 2 game machine code. GTA VI's Xbox-specific shader translation is still handled by the pinned compatibility runtime.

## Prepare and run the game

~~~powershell
.\engine\nullvi\target\release\nullvi.exe profile
.\engine\nullvi\target\release\nullvi.exe shaders --game "C:\path\to\game_scarlett_master.exe"
.\engine\nullvi\target\release\nullvi.exe preload --game "C:\path\to\game_scarlett_master.exe"
.\engine\nullvi\target\release\nullvi.exe run --game "C:\path\to\game_scarlett_master.exe"
~~~

run executes our native DXGI/D3D12 preflight before starting the Xbox compatibility runtime. It reports shader model and mesh-shader capability and stops if the active adapter/driver does not report required functionality. run --preload-shaders invokes upstream shader translation and warms previously observed pipelines. New pipelines can still be compiled at runtime. Frame generation is disabled for the first real-render-FPS test; use rendered-FPS and frametime overlay rather than interpolated FPS.

## RTX 3050 Ti 4 GB limitations

This is a low-memory host policy, not a promise that the game fits. DXGI's current local-memory budget can be lower than physical VRAM. The upstream Vice-Tay documentation cites about 48 GiB Windows commit for its Series X test setup and records a device-lost failure on one 4 GB card. The user's RTX 3050 Ti has not been benchmarked by this cloud build. No 30 FPS result is claimed.

A larger page file may increase Windows commit limit but does not create physical RAM or VRAM and can result in heavy paging. The project does not modify the game executable, drivers, registry, accounts, DRM, licenses or platform protections. Use only game files already lawfully available to the user.

## Current scope

**Implemented:** unified GPU command context (queue + resource-state tracker), fence-linked residency marks and a native queue smoke command.  native DXGI/D3D12 host bootstrap, adapter and VRAM telemetry, shader model/mesh shader capability queries, low-memory budget policy, HLSL-to-DXIL compiler/cache, diagnostic D3D12 graphics PSO creation, an off-screen draw/fence/readback test, Rust supervisor, upstream runtime build integration, memory CSV telemetry and shader/pipeline preparation commands.

**Still required for a standalone clean-room Xbox emulator:** Xbox kernel/GDK import compatibility, title image loading, Xbox GPU virtual-address/resource virtualization, proprietary Xbox/RDNA2 shader decoding and translation, command-list/descriptor/fence semantics, audio/input/storage/platform services, and full title-level compatibility validation.

The native C++ source is independently authored in this repository; the Xbox compatibility runtime remains the pinned upstream Vice-Tay implementation.
