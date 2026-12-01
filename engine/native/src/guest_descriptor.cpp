#include "nullvi/guest_descriptor.hpp"
#include "nullvi/gpu_va_space.hpp"
#include <algorithm>
#include <limits>
#include <stdexcept>
#include <utility>
#include <vector>

namespace nullvi {
namespace {

std::uint16_t readU16(std::span<const std::byte> bytes, std::size_t offset) {
    return static_cast<std::uint16_t>(
        std::to_integer<std::uint8_t>(bytes[offset]) |
        (static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(bytes[offset + 1])) << 8));
}

std::uint32_t readU32(std::span<const std::byte> bytes, std::size_t offset) {
    return static_cast<std::uint32_t>(
        std::to_integer<std::uint8_t>(bytes[offset]) |
        (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(bytes[offset + 1])) << 8) |
        (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(bytes[offset + 2])) << 16) |
        (static_cast<std::uint32_t>(std::to_integer<std::uint8_t>(bytes[offset + 3])) << 24));
}

DXGI_FORMAT toDxgiFormat(GuestBufferFormat format) {
    switch (format) {
    case GuestBufferFormat::R32Float: return DXGI_FORMAT_R32_FLOAT;
    case GuestBufferFormat::R32Uint: return DXGI_FORMAT_R32_UINT;
    case GuestBufferFormat::R32Sint: return DXGI_FORMAT_R32_SINT;
    case GuestBufferFormat::R16Float: return DXGI_FORMAT_R16_FLOAT;
    case GuestBufferFormat::R16Uint: return DXGI_FORMAT_R16_UINT;
    case GuestBufferFormat::R8Uint: return DXGI_FORMAT_R8_UINT;
    case GuestBufferFormat::Structured: return DXGI_FORMAT_UNKNOWN;
    }
    throw std::invalid_argument("Guest descriptor uses an unsupported buffer format.");
}

std::uint32_t typedElementBytes(GuestBufferFormat format) {
    switch (format) {
    case GuestBufferFormat::R32Float:
    case GuestBufferFormat::R32Uint:
    case GuestBufferFormat::R32Sint: return 4;
    case GuestBufferFormat::R16Float:
    case GuestBufferFormat::R16Uint: return 2;
    case GuestBufferFormat::R8Uint: return 1;
    case GuestBufferFormat::Structured: return 0;
    }
    throw std::invalid_argument("Guest descriptor uses an unsupported buffer format.");
}

void validateTexture2DFormatSupport(
    ID3D12Resource* resource, DXGI_FORMAT format, bool requireTypedUavStore) {
    if (!resource || format == DXGI_FORMAT_UNKNOWN)
        throw std::invalid_argument("Texture format validation requires a resource and typed format.");
    Microsoft::WRL::ComPtr<ID3D12Device> device;
    const HRESULT deviceResult = resource->GetDevice(IID_PPV_ARGS(&device));
    if (FAILED(deviceResult) || !device)
        throw std::runtime_error("Could not retrieve the D3D12 device for texture format validation.");

    D3D12_FEATURE_DATA_FORMAT_SUPPORT support{};
    support.Format = format;
    const HRESULT supportResult = device->CheckFeatureSupport(
        D3D12_FEATURE_FORMAT_SUPPORT, &support, sizeof(support));
    if (FAILED(supportResult) ||
        (support.Support1 & D3D12_FORMAT_SUPPORT1_TEXTURE2D) == 0) {
        throw std::invalid_argument(
            "Texture view format is not supported for 2D textures on this adapter.");
    }
    if (requireTypedUavStore) {
        if ((support.Support1 & D3D12_FORMAT_SUPPORT1_TYPED_UNORDERED_ACCESS_VIEW) == 0 ||
            (support.Support2 & D3D12_FORMAT_SUPPORT2_UAV_TYPED_STORE) == 0) {
            throw std::invalid_argument(
                "Texture UAV format does not support typed stores on this adapter.");
        }
    } else if ((support.Support1 & D3D12_FORMAT_SUPPORT1_SHADER_LOAD) == 0) {
        throw std::invalid_argument(
            "Texture SRV format does not support shader Load operations on this adapter.");
    }
}

void validateTexture3DFormatSupport(
    ID3D12Resource* resource, DXGI_FORMAT format, bool requireTypedUavStore) {
    if (!resource || format == DXGI_FORMAT_UNKNOWN)
        throw std::invalid_argument("Texture3D format validation requires a resource and typed format.");
    Microsoft::WRL::ComPtr<ID3D12Device> device;
    const HRESULT deviceResult = resource->GetDevice(IID_PPV_ARGS(&device));
    if (FAILED(deviceResult) || !device)
        throw std::runtime_error("Could not retrieve the D3D12 device for Texture3D format validation.");

    D3D12_FEATURE_DATA_FORMAT_SUPPORT support{};
    support.Format = format;
    const HRESULT supportResult = device->CheckFeatureSupport(
        D3D12_FEATURE_FORMAT_SUPPORT, &support, sizeof(support));
    if (FAILED(supportResult) ||
        (support.Support1 & D3D12_FORMAT_SUPPORT1_TEXTURE3D) == 0) {
        throw std::invalid_argument(
            "Texture view format is not supported for 3D textures on this adapter.");
    }
    if (requireTypedUavStore) {
        if ((support.Support1 & D3D12_FORMAT_SUPPORT1_TYPED_UNORDERED_ACCESS_VIEW) == 0 ||
            (support.Support2 & D3D12_FORMAT_SUPPORT2_UAV_TYPED_STORE) == 0) {
            throw std::invalid_argument(
                "Texture3D UAV format does not support typed stores on this adapter.");
        }
    } else if ((support.Support1 & D3D12_FORMAT_SUPPORT1_SHADER_LOAD) == 0) {
        throw std::invalid_argument(
            "Texture3D SRV format does not support shader Load operations on this adapter.");
    }
}

} // namespace

