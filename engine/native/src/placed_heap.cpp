#include "nullvi/placed_heap.hpp"
#include "nullvi/memory_policy.hpp"
#include <algorithm>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>

namespace nullvi {
namespace {
[[noreturn]] void fail(const char* operation, HRESULT hr) {
    throw std::runtime_error(std::string(operation) + " failed (HRESULT " +
        std::to_string(static_cast<unsigned long>(hr)) + ")");
}

std::uint64_t alignUp(std::uint64_t value, std::uint64_t alignment) {
    if (alignment == 0) return value;
    const auto remainder = value % alignment;
    if (remainder == 0) return value;
    const auto padding = alignment - remainder;
    if (value > std::numeric_limits<std::uint64_t>::max() - padding) {
        throw std::overflow_error("Placed heap offset alignment overflow.");
    }
    return value + padding;
}

void coalesceFreeRangesLocked(PlacedHeapState& state) noexcept {
    std::sort(state.freeRanges.begin(), state.freeRanges.end(),
        [](const HeapFreeRange& a, const HeapFreeRange& b) {
            return a.offset < b.offset;
        });

    // Compact in place. Freeing a placed allocation must not need a second
    // temporary vector allocation, especially from a noexcept RAII destructor.
    std::size_t writeIndex = 0;
    for (std::size_t readIndex = 0;
         readIndex < state.freeRanges.size(); ++readIndex) {
        const auto range = state.freeRanges[readIndex];
        if (writeIndex != 0) {
            auto& previous = state.freeRanges[writeIndex - 1];
            const auto previousEnd =
                previous.offset <= std::numeric_limits<std::uint64_t>::max() -
                    previous.size
                ? previous.offset + previous.size
                : std::numeric_limits<std::uint64_t>::max();
            if (previousEnd >= range.offset) {
                const auto rangeEnd =
                    range.offset <= std::numeric_limits<std::uint64_t>::max() -
                        range.size
                    ? range.offset + range.size
                    : std::numeric_limits<std::uint64_t>::max();
                if (rangeEnd > previousEnd) {
                    previous.size = rangeEnd - previous.offset;
                }
                continue;
            }
        }
        if (writeIndex != readIndex) {
            state.freeRanges[writeIndex] = range;
        }
        ++writeIndex;
    }
    state.freeRanges.resize(writeIndex);
}

void insertFreeRangeLocked(PlacedHeapState& state,
                           std::uint64_t offset, std::uint64_t size) {
    if (size == 0) return;
    state.liveBytes -= std::min(state.liveBytes, size);
    state.freeRanges.push_back({offset, size});
    coalesceFreeRangesLocked(state);
}

void returnRange(const std::shared_ptr<PlacedHeapState>& state,
                 std::uint64_t offset, std::uint64_t size) noexcept {
    if (!state || size == 0) return;
    std::lock_guard<std::mutex> lock(state->mutex);
    insertFreeRangeLocked(*state, offset, size);
}
}

PlacedAllocation::PlacedAllocation(
    Microsoft::WRL::ComPtr<ID3D12Resource> resource,
    std::shared_ptr<PlacedHeapState> state,
    std::uint64_t offset, std::uint64_t size) noexcept
    : resource_(std::move(resource)), state_(std::move(state)),
      offsetBytes_(offset), sizeBytes_(size) {}

PlacedAllocation::PlacedAllocation(PlacedAllocation&& other) noexcept
    : resource_(std::move(other.resource_)), state_(std::move(other.state_)),
      offsetBytes_(other.offsetBytes_), sizeBytes_(other.sizeBytes_) {
    other.offsetBytes_ = 0;
    other.sizeBytes_ = 0;
}

PlacedAllocation& PlacedAllocation::operator=(PlacedAllocation&& other) noexcept {
    if (this != &other) {
        reset();
        resource_ = std::move(other.resource_);
        state_ = std::move(other.state_);
        offsetBytes_ = other.offsetBytes_;
        sizeBytes_ = other.sizeBytes_;
        other.offsetBytes_ = 0;
        other.sizeBytes_ = 0;
    }
    return *this;
}

PlacedAllocation::~PlacedAllocation() {
    reset();
}

void PlacedAllocation::retireAfter(ID3D12Fence* fence, std::uint64_t fenceValue) {
    if (!resource_ || !state_) {
        throw std::logic_error("Cannot defer-release an empty placed allocation.");
    }
    if (!fence || fenceValue == 0) {
        throw std::invalid_argument("Deferred release requires a fence and a non-zero fence value.");
    }

    PendingPlacedRelease pending{};
    pending.resource = resource_;
    pending.fence = fence;
    pending.fenceValue = fenceValue;
    pending.offset = offsetBytes_;
    pending.size = sizeBytes_;
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        state_->pendingReleases.push_back(std::move(pending));
    }
    resource_.Reset();
    state_.reset();
    offsetBytes_ = 0;
    sizeBytes_ = 0;
}

