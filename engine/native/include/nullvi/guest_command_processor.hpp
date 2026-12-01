#pragma once

#include "nullvi/guest_command_stream.hpp"
#include "nullvi/resource_state_tracker.hpp"

#include <cstdint>
#include <mutex>
#include <unordered_map>
#include <wrl/client.h>

namespace nullvi {

// Maps NULL-VI NVC1 resource IDs to host resources and records decoded commands.
// This is an internal host command processor, not an Xbox packet decoder.
class GuestCommandProcessor {
public:
    void registerResource(std::uint32_t guestResourceId,
                          ID3D12Resource* hostResource);
    bool unregisterResource(std::uint32_t guestResourceId) noexcept;

    // Validates the full stream and expected before-states before recording any
    // barriers. Queue submission and command-list lifetime remain caller-owned.
    void record(std::span<const std::byte> stream,
                ID3D12GraphicsCommandList* commandList,
                ResourceStateTracker& states) const;

    std::size_t registeredResourceCount() const noexcept;

private:
    mutable std::mutex mutex_;
    std::unordered_map<std::uint32_t,
                       Microsoft::WRL::ComPtr<ID3D12Resource>> resources_;
};

} // namespace nullvi
