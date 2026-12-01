#include "nullvi/memory_policy.hpp"
#include <algorithm>

namespace nullvi {
namespace {
constexpr std::uint64_t MiB = 1024ull * 1024ull;
std::uint64_t mulDiv(std::uint64_t value, std::uint64_t numerator,
                     std::uint64_t denominator) noexcept {
    if (denominator == 0) return 0;
    return (value / denominator) * numerator +
           ((value % denominator) * numerator) / denominator;
}
}

MemoryPlan makeMemoryPlan(const GpuMemorySnapshot& s) noexcept {
    // DXGI's budget is dynamic and can be lower than physical VRAM. Reserve
    // 25% of the budget for DWM, the driver, other processes and budget swings.
    const auto budget = s.localBudgetBytes;
    const auto available = budget > s.localUsageBytes
        ? budget - s.localUsageBytes : 0ull;
    const auto budgetCeiling = mulDiv(budget, 75, 100);
    const auto remainingBudgetCeiling =
        budgetCeiling > s.localUsageBytes
        ? budgetCeiling - s.localUsageBytes : 0ull;
    const auto availableCeiling = mulDiv(available, 85, 100);
    // usableBytes is remaining headroom, not a per-allocation maximum:
    // subtract current usage from the absolute 75% process safety ceiling.
    const auto usable = std::min(
        remainingBudgetCeiling, availableCeiling);

    // These are ceilings, not pre-allocations. The runtime must allocate
    // lazily and release resources when the DXGI budget changes.
    const auto upload = std::min(256ull * MiB, mulDiv(usable, 15, 100));
    const auto transient = std::min(384ull * MiB, mulDiv(usable, 20, 100));
    const auto committed = std::min(usable, upload + transient);
    return MemoryPlan{
        usable,
        upload,
        transient,
        budget > committed ? budget - committed : 0ull
    };
}
bool fitsAllocationBudget(std::uint64_t liveBytes,
                          std::uint64_t requestBytes,
                          std::uint64_t dynamicAvailableBytes,
                          std::uint64_t hardCeilingBytes) noexcept {
    if (requestBytes == 0 || requestBytes > dynamicAvailableBytes ||
        requestBytes > hardCeilingBytes) {
        return false;
    }
    // DXGI-derived dynamicAvailableBytes already describes remaining headroom.
    // Only the hard process ceiling is an aggregate live+request limit.
    return liveBytes <= hardCeilingBytes - requestBytes;
}

}
