#include "nullvi/upload_ring_allocator.hpp"

#include <limits>
#include <stdexcept>

namespace nullvi {

UploadRingAllocator::UploadRingAllocator(std::uint64_t capacityBytes)
    : capacityBytes_(capacityBytes) {
    if (capacityBytes == 0) {
        throw std::invalid_argument("Upload ring capacity must be greater than zero.");
    }
}

std::uint64_t UploadRingAllocator::alignUp(
    std::uint64_t value, std::uint64_t alignmentBytes) {
    if (alignmentBytes == 0) {
        throw std::invalid_argument("Upload ring alignment must be greater than zero.");
    }
    const std::uint64_t remainder = value % alignmentBytes;
    if (remainder == 0) return value;
    const std::uint64_t padding = alignmentBytes - remainder;
    if (value > std::numeric_limits<std::uint64_t>::max() - padding) {
        throw std::overflow_error("Upload ring alignment overflow.");
    }
    return value + padding;
}

UploadRingAllocator::Record&
UploadRingAllocator::requireRecordLocked(std::uint64_t token) {
    for (auto& record : records_) {
        if (record.token == token) return record;
    }
    throw std::out_of_range("Upload ring reservation token is not active.");
}

const UploadRingAllocator::Record&
UploadRingAllocator::requireRecordLocked(std::uint64_t token) const {
    for (const auto& record : records_) {
        if (record.token == token) return record;
    }
    throw std::out_of_range("Upload ring reservation token is not active.");
}

UploadRingReservation UploadRingAllocator::allocate(
    std::uint64_t sizeBytes, std::uint64_t alignmentBytes) {
    if (sizeBytes == 0) {
        throw std::invalid_argument("Upload ring allocation size must be greater than zero.");
    }
    if (alignmentBytes == 0 || alignmentBytes > capacityBytes_) {
        throw std::invalid_argument(
            "Upload ring alignment must be non-zero and no larger than the ring capacity.");
    }
    if (sizeBytes > capacityBytes_) {
        throw std::runtime_error("Upload ring allocation exceeds the entire ring capacity.");
    }

    std::lock_guard<std::mutex> lock(mutex_);
    // Reset the absolute cursor when the ring becomes empty. This also prevents
    // long-running processes from approaching uint64_t cursor overflow.
    if (records_.empty()) {
        headAbsolute_ = 0;
        tailAbsolute_ = 0;
    }

    const std::uint64_t begin = headAbsolute_;
    const std::uint64_t physicalHead = begin % capacityBytes_;
    std::uint64_t physicalOffset = 0;
    std::uint64_t cursorPadding = 0;
    bool wrapped = false;

    // Alignment applies to the physical buffer offset, not the monotonically
    // increasing absolute cursor. Those are equivalent only when capacity is
    // a multiple of every requested alignment.
    try {
        physicalOffset = alignUp(physicalHead, alignmentBytes);
    } catch (const std::overflow_error&) {
        wrapped = true;
    }
    if (!wrapped &&
        (physicalOffset >= capacityBytes_ ||
         sizeBytes > capacityBytes_ - physicalOffset)) {
        wrapped = true;
    }
    if (wrapped) {
        physicalOffset = 0; // zero is aligned for every non-zero alignment
        cursorPadding = capacityBytes_ - physicalHead;
    } else {
        cursorPadding = physicalOffset - physicalHead;
    }

    if (begin >
        std::numeric_limits<std::uint64_t>::max() - cursorPadding) {
        throw std::overflow_error("Upload ring alignment/wrap cursor overflow.");
    }
    const std::uint64_t dataAbsolute = begin + cursorPadding;
    if (dataAbsolute >
        std::numeric_limits<std::uint64_t>::max() - sizeBytes) {
        throw std::overflow_error("Upload ring reservation end overflow.");
    }
    const std::uint64_t end = dataAbsolute + sizeBytes;
    if (end < tailAbsolute_ || end - tailAbsolute_ > capacityBytes_) {
        throw std::runtime_error(
            "Upload ring is full; in-flight GPU reservations have not retired.");
    }
    if (nextToken_ == std::numeric_limits<std::uint64_t>::max()) {
        throw std::overflow_error("Upload ring reservation token space exhausted.");
    }

    const std::uint64_t token = nextToken_;
    records_.push_back(Record{
        token, begin, dataAbsolute % capacityBytes_, sizeBytes, end, 0, false, false
    });
    ++nextToken_;
    headAbsolute_ = end;
    const std::uint64_t occupied = headAbsolute_ - tailAbsolute_;
    if (occupied > highWatermarkBytes_) highWatermarkBytes_ = occupied;
    return {token, dataAbsolute % capacityBytes_, sizeBytes};
}

void UploadRingAllocator::retire(std::uint64_t token, std::uint64_t fenceValue) {
    if (fenceValue == 0) {
        throw std::invalid_argument("Upload ring retirement requires a non-zero fence value.");
    }
    std::lock_guard<std::mutex> lock(mutex_);
    auto& record = requireRecordLocked(token);
    if (record.cancelled) {
        throw std::logic_error("A cancelled upload ring reservation cannot be retired.");
    }
    if (record.retired) {
        throw std::logic_error("Upload ring reservation was already retired.");
    }
    record.fenceValue = fenceValue;
    record.retired = true;
}

void UploadRingAllocator::retireBatch(
    std::span<const std::uint64_t> tokens, std::uint64_t fenceValue) {
    if (tokens.empty()) {
        throw std::invalid_argument(
            "Upload ring batch retirement requires at least one reservation.");
    }
    if (fenceValue == 0) {
        throw std::invalid_argument(
            "Upload ring batch retirement requires a non-zero fence value.");
    }

    std::lock_guard<std::mutex> lock(mutex_);
    // Validate the complete token set before mutating any reservation.
    for (std::size_t i = 0; i < tokens.size(); ++i) {
        if (tokens[i] == 0) {
            throw std::invalid_argument(
                "Upload ring batch contains a zero reservation token.");
        }
        for (std::size_t previous = 0; previous < i; ++previous) {
            if (tokens[previous] == tokens[i]) {
                throw std::invalid_argument(
                    "Upload ring batch contains a duplicate reservation token.");
            }
        }
        const auto& record = requireRecordLocked(tokens[i]);
        if (record.cancelled) {
            throw std::logic_error(
                "A cancelled upload ring reservation cannot be retired.");
        }
        if (record.retired) {
            throw std::logic_error(
                "Upload ring batch contains an already retired reservation.");
        }
    }

    for (const auto token : tokens) {
        auto& record = requireRecordLocked(token);
        record.fenceValue = fenceValue;
        record.retired = true;
    }
}

void UploadRingAllocator::cancel(std::uint64_t token) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto& record = requireRecordLocked(token);
    if (record.retired) {
        throw std::logic_error("A submitted upload ring reservation cannot be cancelled.");
    }
    if (record.cancelled) {
        throw std::logic_error("Upload ring reservation was already cancelled.");
    }
    record.cancelled = true;
}

