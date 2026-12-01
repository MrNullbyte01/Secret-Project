#include "nullvi/upload_ring_allocator.hpp"

#include <algorithm>
#include <array>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {
void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

template <typename Fn>
void expectThrows(Fn&& fn, const char* message) {
    bool threw = false;
    try {
        fn();
    } catch (const std::exception&) {
        threw = true;
    }
    check(threw, message);
}
}

int main() {
    try {
        nullvi::UploadRingAllocator ring(128);
        const auto first = ring.allocate(48, 16);
        const auto second = ring.allocate(40, 16);
        check(first.offsetBytes == 0 && second.offsetBytes == 48,
              "Basic allocations did not preserve aligned offsets.");
        check(ring.stats().occupiedBytes == 88,
              "Ring occupancy did not include active reservations.");

        ring.retire(second.token, 2);
        check(ring.collectCompleted(2) == 0,
              "Out-of-order retirement reclaimed memory ahead of the FIFO head.");
        ring.retire(first.token, 1);
        check(ring.collectCompleted(1) == 1,
              "Completed first reservation was not reclaimed.");
        const auto wrapped = ring.allocate(48, 16);
        check(wrapped.offsetBytes == 0,
              "Ring did not wrap to offset zero when the tail allowed it.");
        check(ring.stats().occupiedBytes == 128,
              "Wrapped allocation did not account for wrap padding.");
        expectThrows([&] { (void)ring.allocate(1, 1); },
                     "A full ring accepted another reservation.");

        ring.retire(wrapped.token, 3);
        check(ring.collectCompleted(2) == 1,
              "Second reservation did not reclaim after its fence completed.");
        check(ring.stats().occupiedBytes == 88,
              "FIFO reclamation produced an incorrect occupied-byte count.");
        check(ring.collectCompleted(3) == 1,
              "Wrapped reservation did not reclaim after its fence completed.");
        check(ring.stats().occupiedBytes == 0,
              "Ring was not empty after all reservations completed.");

        const auto aligned = ring.allocate(17, 64);
        const auto aligned2 = ring.allocate(8, 32);
        check(aligned.offsetBytes == 0 && aligned2.offsetBytes == 32,
              "Non-power-of-two-independent alignment calculation is incorrect.");
        check(ring.matches(aligned.token, aligned.offsetBytes, aligned.sizeBytes),
              "Reservation identity check failed.");
        check(ring.isWritable(aligned.token),
              "Fresh reservation was not writable.");
        ring.retire(aligned.token, 4);
        check(!ring.isWritable(aligned.token),
              "Retired reservation remained writable.");
        expectThrows([&] { ring.cancel(aligned.token); },
                     "Submitted reservation was incorrectly cancellable.");
        ring.cancel(aligned2.token);
        check(ring.collectCompleted(3) == 0,
              "Fence-incomplete reservation was reclaimed early.");
        check(ring.collectCompleted(4) == 2,
              "Retired and cancelled reservations were not reclaimed.");

        expectThrows([&] { (void)ring.allocate(0, 1); },
                     "Zero-sized reservation was accepted.");
        expectThrows([&] { (void)ring.allocate(1, 0); },
                     "Zero alignment was accepted.");
        expectThrows([&] { (void)ring.allocate(1, 129); },
                     "Alignment larger than capacity was accepted.");
        expectThrows([&] { (void)ring.allocate(129, 1); },
                     "Oversized reservation was accepted.");
        expectThrows([&] { ring.retire(aligned.token, 5); },
                     "A stale reservation token was accepted.");

        // The capacity need not be divisible by every requested alignment.
        // After wrapping, alignment must still apply to the physical buffer offset.
        nullvi::UploadRingAllocator irregularCapacityRing(130);
        const auto irregularFirst = irregularCapacityRing.allocate(96, 1);
        const auto irregularSecond = irregularCapacityRing.allocate(32, 1);
        check(irregularFirst.offsetBytes == 0 &&
              irregularSecond.offsetBytes == 96,
              "Irregular-capacity setup did not fill the first 128 bytes.");
        irregularCapacityRing.retire(irregularFirst.token, 1);
        irregularCapacityRing.retire(irregularSecond.token, 2);
        check(irregularCapacityRing.collectCompleted(1) == 1,
              "Irregular-capacity setup did not advance the FIFO tail.");
        const auto irregularWrapped =
            irregularCapacityRing.allocate(3, 64);
        const auto irregularAligned =
            irregularCapacityRing.allocate(8, 64);
        check(irregularWrapped.offsetBytes == 0 &&
              irregularAligned.offsetBytes == 64 &&
              irregularAligned.offsetBytes % 64 == 0,
              "Physical alignment was lost after wrapping a non-divisible ring capacity.");
        irregularCapacityRing.retire(irregularWrapped.token, 3);
        irregularCapacityRing.retire(irregularAligned.token, 4);
        check(irregularCapacityRing.collectCompleted(2) == 1 &&
              irregularCapacityRing.collectCompleted(3) == 1 &&
              irregularCapacityRing.collectCompleted(4) == 1 &&
              irregularCapacityRing.stats().occupiedBytes == 0,
              "Irregular-capacity FIFO reclamation did not fully drain.");

        // Multiple command-list slices can share one queue submission fence.
        nullvi::UploadRingAllocator sharedFenceRing(256);
        const auto shared0 = sharedFenceRing.allocate(32, 16);
        const auto shared1 = sharedFenceRing.allocate(64, 32);
        const auto shared2 = sharedFenceRing.allocate(48, 16);
        const std::uint64_t invalidBatchTokens[] = {
            shared0.token, shared1.token, 0xffffffffffffffffull
        };
        expectThrows(
            [&] { sharedFenceRing.retireBatch(invalidBatchTokens, 9); },
            "An invalid batch partially retired earlier upload reservations.");
        check(sharedFenceRing.isWritable(shared0.token) &&
              sharedFenceRing.isWritable(shared1.token) &&
              sharedFenceRing.isWritable(shared2.token),
              "Failed batch retirement mutated one or more reservation states.");

        const std::uint64_t duplicateBatchTokens[] = {
            shared0.token, shared0.token
        };
        expectThrows(
            [&] { sharedFenceRing.retireBatch(duplicateBatchTokens, 9); },
            "A batch with duplicate tokens was accepted.");
        check(sharedFenceRing.isWritable(shared0.token) &&
              sharedFenceRing.isWritable(shared1.token) &&
              sharedFenceRing.isWritable(shared2.token),
              "Duplicate-token rejection mutated an upload reservation.");

        expectThrows(
            [&] { sharedFenceRing.retireBatch(
                std::span<const std::uint64_t>{}, 9); },
            "An empty upload-ring batch was accepted.");
        expectThrows(
            [&] { sharedFenceRing.retireBatch(
                std::span<const std::uint64_t>(duplicateBatchTokens, 1), 0); },
            "A zero fence was accepted for upload-ring batch retirement.");

        const std::uint64_t validBatchTokens[] = {
            shared0.token, shared1.token, shared2.token
        };
        sharedFenceRing.retireBatch(validBatchTokens, 9);
        expectThrows(
            [&] { sharedFenceRing.retireBatch(validBatchTokens, 10); },
            "An already retired batch was accepted a second time.");
        check(sharedFenceRing.collectCompleted(8) == 0,
              "A batch of slices was reclaimed before its shared queue fence.");
        check(sharedFenceRing.stats().activeReservations == 3,
              "Shared-fence reservations disappeared before completion.");
        check(sharedFenceRing.collectCompleted(9) == 3 &&
              sharedFenceRing.stats().occupiedBytes == 0 &&
              sharedFenceRing.stats().availableBytes == 256,
              "Slices sharing one fence were not reclaimed together.");

        nullvi::UploadRingAllocator cancellationRing(64);
        const auto cancelled = cancellationRing.allocate(32, 1);
        cancellationRing.cancel(cancelled.token);
        check(cancellationRing.collectCompleted(0) == 1,
              "Cancelled reservation was not reclaimed without a GPU fence.");
        check(cancellationRing.stats().availableBytes == 64,
              "Cancelled reservation did not restore all ring capacity.");


        // Concurrent producers must receive unique, aligned, non-overlapping
        // reservations. The allocator serializes its cursor and token state.
        constexpr std::size_t WorkerCount = 4;
        constexpr std::size_t AllocationsPerWorker = 64;
        constexpr std::uint64_t ConcurrentAllocationBytes = 32;
        constexpr std::uint64_t ConcurrentRingBytes =
            WorkerCount * AllocationsPerWorker * ConcurrentAllocationBytes;
        nullvi::UploadRingAllocator concurrentRing(ConcurrentRingBytes);
        std::array<std::vector<nullvi::UploadRingReservation>, WorkerCount>
            workerReservations;
        std::array<std::exception_ptr, WorkerCount> workerErrors{};
        std::array<std::thread, WorkerCount> workers;

        for (std::size_t worker = 0; worker < WorkerCount; ++worker) {
            workers[worker] = std::thread([&, worker] {
                try {
                    auto& local = workerReservations[worker];
                    local.reserve(AllocationsPerWorker);
                    for (std::size_t index = 0;
                         index < AllocationsPerWorker; ++index) {
                        local.push_back(concurrentRing.allocate(
                            ConcurrentAllocationBytes, 16));
                    }
                } catch (...) {
                    workerErrors[worker] = std::current_exception();
                }
            });
        }
        for (auto& worker : workers) worker.join();
        for (const auto& error : workerErrors) {
            if (error) std::rethrow_exception(error);
        }

        std::vector<std::uint64_t> concurrentTokens;
        std::vector<std::uint64_t> concurrentOffsets;
        concurrentTokens.reserve(WorkerCount * AllocationsPerWorker);
        concurrentOffsets.reserve(WorkerCount * AllocationsPerWorker);
        for (const auto& local : workerReservations) {
            check(local.size() == AllocationsPerWorker,
                  "A concurrent producer did not finish all allocations.");
            for (const auto& reservation : local) {
                check(reservation.offsetBytes % 16 == 0,
                      "A concurrent reservation lost its requested alignment.");
                concurrentTokens.push_back(reservation.token);
                concurrentOffsets.push_back(reservation.offsetBytes);
            }
        }
        std::sort(concurrentOffsets.begin(), concurrentOffsets.end());
        check(std::adjacent_find(
                  concurrentOffsets.begin(), concurrentOffsets.end()) ==
                  concurrentOffsets.end(),
              "Concurrent producers received overlapping physical offsets.");
        const auto concurrentAllocatedStats = concurrentRing.stats();
        check(concurrentAllocatedStats.activeReservations ==
                  WorkerCount * AllocationsPerWorker &&
              concurrentAllocatedStats.occupiedBytes == ConcurrentRingBytes &&
              concurrentAllocatedStats.availableBytes == 0,
              "Concurrent allocations corrupted ring occupancy accounting.");

        concurrentRing.retireBatch(concurrentTokens, 77);
        check(concurrentRing.collectCompleted(76) == 0,
              "Concurrent reservations were reclaimed before their shared fence.");
        check(concurrentRing.collectCompleted(77) ==
                  WorkerCount * AllocationsPerWorker,
              "Concurrent reservations were not reclaimed after their shared fence.");
        const auto concurrentStats = concurrentRing.stats();
        check(concurrentStats.activeReservations == 0 &&
              concurrentStats.occupiedBytes == 0 &&
              concurrentStats.availableBytes == ConcurrentRingBytes,
              "Concurrent allocation/retirement did not restore the entire ring.");


        // A cancelled reservation in the middle of the FIFO cannot be
        // reclaimed until every earlier reservation has reached the head.
        nullvi::UploadRingAllocator cancellationHoleRing(128);
        const auto cancellationBlocker = cancellationHoleRing.allocate(32, 16);
        const auto cancelledMiddle = cancellationHoleRing.allocate(32, 16);
        const auto cancellationTail = cancellationHoleRing.allocate(16, 16);
        cancellationHoleRing.cancel(cancelledMiddle.token);
        const auto beforeHeadCompletes = cancellationHoleRing.stats();
        check(beforeHeadCompletes.occupiedBytes == 80 &&
              beforeHeadCompletes.payloadBytes == 48 &&
              cancellationHoleRing.collectCompleted(0) == 0,
              "A cancelled middle reservation bypassed an in-flight FIFO head.");

        cancellationHoleRing.retire(cancellationBlocker.token, 5);
        check(cancellationHoleRing.collectCompleted(4) == 0,
              "Cancellation hole was reclaimed before the head fence completed.");
        check(cancellationHoleRing.collectCompleted(5) == 2,
              "Completed head and following cancelled reservation were not reclaimed together.");
        const auto afterHoleDrain = cancellationHoleRing.stats();
        check(afterHoleDrain.activeReservations == 1 &&
              afterHoleDrain.occupiedBytes == 16 &&
              afterHoleDrain.payloadBytes == 16,
              "Draining a cancellation hole corrupted the remaining FIFO tail.");
        cancellationHoleRing.retire(cancellationTail.token, 6);
        check(cancellationHoleRing.collectCompleted(6) == 1 &&
              cancellationHoleRing.stats().availableBytes == 128,
              "The reservation after a cancellation hole did not drain correctly.");


        // Arbitrary positive alignments are supported even when the ring
        // capacity is not divisible by the alignment.
        nullvi::UploadRingAllocator arbitraryAlignmentRing(130);
        const auto arbitrary0 = arbitraryAlignmentRing.allocate(100, 1);
        const auto arbitrary1 = arbitraryAlignmentRing.allocate(20, 1);
        arbitraryAlignmentRing.retire(arbitrary0.token, 1);
        arbitraryAlignmentRing.retire(arbitrary1.token, 2);
        check(arbitraryAlignmentRing.collectCompleted(1) == 1,
              "Arbitrary-alignment setup did not advance the FIFO tail.");
        const auto arbitraryWrapped =
            arbitraryAlignmentRing.allocate(12, 24);
        const auto arbitraryAligned =
            arbitraryAlignmentRing.allocate(8, 24);
        check(arbitraryWrapped.offsetBytes == 0 &&
              arbitraryAligned.offsetBytes == 24 &&
              arbitraryAligned.offsetBytes % 24 == 0,
              "Non-power-of-two alignment was lost after wrapping.");
        arbitraryAlignmentRing.retire(arbitraryWrapped.token, 3);
        arbitraryAlignmentRing.retire(arbitraryAligned.token, 4);
        check(arbitraryAlignmentRing.collectCompleted(2) == 1 &&
              arbitraryAlignmentRing.collectCompleted(3) == 1 &&
              arbitraryAlignmentRing.collectCompleted(4) == 1 &&
              arbitraryAlignmentRing.stats().occupiedBytes == 0,
              "Arbitrary-alignment FIFO reclamation did not fully drain.");

        std::cout << "Upload ring allocator tests: OK\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Upload ring allocator tests failed: "
                  << error.what() << "\n";
        return 1;
    }
}
