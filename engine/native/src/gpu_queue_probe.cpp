#include "nullvi/gpu_queue_probe.hpp"
#include "nullvi/gpu_command_context.hpp"
#include "nullvi/descriptor_heap.hpp"

#include <array>
#include <limits>
#include <stdexcept>
#include <utility>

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

    Microsoft::WRL::ComPtr<ID3D12CommandAllocator> computeAllocator;
    hr = device->CreateCommandAllocator(
        D3D12_COMMAND_LIST_TYPE_COMPUTE, IID_PPV_ARGS(&computeAllocator));
    if (FAILED(hr)) {
        throw std::runtime_error(
            "CreateCommandAllocator failed in queue-type validation smoke");
    }
    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> computeList;
    hr = device->CreateCommandList(
        0, D3D12_COMMAND_LIST_TYPE_COMPUTE, computeAllocator.Get(), nullptr,
        IID_PPV_ARGS(&computeList));
    if (FAILED(hr)) {
        throw std::runtime_error(
            "CreateCommandList failed in queue-type validation smoke");
    }
    hr = computeList->Close();
    if (FAILED(hr)) {
        throw std::runtime_error(
            "Close command list failed in queue-type validation smoke");
    }
    ID3D12CommandList* mismatchedLists[] = {computeList.Get()};
    bool rejectedMismatchedType = false;
    try {
        (void)context.submit(mismatchedLists, 1);
    } catch (const std::invalid_argument&) {
        rejectedMismatchedType = true;
    }
    if (!rejectedMismatchedType ||
        context.queue().lastSubmittedValue() != 0) {
        throw std::runtime_error(
            "DIRECT queue accepted a COMPUTE command list or advanced its fence.");
    }

    DescriptorHeapArena descriptors(
        device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 4, false);
    auto descriptor = descriptors.allocate();

    // A fence value that this context has not submitted must never release a slot.
    bool rejectedForeignFence = false;
    try {
        context.retireDescriptor(std::move(descriptor), 1);
    } catch (const std::invalid_argument&) {
        rejectedForeignFence = true;
    }
    if (!rejectedForeignFence || !descriptor || descriptors.liveCount() != 1) {
        throw std::runtime_error(
            "Command context accepted an unsubmitted fence for descriptor retirement");
    }

    std::array<ID3D12CommandList*, 1> lists{commandList.Get()};
    const std::uint64_t submitted = context.submit(lists.data(),
        static_cast<std::uint32_t>(lists.size()));
    if (submitted == 0) {
        throw std::runtime_error("Queue smoke returned an invalid fence value");
    }
    const std::uint64_t signaled = context.queue().signal();
    if (signaled != submitted + 1 ||
        !context.queue().isSubmitted(signaled)) {
        throw std::runtime_error(
            "Queue-owned signal did not advance the shared monotonic fence timeline");
    }
    bool rejectedStaleSubmittedFence = false;
    try {
        context.retireDescriptor(std::move(descriptor), submitted);
    } catch (const std::invalid_argument&) {
        rejectedStaleSubmittedFence = true;
    }
    if (!rejectedStaleSubmittedFence || !descriptor ||
        descriptors.liveCount() != 1) {
        throw std::runtime_error(
            "Command context accepted a stale submitted fence for descriptor retirement.");
    }

    context.retireDescriptor(std::move(descriptor), signaled);
    if (descriptors.pendingReleaseCount() != 1 || descriptors.liveCount() != 1) {
        throw std::runtime_error(
            "Descriptor was not retained pending the command context fence");
    }

    // A fast GPU may complete before the first query; this is valid.
    context.wait(signaled);
    if (context.completedValue() < signaled) {
        throw std::runtime_error("D3D12 queue fence did not reach its submitted value");
    }
    if (descriptors.collectCompleted() != 1 ||
        descriptors.liveCount() != 0 || descriptors.freeCount() != descriptors.capacity()) {
        throw std::runtime_error(
            "Descriptor slot was not reclaimed after its command context fence completed");
    }

    // Verify the context destructor drains its last submission before the
    // caller-owned command allocator/list and tracked resources are released.
    Microsoft::WRL::ComPtr<ID3D12Fence> destructionFence;
    Microsoft::WRL::ComPtr<ID3D12CommandAllocator> destructionAllocator;
    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> destructionList;
    std::uint64_t destructionFenceValue = 0;
    {
        GpuCommandContext drainingContext;
        drainingContext.initialize(device, D3D12_COMMAND_LIST_TYPE_DIRECT);
        hr = device->CreateCommandAllocator(
            D3D12_COMMAND_LIST_TYPE_DIRECT,
            IID_PPV_ARGS(&destructionAllocator));
        if (FAILED(hr)) {
            throw std::runtime_error(
                "CreateCommandAllocator failed in context-destruction smoke");
        }
        hr = device->CreateCommandList(
            0, D3D12_COMMAND_LIST_TYPE_DIRECT, destructionAllocator.Get(),
            nullptr, IID_PPV_ARGS(&destructionList));
        if (FAILED(hr)) {
            throw std::runtime_error(
                "CreateCommandList failed in context-destruction smoke");
        }
        hr = destructionList->Close();
        if (FAILED(hr)) {
            throw std::runtime_error(
                "Close command list failed in context-destruction smoke");
        }
        ID3D12CommandList* drainLists[] = {destructionList.Get()};
        destructionFenceValue = drainingContext.submit(drainLists, 1);
        destructionFence = drainingContext.queue().fence();
    }
    const auto destructionCompleted =
        destructionFence ? destructionFence->GetCompletedValue()
                         : (std::numeric_limits<std::uint64_t>::max)();
    if (!destructionFence ||
        destructionCompleted == (std::numeric_limits<std::uint64_t>::max)() ||
        destructionCompleted < destructionFenceValue) {
        throw std::runtime_error(
            "GpuCommandContext released tracked work before its last queue fence completed");
    }
    return submitted;
}

} // namespace nullvi
