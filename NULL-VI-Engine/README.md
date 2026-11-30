# NULL-VI Engine — native host foundation

**Status: 0.1.0 foundation, not a complete Xbox emulator and not yet a GTA VI compatibility runtime.**

This is the first substantial native code layer for the NULL-VI project. It is deliberately built as a Windows/D3D12 host subsystem rather than pretending that a launcher or a shader demo can emulate an Xbox Series X.

## Implemented

- DXGI adapter enumeration with high-performance preference and NVIDIA preference.
- D3D12 device creation with feature-level fallback.
- Live DXGI local/non-local memory budget and usage queries.
- Conservative memory policy: 25% budget reserve, an 85% available-budget ceiling, upload ceiling of 256 MiB and transient ceiling of 384 MiB. Shared system memory is reported separately and never counted as dedicated VRAM.
- DXC command-line HLSL-to-DXIL compilation, SHA-256 keyed disk cache, cache-hit detection.
- Deterministic memory-policy tests and Windows CI build.

The budget values are allocation ceilings, not pre-allocations. Any future resource allocator must allocate lazily, observe DXGI budget changes, and evict/release resources under pressure.

## Build (Windows 10/11, Visual Studio 2022)

```powershell
cmake -S NULL-VI-Engine -B NULL-VI-Engine/build -A x64
cmake --build NULL-VI-Engine/build --config Release
ctest --test-dir NULL-VI-Engine/build -C Release --output-on-failure
.\NULL-VI-Engine\build\Release\nullvi-host.exe
```

For shader compilation, install Microsoft's DirectX Shader Compiler (DXC) and put `dxc.exe` on PATH, or set `NULLVI_DXC_PATH` to its full path:

```powershell
$env:NULLVI_DXC_PATH = "C:\Tools\DXC\bin\x64\dxc.exe"
.\NULL-VI-Engine\build\Release\nullvi-host.exe --compile .\NULL-VI-Engine\shaders\diagnostic.hlsl ps_6_0
```

The compiler currently targets caller-supplied HLSL (entry point defaults to `ps_main`; pass a fifth CLI argument to select another entry point). It does **not** translate proprietary Xbox shader containers or intercept a game's shader API.

## RTX 3050 Ti profile

The 4 GB profile is a conservative host budget, not a promise that a 4 GB card can hold the game's resources. DXGI's *current local budget* is authoritative and can be lower than physical VRAM. The policy reports shared memory but will not pretend it is VRAM. A 24 GB system RAM configuration is not equivalent to 24 GB of GPU memory.

## What is not implemented yet

- Xbox GDK/Xbox kernel and system API compatibility.
- Game image/container loading and title-specific import resolution.
- Xbox shader-container parsing or translation to DXIL.
- D3D12 resource/state virtualization for the title.
- Audio, input, storage, networking and platform service compatibility.
- Actual GTA VI launch path, frame pacing or performance validation.

Those are separate large engineering workstreams. This foundation must not be described as a playable emulator. DRM, ownership, license and account protections are not bypassed.

## Technical references

The design was informed by public source architecture in:
- [Vice-Tay](https://github.com/TaynanGT/Vice-Tay) — D3D12 host adapter selection, live DXGI memory telemetry, resource/residency work, shader pipeline.
- [AnyXboxX](https://github.com/LooperSalty/AnyXboxX) — launcher/runtime orchestration and VIctory integration.
- [VIctory](https://github.com/TaynanGT/Vice-Tay/tree/main) — the D3D12 translation/runtime layer used by the current project family.

This initial NULL-VI code is newly authored and does not vendor upstream implementation files. Any later source integration must preserve each upstream project's license and notices.
