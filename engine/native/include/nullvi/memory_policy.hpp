#pragma once
#include <cstdint>

namespace nullvi {
struct GpuMemorySnapshot {
    std::uint64_t dedicatedBytes{};
    std::uint64_t localBudgetBytes{};
    std::uint64_t localUsageBytes{};
    std::uint64_t sharedBudgetBytes{};
    std::uint64_t sharedUsageBytes{};
};

struct MemoryPlan {
    // Additional allocation headroom after current usage and the safety cap.
    std::uint64_t usableBytes{};
    // Per-class ceilings derived from usableBytes; not pre-allocations.
    std::uint64_t uploadBytes{};
    std::uint64_t transientBytes{};
    // Currently free local budget intentionally left outside usableBytes.
    std::uint64_t safetyBytes{};
};

// Derives a conservative process-side budget from DXGI's current local-memory
// budget. It never treats shared system RAM as dedicated VRAM.
MemoryPlan makeMemoryPlan(const GpuMemorySnapshot& snapshot) noexcept;

// Returns true when the new request fits the currently available dynamic
// headroom and live+request remains under the aggregate hard process ceiling.
// Subtraction-based comparisons avoid unsigned overflow.
bool fitsAllocationBudget(std::uint64_t liveBytes,
                          std::uint64_t requestBytes,
                          std::uint64_t dynamicAvailableBytes,
                          std::uint64_t hardCeilingBytes) noexcept;
}
