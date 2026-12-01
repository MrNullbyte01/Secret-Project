#include "nullvi/guest_command_processor.hpp"

#include <stdexcept>
#include <unordered_map>
#include <utility>
#include <vector>

namespace nullvi {

void GuestCommandProcessor::registerResource(
    std::uint32_t guestResourceId, ID3D12Resource* hostResource) {
    if (guestResourceId == 0 || !hostResource) {
        throw std::invalid_argument(
            "Guest command resource registration requires a nonzero ID and host resource.");
    }
    Microsoft::WRL::ComPtr<ID3D12Resource> retained = hostResource;
    std::lock_guard lock(mutex_);
    const auto [it, inserted] =
        resources_.emplace(guestResourceId, std::move(retained));
    if (!inserted) {
        throw std::invalid_argument(
            "Guest command resource ID is already registered.");
    }
}

bool GuestCommandProcessor::unregisterResource(
    std::uint32_t guestResourceId) noexcept {
    if (guestResourceId == 0) {
        return false;
    }
    std::lock_guard lock(mutex_);
    return resources_.erase(guestResourceId) != 0;
}

void GuestCommandProcessor::record(
    std::span<const std::byte> stream,
    ID3D12GraphicsCommandList* commandList,
    ResourceStateTracker& states) const {
    if (!commandList) {
        throw std::invalid_argument(
            "Guest command processor requires a D3D12 graphics command list.");
    }

    const auto commands = parseGuestCommandStream(stream);
    struct BarrierOperation {
        Microsoft::WRL::ComPtr<ID3D12Resource> resource;
        D3D12_RESOURCE_STATES after{};
    };
    std::vector<BarrierOperation> operations;
    operations.reserve(commands.size());

    std::lock_guard lock(mutex_);
    std::unordered_map<ID3D12Resource*, D3D12_RESOURCE_STATES> simulatedStates;

    // Preflight the entire stream before emitting the first native barrier.
    for (const auto& command : commands) {
        if (command.opcode == GuestCommandOpcode::Nop) {
            continue;
        }
        if (command.opcode != GuestCommandOpcode::BarrierAll) {
            throw std::invalid_argument(
                "Guest command processor encountered an unsupported decoded opcode.");
        }

        const auto resourceIt = resources_.find(command.resourceId);
        if (resourceIt == resources_.end()) {
            throw std::invalid_argument(
                "NVC1 command references an unregistered guest resource ID.");
        }
        auto* hostResource = resourceIt->second.Get();
        auto stateIt = simulatedStates.find(hostResource);
        const auto currentState =
            stateIt == simulatedStates.end()
                ? states.state(hostResource)
                : stateIt->second;
        if (static_cast<std::uint32_t>(currentState) != command.beforeState) {
            throw std::invalid_argument(
                "NVC1 barrier before-state does not match tracked host resource state.");
        }

        const auto after = static_cast<D3D12_RESOURCE_STATES>(command.afterState);
        simulatedStates[hostResource] = after;
        operations.push_back({resourceIt->second, after});
    }

    for (const auto& operation : operations) {
        states.transitionAll(commandList, operation.resource.Get(),
                             operation.after);
    }
}

std::size_t GuestCommandProcessor::registeredResourceCount() const noexcept {
    std::lock_guard lock(mutex_);
    return resources_.size();
}

} // namespace nullvi
