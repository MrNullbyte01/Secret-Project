# NULL-VI Engine

NULL-VI is an experimental Windows native D3D12 host and compatibility-research project. The active branch focuses on independently authored host infrastructure and does not provide a complete Xbox emulator or a GTA VI launcher.

1. **Native D3D12 host (engine/native)** — C++20 DXGI/D3D12 device and queue code, Shader Model/Mesh Shader capability probes, local VRAM-budget inspection, low-memory policy, resource/residency management, DXC HLSL-to-DXIL compilation and reflection, pipeline validation, guest GPU-VA mapping, and internal NVC1 host command processing.
2. **Runtime supervisor (engine/nullvi)** — Rust command-line tooling for host profile and runtime-policy checks.

The historical Vice-Tay submodule is not checked out, built, or bundled by the active GitHub Actions workflow (`submodules: false`). It must not be described as a currently working integrated Xbox runtime. The native host source is independently authored; third-party notices are in engine/native/THIRD_PARTY_NOTICES.md.

## Build on Windows 10/11

Install Visual Studio 2022 with the Desktop development with C++ workload, CMake, Rust stable/MSVC and Git.

~~~powershell
git clone --branch null-vi-engine-3050ti https://github.com/MrNullbyte01/Secret-Project.git NULL-VI
Set-Location NULL-VI
cmake -S engine/native -B engine/native/build -A x64
cmake --build engine/native/build --config Release --parallel
ctest --test-dir engine/native/build -C Release --output-on-failure
cargo fmt --manifest-path engine/nullvi/Cargo.toml
cargo test --manifest-path engine/nullvi/Cargo.toml
cargo build --release --manifest-path engine/nullvi/Cargo.toml
~~~

The active GitHub Actions workflow builds the native D3D12 host, runs native tests, formats/tests/builds the Rust supervisor, and packages the native host plus supervisor as a Windows x64 artifact. It explicitly disables submodule checkout and does not build or bundle an Xbox runtime.

## Native shader compile, pipeline and render smoke tests

Microsoft DirectX Shader Compiler (DXC) must be installed and available as dxc.exe on PATH, or set NULLVI_DXC_PATH to its full path. Run:

~~~powershell
.\engine\nullvi\target\release\nullvi.exe compile-hlsl --source .\engine\native\shaders\diagnostic.hlsl --profile ps_6_0 --entry ps_main
.\engine\nullvi\target\release\nullvi.exe pipeline-smoke --source .\engine\native\shaders\diagnostic.hlsl
.\engine\nullvi\target\release\nullvi.exe render-smoke --source .\engine\native\shaders\diagnostic.hlsl
~~~

The render smoke test submits a real off-screen D3D12 triangle draw, waits on a GPU fence and checks the CPU readback for non-clear pixels. This validates our native shader and command-submission path on the active adapter. It does not render GTA VI and does not translate proprietary Xbox shader containers or RDNA 2 game machine code. No current component in this branch supplies GTA VI's Xbox shader translation.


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

The allocator now supports multi-mip Texture2DArray and Texture3D committed resources under the same dynamic DXGI budget and move-only lifetime ledger. The `--resource-smoke` command checks array/volume allocation, invalid texture rejection, live per-class counters and RAII release.

## Current execution status

The native host is not a title loader. The NVC1 command stream is an internal NULL-VI host ABI used to exercise resource mapping, command preflight, D3D12 copies/dispatches, and queue-fence lifetime. It is not Xbox packet decoding or proof of game compatibility.

A D3D12 GPU smoke can be run locally after building the host:

~~~powershell
.\engine\native\build\Release\nullvi-host.exe --nvc1-upload-ring-smoke
~~~

GitHub Actions compiles this code but does not execute GPU smoke tests on the user's RTX 3050 Ti. Record an actual local GPU run before marking hardware execution as verified.

## One-command native validation

From the repository root, run:

~~~powershell
.\scripts\run-native-smokes.ps1
~~~

Use `-Build` to configure CMake, build Release, run CTest and then execute the native GPU smoke suite:

~~~powershell
.\scripts\run-native-smokes.ps1 -Build
~~~

Add `-DebugLayer` or `-GpuValidation` for opt-in D3D12 diagnostics. The runner stops at the first failed command; successful smoke output is not a claim of Xbox or GTA VI compatibility.

## RTX 3050 Ti 4 GB limitations

This is a low-memory host policy, not a promise that the game fits. DXGI's current local-memory budget can be lower than physical VRAM. The upstream Vice-Tay documentation cites about 48 GiB Windows commit for its Series X test setup and records a device-lost failure on one 4 GB card. The user's RTX 3050 Ti has not been benchmarked by this cloud build. No 30 FPS result is claimed.

A larger page file may increase Windows commit limit but does not create physical RAM or VRAM and can result in heavy paging. The project does not modify the game executable, drivers, registry, accounts, DRM, licenses or platform protections. Use only game files already lawfully available to the user.

## Current scope

**Implemented host-side components:** native DXGI/D3D12 bootstrap, adapter and VRAM-budget telemetry, low-memory policy with a cumulative 75% GPU safety ceiling, committed and placed resource allocators for buffers, Texture2DArray and Texture3D, per-class live allocation telemetry, resource allocator deferred release, queue/fence abstractions, multi-queue fence-safe residency tracking, queue-validated placed-resource and guest GPU-VA retirement, resource-state tracking, fence-retired upload ring with atomic batch retirement, internal NVC1 command parsing/preflight/copy/dispatch paths, guest GPU-VA mapping, descriptor and pipeline validation, DXC shader compilation/reflection, optional D3D12 debug/GPU validation, and Rust profile/runtime-policy checks.

**Not implemented as a standalone runtime:** Xbox kernel/GDK import compatibility, proprietary title image loading, complete Xbox GPU virtual-address/resource semantics, Xbox shader-container/RDNA2 shader decoding and translation, Xbox command-list/descriptor/fence semantics, audio/input/storage/platform services, and full title-level compatibility validation.

The current CI proves Windows-hosted compilation and the configured CPU/Rust tests only. It does not prove execution on the RTX 3050 Ti or compatibility with GTA VI.

## First game-build inspection

The runtime supervisor now exposes a read-only PE inspector:

~~~powershell
cargo run --manifest-path engine/nullvi/Cargo.toml -- inspect-pe --game "D:\Games\GTA6\game_scarlett_master.exe" --json > .\game_pe_report.json
~~~

See [engine/guest/README.md](guest/README.md) for the porting-stage boundaries. This command inventories the executable format; it is not a loader or a GTA VI launch path.
