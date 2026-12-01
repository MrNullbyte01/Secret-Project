#include "nullvi/tiled_resource_manager.hpp"
#include "nullvi/memory_policy.hpp"
#include <windows.h>
#include <algorithm>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>

namespace nullvi {
namespace {
constexpr std::uint64_t TileBytes = D3D12_TILED_RESOURCE_TILE_SIZE_IN_BYTES;

[[noreturn]] void fail(const char* operation, HRESULT hr) {
    throw std::runtime_error(std::string(operation) + " failed (HRESULT " +
        std::to_string(static_cast<unsigned long>(hr)) + ")");
}
}

TiledResourceManager::TiledResourceManager(
    ID3D12Device* device, IDXGIAdapter3* adapter,
    ID3D12CommandQueue* directQueue, std::uint32_t physicalTileCapacity,
    GpuQueue* sharedQueue)
    : device_(device), adapter_(adapter), queue_(directQueue),
      sharedQueue_(sharedQueue), tileCapacity_(physicalTileCapacity) {
    if (!device || !adapter || !directQueue) {
        throw std::invalid_argument(
            "TiledResourceManager requires a D3D12 device, IDXGIAdapter3 and command queue.");
    }
    if (directQueue->GetDesc().Type != D3D12_COMMAND_LIST_TYPE_DIRECT) {
        throw std::invalid_argument(
            "TiledResourceManager requires a DIRECT queue so mapping updates and graphics work can be ordered together.");
    }
    if (physicalTileCapacity == 0) {
        throw std::invalid_argument("Tiled resource tile-pool capacity must be greater than zero.");
    }

    D3D12_FEATURE_DATA_D3D12_OPTIONS options{};
    HRESULT hr = device_->CheckFeatureSupport(
        D3D12_FEATURE_D3D12_OPTIONS, &options, sizeof(options));
    if (FAILED(hr)) fail("CheckFeatureSupport(D3D12_OPTIONS)", hr);
    tiledResourceTier_ = static_cast<std::uint32_t>(options.TiledResourcesTier);
    if (options.TiledResourcesTier < D3D12_TILED_RESOURCES_TIER_1) {
        throw std::runtime_error("Selected adapter does not support D3D12 tiled resources Tier 1 or newer.");
    }

    const std::uint64_t heapBytes =
        static_cast<std::uint64_t>(physicalTileCapacity) * TileBytes;

    DXGI_QUERY_VIDEO_MEMORY_INFO local{};
    hr = adapter_->QueryVideoMemoryInfo(
        0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &local);
    if (FAILED(hr)) fail("QueryVideoMemoryInfo before tiled heap creation", hr);

    GpuMemorySnapshot snapshot{};
    snapshot.localBudgetBytes = local.Budget;
    snapshot.localUsageBytes = local.CurrentUsage;
    const auto plan = makeMemoryPlan(snapshot);
    if (heapBytes > plan.usableBytes) {
        throw std::runtime_error(
            "Tiled resource heap exceeds the current safe local-memory budget.");
    }

    D3D12_HEAP_DESC heapDesc{};
    heapDesc.SizeInBytes = heapBytes;
    heapDesc.Properties.Type = D3D12_HEAP_TYPE_DEFAULT;
    heapDesc.Properties.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
    heapDesc.Properties.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
    heapDesc.Properties.CreationNodeMask = 1;
    heapDesc.Properties.VisibleNodeMask = 1;
    heapDesc.Alignment = D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT;
    heapDesc.Flags = D3D12_HEAP_FLAG_ALLOW_ONLY_NON_RT_DS_TEXTURES;

    hr = device_->CreateHeap(&heapDesc, IID_PPV_ARGS(&tileHeap_));
    if (FAILED(hr)) fail("CreateHeap for tiled-resource pool", hr);

    if (sharedQueue_) {
        if (sharedQueue_->queue() != directQueue || !sharedQueue_->fence()) {
            throw std::invalid_argument(
                "Shared GpuQueue must own the exact DIRECT queue supplied to TiledResourceManager.");
        }
        mappingFence_ = sharedQueue_->fence();
    } else {
        hr = device_->CreateFence(
            0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&mappingFence_));
        if (FAILED(hr)) fail("CreateFence for tiled-resource mapping queue", hr);
    }

    freeTiles_.reserve(physicalTileCapacity);
    for (std::uint32_t i = 0; i < physicalTileCapacity; ++i) {
        freeTiles_.push_back(physicalTileCapacity - 1u - i);
    }
}

std::uint64_t TiledResourceManager::tileKey(
    std::uint32_t x, std::uint32_t y) noexcept {
    return (static_cast<std::uint64_t>(y) << 32) | x;
}

std::uint64_t TiledResourceManager::tileKey3D(
    std::uint32_t x, std::uint32_t y, std::uint32_t z,
    std::uint32_t tilesWide, std::uint32_t tilesHigh) noexcept {
    return (static_cast<std::uint64_t>(z) * tilesHigh + y) * tilesWide + x;
}

void TiledResourceManager::ensureHealthyLocked() const {
    if (poisoned_) {
        throw std::runtime_error(
            "TiledResourceManager is poisoned after a queue/fence failure; physical tile slots are quarantined.");
    }
}

std::uint64_t TiledResourceManager::nextTouchLocked() {
    if (touchClock_ == std::numeric_limits<std::uint64_t>::max()) {
        throw std::overflow_error("Tiled-resource LRU clock overflowed.");
    }
    return ++touchClock_;
}

TiledResourceManager::TextureEntry&
TiledResourceManager::requireTextureLocked(std::uint64_t id) {
    const auto it = textures_.find(id);
    if (it == textures_.end()) {
        throw std::out_of_range("Tiled texture ID is not registered.");
    }
    return it->second;
}

const TiledResourceManager::TextureEntry&
TiledResourceManager::requireTextureLocked(std::uint64_t id) const {
    const auto it = textures_.find(id);
    if (it == textures_.end()) {
        throw std::out_of_range("Tiled texture ID is not registered.");
    }
    return it->second;
}

void TiledResourceManager::ensureTexture2DLocked(
    const TextureEntry& entry) const {
    if (entry.info.dimension != TiledTextureDimension::Texture2D) {
        throw std::invalid_argument(
            "This API accepts Texture2D coordinates only; use the explicit XYZ methods for Texture3D.");
    }
}

void TiledResourceManager::ensureTexture3DLocked(
    const TextureEntry& entry) const {
    if (entry.info.dimension != TiledTextureDimension::Texture3D) {
        throw std::invalid_argument(
            "This API accepts Texture3D XYZ coordinates only.");
    }
}

std::uint64_t TiledResourceManager::signalQueueLocked() {
    if (nextFenceValue_ == std::numeric_limits<std::uint64_t>::max()) {
        poisoned_ = true;
        throw std::overflow_error("Tiled-resource mapping fence value overflowed.");
    }
    if (sharedQueue_) {
        try {
            const auto value = sharedQueue_->signal();
            nextFenceValue_ = value;
            return value;
        } catch (...) {
            poisoned_ = true;
            throw;
        }
    }
    const std::uint64_t value = ++nextFenceValue_;
    const HRESULT hr = queue_->Signal(mappingFence_.Get(), value);
    if (FAILED(hr)) {
        poisoned_ = true;
        fail("ID3D12CommandQueue::Signal after UpdateTileMappings", hr);
    }
    return value;
}

TiledTextureInfo TiledResourceManager::createTexture2D(
    std::uint64_t id, std::uint64_t width, std::uint32_t height,
    DXGI_FORMAT format) {
    if (id == 0 || width == 0 || height == 0 || format == DXGI_FORMAT_UNKNOWN ||
        width > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION ||
        height > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION) {
        throw std::invalid_argument("Tiled texture ID, dimensions and format must be valid.");
    }

    std::lock_guard<std::mutex> lock(mutex_);
    ensureHealthyLocked();
    if (textures_.find(id) != textures_.end()) {
        throw std::runtime_error("Tiled texture manager rejected a duplicate texture ID.");
    }

    D3D12_FEATURE_DATA_FORMAT_SUPPORT formatSupport{};
    formatSupport.Format = format;
    HRESULT hr = device_->CheckFeatureSupport(
        D3D12_FEATURE_FORMAT_SUPPORT, &formatSupport, sizeof(formatSupport));
    if (FAILED(hr)) fail("CheckFeatureSupport(FORMAT_SUPPORT)", hr);
    if ((formatSupport.Support1 & D3D12_FORMAT_SUPPORT1_TEXTURE2D) == 0 ||
        (formatSupport.Support2 & D3D12_FORMAT_SUPPORT2_TILED) == 0) {
        throw std::invalid_argument(
            "Requested DXGI format does not support D3D12 tiled 2D textures on this adapter.");
    }

    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Alignment = 0;
    desc.Width = width;
    desc.Height = height;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = format;
    desc.SampleDesc.Count = 1;
    desc.SampleDesc.Quality = 0;
    desc.Layout = D3D12_TEXTURE_LAYOUT_64KB_UNDEFINED_SWIZZLE;
    desc.Flags = D3D12_RESOURCE_FLAG_NONE;

    Microsoft::WRL::ComPtr<ID3D12Resource> resource;
    hr = device_->CreateReservedResource(
        &desc, D3D12_RESOURCE_STATE_COMMON, nullptr,
        IID_PPV_ARGS(&resource));
    if (FAILED(hr)) fail("CreateReservedResource for tiled 2D texture", hr);

    UINT totalTiles = 0;
    D3D12_PACKED_MIP_INFO packedMipInfo{};
    D3D12_TILE_SHAPE tileShape{};
    UINT subresourceTilingCount = 1;
    D3D12_SUBRESOURCE_TILING subresourceTiling{};
    device_->GetResourceTiling(
        resource.Get(), &totalTiles, &packedMipInfo, &tileShape,
        &subresourceTilingCount, 0, &subresourceTiling);

    if (subresourceTilingCount != 1 || packedMipInfo.NumPackedMips != 0 ||
        subresourceTiling.StartTileIndexInOverallResource != 0 ||
        subresourceTiling.DepthInTiles != 1 ||
        subresourceTiling.WidthInTiles == 0 ||
        subresourceTiling.HeightInTiles == 0 ||
        tileShape.WidthInTexels == 0 || tileShape.HeightInTexels == 0) {
        throw std::runtime_error(
            "Adapter returned an unsupported tiled layout; only a single standard 2D mip is supported.");
    }

    const std::uint64_t expectedTiles =
        static_cast<std::uint64_t>(subresourceTiling.WidthInTiles) *
        subresourceTiling.HeightInTiles;
    if (expectedTiles != totalTiles) {
        throw std::runtime_error(
            "D3D12 tiling metadata does not match the single-subresource texture layout.");
    }

    TextureEntry entry{};
    entry.resource = resource;
    entry.info.id = id;
    entry.info.dimension = TiledTextureDimension::Texture2D;
    entry.info.width = width;
    entry.info.height = height;
    entry.info.depth = 1;
    entry.info.format = format;
    entry.info.tileWidthTexels = tileShape.WidthInTexels;
    entry.info.tileHeightTexels = tileShape.HeightInTexels;
    entry.info.tileDepthTexels = tileShape.DepthInTexels;
    entry.info.tilesWide = subresourceTiling.WidthInTiles;
    entry.info.tilesHigh = subresourceTiling.HeightInTiles;
    entry.info.tilesDeep = subresourceTiling.DepthInTiles;
    entry.info.totalTiles = totalTiles;

    const auto result = entry.info;
    if (!textures_.emplace(id, std::move(entry)).second) {
        throw std::runtime_error("Failed to register reserved tiled texture.");
    }
    return result;
}

