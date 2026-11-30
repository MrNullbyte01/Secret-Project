#include "nullvi/descriptor_heap.hpp"
#include <stdexcept>
#include <utility>

namespace nullvi {

DescriptorAllocation::DescriptorAllocation(
    std::shared_ptr<DescriptorHeapState> state,
    DescriptorHandle handle) noexcept
    : state_(std::move(state)), handle_(handle) {}

DescriptorAllocation::DescriptorAllocation(DescriptorAllocation&& other) noexcept
    : state_(std::move(other.state_)), handle_(other.handle_) {
    other.handle_ = {};
}

DescriptorAllocation& DescriptorAllocation::operator=(DescriptorAllocation&& other) noexcept {
    if (this != &other) {
        reset();
        state_ = std::move(other.state_);
        handle_ = other.handle_;
        other.handle_ = {};
    }
    return *this;
}

DescriptorAllocation::~DescriptorAllocation() {
    reset();
}

void DescriptorAllocation::reset() noexcept {
    auto state = std::move(state_);
    if (!state) return;
    {
        std::lock_guard<std::mutex> lock(state->mutex);
        const auto index = handle_.index;
        if (index < state->generations.size() &&
            state->generations[index] == handle_.generation) {
            state->freeSlots.push_back(index);
            ++state->generations[index];
            if (state->generations[index] == 0) ++state->generations[index];
            if (state->liveCount != 0) --state->liveCount;
        }
    }
    // Keep the shared state alive until after the mutex has been unlocked.
    handle_ = {};
}

DescriptorHeapArena::DescriptorHeapArena(
    ID3D12Device* device, D3D12_DESCRIPTOR_HEAP_TYPE type,
    std::uint32_t capacity, bool shaderVisible)
    : state_(std::make_shared<DescriptorHeapState>()) {
    if (!device || capacity == 0) {
        throw std::invalid_argument("Descriptor heap requires a device and non-zero capacity.");
    }
    if (type < D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV ||
        type > D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER) {
        throw std::invalid_argument("Unsupported D3D12 descriptor heap type.");
    }
    if (shaderVisible &&
        type != D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV &&
        type != D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER) {
        throw std::invalid_argument("Only CBV/SRV/UAV and sampler heaps can be shader-visible.");
    }

    D3D12_DESCRIPTOR_HEAP_DESC desc{};
    desc.Type = type;
    desc.NumDescriptors = capacity;
    desc.Flags = shaderVisible
        ? D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE
        : D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
    desc.NodeMask = 0;

    const HRESULT hr = device->CreateDescriptorHeap(
        &desc, IID_PPV_ARGS(&state_->heap));
    if (FAILED(hr)) {
        throw std::runtime_error("ID3D12Device::CreateDescriptorHeap failed.");
    }

    state_->type = type;
    state_->shaderVisible = shaderVisible;
    state_->descriptorIncrement = device->GetDescriptorHandleIncrementSize(type);
    if (state_->descriptorIncrement == 0) {
        throw std::runtime_error("D3D12 returned a zero descriptor increment.");
    }
    state_->generations.assign(capacity, 1);
    state_->freeSlots.reserve(capacity);
    for (std::uint32_t i = capacity; i > 0; --i) {
        state_->freeSlots.push_back(i - 1);
    }
}

DescriptorAllocation DescriptorHeapArena::allocate() {
    std::lock_guard<std::mutex> lock(state_->mutex);
    if (state_->freeSlots.empty()) {
        throw std::runtime_error("NULL-VI descriptor heap exhausted.");
    }
    const auto index = state_->freeSlots.back();
    state_->freeSlots.pop_back();

    const auto cpuStart = state_->heap->GetCPUDescriptorHandleForHeapStart();
    DescriptorHandle handle{};
    handle.type = state_->type;
    handle.index = index;
    handle.generation = state_->generations[index];
    handle.shaderVisible = state_->shaderVisible;
    handle.cpu.ptr = cpuStart.ptr +
        static_cast<SIZE_T>(index) * state_->descriptorIncrement;

    if (state_->shaderVisible) {
        const auto gpuStart = state_->heap->GetGPUDescriptorHandleForHeapStart();
        handle.gpu.ptr = gpuStart.ptr +
            static_cast<UINT64>(index) * state_->descriptorIncrement;
    }

    ++state_->liveCount;
    return DescriptorAllocation(state_, handle);
}

ID3D12DescriptorHeap* DescriptorHeapArena::heap() const noexcept {
    return state_->heap.Get();
}

std::uint32_t DescriptorHeapArena::capacity() const noexcept {
    return static_cast<std::uint32_t>(state_->generations.size());
}

std::uint32_t DescriptorHeapArena::liveCount() const noexcept {
    std::lock_guard<std::mutex> lock(state_->mutex);
    return state_->liveCount;
}

std::uint32_t DescriptorHeapArena::freeCount() const noexcept {
    std::lock_guard<std::mutex> lock(state_->mutex);
    return static_cast<std::uint32_t>(state_->freeSlots.size());
}

bool DescriptorHeapArena::isCurrent(const DescriptorHandle& handle) const noexcept {
    std::lock_guard<std::mutex> lock(state_->mutex);
    return handle.type == state_->type &&
           handle.index < state_->generations.size() &&
           state_->generations[handle.index] == handle.generation &&
           state_->freeSlots.end() == std::find(
               state_->freeSlots.begin(), state_->freeSlots.end(), handle.index);
}

} // namespace nullvi
