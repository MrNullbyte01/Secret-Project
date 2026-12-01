#pragma once
#include "nullvi/shader_compiler.hpp"
#include <d3d12.h>
#include <filesystem>
#include <cstdint>
#include <vector>
#include <wrl/client.h>

namespace nullvi {
struct DiagnosticPipeline {
    Microsoft::WRL::ComPtr<ID3D12RootSignature> rootSignature;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> state;
};

struct UavComputePipeline {
    Microsoft::WRL::ComPtr<ID3D12RootSignature> rootSignature;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> state;
    std::vector<ShaderResourceBinding> reflectedBindings;
};

struct TextureViewComputePipeline {
    Microsoft::WRL::ComPtr<ID3D12RootSignature> rootSignature;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> state;
    std::vector<ShaderResourceBinding> reflectedBindings;
};

// Creates a fullscreen graphics PSO that samples Texture2D SRV t0.
DiagnosticPipeline createTextureSampleGraphicsPipeline(
    ID3D12Device* device,
    const ShaderCompiler& compiler,
    const std::filesystem::path& source);

// Creates a compute PSO with one root descriptor table spanning UAV registers u0..uN-1.
UavComputePipeline createUavComputePipeline(
    ID3D12Device* device,
    const ShaderCompiler& compiler,
    const std::filesystem::path& source,
    const std::wstring& entryPoint = L"cs_main",
    const std::wstring& targetProfile = L"cs_6_0",
    std::uint32_t uavDescriptorCount = 1);

// Creates one compute descriptor table with SRV t0..tN-1 followed by UAV u0..uM-1.
TextureViewComputePipeline createTextureViewComputePipeline(
    ID3D12Device* device,
    const ShaderCompiler& compiler,
    const std::filesystem::path& source,
    std::uint32_t srvDescriptorCount = 1,
    std::uint32_t uavDescriptorCount = 1,
    const std::wstring& entryPoint = L"cs_main",
    const std::wstring& targetProfile = L"cs_6_0");

// Compiles a caller-provided HLSL vertex/pixel pair and creates a D3D12 PSO.
DiagnosticPipeline createDiagnosticPipeline(
    ID3D12Device* device,
    const ShaderCompiler& compiler,
    const std::filesystem::path& source);
}
