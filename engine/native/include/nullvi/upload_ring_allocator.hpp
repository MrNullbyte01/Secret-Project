#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <span>
#include <unordered_map>

namespace nullvi {

struct UploadRingReservation {
    std::uint64_t token{};
    std::uint64_t offsetBytes{};
    std::uint64_t sizeBytes{};
};

struct UploadRingAllocatorStats {
    std::uint64_t capacityBytes{};
    std::uint64_t occupiedBytes{};
    std::uint64_t payloadBytes{};
    std::uint64_t availableBytes{};
    std::uint64_t highWatermarkBytes{};
    std::size_t activeReservations{};
    std::size_t retiredReservations{};
};

// A CPU-only FIFO ring allocator. Reservations are reclaimed in allocation
// order and only after their queue fence completes. Alignment and wrap padding
// count as occupied space, so no reservation ever crosses the physical end.
class UploadRingAllocator {
public:
    explicit UploadRingAllocator(std::uint64_t capacityBytes);

    UploadRingReservation allocate(std::uint64_t sizeBytes,
                                   std::uint64_t alignmentBytes);
    void retire(std::uint64_t token, std::uint64_t fenceValue);
    void retireBatch(std::span<const std::uint64_t> tokens,
                     std::uint64_t fenceValue);
    void cancel(std::uint64_t token);
    std::size_t collectCompleted(std::uint64_t completedFenceValue);

    bool matches(std::uint64_t token, std::uint64_t offsetBytes,
                 std::uint64_t sizeBytes) const;
    bool isWritable(std::uint64_t token) const;
    UploadRingAllocatorStats stats() const;

private:
    struct Record {
        std::uint64_t token{};
        std::uint64_t beginAbsolute{};
        std::uint64_t offsetBytes{};
        std::uint64_t sizeBytes{};
        std::uint64_t endAbsolute{};
        std::uint64_t fenceValue{};
        bool retired{};
        bool cancelled{};
    };

    static std::uint64_t alignUp(std::uint64_t value,
                                 std::uint64_t alignmentBytes);
    Record& requireRecordLocked(std::uint64_t token);
    const Record& requireRecordLocked(std::uint64_t token) const;

    const std::uint64_t capacityBytes_;
    mutable std::mutex mutex_;
    std::deque<Record> records_;
    // Pointers remain stable as deque elements are added/removed at either end.
    std::unordered_map<std::uint64_t, Record*> recordsByToken_;
    std::uint64_t headAbsolute_{};
    std::uint64_t tailAbsolute_{};
    std::uint64_t nextToken_{1};
    std::uint64_t highWatermarkBytes_{};
};

} // namespace nullvi
