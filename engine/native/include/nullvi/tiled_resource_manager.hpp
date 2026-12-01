#pragma once

#include "nullvi/gpu_queue.hpp"
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <vector>

namespace nullvi {

enum class TiledTextureDimension : std::uint8_t {
    Texture2D,
    Texture3D,
};

struct TiledTextureInfo {
    std::uint64_t id{};
    TiledTextureDimension dimension{TiledTextureDimension::Texture2D};
    std::uint64_t width{};
    std::uint32_t height{};
    std::uint32_t depth{1};
    DXGI_FORMAT format{DXGI_FORMAT_UNKNOWN};
    std::uint32_t tileWidthTexels{};
    std::uint32_t tileHeightTexels{};
    std::uint32_t tileDepthTexels{1};
    std::uint32_t tilesWide{};
    std::uint32_t tilesHigh{};
    std::uint32_t tilesDeep{1};
    std::uint32_t totalTiles{};
};

struct TileMappingResult {
    std::uint32_t physicalTile{};
    std::uint64_t mappingFenceValue{};
};

struct TileBatchMappingResult {
    std::vector<std::uint32_t> physicalTiles;
    std::uint64_t mappingFenceValue{};
};

struct TileEvictionResult {
    std::uint32_t tilesEvicted{};
    std::uint64_t mappingFenceValue{};
};

struct TiledResourceStats {
    std::uint32_t tiledResourceTier{};
    std::uint32_t tileCapacity{};
    std::uint32_t freeTiles{};
    std::uint32_t mappedTiles{};
    std::uint32_t pendingTileReleases{};
    std::uint32_t liveTextures{};
    std::uint32_t liveTexture2D{};
    std::uint32_t liveTexture3D{};
    std::uint32_t mappedTexture2DTiles{};
    std::uint32_t mappedTexture3DTiles{};
    std::uint64_t tileBytes{};
    std::uint64_t heapBytes{};
    std::uint64_t lastMappingFenceValue{};
    bool poisoned{};
};

// D3D12 sparse/tiled texture baseline.
// Mapping/copy operations support one-mip 2D textures plus single-tile XYZ
// operations for one-mip Texture3D resources. Rectangular batch operations
// remain 2D-only; callers must order mapping updates and GPU use on the supplied
// DIRECT queue, or synchronize externally.
// All mapping updates and all GPU uses must be ordered on the supplied DIRECT
// queue, or externally synchronized by the caller.
class TiledResourceManager {
public:
    TiledResourceManager(ID3D12Device* device, IDXGIAdapter3* adapter,
                         ID3D12CommandQueue* directQueue,
                         std::uint32_t physicalTileCapacity,
                         GpuQueue* sharedQueue = nullptr);
    TiledResourceManager(const TiledResourceManager&) = delete;
    TiledResourceManager& operator=(const TiledResourceManager&) = delete;

    TiledTextureInfo createTexture2D(std::uint64_t id, std::uint64_t width,
                                     std::uint32_t height, DXGI_FORMAT format);
    TiledTextureInfo createTexture3D(std::uint64_t id, std::uint64_t width,
                                     std::uint32_t height, std::uint32_t depth,
                                     DXGI_FORMAT format);
    Microsoft::WRL::ComPtr<ID3D12Resource> texture(std::uint64_t id) const;
    TiledTextureInfo textureInfo(std::uint64_t id) const;

    TileMappingResult mapTile(std::uint64_t textureId,
                              std::uint32_t tileX, std::uint32_t tileY);
    std::uint64_t unmapTile(std::uint64_t textureId,
                            std::uint32_t tileX, std::uint32_t tileY);
    TileMappingResult mapTile3D(std::uint64_t textureId,
                                std::uint32_t tileX, std::uint32_t tileY,
                                std::uint32_t tileZ);
    std::uint64_t unmapTile3D(std::uint64_t textureId,
                              std::uint32_t tileX, std::uint32_t tileY,
                              std::uint32_t tileZ);
    // Map/unmap a 3D box in X-major, then Y, then Z tile order. Returned
    // physical slot indices use the same order.
    TileBatchMappingResult mapTileBox3D(
        std::uint64_t textureId, std::uint32_t startX,
        std::uint32_t startY, std::uint32_t startZ,
        std::uint32_t width, std::uint32_t height, std::uint32_t depth);
    std::uint64_t unmapTileBox3D(
        std::uint64_t textureId, std::uint32_t startX,
        std::uint32_t startY, std::uint32_t startZ,
        std::uint32_t width, std::uint32_t height, std::uint32_t depth);

