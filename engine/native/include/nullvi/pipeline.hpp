#pragma once
#include "nullvi/shader_compiler.hpp"
#include <d3d12.h>
#include <filesystem>
#include <wrl/client.h>

namespace nullvi {
// Compiles a small caller-provided HLSL vertex/pixel pair and creates a real
// D3D12 graphics PSO. It is a driver/pipeline smoke test, not Xbox translation.
Microsoft::WRL::ComPtr<ID3D12PipelineState> createDiagnosticPipeline(
    ID3D12Device* device,
    const ShaderCompiler& compiler,
    const std::filesystem::path& source);
}
