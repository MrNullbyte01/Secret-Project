#include "nullvi/resource_allocator.hpp"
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

D3D12_HEAP_TYPE heapTypeFor(ResourceClass resourceClass) {
    return resourceClass == ResourceClass::Upload
        ? D3D12_HEAP_TYPE_UPLOAD : D3D12_HEAP_TYPE_DEFAULT;
}
}

GpuAllocation::GpuAllocation(
    Microsoft::WRL::ComPtr<ID3D12Resource> resource,
    std::shared_ptr<AllocationLedger> ledger,
    ResourceClass resourceClass,
    std::uint64_t sizeBytes) noexcept
    : resource_(std::move(resource)), ledger_(std::move(ledger)),
      resourceClass_(resourceClass), sizeBytes_(sizeBytes) {}

GpuAllocation::GpuAllocation(GpuAllocation&& other) noexcept
    : resource_(std::move(other.resource_)), ledger_(std::move(other.ledger_)),
      resourceClass_(other.resourceClass_), sizeBytes_(other.sizeBytes_) {
    other.sizeBytes_ = 0;
}

GpuAllocation& GpuAllocation::operator=(GpuAllocation&& other) noexcept {
    if (this != &other) {
        reset();
        resource_ = std::move(other.resource_);
        ledger_ = std::move(other.ledger_);
        resourceClass_ = other.resourceClass_;
        sizeBytes_ = other.sizeBytes_;
        other.sizeBytes_ = 0;
    }
    return *this;
}

GpuAllocation::~GpuAllocation() {
    reset();
}

void GpuAllocation::reset() noexcept {
    resource_.Reset();
    if (ledger_ && sizeBytes_ != 0) {
        std::lock_guard<std::mutex> lock(ledger_->mutex);
        switch (resourceClass_) {
        case ResourceClass::Default:
            ledger_->defaultBytes -= std::min(ledger_->defaultBytes, sizeBytes_);
            break;
        case ResourceClass::Upload:
            ledger_->uploadBytes -= std::min(ledger_->uploadBytes, sizeBytes_);
            break;
        case ResourceClass::Transient:
            ledger_->transientBytes -= std::min(ledger_->transientBytes, sizeBytes_);
            break;
        }
    }
    ledger_.reset();
    sizeBytes_ = 0;
}

ResourceAllocator::ResourceAllocator(ID3D12Device* device, IDXGIAdapter3* adapter,
                                     const MemoryPlan& initialPlan)
    : ledger_(std::make_shared<AllocationLedger>()), plan_(initialPlan) {
    if (!device || !adapter) {
        throw std::invalid_argument("ResourceAllocator requires a D3D12 device and IDXGIAdapter3.");
    }
    device_ = device;
    adapter_ = adapter;
}

void ResourceAllocator::refreshPlanLocked() {
    DXGI_QUERY_VIDEO_MEMORY_INFO local{};
    const HRESULT hr = adapter_->QueryVideoMemoryInfo(
        0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &local);
    if (FAILED(hr)) fail("QueryVideoMemoryInfo during allocation", hr);

    // DXGI usage can lag an allocation by a short interval. Use the greater
    // of DXGI's report and our live DEFAULT-heap ledger, not their sum, so
    // known resources are not temporarily omitted or double-counted.
    const auto trackedLocalBytes =
        ledger_->transientBytes >
            std::numeric_limits<std::uint64_t>::max() - ledger_->defaultBytes
        ? std::numeric_limits<std::uint64_t>::max()
        : ledger_->defaultBytes + ledger_->transientBytes;

    GpuMemorySnapshot snapshot{};
    snapshot.localBudgetBytes = local.Budget;
    snapshot.localUsageBytes = std::max(
        local.CurrentUsage, trackedLocalBytes);
    plan_ = makeMemoryPlan(snapshot);
}