TiledTextureInfo TiledResourceManager::createTexture3D(
    std::uint64_t id, std::uint64_t width, std::uint32_t height,
    std::uint32_t depth, DXGI_FORMAT format) {
    if (id == 0 || width == 0 || height == 0 || depth == 0 ||
        format == DXGI_FORMAT_UNKNOWN ||
        width > D3D12_REQ_TEXTURE3D_U_V_OR_W_DIMENSION ||
        height > D3D12_REQ_TEXTURE3D_U_V_OR_W_DIMENSION ||
        depth > D3D12_REQ_TEXTURE3D_U_V_OR_W_DIMENSION ||
        depth > std::numeric_limits<UINT16>::max()) {
        throw std::invalid_argument(
            "Tiled Texture3D ID, dimensions and format must be valid.");
    }

    std::lock_guard<std::mutex> lock(mutex_);
    ensureHealthyLocked();
    if (textures_.find(id) != textures_.end()) {
        throw std::runtime_error(
            "Tiled texture manager rejected a duplicate texture ID.");
    }
    if (tiledResourceTier_ < D3D12_TILED_RESOURCES_TIER_3) {
        throw std::runtime_error(
            "D3D12 volume tiled resources require Tiled Resources Tier 3 or newer.");
    }

    D3D12_FEATURE_DATA_FORMAT_SUPPORT formatSupport{};
    formatSupport.Format = format;
    HRESULT hr = device_->CheckFeatureSupport(
        D3D12_FEATURE_FORMAT_SUPPORT, &formatSupport, sizeof(formatSupport));
    if (FAILED(hr)) fail("CheckFeatureSupport(Texture3D tiled format)", hr);
    if ((formatSupport.Support1 & D3D12_FORMAT_SUPPORT1_TEXTURE3D) == 0 ||
        (formatSupport.Support2 & D3D12_FORMAT_SUPPORT2_TILED) == 0) {
        throw std::invalid_argument(
            "Requested DXGI format does not support D3D12 tiled Texture3D resources on this adapter.");
    }

    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE3D;
    desc.Alignment = 0;
    desc.Width = width;
    desc.Height = height;
    desc.DepthOrArraySize = static_cast<UINT16>(depth);
    desc.MipLevels = 1;
    desc.Format = format;
    desc.SampleDesc.Count = 1;
    desc.SampleDesc.Quality = 0;
    desc.Layout = D3D12_TEXTURE_LAYOUT_64KB_UNDEFINED_SWIZZLE;
    desc.Flags = D3D12_RESOURCE_FLAG_NONE;

    Microsoft::WRL::ComPtr<ID3D12Resource> resource;
    hr = device_->CreateReservedResource(
        &desc, D3D12_RESOURCE_STATE_COMMON, nullptr,
        IID_PPV_ARGS(&resource));
    if (FAILED(hr)) fail("CreateReservedResource for tiled Texture3D", hr);

    UINT totalTiles = 0;
    D3D12_PACKED_MIP_INFO packedMipInfo{};
    D3D12_TILE_SHAPE tileShape{};
    UINT subresourceTilingCount = 1;
    D3D12_SUBRESOURCE_TILING subresourceTiling{};
    device_->GetResourceTiling(
        resource.Get(), &totalTiles, &packedMipInfo, &tileShape,
        &subresourceTilingCount, 0, &subresourceTiling);

    if (subresourceTilingCount != 1 || packedMipInfo.NumPackedMips != 0 ||
        subresourceTiling.StartTileIndexInOverallResource != 0 ||
        subresourceTiling.WidthInTiles == 0 ||
        subresourceTiling.HeightInTiles == 0 ||
        subresourceTiling.DepthInTiles == 0 ||
        tileShape.WidthInTexels == 0 || tileShape.HeightInTexels == 0 ||
        tileShape.DepthInTexels == 0) {
        throw std::runtime_error(
            "Adapter returned an unsupported tiled Texture3D layout; one standard non-packed mip is required.");
    }

    const std::uint64_t expectedTiles =
        static_cast<std::uint64_t>(subresourceTiling.WidthInTiles) *
        subresourceTiling.HeightInTiles *
        subresourceTiling.DepthInTiles;
    if (expectedTiles != totalTiles) {
        throw std::runtime_error(
            "D3D12 tiling metadata does not match the Texture3D tile grid.");
    }

    TextureEntry entry{};
    entry.resource = resource;
    entry.info.id = id;
    entry.info.dimension = TiledTextureDimension::Texture3D;
    entry.info.width = width;
    entry.info.height = height;
    entry.info.depth = depth;
    entry.info.format = format;
    entry.info.tileWidthTexels = tileShape.WidthInTexels;
    entry.info.tileHeightTexels = tileShape.HeightInTexels;
    entry.info.tileDepthTexels = tileShape.DepthInTexels;
    entry.info.tilesWide = subresourceTiling.WidthInTiles;
    entry.info.tilesHigh = subresourceTiling.HeightInTiles;
    entry.info.tilesDeep = subresourceTiling.DepthInTiles;
    entry.info.totalTiles = totalTiles;

    const auto result = entry.info;
    if (!textures_.emplace(id, std::move(entry)).second) {
        throw std::runtime_error(
            "Failed to register reserved tiled Texture3D resource.");
    }
    return result;
}

Microsoft::WRL::ComPtr<ID3D12Resource>
TiledResourceManager::texture(std::uint64_t id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    ensureHealthyLocked();
    return requireTextureLocked(id).resource;
}

TiledTextureInfo TiledResourceManager::textureInfo(std::uint64_t id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    ensureHealthyLocked();
    return requireTextureLocked(id).info;
}

TileMappingResult TiledResourceManager::mapTile(
    std::uint64_t textureId, std::uint32_t tileX, std::uint32_t tileY) {
    std::lock_guard<std::mutex> lock(mutex_);
    ensureHealthyLocked();
    auto& entry = requireTextureLocked(textureId);
    ensureTexture2DLocked(entry);
    if (tileX >= entry.info.tilesWide || tileY >= entry.info.tilesHigh) {
        throw std::out_of_range("Tiled texture coordinate is outside the standard mip tile grid.");
    }
    const auto key = tileKey(tileX, tileY);
    if (entry.mappings.find(key) != entry.mappings.end()) {
        throw std::runtime_error("Tiled texture coordinate is already mapped.");
    }
    if (freeTiles_.empty()) {
        throw std::runtime_error("Tiled-resource physical tile heap is exhausted.");
    }

    const std::uint32_t physicalTile = freeTiles_.back();
    const auto lastTouch = nextTouchLocked();
    const auto inserted = entry.mappings.emplace(
        key, TileBinding{tileX, tileY, physicalTile, 0, lastTouch, 0});
    if (!inserted.second) {
        throw std::runtime_error("Failed to reserve tiled texture coordinate.");
    }
    freeTiles_.pop_back();

    D3D12_TILED_RESOURCE_COORDINATE coordinate{};
    coordinate.X = tileX;
    coordinate.Y = tileY;
    coordinate.Z = 0;
    coordinate.Subresource = 0;

    D3D12_TILE_REGION_SIZE region{};
    region.NumTiles = 1;
    region.UseBox = TRUE;
    region.Width = 1;
    region.Height = 1;
    region.Depth = 1;

    const D3D12_TILE_RANGE_FLAGS rangeFlag = D3D12_TILE_RANGE_FLAG_NONE;
    const UINT heapOffset = physicalTile;
    const UINT tileCount = 1;
    queue_->UpdateTileMappings(
        entry.resource.Get(), 1, &coordinate, &region, tileHeap_.Get(),
        1, &rangeFlag, &heapOffset, &tileCount, D3D12_TILE_MAPPING_FLAG_NONE);

    const auto fenceValue = signalQueueLocked();
    return TileMappingResult{physicalTile, fenceValue};
}

