#pragma once
#include "nullvi/shader_compiler.hpp"
#include <d3d12.h>
#include <filesystem>
#include <cstdint>
#include <wrl/client.h>

namespace nullvi {
struct DiagnosticPipeline {
    Microsoft::WRL::ComPtr<ID3D12RootSignature> rootSignature;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> state;
};

struct UavComputePipeline {
    Microsoft::WRL::ComPtr<ID3D12RootSignature> rootSignature;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> state;
};

// Creates a compute PSO with one root descriptor table spanning UAV registers u0..uN-1.
UavComputePipeline createUavComputePipeline(
    ID3D12Device* device,
    const ShaderCompiler& compiler,
    const std::filesystem::path& source,
    const std::wstring& entryPoint = L"cs_main",
    const std::wstring& targetProfile = L"cs_6_0",
    std::uint32_t uavDescriptorCount = 1);

// Compiles a caller-provided HLSL vertex/pixel pair and creates a D3D12 PSO.
DiagnosticPipeline createDiagnosticPipeline(
    ID3D12Device* device,
    const ShaderCompiler& compiler,
    const std::filesystem::path& source);
}
