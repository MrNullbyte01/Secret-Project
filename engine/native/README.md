# NULL-VI Native D3D12 Host

**Status: 0.4.0 native graphics foundation. This is not yet a complete Xbox emulator or a GTA VI compatibility runtime.**

This is the independently authored Windows graphics/host subsystem of NULL-VI. It does not implement a complete Xbox emulator or title loader.

> **Upstream runtime status (2026-12-01):** The GitHub repository previously referenced by the `engine/vendor/vice-tay` submodule is currently unavailable; GitHub returns HTTP 403 and identifies a DMCA takedown notice. The workflow therefore does not initialize, build, bundle or attempt to mirror that third-party source. The native D3D12 host and NULL-VI supervisor are built independently. This project currently has no complete Xbox title-compatibility runtime or end-to-end GTA VI launch path.

## Implemented

- DXGI adapter enumeration with high-performance preference and NVIDIA preference.
- D3D12 device creation and actual feature probes for Shader Model 6.6 and Mesh Shader Tier 1.
- Live DXGI local/non-local memory budget and usage queries.
- Conservative 4 GB-class memory policy with dynamic budget awareness: the 75% process safety ceiling is reduced by current local usage, then intersected with 85% of currently available local budget; upload ceiling is 256 MiB and transient ceiling is 384 MiB. `usableBytes` represents remaining headroom, so repeated allocations cannot each consume a fresh 75% of VRAM.
- Budget-aware D3D12 committed-resource allocator for buffers, Texture2D, multi-mip Texture2DArray and Texture3D. It re-queries the live DXGI local budget before each allocation, enforces remaining aggregate safety headroom plus upload/transient hard ceilings, reports per-class live bytes through allocator telemetry, and uses move-only RAII handles.
- A reusable 32 MiB D3D12 default-heap arena. It allocates aligned placed buffers, single Texture2D resources, multi-mip Texture2DArray resources and Texture3D volumes from one heap, tracks free ranges, coalesces returned ranges, and rejects allocations that exceed the live local-memory safety budget.
- A guest GPU virtual-address map for D3D12 buffer resources. It translates guest addresses into host GPU virtual addresses with overflow, overlap, unmapped-range, and access-boundary checks while retaining backing resources.
- A generation-tracked D3D12 descriptor heap arena with move-only RAII allocations, CPU/GPU handle calculation, exhaustion checks, slot reuse, and generation-checked writes for SRV, UAV, CBV, sampler, RTV and DSV descriptors. SRV/UAV/RTV/DSV allocations retain their backing `ID3D12Resource`; the resource-aware CBV overload also validates the GPU virtual-address range against the backing buffer and retains it. `retireAfter()` transfers these references into fence-pending retirement so resources cannot disappear while descriptors may still be in flight. CBV alignment/size limits and cross-heap allocation misuse are rejected. Shader-visible CBV/SRV/UAV and sampler heaps are supported; RTV/DSV heaps are CPU-only.
- A NULL-VI guest descriptor wire ABI (32-byte, versioned, little-endian) with strict parser validation, resource-ID registry, buffer-range checks, and translation into host D3D12 buffer, Texture2D, Texture2DArray, and Texture3D SRV/UAV descriptors. This is our own bridge format, not a reverse-engineered Xbox descriptor layout.
- A host-side D3D12 residency manager for registered `ID3D12Pageable` objects. It uses the live DXGI local-memory budget, a configurable safety ceiling, priority/LRU eviction, and per-resource fence tracking so in-flight objects are not evicted.
- A 64 KiB D3D12 tiled-resource manager: it creates reserved one-mip 2D textures with bounded physical tile mapping, `UpdateTileMappings`, `CopyTiles` upload/readback, and fence-deferred physical tile reuse. On adapters with Tiled Resources Tier 3, it also supports one-tile-at-a-time Texture3D XYZ mapping/unmapping, volume `CopyTiles` upload/readback, XYZ-aware priority/use tracking, LRU eviction, and fence-deferred tile reuse. Rectangular batch map/copy operations remain 2D-only. The pool reports live 2D/3D resource counts and mapped tile counts separately, in addition to aggregate physical-slot usage. Its heap can be registered with the host residency manager.
- DXC command-line HLSL-to-DXIL compilation and SHA-256 content-addressed shader cache using Windows CNG.
- Diagnostic D3D12 root-signature and graphics Pipeline State Object creation.
- A per-subresource D3D12 resource-state tracker that retains registered resources, emits transition barriers only when states differ, handles mixed subresource states, and emits resource-specific or global UAV barriers.
- NVC1 now carries Texture2D mip windows in host descriptor metadata and validates each bound SRV/UAV mip range against the registered D3D12 texture. Dispatch preflight checks the tracked state of every mip selected by an SRV, or the single mip selected by a UAV. A new `BarrierSubresource` packet records a transition for one resource subresource; its before-state is checked during full-stream preflight, and the state tracker emits the native transition only after all packets validate. `BarrierAll` now verifies the before-state across every tracked mip before recording the all-subresource transition. This is NULL-VI's host command ABI, not an Xbox packet format.
The state tracker updates its CPU-side state when barriers are recorded; callers must submit command lists that touch the same resource in the same order. It does not synchronize independent command queues. Cross-queue use requires explicit queue `Signal`/`Wait` fence handoff by the caller, and concurrent recording against the same resource is not a supported implicit synchronization mechanism.
- A batch Texture2D view translator that validates mixed SRV/UAV guest descriptors before allocation, then writes them into one contiguous shader-visible descriptor range while retaining each backing resource.
- NVD1 `Texture2DArray` descriptors use dimension value 3 and repurpose the final two 32-bit words for `FirstArraySlice` and `ArraySize` (plane slice remains zero). Single Texture2D descriptors retain dimension value 2, plane slice at byte 24, and a zero reserved word at byte 28. The translator emits native D3D12 Texture2DArray SRV/UAV views and validates slice bounds in single-view and table paths. NVC1 metadata carries the selected slice range, checks DXC's `2darray` reflection dimension, and validates the resource state for every selected slice/mip subresource.
- NVD1 `Texture3D` descriptors use dimension value 4 and dedicated SRV/UAV kind values 5/6. Texture3D SRVs carry a mip window and require bytes 24–31 to be zero; UAVs select one mip and encode `FirstWSlice`/`WSize` in those final two words. Single-view translators and `createTexture3DViewTable()` validate the true `TEXTURE3D` host dimension, mip-dependent W-depth bounds, typed-load/store support, and write native D3D12 Texture3D views. The table path validates every entry before allocating a contiguous shader-visible range. NVC1 recognizes DXC's `3d` reflection dimension; SRVs expose the full W extent, while UAV metadata can select a bounded W interval. D3D12 tracks 3D resources by mip subresource, not by individual W slice, so state preflight checks the selected mip rather than inventing per-slice states.
- `texture_3d_fill.hlsl` and `texture_3d_copy.hlsl` are used by the `--texture-3d-smoke` and `--texture-3d-mip-smoke` host D3D12 compute/readback probes; adding the probes does not imply they have been executed on the target RTX 3050 Ti.
- A four-mip Texture2D NVC1 GPU smoke target. It creates distinct UAV views for mip 0–3, registers a separate dispatch binding for each mip, transitions each subresource with `BarrierSubresource`, clears every mip to a known baseline, dispatches a deterministic fill shader per mip, transitions each mip to `COPY_SOURCE`, and verifies all 5,440 RGBA8 texels through `GetCopyableFootprints` readback. The smoke also creates a multi-mip SRV window and rejects an SRV range extending beyond the texture, rejects an out-of-range UAV descriptor mip, rejects a dispatch while its mip remains in COMMON, rejects a subresource barrier outside the resource's mip range, and verifies that a later invalid packet prevents an earlier valid mip barrier in the same stream from being recorded. The command is `nullvi-host.exe --texture-mip-subresource-smoke`. A second target, `nullvi-host.exe --texture-array-subresource-smoke`, creates a two-slice, three-mip RGBA8 array, translates six one-slice/one-mip UAV views, dispatches each subresource through NVC1, and verifies 2,688 source texels. It then runs a second NVC1 pass with a mixed Texture2DArray SRV/UAV table, reads mip 0 from both array slices, writes a channel-swizzled destination array, and verifies another 2,048 texels. The combined smoke reports 4,736 verified texels and checks array SRV/UAV slice bounds, mixed-table atomic rejection, DXC `2darray` reflection, and invalid dispatch states. These are authored D3D12 host smoke tests; it is not yet evidence of Xbox mip-tail/swizzle compatibility or a confirmed run on the target laptop. A third smoke, `nullvi-host.exe --texture-3d-smoke`, creates 16×16×8 RGBA8 volumes, validates a bounded Texture3D UAV W range, dispatches an NVC1 fill pass, transitions the mip to SRV state, copies through a mixed Texture3D SRV/UAV table into a second volume, and checks all 2,048 voxels after readback. This path is authored but still requires a successful Windows build and a real adapter run.
- Actual off-screen triangle draw, command-queue submission, fence synchronization and CPU readback validation.
- Unit tests for memory policy and exhausted-budget behavior.