GuestBufferDescriptor decodeGuestBufferDescriptor(
    std::span<const std::byte> bytes) {
    if (bytes.size() != GuestDescriptorBytes) {
        throw std::invalid_argument("Guest descriptor must be exactly 32 bytes.");
    }
    if (readU32(bytes, 0) != GuestDescriptorMagic) {
        throw std::invalid_argument("Guest descriptor magic is invalid.");
    }
    if (readU16(bytes, 4) != 1) {
        throw std::invalid_argument("Guest descriptor version is unsupported.");
    }
    const auto kindValue = std::to_integer<std::uint8_t>(bytes[6]);
    const auto dimensionValue = std::to_integer<std::uint8_t>(bytes[7]);
    if (kindValue != static_cast<std::uint8_t>(GuestDescriptorKind::SrvBuffer) &&
        kindValue != static_cast<std::uint8_t>(GuestDescriptorKind::UavBuffer)) {
        throw std::invalid_argument("Guest descriptor kind is unsupported.");
    }
    if (dimensionValue != 1) {
        throw std::invalid_argument("Only buffer descriptors are supported by this translator.");
    }
    if (readU32(bytes, 28) != 0) {
        throw std::invalid_argument("Guest descriptor reserved/flags field must be zero.");
    }

    GuestBufferDescriptor result{};
    result.kind = static_cast<GuestDescriptorKind>(kindValue);
    result.format = static_cast<GuestBufferFormat>(readU32(bytes, 8));
    (void)toDxgiFormat(result.format); // Validate enum before it reaches D3D12.
    result.resourceId = readU32(bytes, 12);
    result.firstElement = readU32(bytes, 16);
    result.elementCount = readU32(bytes, 20);
    result.structureStride = readU32(bytes, 24);

    if (result.resourceId == 0 || result.elementCount == 0) {
        throw std::invalid_argument("Guest descriptor resource ID and element count must be non-zero.");
    }
    if (result.format == GuestBufferFormat::Structured) {
        if (result.structureStride == 0 || result.structureStride > 2048 ||
            (result.structureStride % 4) != 0) {
            throw std::invalid_argument("Structured buffer stride must be 4..2048 bytes and 4-byte aligned.");
        }
    } else if (result.structureStride != 0) {
        throw std::invalid_argument("Typed buffer descriptors must have a zero structure stride.");
    }
    return result;
}

GuestTexture2DDescriptor decodeGuestTexture2DDescriptor(
    std::span<const std::byte> bytes) {
    if (bytes.size() != GuestDescriptorBytes) {
        throw std::invalid_argument("Guest texture descriptor must be exactly 32 bytes.");
    }
    if (readU32(bytes, 0) != GuestDescriptorMagic) {
        throw std::invalid_argument("Guest texture descriptor magic is invalid.");
    }
    if (readU16(bytes, 4) != 1) {
        throw std::invalid_argument("Guest texture descriptor version is unsupported.");
    }
    const auto kindValue = std::to_integer<std::uint8_t>(bytes[6]);
    const auto dimensionValue = std::to_integer<std::uint8_t>(bytes[7]);
    if ((kindValue != static_cast<std::uint8_t>(GuestDescriptorKind::SrvTexture2D) &&
         kindValue != static_cast<std::uint8_t>(GuestDescriptorKind::UavTexture2D)) ||
        (dimensionValue != static_cast<std::uint8_t>(GuestTextureViewDimension::Texture2D) &&
         dimensionValue != static_cast<std::uint8_t>(GuestTextureViewDimension::Texture2DArray))) {
        throw std::invalid_argument(
            "Guest texture descriptor must be a supported Texture2D or Texture2DArray SRV/UAV.");
    }

    GuestTexture2DDescriptor result{};
    result.kind = static_cast<GuestDescriptorKind>(kindValue);
    result.dimension = static_cast<GuestTextureViewDimension>(dimensionValue);
    result.format = static_cast<DXGI_FORMAT>(readU32(bytes, 8));
    result.resourceId = readU32(bytes, 12);
    result.mostDetailedMip = readU32(bytes, 16);
    result.mipLevels = readU32(bytes, 20);
    if (result.dimension == GuestTextureViewDimension::Texture2D) {
        result.planeSlice = readU32(bytes, 24);
        result.firstArraySlice = 0;
        result.arraySize = 1;
        if (readU32(bytes, 28) != 0) {
            throw std::invalid_argument(
                "Guest Texture2D descriptor reserved field must be zero.");
        }
    } else {
        // Array view uses the final two words for FirstArraySlice and ArraySize.
        // Multi-plane Texture2DArray views remain intentionally unsupported.
        result.planeSlice = 0;
        result.firstArraySlice = readU32(bytes, 24);
        result.arraySize = readU32(bytes, 28);
        if (result.arraySize == 0) {
            throw std::invalid_argument(
                "Guest Texture2DArray descriptor array size must be non-zero.");
        }
    }
    if (result.firstArraySlice >
        std::numeric_limits<std::uint32_t>::max() - result.arraySize) {
        throw std::invalid_argument(
            "Guest Texture2DArray slice range overflows.");
    }

    if (result.resourceId == 0 || result.format == DXGI_FORMAT_UNKNOWN ||
        result.mipLevels == 0) {
        throw std::invalid_argument("Guest texture descriptor resource, format and mip count must be non-zero.");
    }
    if (result.planeSlice != 0) {
        throw std::invalid_argument("Guest texture descriptor currently supports plane slice zero only.");
    }
    if (result.dimension == GuestTextureViewDimension::Texture2D &&
        (result.firstArraySlice != 0 || result.arraySize != 1)) {
        throw std::invalid_argument(
            "Non-array Texture2D descriptors must select the implicit single slice.");
    }
    if (result.kind == GuestDescriptorKind::UavTexture2D && result.mipLevels != 1) {
        throw std::invalid_argument("A Texture2D UAV selects exactly one mip level.");
    }
    const std::uint64_t mipEnd =
        static_cast<std::uint64_t>(result.mostDetailedMip) + result.mipLevels;
    if (mipEnd > std::numeric_limits<std::uint32_t>::max()) {
        throw std::invalid_argument("Guest texture mip range overflows.");
    }
    return result;
}

GuestTexture3DDescriptor decodeGuestTexture3DDescriptor(
    std::span<const std::byte> bytes) {
    if (bytes.size() != GuestDescriptorBytes)
        throw std::invalid_argument("Guest Texture3D descriptor must be exactly 32 bytes.");
    if (readU32(bytes, 0) != GuestDescriptorMagic)
        throw std::invalid_argument("Guest Texture3D descriptor magic is invalid.");
    if (readU16(bytes, 4) != 1)
        throw std::invalid_argument("Guest Texture3D descriptor version is unsupported.");

    const auto kindValue = std::to_integer<std::uint8_t>(bytes[6]);
    if (kindValue != static_cast<std::uint8_t>(GuestDescriptorKind::SrvTexture3D) &&
        kindValue != static_cast<std::uint8_t>(GuestDescriptorKind::UavTexture3D))
        throw std::invalid_argument("Guest Texture3D descriptor kind must be an SRV or UAV.");
    if (std::to_integer<std::uint8_t>(bytes[7]) !=
        static_cast<std::uint8_t>(GuestTextureViewDimension::Texture3D))
        throw std::invalid_argument("Guest texture descriptor is not a Texture3D view.");

    GuestTexture3DDescriptor result{};
    result.kind = static_cast<GuestDescriptorKind>(kindValue);
    result.format = static_cast<DXGI_FORMAT>(readU32(bytes, 8));
    result.resourceId = readU32(bytes, 12);
    result.mostDetailedMip = readU32(bytes, 16);
    result.mipLevels = readU32(bytes, 20);
    if (result.kind == GuestDescriptorKind::SrvTexture3D) {
        if (readU32(bytes, 24) != 0 || readU32(bytes, 28) != 0)
            throw std::invalid_argument("Guest Texture3D SRV reserved W-slice fields must be zero.");
        result.firstWSlice = 0;
        result.wSize = 0;
    } else {
        result.firstWSlice = readU32(bytes, 24);
        result.wSize = readU32(bytes, 28);
        if (result.wSize == 0)
            throw std::invalid_argument("Guest Texture3D UAV W-slice count must be non-zero.");
        if (result.firstWSlice >
            std::numeric_limits<std::uint32_t>::max() - result.wSize)
            throw std::invalid_argument("Guest Texture3D UAV W-slice range overflows.");
        if (result.mipLevels != 1)
            throw std::invalid_argument("A Texture3D UAV selects exactly one mip level.");
    }
    if (result.resourceId == 0 || result.format == DXGI_FORMAT_UNKNOWN ||
        result.mipLevels == 0)
        throw std::invalid_argument("Guest Texture3D descriptor resource, format and mip count must be non-zero.");
    const std::uint64_t mipEnd =
        static_cast<std::uint64_t>(result.mostDetailedMip) + result.mipLevels;
    if (mipEnd > std::numeric_limits<std::uint32_t>::max())
        throw std::invalid_argument("Guest Texture3D mip range overflows.");
    return result;
}

