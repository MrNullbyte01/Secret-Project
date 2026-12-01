#include "nullvi/pipeline.hpp"
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

namespace nullvi {
namespace {
std::vector<char> readBinary(const std::filesystem::path& path) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        throw std::runtime_error("Cannot read compiled DXIL: " + path.string());
    }
    return {std::istreambuf_iterator<char>(stream),
            std::istreambuf_iterator<char>()};
}

void validateComputeBindings(const std::vector<ShaderResourceBinding>& bindings,
                              std::uint32_t expectedSrvs,
                              std::uint32_t expectedUavs) {
    std::vector<bool> srvs(expectedSrvs, false);
    std::vector<bool> uavs(expectedUavs, false);
    for (const auto& binding : bindings) {
        if (binding.registerSpace != 0 || binding.count == 0)
            throw std::runtime_error("DXIL resource binding uses an unsupported register space or empty range");
        std::vector<bool>* slots = nullptr;
        if (binding.registerClass == ShaderRegisterClass::ShaderResource) slots = &srvs;
        else if (binding.registerClass == ShaderRegisterClass::UnorderedAccess) slots = &uavs;
        else throw std::runtime_error("Compute root signature does not expose reflected CBV or sampler bindings");

        if (binding.shaderRegister > slots->size() ||
            binding.count > slots->size() - binding.shaderRegister)
            throw std::runtime_error("DXIL resource binding exceeds the compute root descriptor table");
        for (std::uint32_t i = 0; i < binding.count; ++i) {
            const bool occupied = (*slots)[binding.shaderRegister + i];
            if (occupied) throw std::runtime_error("DXIL resource bindings overlap");
            (*slots)[binding.shaderRegister + i] = true;
        }
    }
    for (const bool present : srvs)
        if (!present) throw std::runtime_error("DXIL SRV reflection does not match the compute root signature");
    for (const bool present : uavs)
        if (!present) throw std::runtime_error("DXIL UAV reflection does not match the compute root signature");
}

void initializeBlend(D3D12_BLEND_DESC& blend) {
    blend.AlphaToCoverageEnable = FALSE;
    blend.IndependentBlendEnable = FALSE;
    auto& target = blend.RenderTarget[0];
    target.BlendEnable = FALSE;
    target.LogicOpEnable = FALSE;
    target.SrcBlend = D3D12_BLEND_ONE;
    target.DestBlend = D3D12_BLEND_ZERO;
    target.BlendOp = D3D12_BLEND_OP_ADD;
    target.SrcBlendAlpha = D3D12_BLEND_ONE;
    target.DestBlendAlpha = D3D12_BLEND_ZERO;
    target.BlendOpAlpha = D3D12_BLEND_OP_ADD;
    target.LogicOp = D3D12_LOGIC_OP_NOOP;
    target.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
}

void initializeRasterizer(D3D12_RASTERIZER_DESC& rasterizer) {
    rasterizer.FillMode = D3D12_FILL_MODE_SOLID;
    rasterizer.CullMode = D3D12_CULL_MODE_NONE;
    rasterizer.FrontCounterClockwise = FALSE;
    rasterizer.DepthBias = D3D12_DEFAULT_DEPTH_BIAS;
    rasterizer.DepthBiasClamp = D3D12_DEFAULT_DEPTH_BIAS_CLAMP;
    rasterizer.SlopeScaledDepthBias = D3D12_DEFAULT_SLOPE_SCALED_DEPTH_BIAS;
    rasterizer.DepthClipEnable = TRUE;
    rasterizer.MultisampleEnable = FALSE;
    rasterizer.AntialiasedLineEnable = FALSE;
    rasterizer.ForcedSampleCount = 0;
    rasterizer.ConservativeRaster =
        D3D12_CONSERVATIVE_RASTERIZATION_MODE_OFF;
}

void initializeDepthStencil(D3D12_DEPTH_STENCIL_DESC& depth) {
    depth.DepthEnable = FALSE;
    depth.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
    depth.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
    depth.StencilEnable = FALSE;
    depth.StencilReadMask = D3D12_DEFAULT_STENCIL_READ_MASK;
    depth.StencilWriteMask = D3D12_DEFAULT_STENCIL_WRITE_MASK;
    depth.FrontFace = {
        D3D12_STENCIL_OP_KEEP,
        D3D12_STENCIL_OP_KEEP,
        D3D12_STENCIL_OP_KEEP,
        D3D12_COMPARISON_FUNC_ALWAYS
    };
    depth.BackFace = depth.FrontFace;
}
}

