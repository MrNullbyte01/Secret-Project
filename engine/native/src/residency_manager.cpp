#include "nullvi/residency_manager.hpp"
#include <algorithm>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace nullvi {
namespace {
[[noreturn]] void fail(const char* operation, HRESULT hr) {
    throw std::runtime_error(std::string(operation) + " failed (HRESULT " +
        std::to_string(static_cast<unsigned long>(hr)) + ")");
}

std::uint64_t saturatingAdd(
    std::uint64_t left, std::uint64_t right) noexcept {
    return right > std::numeric_limits<std::uint64_t>::max() - left
        ? std::numeric_limits<std::uint64_t>::max()
        : left + right;
}
}

ResidencyManager::ResidencyManager(ID3D12Device* device, IDXGIAdapter3* adapter,
                                   std::uint32_t safeBudgetPercent)
    : device_(device), adapter_(adapter), safeBudgetPercent_(safeBudgetPercent) {
    if (!device || !adapter) {
        throw std::invalid_argument("ResidencyManager requires a D3D12 device and IDXGIAdapter3.");
    }
    if (safeBudgetPercent < 50 || safeBudgetPercent > 90) {
        throw std::invalid_argument("Residency safe budget must be between 50 and 90 percent.");
    }
}

void ResidencyManager::registerPageable(
    std::uint64_t id, ID3D12Pageable* pageable,
    std::uint64_t allocationBytes, std::uint32_t priority,
    bool initiallyResident) {
    if (id == 0 || !pageable || allocationBytes == 0) {
        throw std::invalid_argument("Residency registration requires non-zero ID, object and allocation size.");
    }

    std::lock_guard<std::mutex> lock(mutex_);
    Entry entry{};
    entry.pageable = pageable;
    entry.allocationBytes = allocationBytes;
    entry.priority = priority;
    entry.resident = initiallyResident;
    entry.lastTouch = ++clock_;
    if (!entries_.emplace(id, std::move(entry)).second) {
        throw std::runtime_error("Residency manager rejected a duplicate pageable ID.");
    }
}

void ResidencyManager::unregisterPageable(std::uint64_t id) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = entries_.find(id);
    if (it == entries_.end()) {
        throw std::out_of_range("Residency pageable ID is not registered.");
    }
    if (it->second.resident && !evictLocked(it->second)) {
        throw std::runtime_error("Cannot unregister a resident pageable while its last GPU use is in flight.");
    }
    entries_.erase(it);
}

void ResidencyManager::markUsed(
    std::uint64_t id, ID3D12Fence* fence, std::uint64_t fenceValue) {
    if (!fence || fenceValue == 0) {
        throw std::invalid_argument("Residency use tracking requires a fence and non-zero value.");
    }
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = entries_.find(id);
    if (it == entries_.end()) {
        throw std::out_of_range("Cannot mark an unregistered pageable as used.");
    }
    auto& entry = it->second;
    if (!entry.resident) {
        throw std::logic_error("Cannot mark a non-resident pageable as used by a new GPU submission.");
    }

    // Drop completed fences from other queue objects before retaining a new
    // timeline. Keep this fence's prior high-water mark so stale submissions
    // on the same queue are still rejected.
    entry.lastUseFences.erase(
        std::remove_if(
            entry.lastUseFences.begin(), entry.lastUseFences.end(),
            [fence](const QueueUseFence& use) {
                if (!use.fence || use.fence.Get() == fence) return false;
                const UINT64 completed = use.fence->GetCompletedValue();
                return completed != std::numeric_limits<UINT64>::max() &&
                       completed >= use.value;
            }),
        entry.lastUseFences.end());

    const auto existing = std::find_if(
        entry.lastUseFences.begin(), entry.lastUseFences.end(),
        [fence](const QueueUseFence& use) {
            return use.fence.Get() == fence;
        });
    if (existing != entry.lastUseFences.end()) {
        if (fenceValue < existing->value) {
            throw std::invalid_argument(
                "Residency fence value cannot move backwards for the same queue fence.");
        }
        existing->value = fenceValue;
    } else {
        // Retain a COM reference to every distinct queue fence used by this
        // pageable. An unfinished fence from one queue must not block tracking
        // later work from a different queue; eviction checks the complete set.
        QueueUseFence newUse{};
        newUse.fence = fence;
        newUse.value = fenceValue;
        entry.lastUseFences.push_back(std::move(newUse));
    }
    entry.lastTouch = ++clock_;
}

bool ResidencyManager::canEvictLocked(const Entry& entry) const noexcept {
    for (const auto& use : entry.lastUseFences) {
        if (!use.fence || use.value == 0) continue;
        const UINT64 completed = use.fence->GetCompletedValue();
        if (completed == std::numeric_limits<UINT64>::max() ||
            completed < use.value) {
            return false;
        }
    }
    return true;
}

bool ResidencyManager::evictLocked(Entry& entry) {
    if (!entry.resident) return true;
    if (!canEvictLocked(entry)) return false;

    ID3D12Pageable* object = entry.pageable.Get();
    const HRESULT hr = device_->Evict(1, &object);
    if (FAILED(hr)) fail("ID3D12Device::Evict", hr);
    entry.resident = false;
    // All tracked queue fences are complete at this point. Drop their COM
    // references so resources reused across many residency cycles do not
    // accumulate fence objects from queues that are no longer active.
    entry.lastUseFences.clear();
    return true;
}