void GuestDescriptorTable::registerBuffer(
    std::uint32_t resourceId, ID3D12Resource* resource) {
    if (resourceId == 0 || !resource) {
        throw std::invalid_argument("Guest resource registration requires a non-zero ID and resource.");
    }
    const auto desc = resource->GetDesc();
    if (desc.Dimension != D3D12_RESOURCE_DIMENSION_BUFFER || desc.Width == 0) {
        throw std::invalid_argument("Guest buffer registration requires a non-empty D3D12 buffer.");
    }
    ResourceEntry entry{};
    entry.resource = resource;
    entry.byteWidth = desc.Width;
    entry.flags = desc.Flags;
    entry.desc = desc;

    std::lock_guard<std::mutex> lock(mutex_);
    if (!resources_.emplace(resourceId, std::move(entry)).second) {
        throw std::invalid_argument("Guest resource ID is already registered.");
    }
}

void GuestDescriptorTable::registerTexture2D(
    std::uint32_t resourceId, ID3D12Resource* resource) {
    if (resourceId == 0 || !resource) {
        throw std::invalid_argument("Guest texture registration requires a non-zero ID and resource.");
    }
    const auto desc = resource->GetDesc();
    if (desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D ||
        desc.DepthOrArraySize == 0 || desc.SampleDesc.Count != 1 ||
        desc.MipLevels == 0 || desc.Format == DXGI_FORMAT_UNKNOWN) {
        throw std::invalid_argument(
            "Guest texture registry requires a non-MSAA typed 2D texture or 2D array.");
    }

    ResourceEntry entry{};
    entry.resource = resource;
    entry.flags = desc.Flags;
    entry.desc = desc;

    std::lock_guard<std::mutex> lock(mutex_);
    if (!resources_.emplace(resourceId, std::move(entry)).second) {
        throw std::invalid_argument("Guest resource ID is already registered.");
    }
}

void GuestDescriptorTable::registerTexture3D(
    std::uint32_t resourceId, ID3D12Resource* resource) {
    if (resourceId == 0 || !resource)
        throw std::invalid_argument("Guest Texture3D registration requires a non-zero ID and resource.");
    const auto desc = resource->GetDesc();
    if (desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE3D ||
        desc.DepthOrArraySize == 0 || desc.SampleDesc.Count != 1 ||
        desc.MipLevels == 0 || desc.Format == DXGI_FORMAT_UNKNOWN) {
        throw std::invalid_argument(
            "Guest texture registry requires a typed, non-MSAA Texture3D resource.");
    }

    ResourceEntry entry{};
    entry.resource = resource;
    entry.flags = desc.Flags;
    entry.desc = desc;

    std::lock_guard<std::mutex> lock(mutex_);
    if (!resources_.emplace(resourceId, std::move(entry)).second)
        throw std::invalid_argument("Guest resource ID is already registered.");
}

bool GuestDescriptorTable::unregisterResource(std::uint32_t resourceId) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return resources_.erase(resourceId) != 0;
}

DescriptorAllocation GuestDescriptorTable::createBufferView(
    std::span<const std::byte> wireDescriptor,
    DescriptorHeapArena& destinationHeap) const {
    const auto guest = decodeGuestBufferDescriptor(wireDescriptor);
    ResourceEntry entry{};
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = resources_.find(guest.resourceId);
        if (it == resources_.end()) {
            throw std::invalid_argument("Guest descriptor references an unregistered resource ID.");
        }
        entry = it->second;
    }

    if (entry.desc.Dimension != D3D12_RESOURCE_DIMENSION_BUFFER) {
        throw std::invalid_argument("Guest buffer descriptor references a non-buffer resource.");
    }
    const std::uint64_t elementBytes = guest.format == GuestBufferFormat::Structured
        ? guest.structureStride : typedElementBytes(guest.format);
    const std::uint64_t first = guest.firstElement;
    const std::uint64_t count = guest.elementCount;
    if (count > (std::numeric_limits<std::uint64_t>::max() / elementBytes) ||
        first > (std::numeric_limits<std::uint64_t>::max() / elementBytes)) {
        throw std::invalid_argument("Guest descriptor element range overflows.");
    }
    const std::uint64_t byteOffset = first * elementBytes;
    const std::uint64_t byteCount = count * elementBytes;
    if (byteOffset > entry.byteWidth || byteCount > entry.byteWidth - byteOffset) {
        throw std::invalid_argument("Guest descriptor view exceeds its registered buffer.");
    }
    if (guest.kind == GuestDescriptorKind::SrvBuffer &&
        (entry.flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE) != 0) {
        throw std::invalid_argument(
            "Guest SRV references a buffer created with DENY_SHADER_RESOURCE.");
    }
    if (guest.kind == GuestDescriptorKind::UavBuffer &&
        (entry.flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS) == 0) {
        throw std::invalid_argument(
            "Guest UAV references a buffer not created with ALLOW_UNORDERED_ACCESS.");
    }
    if (destinationHeap.heap() == nullptr ||
        destinationHeap.heap()->GetDesc().Type != D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV) {
        throw std::invalid_argument("Buffer views require an initialized CBV/SRV/UAV descriptor heap.");
    }

    auto allocation = destinationHeap.allocate();
    const DXGI_FORMAT format = toDxgiFormat(guest.format);
    if (guest.kind == GuestDescriptorKind::SrvBuffer) {
        D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv.Format = format;
        srv.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
        srv.Buffer.FirstElement = guest.firstElement;
        srv.Buffer.NumElements = guest.elementCount;
        srv.Buffer.StructureByteStride = guest.structureStride;
        srv.Buffer.Flags = D3D12_BUFFER_SRV_FLAG_NONE;
        destinationHeap.writeShaderResourceView(allocation, entry.resource.Get(), &srv);
    } else {
        if ((entry.flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS) == 0) {
            throw std::invalid_argument("Guest UAV references a buffer not created with ALLOW_UNORDERED_ACCESS.");
        }
        D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};
        uav.Format = format;
        uav.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
        uav.Buffer.FirstElement = guest.firstElement;
        uav.Buffer.NumElements = guest.elementCount;
        uav.Buffer.StructureByteStride = guest.structureStride;
        uav.Buffer.CounterOffsetInBytes = 0;
        uav.Buffer.Flags = D3D12_BUFFER_UAV_FLAG_NONE;
        destinationHeap.writeUnorderedAccessView(allocation, entry.resource.Get(), &uav);
    }
    return allocation;
}



