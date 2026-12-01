#include "nullvi/gpu_queue_probe.hpp"
#include "nullvi/gpu_command_context.hpp"

#include <array>
#include <stdexcept>

namespace nullvi {

std::uint64_t runGpuQueueSmoke(ID3D12Device* device) {
    if (!device) {
        throw std::invalid_argument("D3D12 device pointer is null");
    }

    GpuCommandContext context;
    context.initialize(device, D3D12_COMMAND_LIST_TYPE_DIRECT);

    Microsoft::WRL::ComPtr<ID3D12CommandAllocator> allocator;
    HRESULT hr = device->CreateCommandAllocator(
        D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator));
    if (FAILED(hr)) {
        throw std::runtime_error("CreateCommandAllocator failed in queue smoke");
    }

    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> commandList;
    hr = device->CreateCommandList(
        0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr,
        IID_PPV_ARGS(&commandList));
    if (FAILED(hr)) {
        throw std::runtime_error("CreateCommandList failed in queue smoke");
    }
    hr = commandList->Close();
    if (FAILED(hr)) {
        throw std::runtime_error("Close command list failed in queue smoke");
    }

    std::array<ID3D12CommandList*, 1> lists{commandList.Get()};
    const std::uint64_t submitted = context.submit(lists.data(),
        static_cast<std::uint32_t>(lists.size()));
    if (submitted == 0 || context.completedValue() >= submitted) {
        // A fast GPU may complete before the first query; this is valid.
        if (submitted == 0) {
            throw std::runtime_error("Queue smoke returned an invalid fence value");
        }
    }
    context.wait(submitted);
    if (!queue.isComplete(submitted) || context.completedValue() < submitted) {
        throw std::runtime_error("D3D12 queue fence did not reach its submitted value");
    }
    return submitted;
}

} // namespace nullvi
