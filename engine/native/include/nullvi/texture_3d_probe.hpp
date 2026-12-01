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

// Validates all five mip subresources of a 16x16x8 Texture3D resource,
// including per-mip NVC1 state checks and SRV-to-UAV readback.
std::uint64_t runTexture3DMipSmoke(
    ID3D12Device* device,
    const std::filesystem::path& shaderSource);

} // namespace nullvi
