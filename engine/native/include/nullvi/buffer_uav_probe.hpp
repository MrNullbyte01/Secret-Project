#pragma once

#include <d3d12.h>
#include <cstdint>
#include <filesystem>

namespace nullvi {

// Executes one NVC1 Dispatch writing two translated structured-buffer UAVs,
// reads back both buffers, and returns the total verified uint32 value count.
std::uint64_t runBufferUavComputeSmoke(
    ID3D12Device* device,
    const std::filesystem::path& shaderSource);

} // namespace nullvi