The placed heap is a bounded baseline arena, not a complete Xbox memory manager. Callers must ensure GPU work using a resource has completed before releasing its allocation. The guest GPU VA map currently supports buffer resources only; it is a translation primitive, not Xbox page-table or residency emulation. The descriptor arena allocates host D3D12 descriptor slots but does not yet decode Xbox descriptor formats or rewrite guest descriptor contents. The guest descriptor wire ABI is NULL-VI's own versioned buffer-view format and must not be mistaken for Xbox/XG descriptor bytes. The translator currently supports buffer SRV/UAV views, non-MSAA Texture2D/Texture2DArray views, and typed non-MSAA Texture3D SRV/UAV views. Texture2D SRVs can select a bounded mip window and UAVs select exactly one mip; NVC1 host pipeline metadata carries that mip range and dispatch checks per-mip resource states. NVC1's new `BarrierSubresource` opcode supports one-subresource transitions, while `BarrierAll` validates all mip before-states. The current Texture2D and Texture2DArray descriptor ABI supports plane slice zero only; the array path supports bounded array-slice ranges, not Xbox texture swizzles, mip-tail layouts, 3D tiled-resource mapping, or automatic game texture streaming. Sampler/CBV/RTV/DSV guest formats and actual Xbox descriptor decoding remain future work. The residency manager is a host-side coordinator for explicitly registered objects, not Xbox guest paging or page-table emulation. It uses synchronous `MakeResident`/`Evict`; callers mark every queue submission that uses a pageable. The manager retains one latest fence value for each distinct queue fence and permits eviction only after every tracked queue timeline completes; marking a second queue no longer requires the first queue to finish. The `--residency-smoke` probe exercises two independent fence timelines, verifies that completion on only one queue is insufficient, and then confirms safe eviction when both complete. Aliasing barriers, multiple heap pools, automatic budget-change notifications, and Xbox-specific paging semantics are still missing. The tiled-resource manager maps and copies standard (non-packed) one-mip, single-slice 2D tiles and supports individual XYZ tiles in Tier 3 one-mip Texture3D resources. `mapTile3D`/`unmapTile3D` issue single-tile 3D `UpdateTileMappings`; `mapTileBox3D`/`unmapTileBox3D` batch a rectangular XYZ box into one mapping update. `copyTile3DFromBuffer`/`copyTile3DToBuffer` issue 3D `CopyTiles` for one 64 KiB tile; `copyTileBox3DFromBuffer`/`copyTileBox3DToBuffer` copy a complete XYZ tile box between the volume and a linear buffer. The LRU eviction and texture-destruction paths preserve each tile's Z coordinate, and the manager exposes 3D tile priority/use tracking. The `--tiled-volume-layout-smoke` probe validates the adapter-reported XYZ tile grid, verifies distinct physical slots for equal XY coordinates at different Z values, tests out-of-range/overlapping box rejection, physical-pool exhaustion and undersized CopyTiles-buffer rejection without partial allocation, both per-texture and global Z-aware LRU eviction, single-tile and batched-box upload/readback round trips, then verifies explicit unmap and destruction of a resource with a live non-zero-Z tile. Rectangular 2D batch copy extensions remain future work; mip tails, texture arrays, Xbox tile swizzles, game-specific page tables, and automatic texture streaming policy are also unimplemented. All mapping updates and texture use must be ordered on the same DIRECT queue or externally synchronized. The caller must apply COPY_SOURCE/COPY_DEST barriers around CopyTiles. A NULL-mapped tile must not be accessed on Tier 1 hardware; newly mapped tiles have undefined contents until uploaded.