GpuAllocation ResourceAllocator::allocateBuffer(
    std::uint64_t sizeBytes, ResourceClass resourceClass,
    D3D12_RESOURCE_STATES initialState) {
    if (sizeBytes == 0) {
        throw std::invalid_argument("Buffer size must be greater than zero.");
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
    desc.Flags = D3D12_RESOURCE_FLAG_NONE;
    return create(desc, resourceClass, initialState);
}

GpuAllocation ResourceAllocator::allocateTexture2D(
    std::uint32_t width, std::uint32_t height, DXGI_FORMAT format,
    ResourceClass resourceClass, D3D12_RESOURCE_STATES initialState,
    D3D12_RESOURCE_FLAGS flags) {
    return allocateTexture2DArray(
        width, height, 1, 1, format, resourceClass, initialState, flags);
}

GpuAllocation ResourceAllocator::allocateTexture2DArray(
    std::uint32_t width, std::uint32_t height, std::uint16_t arraySize,
    std::uint16_t mipLevels, DXGI_FORMAT format, ResourceClass resourceClass,
    D3D12_RESOURCE_STATES initialState, D3D12_RESOURCE_FLAGS flags) {
    if (width == 0 || height == 0 || arraySize == 0 ||
        mipLevels == 0 || format == DXGI_FORMAT_UNKNOWN) {
        throw std::invalid_argument(
            "Texture2D array dimensions, mip count and format must be valid.");
    }
    if (resourceClass == ResourceClass::Upload) {
        throw std::invalid_argument(
            "Texture resources cannot use an upload heap.");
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
    return create(desc, resourceClass, initialState);
}

GpuAllocation ResourceAllocator::allocateTexture3D(
    std::uint32_t width, std::uint32_t height, std::uint16_t depth,
    std::uint16_t mipLevels, DXGI_FORMAT format, ResourceClass resourceClass,
    D3D12_RESOURCE_STATES initialState, D3D12_RESOURCE_FLAGS flags) {
    if (width == 0 || height == 0 || depth == 0 ||
        mipLevels == 0 || format == DXGI_FORMAT_UNKNOWN) {
        throw std::invalid_argument(
            "Texture3D dimensions, mip count and format must be valid.");
    }
    if (resourceClass == ResourceClass::Upload) {
        throw std::invalid_argument(
            "Texture resources cannot use an upload heap.");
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
    return create(desc, resourceClass, initialState);
}

GpuAllocation ResourceAllocator::create(
    const D3D12_RESOURCE_DESC& desc, ResourceClass resourceClass,
    D3D12_RESOURCE_STATES initialState) {
    if (resourceClass != ResourceClass::Default &&
        resourceClass != ResourceClass::Upload &&
        resourceClass != ResourceClass::Transient) {
        throw std::invalid_argument("Unknown NULL-VI resource allocation class.");
    }
    std::lock_guard<std::mutex> lock(ledger_->mutex);
    refreshPlanLocked();

    const auto allocationInfo = device_->GetResourceAllocationInfo(0, 1, &desc);
    if (allocationInfo.SizeInBytes == 0 ||
        allocationInfo.SizeInBytes == std::numeric_limits<UINT64>::max()) {
        throw std::runtime_error("D3D12 returned an invalid resource allocation size.");
    }
    const std::uint64_t bytes = allocationInfo.SizeInBytes;
    if (resourceClass == ResourceClass::Default &&
        bytes > std::numeric_limits<std::uint64_t>::max() -
            ledger_->defaultBytes) {
        throw std::overflow_error(
            "NULL-VI default allocation ledger would overflow.");
    }

    constexpr std::uint64_t UploadHardCeiling = 256ull * 1024ull * 1024ull;
    constexpr std::uint64_t TransientHardCeiling = 384ull * 1024ull * 1024ull;
    if (resourceClass == ResourceClass::Upload) {
        if (initialState != D3D12_RESOURCE_STATE_GENERIC_READ) {
            throw std::invalid_argument("Upload resources must start in GENERIC_READ state.");
        }
        const auto remainingUploadBudget =
            plan_.uploadBytes > ledger_->uploadBytes
            ? plan_.uploadBytes - ledger_->uploadBytes : 0ull;
        if (!fitsAllocationBudget(
                ledger_->uploadBytes, bytes, remainingUploadBudget,
                UploadHardCeiling)) {
            throw std::runtime_error(
                "NULL-VI aggregate upload heap budget exceeded; allocation rejected.");
        }
    } else {
        // QueryVideoMemoryInfo already includes the live resources above. Do not
        // subtract our ledger a second time: that would double-count allocations.
        if (bytes > plan_.usableBytes) {
            throw std::runtime_error("NULL-VI local VRAM budget exceeded; allocation rejected.");
        }
        const std::uint64_t transientCeiling =
            std::min(plan_.transientBytes, TransientHardCeiling);
        const std::uint64_t remainingTransientBudget =
            transientCeiling > ledger_->transientBytes
            ? transientCeiling - ledger_->transientBytes : 0ull;
        if (resourceClass == ResourceClass::Transient &&
            !fitsAllocationBudget(
                ledger_->transientBytes, bytes, remainingTransientBudget,
                TransientHardCeiling)) {
            throw std::runtime_error(
                "NULL-VI aggregate transient resource budget exceeded; allocation rejected.");
        }
    }

    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = heapTypeFor(resourceClass);
    heap.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
    heap.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
    heap.CreationNodeMask = 1;
    heap.VisibleNodeMask = 1;

    Microsoft::WRL::ComPtr<ID3D12Resource> resource;
    const HRESULT hr = device_->CreateCommittedResource(
        &heap, D3D12_HEAP_FLAG_NONE, &desc, initialState, nullptr,
        IID_PPV_ARGS(&resource));
    if (FAILED(hr)) fail("ID3D12Device::CreateCommittedResource", hr);

    switch (resourceClass) {
    case ResourceClass::Default: ledger_->defaultBytes += bytes; break;
    case ResourceClass::Upload: ledger_->uploadBytes += bytes; break;
    case ResourceClass::Transient: ledger_->transientBytes += bytes; break;
    }
    return GpuAllocation(std::move(resource), ledger_, resourceClass, bytes);
}

std::uint64_t ResourceAllocator::liveBytes(ResourceClass resourceClass) const noexcept {
    std::lock_guard<std::mutex> lock(ledger_->mutex);
    switch (resourceClass) {
    case ResourceClass::Default: return ledger_->defaultBytes;
    case ResourceClass::Upload: return ledger_->uploadBytes;
    case ResourceClass::Transient: return ledger_->transientBytes;
    }
    return 0;
}

ResourceAllocatorStats ResourceAllocator::stats() {
    std::lock_guard<std::mutex> lock(ledger_->mutex);
    refreshPlanLocked();

    ResourceAllocatorStats result{};
    result.defaultBytes = ledger_->defaultBytes;
    result.uploadBytes = ledger_->uploadBytes;
    result.transientBytes = ledger_->transientBytes;
    // Transient allocations are DEFAULT-heap resources and are reported in
    // their own class to avoid double-counting them in this telemetry total.
    const auto addSaturating = [](std::uint64_t left, std::uint64_t right) {
        return right > std::numeric_limits<std::uint64_t>::max() - left
            ? std::numeric_limits<std::uint64_t>::max()
            : left + right;
    };
    result.totalTrackedBytes = addSaturating(
        addSaturating(result.defaultBytes, result.transientBytes),
        result.uploadBytes);
    result.currentPlan = plan_;
    return result;
}

} // namespace nullvi
