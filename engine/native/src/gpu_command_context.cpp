#include "nullvi/gpu_command_context.hpp"
#include "nullvi/residency_manager.hpp"
#include "nullvi/descriptor_heap.hpp"
#include "nullvi/tiled_resource_manager.hpp"

#include <stdexcept>

namespace nullvi {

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
    if (!queue_.isSubmitted(submissionFenceValue)) {
        throw std::invalid_argument(
            "Descriptor retirement requires a fence value submitted by this command context");
    }
    allocation.retireAfter(queue_.fence(), submissionFenceValue);
}

} // namespace nullvi