std::vector<DescriptorAllocation> GuestDescriptorTable::createBufferViewTable(
    std::span<const std::array<std::byte, GuestDescriptorBytes>> wireDescriptors,
    DescriptorHeapArena& destinationHeap) const {
    if (wireDescriptors.empty() || wireDescriptors.size() > 64) {
        throw std::invalid_argument(
            "Buffer view table must contain between 1 and 64 descriptors.");
    }
    if (destinationHeap.heap() == nullptr ||
        destinationHeap.heap()->GetDesc().Type !=
            D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV ||
        destinationHeap.heap()->GetDesc().Flags !=
            D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE) {
        throw std::invalid_argument(
            "Buffer view tables require a shader-visible CBV/SRV/UAV heap.");
    }

    std::vector<GuestBufferDescriptor> guests;
    std::vector<ResourceEntry> entries;
    guests.reserve(wireDescriptors.size());
    entries.reserve(wireDescriptors.size());

    // Validate every descriptor before reserving any heap slots.
    for (const auto& wire : wireDescriptors) {
        const auto guest = decodeGuestBufferDescriptor(wire);
        ResourceEntry entry{};
        {
            std::lock_guard<std::mutex> lock(mutex_);
            const auto it = resources_.find(guest.resourceId);
            if (it == resources_.end()) {
                throw std::invalid_argument(
                    "Buffer view table references an unregistered resource ID.");
            }
            entry = it->second;
        }
        if (entry.desc.Dimension != D3D12_RESOURCE_DIMENSION_BUFFER) {
            throw std::invalid_argument(
                "Buffer view table entry references a non-buffer resource.");
        }
        const std::uint64_t elementBytes =
            guest.format == GuestBufferFormat::Structured
                ? guest.structureStride : typedElementBytes(guest.format);
        const std::uint64_t first = guest.firstElement;
        const std::uint64_t count = guest.elementCount;
        if (first > std::numeric_limits<std::uint64_t>::max() / elementBytes ||
            count > std::numeric_limits<std::uint64_t>::max() / elementBytes) {
            throw std::invalid_argument(
                "Buffer view table element range overflows.");
        }
        const std::uint64_t byteOffset = first * elementBytes;
        const std::uint64_t byteCount = count * elementBytes;
        if (byteOffset > entry.byteWidth ||
            byteCount > entry.byteWidth - byteOffset) {
            throw std::out_of_range(
                "Buffer view table entry exceeds its registered resource.");
        }
        if (guest.kind == GuestDescriptorKind::SrvBuffer &&
            (entry.flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE) != 0) {
            throw std::invalid_argument(
                "Buffer view table SRV resource has DENY_SHADER_RESOURCE.");
        }
        if (guest.kind == GuestDescriptorKind::UavBuffer &&
            (entry.flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS) == 0) {
            throw std::invalid_argument(
                "Buffer view table UAV resource lacks ALLOW_UNORDERED_ACCESS.");
        }
        guests.push_back(guest);
        entries.push_back(std::move(entry));
    }

    auto allocations = destinationHeap.allocateContiguous(
        static_cast<std::uint32_t>(guests.size()));
    for (std::size_t i = 0; i < guests.size(); ++i) {
        const auto& guest = guests[i];
        if (guest.kind == GuestDescriptorKind::SrvBuffer) {
            D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
            srv.Shader4ComponentMapping =
                D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            srv.Format = toDxgiFormat(guest.format);
            srv.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
            srv.Buffer.FirstElement = guest.firstElement;
            srv.Buffer.NumElements = guest.elementCount;
            srv.Buffer.StructureByteStride = guest.structureStride;
            srv.Buffer.Flags = D3D12_BUFFER_SRV_FLAG_NONE;
            destinationHeap.writeShaderResourceView(
                allocations[i], entries[i].resource.Get(), &srv);
        } else {
            D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};
            uav.Format = toDxgiFormat(guest.format);
            uav.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
            uav.Buffer.FirstElement = guest.firstElement;
            uav.Buffer.NumElements = guest.elementCount;
            uav.Buffer.StructureByteStride = guest.structureStride;
            uav.Buffer.CounterOffsetInBytes = 0;
            uav.Buffer.Flags = D3D12_BUFFER_UAV_FLAG_NONE;
            destinationHeap.writeUnorderedAccessView(
                allocations[i], entries[i].resource.Get(), &uav);
        }
    }
    return allocations;
}

DescriptorAllocation GuestDescriptorTable::createBufferViewFromGuestAddress(
    std::span<const std::byte> wireDescriptor,
    DescriptorHeapArena& destinationHeap,
    GpuVirtualAddressSpace& addressSpace,
    std::uint64_t guestAddress) const {
    const auto guest = decodeGuestBufferDescriptor(wireDescriptor);
    ResourceEntry entry{};
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = resources_.find(guest.resourceId);
        if (it == resources_.end()) {
            throw std::invalid_argument(
                "Guest VA buffer descriptor references an unregistered resource ID.");
        }
        entry = it->second;
    }
    if (entry.desc.Dimension != D3D12_RESOURCE_DIMENSION_BUFFER) {
        throw std::invalid_argument(
            "Guest VA buffer descriptor references a non-buffer resource.");
    }
    const std::uint64_t elementBytes =
        guest.format == GuestBufferFormat::Structured
            ? guest.structureStride : typedElementBytes(guest.format);
    if (guest.firstElement >
            std::numeric_limits<std::uint64_t>::max() / elementBytes ||
        guest.elementCount >
            std::numeric_limits<std::uint64_t>::max() / elementBytes) {
        throw std::invalid_argument("Guest VA descriptor element range overflows.");
    }
    const std::uint64_t relativeOffset =
        static_cast<std::uint64_t>(guest.firstElement) * elementBytes;
    const std::uint64_t byteCount =
        static_cast<std::uint64_t>(guest.elementCount) * elementBytes;
    if (relativeOffset > std::numeric_limits<std::uint64_t>::max() - byteCount) {
        throw std::invalid_argument("Guest VA descriptor byte range overflows.");
    }
    const auto translation = addressSpace.resolve(
        guestAddress, relativeOffset + byteCount);
    if (translation.resource.Get() != entry.resource.Get()) {
        throw std::invalid_argument(
            "Guest VA mapping does not resolve to the descriptor's registered resource.");
    }
    if ((translation.resourceOffset % elementBytes) != 0) {
        throw std::invalid_argument(
            "Guest VA resource offset is not aligned to the buffer element size.");
    }
    const std::uint64_t firstElement =
        translation.resourceOffset / elementBytes + guest.firstElement;
    if (firstElement > std::numeric_limits<std::uint32_t>::max()) {
        throw std::out_of_range("Translated D3D12 buffer FirstElement exceeds 32-bit range.");
    }
    if (guest.kind == GuestDescriptorKind::UavBuffer &&
        (entry.flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS) == 0) {
        throw std::invalid_argument(
            "Guest VA UAV references a buffer without ALLOW_UNORDERED_ACCESS.");
    }
    if (destinationHeap.heap() == nullptr ||
        destinationHeap.heap()->GetDesc().Type !=
            D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV) {
        throw std::invalid_argument(
            "Guest VA buffer views require a CBV/SRV/UAV descriptor heap.");
    }

    auto allocation = destinationHeap.allocate();
    if (guest.kind == GuestDescriptorKind::SrvBuffer) {
        D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv.Format = toDxgiFormat(guest.format);
        srv.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
        srv.Buffer.FirstElement = firstElement;
        srv.Buffer.NumElements = guest.elementCount;
        srv.Buffer.StructureByteStride = guest.structureStride;
        srv.Buffer.Flags = D3D12_BUFFER_SRV_FLAG_NONE;
        destinationHeap.writeShaderResourceView(
            allocation, entry.resource.Get(), &srv);
    } else {
        D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};
        uav.Format = toDxgiFormat(guest.format);
        uav.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
        uav.Buffer.FirstElement = firstElement;
        uav.Buffer.NumElements = guest.elementCount;
        uav.Buffer.StructureByteStride = guest.structureStride;
        uav.Buffer.CounterOffsetInBytes = 0;
        uav.Buffer.Flags = D3D12_BUFFER_UAV_FLAG_NONE;
        destinationHeap.writeUnorderedAccessView(
            allocation, entry.resource.Get(), &uav);
    }
    return allocation;
}

