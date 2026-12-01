#pragma once

#include <d3d12.h>
#include <wrl/client.h>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

namespace nullvi {

struct DescriptorHandle {
    D3D12_CPU_DESCRIPTOR_HANDLE cpu{};
    D3D12_GPU_DESCRIPTOR_HANDLE gpu{};
    D3D12_DESCRIPTOR_HEAP_TYPE type{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV};
    std::uint32_t index{};
    std::uint32_t generation{};
    bool shaderVisible{};
};

struct DescriptorHeapState {
    std::mutex mutex;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> heap;
    std::vector<std::uint32_t> freeSlots;
    std::vector<std::uint32_t> generations;
    struct PendingRelease {
        Microsoft::WRL::ComPtr<ID3D12Fence> fence;
        Microsoft::WRL::ComPtr<ID3D12Resource> retainedResource;
        std::uint32_t index{};
        std::uint32_t generation{};
        std::uint64_t fenceValue{};
    };
    std::vector<PendingRelease> pendingReleases;
    std::uint32_t descriptorIncrement{};
    std::uint32_t liveCount{};
    D3D12_DESCRIPTOR_HEAP_TYPE type{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV};
    bool shaderVisible{};
};

class DescriptorAllocation {
public:
    DescriptorAllocation() = default;
    DescriptorAllocation(const DescriptorAllocation&) = delete;
    DescriptorAllocation& operator=(const DescriptorAllocation&) = delete;
    DescriptorAllocation(DescriptorAllocation&& other) noexcept;
    DescriptorAllocation& operator=(DescriptorAllocation&& other) noexcept;
    ~DescriptorAllocation();

    const DescriptorHandle& handle() const noexcept { return handle_; }
    explicit operator bool() const noexcept { return state_ != nullptr; }
    bool hasRetainedResource() const noexcept { return retainedResource_ != nullptr; }
    // Delay slot reuse until the GPU fence reaches fenceValue.
    // The caller must signal the fence after the final GPU use of this descriptor.
    void retireAfter(ID3D12Fence* fence, std::uint64_t fenceValue);
    void reset() noexcept;

private:
    friend class DescriptorHeapArena;
    DescriptorAllocation(std::shared_ptr<DescriptorHeapState> state,
                         DescriptorHandle handle) noexcept;
    std::shared_ptr<DescriptorHeapState> state_;
    DescriptorHandle handle_{};
    mutable Microsoft::WRL::ComPtr<ID3D12Resource> retainedResource_;
};

class DescriptorHeapArena {
public:
    DescriptorHeapArena(ID3D12Device* device, D3D12_DESCRIPTOR_HEAP_TYPE type,
                        std::uint32_t capacity, bool shaderVisible = false);

    DescriptorAllocation allocate();
    // Atomically reserves a physically contiguous descriptor range.
    std::vector<DescriptorAllocation> allocateContiguous(std::uint32_t count);
    ID3D12DescriptorHeap* heap() const noexcept;
    std::uint32_t capacity() const noexcept;
    std::uint32_t liveCount() const noexcept;
    std::uint32_t freeCount() const noexcept;
    std::uint32_t pendingReleaseCount() const noexcept;
    // Reclaims descriptor slots whose fences have completed.
    std::uint32_t collectCompleted();

    void writeShaderResourceView(const DescriptorAllocation& allocation,
                                 ID3D12Resource* resource,
                                 const D3D12_SHADER_RESOURCE_VIEW_DESC* desc) const;
    void writeUnorderedAccessView(const DescriptorAllocation& allocation,
                                  ID3D12Resource* resource,
                                  const D3D12_UNORDERED_ACCESS_VIEW_DESC* desc) const;
    void writeConstantBufferView(const DescriptorAllocation& allocation,
                                 const D3D12_CONSTANT_BUFFER_VIEW_DESC& desc) const;
    void writeConstantBufferView(const DescriptorAllocation& allocation,
                                 ID3D12Resource* resource,
                                 const D3D12_CONSTANT_BUFFER_VIEW_DESC& desc) const;
    void writeSampler(const DescriptorAllocation& allocation,
                      const D3D12_SAMPLER_DESC& desc) const;
    void writeRenderTargetView(const DescriptorAllocation& allocation,
                               ID3D12Resource* resource,
                               const D3D12_RENDER_TARGET_VIEW_DESC* desc = nullptr) const;
    void writeDepthStencilView(const DescriptorAllocation& allocation,
                               ID3D12Resource* resource,
                               const D3D12_DEPTH_STENCIL_VIEW_DESC* desc = nullptr) const;

private:
    void validateAllocation(const DescriptorAllocation& allocation,
                            D3D12_DESCRIPTOR_HEAP_TYPE expectedType) const;
    Microsoft::WRL::ComPtr<ID3D12Device> device_;
    std::shared_ptr<DescriptorHeapState> state_;
};

} // namespace nullvi