### One-command local smoke suite

From the repository root:

~~~powershell
.\scripts\run-native-smokes.ps1
~~~

Pass `-Build` to configure/build the Release host, run CTest and execute the GPU smoke commands in sequence:

~~~powershell
.\scripts\run-native-smokes.ps1 -Build
~~~

Optional switches are `-DebugLayer` and `-GpuValidation`. The script runs resource, placed-heap, queue, multi-queue residency, queue-fenced retirement, upload-ring and NVC1 upload-ring checks; it stops on the first failure and restores the calling PowerShell process's diagnostic environment. These are native host tests, not Xbox title compatibility tests.

## D3D12 debug validation

The native context supports opt-in diagnostics before device creation. Install the Windows **Graphics Tools** optional feature, then use:

~~~powershell
$env:NULLVI_D3D12_DEBUG = "1"
.\engine\native\build\Release\nullvi-host.exe --queue-smoke
Remove-Item Env:NULLVI_D3D12_DEBUG
~~~

For GPU-based and synchronized command-queue validation, use `NULLVI_GPU_VALIDATION=1`. This is intentionally opt-in because it can add substantial CPU/GPU overhead. When active, the InfoQueue is configured to break on corruption and error severity. The host reports a clear error if the requested debug interfaces are unavailable; it does not silently downgrade.

## Build and test (Windows 10/11, Visual Studio 2022)

~~~powershell
cmake -S engine/native -B engine/native/build -A x64
cmake --build engine/native/build --config Release --parallel
ctest --test-dir engine/native/build -C Release --output-on-failure
.\engine\native\build\Release\nullvi-host.exe
.\engine\native\build\Release\nullvi-host.exe --resource-smoke
.\engine\native\build\Release\nullvi-host.exe --heap-smoke
.\engine\native\build\Release\nullvi-host.exe --va-smoke
.\engine\native\build\Release\nullvi-host.exe --descriptor-smoke
.\engine\native\build\Release\nullvi-host.exe --guest-descriptor-smoke
.\engine\native\build\Release\nullvi-host.exe --descriptor-deferred-smoke
.\engine\native\build\Release\nullvi-host.exe --deferred-release-smoke
.\engine\native\build\Release\nullvi-host.exe --texture-uav-compute-smoke
.\engine\native\build\Release\nullvi-host.exe --buffer-uav-compute-smoke
.\engine\native\build\Release\nullvi-host.exe --tiled-volume-layout-smoke
.\engine\native\build\Release\nullvi-host.exe --upload-ring-smoke
.\engine\native\build\Release\nullvi-host.exe --nvc1-upload-ring-smoke
~~~


### D3D12 tiled textures and 64 KiB tile streaming
The tiled smoke test also registers its reserved texture with `GuestDescriptorTable` and creates a host D3D12 Texture2D SRV from the internal `NVD1` descriptor. The separate `--guest-descriptor-smoke` path now creates real buffer SRV/UAV and Texture2D SRV/UAV descriptors, and checks rejection of a non-UAV-capable texture and an out-of-range UAV mip slice.

### Structured-buffer UAV compute through NVC1

`--buffer-uav-compute-smoke` creates a 1,024-element structured UAV buffer, translates an NVD1 buffer descriptor, registers the resulting compute PSO/table with `GuestCommandProcessor`, and records an NVC1 `Dispatch` packet. The shader writes a deterministic uint32 sequence; the host applies a UAV barrier, copies the buffer to readback, and verifies every element after the queue fence. This is the first end-to-end NVC1 compute dispatch using a buffer descriptor rather than a Texture2D UAV. It remains a NULL-VI host ABI and does not decode Xbox packets or GTA VI shader metadata.

### Texture2D UAV compute dispatch and readback

`--texture-uav-compute-smoke` compiles `engine/native/shaders/texture_uav_fill.hlsl` with DXC and creates a compute PSO with a bounded root UAV descriptor range (1–64 entries). The batch translator validates every descriptor and backing resource before reserving heap slots, then atomically obtains a contiguous range. The smoke deliberately fragments the heap, verifies an impossible two-slot request is rejected without changing allocation counts, then frees an intervening slot and validates the batch allocation. The smoke uses three 128×128 RGBA8 textures. Its first compute dispatch is now encoded as an NVC1 `Dispatch` packet and executed by `GuestCommandProcessor`; the registered pipeline binding supplies the PSO, root signature, shader-visible descriptor heap, and contiguous UAV table. The following mixed SRV/UAV compute pass and graphics sampling pass remain direct D3D12 calls. A second PSO consumes a mixed SRV/UAV table: it reads the first texture as an SRV and writes the second as a UAV. A third, graphics pass samples that compute-produced second texture in a pixel shader and draws a fullscreen triangle into an off-screen render target. The state tracker records UAV → NON_PIXEL_SHADER_RESOURCE and PIXEL_SHADER_RESOURCE → COPY_SOURCE transitions plus UAV write-after-write ordering. All three outputs are copied to readback and 49,152 pixels are validated, including the source gradient, transformed compute output, and graphics-sampled output. The probe checks descriptor contiguity and retains backing resources. The compute fill shader path can be passed as the second argument when running from another working directory; the companion SRV/UAV and pixel-sampling shaders must remain beside it. This is a native D3D12 compute-to-graphics pipeline smoke test, not an Xbox shader translator or a GTA VI asset path. CI compiles the code but does not execute this GPU smoke; run it on the target Windows adapter with DXC installed. The descriptor translator checks typed UAV store support before creating each view.