TileBatchMappingResult TiledResourceManager::mapTileRect(
    std::uint64_t textureId, std::uint32_t startX, std::uint32_t startY,
    std::uint32_t width, std::uint32_t height) {
    if (width == 0 || height == 0 || height > std::numeric_limits<std::uint16_t>::max()) {
        throw std::invalid_argument("Tiled rectangle dimensions must be non-zero and fit D3D12 tile-region limits.");
    }
    const std::uint64_t tileCount64 =
        static_cast<std::uint64_t>(width) * height;
    if (tileCount64 > std::numeric_limits<UINT>::max()) {
        throw std::overflow_error("Tiled rectangle contains too many tiles for one D3D12 mapping update.");
    }
    const auto tileCount = static_cast<UINT>(tileCount64);

    std::lock_guard<std::mutex> lock(mutex_);
    ensureHealthyLocked();
    auto& entry = requireTextureLocked(textureId);
    ensureTexture2DLocked(entry);
    if (startX >= entry.info.tilesWide || startY >= entry.info.tilesHigh ||
        width > entry.info.tilesWide - startX ||
        height > entry.info.tilesHigh - startY) {
        throw std::out_of_range("Tiled mapping rectangle exceeds the standard mip tile grid.");
    }
    if (freeTiles_.size() < tileCount) {
        throw std::runtime_error("Tiled-resource physical tile heap does not have enough free slots for this rectangle.");
    }

    std::vector<std::uint64_t> keys;
    std::vector<std::uint32_t> physicalTiles;
    std::vector<UINT> heapOffsets;
    std::vector<UINT> rangeCounts(tileCount, 1u);
    std::vector<D3D12_TILE_RANGE_FLAGS> rangeFlags(
        tileCount, D3D12_TILE_RANGE_FLAG_NONE);
    keys.reserve(tileCount);
    physicalTiles.reserve(tileCount);
    heapOffsets.reserve(tileCount);

    for (UINT i = 0; i < tileCount; ++i) {
        const auto x = startX + (i % width);
        const auto y = startY + (i / width);
        const auto key = tileKey(x, y);
        if (entry.mappings.find(key) != entry.mappings.end()) {
            throw std::runtime_error("Tiled mapping rectangle overlaps an already mapped logical tile.");
        }
        keys.push_back(key);
        const auto physical = freeTiles_[freeTiles_.size() - 1u - i];
        physicalTiles.push_back(physical);
        heapOffsets.push_back(physical);
    }

    std::size_t inserted = 0;
    try {
        for (UINT i = 0; i < tileCount; ++i) {
            const auto x = startX + (i % width);
            const auto y = startY + (i / width);
            const auto result = entry.mappings.emplace(
                keys[i], TileBinding{x, y, physicalTiles[i],
                                     0, nextTouchLocked(), 0});
            if (!result.second) {
                throw std::runtime_error("Failed to reserve a logical tile in the batch mapping.");
            }
            ++inserted;
        }
    } catch (...) {
        for (std::size_t i = 0; i < inserted; ++i) {
            entry.mappings.erase(keys[i]);
        }
        throw;
    }

    for (UINT i = 0; i < tileCount; ++i) {
        freeTiles_.pop_back();
    }

    D3D12_TILED_RESOURCE_COORDINATE coordinate{};
    coordinate.X = startX;
    coordinate.Y = startY;
    coordinate.Z = 0;
    coordinate.Subresource = 0;
    D3D12_TILE_REGION_SIZE region{};
    region.NumTiles = tileCount;
    region.UseBox = TRUE;
    region.Width = width;
    region.Height = static_cast<UINT16>(height);
    region.Depth = 1;

    queue_->UpdateTileMappings(
        entry.resource.Get(), 1, &coordinate, &region, tileHeap_.Get(),
        tileCount, rangeFlags.data(), heapOffsets.data(), rangeCounts.data(),
        D3D12_TILE_MAPPING_FLAG_NONE);
    const auto fenceValue = signalQueueLocked();

    TileBatchMappingResult result{};
    result.physicalTiles = std::move(physicalTiles);
    result.mappingFenceValue = fenceValue;
    return result;
}

TileMappingResult TiledResourceManager::mapTile3D(
    std::uint64_t textureId, std::uint32_t tileX, std::uint32_t tileY,
    std::uint32_t tileZ) {
    std::lock_guard<std::mutex> lock(mutex_);
    ensureHealthyLocked();
    auto& entry = requireTextureLocked(textureId);
    ensureTexture3DLocked(entry);
    if (tileX >= entry.info.tilesWide || tileY >= entry.info.tilesHigh ||
        tileZ >= entry.info.tilesDeep) {
        throw std::out_of_range("Texture3D tile coordinate is outside the XYZ tile grid.");
    }
    const auto key = tileKey3D(tileX, tileY, tileZ,
                               entry.info.tilesWide, entry.info.tilesHigh);
    if (entry.mappings.find(key) != entry.mappings.end()) {
        throw std::runtime_error("Texture3D tile coordinate is already mapped.");
    }
    if (freeTiles_.empty()) {
        throw std::runtime_error("Tiled-resource physical tile heap is exhausted.");
    }

    const std::uint32_t physicalTile = freeTiles_.back();
    const auto lastTouch = nextTouchLocked();
    const auto inserted = entry.mappings.emplace(
        key, TileBinding{tileX, tileY, physicalTile, 0, lastTouch, 0, tileZ});
    if (!inserted.second) {
        throw std::runtime_error("Failed to reserve Texture3D tile coordinate.");
    }
    freeTiles_.pop_back();

    D3D12_TILED_RESOURCE_COORDINATE coordinate{};
    coordinate.X = tileX;
    coordinate.Y = tileY;
    coordinate.Z = tileZ;
    coordinate.Subresource = 0;
    D3D12_TILE_REGION_SIZE region{};
    region.NumTiles = 1;
    region.UseBox = TRUE;
    region.Width = 1;
    region.Height = 1;
    region.Depth = 1;

    const D3D12_TILE_RANGE_FLAGS rangeFlag = D3D12_TILE_RANGE_FLAG_NONE;
    const UINT heapOffset = physicalTile;
    const UINT tileCount = 1;
    queue_->UpdateTileMappings(
        entry.resource.Get(), 1, &coordinate, &region, tileHeap_.Get(),
        1, &rangeFlag, &heapOffset, &tileCount, D3D12_TILE_MAPPING_FLAG_NONE);
    const auto fenceValue = signalQueueLocked();
    return TileMappingResult{physicalTile, fenceValue};
}

std::uint64_t TiledResourceManager::unmapTile3D(
    std::uint64_t textureId, std::uint32_t tileX, std::uint32_t tileY,
    std::uint32_t tileZ) {
    std::lock_guard<std::mutex> lock(mutex_);
    ensureHealthyLocked();
    auto& entry = requireTextureLocked(textureId);
    ensureTexture3DLocked(entry);
    if (tileX >= entry.info.tilesWide || tileY >= entry.info.tilesHigh ||
        tileZ >= entry.info.tilesDeep) {
        throw std::out_of_range("Texture3D tile coordinate is outside the XYZ tile grid.");
    }
    const auto key = tileKey3D(tileX, tileY, tileZ,
                               entry.info.tilesWide, entry.info.tilesHigh);
    const auto it = entry.mappings.find(key);
    if (it == entry.mappings.end()) {
        throw std::out_of_range("Texture3D tile coordinate is not mapped.");
    }
    pendingTileReleases_.reserve(pendingTileReleases_.size() + 1);

    D3D12_TILED_RESOURCE_COORDINATE coordinate{};
    coordinate.X = tileX;
    coordinate.Y = tileY;
    coordinate.Z = tileZ;
    coordinate.Subresource = 0;
    D3D12_TILE_REGION_SIZE region{};
    region.NumTiles = 1;
    region.UseBox = TRUE;
    region.Width = 1;
    region.Height = 1;
    region.Depth = 1;

    const D3D12_TILE_RANGE_FLAGS rangeFlag = D3D12_TILE_RANGE_FLAG_NULL;
    const UINT ignoredHeapOffset = 0;
    const UINT tileCount = 1;
    queue_->UpdateTileMappings(
        entry.resource.Get(), 1, &coordinate, &region, nullptr,
        1, &rangeFlag, &ignoredHeapOffset, &tileCount,
        D3D12_TILE_MAPPING_FLAG_NONE);

    const auto physicalTile = it->second.physicalTile;
    const auto resource = entry.resource;
    const auto fenceValue = signalQueueLocked();
    entry.mappings.erase(it);
    pendingTileReleases_.push_back(
        PendingTileRelease{physicalTile, fenceValue, resource});
    return fenceValue;
}

TileBatchMappingResult TiledResourceManager::mapTileBox3D(
    std::uint64_t textureId, std::uint32_t startX, std::uint32_t startY,
    std::uint32_t startZ, std::uint32_t width, std::uint32_t height,
    std::uint32_t depth) {
    if (width == 0 || height == 0 || depth == 0 ||
        height > std::numeric_limits<std::uint16_t>::max() ||
        depth > std::numeric_limits<std::uint16_t>::max()) {
        throw std::invalid_argument(
            "Texture3D tile-box dimensions must be non-zero; height and depth must fit D3D12 limits.");
    }

    const std::uint64_t planeTileCount =
        static_cast<std::uint64_t>(width) * height;
    if (planeTileCount >
        std::numeric_limits<UINT>::max() / depth) {
        throw std::overflow_error(
            "Texture3D tile box exceeds the D3D12 tile-count limit.");
    }
    const auto tileCount =
        static_cast<UINT>(planeTileCount * depth);

    std::lock_guard<std::mutex> lock(mutex_);
    ensureHealthyLocked();
    auto& entry = requireTextureLocked(textureId);
    ensureTexture3DLocked(entry);
    if (startX >= entry.info.tilesWide ||
        startY >= entry.info.tilesHigh ||
        startZ >= entry.info.tilesDeep ||
        width > entry.info.tilesWide - startX ||
        height > entry.info.tilesHigh - startY ||
        depth > entry.info.tilesDeep - startZ) {
        throw std::out_of_range(
            "Texture3D mapping box exceeds the XYZ tile grid.");
    }
    if (freeTiles_.size() < tileCount) {
        throw std::runtime_error(
            "Tiled-resource physical tile heap does not have enough free slots for this Texture3D box.");
    }

    std::vector<std::uint64_t> keys;
    std::vector<std::uint32_t> physicalTiles;
    std::vector<UINT> heapOffsets;
    std::vector<UINT> rangeCounts(tileCount, 1u);
    std::vector<D3D12_TILE_RANGE_FLAGS> rangeFlags(
        tileCount, D3D12_TILE_RANGE_FLAG_NONE);
    keys.reserve(tileCount);
    physicalTiles.reserve(tileCount);
    heapOffsets.reserve(tileCount);

    // D3D12 traverses a box with X changing fastest, followed by Y and Z.
    for (std::uint32_t z = startZ; z < startZ + depth; ++z) {
        for (std::uint32_t y = startY; y < startY + height; ++y) {
            for (std::uint32_t x = startX; x < startX + width; ++x) {
                const auto key = tileKey3D(
                    x, y, z, entry.info.tilesWide, entry.info.tilesHigh);
                if (entry.mappings.find(key) != entry.mappings.end()) {
                    throw std::runtime_error(
                        "Texture3D tile box overlaps an already mapped logical tile.");
                }
                keys.push_back(key);
            }
        }
    }

    for (UINT i = 0; i < tileCount; ++i) {
        const auto physical =
            freeTiles_[freeTiles_.size() - 1u - i];
        physicalTiles.push_back(physical);
        heapOffsets.push_back(physical);
    }

    std::size_t inserted = 0;
    try {
        std::size_t index = 0;
        for (std::uint32_t z = startZ; z < startZ + depth; ++z) {
            for (std::uint32_t y = startY; y < startY + height; ++y) {
                for (std::uint32_t x = startX; x < startX + width; ++x) {
                    const auto result = entry.mappings.emplace(
                        keys[index],
                        TileBinding{x, y, physicalTiles[index], 0,
                                    nextTouchLocked(), 0, z});
                    if (!result.second) {
                        throw std::runtime_error(
                            "Failed to reserve a logical tile in the Texture3D box mapping.");
                    }
                    ++inserted;
                    ++index;
                }
            }
        }
    } catch (...) {
        for (std::size_t i = 0; i < inserted; ++i) {
            entry.mappings.erase(keys[i]);
        }
        throw;
    }

    for (UINT i = 0; i < tileCount; ++i) {
        freeTiles_.pop_back();
    }

    D3D12_TILED_RESOURCE_COORDINATE coordinate{};
    coordinate.X = startX;
    coordinate.Y = startY;
    coordinate.Z = startZ;
    coordinate.Subresource = 0;

    D3D12_TILE_REGION_SIZE region{};
    region.NumTiles = tileCount;
    region.UseBox = TRUE;
    region.Width = width;
    region.Height = static_cast<UINT16>(height);
    region.Depth = static_cast<UINT16>(depth);

    queue_->UpdateTileMappings(
        entry.resource.Get(), 1, &coordinate, &region, tileHeap_.Get(),
        tileCount, rangeFlags.data(), heapOffsets.data(), rangeCounts.data(),
        D3D12_TILE_MAPPING_FLAG_NONE);
    const auto fenceValue = signalQueueLocked();

    TileBatchMappingResult result{};
    result.physicalTiles = std::move(physicalTiles);
    result.mappingFenceValue = fenceValue;
    return result;
}

