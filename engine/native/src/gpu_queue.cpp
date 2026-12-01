#include "nullvi/gpu_queue.hpp"

#include <windows.h>
#include <stdexcept>
#include <string>
#include <utility>

namespace nullvi {
namespace {
[[noreturn]] void fail(const char* operation, HRESULT hr) {
    throw std::runtime_error(std::string(operation) + " failed (HRESULT " +
        std::to_string(static_cast<unsigned long>(hr)) + ")");
}
}

GpuQueue::~GpuQueue() {
    if (event_) {
        CloseHandle(static_cast<HANDLE>(event_));
        event_ = nullptr;
    }
}

void GpuQueue::initialize(ID3D12Device* device, D3D12_COMMAND_LIST_TYPE type) {
    if (!device) throw std::invalid_argument("D3D12 device pointer is null");
    if (type == D3D12_COMMAND_LIST_TYPE_BUNDLE) {
        throw std::invalid_argument(
            "A D3D12 BUNDLE is not a command-queue type.");
    }
    if (queue_ || fence_ || event_ || device_) {
        throw std::logic_error("GpuQueue is already initialized");
    }

    D3D12_COMMAND_QUEUE_DESC desc{};
    desc.Type = type;
    desc.Priority = D3D12_COMMAND_QUEUE_PRIORITY_NORMAL;
    desc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
    desc.NodeMask = 0;

    // Build into local handles first. If any step fails, the object remains
    // uninitialized and the caller may safely retry initialize().
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> newQueue;
    Microsoft::WRL::ComPtr<ID3D12Fence> newFence;
    HRESULT hr = device->CreateCommandQueue(&desc, IID_PPV_ARGS(&newQueue));
    if (FAILED(hr)) fail("CreateCommandQueue", hr);
    hr = device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&newFence));
    if (FAILED(hr)) fail("CreateFence", hr);

    HANDLE newEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!newEvent) {
        const DWORD error = GetLastError();
        throw std::runtime_error("CreateEventW failed for D3D12 fence wait (Win32 error " +
            std::to_string(error) + ")");
    }

    device_ = device;
    queue_ = std::move(newQueue);
    fence_ = std::move(newFence);
    event_ = newEvent;
    type_ = type;
}

std::uint64_t GpuQueue::submit(ID3D12CommandList* const* commandLists,
                               std::uint32_t count) {
    if (!queue_ || !fence_) throw std::logic_error("GpuQueue is not initialized");
    if (!commandLists || count == 0) {
        throw std::invalid_argument("GpuQueue submit requires at least one command list");
    }
    for (std::uint32_t i = 0; i < count; ++i) {
        if (!commandLists[i]) {
            throw std::invalid_argument("GpuQueue submit received a null command list");
        }
        if (commandLists[i]->GetType() != type_) {
            throw std::invalid_argument(
                "GpuQueue rejected a command list whose type does not match the queue.");
        }
    }

    std::lock_guard lock(submitMutex_);
    const std::uint64_t value = nextFenceValue_;
    if (value == UINT64_MAX) {
        throw std::overflow_error("D3D12 queue fence timeline exhausted");
    }
    queue_->ExecuteCommandLists(count, commandLists);
    // If Signal fails, ExecuteCommandLists has already been enqueued. Treat
    // this as a device/queue failure; no completion value can be returned.
    const HRESULT hr = queue_->Signal(fence_.Get(), value);
    if (FAILED(hr)) fail("ID3D12CommandQueue::Signal", hr);
    ++nextFenceValue_;
    return value;
}

std::uint64_t GpuQueue::signal() {
    if (!queue_ || !fence_) throw std::logic_error("GpuQueue is not initialized");
    std::lock_guard lock(submitMutex_);
    const std::uint64_t value = nextFenceValue_;
    if (value == UINT64_MAX) {
        throw std::overflow_error("D3D12 queue fence timeline exhausted");
    }
    const HRESULT hr = queue_->Signal(fence_.Get(), value);
    if (FAILED(hr)) fail("ID3D12CommandQueue::Signal", hr);
    ++nextFenceValue_;
    return value;
}

void GpuQueue::wait(std::uint64_t fenceValue, std::uint32_t timeoutMs) {
    if (!queue_ || !fence_ || !event_) {
        throw std::logic_error("GpuQueue is not initialized");
    }
    if (fenceValue == 0) return;

    {
        std::lock_guard submitLock(submitMutex_);
        if (fenceValue >= nextFenceValue_) {
            throw std::invalid_argument(
                "GpuQueue cannot wait for a fence value that has not been submitted");
        }
    }

    std::lock_guard lock(waitMutex_);
    const ULONGLONG startTick = GetTickCount64();
    for (;;) {
        const std::uint64_t completed = fence_->GetCompletedValue();
        if (completed == UINT64_MAX) {
            fail("D3D12 device removed while waiting", device_->GetDeviceRemovedReason());
        }
        if (completed >= fenceValue) return;

        HRESULT hr = fence_->SetEventOnCompletion(
            fenceValue, static_cast<HANDLE>(event_));
        if (FAILED(hr)) fail("ID3D12Fence::SetEventOnCompletion", hr);

        DWORD remaining = INFINITE;
        if (timeoutMs != INFINITE) {
            const ULONGLONG elapsed = GetTickCount64() - startTick;
            if (elapsed >= timeoutMs) {
                throw std::runtime_error("Timed out waiting for D3D12 queue fence");
            }
            remaining = static_cast<DWORD>(timeoutMs - elapsed);
        }

        const DWORD result = WaitForSingleObject(static_cast<HANDLE>(event_), remaining);
        if (result == WAIT_TIMEOUT) {
            throw std::runtime_error("Timed out waiting for D3D12 queue fence");
        }
        if (result != WAIT_OBJECT_0) {
            const DWORD error = GetLastError();
            throw std::runtime_error("WaitForSingleObject failed for D3D12 fence (Win32 error " +
                std::to_string(error) + ")");
        }
        // Re-check the actual fence value. An auto-reset event may have been
        // signaled by an earlier timed-out wait for a different value.
    }
}

std::uint64_t GpuQueue::completedValue() const {
    if (!fence_) throw std::logic_error("GpuQueue is not initialized");
    const std::uint64_t value = fence_->GetCompletedValue();
    if (value == UINT64_MAX) {
        fail("D3D12 device removed while querying fence", device_->GetDeviceRemovedReason());
    }
    return value;
}

bool GpuQueue::isComplete(std::uint64_t fenceValue) const {
    return fenceValue == 0 || completedValue() >= fenceValue;
}

std::uint64_t GpuQueue::lastSubmittedValue() const {
    if (!queue_ || !fence_) {
        throw std::logic_error("GpuQueue is not initialized");
    }
    std::lock_guard lock(submitMutex_);
    return nextFenceValue_ - 1u;
}

std::unique_lock<std::mutex> GpuQueue::lockSubmissionTimeline() const {
    if (!queue_ || !fence_) {
        throw std::logic_error("GpuQueue is not initialized");
    }
    return std::unique_lock<std::mutex>(submitMutex_);
}

std::uint64_t GpuQueue::lastSubmittedValueLocked() const noexcept {
    return nextFenceValue_ - 1u;
}

bool GpuQueue::isSubmitted(std::uint64_t fenceValue) const {
    if (!queue_ || !fence_) return false;
    if (fenceValue == 0) return false;
    std::lock_guard lock(submitMutex_);
    return fenceValue < nextFenceValue_;
}

HRESULT GpuQueue::deviceRemovedReason() const noexcept {
    return device_ ? device_->GetDeviceRemovedReason() : E_POINTER;
}

} // namespace nullvi