`TiledResourceManager` queries `TiledResourcesTier` and per-format `D3D12_FORMAT_SUPPORT2_TILED` support before creating a reserved resource. Version 1 supports one-mip, single-slice 2D textures with standard (non-packed) tile grids. A bounded default-heap tile pool backs the virtual texture; `mapTile`/`unmapTile` handle single tiles, while `mapTileRect`/`unmapTileRect` map a rectangle in one `UpdateTileMappings` call. A rectangle may map to non-contiguous physical tile indices; the manager emits one heap range per physical slot. Tile slots are held in a pending-release list and become reusable only after the manager's DIRECT-queue fence completes. `copyTileFromBuffer`/`copyTileToBuffer` copy a single 64 KiB tile, while `copyTileRectFromBuffer`/`copyTileRectToBuffer` use one `CopyTiles` call for a rectangular region. The caller owns resource-state transitions: upload requires the tiled resource in COPY_DEST and the linear buffer in COPY_SOURCE; readback requires the tiled resource in COPY_SOURCE and the buffer in COPY_DEST. The queue supplied to the manager must also order all commands that use these textures, unless the caller supplies external synchronization.

Each mapped logical tile also tracks a priority, LRU touch clock, and last-use fence value from this manager's DIRECT queue. Call `markTileUsed(textureId,x,y,fenceValue)` after `signalQueueWork()` for every submission that may access a tile. `setTilePriority()` assigns a numeric importance (lower values are more disposable); changing priority does not refresh the LRU timestamp. `evictLeastRecentlyUsed(textureId,maxTiles,maximumPriority)` explicitly evicts eligible tiles in that texture, first by lower priority and then by oldest use, and refuses tiles whose recorded use fence has not completed. Eviction queues NULL mappings; physical tile slots remain pending until the returned mapping fence completes. The overload `evictLeastRecentlyUsed(maxTiles,maximumPriority)` performs the same selection globally across all registered textures. Because D3D12 `UpdateTileMappings` accepts one resource per call, the manager groups selected tiles by texture, submits one NULL-mapping update per resource, and signals one fence for the complete eviction set. Both overloads remain explicit caller-driven operations, not automatic Xbox paging. The caller must stop submitting new uses of the evicted logical tiles.

`--tiled-resource-smoke` creates a reserved 512×512 RGBA8 texture, maps a 2×1 tile rectangle in one update, uploads and reads back a 128 KiB region through single-tile and rectangle `CopyTiles` calls, compares every byte, checks overlap/partial-unmap rejection, verifies deferred tile-slot reuse (including batch unmap), tests queue-fence-protected eviction and priority filtering, then evicts low-priority tiles across two separate textures while preserving a high-priority tile. It finally destroys both textures and exercises eviction/re-residency of the tile heap. This GPU smoke test must be run on a Windows adapter/driver that supports tiled resources and the selected format. It does not upload GTA VI texture data or implement Xbox-specific texture layouts.

### D3D12 residency manager

`ResidencyManager` tracks registered `ID3D12Pageable` objects and their allocation sizes. `PlacedHeapArena::pageableHeap()` exposes its backing D3D12 heap as a pageable object, so the placed-resource heap can be registered directly. `makeResident()` re-queries DXGI's local-memory budget, keeps the configured safety margin, and evicts lower-priority/older registered objects until the requested allocation can fit. `markUsed(id, fence, value)` records the latest queue fence; an object cannot be evicted until that fence completes. `--residency-smoke` creates an 8 MiB placed heap with a live buffer allocation and checks that an in-flight object is protected, that it can be evicted after fence completion, and that it can be made resident again. The smoke test uses a CPU-signaled fence and is not a game workload. Callers must mark every GPU submission and must serialize fence changes between queues; the manager does not infer GPU use automatically.

### Guest GPU VA + fence-deferred resource retirement

`GpuVirtualAddressSpace::unmapAndRetire()` verifies that the guest mapping refers to the supplied placed allocation, removes the guest mapping, then queues the allocation for fence-deferred release. The caller must stop new GPU submissions for that mapping and signal the fence only after its final GPU use. The `--va-deferred-release-smoke` mode checks that address translation fails after unmap, the heap range remains unavailable before fence completion, and the range is reclaimed afterward. This is a CPU-signaled fence lifecycle test, not a guest GPU workload.

### Fence-deferred placed resource release

`PlacedAllocation::retireAfter(fence, value)` retains both the D3D12 resource and its heap range until `GetCompletedValue()` reaches the supplied fence value. Call `PlacedHeapArena::collectCompleted()` periodically to reclaim completed ranges. The caller is responsible for signaling the fence after the final GPU use; immediate `reset()` remains an immediate release and is only safe when no queued GPU work references the resource. If `GetCompletedValue()` reports the device-removed sentinel, the range is deliberately not recycled.

## Compile, pipeline and render smoke tests

Install Microsoft's DirectX Shader Compiler (DXC) and put dxc.exe on PATH, or set NULLVI_DXC_PATH to its full path. The diagnostic HLSL file contains a vertex and pixel shader. The commands below compile DXIL, create a graphics PSO, then submit a real draw and verify that non-clear pixels return from GPU readback:

~~~powershell
.\engine\nullvi\target\release\nullvi.exe compile-hlsl --source .\engine\native\shaders\diagnostic.hlsl --profile ps_6_0 --entry ps_main
.\engine\nullvi\target\release\nullvi.exe pipeline-smoke --source .\engine\native\shaders\diagnostic.hlsl
.\engine\nullvi\target\release\nullvi.exe render-smoke --source .\engine\native\shaders\diagnostic.hlsl
~~~

The render test validates our native HLSL-to-DXIL and D3D12 execution path. It does not render GTA VI or translate proprietary Xbox shader containers, RDNA 2 machine code or the game's shader metadata.


### NULL-VI guest descriptor wire format (v1)

The 32-byte little-endian record is an internal NULL-VI ABI, not Xbox/XG bytes:

