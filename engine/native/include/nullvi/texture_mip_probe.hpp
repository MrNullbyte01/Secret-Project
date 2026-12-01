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

// Exercises 2D-array slice/mip descriptor translation, per-subresource
// NVC1 state validation, compute dispatch, and six-subresource readback.
std::uint64_t runTexture2DArraySubresourceSmoke(
    ID3D12Device* device,
    const std::filesystem::path& shaderSource);


} // namespace nullvi