    // Map/unmap a rectangular tile region with one UpdateTileMappings call.
    // Physical slots may be non-contiguous; the result lists them in row-major order.
    TileBatchMappingResult mapTileRect(std::uint64_t textureId,
                                       std::uint32_t startX, std::uint32_t startY,
                                       std::uint32_t width, std::uint32_t height);
    std::uint64_t unmapTileRect(std::uint64_t textureId,
                                std::uint32_t startX, std::uint32_t startY,
                                std::uint32_t width, std::uint32_t height);

    // Mark the most recent submission on the manager's DIRECT queue that reads
    // or writes a mapped tile. Call after signalQueueWork() for that submission.
    void markTileUsed(std::uint64_t textureId, std::uint32_t tileX,
                      std::uint32_t tileY, std::uint64_t fenceValue);
    // Lower numeric priority is less important and is evicted first.
    void setTilePriority(std::uint64_t textureId, std::uint32_t tileX,
                         std::uint32_t tileY, std::uint32_t priority);
    void markTile3DUsed(std::uint64_t textureId, std::uint32_t tileX,
                        std::uint32_t tileY, std::uint32_t tileZ,
                        std::uint64_t fenceValue);
    void setTile3DPriority(std::uint64_t textureId, std::uint32_t tileX,
                           std::uint32_t tileY, std::uint32_t tileZ,
                           std::uint32_t priority);
    // Evict up to maxTiles eligible tiles in this texture, preferring lower
    // priority then least-recently-used. Only completed-fence tiles are eligible.
    TileEvictionResult evictLeastRecentlyUsed(std::uint64_t textureId,
                                               std::uint32_t maxTiles,
                                               std::uint32_t maximumPriority);
    // Global variant: candidates are selected across all registered textures.
    // Each texture gets its own NULL-mapping update; one final fence protects
    // every selected physical tile slot.
    TileEvictionResult evictLeastRecentlyUsed(std::uint32_t maxTiles,
                                               std::uint32_t maximumPriority);

    // The command list must use COPY_DEST for upload and COPY_SOURCE for readback
    // on the tiled resource. The buffer must have the matching copy state.
    // BufferStartOffsetInBytes must be 64 KiB aligned and cover one full tile.
    void copyTileFromBuffer(ID3D12GraphicsCommandList* commandList,
                            std::uint64_t textureId, std::uint32_t tileX,
                            std::uint32_t tileY, ID3D12Resource* buffer,
                            std::uint64_t bufferOffsetBytes);
    void copyTileToBuffer(ID3D12GraphicsCommandList* commandList,
                          std::uint64_t textureId, std::uint32_t tileX,
                          std::uint32_t tileY, ID3D12Resource* buffer,
                          std::uint64_t bufferOffsetBytes);
    void copyTile3DFromBuffer(ID3D12GraphicsCommandList* commandList,
                              std::uint64_t textureId,
                              std::uint32_t tileX, std::uint32_t tileY,
                              std::uint32_t tileZ, ID3D12Resource* buffer,
                              std::uint64_t bufferOffsetBytes);
    void copyTile3DToBuffer(ID3D12GraphicsCommandList* commandList,
                            std::uint64_t textureId,
                            std::uint32_t tileX, std::uint32_t tileY,
                            std::uint32_t tileZ, ID3D12Resource* buffer,
                            std::uint64_t bufferOffsetBytes);
    void copyTileBox3DFromBuffer(
        ID3D12GraphicsCommandList* commandList, std::uint64_t textureId,
        std::uint32_t startX, std::uint32_t startY, std::uint32_t startZ,
        std::uint32_t width, std::uint32_t height, std::uint32_t depth,
        ID3D12Resource* buffer, std::uint64_t bufferOffsetBytes);
    void copyTileBox3DToBuffer(
        ID3D12GraphicsCommandList* commandList, std::uint64_t textureId,
        std::uint32_t startX, std::uint32_t startY, std::uint32_t startZ,
        std::uint32_t width, std::uint32_t height, std::uint32_t depth,
        ID3D12Resource* buffer, std::uint64_t bufferOffsetBytes);
    void copyTileRectFromBuffer(ID3D12GraphicsCommandList* commandList,
                                std::uint64_t textureId,
                                std::uint32_t startX, std::uint32_t startY,
                                std::uint32_t width, std::uint32_t height,
                                ID3D12Resource* buffer,
                                std::uint64_t bufferOffsetBytes);
    void copyTileRectToBuffer(ID3D12GraphicsCommandList* commandList,
                              std::uint64_t textureId,
                              std::uint32_t startX, std::uint32_t startY,
                              std::uint32_t width, std::uint32_t height,
                              ID3D12Resource* buffer,
                              std::uint64_t bufferOffsetBytes);

