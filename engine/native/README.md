# NULL-VI Native D3D12 Host

**Status: 0.1.0 native host foundation. This is not yet a complete Xbox emulator or a GTA VI compatibility runtime.**

This is the independently authored Windows graphics/host subsystem of NULL-VI. It is separate from the pinned Xbox compatibility runtime in engine/vendor/vice-tay.

## Implemented in this repository

- DXGI adapter enumeration, high-performance preference and NVIDIA preference.
- Direct3D 12 device creation with a feature-level fallback.
- Live DXGI local and non-local memory-budget/usage queries.
- A conservative 4 GB-class memory plan: 25% reserve from the current local budget, no more than 85% of currently available local budget, upload ceiling 256 MiB and transient ceiling 384 MiB.
- DXC command-line HLSL-to-DXIL compilation.
- SHA-256 content-addressed shader cache using Windows CNG.
- Unit tests for budget limits and exhausted-budget behavior.

The memory limits are ceilings, not pre-allocations. They are not a replacement for a future allocator that observes budget changes and releases resources under pressure.

## Build and test (Windows 10/11, Visual Studio 2022)

~~~
cmake -S engine/native -B engine/native/build -A x64
cmake --build engine/native/build --config Release --parallel
ctest --test-dir engine/native/build -C Release --output-on-failure
.\engine\native\build\Release\nullvi-host.exe
~~~

For HLSL compilation, install Microsoft's DirectX Shader Compiler (DXC) and put dxc.exe on PATH, or set NULLVI_DXC_PATH to its full path:

~~~
$env:NULLVI_DXC_PATH = "C:\Tools\DXC\bin\x64\dxc.exe"
.\engine\native\build\Release\nullvi-host.exe --compile .\engine\native\shaders\diagnostic.hlsl ps_6_0 ps_main
~~~

The first argument is the HLSL file, followed by the target profile and entry point. Repeating an identical compile should return the cached DXIL file.

## Shader scope

This module compiles HLSL source that NULL-VI owns or that a user supplies. It does not parse or translate proprietary Xbox shader containers, RDNA 2 machine code or the game's shader metadata. Those game-specific translation operations are currently provided by the pinned Vice-Tay/VIctory compatibility runtime through the Rust supervisor. Keeping these paths separate prevents a diagnostic HLSL compile from being misreported as GTA VI shader translation.

## RTX 3050 Ti policy

The host reads DXGI's dynamic local-memory budget rather than assuming that the full 4 GiB physical VRAM is available to this process. It reports shared memory separately and never counts it as dedicated VRAM. A 24 GiB system-RAM configuration is not equivalent to 24 GiB of GPU memory.

## Not implemented yet

- Xbox GDK/kernel import resolution and title loader.
- Xbox GPU virtual-address/resource-heap virtualization for the game.
- RDNA 2/XG shader-container parsing and recompilation.
- Full D3D12 command-list, descriptor-heap and fence virtualization for the title.
- Audio, controller, storage and platform-service compatibility.
- An end-to-end GTA VI launch path using only the native host.

These are separate engineering milestones. The current compatibility path remains the pinned upstream runtime; NULL-VI's native D3D12 host is the hardware foundation that we can expand and integrate without pretending the missing Xbox subsystems already exist.
