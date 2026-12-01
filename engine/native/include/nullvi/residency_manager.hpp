#pragma once

#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <vector>

namespace nullvi {

struct ResidencyStats {
    std::size_t pageableCount{};
    std::size_t residentCount{};
    std::size_t trackedQueueFenceCount{};
    std::uint64_t trackedBytes{};
    std::uint64_t residentBytes{};
    std::uint64_t localBudgetBytes{};
    std::uint64_t localUsageBytes{};
    std::uint64_t safeBudgetBytes{};
};

// Host-side D3D12 residency coordinator. Lower numeric priority values are
// evicted first. Every independent queue fence marked for a pageable must
// complete before eviction. Callers must mark every submitted GPU use.
class ResidencyManager {
public:
    ResidencyManager(ID3D12Device* device, IDXGIAdapter3* adapter,
                     std::uint32_t safeBudgetPercent = 75);

    ResidencyManager(const ResidencyManager&) = delete;
    ResidencyManager& operator=(const ResidencyManager&) = delete;

    void registerPageable(std::uint64_t id, ID3D12Pageable* pageable,
                          std::uint64_t allocationBytes, std::uint32_t priority,
                          bool initiallyResident);
    void unregisterPageable(std::uint64_t id);

    // Mark the latest GPU submission that references this object.
    void markUsed(std::uint64_t id, ID3D12Fence* fence, std::uint64_t fenceValue);

    // Returns false when the budget cannot be met or the object is still in use.
    bool makeResident(std::uint64_t id);
    bool evict(std::uint64_t id);

    bool isResident(std::uint64_t id) const;
    ResidencyStats stats() const;

private:
    struct QueueUseFence {
        Microsoft::WRL::ComPtr<ID3D12Fence> fence;
        std::uint64_t value{};
    };

    struct Entry {
        Microsoft::WRL::ComPtr<ID3D12Pageable> pageable;
        // A pageable may be referenced by multiple independent D3D12 queues.
        // Every queue timeline must complete before the object can be evicted.
        std::vector<QueueUseFence> lastUseFences;
        std::uint64_t allocationBytes{};
        std::uint64_t lastTouch{};
        std::uint32_t priority{};
        bool resident{};
    };

    bool makeRoomLocked(std::uint64_t requestedBytes, std::uint64_t requestedId);
    bool canEvictLocked(const Entry& entry) const noexcept;
    bool evictLocked(Entry& entry);
    std::uint64_t residentBytesLocked() const noexcept;
    static std::uint64_t percentage(std::uint64_t value,
                                    std::uint32_t percent) noexcept;

    Microsoft::WRL::ComPtr<ID3D12Device> device_;
    Microsoft::WRL::ComPtr<IDXGIAdapter3> adapter_;
    std::uint32_t safeBudgetPercent_{};
    std::uint64_t clock_{};
    mutable std::mutex mutex_;
    std::map<std::uint64_t, Entry> entries_;
};

} // namespace nullvi
