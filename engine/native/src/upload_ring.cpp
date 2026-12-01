#include "nullvi/upload_ring.hpp"

#include <windows.h>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace nullvi {

UploadRing::UploadRing(ResourceAllocator& allocator, GpuQueue& queue,
                       std::uint64_t capacityBytes)
    : allocator_(capacityBytes), queue_(&queue),
      capacityBytes_(capacityBytes) {
    if (!queue.queue() || !queue.fence()) {
        throw std::invalid_argument("UploadRing requires an initialized GpuQueue.");
    }
    resource_ = allocator.allocateBuffer(
        capacityBytes, ResourceClass::Upload,
        D3D12_RESOURCE_STATE_GENERIC_READ);

    void* mapped = nullptr;
    const D3D12_RANGE noCpuRead{0, 0};
    const HRESULT hr = resource_.get()->Map(0, &noCpuRead, &mapped);
    if (FAILED(hr) || !mapped) {
        throw std::runtime_error(
            "Failed to persistently map the D3D12 upload ring (HRESULT " +
            std::to_string(static_cast<unsigned long>(hr)) + ").");
    }
    mapped_ = static_cast<std::byte*>(mapped);
}

UploadRing::~UploadRing() {
    // Flush every submission already placed on the owning queue before the
    // mapped upload resource is released. This also protects destruction when
    // a caller forgot to retire a slice explicitly. Device removal is terminal.
    if (queue_) {
        try {
            const auto latestSubmitted = queue_->lastSubmittedValue();
            if (latestSubmitted != 0) {
                queue_->wait(latestSubmitted,
                    std::numeric_limits<std::uint32_t>::max());
            }
        } catch (...) {
        }
    }
    if (mapped_ && resource_) {
        const D3D12_RANGE writtenRange{
            0, static_cast<SIZE_T>(capacityBytes_)
        };
        resource_.get()->Unmap(0, &writtenRange);
        mapped_ = nullptr;
    }
}

UploadRingSlice UploadRing::allocate(
    std::uint64_t sizeBytes, std::uint64_t alignmentBytes) {
    if (!mapped_ || !resource_) {
        throw std::logic_error("UploadRing is not mapped.");
    }
    (void)collectCompleted();
    const auto reservation = allocator_.allocate(sizeBytes, alignmentBytes);
    const D3D12_GPU_VIRTUAL_ADDRESS baseAddress =
        resource_.get()->GetGPUVirtualAddress();
    if (baseAddress == 0 ||
        baseAddress > std::numeric_limits<D3D12_GPU_VIRTUAL_ADDRESS>::max() -
            reservation.offsetBytes) {
        allocator_.cancel(reservation.token);
        (void)allocator_.collectCompleted(queue_->completedValue());
        throw std::overflow_error("Upload ring GPU virtual address overflowed.");
    }
    return {
        reservation.token,
        reservation.offsetBytes,
        reservation.sizeBytes,
        baseAddress + reservation.offsetBytes,
        mapped_ + reservation.offsetBytes
    };
}

void UploadRing::retire(const UploadRingSlice& slice,
                        std::uint64_t fenceValue) {
    retireBatch(std::span<const UploadRingSlice>(&slice, 1), fenceValue);
}

void UploadRing::retireBatch(
    std::span<const UploadRingSlice> slices, std::uint64_t fenceValue) {
    if (slices.empty()) {
        throw std::invalid_argument(
            "Upload ring batch retirement requires at least one slice.");
    }

    // Hold the queue submission mutex across fence validation and allocator
    // mutation. A competing submit cannot advance the timeline between them.
    auto submissionLock = queue_->lockSubmissionTimeline();
    if (fenceValue == 0 ||
        fenceValue != queue_->lastSubmittedValueLocked()) {
        throw std::invalid_argument(
            "Upload ring batch must retire against the latest submitted fence of its owning GpuQueue.");
    }

    std::vector<std::uint64_t> tokens;
    tokens.reserve(slices.size());
    for (const auto& slice : slices) {
        if (!allocator_.matches(
                slice.token, slice.offsetBytes, slice.sizeBytes)) {
            throw std::invalid_argument(
                "Upload ring batch contains a slice that does not match an active reservation.");
        }
        tokens.push_back(slice.token);
    }
    allocator_.retireBatch(tokens, fenceValue);
}

void UploadRing::cancel(const UploadRingSlice& slice) {
    if (!allocator_.matches(slice.token, slice.offsetBytes, slice.sizeBytes)) {
        throw std::invalid_argument("Upload ring slice does not match an active reservation.");
    }
    allocator_.cancel(slice.token);
    (void)allocator_.collectCompleted(queue_->completedValue());
}

std::size_t UploadRing::collectCompleted() {
    return allocator_.collectCompleted(queue_->completedValue());
}

} // namespace nullvi