DescriptorAllocation GuestDescriptorTable::createTexture2DSrv(
    std::span<const std::byte> wireDescriptor,
    DescriptorHeapArena& destinationHeap) const {
    const auto guest = decodeGuestTexture2DDescriptor(wireDescriptor);
    if (guest.kind != GuestDescriptorKind::SrvTexture2D) {
        throw std::invalid_argument("Texture SRV creation received a non-SRV descriptor.");
    }
    ResourceEntry entry{};
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = resources_.find(guest.resourceId);
        if (it == resources_.end()) {
            throw std::invalid_argument("Guest texture SRV references an unregistered resource ID.");
        }
        entry = it->second;
    }

    if (entry.desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D ||
        entry.desc.SampleDesc.Count != 1) {
        throw std::invalid_argument("Guest texture SRV references a resource that is not a supported non-MSAA 2D texture.");
    }
    if (guest.dimension == GuestTextureViewDimension::Texture2D) {
        if (entry.desc.DepthOrArraySize != 1) {
            throw std::invalid_argument(
                "A Texture2D view cannot target a multi-slice Texture2DArray resource.");
        }
    } else if (guest.firstArraySlice >= entry.desc.DepthOrArraySize ||
               guest.arraySize > entry.desc.DepthOrArraySize - guest.firstArraySlice) {
        throw std::out_of_range(
            "Guest Texture2DArray SRV slice range exceeds the registered texture.");
    }
    if ((entry.flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE) != 0) {
        throw std::invalid_argument("Guest texture SRV references a resource created with DENY_SHADER_RESOURCE.");
    }
    if (guest.format != entry.desc.Format) {
        throw std::invalid_argument("Guest texture SRV format does not match the registered resource format.");
    }
    if (guest.mostDetailedMip >= entry.desc.MipLevels ||
        guest.mipLevels > entry.desc.MipLevels - guest.mostDetailedMip) {
        throw std::out_of_range("Guest texture SRV mip range exceeds the registered texture.");
    }
    validateTexture2DFormatSupport(entry.resource.Get(), guest.format, false);
    if (destinationHeap.heap() == nullptr ||
        destinationHeap.heap()->GetDesc().Type != D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV) {
        throw std::invalid_argument("Texture SRV requires an initialized CBV/SRV/UAV descriptor heap.");
    }

    auto allocation = destinationHeap.allocate();
    D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
    srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv.Format = guest.format;
    if (guest.dimension == GuestTextureViewDimension::Texture2D) {
        srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        srv.Texture2D.MostDetailedMip = guest.mostDetailedMip;
        srv.Texture2D.MipLevels = guest.mipLevels;
        srv.Texture2D.PlaneSlice = guest.planeSlice;
        srv.Texture2D.ResourceMinLODClamp = 0.0f;
    } else {
        srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
        srv.Texture2DArray.MostDetailedMip = guest.mostDetailedMip;
        srv.Texture2DArray.MipLevels = guest.mipLevels;
        srv.Texture2DArray.FirstArraySlice = guest.firstArraySlice;
        srv.Texture2DArray.ArraySize = guest.arraySize;
        srv.Texture2DArray.PlaneSlice = guest.planeSlice;
        srv.Texture2DArray.ResourceMinLODClamp = 0.0f;
    }
    destinationHeap.writeShaderResourceView(allocation, entry.resource.Get(), &srv);
    return allocation;
}

DescriptorAllocation GuestDescriptorTable::createTexture2DUav(
    std::span<const std::byte> wireDescriptor,
    DescriptorHeapArena& destinationHeap) const {
    const auto guest = decodeGuestTexture2DDescriptor(wireDescriptor);
    if (guest.kind != GuestDescriptorKind::UavTexture2D) {
        throw std::invalid_argument("Texture UAV creation received a non-UAV descriptor.");
    }
    ResourceEntry entry{};
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = resources_.find(guest.resourceId);
        if (it == resources_.end()) {
            throw std::invalid_argument("Guest texture UAV references an unregistered resource ID.");
        }
        entry = it->second;
    }

    if (entry.desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D ||
        entry.desc.SampleDesc.Count != 1) {
        throw std::invalid_argument("Guest texture UAV references a resource that is not a supported non-MSAA 2D texture.");
    }
    if (guest.dimension == GuestTextureViewDimension::Texture2D) {
        if (entry.desc.DepthOrArraySize != 1) {
            throw std::invalid_argument(
                "A Texture2D UAV view cannot target a multi-slice Texture2DArray resource.");
        }
    } else if (guest.firstArraySlice >= entry.desc.DepthOrArraySize ||
               guest.arraySize > entry.desc.DepthOrArraySize - guest.firstArraySlice) {
        throw std::out_of_range(
            "Guest Texture2DArray UAV slice range exceeds the registered texture.");
    }
    if ((entry.flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS) == 0) {
        throw std::invalid_argument("Guest texture UAV references a resource not created with ALLOW_UNORDERED_ACCESS.");
    }
    if (guest.format != entry.desc.Format) {
        throw std::invalid_argument("Guest texture UAV format does not match the registered resource format.");
    }
    if (guest.mostDetailedMip >= entry.desc.MipLevels) {
        throw std::out_of_range("Guest texture UAV mip slice exceeds the registered texture.");
    }
    if (destinationHeap.heap() == nullptr ||
        destinationHeap.heap()->GetDesc().Type != D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV) {
        throw std::invalid_argument("Texture UAV requires an initialized CBV/SRV/UAV descriptor heap.");
    }

    validateTexture2DFormatSupport(entry.resource.Get(), guest.format, true);

    auto allocation = destinationHeap.allocate();
    D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};
    uav.Format = guest.format;
    if (guest.dimension == GuestTextureViewDimension::Texture2D) {
        uav.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
        uav.Texture2D.MipSlice = guest.mostDetailedMip;
        uav.Texture2D.PlaneSlice = guest.planeSlice;
    } else {
        uav.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2DARRAY;
        uav.Texture2DArray.MipSlice = guest.mostDetailedMip;
        uav.Texture2DArray.FirstArraySlice = guest.firstArraySlice;
        uav.Texture2DArray.ArraySize = guest.arraySize;
        uav.Texture2DArray.PlaneSlice = guest.planeSlice;
    }
    destinationHeap.writeUnorderedAccessView(allocation, entry.resource.Get(), &uav);
    return allocation;
}


