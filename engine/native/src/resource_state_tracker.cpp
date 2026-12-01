#include "nullvi/resource_state_tracker.hpp"
#include <algorithm>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>

namespace nullvi {

UINT ResourceStateTracker::subresourceCount(ID3D12Resource* resource) {
    if (!resource) {
        throw std::invalid_argument("Cannot inspect subresources of a null D3D12 resource.");
    }

    const auto desc = resource->GetDesc();
    const UINT mipLevels = desc.MipLevels == 0 ? 1u : desc.MipLevels;
    const UINT arraySize =
        desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D
            ? 1u : static_cast<UINT>(desc.DepthOrArraySize);

    UINT planeCount = 1;
    if (desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE1D ||
        desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D) {
        if (desc.Format != DXGI_FORMAT_UNKNOWN) {
            Microsoft::WRL::ComPtr<ID3D12Device> device;
            const HRESULT deviceHr = resource->GetDevice(IID_PPV_ARGS(&device));
            if (FAILED(deviceHr) || !device) {
                throw std::runtime_error(
                    "ResourceStateTracker could not retrieve the resource device.");
            }

            D3D12_FEATURE_DATA_FORMAT_INFO formatInfo{};
            formatInfo.Format = desc.Format;
            const HRESULT formatHr = device->CheckFeatureSupport(
                D3D12_FEATURE_FORMAT_INFO, &formatInfo, sizeof(formatInfo));
            if (FAILED(formatHr) || formatInfo.PlaneCount == 0) {
                throw std::runtime_error(
                    "ResourceStateTracker could not determine texture plane count.");
            }
            planeCount = formatInfo.PlaneCount;
        }
    }

    const std::uint64_t count =
        static_cast<std::uint64_t>(mipLevels) * arraySize * planeCount;
    if (count == 0 || count > std::numeric_limits<UINT>::max()) {
        throw std::overflow_error(
            "D3D12 resource subresource count is invalid or too large.");
    }
    return static_cast<UINT>(count);
}

void ResourceStateTracker::registerResource(
    ID3D12Resource* resource, D3D12_RESOURCE_STATES initialState) {
    if (!resource) {
        throw std::invalid_argument("Cannot register a null D3D12 resource.");
    }

    Entry entry{};
    entry.resource = resource;
    entry.subresourceStates.assign(subresourceCount(resource), initialState);

    std::lock_guard<std::mutex> lock(mutex_);
    const auto [it, inserted] =
        resources_.emplace(resource, std::move(entry));
    if (!inserted) {
        throw std::invalid_argument(
            "D3D12 resource is already registered with ResourceStateTracker.");
    }
}

bool ResourceStateTracker::unregisterResource(
    ID3D12Resource* resource) noexcept {
    if (!resource) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    return resources_.erase(resource) != 0;
}

void ResourceStateTracker::transitionAll(
    ID3D12GraphicsCommandList* commandList,
    ID3D12Resource* resource,
    D3D12_RESOURCE_STATES after) {
    if (!commandList || !resource) {
        throw std::invalid_argument(
            "ResourceStateTracker transition requires a command list and resource.");
    }

    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = resources_.find(resource);
    if (it == resources_.end()) {
        throw std::invalid_argument(
            "D3D12 resource is not registered with ResourceStateTracker.");
    }

    auto& states = it->second.subresourceStates;
    bool uniform = true;
    for (std::size_t i = 1; i < states.size(); ++i) {
        if (states[i] != states[0]) {
            uniform = false;
            break;
        }
    }

    if (uniform) {
        if (states[0] == after) {
            return;
        }
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition.pResource = resource;
        barrier.Transition.Subresource =
            D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        barrier.Transition.StateBefore = states[0];
        barrier.Transition.StateAfter = after;
        commandList->ResourceBarrier(1, &barrier);
        std::fill(states.begin(), states.end(), after);
        return;
    }

    std::vector<D3D12_RESOURCE_BARRIER> barriers;
    barriers.reserve(states.size());
    for (UINT subresource = 0; subresource < states.size(); ++subresource) {
        if (states[subresource] == after) {
            continue;
        }
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition.pResource = resource;
        barrier.Transition.Subresource = subresource;
        barrier.Transition.StateBefore = states[subresource];
        barrier.Transition.StateAfter = after;
        barriers.push_back(barrier);
    }
    if (!barriers.empty()) {
        commandList->ResourceBarrier(
            static_cast<UINT>(barriers.size()), barriers.data());
        std::fill(states.begin(), states.end(), after);
    }
}

void ResourceStateTracker::transitionSubresource(
    ID3D12GraphicsCommandList* commandList,
    ID3D12Resource* resource,
    UINT subresource,
    D3D12_RESOURCE_STATES after) {
    if (!commandList || !resource) {
        throw std::invalid_argument(
            "ResourceStateTracker transition requires a command list and resource.");
    }

    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = resources_.find(resource);
    if (it == resources_.end()) {
        throw std::invalid_argument(
            "D3D12 resource is not registered with ResourceStateTracker.");
    }
    auto& states = it->second.subresourceStates;
    if (subresource >= states.size()) {
        throw std::out_of_range(
            "D3D12 subresource index exceeds the tracked resource range.");
    }
    if (states[subresource] == after) {
        return;
    }

    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = resource;
    barrier.Transition.Subresource = subresource;
    barrier.Transition.StateBefore = states[subresource];
    barrier.Transition.StateAfter = after;
    commandList->ResourceBarrier(1, &barrier);
    states[subresource] = after;
}

void ResourceStateTracker::uavBarrier(
    ID3D12GraphicsCommandList* commandList,
    ID3D12Resource* resource) {
    if (!commandList) {
        throw std::invalid_argument(
            "ResourceStateTracker UAV barrier requires a command list.");
    }
    if (resource) {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = resources_.find(resource);
        if (it == resources_.end()) {
            throw std::invalid_argument(
                "D3D12 resource is not registered with ResourceStateTracker.");
        }
        for (const auto trackedState : it->second.subresourceStates) {
            if ((trackedState & D3D12_RESOURCE_STATE_UNORDERED_ACCESS) == 0) {
                throw std::invalid_argument(
                    "Resource-specific UAV barrier requires every subresource to be in UNORDERED_ACCESS state.");
            }
        }
    }

    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    barrier.UAV.pResource = resource;
    commandList->ResourceBarrier(1, &barrier);
}

D3D12_RESOURCE_STATES ResourceStateTracker::state(
    ID3D12Resource* resource, UINT subresource) const {
    if (!resource) {
        throw std::invalid_argument("Cannot query state of a null D3D12 resource.");
    }
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = resources_.find(resource);
    if (it == resources_.end()) {
        throw std::invalid_argument(
            "D3D12 resource is not registered with ResourceStateTracker.");
    }
    if (subresource >= it->second.subresourceStates.size()) {
        throw std::out_of_range(
            "D3D12 subresource index exceeds the tracked resource range.");
    }
    return it->second.subresourceStates[subresource];
}

std::size_t ResourceStateTracker::trackedResourceCount() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return resources_.size();
}

} // namespace nullvi
