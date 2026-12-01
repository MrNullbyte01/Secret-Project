#pragma once

#include <d3d12.h>
#include <cstdint>
#include <filesystem>

namespace nullvi {

// Exercises Texture3D SRV/UAV translation, NVC1 mip-state validation,
// volume compute fill, SRV-to-UAV copy, and complete voxel readback.
std::uint64_t runTexture3DSmoke(
    ID3D12Device* device,
    const std::filesystem::path& shaderSource);

} // namespace nullvi
