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
    std::uint64_t usableBytes{};
    std::uint64_t uploadBytes{};
    std::uint64_t transientBytes{};
    std::uint64_t safetyBytes{};
};

// Derives a conservative process-side budget from DXGI's current local-memory
// budget. It never treats shared system RAM as dedicated VRAM.
MemoryPlan makeMemoryPlan(const GpuMemorySnapshot& snapshot) noexcept;

// Returns true only when an allocation fits both the dynamic per-class budget
// and the hard process ceiling after accounting for already-live allocations.
// Subtraction-based comparisons avoid unsigned overflow.
bool fitsAllocationBudget(std::uint64_t liveBytes,
                          std::uint64_t requestBytes,
                          std::uint64_t dynamicAvailableBytes,
                          std::uint64_t hardCeilingBytes) noexcept;
}