void PlacedAllocation::reset() noexcept {
    resource_.Reset();
    returnRange(state_, offsetBytes_, sizeBytes_);
    state_.reset();
    offsetBytes_ = 0;
    sizeBytes_ = 0;
}

PlacedHeapArena::PlacedHeapArena(ID3D12Device* device, IDXGIAdapter3* adapter,
                                 std::uint64_t heapSizeBytes)
    : state_(std::make_shared<PlacedHeapState>()) {
    if (!device || !adapter) {
        throw std::invalid_argument("PlacedHeapArena requires a D3D12 device and IDXGIAdapter3.");
    }
    constexpr std::uint64_t MinimumHeapBytes = 4ull * 1024ull * 1024ull;
    constexpr std::uint64_t MaximumHeapBytes = 256ull * 1024ull * 1024ull;
    if (heapSizeBytes < MinimumHeapBytes || heapSizeBytes > MaximumHeapBytes ||
        (heapSizeBytes % D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT) != 0) {
        throw std::invalid_argument("Placed heap size must be 4-256 MiB and 64 KiB aligned.");
    }
    device_ = device;
    adapter_ = adapter;
    state_->capacityBytes = heapSizeBytes;

    // A D3D12 placed allocation is at least 4 KiB aligned. Reserve enough
    // bookkeeping slots for the arena's worst-case fragmentation up front so
    // RAII release and fence collection do not grow these vectors.
    const auto maximumAllocations = static_cast<std::size_t>(
        heapSizeBytes / (4ull * 1024ull));
    state_->freeRanges.reserve(maximumAllocations + 1u);
    state_->pendingReleases.reserve(maximumAllocations);
}

void PlacedHeapArena::ensureHeapLocked() {
    if (state_->heap) return;

    DXGI_QUERY_VIDEO_MEMORY_INFO local{};
    HRESULT hr = adapter_->QueryVideoMemoryInfo(
        0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &local);
    if (FAILED(hr)) fail("QueryVideoMemoryInfo before heap creation", hr);

    GpuMemorySnapshot snapshot{};
    snapshot.localBudgetBytes = local.Budget;
    snapshot.localUsageBytes = local.CurrentUsage;
    const auto plan = makeMemoryPlan(snapshot);
    if (state_->capacityBytes > plan.usableBytes) {
        throw std::runtime_error("NULL-VI placed heap exceeds the current safe local-memory budget.");
    }

    D3D12_HEAP_DESC desc{};
    desc.SizeInBytes = state_->capacityBytes;
    desc.Properties.Type = D3D12_HEAP_TYPE_DEFAULT;
    desc.Properties.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
    desc.Properties.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
    desc.Properties.CreationNodeMask = 1;
    desc.Properties.VisibleNodeMask = 1;
    desc.Alignment = 0;
    desc.Flags = D3D12_HEAP_FLAG_ALLOW_ALL_BUFFERS_AND_TEXTURES;

    hr = device_->CreateHeap(&desc, IID_PPV_ARGS(&state_->heap));
    if (FAILED(hr)) fail("ID3D12Device::CreateHeap", hr);
    state_->freeRanges.push_back({0, state_->capacityBytes});
}

PlacedAllocation PlacedHeapArena::allocateBuffer(
    std::uint64_t sizeBytes, D3D12_RESOURCE_STATES initialState,
    D3D12_RESOURCE_FLAGS flags) {
    if (sizeBytes == 0) {
        throw std::invalid_argument("Placed buffer size must be greater than zero.");
    }
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Alignment = 0;
    desc.Width = sizeBytes;
    desc.Height = 1;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_UNKNOWN;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    desc.Flags = flags;
    return allocate(desc, initialState);
}

PlacedAllocation PlacedHeapArena::allocateTexture2D(
    std::uint32_t width, std::uint32_t height, DXGI_FORMAT format,
    D3D12_RESOURCE_STATES initialState, D3D12_RESOURCE_FLAGS flags) {
    return allocateTexture2DArray(
        width, height, 1, 1, format, initialState, flags);
}

PlacedAllocation PlacedHeapArena::allocateTexture2DArray(
    std::uint32_t width, std::uint32_t height,
    std::uint16_t arraySize, std::uint16_t mipLevels,
    DXGI_FORMAT format, D3D12_RESOURCE_STATES initialState,
    D3D12_RESOURCE_FLAGS flags) {
    if (width == 0 || height == 0 || arraySize == 0 ||
        mipLevels == 0 || format == DXGI_FORMAT_UNKNOWN) {
        throw std::invalid_argument(
            "Placed Texture2D array dimensions, mip count and format must be valid.");
    }
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Alignment = 0;
    desc.Width = width;
    desc.Height = height;
    desc.DepthOrArraySize = arraySize;
    desc.MipLevels = mipLevels;
    desc.Format = format;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    desc.Flags = flags;
    return allocate(desc, initialState);
}