std::uint64_t TiledResourceManager::unmapTileBox3D(
    std::uint64_t textureId, std::uint32_t startX, std::uint32_t startY,
    std::uint32_t startZ, std::uint32_t width, std::uint32_t height,
    std::uint32_t depth) {
    if (width == 0 || height == 0 || depth == 0 ||
        height > std::numeric_limits<std::uint16_t>::max() ||
        depth > std::numeric_limits<std::uint16_t>::max()) {
        throw std::invalid_argument(
            "Texture3D unmap-box dimensions must be non-zero; height and depth must fit D3D12 limits.");
    }

    const std::uint64_t planeTileCount =
        static_cast<std::uint64_t>(width) * height;
    if (planeTileCount >
        std::numeric_limits<UINT>::max() / depth) {
        throw std::overflow_error(
            "Texture3D unmap box exceeds the D3D12 tile-count limit.");
    }
    const auto tileCount =
        static_cast<UINT>(planeTileCount * depth);

    std::lock_guard<std::mutex> lock(mutex_);
    ensureHealthyLocked();
    auto& entry = requireTextureLocked(textureId);
    ensureTexture3DLocked(entry);
    if (startX >= entry.info.tilesWide ||
        startY >= entry.info.tilesHigh ||
        startZ >= entry.info.tilesDeep ||
        width > entry.info.tilesWide - startX ||
        height > entry.info.tilesHigh - startY ||
        depth > entry.info.tilesDeep - startZ) {
        throw std::out_of_range(
            "Texture3D unmap box exceeds the XYZ tile grid.");
    }

    std::vector<std::uint64_t> keys;
    std::vector<std::uint32_t> physicalTiles;
    keys.reserve(tileCount);
    physicalTiles.reserve(tileCount);
    for (std::uint32_t z = startZ; z < startZ + depth; ++z) {
        for (std::uint32_t y = startY; y < startY + height; ++y) {
            for (std::uint32_t x = startX; x < startX + width; ++x) {
                const auto key = tileKey3D(
                    x, y, z, entry.info.tilesWide, entry.info.tilesHigh);
                const auto it = entry.mappings.find(key);
                if (it == entry.mappings.end()) {
                    throw std::out_of_range(
                        "Texture3D unmap box contains a tile that is not mapped.");
                }
                keys.push_back(key);
                physicalTiles.push_back(it->second.physicalTile);
            }
        }
    }
    pendingTileReleases_.reserve(
        pendingTileReleases_.size() + tileCount);

    D3D12_TILED_RESOURCE_COORDINATE coordinate{};
    coordinate.X = startX;
    coordinate.Y = startY;
    coordinate.Z = startZ;
    coordinate.Subresource = 0;

    D3D12_TILE_REGION_SIZE region{};
    region.NumTiles = tileCount;
    region.UseBox = TRUE;
    region.Width = width;
    region.Height = static_cast<UINT16>(height);
    region.Depth = static_cast<UINT16>(depth);

    const D3D12_TILE_RANGE_FLAGS rangeFlag =
        D3D12_TILE_RANGE_FLAG_NULL;
    const UINT ignoredHeapOffset = 0;
    const UINT nullTileCount = tileCount;
    queue_->UpdateTileMappings(
        entry.resource.Get(), 1, &coordinate, &region, nullptr,
        1, &rangeFlag, &ignoredHeapOffset, &nullTileCount,
        D3D12_TILE_MAPPING_FLAG_NONE);

    const auto resource = entry.resource;
    const auto fenceValue = signalQueueLocked();
    for (UINT i = 0; i < tileCount; ++i) {
        entry.mappings.erase(keys[i]);
        pendingTileReleases_.push_back(
            PendingTileRelease{physicalTiles[i], fenceValue, resource});
    }
    return fenceValue;
}

std::uint64_t TiledResourceManager::unmapTile(
    std::uint64_t textureId, std::uint32_t tileX, std::uint32_t tileY) {
    std::lock_guard<std::mutex> lock(mutex_);
    ensureHealthyLocked();
    auto& entry = requireTextureLocked(textureId);
    ensureTexture2DLocked(entry);
    const auto it = entry.mappings.find(tileKey(tileX, tileY));
    if (it == entry.mappings.end()) {
        throw std::out_of_range("Tiled texture coordinate is not mapped.");
    }
    pendingTileReleases_.reserve(pendingTileReleases_.size() + 1);

    D3D12_TILED_RESOURCE_COORDINATE coordinate{};
    coordinate.X = it->second.x;
    coordinate.Y = it->second.y;
    coordinate.Z = 0;
    coordinate.Subresource = 0;

    D3D12_TILE_REGION_SIZE region{};
    region.NumTiles = 1;
    region.UseBox = TRUE;
    region.Width = 1;
    region.Height = 1;
    region.Depth = 1;

    const D3D12_TILE_RANGE_FLAGS rangeFlag = D3D12_TILE_RANGE_FLAG_NULL;
    const UINT ignoredHeapOffset = 0;
    const UINT tileCount = 1;
    queue_->UpdateTileMappings(
        entry.resource.Get(), 1, &coordinate, &region, nullptr,
        1, &rangeFlag, &ignoredHeapOffset, &tileCount,
        D3D12_TILE_MAPPING_FLAG_NONE);

    const auto physicalTile = it->second.physicalTile;
    const auto resource = entry.resource;
    const auto fenceValue = signalQueueLocked();
    entry.mappings.erase(it);
    pendingTileReleases_.push_back(
        PendingTileRelease{physicalTile, fenceValue, resource});
    return fenceValue;
}

void TiledResourceManager::copyTileFromBuffer(
    ID3D12GraphicsCommandList* commandList, std::uint64_t textureId,
    std::uint32_t tileX, std::uint32_t tileY,
    ID3D12Resource* buffer, std::uint64_t bufferOffsetBytes) {
    if (!commandList || !buffer) {
        throw std::invalid_argument("CopyTiles upload requires a command list and buffer.");
    }
    if ((bufferOffsetBytes % TileBytes) != 0) {
        throw std::invalid_argument("CopyTiles buffer offset must be 64 KiB aligned.");
    }

    std::lock_guard<std::mutex> lock(mutex_);
    ensureHealthyLocked();
    auto& entry = requireTextureLocked(textureId);
    ensureTexture2DLocked(entry);
    const auto mapping = entry.mappings.find(tileKey(tileX, tileY));
    if (mapping == entry.mappings.end()) {
        throw std::out_of_range("Cannot upload to a tiled texture coordinate that is not mapped.");
    }
    const auto bufferDesc = buffer->GetDesc();
    if (bufferDesc.Dimension != D3D12_RESOURCE_DIMENSION_BUFFER ||
        bufferOffsetBytes > bufferDesc.Width ||
        TileBytes > bufferDesc.Width - bufferOffsetBytes) {
        throw std::out_of_range("CopyTiles upload buffer does not contain a complete 64 KiB tile at the requested offset.");
    }
    if (buffer == entry.resource.Get()) {
        throw std::invalid_argument("CopyTiles source buffer cannot be the tiled texture itself.");
    }

    D3D12_TILED_RESOURCE_COORDINATE coordinate{};
    coordinate.X = tileX;
    coordinate.Y = tileY;
    coordinate.Z = 0;
    coordinate.Subresource = 0;
    D3D12_TILE_REGION_SIZE region{};
    region.NumTiles = 1;
    region.UseBox = TRUE;
    region.Width = 1;
    region.Height = 1;
    region.Depth = 1;

    // The caller is responsible for COPY_SOURCE on the linear buffer and
    // COPY_DEST on the reserved texture, including any resource barriers.
    commandList->CopyTiles(
        entry.resource.Get(), &coordinate, &region, buffer, bufferOffsetBytes,
        D3D12_TILE_COPY_FLAG_LINEAR_BUFFER_TO_SWIZZLED_TILED_RESOURCE);
}

