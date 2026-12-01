#pragma once

#include "nullvi/gpu_queue.hpp"
#include "nullvi/resource_state_tracker.hpp"

namespace nullvi {

class ResidencyManager;
class DescriptorAllocation;
class TiledResourceManager;
class PlacedAllocation;
class GpuVirtualAddressSpace;

// First unified host-side command context: one queue timeline and one
// subresource-state tracker. Residency use marks are tied to this queue's fence.
// Destruction waits for the last submitted fence before releasing tracked resources.
class GpuCommandContext {
public:
    GpuCommandContext() = default;
    ~GpuCommandContext();
    GpuCommandContext(const GpuCommandContext&) = delete;
    GpuCommandContext& operator=(const GpuCommandContext&) = delete;

    void initialize(ID3D12Device* device,
                    D3D12_COMMAND_LIST_TYPE type = D3D12_COMMAND_LIST_TYPE_DIRECT);
    std::uint64_t submit(ID3D12CommandList* const* lists, std::uint32_t count);
    void wait(std::uint64_t fenceValue, std::uint32_t timeoutMs = 30000);
    std::uint64_t completedValue() const;
    void markResidencyUse(ResidencyManager& residency, std::uint64_t pageableId,
                          std::uint64_t submissionFenceValue);
    void markTileUse(TiledResourceManager& tiled, std::uint64_t textureId,
                     std::uint32_t tileX, std::uint32_t tileY,
                     std::uint64_t submissionFenceValue);
    // Defers descriptor slot/resource release on this context's own queue timeline.
    void retireDescriptor(DescriptorAllocation&& allocation,
                          std::uint64_t submissionFenceValue);
    // Defers placed-resource and heap-range reuse on this context's queue.
    void retirePlacedAllocation(PlacedAllocation&& allocation,
                                std::uint64_t submissionFenceValue);
    // Removes guest VA visibility and defers the matching heap range on this queue.
    void unmapGpuVaAndRetire(GpuVirtualAddressSpace& addressSpace,
                             std::uint64_t guestBase,
                             PlacedAllocation& allocation,
                             std::uint64_t submissionFenceValue);

    GpuQueue& queue() noexcept { return queue_; }
    const GpuQueue& queue() const noexcept { return queue_; }
    ResourceStateTracker& states() noexcept { return states_; }
    const ResourceStateTracker& states() const noexcept { return states_; }

private:
    GpuQueue queue_;
    ResourceStateTracker states_;
};

} // namespace nullvi
