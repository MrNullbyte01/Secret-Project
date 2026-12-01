#pragma once

#include <d3d12.h>
#include <cstdint>
#include <filesystem>

namespace nullvi {

// Executes an NVC1 Dispatch against a translated structured-buffer UAV,
// reads back all elements, and returns the number of verified uint32 values.
std::uint64_t runBufferUavComputeSmoke(
    ID3D12Device* device,
    const std::filesystem::path& shaderSource);

} // namespace nullvi
