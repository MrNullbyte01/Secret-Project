#pragma once

#include "nullvi/gpu_context.hpp"
#include <memory>
#include <mutex>

namespace nullvi {

enum class ResourceClass {
    Default,
    Upload,
    Transient
};

struct AllocationLedger {
    std::mutex mutex;
    std::uint64_t defaultBytes{};
    std::uint64_t uploadBytes{};
    std::uint64_t transientBytes{};
};

class GpuAllocation {
public:
    GpuAllocation() = default;
    GpuAllocation(const GpuAllocation&) = delete;
    GpuAllocation& operator=(const GpuAllocation&) = delete;
    GpuAllocation(GpuAllocation&& other) noexcept;
    GpuAllocation& operator=(GpuAllocation&& other) noexcept;
    ~GpuAllocation();

    ID3D12Resource* get() const noexcept { return resource_.Get(); }
    std::uint64_t sizeBytes() const noexcept { return sizeBytes_; }
    explicit operator bool() const noexcept { return resource_ != nullptr; }
    void reset() noexcept;

private:
    friend class ResourceAllocator;
    GpuAllocation(Microsoft::WRL::ComPtr<ID3D12Resource> resource,
                  std::shared_ptr<AllocationLedger> ledger,
                  ResourceClass resourceClass,
                  std::uint64_t sizeBytes) noexcept;

    Microsoft::WRL::ComPtr<ID3D12Resource> resource_;
    std::shared_ptr<AllocationLedger> ledger_;
    ResourceClass resourceClass_{ResourceClass::Default};
    std::uint64_t sizeBytes_{};
};

struct ResourceAllocatorStats {
    std::uint64_t defaultBytes{};
    std::uint64_t uploadBytes{};
    std::uint64_t transientBytes{};
    std::uint64_t totalTrackedBytes{};
    MemoryPlan currentPlan{};
};

class ResourceAllocator {
public:
    ResourceAllocator(ID3D12Device* device, IDXGIAdapter3* adapter,
                      const MemoryPlan& initialPlan);

    GpuAllocation allocateBuffer(std::uint64_t sizeBytes,
                                 ResourceClass resourceClass,
                                 D3D12_RESOURCE_STATES initialState);
    GpuAllocation allocateTexture2D(std::uint32_t width, std::uint32_t height,
                                    DXGI_FORMAT format, ResourceClass resourceClass,
                                    D3D12_RESOURCE_STATES initialState,
                                    D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE);
    GpuAllocation allocateTexture2DArray(
        std::uint32_t width, std::uint32_t height, std::uint16_t arraySize,
        std::uint16_t mipLevels, DXGI_FORMAT format, ResourceClass resourceClass,
        D3D12_RESOURCE_STATES initialState,
        D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE);
    GpuAllocation allocateTexture3D(
        std::uint32_t width, std::uint32_t height, std::uint16_t depth,
        std::uint16_t mipLevels, DXGI_FORMAT format, ResourceClass resourceClass,
        D3D12_RESOURCE_STATES initialState,
        D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE);

    std::uint64_t liveBytes(ResourceClass resourceClass) const noexcept;
    ResourceAllocatorStats stats();

private:
    void refreshPlanLocked();
    GpuAllocation create(const D3D12_RESOURCE_DESC& desc,
                         ResourceClass resourceClass,
                         D3D12_RESOURCE_STATES initialState);

    Microsoft::WRL::ComPtr<ID3D12Device> device_;
    Microsoft::WRL::ComPtr<IDXGIAdapter3> adapter_;
    std::shared_ptr<AllocationLedger> ledger_;
    MemoryPlan plan_{};
};

} // namespace nullvi
