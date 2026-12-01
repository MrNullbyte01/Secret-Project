#pragma once

#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

namespace nullvi {

struct HeapFreeRange {
    std::uint64_t offset{};
    std::uint64_t size{};
};

struct PendingPlacedRelease {
    Microsoft::WRL::ComPtr<ID3D12Resource> resource;
    Microsoft::WRL::ComPtr<ID3D12Fence> fence;
    std::uint64_t fenceValue{};
    std::uint64_t offset{};
    std::uint64_t size{};
};

struct PlacedHeapState {
    std::mutex mutex;
    Microsoft::WRL::ComPtr<ID3D12Heap> heap;
    std::vector<HeapFreeRange> freeRanges;
    std::vector<PendingPlacedRelease> pendingReleases;
    std::uint64_t capacityBytes{};
    std::uint64_t liveBytes{};
};

class PlacedAllocation {
public:
    PlacedAllocation() = default;
    PlacedAllocation(const PlacedAllocation&) = delete;
    PlacedAllocation& operator=(const PlacedAllocation&) = delete;
    PlacedAllocation(PlacedAllocation&& other) noexcept;
    PlacedAllocation& operator=(PlacedAllocation&& other) noexcept;
    ~PlacedAllocation();

    ID3D12Resource* get() const noexcept { return resource_.Get(); }
    std::uint64_t offsetBytes() const noexcept { return offsetBytes_; }
    std::uint64_t sizeBytes() const noexcept { return sizeBytes_; }
    explicit operator bool() const noexcept { return resource_ != nullptr; }

    // Retain the resource and heap range until fence reaches fenceValue.
    // The caller must submit/signal the fence after all GPU uses of this resource.
    void retireAfter(ID3D12Fence* fence, std::uint64_t fenceValue);
    void reset() noexcept;

private:
    friend class PlacedHeapArena;
    PlacedAllocation(Microsoft::WRL::ComPtr<ID3D12Resource> resource,
                     std::shared_ptr<PlacedHeapState> state,
                     std::uint64_t offset, std::uint64_t size) noexcept;

    Microsoft::WRL::ComPtr<ID3D12Resource> resource_;
    std::shared_ptr<PlacedHeapState> state_;
    std::uint64_t offsetBytes_{};
    std::uint64_t sizeBytes_{};
};

class PlacedHeapArena {
public:
    PlacedHeapArena(ID3D12Device* device, IDXGIAdapter3* adapter,
                    std::uint64_t heapSizeBytes = 32ull * 1024ull * 1024ull);

    PlacedAllocation allocateBuffer(std::uint64_t sizeBytes,
                                    D3D12_RESOURCE_STATES initialState,
                                    D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE);
    PlacedAllocation allocateTexture2D(std::uint32_t width, std::uint32_t height,
                                       DXGI_FORMAT format,
                                       D3D12_RESOURCE_STATES initialState,
                                       D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE);
    PlacedAllocation allocateTexture2DArray(
        std::uint32_t width, std::uint32_t height,
        std::uint16_t arraySize, std::uint16_t mipLevels,
        DXGI_FORMAT format, D3D12_RESOURCE_STATES initialState,
        D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE);
    PlacedAllocation allocateTexture3D(
        std::uint32_t width, std::uint32_t height,
        std::uint16_t depth, std::uint16_t mipLevels,
        DXGI_FORMAT format, D3D12_RESOURCE_STATES initialState,
        D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE);

    // Borrowed pointer to the arena's backing pageable heap; valid while the arena lives.
    ID3D12Heap* pageableHeap();

    // Reclaims ranges whose fences have completed. Returns number of reclaimed allocations.
    std::size_t collectCompleted();
    std::size_t pendingReleaseCount() const noexcept;
    std::uint64_t capacityBytes() const noexcept;
    std::uint64_t liveBytes() const noexcept;
    std::uint64_t freeBytes() const noexcept;

private:
    void ensureHeapLocked();
    PlacedAllocation allocate(const D3D12_RESOURCE_DESC& desc,
                              D3D12_RESOURCE_STATES initialState);

    Microsoft::WRL::ComPtr<ID3D12Device> device_;
    Microsoft::WRL::ComPtr<IDXGIAdapter3> adapter_;
    std::shared_ptr<PlacedHeapState> state_;
};

} // namespace nullvi