UavComputePipeline createUavComputePipeline(
    ID3D12Device* device,
    const ShaderCompiler& compiler,
    const std::filesystem::path& source,
    const std::wstring& entryPoint,
    const std::wstring& targetProfile,
    std::uint32_t uavDescriptorCount) {
    if (!device) {
        throw std::invalid_argument("D3D12 device pointer is null");
    }

    if (uavDescriptorCount == 0 || uavDescriptorCount > 64) {
        throw std::invalid_argument(
            "Compute root UAV descriptor count must be between 1 and 64.");
    }

    const auto compiled = compiler.compile(source, entryPoint, targetProfile);
    validateComputeBindings(compiled.resources, 0, uavDescriptorCount);
    const auto shaderBytes = readBinary(compiled.bytecode);

    D3D12_DESCRIPTOR_RANGE uavRange{};
    uavRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
    uavRange.NumDescriptors = uavDescriptorCount;
    uavRange.BaseShaderRegister = 0;
    uavRange.RegisterSpace = 0;
    uavRange.OffsetInDescriptorsFromTableStart =
        D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

    D3D12_ROOT_PARAMETER rootParameter{};
    rootParameter.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    rootParameter.DescriptorTable.NumDescriptorRanges = 1;
    rootParameter.DescriptorTable.pDescriptorRanges = &uavRange;
    rootParameter.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    D3D12_ROOT_SIGNATURE_DESC rootDesc{};
    rootDesc.NumParameters = 1;
    rootDesc.pParameters = &rootParameter;
    rootDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_NONE;

    Microsoft::WRL::ComPtr<ID3DBlob> serializedRoot;
    Microsoft::WRL::ComPtr<ID3DBlob> errors;
    HRESULT hr = D3D12SerializeRootSignature(
        &rootDesc, D3D_ROOT_SIGNATURE_VERSION_1,
        &serializedRoot, &errors);
    if (FAILED(hr)) {
        const std::string detail = errors
            ? std::string(static_cast<const char*>(errors->GetBufferPointer()),
                          errors->GetBufferSize())
            : std::string("no serializer diagnostics");
        throw std::runtime_error(
            "D3D12SerializeRootSignature(compute UAV) failed: " + detail);
    }

    Microsoft::WRL::ComPtr<ID3D12RootSignature> root;
    hr = device->CreateRootSignature(
        0, serializedRoot->GetBufferPointer(),
        serializedRoot->GetBufferSize(), IID_PPV_ARGS(&root));
    if (FAILED(hr)) {
        throw std::runtime_error(
            "CreateRootSignature(compute UAV) failed (HRESULT " +
            std::to_string(static_cast<unsigned long>(hr)) + ")");
    }

    D3D12_COMPUTE_PIPELINE_STATE_DESC description{};
    description.pRootSignature = root.Get();
    description.CS = {shaderBytes.data(), shaderBytes.size()};
    description.NodeMask = 0;
    description.Flags = D3D12_PIPELINE_STATE_FLAG_NONE;

    Microsoft::WRL::ComPtr<ID3D12PipelineState> state;
    hr = device->CreateComputePipelineState(
        &description, IID_PPV_ARGS(&state));
    if (FAILED(hr)) {
        throw std::runtime_error(
            "CreateComputePipelineState failed (HRESULT " +
            std::to_string(static_cast<unsigned long>(hr)) + ")");
    }
    return {root, state, compiled.resources};
}

