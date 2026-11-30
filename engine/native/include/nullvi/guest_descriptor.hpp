#pragma once

#include "nullvi/descriptor_heap.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <span>
#include <wrl/client.h>

namespace nullvi {

// NULL-VI's documented guest wire format. This is NOT an Xbox/XG descriptor layout.
constexpr std::uint32_t GuestDescriptorMagic = 0x3144564Eu; // "NVD1" little-endian
constexpr std::size_t GuestDescriptorBytes = 32;

enum class GuestDescriptorKind : std::uint8_t { SrvBuffer = 1, UavBuffer = 2 };
enum class GuestBufferFormat : std::uint32_t {
    Structured = 0,
    R32Float = 1,
    R32Uint = 2,
    R32Sint = 3,
    R16Float = 4,
    R16Uint = 5,
    R8Uint = 6
};

struct GuestBufferDescriptor {
    GuestDescriptorKind kind{};
    GuestBufferFormat format{};
    std::uint32_t resourceId{};
    std::uint32_t firstElement{};
    std::uint32_t elementCount{};
    std::uint32_t structureStride{};
};

GuestBufferDescriptor decodeGuestBufferDescriptor(
    std::span<const std::byte> bytes);

class GuestDescriptorTable {
public:
    void registerBuffer(std::uint32_t resourceId, ID3D12Resource* resource);
    bool unregisterResource(std::uint32_t resourceId) noexcept;

    DescriptorAllocation createBufferView(
        std::span<const std::byte> wireDescriptor,
        DescriptorHeapArena& destinationHeap) const;

    std::size_t resourceCount() const noexcept;

private:
    struct ResourceEntry {
        Microsoft::WRL::ComPtr<ID3D12Resource> resource;
        std::uint64_t byteWidth{};
    };

    mutable std::mutex mutex_;
    std::map<std::uint32_t, ResourceEntry> resources_;
};

} // namespace nullvi