std::uint64_t ResidencyManager::residentBytesLocked() const noexcept {
    std::uint64_t total = 0;
    for (const auto& [id, entry] : entries_) {
        (void)id;
        if (entry.resident) {
            total = saturatingAdd(total, entry.allocationBytes);
        }
    }
    return total;
}

std::uint64_t ResidencyManager::percentage(
    std::uint64_t value, std::uint32_t percent) noexcept {
    return (value / 100) * percent + ((value % 100) * percent) / 100;
}

bool ResidencyManager::makeRoomLocked(
    std::uint64_t requestedBytes, std::uint64_t requestedId) {
    DXGI_QUERY_VIDEO_MEMORY_INFO memory{};
    const HRESULT queryHr = adapter_->QueryVideoMemoryInfo(
        0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &memory);
    if (FAILED(queryHr)) fail("QueryVideoMemoryInfo in ResidencyManager", queryHr);
    if (memory.Budget == 0) {
        throw std::runtime_error("DXGI returned a zero local-memory budget.");
    }

    const std::uint64_t safeBudget =
        percentage(memory.Budget, safeBudgetPercent_);
    if (requestedBytes > safeBudget) return false;
    const auto requested = entries_.find(requestedId);
    if (requested == entries_.end()) {
        throw std::logic_error("Residency target disappeared during budget planning.");
    }
    const std::uint32_t requestedPriority = requested->second.priority;

    // DXGI CurrentUsage can lag just after MakeResident/Evict. Never budget
    // below the manager's own known resident allocations.
    std::uint64_t predictedUsage =
        std::max(memory.CurrentUsage, residentBytesLocked());
    const std::uint64_t targetUsage = safeBudget - requestedBytes;
    if (predictedUsage <= targetUsage) return true;

    std::vector<std::pair<std::uint64_t, std::uint64_t>> candidates;
    candidates.reserve(entries_.size());
    for (const auto& [id, entry] : entries_) {
        // Never evict a more important object to admit a lower-priority one.
        if (id != requestedId && entry.resident &&
            entry.priority <= requestedPriority && canEvictLocked(entry)) {
            candidates.emplace_back(id, entry.lastTouch);
        }
    }
    std::sort(candidates.begin(), candidates.end(),
        [this](const auto& a, const auto& b) {
            const auto& left = entries_.at(a.first);
            const auto& right = entries_.at(b.first);
            if (left.priority != right.priority) return left.priority < right.priority;
            return a.second < b.second;
        });

    for (const auto& candidate : candidates) {
        auto it = entries_.find(candidate.first);
        if (it == entries_.end() || !it->second.resident) continue;
        const auto bytes = it->second.allocationBytes;
        if (!evictLocked(it->second)) continue;
        predictedUsage = predictedUsage > bytes ? predictedUsage - bytes : 0;
        if (predictedUsage <= targetUsage) return true;
    }
    return predictedUsage <= targetUsage;
}

bool ResidencyManager::makeResident(std::uint64_t id) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = entries_.find(id);
    if (it == entries_.end()) {
        throw std::out_of_range("Residency pageable ID is not registered.");
    }
    auto& entry = it->second;
    if (entry.resident) {
        entry.lastTouch = ++clock_;
        return true;
    }
    if (!makeRoomLocked(entry.allocationBytes, id)) return false;

    ID3D12Pageable* object = entry.pageable.Get();
    const HRESULT hr = device_->MakeResident(1, &object);
    if (hr == E_OUTOFMEMORY) return false;
    if (FAILED(hr)) fail("ID3D12Device::MakeResident", hr);
    entry.resident = true;
    entry.lastTouch = ++clock_;
    return true;
}

bool ResidencyManager::evict(std::uint64_t id) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = entries_.find(id);
    if (it == entries_.end()) {
        throw std::out_of_range("Residency pageable ID is not registered.");
    }
    const bool result = evictLocked(it->second);
    if (result) it->second.lastTouch = ++clock_;
    return result;
}

bool ResidencyManager::isResident(std::uint64_t id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = entries_.find(id);
    if (it == entries_.end()) {
        throw std::out_of_range("Residency pageable ID is not registered.");
    }
    return it->second.resident;
}

ResidencyStats ResidencyManager::stats() const {
    std::lock_guard<std::mutex> lock(mutex_);
    DXGI_QUERY_VIDEO_MEMORY_INFO memory{};
    const HRESULT hr = adapter_->QueryVideoMemoryInfo(
        0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &memory);
    if (FAILED(hr)) fail("QueryVideoMemoryInfo for residency stats", hr);

    ResidencyStats result{};
    result.pageableCount = entries_.size();
    result.localBudgetBytes = memory.Budget;
    result.localUsageBytes = memory.CurrentUsage;
    result.safeBudgetBytes = percentage(memory.Budget, safeBudgetPercent_);
    for (const auto& [id, entry] : entries_) {
        (void)id;
        result.trackedBytes =
            saturatingAdd(result.trackedBytes, entry.allocationBytes);
        result.trackedQueueFenceCount += entry.lastUseFences.size();
        if (entry.resident) {
            ++result.residentCount;
            result.residentBytes =
                saturatingAdd(result.residentBytes, entry.allocationBytes);
        }
    }
    return result;
}

} // namespace nullvi
