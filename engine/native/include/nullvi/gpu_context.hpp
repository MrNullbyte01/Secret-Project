#pragma once
#include "nullvi/memory_policy.hpp"
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <cstdint>
#include <string>

namespace nullvi {
class GpuContext {
public:
    void initialize();
    const GpuMemorySnapshot& memory() const noexcept { return memory_; }
    const MemoryPlan& plan() const noexcept { return plan_; }
    const std::wstring& adapterName() const noexcept { return adapterName_; }
    std::uint32_t vendorId() const noexcept { return vendorId_; }
    D3D_FEATURE_LEVEL featureLevel() const noexcept { return featureLevel_; }
    D3D_SHADER_MODEL shaderModel() const noexcept { return shaderModel_; }
    D3D12_MESH_SHADER_TIER meshShaderTier() const noexcept { return meshShaderTier_; }
    bool debugLayerEnabled() const noexcept { return debugLayerEnabled_; }
    bool gpuValidationEnabled() const noexcept { return gpuValidationEnabled_; }
    ID3D12Device* device() const noexcept { return device_.Get(); }
    IDXGIAdapter3* adapter() const noexcept { return adapter_.Get(); }
    bool supportsViceTayRequirements() const noexcept {
        return shaderModel_ >= D3D_SHADER_MODEL_6_6 &&
               meshShaderTier_ >= D3D12_MESH_SHADER_TIER_1;
    }
private:
    Microsoft::WRL::ComPtr<IDXGIAdapter3> adapter_;
    Microsoft::WRL::ComPtr<ID3D12Device> device_;
    std::wstring adapterName_;
    std::uint32_t vendorId_{};
    D3D_FEATURE_LEVEL featureLevel_{D3D_FEATURE_LEVEL_11_0};
    D3D_SHADER_MODEL shaderModel_{D3D_SHADER_MODEL_6_0};
    D3D12_MESH_SHADER_TIER meshShaderTier_{D3D12_MESH_SHADER_TIER_NOT_SUPPORTED};
    bool debugLayerEnabled_{};
    bool gpuValidationEnabled_{};
    GpuMemorySnapshot memory_{};
    MemoryPlan plan_{};
};
std::string utf8(const std::wstring& value);
}
