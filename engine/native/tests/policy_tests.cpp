#include "nullvi/memory_policy.hpp"
#include <cassert>
#include <cstdint>
#include <iostream>

int main() {
    constexpr std::uint64_t MiB = 1024ull * 1024ull;
    {
        nullvi::GpuMemorySnapshot s{
            4ull * 1024 * MiB, 3ull * 1024 * MiB, 512 * MiB,
            12ull * 1024 * MiB, 2ull * 1024 * MiB
        };
        const auto p = nullvi::makeMemoryPlan(s);
        assert(p.usableBytes <= s.localBudgetBytes);
        assert(p.usableBytes <= (s.localBudgetBytes - s.localUsageBytes));
        assert(p.uploadBytes <= 256 * MiB);
        assert(p.transientBytes <= 384 * MiB);
        assert(p.safetyBytes > 0);
    }
    {
        nullvi::GpuMemorySnapshot s{
            4ull * 1024 * MiB, 2ull * 1024 * MiB, 3ull * 1024 * MiB,
            12ull * 1024 * MiB, 2ull * 1024 * MiB
        };
        const auto p = nullvi::makeMemoryPlan(s);
        assert(p.usableBytes == 0);
        assert(p.uploadBytes == 0);
        assert(p.transientBytes == 0);
    }
    {
        nullvi::GpuMemorySnapshot s{};
        const auto p = nullvi::makeMemoryPlan(s);
        assert(p.usableBytes == 0);
    }

    {
        // Aggregate allocation checks must account for already-live bytes,
        // enforce the dynamic budget as well as the hard cap, and avoid
        // unsigned-subtraction underflow at UINT64_MAX boundaries.
        assert(nullvi::fitsAllocationBudget(40, 60, 100, 128));
        assert(!nullvi::fitsAllocationBudget(41, 60, 100, 128));
        assert(!nullvi::fitsAllocationBudget(0, 0, 100, 128));
        assert(!nullvi::fitsAllocationBudget(0, 129, 256, 128));
        assert(!nullvi::fitsAllocationBudget(100, 1, 100, 128));
        assert(!nullvi::fitsAllocationBudget(
            UINT64_MAX, 1, UINT64_MAX, UINT64_MAX));
        assert(nullvi::fitsAllocationBudget(
            0, UINT64_MAX, UINT64_MAX, UINT64_MAX));
    }
    {
        // Dynamic local headroom shrinks under external GPU pressure even
        // when physical VRAM and non-local/shared budgets remain unchanged.
        nullvi::GpuMemorySnapshot lowPressure{
            4ull * 1024 * MiB, 3ull * 1024 * MiB, 256 * MiB,
            12ull * 1024 * MiB, 2ull * 1024 * MiB
        };
        nullvi::GpuMemorySnapshot highPressure = lowPressure;
        highPressure.localUsageBytes = 2ull * 1024 * MiB;
        const auto lowPlan = nullvi::makeMemoryPlan(lowPressure);
        const auto highPlan = nullvi::makeMemoryPlan(highPressure);
        assert(highPlan.usableBytes < lowPlan.usableBytes);
        assert(highPlan.uploadBytes < lowPlan.uploadBytes);
        assert(highPlan.transientBytes < lowPlan.transientBytes);
    }

    std::cout << "NULL-VI memory policy tests passed\n";
}