TextureViewComputePipeline createTextureViewComputePipeline(
    ID3D12Device* device,
    const ShaderCompiler& compiler,
    const std::filesystem::path& source,
    std::uint32_t srvDescriptorCount,
    std::uint32_t uavDescriptorCount,
    const std::wstring& entryPoint,
    const std::wstring& targetProfile) {
    if (!device) {
        throw std::invalid_argument("D3D12 device pointer is null");
    }
    if (srvDescriptorCount == 0 || uavDescriptorCount == 0 ||
        srvDescriptorCount > 64 || uavDescriptorCount > 64 ||
        srvDescriptorCount + uavDescriptorCount > 64) {
        throw std::invalid_argument(
            "Mixed compute descriptor table requires 1..64 SRVs and UAVs, with 64 total maximum.");
    }

    const auto compiled = compiler.compile(source, entryPoint, targetProfile);
    validateComputeBindings(compiled.resources, srvDescriptorCount, uavDescriptorCount);
    const auto shaderBytes = readBinary(compiled.bytecode);

    D3D12_DESCRIPTOR_RANGE ranges[2]{};
    ranges[0].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    ranges[0].NumDescriptors = srvDescriptorCount;
    ranges[0].BaseShaderRegister = 0;
    ranges[0].RegisterSpace = 0;
    ranges[0].OffsetInDescriptorsFromTableStart =
        D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;
    ranges[1].RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
    ranges[1].NumDescriptors = uavDescriptorCount;
    ranges[1].BaseShaderRegister = 0;
    ranges[1].RegisterSpace = 0;
    ranges[1].OffsetInDescriptorsFromTableStart =
        D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

    D3D12_ROOT_PARAMETER parameter{};
    parameter.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    parameter.DescriptorTable.NumDescriptorRanges = 2;
    parameter.DescriptorTable.pDescriptorRanges = ranges;
    parameter.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    D3D12_ROOT_SIGNATURE_DESC rootDesc{};
    rootDesc.NumParameters = 1;
    rootDesc.pParameters = &parameter;
    rootDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_NONE;

    Microsoft::WRL::ComPtr<ID3DBlob> serializedRoot;
    Microsoft::WRL::ComPtr<ID3DBlob> errors;
    HRESULT hr = D3D12SerializeRootSignature(
        &rootDesc, D3D_ROOT_SIGNATURE_VERSION_1,
        &serializedRoot, &errors);
    if (FAILED(hr)) {
        const std::string detail = errors
            ? std::string(static_cast<const char*>(errors->GetBufferPointer()),
                          errors->GetBufferSize())
            : std::string("no serializer diagnostics");
        throw std::runtime_error(
            "D3D12SerializeRootSignature(mixed SRV/UAV) failed: " + detail);
    }

    Microsoft::WRL::ComPtr<ID3D12RootSignature> root;
    hr = device->CreateRootSignature(
        0, serializedRoot->GetBufferPointer(),
        serializedRoot->GetBufferSize(), IID_PPV_ARGS(&root));
    if (FAILED(hr)) {
        throw std::runtime_error(
            "CreateRootSignature(mixed SRV/UAV) failed (HRESULT " +
            std::to_string(static_cast<unsigned long>(hr)) + ")");
    }

    D3D12_COMPUTE_PIPELINE_STATE_DESC description{};
    description.pRootSignature = root.Get();
    description.CS = {shaderBytes.data(), shaderBytes.size()};
    description.NodeMask = 0;
    description.Flags = D3D12_PIPELINE_STATE_FLAG_NONE;

    Microsoft::WRL::ComPtr<ID3D12PipelineState> state;
    hr = device->CreateComputePipelineState(
        &description, IID_PPV_ARGS(&state));
    if (FAILED(hr)) {
        throw std::runtime_error(
            "CreateComputePipelineState(mixed SRV/UAV) failed (HRESULT " +
            std::to_string(static_cast<unsigned long>(hr)) + ")");
    }
    return {root, state, compiled.resources};
}


DiagnosticPipeline createTextureSampleGraphicsPipeline(
    ID3D12Device* device,
    const ShaderCompiler& compiler,
    const std::filesystem::path& source) {
    if (!device) {
        throw std::invalid_argument("D3D12 device pointer is null");
    }

    const auto vertex = compiler.compile(source, L"vs_main", L"vs_6_0");
    const auto pixel = compiler.compile(source, L"ps_main", L"ps_6_0");
    validateComputeBindings(vertex.resources, 0, 0);
    validateComputeBindings(pixel.resources, 1, 0);
    const auto vertexBytes = readBinary(vertex.bytecode);
    const auto pixelBytes = readBinary(pixel.bytecode);

    D3D12_DESCRIPTOR_RANGE srvRange{};
    srvRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    srvRange.NumDescriptors = 1;
    srvRange.BaseShaderRegister = 0;
    srvRange.RegisterSpace = 0;
    srvRange.OffsetInDescriptorsFromTableStart =
        D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

    D3D12_ROOT_PARAMETER parameter{};
    parameter.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    parameter.DescriptorTable.NumDescriptorRanges = 1;
    parameter.DescriptorTable.pDescriptorRanges = &srvRange;
    parameter.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    D3D12_ROOT_SIGNATURE_DESC rootDesc{};
    rootDesc.NumParameters = 1;
    rootDesc.pParameters = &parameter;
    rootDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_NONE;

    Microsoft::WRL::ComPtr<ID3DBlob> serializedRoot;
    Microsoft::WRL::ComPtr<ID3DBlob> errors;
    HRESULT hr = D3D12SerializeRootSignature(
        &rootDesc, D3D_ROOT_SIGNATURE_VERSION_1,
        &serializedRoot, &errors);
    if (FAILED(hr)) {
        const std::string detail = errors
            ? std::string(static_cast<const char*>(errors->GetBufferPointer()),
                          errors->GetBufferSize())
            : std::string("no serializer diagnostics");
        throw std::runtime_error(
            "D3D12SerializeRootSignature(texture sample) failed: " + detail);
    }

    Microsoft::WRL::ComPtr<ID3D12RootSignature> root;
    hr = device->CreateRootSignature(
        0, serializedRoot->GetBufferPointer(),
        serializedRoot->GetBufferSize(), IID_PPV_ARGS(&root));
    if (FAILED(hr)) {
        throw std::runtime_error(
            "CreateRootSignature(texture sample) failed (HRESULT " +
            std::to_string(static_cast<unsigned long>(hr)) + ")");
    }

    D3D12_GRAPHICS_PIPELINE_STATE_DESC description{};
    description.pRootSignature = root.Get();
    description.VS = {vertexBytes.data(), vertexBytes.size()};
    description.PS = {pixelBytes.data(), pixelBytes.size()};
    initializeBlend(description.BlendState);
    description.SampleMask = 0xffffffffu;
    initializeRasterizer(description.RasterizerState);
    initializeDepthStencil(description.DepthStencilState);
    description.InputLayout = {nullptr, 0};
    description.PrimitiveTopologyType =
        D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    description.NumRenderTargets = 1;
    description.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
    description.DSVFormat = DXGI_FORMAT_UNKNOWN;
    description.SampleDesc.Count = 1;
    description.SampleDesc.Quality = 0;

    Microsoft::WRL::ComPtr<ID3D12PipelineState> state;
    hr = device->CreateGraphicsPipelineState(
        &description, IID_PPV_ARGS(&state));
    if (FAILED(hr)) {
        throw std::runtime_error(
            "CreateGraphicsPipelineState(texture sample) failed (HRESULT " +
            std::to_string(static_cast<unsigned long>(hr)) + ")");
    }
    return {root, state};
}

