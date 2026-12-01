#pragma once

#include "nullvi/descriptor_heap.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <span>
#include <wrl/client.h>
#include <vector>

namespace nullvi {

class GpuVirtualAddressSpace;

constexpr std::uint32_t GuestDescriptorMagic = 0x3144564Eu; // "NVD1" little-endian
constexpr std::size_t GuestDescriptorBytes = 32;

enum class GuestDescriptorKind : std::uint8_t {
    SrvBuffer = 1,
    UavBuffer = 2,
    SrvTexture2D = 3,
    UavTexture2D = 4,
    SrvTexture3D = 5,
    UavTexture3D = 6
};
enum class GuestBufferFormat : std::uint32_t {
    Structured = 0, R32Float = 1, R32Uint = 2, R32Sint = 3,
    R16Float = 4, R16Uint = 5, R8Uint = 6
};

struct GuestBufferDescriptor {
    GuestDescriptorKind kind{};
    GuestBufferFormat format{};
    std::uint32_t resourceId{};
    std::uint32_t firstElement{};
    std::uint32_t elementCount{};
    std::uint32_t structureStride{};
};

GuestBufferDescriptor decodeGuestBufferDescriptor(std::span<const std::byte> bytes);

enum class GuestTextureViewDimension : std::uint8_t {
    Texture2D = 2,
    Texture2DArray = 3,
    Texture3D = 4,
};

struct GuestTexture2DDescriptor {
    GuestDescriptorKind kind{};
    std::uint32_t resourceId{};
    DXGI_FORMAT format{DXGI_FORMAT_UNKNOWN};
    GuestTextureViewDimension dimension{GuestTextureViewDimension::Texture2D};
    std::uint32_t mostDetailedMip{};
    std::uint32_t mipLevels{};
    std::uint32_t planeSlice{};
    std::uint32_t firstArraySlice{};
    std::uint32_t arraySize{1};
};

GuestTexture2DDescriptor decodeGuestTexture2DDescriptor(
    std::span<const std::byte> bytes);

// Texture3D reuses the NVD1 texture descriptor kind but has a dedicated
// wire decoder: SRVs reserve bytes 24..31, while UAVs use them for W-slice range.
struct GuestTexture3DDescriptor {
    GuestDescriptorKind kind{};
    std::uint32_t resourceId{};
    DXGI_FORMAT format{DXGI_FORMAT_UNKNOWN};
    std::uint32_t mostDetailedMip{};
    std::uint32_t mipLevels{};
    std::uint32_t firstWSlice{};
    std::uint32_t wSize{};
};

GuestTexture3DDescriptor decodeGuestTexture3DDescriptor(
    std::span<const std::byte> bytes);

class GuestDescriptorTable {
public:
    void registerBuffer(std::uint32_t resourceId, ID3D12Resource* resource);
    void registerTexture2D(std::uint32_t resourceId, ID3D12Resource* resource);
    void registerTexture3D(std::uint32_t resourceId, ID3D12Resource* resource);
    bool unregisterResource(std::uint32_t resourceId) noexcept;
    DescriptorAllocation createBufferView(
        std::span<const std::byte> wireDescriptor,
        DescriptorHeapArena& destinationHeap) const;
    // Translates mixed buffer SRV/UAV descriptors into one contiguous shader-visible range.
    std::vector<DescriptorAllocation> createBufferViewTable(
        std::span<const std::array<std::byte, GuestDescriptorBytes>> wireDescriptors,
        DescriptorHeapArena& destinationHeap) const;
    DescriptorAllocation createBufferViewFromGuestAddress(
        std::span<const std::byte> wireDescriptor,
        DescriptorHeapArena& destinationHeap,
        GpuVirtualAddressSpace& addressSpace,
        std::uint64_t guestAddress) const;
    DescriptorAllocation createTexture2DSrv(
        std::span<const std::byte> wireDescriptor,
        DescriptorHeapArena& destinationHeap) const;
    DescriptorAllocation createTexture2DUav(
        std::span<const std::byte> wireDescriptor,
        DescriptorHeapArena& destinationHeap) const;
    DescriptorAllocation createTexture3DSrv(
        std::span<const std::byte> wireDescriptor,
        DescriptorHeapArena& destinationHeap) const;
    DescriptorAllocation createTexture3DUav(
        std::span<const std::byte> wireDescriptor,
        DescriptorHeapArena& destinationHeap) const;
    // Translates a mixed Texture3D SRV/UAV batch atomically into one contiguous table.
    std::vector<DescriptorAllocation> createTexture3DViewTable(
        std::span<const std::array<std::byte, GuestDescriptorBytes>> wireDescriptors,
        DescriptorHeapArena& destinationHeap) const;
    // Translates a batch into one physically contiguous shader-visible UAV range.
    std::vector<DescriptorAllocation> createTexture2DUavTable(
        std::span<const std::array<std::byte, GuestDescriptorBytes>> wireDescriptors,
        DescriptorHeapArena& destinationHeap) const;
    // Translates a mixed SRV/UAV table into one contiguous shader-visible range.
    std::vector<DescriptorAllocation> createTexture2DViewTable(
        std::span<const std::array<std::byte, GuestDescriptorBytes>> wireDescriptors,
        DescriptorHeapArena& destinationHeap) const;
    std::size_t resourceCount() const noexcept;

private:
    struct ResourceEntry {
        Microsoft::WRL::ComPtr<ID3D12Resource> resource;
        std::uint64_t byteWidth{};
        D3D12_RESOURCE_FLAGS flags{D3D12_RESOURCE_FLAG_NONE};
        D3D12_RESOURCE_DESC desc{};
    };
    mutable std::mutex mutex_;
    std::map<std::uint32_t, ResourceEntry> resources_;
};

} // namespace nullvi
