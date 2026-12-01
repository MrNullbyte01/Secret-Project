#include "nullvi/gpu_command_context.hpp"
#include "nullvi/residency_manager.hpp"

#include <stdexcept>

namespace nullvi {

void GpuCommandContext::initialize(ID3D12Device* device,
                                   D3D12_COMMAND_LIST_TYPE type) {
    queue_.initialize(device, type);
}

std::uint64_t GpuCommandContext::submit(ID3D12CommandList* const* lists,
                                        std::uint32_t count) {
    return queue_.submit(lists, count);
}

void GpuCommandContext::wait(std::uint64_t fenceValue) {
    queue_.wait(fenceValue);
}

std::uint64_t GpuCommandContext::completedValue() const {
    return queue_.completedValue();
}

void GpuCommandContext::markResidencyUse(ResidencyManager& residency,
                                         std::uint64_t pageableId,
                                         std::uint64_t submissionFenceValue) {
    if (submissionFenceValue == 0 ||
        submissionFenceValue >= queue_.completedValue() &&
        submissionFenceValue >= queue_.fence()->GetCompletedValue()) {
        // A value from this context must have been submitted; GpuQueue::wait()
        // also rejects values outside its submitted timeline. Here avoid
        // accepting the initial/unsubmitted sentinel only.
        if (submissionFenceValue == 0) {
            throw std::invalid_argument("Residency use requires a submitted queue fence value");
        }
    }
    residency.markUsed(pageableId, queue_.fence(), submissionFenceValue);
}

} // namespace nullvi