| Offset | Size | Field |
|---:|---:|---|
| 0 | 4 | Magic `NVD1` |
| 4 | 2 | Version (`1`) |
| 6 | 1 | Kind (`1` SRV buffer, `2` UAV buffer, `3` SRV Texture2D, `4` UAV Texture2D, `5` SRV Texture3D, `6` UAV Texture3D) |
| 7 | 1 | Dimension (`1` buffer, `2` Texture2D, `3` Texture2DArray, `4` Texture3D) |
| 8 | 4 | Buffer: format (`0` structured, `1` R32 float, `2` R32 uint, `3` R32 sint, `4` R16 float, `5` R16 uint, `6` R8 uint). Texture: exact typed `DXGI_FORMAT` matching the registered resource |
| 12 | 4 | Registered resource ID |
| 16 | 4 | Buffer: first element. Texture: most detailed mip |
| 20 | 4 | Buffer: element count. Texture: mip count (Texture UAVs select exactly one mip) |
| 24 | 4 | Buffer: structure stride (zero for typed formats). Texture2D: plane slice (zero only). Texture2DArray: first array slice. Texture3D SRV: reserved zero. Texture3D UAV: first W slice |
| 28 | 4 | Buffer/Texture2D: reserved zero. Texture2DArray: array size. Texture3D SRV: reserved zero. Texture3D UAV: W-slice count |

Buffer SRV/UAV views are range-checked against the actual D3D12 buffer size; buffer UAV creation requires `D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS`. Texture2D and Texture2DArray SRV/UAV views accept non-MSAA textures and require the descriptor format to exactly match the registered resource format. Texture3D views require a true `TEXTURE3D` resource. SRVs reject resources created with `DENY_SHADER_RESOURCE`; UAVs require `ALLOW_UNORDERED_ACCESS`, a valid mip/W interval, and adapter support for typed UAV stores. An SRV selects a mip range, while a UAV selects exactly one mip. Texture3D state tracking is per mip subresource, not per W slice. These are host-side D3D12 views; they do not decode Xbox/XG texture descriptors or emulate Xbox tile swizzles.

## RTX 3050 Ti policy

The host reads DXGI's dynamic local-memory budget rather than assuming that the full 4 GiB physical VRAM is available to this process. It reports shared memory separately and never counts it as dedicated VRAM. A 24 GiB system-RAM configuration is not equivalent to 24 GiB of GPU memory.

## Not implemented yet

- Xbox GDK/kernel import resolution and title loader.
- Xbox GPU virtual-address/resource-heap virtualization for the game.
- RDNA 2/XG shader-container parsing and recompilation.
- Full D3D12 command-list, descriptor-heap and fence virtualization for the title.
- Audio, controller, storage and platform-service compatibility.
- An end-to-end GTA VI launch path using only the native host.

These are separate engineering milestones. The previously referenced external compatibility runtime is unavailable as of 2026-12-01 and is not part of the current build. NULL-VI's native D3D12 host remains an independently built hardware foundation; it does not presently load or run GTA VI.


### Fence-deferred descriptor slot release

`DescriptorAllocation` automatically retains backing resources written through SRV/UAV/RTV/DSV helpers. `retireAfter(fence, value)` moves this COM reference into the pending-release record along with the slot; `collectCompleted()` releases both only after the fence completes. Immediate `reset()` releases the resource reference and slot immediately, so it is only safe after the descriptor is no longer in GPU use. The address-only CBV overload and sampler descriptors have no backing-resource parameter; their referenced memory/object lifetime remains the caller's responsibility. Prefer the resource-aware CBV overload when the backing buffer is known. The `--descriptor-deferred-smoke` test releases the original resource reference, verifies that the descriptor keeps it alive before and after fence retirement, then checks slot reclamation and generation change after a CPU-signaled fence. This is a lifecycle test, not a GPU workload.

### D3D12 queue submission timeline

`GpuQueue` owns a command queue, fence and auto-reset event. `submit()` validates a non-empty command-list batch, serializes `ExecuteCommandLists` followed by `Signal`, and returns a monotonically increasing fence value for that exact queue order. `wait()`, `completedValue()` and `isComplete()` expose completion checks and detect the D3D12 device-removed fence sentinel. Queue submission and event waits are independently serialized. This is a host-side queue primitive; it does not yet translate Xbox queue packets, implement multi-queue ownership transfers, or replace the upstream runtime's synchronization model.


### Fence-retired D3D12 upload ring

`UploadRing` owns one persistently mapped D3D12 UPLOAD buffer allocated through `ResourceAllocator`, so the whole staging buffer is charged to the configured upload-memory budget instead of creating a committed resource for every small copy. Each slice is aligned and contiguous within the physical ring; alignment and wrap padding count against capacity. A slice is not reusable until it is retired against a fence submitted by the ring's owning `GpuQueue` and that fence completes. Reservations are reclaimed in FIFO allocation order, even when callers retire them out of order. Unsubmitted reservations can be cancelled. The CPU pointer is valid only while the ring lives and must not be written after retirement; the GPU virtual address can be used as a COPY_SOURCE in the usual D3D12 command path. The queue must outlive the ring, and every submitted slice must be retired before destruction; the ring waits for its last retired fence before unmapping and releasing the upload resource. This is a host staging allocator, not Xbox upload-heap semantics or a GTA VI streaming implementation.

### Upload ring integration with NVC1 and guest GPU virtual addresses