std::size_t UploadRingAllocator::collectCompleted(
    std::uint64_t completedFenceValue) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::size_t reclaimed = 0;
    while (!records_.empty()) {
        const auto& record = records_.front();
        if (!record.cancelled &&
            (!record.retired || record.fenceValue > completedFenceValue)) {
            break;
        }
        tailAbsolute_ = record.endAbsolute;
        records_.pop_front();
        ++reclaimed;
    }
    if (records_.empty()) {
        headAbsolute_ = 0;
        tailAbsolute_ = 0;
    }
    return reclaimed;
}

bool UploadRingAllocator::matches(
    std::uint64_t token, std::uint64_t offsetBytes,
    std::uint64_t sizeBytes) const {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& record : records_) {
        if (record.token == token) {
            return record.offsetBytes == offsetBytes &&
                   record.sizeBytes == sizeBytes && !record.cancelled;
        }
    }
    return false;
}

bool UploadRingAllocator::isWritable(std::uint64_t token) const {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& record : records_) {
        if (record.token == token) {
            return !record.retired && !record.cancelled;
        }
    }
    return false;
}

UploadRingAllocatorStats UploadRingAllocator::stats() const {
    std::lock_guard<std::mutex> lock(mutex_);
    UploadRingAllocatorStats result{};
    result.capacityBytes = capacityBytes_;
    result.occupiedBytes = headAbsolute_ - tailAbsolute_;
    result.availableBytes = capacityBytes_ - result.occupiedBytes;
    result.highWatermarkBytes = highWatermarkBytes_;
    result.activeReservations = records_.size();
    for (const auto& record : records_) {
        if (!record.cancelled) result.payloadBytes += record.sizeBytes;
        if (record.retired) ++result.retiredReservations;
    }
    return result;
}

} // namespace nullvi
