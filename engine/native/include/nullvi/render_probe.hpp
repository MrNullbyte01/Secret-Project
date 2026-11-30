#pragma once
#include <d3d12.h>
#include <cstdint>
#include <filesystem>

namespace nullvi {
// Executes a diagnostic triangle into a small off-screen texture, reads the
// result back from the GPU and counts non-clear pixels.
std::uint64_t renderDiagnosticTriangle(
    ID3D12Device* device,
    const std::filesystem::path& source);
}