`--nvc1-upload-ring-smoke` integrates the persistent upload ring with the command processor rather than issuing a direct host-side copy. The probe reserves and fills three distinct 4 KiB slices, registers the upload-ring resource and destination as NVC1 resources, maps their ranges into the NULL-VI guest GPU virtual-address space, then records three `CopyBufferVa` packets in one NVC1 stream and one DIRECT-queue submission. The three destination ranges are copied to one READBACK resource; all 12,288 bytes are compared after the shared `GpuCommandContext` queue fence completes, and all three slices must be reclaimed by that fence. The probe first submits an earlier queue fence and verifies that the ring rejects it for the later copy submission; `UploadRing::retireBatch` validates all slice identities and the latest queue fence under the queue submission lock, then retires every reservation atomically; an invalid token leaves the complete batch untouched. The single-slice `retire` method delegates to the same path. `UploadRing` destruction waits for the queue's latest submitted fence before unmapping the shared upload resource. A malformed final packet is placed after a valid barrier in a negative stream; rejection must leave the earlier barrier unrecorded, validating whole-stream preflight. Upload buffers remain in D3D12 `GENERIC_READ`; NVC1 copy-source validation therefore accepts any tracked state that includes the `COPY_SOURCE` bit, while still requiring an exact `COPY_DEST` destination state. This is host-side NVC1 integration only, not Xbox guest VA semantics or title-loader support.

The CPU-only allocator tests cover alignment, wrap padding, full-ring rejection, FIFO behavior under out-of-order retirement, several slices sharing one fence, early-reuse prevention, cancellation, stale tokens and input validation. They run as part of the normal CTest suite and do not require a GPU.

The allocator now indexes active reservations by token for constant-average-time identity lookup and uses a hash set for near-linear duplicate detection in large retirement batches. CPU tests additionally cover non-power-of-two alignment across wrap, four concurrent allocation producers, unique/non-overlapping offsets, all-or-nothing shared-fence retirement, duplicate/empty/zero-token batches and cancelled reservations trapped behind an in-flight FIFO head. Its token index is updated as FIFO entries are reclaimed; the deque remains the source of allocation order.

`--upload-ring-smoke` writes a deterministic 4 KiB pattern into a 64 KiB upload ring, rejects an unsubmitted fence value, copies the slice to a default-heap buffer, transitions it to COPY_SOURCE, and reads it back through a READBACK buffer. It compares every byte, waits for the exact owning-queue fence and verifies that the retired slice restores the entire ring capacity. This is the GPU-backed proof path for the upload ring; CI compiles it but does not execute it on the target adapter.

### Unified GPU command context

`GpuCommandContext` now groups the native queue timeline with the per-subresource `ResourceStateTracker`. Its residency-use helper records the command context's own queue fence in `ResidencyManager`, and rejects fence values that were not submitted by that context. Its tile-use helper likewise validates the submission fence against the context's queue before forwarding the last-use mark to `TiledResourceManager`. The native host exposes `--queue-smoke` to submit an empty closed DIRECT command list and wait for its fence. This validates host queue submission and completion only; it does not execute Xbox guest command packets or implement guest queue semantics.

The context destructor drains its latest submitted fence before the state tracker releases its retained resource references. It can also retire a placed allocation or unmap a guest GPU-VA range using only a fence already submitted on that same context. The queue records its native command-list type and rejects mismatched command lists before ExecuteCommandLists; `--queue-smoke` checks that a COMPUTE list cannot be submitted to a DIRECT queue and that the rejected submission does not advance the fence timeline.


### Bounded queue fence waits

`GpuQueue::wait(value, timeoutMs)` waits for up to 30 seconds by default; callers may explicitly request `INFINITE`. After every event wake it re-reads the actual fence value and re-arms the event when needed. This prevents a delayed auto-reset event signal from a previous timed-out wait from being mistaken for completion of a later fence value. The method returns only after the requested fence is observed complete, or throws on timeout, device removal, or Win32 failure.


### Command-context-bound descriptor retirement

`GpuCommandContext::retireDescriptor(allocation, fenceValue)` accepts only a non-zero fence value already submitted by that context, then forwards the context's own queue fence to the descriptor allocation's deferred-release path. This prevents accidentally pairing a descriptor with an unrelated queue timeline. The `--queue-smoke` probe now checks that an unsubmitted fence is rejected without consuming the allocation, that a valid submission keeps the descriptor slot live while pending, and that the slot is reclaimed only after the submitted fence completes. This is a host-side lifecycle test; it does not model Xbox descriptor packets or guest queue semantics.

### Shared command-context timeline for tiled resources

TiledResourceManager now accepts an optional GpuQueue pointer in its constructor. Pass the address of context.queue() together with that queue's native ID3D12CommandQueue pointer to make tile-mapping fences share the GpuCommandContext timeline instead of creating a second fence. The manager retains native queue/fence COM references, but the GpuQueue pointer is non-owning: the command context must outlive the manager. GpuQueue::signal() inserts a fence point after previously enqueued queue work and advances the same monotonic timeline. In shared mode, markTileUsed() accepts a fence submitted through the shared queue, including a normal GpuCommandContext::submit() result. The existing constructor behavior remains available when the optional pointer is omitted. Do not concurrently interleave external queue submissions with UpdateTileMappings calls; callers must serialize mapping updates and command submission, and all uses of a tiled texture must remain ordered on this same DIRECT queue. This unifies host fence accounting; it does not implement Xbox guest queue packets or paging semantics.

### NVC1 guest command stream parser

NULL-VI now defines its own internal NVC1 command-stream ABI; this is not an Xbox command-buffer format. Its 16-byte header carries magic/version/header-size/command-count/payload-size fields. Each 24-byte packet accepts NOP, BarrierAll, Dispatch, CopyBuffer, and CopyBufferVa. CopyBuffer uses registered resource IDs and bounded 32-bit offsets; CopyBufferVa packs source and destination 64-bit guest virtual addresses plus a byte count. The parser rejects unknown opcodes/flags, invalid sizes, trailing or truncated data, zero addresses/IDs, and overflowing ranges. A dedicated CTest target exercises the parser. NVC1 is a NULL-VI-owned host ABI, not an Xbox packet format.

### NVC1 host command processor