void TiledResourceManager::copyTileToBuffer(
    ID3D12GraphicsCommandList* commandList, std::uint64_t textureId,
    std::uint32_t tileX, std::uint32_t tileY,
    ID3D12Resource* buffer, std::uint64_t bufferOffsetBytes) {
    if (!commandList || !buffer) {
        throw std::invalid_argument("CopyTiles readback requires a command list and buffer.");
    }
    if ((bufferOffsetBytes % TileBytes) != 0) {
        throw std::invalid_argument("CopyTiles buffer offset must be 64 KiB aligned.");
    }

    std::lock_guard<std::mutex> lock(mutex_);
    ensureHealthyLocked();
    auto& entry = requireTextureLocked(textureId);
    ensureTexture2DLocked(entry);
    const auto mapping = entry.mappings.find(tileKey(tileX, tileY));
    if (mapping == entry.mappings.end()) {
        throw std::out_of_range("Cannot read back a tiled texture coordinate that is not mapped.");
    }
    const auto bufferDesc = buffer->GetDesc();
    if (bufferDesc.Dimension != D3D12_RESOURCE_DIMENSION_BUFFER ||
        bufferOffsetBytes > bufferDesc.Width ||
        TileBytes > bufferDesc.Width - bufferOffsetBytes) {
        throw std::out_of_range("CopyTiles readback buffer does not contain a complete 64 KiB tile at the requested offset.");
    }
    if (buffer == entry.resource.Get()) {
        throw std::invalid_argument("CopyTiles destination buffer cannot be the tiled texture itself.");
    }

    D3D12_TILED_RESOURCE_COORDINATE coordinate{};
    coordinate.X = tileX;
    coordinate.Y = tileY;
    coordinate.Z = 0;
    coordinate.Subresource = 0;
    D3D12_TILE_REGION_SIZE region{};
    region.NumTiles = 1;
    region.UseBox = TRUE;
    region.Width = 1;
    region.Height = 1;
    region.Depth = 1;

    // The caller is responsible for COPY_SOURCE on the reserved texture and
    // COPY_DEST on the linear buffer, including any resource barriers.
    commandList->CopyTiles(
        entry.resource.Get(), &coordinate, &region, buffer, bufferOffsetBytes,
        D3D12_TILE_COPY_FLAG_SWIZZLED_TILED_RESOURCE_TO_LINEAR_BUFFER);
}

void TiledResourceManager::copyTile3DFromBuffer(
    ID3D12GraphicsCommandList* commandList, std::uint64_t textureId,
    std::uint32_t tileX, std::uint32_t tileY, std::uint32_t tileZ,
    ID3D12Resource* buffer, std::uint64_t bufferOffsetBytes) {
    if (!commandList || !buffer) {
        throw std::invalid_argument("Texture3D CopyTiles upload requires a command list and buffer.");
    }
    if (bufferOffsetBytes % TileBytes != 0) {
        throw std::invalid_argument("Texture3D CopyTiles buffer offset must be 64 KiB aligned.");
    }

    std::lock_guard<std::mutex> lock(mutex_);
    ensureHealthyLocked();
    auto& entry = requireTextureLocked(textureId);
    ensureTexture3DLocked(entry);
    if (tileX >= entry.info.tilesWide || tileY >= entry.info.tilesHigh ||
        tileZ >= entry.info.tilesDeep) {
        throw std::out_of_range("Texture3D CopyTiles coordinate exceeds the volume tile grid.");
    }
    const auto key = tileKey3D(tileX, tileY, tileZ,
                               entry.info.tilesWide, entry.info.tilesHigh);
    if (entry.mappings.find(key) == entry.mappings.end()) {
        throw std::out_of_range("Cannot upload to a Texture3D tile that is not mapped.");
    }
    const auto bufferDesc = buffer->GetDesc();
    if (bufferDesc.Dimension != D3D12_RESOURCE_DIMENSION_BUFFER ||
        bufferOffsetBytes > bufferDesc.Width ||
        TileBytes > bufferDesc.Width - bufferOffsetBytes) {
        throw std::out_of_range("Texture3D CopyTiles upload buffer does not contain a complete 64 KiB tile.");
    }
    if (buffer == entry.resource.Get()) {
        throw std::invalid_argument("Texture3D CopyTiles source buffer cannot be the tiled texture itself.");
    }

    D3D12_TILED_RESOURCE_COORDINATE coordinate{};
    coordinate.X = tileX;
    coordinate.Y = tileY;
    coordinate.Z = tileZ;
    coordinate.Subresource = 0;
    D3D12_TILE_REGION_SIZE region{};
    region.NumTiles = 1;
    region.UseBox = TRUE;
    region.Width = 1;
    region.Height = 1;
    region.Depth = 1;
    commandList->CopyTiles(
        entry.resource.Get(), &coordinate, &region, buffer, bufferOffsetBytes,
        D3D12_TILE_COPY_FLAG_LINEAR_BUFFER_TO_SWIZZLED_TILED_RESOURCE);
}

void TiledResourceManager::copyTile3DToBuffer(
    ID3D12GraphicsCommandList* commandList, std::uint64_t textureId,
    std::uint32_t tileX, std::uint32_t tileY, std::uint32_t tileZ,
    ID3D12Resource* buffer, std::uint64_t bufferOffsetBytes) {
    if (!commandList || !buffer) {
        throw std::invalid_argument("Texture3D CopyTiles readback requires a command list and buffer.");
    }
    if (bufferOffsetBytes % TileBytes != 0) {
        throw std::invalid_argument("Texture3D CopyTiles buffer offset must be 64 KiB aligned.");
    }

    std::lock_guard<std::mutex> lock(mutex_);
    ensureHealthyLocked();
    auto& entry = requireTextureLocked(textureId);
    ensureTexture3DLocked(entry);
    if (tileX >= entry.info.tilesWide || tileY >= entry.info.tilesHigh ||
        tileZ >= entry.info.tilesDeep) {
        throw std::out_of_range("Texture3D CopyTiles coordinate exceeds the volume tile grid.");
    }
    const auto key = tileKey3D(tileX, tileY, tileZ,
                               entry.info.tilesWide, entry.info.tilesHigh);
    if (entry.mappings.find(key) == entry.mappings.end()) {
        throw std::out_of_range("Cannot read back a Texture3D tile that is not mapped.");
    }
    const auto bufferDesc = buffer->GetDesc();
    if (bufferDesc.Dimension != D3D12_RESOURCE_DIMENSION_BUFFER ||
        bufferOffsetBytes > bufferDesc.Width ||
        TileBytes > bufferDesc.Width - bufferOffsetBytes) {
        throw std::out_of_range("Texture3D CopyTiles readback buffer does not contain a complete 64 KiB tile.");
    }
    if (buffer == entry.resource.Get()) {
        throw std::invalid_argument("Texture3D CopyTiles destination buffer cannot be the tiled texture itself.");
    }

    D3D12_TILED_RESOURCE_COORDINATE coordinate{};
    coordinate.X = tileX;
    coordinate.Y = tileY;
    coordinate.Z = tileZ;
    coordinate.Subresource = 0;
    D3D12_TILE_REGION_SIZE region{};
    region.NumTiles = 1;
    region.UseBox = TRUE;
    region.Width = 1;
    region.Height = 1;
    region.Depth = 1;
    commandList->CopyTiles(
        entry.resource.Get(), &coordinate, &region, buffer, bufferOffsetBytes,
        D3D12_TILE_COPY_FLAG_SWIZZLED_TILED_RESOURCE_TO_LINEAR_BUFFER);
}

void TiledResourceManager::copyTileBox3DFromBuffer(
    ID3D12GraphicsCommandList* commandList, std::uint64_t textureId,
    std::uint32_t startX, std::uint32_t startY, std::uint32_t startZ,
    std::uint32_t width, std::uint32_t height, std::uint32_t depth,
    ID3D12Resource* buffer, std::uint64_t bufferOffsetBytes) {
    if (!commandList || !buffer) {
        throw std::invalid_argument(
            "Texture3D box CopyTiles upload requires a command list and buffer.");
    }
    if (bufferOffsetBytes % TileBytes != 0 || width == 0 ||
        height == 0 || depth == 0 ||
        height > std::numeric_limits<std::uint16_t>::max() ||
        depth > std::numeric_limits<std::uint16_t>::max()) {
        throw std::invalid_argument(
            "Texture3D box CopyTiles upload requires non-zero dimensions, D3D12-sized height/depth and a 64 KiB aligned buffer offset.");
    }

    const std::uint64_t planeTileCount =
        static_cast<std::uint64_t>(width) * height;
    if (planeTileCount >
        std::numeric_limits<UINT>::max() / depth) {
        throw std::overflow_error(
            "Texture3D box CopyTiles upload exceeds the D3D12 tile-count limit.");
    }
    const auto tileCount =
        static_cast<UINT>(planeTileCount * depth);
    const std::uint64_t requiredBytes =
        static_cast<std::uint64_t>(tileCount) * TileBytes;

    std::lock_guard<std::mutex> lock(mutex_);
    ensureHealthyLocked();
    auto& entry = requireTextureLocked(textureId);
    ensureTexture3DLocked(entry);
    if (startX >= entry.info.tilesWide ||
        startY >= entry.info.tilesHigh ||
        startZ >= entry.info.tilesDeep ||
        width > entry.info.tilesWide - startX ||
        height > entry.info.tilesHigh - startY ||
        depth > entry.info.tilesDeep - startZ) {
        throw std::out_of_range(
            "Texture3D box CopyTiles upload exceeds the XYZ tile grid.");
    }
    for (std::uint32_t z = startZ; z < startZ + depth; ++z) {
        for (std::uint32_t y = startY; y < startY + height; ++y) {
            for (std::uint32_t x = startX; x < startX + width; ++x) {
                const auto key = tileKey3D(
                    x, y, z, entry.info.tilesWide, entry.info.tilesHigh);
                if (entry.mappings.find(key) == entry.mappings.end()) {
                    throw std::out_of_range(
                        "Texture3D box CopyTiles upload includes an unmapped logical tile.");
                }
            }
        }
    }

    const auto bufferDesc = buffer->GetDesc();
    if (bufferDesc.Dimension != D3D12_RESOURCE_DIMENSION_BUFFER ||
        bufferOffsetBytes > bufferDesc.Width ||
        requiredBytes > bufferDesc.Width - bufferOffsetBytes) {
        throw std::out_of_range(
            "Texture3D box CopyTiles upload buffer does not contain the requested tile region.");
    }
    if (buffer == entry.resource.Get()) {
        throw std::invalid_argument(
            "Texture3D box CopyTiles source buffer cannot be the tiled texture itself.");
    }

    D3D12_TILED_RESOURCE_COORDINATE coordinate{};
    coordinate.X = startX;
    coordinate.Y = startY;
    coordinate.Z = startZ;
    coordinate.Subresource = 0;

    D3D12_TILE_REGION_SIZE region{};
    region.NumTiles = tileCount;
    region.UseBox = TRUE;
    region.Width = width;
    region.Height = static_cast<UINT16>(height);
    region.Depth = static_cast<UINT16>(depth);
    commandList->CopyTiles(
        entry.resource.Get(), &coordinate, &region, buffer, bufferOffsetBytes,
        D3D12_TILE_COPY_FLAG_LINEAR_BUFFER_TO_SWIZZLED_TILED_RESOURCE);
}

