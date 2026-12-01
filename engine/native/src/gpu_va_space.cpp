#include "nullvi/gpu_va_space.hpp"
#include <limits>
#include <iterator>
#include <utility>
#include <stdexcept>
#include <string>

namespace nullvi {

void GpuVirtualAddressSpace::mapBuffer(
    std::uint64_t guestBase, ID3D12Resource* resource,
    std::uint64_t resourceOffset, std::uint64_t sizeBytes) {
    if (!resource || guestBase == 0 || sizeBytes == 0) {
        throw std::invalid_argument("GPU VA mapping requires a resource and non-zero guest range.");
    }
    if (guestBase > std::numeric_limits<std::uint64_t>::max() - sizeBytes) {
        throw std::overflow_error("Guest GPU VA range overflows 64-bit address space.");
    }

    const auto desc = resource->GetDesc();
    if (desc.Dimension != D3D12_RESOURCE_DIMENSION_BUFFER) {
        throw std::invalid_argument("GPU VA mappings currently support buffer resources only.");
    }
    if (resourceOffset > desc.Width || sizeBytes > desc.Width - resourceOffset) {
        throw std::out_of_range("Guest GPU VA mapping exceeds the backing D3D12 buffer.");
    }
    if (resource->GetGPUVirtualAddress() == 0) {
        throw std::runtime_error("Backing D3D12 buffer has no GPU virtual address.");
    }

    const auto guestEnd = guestBase + sizeBytes;
    std::lock_guard<std::mutex> lock(mutex_);
    auto next = mappings_.lower_bound(guestBase);
    if (next != mappings_.end() && next->first < guestEnd) {
        throw std::runtime_error("Guest GPU VA mapping overlaps the next mapped range.");
    }
    if (next != mappings_.begin()) {
        const auto previous = std::prev(next);
        const auto previousEnd = previous->second.guestBase +
                                 previous->second.sizeBytes;
        if (previousEnd > guestBase) {
            throw std::runtime_error("Guest GPU VA mapping overlaps the previous mapped range.");
        }
    }

    Mapping mapping{};
    mapping.resource = resource;
    mapping.guestBase = guestBase;
    mapping.resourceOffset = resourceOffset;
    mapping.sizeBytes = sizeBytes;
    mappings_.emplace(guestBase, std::move(mapping));
}

bool GpuVirtualAddressSpace::unmap(std::uint64_t guestBase) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return mappings_.erase(guestBase) != 0;
}

void GpuVirtualAddressSpace::unmapAndRetire(
    std::uint64_t guestBase, PlacedAllocation& allocation,
    ID3D12Fence* fence, std::uint64_t fenceValue) {
    if (!allocation) {
        throw std::invalid_argument("GPU VA retirement requires a live placed allocation.");
    }
    if (!fence || fenceValue == 0) {
        throw std::invalid_argument("GPU VA retirement requires a fence and non-zero fence value.");
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = mappings_.find(guestBase);
        if (it == mappings_.end()) {
            throw std::out_of_range("Cannot retire a guest GPU VA that is not mapped.");
        }
        if (it->second.resource.Get() != allocation.get()) {
            throw std::invalid_argument("Guest GPU VA mapping does not reference the supplied placed allocation.");
        }
        mappings_.erase(it);
    }
    // If enqueueing throws, allocation remains owned by the caller; the guest
    // mapping is gone and may be recreated without releasing the backing range.
    allocation.retireAfter(fence, fenceValue);
}

GpuVaTranslation GpuVirtualAddressSpace::resolve(
    std::uint64_t guestAddress, std::uint64_t accessBytes) const {
    if (accessBytes == 0 ||
        guestAddress > std::numeric_limits<std::uint64_t>::max() - accessBytes) {
        throw std::invalid_argument("GPU VA resolve requires a valid non-empty access range.");
    }

    std::lock_guard<std::mutex> lock(mutex_);
    auto it = mappings_.upper_bound(guestAddress);
    if (it == mappings_.begin()) {
        throw std::out_of_range("Guest GPU virtual address is not mapped.");
    }
    --it;

    const auto& mapping = it->second;
    if (guestAddress < mapping.guestBase) {
        throw std::out_of_range("Guest GPU virtual address is not mapped.");
    }
    const auto delta = guestAddress - mapping.guestBase;
    if (delta > mapping.sizeBytes ||
        accessBytes > mapping.sizeBytes - delta) {
        throw std::out_of_range("GPU VA access crosses the end of its mapped range.");
    }

    const auto hostBase = mapping.resource->GetGPUVirtualAddress();
    if (hostBase == 0 ||
        mapping.resourceOffset > std::numeric_limits<std::uint64_t>::max() - hostBase ||
        delta > std::numeric_limits<std::uint64_t>::max() - hostBase - mapping.resourceOffset) {
        throw std::runtime_error("Resolved host GPU virtual address is invalid or overflows.");
    }

    GpuVaTranslation result{};
    result.resource = mapping.resource;
    result.resourceOffset = mapping.resourceOffset + delta;
    result.hostAddress = hostBase + result.resourceOffset;
    result.bytesRemaining = mapping.sizeBytes - delta;
    return result;
}

std::size_t GpuVirtualAddressSpace::mappingCount() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return mappings_.size();
}

std::size_t GpuVirtualAddressSpace::mappingCountForResource(
    ID3D12Resource* resource) const noexcept {
    if (!resource) return 0;
    std::lock_guard<std::mutex> lock(mutex_);
    std::size_t count = 0;
    for (const auto& [base, mapping] : mappings_) {
        (void)base;
        if (mapping.resource.Get() == resource) ++count;
    }
    return count;
}

} // namespace nullvi
