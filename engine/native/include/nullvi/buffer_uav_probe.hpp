#pragma once

#include <d3d12.h>
#include <cstdint>
#include <filesystem>

namespace nullvi {

// Executes an NVC1 Dispatch that reads one structured-buffer SRV and writes two
// structured-buffer UAVs, reads back both outputs, and returns verified values.
std::uint64_t runBufferUavComputeSmoke(
    ID3D12Device* device,
    const std::filesystem::path& shaderSource);

} // namespace nullvi