std::vector<DescriptorAllocation> GuestDescriptorTable::createTexture2DUavTable(
    std::span<const std::array<std::byte, GuestDescriptorBytes>> wireDescriptors,
    DescriptorHeapArena& destinationHeap) const {
    if (wireDescriptors.empty() || wireDescriptors.size() > 64) {
        throw std::invalid_argument(
            "Texture2D UAV table must contain between 1 and 64 descriptors.");
    }
    if (destinationHeap.heap() == nullptr ||
        destinationHeap.heap()->GetDesc().Type !=
            D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV ||
        destinationHeap.heap()->GetDesc().Flags !=
            D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE) {
        throw std::invalid_argument(
            "Texture2D UAV tables require a shader-visible CBV/SRV/UAV heap.");
    }

    std::vector<GuestTexture2DDescriptor> guestDescriptors;
    std::vector<ResourceEntry> entries;
    guestDescriptors.reserve(wireDescriptors.size());
    entries.reserve(wireDescriptors.size());

    // Validate every guest descriptor and backing resource before reserving heap slots.
    for (const auto& wire : wireDescriptors) {
        const auto guest = decodeGuestTexture2DDescriptor(wire);
        if (guest.kind != GuestDescriptorKind::UavTexture2D) {
            throw std::invalid_argument(
                "Texture2D UAV table contains a non-UAV descriptor.");
        }

        ResourceEntry entry{};
        {
            std::lock_guard<std::mutex> lock(mutex_);
            const auto it = resources_.find(guest.resourceId);
            if (it == resources_.end()) {
                throw std::invalid_argument(
                    "Texture2D UAV table references an unregistered resource ID.");
            }
            entry = it->second;
        }

        if (entry.desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D ||
            entry.desc.SampleDesc.Count != 1) {
            throw std::invalid_argument(
                "Texture2D UAV table references an unsupported non-MSAA texture resource.");
        }
        if (guest.dimension == GuestTextureViewDimension::Texture2D) {
            if (entry.desc.DepthOrArraySize != 1) {
                throw std::invalid_argument(
                    "Texture2D UAV table view cannot target an array resource.");
            }
        } else if (guest.firstArraySlice >= entry.desc.DepthOrArraySize ||
                   guest.arraySize > entry.desc.DepthOrArraySize - guest.firstArraySlice) {
            throw std::out_of_range(
                "Texture2DArray UAV table slice range exceeds its resource.");
        }
        if ((entry.flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS) == 0) {
            throw std::invalid_argument(
                "Texture2D UAV table resource lacks ALLOW_UNORDERED_ACCESS.");
        }
        if (guest.format != entry.desc.Format) {
            throw std::invalid_argument(
                "Texture2D UAV table format does not match its resource.");
        }
        if (guest.mostDetailedMip >= entry.desc.MipLevels) {
            throw std::out_of_range(
                "Texture2D UAV table mip slice exceeds its resource.");
        }

        Microsoft::WRL::ComPtr<ID3D12Device> device;
        const HRESULT deviceResult =
            entry.resource->GetDevice(IID_PPV_ARGS(&device));
        if (FAILED(deviceResult) || !device) {
            throw std::runtime_error(
                "Could not retrieve the D3D12 device for UAV table validation.");
        }
        D3D12_FEATURE_DATA_FORMAT_SUPPORT formatSupport{};
        formatSupport.Format = guest.format;
        const HRESULT supportResult = device->CheckFeatureSupport(
            D3D12_FEATURE_FORMAT_SUPPORT, &formatSupport,
            sizeof(formatSupport));
        if (FAILED(supportResult) ||
            (formatSupport.Support1 & D3D12_FORMAT_SUPPORT1_TEXTURE2D) == 0 ||
            (formatSupport.Support1 &
                D3D12_FORMAT_SUPPORT1_TYPED_UNORDERED_ACCESS_VIEW) == 0 ||
            (formatSupport.Support2 &
                D3D12_FORMAT_SUPPORT2_UAV_TYPED_STORE) == 0) {
            throw std::invalid_argument(
                "Texture2D UAV table format does not support typed stores on this adapter.");
        }

        guestDescriptors.push_back(guest);
        entries.push_back(std::move(entry));
    }

    auto allocations = destinationHeap.allocateContiguous(
        static_cast<std::uint32_t>(guestDescriptors.size()));
    for (std::size_t i = 0; i < guestDescriptors.size(); ++i) {
        D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};
        uav.Format = guestDescriptors[i].format;
        if (guestDescriptors[i].dimension == GuestTextureViewDimension::Texture2D) {
            uav.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
            uav.Texture2D.MipSlice = guestDescriptors[i].mostDetailedMip;
            uav.Texture2D.PlaneSlice = guestDescriptors[i].planeSlice;
        } else {
            uav.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2DARRAY;
            uav.Texture2DArray.MipSlice = guestDescriptors[i].mostDetailedMip;
            uav.Texture2DArray.FirstArraySlice = guestDescriptors[i].firstArraySlice;
            uav.Texture2DArray.ArraySize = guestDescriptors[i].arraySize;
            uav.Texture2DArray.PlaneSlice = guestDescriptors[i].planeSlice;
        }
        destinationHeap.writeUnorderedAccessView(
            allocations[i], entries[i].resource.Get(), &uav);
    }
    return allocations;
}


