#pragma once

#include <d3d12.h>
#include <cstdint>
#include <filesystem>

namespace nullvi {

// Exercises independent per-mip UAV views and NVC1 subresource barriers,
// then validates every RGBA8 texel from a four-mip readback.
std::uint64_t runTextureMipSubresourceSmoke(
    ID3D12Device* device,
    const std::filesystem::path& shaderSource);

} // namespace nullvi
