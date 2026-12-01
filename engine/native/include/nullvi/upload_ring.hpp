#pragma once

#include "nullvi/gpu_queue.hpp"
#include "nullvi/resource_allocator.hpp"
#include "nullvi/upload_ring_allocator.hpp"

#include <cstddef>
#include <cstdint>
#include <span>

namespace nullvi {

struct UploadRingSlice {
    std::uint64_t token{};
    std::uint64_t offsetBytes{};
    std::uint64_t sizeBytes{};
    D3D12_GPU_VIRTUAL_ADDRESS gpuAddress{};
    std::byte* cpuAddress{};
};

// Persistently mapped D3D12 UPLOAD buffer with FIFO fence-based reuse.
// The GpuQueue is non-owning and must outlive this object. Retire a submitted
// slice with the latest fence on that queue that covers all of its GPU uses.
// Destruction waits for the latest submitted queue fence before unmapping.
class UploadRing {
public:
    UploadRing(ResourceAllocator& allocator, GpuQueue& queue,
               std::uint64_t capacityBytes);
    UploadRing(const UploadRing&) = delete;
    UploadRing& operator=(const UploadRing&) = delete;
    ~UploadRing();

    UploadRingSlice allocate(
        std::uint64_t sizeBytes,
        std::uint64_t alignmentBytes =
            D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT);
    void retire(const UploadRingSlice& slice, std::uint64_t fenceValue);
    void retireBatch(std::span<const UploadRingSlice> slices,
                     std::uint64_t fenceValue);
    void cancel(const UploadRingSlice& slice);
    std::size_t collectCompleted();

    ID3D12Resource* resource() const noexcept { return resource_.get(); }
    UploadRingAllocatorStats stats() const { return allocator_.stats(); }
    std::uint64_t capacityBytes() const noexcept { return capacityBytes_; }

private:
    UploadRingAllocator allocator_;
    GpuAllocation resource_;
    GpuQueue* queue_{};
    std::byte* mapped_{};
    std::uint64_t capacityBytes_{};
};

} // namespace nullvi
