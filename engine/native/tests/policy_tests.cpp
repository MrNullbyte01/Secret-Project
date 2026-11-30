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
    std::cout << "NULL-VI memory policy tests passed\n";
}
