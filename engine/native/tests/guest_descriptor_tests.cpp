#include "nullvi/guest_descriptor.hpp"
#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <stdexcept>

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
using Wire = std::array<std::byte, nullvi::GuestDescriptorBytes>;

void put16(Wire& b, std::size_t o, std::uint16_t v) {
    b[o] = static_cast<std::byte>(v & 0xffu);
    b[o + 1] = static_cast<std::byte>((v >> 8) & 0xffu);
}
void put32(Wire& b, std::size_t o, std::uint32_t v) {
    for (unsigned i = 0; i < 4; ++i)
        b[o + i] = static_cast<std::byte>((v >> (i * 8)) & 0xffu);
}
Wire validTexture2DDescriptor(
    nullvi::GuestDescriptorKind kind = nullvi::GuestDescriptorKind::SrvTexture2D) {
    Wire b{};
    put32(b, 0, nullvi::GuestDescriptorMagic);
    put16(b, 4, 1);
    b[6] = static_cast<std::byte>(static_cast<std::uint8_t>(kind));
    b[7] = static_cast<std::byte>(2); // texture2D dimension
    put32(b, 8, static_cast<std::uint32_t>(DXGI_FORMAT_R8G8B8A8_UNORM));
    put32(b, 12, 19); // resource ID
    put32(b, 16, 0);  // most detailed mip / UAV mip slice
    put32(b, 20, 1);  // SRV mip count; a UAV must select exactly one mip
    put32(b, 24, 0);  // plane slice
    return b;
}
Wire validTexture3DDescriptor(
    nullvi::GuestDescriptorKind kind = nullvi::GuestDescriptorKind::SrvTexture3D) {
    Wire b{};
    put32(b, 0, nullvi::GuestDescriptorMagic);
    put16(b, 4, 1);
    b[6] = static_cast<std::byte>(static_cast<std::uint8_t>(kind));
    b[7] = static_cast<std::byte>(
        static_cast<std::uint8_t>(nullvi::GuestTextureViewDimension::Texture3D));
    put32(b, 8, static_cast<std::uint32_t>(DXGI_FORMAT_R8G8B8A8_UNORM));
    put32(b, 12, 29);
    put32(b, 16, 1);
    put32(b, 20, 2);
    return b;
}
Wire validDescriptor() {
    Wire b{};
    put32(b, 0, nullvi::GuestDescriptorMagic);
    put16(b, 4, 1);
    b[6] = static_cast<std::byte>(static_cast<std::uint8_t>(nullvi::GuestDescriptorKind::SrvBuffer));
    b[7] = static_cast<std::byte>(1); // buffer dimension
    put32(b, 8, static_cast<std::uint32_t>(nullvi::GuestBufferFormat::Structured));
    put32(b, 12, 7);       // resource ID
    put32(b, 16, 4);       // first element
    put32(b, 20, 128);     // element count
    put32(b, 24, 16);      // structure stride
    return b;
}
template<class F> void mustReject(F&& fn) {
    bool rejected = false;
    try { fn(); } catch (const std::exception&) { rejected = true; }
    require(rejected, "Expected malformed guest descriptor to be rejected.");
}
}