    // Signal after command lists submitted to this same queue; the resulting
    // value can be passed to waitForFence() or mark the pageable heap as used.
    std::uint64_t signalQueueWork();

    // Removes all remaining tile mappings, then retires the texture object after
    // the queue fence. New submissions using the texture must stop before this call.
    std::uint64_t destroyTexture(std::uint64_t textureId);

    // Returns heap slots only after the mapping queue's fence has completed.
    std::size_t collectCompleted();
    bool waitForFence(std::uint64_t value, std::uint32_t timeoutMs = 30000) const;

    TiledResourceStats stats() const;
    ID3D12Heap* pageableHeap() const noexcept;
    ID3D12Fence* mappingFence() const noexcept;

private:
    struct TileBinding {
        std::uint32_t x{};
        std::uint32_t y{};
        std::uint32_t physicalTile{};
        std::uint32_t priority{};
        std::uint64_t lastTouch{};
        std::uint64_t lastUseFenceValue{};
        std::uint32_t z{};
    };
    struct TextureEntry {
        Microsoft::WRL::ComPtr<ID3D12Resource> resource;
        TiledTextureInfo info{};
        std::map<std::uint64_t, TileBinding> mappings;
    };
    struct PendingTileRelease {
        std::uint32_t physicalTile{};
        std::uint64_t fenceValue{};
        Microsoft::WRL::ComPtr<ID3D12Resource> resource;
    };
    struct PendingTextureRelease {
        std::uint64_t fenceValue{};
        Microsoft::WRL::ComPtr<ID3D12Resource> resource;
    };

    static std::uint64_t tileKey(std::uint32_t x, std::uint32_t y) noexcept;
    static std::uint64_t tileKey3D(std::uint32_t x, std::uint32_t y,
                                   std::uint32_t z, std::uint32_t tilesWide,
                                   std::uint32_t tilesHigh) noexcept;
    std::uint64_t signalQueueLocked();
    TextureEntry& requireTextureLocked(std::uint64_t id);
    const TextureEntry& requireTextureLocked(std::uint64_t id) const;
    void ensureHealthyLocked() const;
    void ensureTexture2DLocked(const TextureEntry& entry) const;
    void ensureTexture3DLocked(const TextureEntry& entry) const;
    std::uint64_t nextTouchLocked();

    Microsoft::WRL::ComPtr<ID3D12Device> device_;
    Microsoft::WRL::ComPtr<IDXGIAdapter3> adapter_;
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> queue_;
    GpuQueue* sharedQueue_{}; // non-owning; must outlive this manager
    Microsoft::WRL::ComPtr<ID3D12Heap> tileHeap_;
    Microsoft::WRL::ComPtr<ID3D12Fence> mappingFence_;
    std::uint32_t tiledResourceTier_{};
    std::uint32_t tileCapacity_{};
    std::uint64_t nextFenceValue_{};
    std::uint64_t touchClock_{};
    bool poisoned_{};
    mutable std::mutex mutex_;
    std::vector<std::uint32_t> freeTiles_;
    std::map<std::uint64_t, TextureEntry> textures_;
    std::vector<PendingTileRelease> pendingTileReleases_;
    std::vector<PendingTextureRelease> pendingTextureReleases_;
};

} // namespace nullvi
