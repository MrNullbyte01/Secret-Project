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
            "UAV kind decode failed");

    std::cout << "NULL-VI guest descriptor parser tests passed\n";
    return 0;
}