void TiledResourceManager::copyTileBox3DToBuffer(
    ID3D12GraphicsCommandList* commandList, std::uint64_t textureId,
    std::uint32_t startX, std::uint32_t startY, std::uint32_t startZ,
    std::uint32_t width, std::uint32_t height, std::uint32_t depth,
    ID3D12Resource* buffer, std::uint64_t bufferOffsetBytes) {
    if (!commandList || !buffer) {
        throw std::invalid_argument(
            "Texture3D box CopyTiles readback requires a command list and buffer.");
    }
    if (bufferOffsetBytes % TileBytes != 0 || width == 0 ||
        height == 0 || depth == 0 ||
        height > std::numeric_limits<std::uint16_t>::max() ||
        depth > std::numeric_limits<std::uint16_t>::max()) {
        throw std::invalid_argument(
            "Texture3D box CopyTiles readback requires non-zero dimensions, D3D12-sized height/depth and a 64 KiB aligned buffer offset.");
    }

    const std::uint64_t planeTileCount =
        static_cast<std::uint64_t>(width) * height;
    if (planeTileCount >
        std::numeric_limits<UINT>::max() / depth) {
        throw std::overflow_error(
            "Texture3D box CopyTiles readback exceeds the D3D12 tile-count limit.");
    }
    const auto tileCount =
        static_cast<UINT>(planeTileCount * depth);
    const std::uint64_t requiredBytes =
        static_cast<std::uint64_t>(tileCount) * TileBytes;

    std::lock_guard<std::mutex> lock(mutex_);
    ensureHealthyLocked();
    auto& entry = requireTextureLocked(textureId);
    ensureTexture3DLocked(entry);
    if (startX >= entry.info.tilesWide ||
        startY >= entry.info.tilesHigh ||
        startZ >= entry.info.tilesDeep ||
        width > entry.info.tilesWide - startX ||
        height > entry.info.tilesHigh - startY ||
        depth > entry.info.tilesDeep - startZ) {
        throw std::out_of_range(
            "Texture3D box CopyTiles readback exceeds the XYZ tile grid.");
    }
    for (std::uint32_t z = startZ; z < startZ + depth; ++z) {
        for (std::uint32_t y = startY; y < startY + height; ++y) {
            for (std::uint32_t x = startX; x < startX + width; ++x) {
                const auto key = tileKey3D(
                    x, y, z, entry.info.tilesWide, entry.info.tilesHigh);
                if (entry.mappings.find(key) == entry.mappings.end()) {
                    throw std::out_of_range(
                        "Texture3D box CopyTiles readback includes an unmapped logical tile.");
                }
            }
        }
    }

    const auto bufferDesc = buffer->GetDesc();
    if (bufferDesc.Dimension != D3D12_RESOURCE_DIMENSION_BUFFER ||
        bufferOffsetBytes > bufferDesc.Width ||
        requiredBytes > bufferDesc.Width - bufferOffsetBytes) {
        throw std::out_of_range(
            "Texture3D box CopyTiles readback buffer does not contain the requested tile region.");
    }
    if (buffer == entry.resource.Get()) {
        throw std::invalid_argument(
            "Texture3D box CopyTiles destination buffer cannot be the tiled texture itself.");
    }

    D3D12_TILED_RESOURCE_COORDINATE coordinate{};
    coordinate.X = startX;
    coordinate.Y = startY;
    coordinate.Z = startZ;
    coordinate.Subresource = 0;

    D3D12_TILE_REGION_SIZE region{};
    region.NumTiles = tileCount;
    region.UseBox = TRUE;
    region.Width = width;
    region.Height = static_cast<UINT16>(height);
    region.Depth = static_cast<UINT16>(depth);
    commandList->CopyTiles(
        entry.resource.Get(), &coordinate, &region, buffer, bufferOffsetBytes,
        D3D12_TILE_COPY_FLAG_SWIZZLED_TILED_RESOURCE_TO_LINEAR_BUFFER);
}

void TiledResourceManager::copyTileRectFromBuffer(
    ID3D12GraphicsCommandList* commandList, std::uint64_t textureId,
    std::uint32_t startX, std::uint32_t startY,
    std::uint32_t width, std::uint32_t height,
    ID3D12Resource* buffer, std::uint64_t bufferOffsetBytes) {
    if (!commandList || !buffer) {
        throw std::invalid_argument("CopyTiles rectangle upload requires a command list and buffer.");
    }
    if (bufferOffsetBytes % TileBytes != 0 || width == 0 || height == 0 ||
        height > std::numeric_limits<std::uint16_t>::max()) {
        throw std::invalid_argument("CopyTiles rectangle upload requires non-zero dimensions and a 64 KiB aligned buffer offset.");
    }
    const std::uint64_t tileCount =
        static_cast<std::uint64_t>(width) * height;
    if (tileCount > std::numeric_limits<UINT>::max()) {
        throw std::overflow_error("CopyTiles rectangle upload exceeds the D3D12 tile-count limit.");
    }
    if (tileCount > std::numeric_limits<std::uint64_t>::max() / TileBytes) {
        throw std::overflow_error("CopyTiles rectangle upload byte count overflows.");
    }
    const std::uint64_t requiredBytes = tileCount * TileBytes;

    std::lock_guard<std::mutex> lock(mutex_);
    ensureHealthyLocked();
    auto& entry = requireTextureLocked(textureId);
    ensureTexture2DLocked(entry);
    if (startX >= entry.info.tilesWide || startY >= entry.info.tilesHigh ||
        width > entry.info.tilesWide - startX ||
        height > entry.info.tilesHigh - startY) {
        throw std::out_of_range("CopyTiles rectangle upload exceeds the tiled texture grid.");
    }
    for (std::uint32_t y = startY; y < startY + height; ++y) {
        for (std::uint32_t x = startX; x < startX + width; ++x) {
            if (entry.mappings.find(tileKey(x, y)) == entry.mappings.end()) {
                throw std::out_of_range("CopyTiles rectangle upload includes an unmapped logical tile.");
            }
        }
    }
    const auto bufferDesc = buffer->GetDesc();
    if (bufferDesc.Dimension != D3D12_RESOURCE_DIMENSION_BUFFER ||
        bufferOffsetBytes > bufferDesc.Width ||
        requiredBytes > bufferDesc.Width - bufferOffsetBytes) {
        throw std::out_of_range("CopyTiles rectangle upload buffer does not contain the requested tile region.");
    }
    if (buffer == entry.resource.Get()) {
        throw std::invalid_argument("CopyTiles source buffer cannot be the tiled texture itself.");
    }

    D3D12_TILED_RESOURCE_COORDINATE coordinate{};
    coordinate.X = startX;
    coordinate.Y = startY;
    coordinate.Z = 0;
    coordinate.Subresource = 0;
    D3D12_TILE_REGION_SIZE region{};
    region.NumTiles = static_cast<UINT>(tileCount);
    region.UseBox = TRUE;
    region.Width = width;
    region.Height = height;
    region.Depth = 1;
    commandList->CopyTiles(
        entry.resource.Get(), &coordinate, &region, buffer, bufferOffsetBytes,
        D3D12_TILE_COPY_FLAG_LINEAR_BUFFER_TO_SWIZZLED_TILED_RESOURCE);
}

void TiledResourceManager::copyTileRectToBuffer(
    ID3D12GraphicsCommandList* commandList, std::uint64_t textureId,
    std::uint32_t startX, std::uint32_t startY,
    std::uint32_t width, std::uint32_t height,
    ID3D12Resource* buffer, std::uint64_t bufferOffsetBytes) {
    if (!commandList || !buffer) {
        throw std::invalid_argument("CopyTiles rectangle readback requires a command list and buffer.");
    }
    if (bufferOffsetBytes % TileBytes != 0 || width == 0 || height == 0) {
        throw std::invalid_argument("CopyTiles rectangle readback requires non-zero dimensions and a 64 KiB aligned buffer offset.");
    }
    const std::uint64_t tileCount =
        static_cast<std::uint64_t>(width) * height;
    if (tileCount > std::numeric_limits<UINT>::max()) {
        throw std::overflow_error("CopyTiles rectangle readback exceeds the D3D12 tile-count limit.");
    }
    if (tileCount > std::numeric_limits<std::uint64_t>::max() / TileBytes) {
        throw std::overflow_error("CopyTiles rectangle readback byte count overflows.");
    }
    const std::uint64_t requiredBytes = tileCount * TileBytes;

    std::lock_guard<std::mutex> lock(mutex_);
    ensureHealthyLocked();
    auto& entry = requireTextureLocked(textureId);
    ensureTexture2DLocked(entry);
    if (startX >= entry.info.tilesWide || startY >= entry.info.tilesHigh ||
        width > entry.info.tilesWide - startX ||
        height > entry.info.tilesHigh - startY) {
        throw std::out_of_range("CopyTiles rectangle readback exceeds the tiled texture grid.");
    }
    for (std::uint32_t y = startY; y < startY + height; ++y) {
        for (std::uint32_t x = startX; x < startX + width; ++x) {
            if (entry.mappings.find(tileKey(x, y)) == entry.mappings.end()) {
                throw std::out_of_range("CopyTiles rectangle readback includes an unmapped logical tile.");
            }
        }
    }
    const auto bufferDesc = buffer->GetDesc();
    if (bufferDesc.Dimension != D3D12_RESOURCE_DIMENSION_BUFFER ||
        bufferOffsetBytes > bufferDesc.Width ||
        requiredBytes > bufferDesc.Width - bufferOffsetBytes) {
        throw std::out_of_range("CopyTiles rectangle readback buffer does not contain the requested tile region.");
    }
    if (buffer == entry.resource.Get()) {
        throw std::invalid_argument("CopyTiles destination buffer cannot be the tiled texture itself.");
    }

    D3D12_TILED_RESOURCE_COORDINATE coordinate{};
    coordinate.X = startX;
    coordinate.Y = startY;
    coordinate.Z = 0;
    coordinate.Subresource = 0;
    D3D12_TILE_REGION_SIZE region{};
    region.NumTiles = static_cast<UINT>(tileCount);
    region.UseBox = TRUE;
    region.Width = width;
    region.Height = height;
    region.Depth = 1;
    commandList->CopyTiles(
        entry.resource.Get(), &coordinate, &region, buffer, bufferOffsetBytes,
        D3D12_TILE_COPY_FLAG_SWIZZLED_TILED_RESOURCE_TO_LINEAR_BUFFER);
}

std::uint64_t TiledResourceManager::signalQueueWork() {
    std::lock_guard<std::mutex> lock(mutex_);
    ensureHealthyLocked();
    return signalQueueLocked();
}

