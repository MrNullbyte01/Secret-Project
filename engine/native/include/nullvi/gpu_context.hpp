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
private:
    Microsoft::WRL::ComPtr<IDXGIAdapter3> adapter_;
    Microsoft::WRL::ComPtr<ID3D12Device> device_;
    std::wstring adapterName_;
    std::uint32_t vendorId_{};
    D3D_FEATURE_LEVEL featureLevel_{D3D_FEATURE_LEVEL_11_0};
    GpuMemorySnapshot memory_{};
    MemoryPlan plan_{};
};
std::string utf8(const std::wstring& value);
}
