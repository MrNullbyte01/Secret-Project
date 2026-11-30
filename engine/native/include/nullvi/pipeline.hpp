#pragma once
#include "nullvi/shader_compiler.hpp"
#include <d3d12.h>
#include <filesystem>
#include <wrl/client.h>

namespace nullvi {
struct DiagnosticPipeline {
    Microsoft::WRL::ComPtr<ID3D12RootSignature> rootSignature;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> state;
};

// Compiles a caller-provided HLSL vertex/pixel pair and creates a D3D12 PSO.
DiagnosticPipeline createDiagnosticPipeline(
    ID3D12Device* device,
    const ShaderCompiler& compiler,
    const std::filesystem::path& source);
}