std::uint64_t TiledResourceManager::unmapTileRect(
    std::uint64_t textureId, std::uint32_t startX, std::uint32_t startY,
    std::uint32_t width, std::uint32_t height) {
    if (width == 0 || height == 0 || height > std::numeric_limits<std::uint16_t>::max()) {
        throw std::invalid_argument("Tiled unmap rectangle dimensions must be non-zero and fit D3D12 tile-region limits.");
    }
    const std::uint64_t tileCount64 =
        static_cast<std::uint64_t>(width) * height;
    if (tileCount64 > std::numeric_limits<UINT>::max()) {
        throw std::overflow_error("Tiled unmap rectangle contains too many tiles for one D3D12 mapping update.");
    }
    const auto tileCount = static_cast<UINT>(tileCount64);

    std::lock_guard<std::mutex> lock(mutex_);
    ensureHealthyLocked();
    auto& entry = requireTextureLocked(textureId);
    ensureTexture2DLocked(entry);
    if (startX >= entry.info.tilesWide || startY >= entry.info.tilesHigh ||
        width > entry.info.tilesWide - startX ||
        height > entry.info.tilesHigh - startY) {
        throw std::out_of_range("Tiled unmap rectangle exceeds the standard mip tile grid.");
    }

    std::vector<std::uint64_t> keys;
    std::vector<std::uint32_t> physicalTiles;
    keys.reserve(tileCount);
    physicalTiles.reserve(tileCount);
    for (UINT i = 0; i < tileCount; ++i) {
        const auto x = startX + (i % width);
        const auto y = startY + (i / width);
        const auto key = tileKey(x, y);
        const auto it = entry.mappings.find(key);
        if (it == entry.mappings.end()) {
            throw std::out_of_range("Tiled unmap rectangle contains a logical tile that is not mapped.");
        }
        keys.push_back(key);
        physicalTiles.push_back(it->second.physicalTile);
    }
    pendingTileReleases_.reserve(pendingTileReleases_.size() + tileCount);

    D3D12_TILED_RESOURCE_COORDINATE coordinate{};
    coordinate.X = startX;
    coordinate.Y = startY;
    coordinate.Z = 0;
    coordinate.Subresource = 0;
    D3D12_TILE_REGION_SIZE region{};
    region.NumTiles = tileCount;
    region.UseBox = TRUE;
    region.Width = width;
    region.Height = height;
    region.Depth = 1;

    const D3D12_TILE_RANGE_FLAGS rangeFlag = D3D12_TILE_RANGE_FLAG_NULL;
    const UINT ignoredHeapOffset = 0;
    const UINT nullTileCount = tileCount;
    queue_->UpdateTileMappings(
        entry.resource.Get(), 1, &coordinate, &region, nullptr,
        1, &rangeFlag, &ignoredHeapOffset, &nullTileCount,
        D3D12_TILE_MAPPING_FLAG_NONE);

    const auto resource = entry.resource;
    const auto fenceValue = signalQueueLocked();
    for (UINT i = 0; i < tileCount; ++i) {
        entry.mappings.erase(keys[i]);
        pendingTileReleases_.push_back(
            PendingTileRelease{physicalTiles[i], fenceValue, resource});
    }
    return fenceValue;
}

void TiledResourceManager::markTile3DUsed(
    std::uint64_t textureId, std::uint32_t tileX, std::uint32_t tileY,
    std::uint32_t tileZ, std::uint64_t fenceValue) {
    if (fenceValue == 0) {
        throw std::invalid_argument("Texture3D tile usage tracking requires a non-zero queue fence value.");
    }
    std::lock_guard<std::mutex> lock(mutex_);
    ensureHealthyLocked();
    if (sharedQueue_ ? !sharedQueue_->isSubmitted(fenceValue)
                     : fenceValue > nextFenceValue_) {
        throw std::invalid_argument("Texture3D tile usage fence was not signaled by this manager's DIRECT queue.");
    }
    auto& entry = requireTextureLocked(textureId);
    ensureTexture3DLocked(entry);
    if (tileX >= entry.info.tilesWide || tileY >= entry.info.tilesHigh ||
        tileZ >= entry.info.tilesDeep) {
        throw std::out_of_range("Texture3D tile usage coordinate exceeds the volume tile grid.");
    }
    const auto key = tileKey3D(tileX, tileY, tileZ,
                               entry.info.tilesWide, entry.info.tilesHigh);
    const auto it = entry.mappings.find(key);
    if (it == entry.mappings.end()) {
        throw std::out_of_range("Cannot mark an unmapped Texture3D tile as used.");
    }
    if (fenceValue < it->second.lastUseFenceValue) {
        throw std::invalid_argument("Texture3D tile usage fence value cannot move backwards.");
    }
    it->second.lastUseFenceValue = fenceValue;
    it->second.lastTouch = nextTouchLocked();
}

void TiledResourceManager::setTile3DPriority(
    std::uint64_t textureId, std::uint32_t tileX, std::uint32_t tileY,
    std::uint32_t tileZ, std::uint32_t priority) {
    std::lock_guard<std::mutex> lock(mutex_);
    ensureHealthyLocked();
    auto& entry = requireTextureLocked(textureId);
    ensureTexture3DLocked(entry);
    if (tileX >= entry.info.tilesWide || tileY >= entry.info.tilesHigh ||
        tileZ >= entry.info.tilesDeep) {
        throw std::out_of_range("Texture3D tile priority coordinate exceeds the volume tile grid.");
    }
    const auto key = tileKey3D(tileX, tileY, tileZ,
                               entry.info.tilesWide, entry.info.tilesHigh);
    const auto it = entry.mappings.find(key);
    if (it == entry.mappings.end()) {
        throw std::out_of_range("Cannot set priority for an unmapped Texture3D tile.");
    }
    it->second.priority = priority;
}

void TiledResourceManager::markTileUsed(
    std::uint64_t textureId, std::uint32_t tileX, std::uint32_t tileY,
    std::uint64_t fenceValue) {
    if (fenceValue == 0) {
        throw std::invalid_argument("Tile usage tracking requires a non-zero queue fence value.");
    }
    std::lock_guard<std::mutex> lock(mutex_);
    ensureHealthyLocked();
    if (sharedQueue_ ? !sharedQueue_->isSubmitted(fenceValue)
                     : fenceValue > nextFenceValue_) {
        throw std::invalid_argument("Tile usage fence value has not been signaled by this manager's DIRECT queue.");
    }
    auto& entry = requireTextureLocked(textureId);
    ensureTexture2DLocked(entry);
    const auto it = entry.mappings.find(tileKey(tileX, tileY));
    if (it == entry.mappings.end()) {
        throw std::out_of_range("Cannot mark an unmapped logical tile as used.");
    }
    if (fenceValue < it->second.lastUseFenceValue) {
        throw std::invalid_argument("Tile usage fence value cannot move backwards.");
    }
    const auto touch = nextTouchLocked();
    it->second.lastUseFenceValue = fenceValue;
    it->second.lastTouch = touch;
}

void TiledResourceManager::setTilePriority(
    std::uint64_t textureId, std::uint32_t tileX, std::uint32_t tileY,
    std::uint32_t priority) {
    std::lock_guard<std::mutex> lock(mutex_);
    ensureHealthyLocked();
    auto& entry = requireTextureLocked(textureId);
    ensureTexture2DLocked(entry);
    const auto it = entry.mappings.find(tileKey(tileX, tileY));
    if (it == entry.mappings.end()) {
        throw std::out_of_range("Cannot set priority for an unmapped logical tile.");
    }
    it->second.priority = priority;
}

TileEvictionResult TiledResourceManager::evictLeastRecentlyUsed(
    std::uint64_t textureId, std::uint32_t maxTiles,
    std::uint32_t maximumPriority) {
    if (maxTiles == 0) {
        throw std::invalid_argument("LRU tile eviction requires a non-zero tile count.");
    }

    std::lock_guard<std::mutex> lock(mutex_);
    ensureHealthyLocked();
    auto& entry = requireTextureLocked(textureId);

    const UINT64 completed = mappingFence_->GetCompletedValue();
    if (completed == std::numeric_limits<UINT64>::max()) {
        return {};
    }

    struct Candidate {
        std::uint64_t key{};
        std::uint32_t priority{};
        std::uint64_t lastTouch{};
        std::uint32_t physicalTile{};
        std::uint32_t x{};
        std::uint32_t y{};
        std::uint32_t z{};
    };
    std::vector<Candidate> candidates;
    candidates.reserve(entry.mappings.size());
    for (const auto& [key, binding] : entry.mappings) {
        const bool fenceComplete =
            binding.lastUseFenceValue == 0 ||
            binding.lastUseFenceValue <= completed;
        if (binding.priority <= maximumPriority && fenceComplete) {
            candidates.push_back(Candidate{
                key, binding.priority, binding.lastTouch,
                binding.physicalTile, binding.x, binding.y, binding.z});
        }
    }
    std::sort(candidates.begin(), candidates.end(),
        [](const Candidate& a, const Candidate& b) {
            if (a.priority != b.priority) return a.priority < b.priority;
            if (a.lastTouch != b.lastTouch) return a.lastTouch < b.lastTouch;
            return a.physicalTile < b.physicalTile;
        });

    const auto evictionCount = static_cast<UINT>(
        std::min<std::size_t>(maxTiles, candidates.size()));
    if (evictionCount == 0) {
        return {};
    }

    pendingTileReleases_.reserve(
        pendingTileReleases_.size() + evictionCount);
    std::vector<D3D12_TILED_RESOURCE_COORDINATE> coordinates;
    std::vector<D3D12_TILE_REGION_SIZE> regions;
    coordinates.reserve(evictionCount);
    regions.reserve(evictionCount);
    for (UINT i = 0; i < evictionCount; ++i) {
        D3D12_TILED_RESOURCE_COORDINATE coordinate{};
        coordinate.X = candidates[i].x;
        coordinate.Y = candidates[i].y;
        coordinate.Z = candidates[i].z;
        coordinate.Subresource = 0;
        coordinates.push_back(coordinate);

        D3D12_TILE_REGION_SIZE region{};
        region.NumTiles = 1;
        region.UseBox = TRUE;
        region.Width = 1;
        region.Height = 1;
        region.Depth = 1;
        regions.push_back(region);
    }

    const D3D12_TILE_RANGE_FLAGS rangeFlag = D3D12_TILE_RANGE_FLAG_NULL;
    const UINT ignoredHeapOffset = 0;
    const UINT rangeTileCount = evictionCount;
    queue_->UpdateTileMappings(
        entry.resource.Get(), evictionCount,
        coordinates.data(), regions.data(), nullptr,
        1, &rangeFlag, &ignoredHeapOffset, &rangeTileCount,
        D3D12_TILE_MAPPING_FLAG_NONE);

    const auto resource = entry.resource;
    const auto fenceValue = signalQueueLocked();
    for (UINT i = 0; i < evictionCount; ++i) {
        entry.mappings.erase(candidates[i].key);
        pendingTileReleases_.push_back(PendingTileRelease{
            candidates[i].physicalTile, fenceValue, resource});
    }

    return TileEvictionResult{evictionCount, fenceValue};
}

