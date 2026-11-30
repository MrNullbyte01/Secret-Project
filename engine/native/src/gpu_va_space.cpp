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

} // namespace nullvi
