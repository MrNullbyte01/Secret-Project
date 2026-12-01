#include "nullvi/descriptor_heap.hpp"
#include <algorithm>
#include <cstddef>
#include <limits>
#include <stdexcept>
#include <utility>

namespace nullvi {

DescriptorAllocation::DescriptorAllocation(
    std::shared_ptr<DescriptorHeapState> state,
    DescriptorHandle handle) noexcept
    : state_(std::move(state)), handle_(handle) {}

DescriptorAllocation::DescriptorAllocation(DescriptorAllocation&& other) noexcept
    : state_(std::move(other.state_)), handle_(other.handle_),
      retainedResource_(std::move(other.retainedResource_)) {
    other.handle_ = {};
}

DescriptorAllocation& DescriptorAllocation::operator=(DescriptorAllocation&& other) noexcept {
    if (this != &other) {
        reset();
        state_ = std::move(other.state_);
        handle_ = other.handle_;
        retainedResource_ = std::move(other.retainedResource_);
        other.handle_ = {};
    }
    return *this;
}

DescriptorAllocation::~DescriptorAllocation() {
    reset();
}

void DescriptorAllocation::retireAfter(ID3D12Fence* fence, std::uint64_t fenceValue) {
    if (!state_) {
        throw std::logic_error("Cannot defer-release an empty descriptor allocation.");
    }
    if (!fence || fenceValue == 0) {
        throw std::invalid_argument("Deferred descriptor release requires a fence and non-zero value.");
    }

    auto state = state_;
    DescriptorHeapState::PendingRelease pending{};
    pending.fence = fence;
    pending.retainedResource = retainedResource_;
    pending.index = handle_.index;
    pending.generation = handle_.generation;
    pending.fenceValue = fenceValue;
    {
        std::lock_guard<std::mutex> lock(state->mutex);
        if (pending.index >= state->generations.size() ||
            state->generations[pending.index] != pending.generation ||
            std::find(state->freeSlots.begin(), state->freeSlots.end(), pending.index) !=
                state->freeSlots.end()) {
            throw std::logic_error("Cannot defer-release a stale descriptor allocation.");
        }
        state->pendingReleases.push_back(std::move(pending));
    }
    retainedResource_.Reset();
    state_.reset();
    handle_ = {};
}

void DescriptorAllocation::reset() noexcept {
    auto state = std::move(state_);
    auto retainedResource = std::move(retainedResource_);
    if (!state) {
        handle_ = {};
        retainedResource.Reset();
        return;
    }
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
    // Resource COM release occurs after the descriptor heap mutex is unlocked.
    handle_ = {};
    retainedResource.Reset();
}

DescriptorHeapArena::DescriptorHeapArena(
    ID3D12Device* device, D3D12_DESCRIPTOR_HEAP_TYPE type,
    std::uint32_t capacity, bool shaderVisible)
    : state_(std::make_shared<DescriptorHeapState>()) {
    if (!device || capacity == 0) {
        throw std::invalid_argument("Descriptor heap requires a device and non-zero capacity.");
    }
    device_ = device;
    if (type < D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV ||
        type >= D3D12_DESCRIPTOR_HEAP_TYPE_NUM_TYPES) {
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

std::vector<DescriptorAllocation> DescriptorHeapArena::allocateContiguous(
    std::uint32_t count) {
    if (count == 0) {
        throw std::invalid_argument(
            "Contiguous descriptor allocation count must be non-zero.");
    }

    std::vector<DescriptorAllocation> allocations;
    allocations.reserve(count);
    std::lock_guard<std::mutex> lock(state_->mutex);
    if (count > state_->freeSlots.size()) {
        throw std::runtime_error(
            "NULL-VI descriptor heap has insufficient free descriptors.");
    }

    // Search a sorted snapshot so a failed request does not even reorder the
    // allocator's free list. The actual list is changed only after the full
    // RAII result vector has been constructed successfully.
    auto sortedSlots = state_->freeSlots;
    std::sort(sortedSlots.begin(), sortedSlots.end());
    std::size_t runStart = sortedSlots.size();
    for (std::size_t i = 0; i + count <= sortedSlots.size(); ++i) {
        bool contiguous = true;
        for (std::uint32_t offset = 1; offset < count; ++offset) {
            if (static_cast<std::uint64_t>(sortedSlots[i + offset]) !=
                static_cast<std::uint64_t>(sortedSlots[i]) + offset) {
                contiguous = false;
                break;
            }
        }
        if (contiguous) {
            runStart = i;
            break;
        }
    }
    if (runStart == sortedSlots.size()) {
        throw std::runtime_error(
            "NULL-VI descriptor heap has no contiguous free range of the requested size.");
    }

    const auto firstIndex = sortedSlots[runStart];
    const auto cpuStart = state_->heap->GetCPUDescriptorHandleForHeapStart();
    D3D12_GPU_DESCRIPTOR_HANDLE gpuStart{};
    if (state_->shaderVisible) {
        gpuStart = state_->heap->GetGPUDescriptorHandleForHeapStart();
    }

    // Construct all RAII owners before mutating the free list. Capacity is reserved,
    // and DescriptorAllocation's move constructor is noexcept.
    for (std::uint32_t offset = 0; offset < count; ++offset) {
        const auto index = firstIndex + offset;
        DescriptorHandle handle{};
        handle.type = state_->type;
        handle.index = index;
        handle.generation = state_->generations[index];
        handle.shaderVisible = state_->shaderVisible;
        handle.cpu.ptr = cpuStart.ptr +
            static_cast<SIZE_T>(index) * state_->descriptorIncrement;
        if (state_->shaderVisible) {
            handle.gpu.ptr = gpuStart.ptr +
                static_cast<UINT64>(index) * state_->descriptorIncrement;
        }
        DescriptorAllocation allocation(state_, handle);
        allocations.push_back(std::move(allocation));
    }

    for (std::uint32_t offset = 0; offset < count; ++offset) {
        const auto index = firstIndex + offset;
        const auto freeSlot = std::find(
            state_->freeSlots.begin(), state_->freeSlots.end(), index);
        // The sorted snapshot was made under this same lock, so every selected
        // index must still exist in the original free list.
        if (freeSlot == state_->freeSlots.end()) {
            throw std::logic_error(
                "Descriptor free-list changed during contiguous allocation.");
        }
        state_->freeSlots.erase(freeSlot);
    }
    state_->liveCount += count;
    return allocations;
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

std::uint32_t DescriptorHeapArena::pendingReleaseCount() const noexcept {
    std::lock_guard<std::mutex> lock(state_->mutex);
    return static_cast<std::uint32_t>(state_->pendingReleases.size());
}

std::uint32_t DescriptorHeapArena::collectCompleted() {
    std::vector<DescriptorHeapState::PendingRelease> completedReleases;
    std::uint32_t reclaimed = 0;
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        // Reserve before mutating the pending list so allocation failure is atomic.
        completedReleases.reserve(state_->pendingReleases.size());
        auto it = state_->pendingReleases.begin();
        while (it != state_->pendingReleases.end()) {
            const UINT64 completed = it->fence->GetCompletedValue();
            // UINT64_MAX indicates device removal; never recycle on ambiguous completion.
            if (completed != std::numeric_limits<UINT64>::max() && completed >= it->fenceValue) {
                const auto index = it->index;
                if (index < state_->generations.size() &&
                    state_->generations[index] == it->generation) {
                    state_->freeSlots.push_back(index);
                    ++state_->generations[index];
                    if (state_->generations[index] == 0) ++state_->generations[index];
                    if (state_->liveCount != 0) --state_->liveCount;
                }
                completedReleases.push_back(std::move(*it));
                it = state_->pendingReleases.erase(it);
                ++reclaimed;
            } else {
                ++it;
            }
        }
    }
    // Drop fence/resource COM references only after releasing the heap mutex.
    return reclaimed;
}

void DescriptorHeapArena::validateAllocation(
    const DescriptorAllocation& allocation,
    D3D12_DESCRIPTOR_HEAP_TYPE expectedType) const {
    if (!allocation.state_ || allocation.state_.get() != state_.get()) {
        throw std::invalid_argument("Descriptor allocation belongs to a different or expired heap.");
    }
    const auto& handle = allocation.handle_;
    std::lock_guard<std::mutex> lock(state_->mutex);
    if (state_->type != expectedType || handle.type != expectedType ||
        handle.index >= state_->generations.size() ||
        state_->generations[handle.index] != handle.generation ||
        std::find(state_->freeSlots.begin(), state_->freeSlots.end(), handle.index) !=
            state_->freeSlots.end()) {
        throw std::invalid_argument("Descriptor allocation is stale or has the wrong heap type.");
    }
}

void DescriptorHeapArena::writeShaderResourceView(
    const DescriptorAllocation& allocation, ID3D12Resource* resource,
    const D3D12_SHADER_RESOURCE_VIEW_DESC* desc) const {
    validateAllocation(allocation, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    if (!resource) throw std::invalid_argument("SRV requires a backing resource.");
    device_->CreateShaderResourceView(resource, desc, allocation.handle_.cpu);
    allocation.retainedResource_ = resource;
}

void DescriptorHeapArena::writeUnorderedAccessView(
    const DescriptorAllocation& allocation, ID3D12Resource* resource,
    const D3D12_UNORDERED_ACCESS_VIEW_DESC* desc) const {
    validateAllocation(allocation, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    if (!resource) throw std::invalid_argument("UAV requires a backing resource.");
    device_->CreateUnorderedAccessView(resource, nullptr, desc, allocation.handle_.cpu);
    allocation.retainedResource_ = resource;
}

void DescriptorHeapArena::writeConstantBufferView(
    const DescriptorAllocation& allocation,
    const D3D12_CONSTANT_BUFFER_VIEW_DESC& desc) const {
    validateAllocation(allocation, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    constexpr UINT64 CbvAlignment = D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT;
    if (desc.BufferLocation == 0 || desc.SizeInBytes == 0 ||
        (desc.BufferLocation % CbvAlignment) != 0 ||
        (desc.SizeInBytes % CbvAlignment) != 0 ||
        desc.SizeInBytes > D3D12_REQ_CONSTANT_BUFFER_ELEMENT_COUNT * 16u ||
        desc.BufferLocation > UINT64_MAX - desc.SizeInBytes) {
        throw std::invalid_argument("CBV address and size must be non-zero and 256-byte aligned.");
    }
    device_->CreateConstantBufferView(&desc, allocation.handle_.cpu);
}

void DescriptorHeapArena::writeConstantBufferView(
    const DescriptorAllocation& allocation, ID3D12Resource* resource,
    const D3D12_CONSTANT_BUFFER_VIEW_DESC& desc) const {
    if (!resource) {
        throw std::invalid_argument("Resource-aware CBV requires a backing buffer.");
    }
    validateAllocation(allocation, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    const auto resourceDesc = resource->GetDesc();
    if (resourceDesc.Dimension != D3D12_RESOURCE_DIMENSION_BUFFER) {
        throw std::invalid_argument("Resource-aware CBV requires a D3D12 buffer resource.");
    }

    const UINT64 baseAddress = resource->GetGPUVirtualAddress();
    if (baseAddress == 0 || desc.BufferLocation < baseAddress) {
        throw std::out_of_range("CBV GPU virtual address precedes its backing buffer.");
    }
    const UINT64 byteOffset = desc.BufferLocation - baseAddress;
    if (byteOffset > resourceDesc.Width ||
        desc.SizeInBytes > resourceDesc.Width - byteOffset) {
        throw std::out_of_range("CBV address and size exceed the backing buffer.");
    }

    // Reuse the common 256-byte alignment, size and descriptor-heap checks.
    writeConstantBufferView(allocation, desc);
    allocation.retainedResource_ = resource;
}

void DescriptorHeapArena::writeSampler(
    const DescriptorAllocation& allocation,
    const D3D12_SAMPLER_DESC& desc) const {
    validateAllocation(allocation, D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
    device_->CreateSampler(&desc, allocation.handle_.cpu);
}

void DescriptorHeapArena::writeRenderTargetView(
    const DescriptorAllocation& allocation, ID3D12Resource* resource,
    const D3D12_RENDER_TARGET_VIEW_DESC* desc) const {
    validateAllocation(allocation, D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    if (!resource) throw std::invalid_argument("RTV requires a backing resource.");
    device_->CreateRenderTargetView(resource, desc, allocation.handle_.cpu);
    allocation.retainedResource_ = resource;
}

void DescriptorHeapArena::writeDepthStencilView(
    const DescriptorAllocation& allocation, ID3D12Resource* resource,
    const D3D12_DEPTH_STENCIL_VIEW_DESC* desc) const {
    validateAllocation(allocation, D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
    if (!resource) throw std::invalid_argument("DSV requires a backing resource.");
    device_->CreateDepthStencilView(resource, desc, allocation.handle_.cpu);
    allocation.retainedResource_ = resource;
}

} // namespace nullvi