DiagnosticPipeline createDiagnosticPipeline(
    ID3D12Device* device,
    const ShaderCompiler& compiler,
    const std::filesystem::path& source) {
    if (!device) {
        throw std::invalid_argument("D3D12 device pointer is null");
    }

    const auto vertex = compiler.compile(source, L"vs_main", L"vs_6_0");
    const auto pixel = compiler.compile(source, L"ps_main", L"ps_6_0");
    const auto vertexBytes = readBinary(vertex.bytecode);
    const auto pixelBytes = readBinary(pixel.bytecode);

    D3D12_ROOT_SIGNATURE_DESC rootDesc{};
    rootDesc.Flags =
        D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
    Microsoft::WRL::ComPtr<ID3DBlob> serializedRoot;
    Microsoft::WRL::ComPtr<ID3DBlob> errors;
    HRESULT hr = D3D12SerializeRootSignature(
        &rootDesc,
        D3D_ROOT_SIGNATURE_VERSION_1,
        &serializedRoot,
        &errors);
    if (FAILED(hr)) {
        const std::string detail = errors
            ? std::string(static_cast<const char*>(errors->GetBufferPointer()),
                          errors->GetBufferSize())
            : std::string("no serializer diagnostics");
        throw std::runtime_error(
            "D3D12SerializeRootSignature failed: " + detail);
    }

    Microsoft::WRL::ComPtr<ID3D12RootSignature> root;
    hr = device->CreateRootSignature(
        0,
        serializedRoot->GetBufferPointer(),
        serializedRoot->GetBufferSize(),
        IID_PPV_ARGS(&root));
    if (FAILED(hr)) {
        throw std::runtime_error(
            "ID3D12Device::CreateRootSignature failed (HRESULT " +
            std::to_string(static_cast<unsigned long>(hr)) + ")");
    }

    D3D12_GRAPHICS_PIPELINE_STATE_DESC description{};
    description.pRootSignature = root.Get();
    description.VS = {vertexBytes.data(), vertexBytes.size()};
    description.PS = {pixelBytes.data(), pixelBytes.size()};
    initializeBlend(description.BlendState);
    description.SampleMask = 0xffffffffu;
    initializeRasterizer(description.RasterizerState);
    initializeDepthStencil(description.DepthStencilState);
    description.InputLayout = {nullptr, 0};
    description.PrimitiveTopologyType =
        D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    description.NumRenderTargets = 1;
    description.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
    description.DSVFormat = DXGI_FORMAT_UNKNOWN;
    description.SampleDesc.Count = 1;
    description.SampleDesc.Quality = 0;

    Microsoft::WRL::ComPtr<ID3D12PipelineState> pipeline;
    hr = device->CreateGraphicsPipelineState(
        &description, IID_PPV_ARGS(&pipeline));
    if (FAILED(hr)) {
        throw std::runtime_error(
            "ID3D12Device::CreateGraphicsPipelineState failed (HRESULT " +
            std::to_string(static_cast<unsigned long>(hr)) + ")");
    }
    return {root, pipeline};
}
}
