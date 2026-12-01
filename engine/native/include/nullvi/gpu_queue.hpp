#pragma once

#include <d3d12.h>
#include <wrl/client.h>
#include <cstdint>
#include <mutex>

namespace nullvi {

// Owns one D3D12 queue and its monotonically increasing fence timeline.
// submit() serializes ExecuteCommandLists + Signal so returned values describe
// the exact submission order on this queue.
class GpuQueue {
public:
    GpuQueue() = default;
    ~GpuQueue();

    GpuQueue(const GpuQueue&) = delete;
    GpuQueue& operator=(const GpuQueue&) = delete;

    void initialize(ID3D12Device* device,
                    D3D12_COMMAND_LIST_TYPE type = D3D12_COMMAND_LIST_TYPE_DIRECT);
    std::uint64_t submit(ID3D12CommandList* const* commandLists,
                         std::uint32_t count);
    // Adds a fence point after all work already enqueued on this queue.
    // Used by queue-owned subsystems such as tiled-resource mapping.
    std::uint64_t signal();
    void wait(std::uint64_t fenceValue, std::uint32_t timeoutMs = 30000);
    std::uint64_t completedValue() const;
    // Highest fence value successfully submitted to this queue, or zero if idle.
    std::uint64_t lastSubmittedValue() const;
    bool isComplete(std::uint64_t fenceValue) const;
    bool isSubmitted(std::uint64_t fenceValue) const;
    ID3D12CommandQueue* queue() const noexcept { return queue_.Get(); }
    ID3D12Fence* fence() const noexcept { return fence_.Get(); }
    HRESULT deviceRemovedReason() const noexcept;
    D3D12_COMMAND_LIST_TYPE type() const noexcept { return type_; }

private:
    friend class UploadRing;
    friend class GpuCommandContext;
    std::unique_lock<std::mutex> lockSubmissionTimeline() const;
    std::uint64_t lastSubmittedValueLocked() const noexcept;

    Microsoft::WRL::ComPtr<ID3D12Device> device_;
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> queue_;
    Microsoft::WRL::ComPtr<ID3D12Fence> fence_;
    void* event_{};
    std::uint64_t nextFenceValue_{1};
    D3D12_COMMAND_LIST_TYPE type_{D3D12_COMMAND_LIST_TYPE_DIRECT};
    mutable std::mutex submitMutex_;
    mutable std::mutex waitMutex_;
};

} // namespace nullvi