TileEvictionResult TiledResourceManager::evictLeastRecentlyUsed(
    std::uint32_t maxTiles, std::uint32_t maximumPriority) {
    if (maxTiles == 0) {
        throw std::invalid_argument("Global LRU tile eviction requires a non-zero tile count.");
    }

    std::lock_guard<std::mutex> lock(mutex_);
    ensureHealthyLocked();

    const UINT64 completed = mappingFence_->GetCompletedValue();
    if (completed == std::numeric_limits<UINT64>::max()) {
        return {};
    }

    struct Candidate {
        std::uint64_t textureId{};
        std::uint64_t key{};
        std::uint32_t priority{};
        std::uint64_t lastTouch{};
        std::uint32_t physicalTile{};
        std::uint32_t x{};
        std::uint32_t y{};
        std::uint32_t z{};
    };
    std::vector<Candidate> candidates;
    for (const auto& [textureId, texture] : textures_) {
        for (const auto& [key, binding] : texture.mappings) {
            const bool fenceComplete =
                binding.lastUseFenceValue == 0 ||
                binding.lastUseFenceValue <= completed;
            if (binding.priority <= maximumPriority && fenceComplete) {
                candidates.push_back(Candidate{
                    textureId, key, binding.priority, binding.lastTouch,
                    binding.physicalTile, binding.x, binding.y, binding.z});
            }
        }
    }

    std::sort(candidates.begin(), candidates.end(),
        [](const Candidate& a, const Candidate& b) {
            if (a.priority != b.priority) return a.priority < b.priority;
            if (a.lastTouch != b.lastTouch) return a.lastTouch < b.lastTouch;
            if (a.textureId != b.textureId) return a.textureId < b.textureId;
            return a.physicalTile < b.physicalTile;
        });

    const auto evictionCount = static_cast<UINT>(
        std::min<std::size_t>(maxTiles, candidates.size()));
    if (evictionCount == 0) {
        return {};
    }

    struct ResourceBatch {
        std::uint64_t textureId{};
        Microsoft::WRL::ComPtr<ID3D12Resource> resource;
        std::vector<Candidate> tiles;
        std::vector<D3D12_TILED_RESOURCE_COORDINATE> coordinates;
        std::vector<D3D12_TILE_REGION_SIZE> regions;
    };
    std::map<std::uint64_t, ResourceBatch> batches;
    for (UINT i = 0; i < evictionCount; ++i) {
        const auto& candidate = candidates[i];
        auto [it, inserted] = batches.try_emplace(candidate.textureId);
        auto& batch = it->second;
        if (inserted) {
            batch.textureId = candidate.textureId;
            batch.resource = requireTextureLocked(candidate.textureId).resource;
        }
        batch.tiles.push_back(candidate);

        D3D12_TILED_RESOURCE_COORDINATE coordinate{};
        coordinate.X = candidate.x;
        coordinate.Y = candidate.y;
        coordinate.Z = candidate.z;
        coordinate.Subresource = 0;
        batch.coordinates.push_back(coordinate);

        D3D12_TILE_REGION_SIZE region{};
        region.NumTiles = 1;
        region.UseBox = TRUE;
        region.Width = 1;
        region.Height = 1;
        region.Depth = 1;
        batch.regions.push_back(region);
    }

    pendingTileReleases_.reserve(
        pendingTileReleases_.size() + evictionCount);

    // UpdateTileMappings accepts one resource per call. Batch all selected
    // regions for each texture into one NULL mapping update.
    const D3D12_TILE_RANGE_FLAGS rangeFlag = D3D12_TILE_RANGE_FLAG_NULL;
    const UINT ignoredHeapOffset = 0;
    for (const auto& [textureId, batch] : batches) {
        (void)textureId;
        const auto rangeTileCount = static_cast<UINT>(batch.tiles.size());
        queue_->UpdateTileMappings(
            batch.resource.Get(), rangeTileCount,
            batch.coordinates.data(), batch.regions.data(), nullptr,
            1, &rangeFlag, &ignoredHeapOffset, &rangeTileCount,
            D3D12_TILE_MAPPING_FLAG_NONE);
    }

    // One queue fence protects every unmap issued above across all textures.
    const auto fenceValue = signalQueueLocked();
    for (const auto& [textureId, batch] : batches) {
        auto& texture = requireTextureLocked(textureId);
        for (const auto& tile : batch.tiles) {
            texture.mappings.erase(tile.key);
            pendingTileReleases_.push_back(PendingTileRelease{
                tile.physicalTile, fenceValue, batch.resource});
        }
    }

    return TileEvictionResult{evictionCount, fenceValue};
}

std::uint64_t TiledResourceManager::destroyTexture(std::uint64_t textureId) {
    std::lock_guard<std::mutex> lock(mutex_);
    ensureHealthyLocked();
    auto it = textures_.find(textureId);
    if (it == textures_.end()) {
        throw std::out_of_range("Tiled texture ID is not registered.");
    }

    auto& entry = it->second;
    pendingTileReleases_.reserve(
        pendingTileReleases_.size() + entry.mappings.size());
    pendingTextureReleases_.reserve(pendingTextureReleases_.size() + 1);

    const auto resource = entry.resource;
    for (const auto& [key, binding] : entry.mappings) {
        (void)key;
        D3D12_TILED_RESOURCE_COORDINATE coordinate{};
        coordinate.X = binding.x;
        coordinate.Y = binding.y;
        coordinate.Z = binding.z;
        coordinate.Subresource = 0;

        D3D12_TILE_REGION_SIZE region{};
        region.NumTiles = 1;
        region.UseBox = TRUE;
        region.Width = 1;
        region.Height = 1;
        region.Depth = 1;

        const D3D12_TILE_RANGE_FLAGS rangeFlag = D3D12_TILE_RANGE_FLAG_NULL;
        const UINT ignoredHeapOffset = 0;
        const UINT tileCount = 1;
        queue_->UpdateTileMappings(
            resource.Get(), 1, &coordinate, &region, nullptr,
            1, &rangeFlag, &ignoredHeapOffset, &tileCount,
            D3D12_TILE_MAPPING_FLAG_NONE);
    }

    const auto fenceValue = signalQueueLocked();
    for (const auto& [key, binding] : entry.mappings) {
        (void)key;
        pendingTileReleases_.push_back(
            PendingTileRelease{binding.physicalTile, fenceValue, resource});
    }
    pendingTextureReleases_.push_back(
        PendingTextureRelease{fenceValue, resource});
    textures_.erase(it);
    return fenceValue;
}

std::size_t TiledResourceManager::collectCompleted() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (poisoned_) return 0;

    const UINT64 completed = mappingFence_->GetCompletedValue();
    if (completed == std::numeric_limits<UINT64>::max()) {
        return 0; // Device removed: do not recycle physical tile slots.
    }

    std::size_t reclaimed = 0;
    auto tile = pendingTileReleases_.begin();
    while (tile != pendingTileReleases_.end()) {
        if (completed >= tile->fenceValue) {
            freeTiles_.push_back(tile->physicalTile);
            tile = pendingTileReleases_.erase(tile);
            ++reclaimed;
        } else {
            ++tile;
        }
    }

    auto textureIt = pendingTextureReleases_.begin();
    while (textureIt != pendingTextureReleases_.end()) {
        if (completed >= textureIt->fenceValue) {
            textureIt = pendingTextureReleases_.erase(textureIt);
        } else {
            ++textureIt;
        }
    }
    return reclaimed;
}

bool TiledResourceManager::waitForFence(
    std::uint64_t value, std::uint32_t timeoutMs) const {
    if (value == 0) return true;
    const UINT64 completed = mappingFence_->GetCompletedValue();
    if (completed == std::numeric_limits<UINT64>::max()) return false;
    if (completed >= value) return true;

    HANDLE eventHandle = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!eventHandle) {
        throw std::runtime_error("CreateEventW failed while waiting for tiled mapping fence.");
    }
    const HRESULT hr = mappingFence_->SetEventOnCompletion(value, eventHandle);
    if (FAILED(hr)) {
        CloseHandle(eventHandle);
        fail("ID3D12Fence::SetEventOnCompletion", hr);
    }
    const DWORD waitResult = WaitForSingleObject(eventHandle, timeoutMs);
    CloseHandle(eventHandle);
    if (waitResult == WAIT_FAILED) {
        throw std::runtime_error("WaitForSingleObject failed for tiled mapping fence.");
    }
    return waitResult == WAIT_OBJECT_0;
}

TiledResourceStats TiledResourceManager::stats() const {
    std::lock_guard<std::mutex> lock(mutex_);
    TiledResourceStats result{};
    result.tiledResourceTier = tiledResourceTier_;
    result.tileCapacity = tileCapacity_;
    result.freeTiles = static_cast<std::uint32_t>(freeTiles_.size());
    result.pendingTileReleases =
        static_cast<std::uint32_t>(pendingTileReleases_.size());
    result.liveTextures = static_cast<std::uint32_t>(textures_.size());
    result.tileBytes = TileBytes;
    result.heapBytes = static_cast<std::uint64_t>(tileCapacity_) * TileBytes;
    result.lastMappingFenceValue = nextFenceValue_;
    result.poisoned = poisoned_;
    for (const auto& [id, entry] : textures_) {
        (void)id;
        const auto mapped =
            static_cast<std::uint32_t>(entry.mappings.size());
        result.mappedTiles += mapped;
        if (entry.info.dimension == TiledTextureDimension::Texture3D) {
            ++result.liveTexture3D;
            result.mappedTexture3DTiles += mapped;
        } else {
            ++result.liveTexture2D;
            result.mappedTexture2DTiles += mapped;
        }
    }
    return result;
}

ID3D12Heap* TiledResourceManager::pageableHeap() const noexcept {
    return tileHeap_.Get();
}

ID3D12Fence* TiledResourceManager::mappingFence() const noexcept {
    return mappingFence_.Get();
}

} // namespace nullvi
