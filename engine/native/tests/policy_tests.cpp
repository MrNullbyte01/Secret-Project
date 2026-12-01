#include "nullvi/memory_policy.hpp"
#include <cstdlib>
#include <cstdint>
#include <iostream>

#define CHECK(expression) do { \
    if (!(expression)) { \
        std::cerr << "Check failed: " << #expression \
                  << " at line " << __LINE__ << "\n"; \
        return EXIT_FAILURE; \
    } \
} while (false)

int main() {
    constexpr std::uint64_t MiB = 1024ull * 1024ull;
    {
        nullvi::GpuMemorySnapshot s{
            4ull * 1024 * MiB, 3ull * 1024 * MiB, 512 * MiB,
            12ull * 1024 * MiB, 2ull * 1024 * MiB
        };
        const auto p = nullvi::makeMemoryPlan(s);
        CHECK(p.usableBytes <= s.localBudgetBytes);
        CHECK(p.usableBytes <= (s.localBudgetBytes - s.localUsageBytes));
        CHECK(p.uploadBytes <= 256 * MiB);
        CHECK(p.transientBytes <= 384 * MiB);
        CHECK(p.safetyBytes > 0);
    }
    {
        nullvi::GpuMemorySnapshot s{
            4ull * 1024 * MiB, 2ull * 1024 * MiB, 3ull * 1024 * MiB,
            12ull * 1024 * MiB, 2ull * 1024 * MiB
        };
        const auto p = nullvi::makeMemoryPlan(s);
        CHECK(p.usableBytes == 0);
        CHECK(p.uploadBytes == 0);
        CHECK(p.transientBytes == 0);
    }
    {
        nullvi::GpuMemorySnapshot s{};
        const auto p = nullvi::makeMemoryPlan(s);
        CHECK(p.usableBytes == 0);
    }

    {
        // Aggregate allocation checks must account for already-live bytes,
        // enforce the dynamic budget as well as the hard cap, and avoid
        // unsigned-subtraction underflow at UINT64_MAX boundaries.
        CHECK(nullvi::fitsAllocationBudget(40, 60, 60, 128));
        CHECK(!nullvi::fitsAllocationBudget(41, 60, 59, 128));
        CHECK(!nullvi::fitsAllocationBudget(69, 60, 60, 128));
        CHECK(!nullvi::fitsAllocationBudget(0, 0, 100, 128));
        CHECK(!nullvi::fitsAllocationBudget(0, 129, 256, 128));
        CHECK(nullvi::fitsAllocationBudget(100, 1, 100, 128));
        CHECK(!nullvi::fitsAllocationBudget(
            UINT64_MAX, 1, 1, UINT64_MAX));
        CHECK(nullvi::fitsAllocationBudget(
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
        CHECK(highPlan.usableBytes < lowPlan.usableBytes);
        CHECK(highPlan.uploadBytes < lowPlan.uploadBytes);
        CHECK(highPlan.transientBytes < lowPlan.transientBytes);
    }

    std::cout << "NULL-VI memory policy tests passed\n";
}
