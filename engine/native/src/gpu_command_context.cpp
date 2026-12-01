#include "nullvi/gpu_command_context.hpp"
#include "nullvi/residency_manager.hpp"
#include "nullvi/descriptor_heap.hpp"
#include "nullvi/tiled_resource_manager.hpp"
#include "nullvi/placed_heap.hpp"
#include "nullvi/gpu_va_space.hpp"

#include <stdexcept>
#include <limits>

namespace nullvi {

GpuCommandContext::~GpuCommandContext() {
    // ResourceStateTracker releases its retained COM references after this
    // destructor body. Drain the queue first so those resources cannot be
    // destroyed while submitted command lists are still using them.
    try {
        const auto latestSubmitted = queue_.lastSubmittedValue();
        if (latestSubmitted != 0) {
            queue_.wait(
                latestSubmitted,
                std::numeric_limits<std::uint32_t>::max());
        }
    } catch (...) {
        // Device removal is terminal. The destructor must not throw.
    }
}

void GpuCommandContext::initialize(ID3D12Device* device,
                                   D3D12_COMMAND_LIST_TYPE type) {
    queue_.initialize(device, type);
}

std::uint64_t GpuCommandContext::submit(ID3D12CommandList* const* lists,
                                        std::uint32_t count) {
    return queue_.submit(lists, count);
}

void GpuCommandContext::wait(std::uint64_t fenceValue, std::uint32_t timeoutMs) {
    queue_.wait(fenceValue, timeoutMs);
}

std::uint64_t GpuCommandContext::completedValue() const {
    return queue_.completedValue();
}

void GpuCommandContext::markResidencyUse(ResidencyManager& residency,
                                         std::uint64_t pageableId,
                                         std::uint64_t submissionFenceValue) {
    if (!queue_.isSubmitted(submissionFenceValue)) {
        throw std::invalid_argument(
            "Residency use requires a fence value submitted by this command context");
    }
    residency.markUsed(pageableId, queue_.fence(), submissionFenceValue);
}

void GpuCommandContext::markTileUse(
    TiledResourceManager& tiled, std::uint64_t textureId,
    std::uint32_t tileX, std::uint32_t tileY,
    std::uint64_t submissionFenceValue) {
    if (!queue_.isSubmitted(submissionFenceValue)) {
        throw std::invalid_argument(
            "Cannot mark tiled-resource use with a fence not submitted by this command context.");
    }
    tiled.markTileUsed(textureId, tileX, tileY, submissionFenceValue);
}

void GpuCommandContext::retireDescriptor(
    DescriptorAllocation&& allocation, std::uint64_t submissionFenceValue) {
    // Serialize the fence check with submit() so no later command list can
    // race in and reuse the descriptor after its release has been scheduled.
    auto submissionLock = queue_.lockSubmissionTimeline();
    if (submissionFenceValue == 0 ||
        submissionFenceValue != queue_.lastSubmittedValueLocked()) {
        throw std::invalid_argument(
            "Descriptor retirement requires the latest submitted fence of this command context");
    }
    allocation.retireAfter(queue_.fence(), submissionFenceValue);
}

void GpuCommandContext::retirePlacedAllocation(
    PlacedAllocation&& allocation, std::uint64_t submissionFenceValue) {
    auto submissionLock = queue_.lockSubmissionTimeline();
    if (submissionFenceValue == 0 ||
        submissionFenceValue != queue_.lastSubmittedValueLocked()) {
        throw std::invalid_argument(
            "Placed allocation retirement requires the latest submitted fence of this command context");
    }
    allocation.retireAfter(queue_.fence(), submissionFenceValue);
}

void GpuCommandContext::unmapGpuVaAndRetire(
    GpuVirtualAddressSpace& addressSpace, std::uint64_t guestBase,
    PlacedAllocation& allocation, std::uint64_t submissionFenceValue) {
    auto submissionLock = queue_.lockSubmissionTimeline();
    if (submissionFenceValue == 0 ||
        submissionFenceValue != queue_.lastSubmittedValueLocked()) {
        throw std::invalid_argument(
            "GPU VA retirement requires the latest submitted fence of this command context");
    }
    addressSpace.unmapAndRetire(
        guestBase, allocation, queue_.fence(), submissionFenceValue);
}

} // namespace nullvi
