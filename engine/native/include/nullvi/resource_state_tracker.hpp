#pragma once

#include <d3d12.h>
#include <cstddef>
#include <mutex>
#include <unordered_map>
#include <vector>
#include <wrl/client.h>

namespace nullvi {

// Tracks D3D12 resource states per subresource and emits transition/UAV barriers.
// The tracker retains registered resources; callers must unregister only after
// all command lists referencing a resource have completed on the GPU.
class ResourceStateTracker {
public:
    void registerResource(ID3D12Resource* resource,
                          D3D12_RESOURCE_STATES initialState);
    bool unregisterResource(ID3D12Resource* resource) noexcept;

    void transitionAll(ID3D12GraphicsCommandList* commandList,
                       ID3D12Resource* resource,
                       D3D12_RESOURCE_STATES after);
    void transitionSubresource(ID3D12GraphicsCommandList* commandList,
                               ID3D12Resource* resource,
                               UINT subresource,
                               D3D12_RESOURCE_STATES after);
    void uavBarrier(ID3D12GraphicsCommandList* commandList,
                    ID3D12Resource* resource = nullptr);

    D3D12_RESOURCE_STATES state(ID3D12Resource* resource,
                                UINT subresource = 0) const;
    std::size_t trackedResourceCount() const noexcept;

private:
    struct Entry {
        Microsoft::WRL::ComPtr<ID3D12Resource> resource;
        std::vector<D3D12_RESOURCE_STATES> subresourceStates;
    };

    static UINT subresourceCount(ID3D12Resource* resource);

    mutable std::mutex mutex_;
    std::unordered_map<ID3D12Resource*, Entry> resources_;
};

} // namespace nullvi
