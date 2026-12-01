#pragma once

#include <d3d12.h>
#include <cstdint>
#include <filesystem>

namespace nullvi {

// Dispatches a deterministic 128x128 Texture2D UAV fill, copies it back,
// and validates every RGBA8 pixel. Returns the number of verified pixels.
std::uint64_t runTextureUavComputeSmoke(
    ID3D12Device* device,
    const std::filesystem::path& shaderSource);

} // namespace nullvi
