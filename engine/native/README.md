# NULL-VI Native D3D12 Host

**Status: 0.4.0 native graphics foundation. This is not yet a complete Xbox emulator or a GTA VI compatibility runtime.**

This is the independently authored Windows graphics/host subsystem of NULL-VI. It is separate from the pinned Xbox compatibility runtime in engine/vendor/vice-tay.

## Implemented

- DXGI adapter enumeration with high-performance preference and NVIDIA preference.
- D3D12 device creation and actual feature probes for Shader Model 6.6 and Mesh Shader Tier 1.
- Live DXGI local/non-local memory budget and usage queries.
- Conservative 4 GB-class memory policy with dynamic budget awareness: 25% budget reserve, 85% of currently available local budget ceiling, upload ceiling 256 MiB and transient ceiling 384 MiB.
- Budget-aware D3D12 committed-resource allocator for buffers and 2D textures. It re-queries the live DXGI local budget before each allocation, enforces separate upload/transient ceilings, tracks live bytes, and uses move-only RAII handles to return accounting when resources are released.
- DXC command-line HLSL-to-DXIL compilation.
- SHA-256 content-addressed shader cache using Windows CNG.
- Diagnostic D3D12 root-signature and graphics Pipeline State Object creation.
- Actual off-screen triangle draw, command-queue submission, fence synchronization and CPU readback validation.
- Unit tests for budget limits and exhausted-budget behavior.

The allocator uses committed resources as a correctness-first baseline. It does not yet pool placed resources into shared D3D12 heaps, virtualize Xbox GPU virtual addresses, or subscribe to DXGI budget-change notifications. The limits are not pre-allocations.

## Build and test (Windows 10/11, Visual Studio 2022)

~~~powershell
cmake -S engine/native -B engine/native/build -A x64
cmake --build engine/native/build --config Release --parallel
ctest --test-dir engine/native/build -C Release --output-on-failure
.\engine\native\build\Release\nullvi-host.exe
.\engine\native\build\Release\nullvi-host.exe --resource-smoke
~~~

## Compile, pipeline and render smoke tests

Install Microsoft's DirectX Shader Compiler (DXC) and put dxc.exe on PATH, or set NULLVI_DXC_PATH to its full path. The diagnostic HLSL file contains a vertex and pixel shader. The commands below compile DXIL, create a graphics PSO, then submit a real draw and verify that non-clear pixels return from GPU readback:

~~~powershell
.\engine\nullvi\target\release\nullvi.exe compile-hlsl --source .\engine\native\shaders\diagnostic.hlsl --profile ps_6_0 --entry ps_main
.\engine\nullvi\target\release\nullvi.exe pipeline-smoke --source .\engine\native\shaders\diagnostic.hlsl
.\engine\nullvi\target\release\nullvi.exe render-smoke --source .\engine\native\shaders\diagnostic.hlsl
~~~

The render test creates a 128x128 off-screen render target, draws a triangle, waits for a D3D12 fence, reads the texture back and counts non-clear pixels. This validates our native HLSL-to-DXIL and D3D12 execution path on the active adapter. It does not render GTA VI or translate proprietary Xbox shader containers, RDNA 2 machine code or the game's shader metadata.

## RTX 3050 Ti policy

The host reads DXGI's dynamic local-memory budget rather than assuming that the full 4 GiB physical VRAM is available to this process. It reports shared memory separately and never counts it as dedicated VRAM. A 24 GiB system-RAM configuration is not equivalent to 24 GiB of GPU memory.

The default runtime preflight also reports Shader Model and Mesh Shader support; it stops before launching the upstream runtime if the required D3D12 capabilities are not reported by the active adapter/driver.

## Not implemented yet

- Xbox GDK/kernel import resolution and title loader.
- Xbox GPU virtual-address/resource-heap virtualization for the game.
- RDNA 2/XG shader-container parsing and recompilation.
- Full D3D12 command-list, descriptor-heap and fence virtualization for the title.
- Audio, controller, storage and platform-service compatibility.
- An end-to-end GTA VI launch path using only the native host.

These are separate engineering milestones. The current compatibility path remains the pinned upstream runtime; NULL-VI's native D3D12 host is the hardware foundation that we can expand and integrate without pretending the missing Xbox subsystems already exist.