GuestCommandProcessor maps decoded NVC1 guest resource IDs to host ID3D12Resource objects. Before recording a BarrierAll, it preflights the entire stream: every resource ID must exist and each packet's before-state must match ResourceStateTracker. D3D12 transition barriers are recorded only after all commands pass validation, preventing a later invalid packet from leaving a partially recorded stream. Queue submission and command-list lifetime remain caller-owned. This executes only the internal NVC1 format; Xbox packet decoding and real game command semantics are not implemented. The processor also exposes explicit guest buffer-address mapping/resolution backed by `GpuVirtualAddressSpace`; resource unregistration is refused while mappings remain. Placed allocations can be unmapped with fence-deferred retirement. `CopyBufferVa` resolves both 64-bit guest addresses through this map, retains the backing resources, checks mapped-range bounds and tracked COPY_SOURCE/COPY_DEST states, rejects same-resource copies, then records `CopyBufferRegion` with translated resource offsets. This is a host address-translation primitive only, not Xbox page-table semantics or Xbox GPUVA decoding.

### NVC1 CopyBuffer and CopyBufferVa execution

`CopyBuffer` identifies a source resource ID, destination resource ID, source offset, destination offset, and byte count. The parser rejects zero/equal resource IDs, zero byte counts, and 32-bit offset-range overflow. The command processor preflights both registered objects, requires buffer resources, checks both resource bounds, and requires the tracked states to be `COPY_SOURCE` and `COPY_DEST` before recording `ID3D12GraphicsCommandList::CopyBufferRegion`. `--nvc1-copy-smoke` uploads a deterministic 4 KiB pattern, maps source/destination buffers at distinct 64-bit guest VAs, records a `CopyBufferVa` packet through the NVC1 processor, first verifies that a range crossing the destination mapping is rejected, then reads the destination back and compares every byte. This is a host D3D12 copy primitive, not Xbox packet semantics.

`CopyBufferVa` uses the packet dwords as source VA low/high, destination VA low/high, and byte count. The processor resolves both addresses via `GpuVirtualAddressSpace`; a cross-mapping access is rejected by the resolver. Same-resource copies are currently rejected to avoid ambiguous/overlapping D3D12 copy regions. The VA smoke path exercises the 64-bit address translation and GPU readback end to end.

### NVC1 compute Dispatch

NVC1 packet size is now 24 bytes and the ABI adds a `Dispatch` opcode. The packet carries a pipeline ID and X/Y/Z thread-group dimensions; the parser rejects zero IDs/dimensions and group counts above 65535 on any axis. `GuestCommandProcessor` binds the compute pipeline ID to a D3D12 PSO, root signature, shader-visible CBV/SRV/UAV descriptor heap, and GPU descriptor-table handle. Dispatch records `SetDescriptorHeaps`, `SetComputeRootSignature`, `SetPipelineState`, `SetComputeRootDescriptorTable(0)`, and `Dispatch`. This registration path requires root parameter 0 to be a descriptor table. Descriptor-content/resource lifetime during GPU execution, resource barriers, and queue submission remain caller responsibilities. This is the internal NVC1 format, not Xbox GPU packet decoding.


The structured-buffer UAV smoke resolves its descriptor through a mapped guest GPU virtual address, validates the full element range against that mapping, and rejects an overrun before allocating a descriptor. The translated view targets the mapped host D3D12 buffer; NVD1 remains a NULL-VI-owned host ABI, not an Xbox descriptor format.


Buffer descriptor tables: `GuestDescriptorTable::createBufferViewTable()` translates 1–64 NVD1 buffer SRV/UAV descriptors into one contiguous shader-visible CBV/SRV/UAV range. It validates every resource ID, buffer dimension, element range, stride/format and UAV resource flag before reserving any descriptor slots. This is an internal host-side descriptor-table utility; it does not parse Xbox descriptor memory.


The buffer compute smoke now exercises two sequential NVC1 dispatches. Pass 1 reads the upload buffer as structured SRV t0 and writes the transformed 1,024-element intermediate buffer A as UAV u0. After a UAV barrier, A transitions to NON_PIXEL_SHADER_RESOURCE. Pass 2 reads A as SRV t0 and writes buffer B as UAV u0, then transitions both outputs to COPY_SOURCE for readback. Two separate contiguous two-entry descriptor tables and two compute PSOs are registered with the command processor. The test checks both outputs against CPU formulas, verifies descriptor-table adjacency, and retires all four descriptors only after the submission fence completes. This is a host D3D12 two-pass dataflow test, not Xbox GPU packet semantics.


Compute pipeline registration can now declare the NVC1 resources it reads and writes. Before a Dispatch is recorded, the command processor resolves every declared resource ID and checks the tracked state: shader reads require the NON_PIXEL_SHADER_RESOURCE bit (so compatible read-only combinations such as GENERIC_READ are accepted), while unordered writes require the exact UNORDERED_ACCESS state. Missing IDs, invalid access declarations, duplicate resource declarations, or mismatched states reject the dispatch during full preflight, before any native command from that stream is emitted. The pipeline binding retains the declared host resources while it remains registered. This metadata is explicitly supplied by the host; it is not inferred from Xbox shader bytecode or Xbox descriptors.

The two-pass buffer smoke declares input SRV + intermediate UAV for pass one, then intermediate SRV + output UAV for pass two. It deliberately attempts each dispatch once with its output buffer in COMMON state and verifies that both are rejected before recording; after the expected state transitions, both dispatches execute and the two readbacks are checked. This validates host-side access metadata and state preflight, not automatic Xbox shader reflection.


NVC1 pipeline registration now also checks descriptor dimension against the actual registered D3D12 object: Buffer metadata must resolve to a buffer resource, while Texture2D metadata must resolve to a single-slice, non-MSAA typed 2D texture. A negative probe deliberately makes DXC reflection and descriptor metadata agree on Texture2D while leaving the registered host object as a buffer; registration must still reject it. This closes a host-side metadata gap, but it does not prove that opaque descriptor heap contents match the metadata.

Compute pipeline bindings now also carry the ordered resource identity of each descriptor-table slot. The buffer smoke derives these identities by decoding the exact NVD1 wire descriptors used to create the native SRV/UAV descriptors. Registration checks that each slot's resource ID and read/write role match the pipeline's declared resource-access entry; mismatched table metadata is rejected before the pipeline is inserted. The probe includes a deliberate mismatch case and verifies that no pipeline registration is left behind. This is a host-side consistency check over the NVD1 source metadata: D3D12 descriptor contents are opaque and are not read back from the native heap, and shader register reflection is not yet connected to this metadata.