PlacedAllocation PlacedHeapArena::allocateTexture3D(
    std::uint32_t width, std::uint32_t height,
    std::uint16_t depth, std::uint16_t mipLevels,
    DXGI_FORMAT format, D3D12_RESOURCE_STATES initialState,
    D3D12_RESOURCE_FLAGS flags) {
    if (width == 0 || height == 0 || depth == 0 ||
        mipLevels == 0 || format == DXGI_FORMAT_UNKNOWN) {
        throw std::invalid_argument(
            "Placed Texture3D dimensions, mip count and format must be valid.");
    }
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE3D;
    desc.Alignment = 0;
    desc.Width = width;
    desc.Height = height;
    desc.DepthOrArraySize = depth;
    desc.MipLevels = mipLevels;
    desc.Format = format;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    desc.Flags = flags;
    return allocate(desc, initialState);
}

PlacedAllocation PlacedHeapArena::allocate(
    const D3D12_RESOURCE_DESC& desc, D3D12_RESOURCE_STATES initialState) {
    std::lock_guard<std::mutex> lock(state_->mutex);
    ensureHeapLocked();

    const auto info = device_->GetResourceAllocationInfo(0, 1, &desc);
    if (info.SizeInBytes == 0 ||
        info.SizeInBytes == std::numeric_limits<UINT64>::max()) {
        throw std::runtime_error("D3D12 returned invalid placed-resource allocation information.");
    }
    if (info.SizeInBytes > state_->capacityBytes) {
        throw std::runtime_error("Placed resource is larger than the configured heap arena.");
    }

    for (std::size_t index = 0; index < state_->freeRanges.size(); ++index) {
        const auto range = state_->freeRanges[index];
        const auto alignedOffset = alignUp(range.offset, info.Alignment);
        if (alignedOffset < range.offset) continue;
        const auto prefix = alignedOffset - range.offset;
        if (prefix > range.size || info.SizeInBytes > range.size - prefix) continue;
        const auto suffixOffset = alignedOffset + info.SizeInBytes;
        const auto suffix = range.size - prefix - info.SizeInBytes;

        state_->freeRanges.erase(state_->freeRanges.begin() +
                                 static_cast<std::ptrdiff_t>(index));
        if (prefix != 0) state_->freeRanges.push_back({range.offset, prefix});
        if (suffix != 0) state_->freeRanges.push_back({suffixOffset, suffix});

        Microsoft::WRL::ComPtr<ID3D12Resource> resource;
        const HRESULT hr = device_->CreatePlacedResource(
            state_->heap.Get(), alignedOffset, &desc, initialState, nullptr,
            IID_PPV_ARGS(&resource));
        if (FAILED(hr)) {
            state_->freeRanges.push_back({alignedOffset, info.SizeInBytes});
            coalesceFreeRangesLocked(*state_);
            fail("ID3D12Device::CreatePlacedResource", hr);
        }
        state_->liveBytes += info.SizeInBytes;
        return PlacedAllocation(std::move(resource), state_,
                                alignedOffset, info.SizeInBytes);
    }
    throw std::runtime_error("NULL-VI placed heap is full or fragmented; allocation rejected.");
}

ID3D12Heap* PlacedHeapArena::pageableHeap() {
    std::lock_guard<std::mutex> lock(state_->mutex);
    ensureHeapLocked();
    return state_->heap.Get();
}

std::size_t PlacedHeapArena::collectCompleted() {
    std::lock_guard<std::mutex> lock(state_->mutex);
    std::size_t reclaimed = 0;
    auto it = state_->pendingReleases.begin();
    while (it != state_->pendingReleases.end()) {
        const UINT64 completed = it->fence->GetCompletedValue();
        // UINT64_MAX means device removal; do not recycle memory on an ambiguous completion state.
        if (completed != std::numeric_limits<UINT64>::max() && completed >= it->fenceValue) {
            insertFreeRangeLocked(*state_, it->offset, it->size);
            it = state_->pendingReleases.erase(it);
            ++reclaimed;
        } else {
            ++it;
        }
    }
    return reclaimed;
}

std::size_t PlacedHeapArena::pendingReleaseCount() const noexcept {
    std::lock_guard<std::mutex> lock(state_->mutex);
    return state_->pendingReleases.size();
}

std::uint64_t PlacedHeapArena::capacityBytes() const noexcept {
    return state_->capacityBytes;
}

std::uint64_t PlacedHeapArena::liveBytes() const noexcept {
    std::lock_guard<std::mutex> lock(state_->mutex);
    return state_->liveBytes;
}

std::uint64_t PlacedHeapArena::freeBytes() const noexcept {
    std::lock_guard<std::mutex> lock(state_->mutex);
    std::uint64_t total = 0;
    for (const auto& range : state_->freeRanges) total += range.size;
    return total;
}

} // namespace nullvi
