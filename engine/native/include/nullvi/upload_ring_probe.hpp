#pragma once

#include "nullvi/memory_policy.hpp"
#include <d3d12.h>
#include <dxgi1_6.h>
#include <cstdint>

namespace nullvi {

// Exercises UploadRing -> guest GPU VA -> NVC1 CopyBufferVa -> D3D12
// readback on one GpuCommandContext queue timeline.
std::uint64_t runNvc1UploadRingSmoke(
    ID3D12Device* device, IDXGIAdapter3* adapter,
    const MemoryPlan& memoryPlan);

} // namespace nullvi