Pipeline registration additionally validates the GPU descriptor-table start handle against the actual shader-visible heap: it must be descriptor-aligned, start inside the heap, and leave enough slots for all declared descriptor bindings. The smoke test supplies a handle exactly at the heap end and verifies that registration rejects it without adding a pipeline. This bounds check validates the host-provided table range; it does not inspect opaque native descriptor contents.


The compute descriptor metadata now records each slot's shader register, register space, and descriptor dimension (buffer, Texture2D, Texture2DArray, or Texture3D). Registration compares those fields against DXC's reflected binding table before accepting the pipeline. It enforces the current root-table ABI: register space 0, consecutive SRV slots beginning at t0 before any UAV slots, and consecutive UAV slots beginning at u0. Negative smoke cases reject a wrong t-register and a Texture2D descriptor supplied for a reflected buffer resource. This validates the declared host table layout against DXC reflection of the compiled HLSL shader; it still does not decode Xbox shader binaries. Typed NVD1 buffer views also carry their wire format into pipeline registration. Exact scalar mappings currently cover R32_FLOAT/R32_UINT/R32_SINT/R16_FLOAT/R16_UINT/R8_UINT against DXC `f32`/`u32`/`i32`/`f16`/`u16`/`u8` reflection tokens. Structured buffers are deliberately not assigned an inferred scalar type because the current NVD1 structured format stores stride only. The buffer GPU smoke now also creates real R32_UINT SRV/UAV descriptors from NVD1 wire records, compiles a `Buffer<uint>` / `RWBuffer<uint>` compute shader, validates DXC's `u32` reflection against both typed views, dispatches 1,024 elements, and checks the readback values. This is the positive typed-buffer path; it complements the deliberately corrupted-metadata negative case. It is a D3D12 host smoke test and has not yet been reported as run on the target RTX 3050 Ti. Texture component-format validation is now conservative and limited to an explicit DXGI whitelist. NVC1 pipeline registration checks that each Texture2D descriptor's wire format exactly matches the registered host resource format, then compares the DXC-reflected numeric class with the format interpretation: UNORM/SNORM and floating formats require a float shader resource, `*_UINT` formats require an unsigned-integer shader resource, and `*_SINT` formats require a signed-integer shader resource. The current whitelist covers common R/RG/RGBA 8-, 16-, and 32-bit formats; packed, depth/stencil, typeless, compressed, planar, and other unlisted formats are rejected rather than guessed. An `R8G8B8A8_UNORM` texture is correctly compatible with `Texture2D<float4>` because UNORM sampling/load yields normalized floating-point values. The Texture2D smoke now registers its mixed SRV/UAV table with NVC1 using the compiled shader's DXC reflection and includes a negative test that mutates the reflected SRV numeric class to `u32`; registration must reject it before command recording. This validates only the host D3D12/HLSL path, not Xbox format swizzles, channel remapping, packed layouts, or GTA VI texture semantics. At descriptor creation time, the Texture2D SRV paths additionally query `D3D12_FEATURE_FORMAT_SUPPORT` and require 2D texture plus shader-load support for the `Texture2D.Load` host shaders. The single-view and mixed-view Texture2D UAV paths require 2D texture support, typed UAV view support, and typed UAV store support. This is adapter capability validation, not a proof that the game's original Xbox format semantics or channel interpretation have been reproduced.

### Texture3D multi-mip smoke

`--texture-3d-mip-smoke` creates a 16x16x8 Texture3D resource with its complete five-level mip chain (16x16x8, 8x8x4, 4x4x2, 2x2x1, 1x1x1). It creates a per-mip UAV for a deterministic compute fill, then a one-mip SRV plus destination UAV table for each mip copy. NVC1 transitions each mip independently and dispatch preflight checks the mip selected by the Texture3D descriptor. A negative regression case transitions only mip 0 and verifies that a dispatch targeting mip 1 is rejected. Each destination mip is copied to its own readback buffer and every voxel is compared with the expected channel-swizzled value. The return count for this fixed volume is 2,341 verified voxels. This is a host D3D12 test path; the command must still be run on the target RTX 3050 Ti to establish actual hardware execution.

### DXC resource reflection

`ShaderCompiler` now asks DXC to emit both the DXIL object (`-Fo`) and its compiler assembly listing (`-Fc`). The listing's `Resource Bindings` table is parsed into resource name/type/format/dimension, register class (`b`, `t`, `u`, `s`), register index, register space, and binding count. The reflection output is cached alongside the DXIL; the cache namespace was bumped so older bytecode-only entries cannot be mistaken for reflected results. Parser tests cover tables with and without the DXC internal-ID column, all four register classes, register spaces, and malformed rows. This is DXC's HLSL/DXIL reflection listing for the supplied host shader; it does not decode Xbox shader containers, prove game shader semantics, or translate Xbox shaders.


Compute PSO creation now compares DXC-reflected bindings with the root signature before creating the native pipeline: SRV ranges must exactly cover the configured t0-based range, UAV ranges the configured u0-based range, register space must be zero, ranges cannot overlap, and unexpected CBV/sampler bindings are rejected. The texture-sampling graphics probe also requires an empty vertex-stage resource table and exactly its declared pixel-stage SRV range. This catches mismatches between the actual compiled host shader and the host-created root table; it still says nothing about GTA VI's proprietary shader binaries.


The reflection parser follows DXC's documented listing layout, including the lowercase `Resource bindings:` heading and the distinction between DXC's internal resource `ID` column and the actual `HLSL Bind` register column. Compute pipeline objects retain the parsed reflection records. NVC1 registration now requires those records and compares their expanded SRV/UAV register slots against the ordered NVD1 descriptor identities; a mismatched register, register space, resource class, or descriptor count rejects registration before the pipeline is inserted. A negative smoke case deliberately changes the reflected SRV from t0 to t1 and expects rejection. This validates host-side shader/descriptor consistency, not any proprietary Xbox shader format.