int main() {
    const auto goodTexture = validTexture2DDescriptor();
    const auto decodedTexture = nullvi::decodeGuestTexture2DDescriptor(goodTexture);
    require(decodedTexture.kind == nullvi::GuestDescriptorKind::SrvTexture2D,
            "texture SRV kind mismatch");
    require(decodedTexture.resourceId == 19, "texture resource ID mismatch");
    require(decodedTexture.format == DXGI_FORMAT_R8G8B8A8_UNORM, "texture format mismatch");
    require(decodedTexture.mostDetailedMip == 0, "texture most-detailed-mip mismatch");
    require(decodedTexture.mipLevels == 1, "texture mip count mismatch");
    require(decodedTexture.planeSlice == 0, "texture plane slice mismatch");
    require(decodedTexture.dimension == nullvi::GuestTextureViewDimension::Texture2D &&
            decodedTexture.firstArraySlice == 0 && decodedTexture.arraySize == 1,
            "non-array Texture2D dimension metadata mismatch");

    // Texture2DArray uses the final two words for first slice and slice count.
    auto arrayTexture = goodTexture;
    arrayTexture[7] = static_cast<std::byte>(
        static_cast<std::uint8_t>(nullvi::GuestTextureViewDimension::Texture2DArray));
    put32(arrayTexture, 16, 1);
    put32(arrayTexture, 20, 2);
    put32(arrayTexture, 24, 3);
    put32(arrayTexture, 28, 4);
    const auto decodedArray =
        nullvi::decodeGuestTexture2DDescriptor(arrayTexture);
    require(decodedArray.dimension ==
                nullvi::GuestTextureViewDimension::Texture2DArray &&
            decodedArray.firstArraySlice == 3 && decodedArray.arraySize == 4 &&
            decodedArray.mostDetailedMip == 1 && decodedArray.mipLevels == 2 &&
            decodedArray.planeSlice == 0,
            "Texture2DArray descriptor fields were not decoded");

    auto invalidArray = arrayTexture;
    put32(invalidArray, 28, 0);
    mustReject([&] { nullvi::decodeGuestTexture2DDescriptor(invalidArray); });
    invalidArray = arrayTexture;
    put32(invalidArray, 24, 0xfffffff0u);
    put32(invalidArray, 28, 32);
    mustReject([&] { nullvi::decodeGuestTexture2DDescriptor(invalidArray); });

    // A non-zero SRV mip window is valid at the wire-parser layer; the
    // registered resource's actual mip count is checked by the translator.
    auto mipWindow = goodTexture;
    put32(mipWindow, 16, 2);
    put32(mipWindow, 20, 3);
    const auto decodedMipWindow =
        nullvi::decodeGuestTexture2DDescriptor(mipWindow);
    require(decodedMipWindow.mostDetailedMip == 2 &&
            decodedMipWindow.mipLevels == 3,
            "Texture2D SRV mip window was not preserved");

    const auto goodTextureUav =
        validTexture2DDescriptor(nullvi::GuestDescriptorKind::UavTexture2D);
    const auto decodedTextureUav =
        nullvi::decodeGuestTexture2DDescriptor(goodTextureUav);
    require(decodedTextureUav.kind == nullvi::GuestDescriptorKind::UavTexture2D,
            "texture UAV kind mismatch");
    require(decodedTextureUav.mipLevels == 1,
            "texture UAV must select exactly one mip");
    auto nonZeroMipUav = goodTextureUav;
    put32(nonZeroMipUav, 16, 4);
    const auto decodedNonZeroMipUav =
        nullvi::decodeGuestTexture2DDescriptor(nonZeroMipUav);
    require(decodedNonZeroMipUav.mostDetailedMip == 4,
            "Texture2D UAV non-zero mip slice was not preserved");

    mustReject([&] { nullvi::decodeGuestTexture2DDescriptor(
        std::span<const std::byte>(goodTexture.data(), goodTexture.size() - 1)); });
    auto badTexture = goodTexture;
    put32(badTexture, 0, 0);
    mustReject([&] { nullvi::decodeGuestTexture2DDescriptor(badTexture); });
    badTexture = goodTexture; put16(badTexture, 4, 2);
    mustReject([&] { nullvi::decodeGuestTexture2DDescriptor(badTexture); });
    badTexture = goodTexture; badTexture[6] = static_cast<std::byte>(1);
    mustReject([&] { nullvi::decodeGuestTexture2DDescriptor(badTexture); });
    badTexture = goodTexture; badTexture[7] = static_cast<std::byte>(1);
    mustReject([&] { nullvi::decodeGuestTexture2DDescriptor(badTexture); });
    badTexture = goodTexture; put32(badTexture, 8, 0);
    mustReject([&] { nullvi::decodeGuestTexture2DDescriptor(badTexture); });
    badTexture = goodTexture; put32(badTexture, 12, 0);
    mustReject([&] { nullvi::decodeGuestTexture2DDescriptor(badTexture); });
    badTexture = goodTexture; put32(badTexture, 20, 0);
    mustReject([&] { nullvi::decodeGuestTexture2DDescriptor(badTexture); });
    badTexture = goodTexture; put32(badTexture, 24, 1);
    mustReject([&] { nullvi::decodeGuestTexture2DDescriptor(badTexture); });
    badTexture = goodTexture; put32(badTexture, 16, 0xfffffff0u); put32(badTexture, 20, 32);
    mustReject([&] { nullvi::decodeGuestTexture2DDescriptor(badTexture); });
    badTexture = goodTexture; put32(badTexture, 28, 1);
    mustReject([&] { nullvi::decodeGuestTexture2DDescriptor(badTexture); });

    badTexture = goodTextureUav;
    put32(badTexture, 20, 2);
    mustReject([&] { nullvi::decodeGuestTexture2DDescriptor(badTexture); });

    // Texture3D SRVs use the normal mip window and reserve the final words.
    const auto goodTexture3D = validTexture3DDescriptor();
    const auto decodedTexture3D =
        nullvi::decodeGuestTexture3DDescriptor(goodTexture3D);
    require(decodedTexture3D.kind == nullvi::GuestDescriptorKind::SrvTexture2D &&
            decodedTexture3D.resourceId == 29 &&
            decodedTexture3D.format == DXGI_FORMAT_R8G8B8A8_UNORM &&
            decodedTexture3D.mostDetailedMip == 1 &&
            decodedTexture3D.mipLevels == 2 &&
            decodedTexture3D.firstWSlice == 0 && decodedTexture3D.wSize == 0,
            "Texture3D SRV descriptor fields were not decoded");

    // A Texture3D UAV encodes the selected W-slice interval at the chosen mip.
    auto goodTexture3DUav = validTexture3DDescriptor(
        nullvi::GuestDescriptorKind::UavTexture3D);
    put32(goodTexture3DUav, 16, 2);
    put32(goodTexture3DUav, 20, 1);
    put32(goodTexture3DUav, 24, 1);
    put32(goodTexture3DUav, 28, 3);
    const auto decodedTexture3DUav =
        nullvi::decodeGuestTexture3DDescriptor(goodTexture3DUav);
    require(decodedTexture3DUav.kind == nullvi::GuestDescriptorKind::UavTexture3D &&
            decodedTexture3DUav.mostDetailedMip == 2 &&
            decodedTexture3DUav.mipLevels == 1 &&
            decodedTexture3DUav.firstWSlice == 1 &&
            decodedTexture3DUav.wSize == 3,
            "Texture3D UAV W-slice interval was not decoded");

    auto invalidTexture3D = goodTexture3D;
    put32(invalidTexture3D, 24, 1);
    mustReject([&] { nullvi::decodeGuestTexture3DDescriptor(invalidTexture3D); });
    invalidTexture3D = goodTexture3DUav;
    put32(invalidTexture3D, 28, 0);
    mustReject([&] { nullvi::decodeGuestTexture3DDescriptor(invalidTexture3D); });
    invalidTexture3D = goodTexture3DUav;
    put32(invalidTexture3D, 24, 0xfffffff0u);
    put32(invalidTexture3D, 28, 32);
    mustReject([&] { nullvi::decodeGuestTexture3DDescriptor(invalidTexture3D); });
    invalidTexture3D = goodTexture3DUav;
    put32(invalidTexture3D, 20, 2);
    mustReject([&] { nullvi::decodeGuestTexture3DDescriptor(invalidTexture3D); });
    invalidTexture3D = goodTexture3D;
    put32(invalidTexture3D, 12, 0);
    mustReject([&] { nullvi::decodeGuestTexture3DDescriptor(invalidTexture3D); });
    invalidTexture3D = goodTexture3D;
    invalidTexture3D[7] = static_cast<std::byte>(2);
    mustReject([&] { nullvi::decodeGuestTexture3DDescriptor(invalidTexture3D); });

    const auto good = validDescriptor();
    const auto decoded = nullvi::decodeGuestBufferDescriptor(good);
    require(decoded.kind == nullvi::GuestDescriptorKind::SrvBuffer, "kind mismatch");
    require(decoded.format == nullvi::GuestBufferFormat::Structured, "format mismatch");
    require(decoded.resourceId == 7, "resource ID mismatch");
    require(decoded.firstElement == 4, "first element mismatch");
    require(decoded.elementCount == 128, "element count mismatch");
    require(decoded.structureStride == 16, "stride mismatch");

    mustReject([&] { nullvi::decodeGuestBufferDescriptor(
        std::span<const std::byte>(good.data(), good.size() - 1)); });

    auto bad = good; put32(bad, 0, 0); mustReject([&] { nullvi::decodeGuestBufferDescriptor(bad); });
    bad = good; put16(bad, 4, 2); mustReject([&] { nullvi::decodeGuestBufferDescriptor(bad); });
    bad = good; bad[6] = static_cast<std::byte>(9); mustReject([&] { nullvi::decodeGuestBufferDescriptor(bad); });
    bad = good; bad[7] = static_cast<std::byte>(2); mustReject([&] { nullvi::decodeGuestBufferDescriptor(bad); });
    bad = good; put32(bad, 8, 0xffffffffu); mustReject([&] { nullvi::decodeGuestBufferDescriptor(bad); });
    bad = good; put32(bad, 12, 0); mustReject([&] { nullvi::decodeGuestBufferDescriptor(bad); });
    bad = good; put32(bad, 20, 0); mustReject([&] { nullvi::decodeGuestBufferDescriptor(bad); });
    bad = good; put32(bad, 24, 2); mustReject([&] { nullvi::decodeGuestBufferDescriptor(bad); });
    bad = good; put32(bad, 24, 2052); mustReject([&] { nullvi::decodeGuestBufferDescriptor(bad); });
    bad = good; put32(bad, 28, 1); mustReject([&] { nullvi::decodeGuestBufferDescriptor(bad); });

    bad = good;
    put32(bad, 8, static_cast<std::uint32_t>(nullvi::GuestBufferFormat::R32Uint));
    put32(bad, 24, 4);
    mustReject([&] { nullvi::decodeGuestBufferDescriptor(bad); });

    auto typed = good;
    put32(typed, 8, static_cast<std::uint32_t>(nullvi::GuestBufferFormat::R32Uint));
    put32(typed, 24, 0);
    const auto typedDecoded = nullvi::decodeGuestBufferDescriptor(typed);
    require(typedDecoded.format == nullvi::GuestBufferFormat::R32Uint,
            "typed format decode failed");

    auto uav = good;
    uav[6] = static_cast<std::byte>(
        static_cast<std::uint8_t>(nullvi::GuestDescriptorKind::UavBuffer));
    const auto uavDecoded = nullvi::decodeGuestBufferDescriptor(uav);
    require(uavDecoded.kind == nullvi::GuestDescriptorKind::UavBuffer,
            "buffer UAV kind decode failed");

    std::cout << "NULL-VI guest descriptor parser tests passed\n";
    return 0;
}