std::vector<DescriptorAllocation> GuestDescriptorTable::createTexture2DViewTable(
    std::span<const std::array<std::byte, GuestDescriptorBytes>> wireDescriptors,
    DescriptorHeapArena& destinationHeap) const {
    if (wireDescriptors.empty() || wireDescriptors.size() > 64) {
        throw std::invalid_argument(
            "Texture2D view table must contain between 1 and 64 descriptors.");
    }
    if (destinationHeap.heap() == nullptr ||
        destinationHeap.heap()->GetDesc().Type !=
            D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV ||
        destinationHeap.heap()->GetDesc().Flags !=
            D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE) {
        throw std::invalid_argument(
            "Texture2D view tables require a shader-visible CBV/SRV/UAV heap.");
    }

    std::vector<GuestTexture2DDescriptor> guestDescriptors;
    std::vector<ResourceEntry> entries;
    guestDescriptors.reserve(wireDescriptors.size());
    entries.reserve(wireDescriptors.size());

    // Validate the complete batch before reserving any descriptor slots.
    for (const auto& wire : wireDescriptors) {
        const auto guest = decodeGuestTexture2DDescriptor(wire);
        ResourceEntry entry{};
        {
            std::lock_guard<std::mutex> lock(mutex_);
            const auto it = resources_.find(guest.resourceId);
            if (it == resources_.end()) {
                throw std::invalid_argument(
                    "Texture2D view table references an unregistered resource ID.");
            }
            entry = it->second;
        }

        if (entry.desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D ||
            entry.desc.SampleDesc.Count != 1) {
            throw std::invalid_argument(
                "Texture2D view table references an unsupported non-MSAA texture resource.");
        }
        if (guest.dimension == GuestTextureViewDimension::Texture2D) {
            if (entry.desc.DepthOrArraySize != 1) {
                throw std::invalid_argument(
                    "Texture2D view table entry cannot target an array resource.");
            }
        } else if (guest.firstArraySlice >= entry.desc.DepthOrArraySize ||
                   guest.arraySize > entry.desc.DepthOrArraySize - guest.firstArraySlice) {
            throw std::out_of_range(
                "Texture2DArray view table slice range exceeds its resource.");
        }
        if (guest.format != entry.desc.Format) {
            throw std::invalid_argument(
                "Texture2D view table format does not match its resource.");
        }
        if (guest.kind == GuestDescriptorKind::SrvTexture2D) {
            if ((entry.flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE) != 0) {
                throw std::invalid_argument(
                    "Texture2D SRV table entry references DENY_SHADER_RESOURCE texture.");
            }
            validateTexture2DFormatSupport(entry.resource.Get(), guest.format, false);
            if (guest.mostDetailedMip >= entry.desc.MipLevels ||
                guest.mipLevels > entry.desc.MipLevels - guest.mostDetailedMip) {
                throw std::out_of_range(
                    "Texture2D SRV table mip range exceeds its resource.");
            }
        } else if (guest.kind == GuestDescriptorKind::UavTexture2D) {
            if ((entry.flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS) == 0) {
                throw std::invalid_argument(
                    "Texture2D UAV table entry lacks ALLOW_UNORDERED_ACCESS.");
            }
            if (guest.mostDetailedMip >= entry.desc.MipLevels) {
                throw std::out_of_range(
                    "Texture2D UAV table mip slice exceeds its resource.");
            }

            validateTexture2DFormatSupport(entry.resource.Get(), guest.format, true);
        } else {
            throw std::invalid_argument(
                "Texture2D view table contains an unsupported descriptor kind.");
        }

        guestDescriptors.push_back(guest);
        entries.push_back(std::move(entry));
    }

    auto allocations = destinationHeap.allocateContiguous(
        static_cast<std::uint32_t>(guestDescriptors.size()));
    for (std::size_t i = 0; i < guestDescriptors.size(); ++i) {
        const auto& guest = guestDescriptors[i];
        if (guest.kind == GuestDescriptorKind::SrvTexture2D) {
            D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
            srv.Shader4ComponentMapping =
                D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            srv.Format = guest.format;
            if (guest.dimension == GuestTextureViewDimension::Texture2D) {
                srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
                srv.Texture2D.MostDetailedMip = guest.mostDetailedMip;
                srv.Texture2D.MipLevels = guest.mipLevels;
                srv.Texture2D.PlaneSlice = guest.planeSlice;
                srv.Texture2D.ResourceMinLODClamp = 0.0f;
            } else {
                srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
                srv.Texture2DArray.MostDetailedMip = guest.mostDetailedMip;
                srv.Texture2DArray.MipLevels = guest.mipLevels;
                srv.Texture2DArray.FirstArraySlice = guest.firstArraySlice;
                srv.Texture2DArray.ArraySize = guest.arraySize;
                srv.Texture2DArray.PlaneSlice = guest.planeSlice;
                srv.Texture2DArray.ResourceMinLODClamp = 0.0f;
            }
            destinationHeap.writeShaderResourceView(
                allocations[i], entries[i].resource.Get(), &srv);
        } else {
            D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};
            uav.Format = guest.format;
            if (guest.dimension == GuestTextureViewDimension::Texture2D) {
                uav.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
                uav.Texture2D.MipSlice = guest.mostDetailedMip;
                uav.Texture2D.PlaneSlice = guest.planeSlice;
            } else {
                uav.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2DARRAY;
                uav.Texture2DArray.MipSlice = guest.mostDetailedMip;
                uav.Texture2DArray.FirstArraySlice = guest.firstArraySlice;
                uav.Texture2DArray.ArraySize = guest.arraySize;
                uav.Texture2DArray.PlaneSlice = guest.planeSlice;
            }
            destinationHeap.writeUnorderedAccessView(
                allocations[i], entries[i].resource.Get(), &uav);
        }
    }
    return allocations;
}

DescriptorAllocation GuestDescriptorTable::createTexture3DSrv(
    std::span<const std::byte> wireDescriptor,
    DescriptorHeapArena& destinationHeap) const {
    const auto guest = decodeGuestTexture3DDescriptor(wireDescriptor);
    if (guest.kind != GuestDescriptorKind::SrvTexture3D)
        throw std::invalid_argument("Texture3D SRV creation received a non-SRV descriptor.");

    ResourceEntry entry{};
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = resources_.find(guest.resourceId);
        if (it == resources_.end())
            throw std::invalid_argument("Guest Texture3D SRV references an unregistered resource ID.");
        entry = it->second;
    }

    if (entry.desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE3D)
        throw std::invalid_argument("Guest Texture3D SRV references a non-Texture3D resource.");
    if ((entry.flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE) != 0)
        throw std::invalid_argument("Guest Texture3D SRV references DENY_SHADER_RESOURCE resource.");
    if (guest.format != entry.desc.Format)
        throw std::invalid_argument("Guest Texture3D SRV format does not match the registered resource.");
    if (guest.mostDetailedMip >= entry.desc.MipLevels ||
        guest.mipLevels > entry.desc.MipLevels - guest.mostDetailedMip)
        throw std::out_of_range("Guest Texture3D SRV mip range exceeds the registered texture.");
    validateTexture3DFormatSupport(entry.resource.Get(), guest.format, false);

    if (destinationHeap.heap() == nullptr ||
        destinationHeap.heap()->GetDesc().Type != D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV)
        throw std::invalid_argument("Texture3D SRV requires a CBV/SRV/UAV descriptor heap.");

    auto allocation = destinationHeap.allocate();
    D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
    srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srv.Format = guest.format;
    srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D;
    srv.Texture3D.MostDetailedMip = guest.mostDetailedMip;
    srv.Texture3D.MipLevels = guest.mipLevels;
    srv.Texture3D.ResourceMinLODClamp = 0.0f;
    destinationHeap.writeShaderResourceView(allocation, entry.resource.Get(), &srv);
    return allocation;
}

DescriptorAllocation GuestDescriptorTable::createTexture3DUav(
    std::span<const std::byte> wireDescriptor,
    DescriptorHeapArena& destinationHeap) const {
    const auto guest = decodeGuestTexture3DDescriptor(wireDescriptor);
    if (guest.kind != GuestDescriptorKind::UavTexture3D)
        throw std::invalid_argument("Texture3D UAV creation received a non-UAV descriptor.");

    ResourceEntry entry{};
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = resources_.find(guest.resourceId);
        if (it == resources_.end())
            throw std::invalid_argument("Guest Texture3D UAV references an unregistered resource ID.");
        entry = it->second;
    }

    if (entry.desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE3D)
        throw std::invalid_argument("Guest Texture3D UAV references a non-Texture3D resource.");
    if ((entry.flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS) == 0)
        throw std::invalid_argument("Guest Texture3D UAV resource lacks ALLOW_UNORDERED_ACCESS.");
    if (guest.format != entry.desc.Format)
        throw std::invalid_argument("Guest Texture3D UAV format does not match the registered resource.");
    if (guest.mostDetailedMip >= entry.desc.MipLevels)
        throw std::out_of_range("Guest Texture3D UAV mip slice exceeds the registered texture.");
    const UINT mipDepth = std::max<UINT>(
        1u, static_cast<UINT>(entry.desc.DepthOrArraySize) >>
            std::min<UINT>(guest.mostDetailedMip, 31u));
    if (guest.firstWSlice >= mipDepth || guest.wSize > mipDepth - guest.firstWSlice)
        throw std::out_of_range("Guest Texture3D UAV W-slice range exceeds the selected mip depth.");
    validateTexture3DFormatSupport(entry.resource.Get(), guest.format, true);

    if (destinationHeap.heap() == nullptr ||
        destinationHeap.heap()->GetDesc().Type != D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV)
        throw std::invalid_argument("Texture3D UAV requires a CBV/SRV/UAV descriptor heap.");

    auto allocation = destinationHeap.allocate();
    D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};
    uav.Format = guest.format;
    uav.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE3D;
    uav.Texture3D.MipSlice = guest.mostDetailedMip;
    uav.Texture3D.FirstWSlice = guest.firstWSlice;
    uav.Texture3D.WSize = guest.wSize;
    destinationHeap.writeUnorderedAccessView(allocation, entry.resource.Get(), &uav);
    return allocation;
}

std::vector<DescriptorAllocation> GuestDescriptorTable::createTexture3DViewTable(
    std::span<const std::array<std::byte, GuestDescriptorBytes>> wireDescriptors,
    DescriptorHeapArena& destinationHeap) const {
    if (wireDescriptors.empty() || wireDescriptors.size() > 64)
        throw std::invalid_argument(
            "Texture3D view table must contain between 1 and 64 descriptors.");
    if (destinationHeap.heap() == nullptr ||
        destinationHeap.heap()->GetDesc().Type !=
            D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV ||
        destinationHeap.heap()->GetDesc().Flags !=
            D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE)
        throw std::invalid_argument(
            "Texture3D view tables require a shader-visible CBV/SRV/UAV heap.");

    std::vector<GuestTexture3DDescriptor> guests;
    std::vector<ResourceEntry> entries;
    guests.reserve(wireDescriptors.size());
    entries.reserve(wireDescriptors.size());

    // Validate the whole batch before allocating any descriptor slots.
    for (const auto& wire : wireDescriptors) {
        const auto guest = decodeGuestTexture3DDescriptor(wire);
        ResourceEntry entry{};
        {
            std::lock_guard<std::mutex> lock(mutex_);
            const auto it = resources_.find(guest.resourceId);
            if (it == resources_.end())
                throw std::invalid_argument(
                    "Texture3D view table references an unregistered resource ID.");
            entry = it->second;
        }

        if (entry.desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE3D)
            throw std::invalid_argument(
                "Texture3D view table entry references a non-Texture3D resource.");
        if (guest.format != entry.desc.Format)
            throw std::invalid_argument(
                "Texture3D view table format does not match its resource.");
        if (guest.mostDetailedMip >= entry.desc.MipLevels ||
            (guest.kind == GuestDescriptorKind::SrvTexture3D &&
             guest.mipLevels > entry.desc.MipLevels - guest.mostDetailedMip))
            throw std::out_of_range(
                "Texture3D view table mip range exceeds its resource.");

        if (guest.kind == GuestDescriptorKind::SrvTexture3D) {
            if ((entry.flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE) != 0)
                throw std::invalid_argument(
                    "Texture3D SRV table entry references DENY_SHADER_RESOURCE resource.");
            validateTexture3DFormatSupport(entry.resource.Get(), guest.format, false);
        } else if (guest.kind == GuestDescriptorKind::UavTexture3D) {
            if ((entry.flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS) == 0)
                throw std::invalid_argument(
                    "Texture3D UAV table entry lacks ALLOW_UNORDERED_ACCESS.");
            const UINT mipDepth = std::max<UINT>(
                1u, static_cast<UINT>(entry.desc.DepthOrArraySize) >>
                    std::min<UINT>(guest.mostDetailedMip, 31u));
            if (guest.firstWSlice >= mipDepth ||
                guest.wSize > mipDepth - guest.firstWSlice)
                throw std::out_of_range(
                    "Texture3D UAV table W-slice range exceeds the selected mip depth.");
            validateTexture3DFormatSupport(entry.resource.Get(), guest.format, true);
        } else {
            throw std::invalid_argument(
                "Texture3D view table contains an unsupported descriptor kind.");
        }

        guests.push_back(guest);
        entries.push_back(std::move(entry));
    }

    auto allocations = destinationHeap.allocateContiguous(
        static_cast<std::uint32_t>(guests.size()));
    for (std::size_t i = 0; i < guests.size(); ++i) {
        const auto& guest = guests[i];
        if (guest.kind == GuestDescriptorKind::SrvTexture3D) {
            D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
            srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            srv.Format = guest.format;
            srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D;
            srv.Texture3D.MostDetailedMip = guest.mostDetailedMip;
            srv.Texture3D.MipLevels = guest.mipLevels;
            srv.Texture3D.ResourceMinLODClamp = 0.0f;
            destinationHeap.writeShaderResourceView(
                allocations[i], entries[i].resource.Get(), &srv);
        } else {
            D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};
            uav.Format = guest.format;
            uav.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE3D;
            uav.Texture3D.MipSlice = guest.mostDetailedMip;
            uav.Texture3D.FirstWSlice = guest.firstWSlice;
            uav.Texture3D.WSize = guest.wSize;
            destinationHeap.writeUnorderedAccessView(
                allocations[i], entries[i].resource.Get(), &uav);
        }
    }
    return allocations;
}

std::size_t GuestDescriptorTable::resourceCount() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return resources_.size();
}

} // namespace nullvi
