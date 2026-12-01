#include "nullvi/guest_command_stream.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

void put16(std::vector<std::byte>& bytes, std::size_t offset, std::uint16_t value) {
    bytes[offset] = static_cast<std::byte>(value & 0xffu);
    bytes[offset + 1] = static_cast<std::byte>((value >> 8) & 0xffu);
}

void put32(std::vector<std::byte>& bytes, std::size_t offset, std::uint32_t value) {
    for (unsigned i = 0; i < 4; ++i)
        bytes[offset + i] = static_cast<std::byte>((value >> (i * 8)) & 0xffu);
}

std::vector<std::byte> makeStream(std::uint32_t count) {
    std::vector<std::byte> bytes(nullvi::GuestCommandStreamHeaderBytes +
                                 count * nullvi::GuestCommandPacketBytes);
    bytes[0] = std::byte{'N'};
    bytes[1] = std::byte{'V'};
    bytes[2] = std::byte{'C'};
    bytes[3] = std::byte{'1'};
    put16(bytes, 4, nullvi::GuestCommandStreamVersion);
    put16(bytes, 6, static_cast<std::uint16_t>(
                        nullvi::GuestCommandStreamHeaderBytes));
    put32(bytes, 8, count);
    put32(bytes, 12, count * nullvi::GuestCommandPacketBytes);
    return bytes;
}

template <typename Fn>
void expectReject(Fn&& fn, const char* label) {
    try {
        fn();
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error(std::string("Expected rejection: ") + label);
}

} // namespace

int main() {
    using namespace nullvi;

    auto valid = makeStream(2);
    const std::size_t first = GuestCommandStreamHeaderBytes;
    put16(valid, first, static_cast<std::uint16_t>(GuestCommandOpcode::Nop));
    const std::size_t second = first + GuestCommandPacketBytes;
    put16(valid, second, static_cast<std::uint16_t>(GuestCommandOpcode::BarrierAll));
    put32(valid, second + 4, 17);
    put32(valid, second + 8, 0);
    put32(valid, second + 12, 4);

    const auto parsed = parseGuestCommandStream(valid);
    if (parsed.size() != 2 ||
        parsed[0].opcode != GuestCommandOpcode::Nop ||
        parsed[1].opcode != GuestCommandOpcode::BarrierAll ||
        parsed[1].resourceId != 17 || parsed[1].beforeState != 0 ||
        parsed[1].afterState != 4) {
        throw std::runtime_error("Valid NVC1 stream decoded incorrectly");
    }

    auto bad = valid;
    bad[0] = std::byte{'X'};
    expectReject([&] { (void)parseGuestCommandStream(bad); }, "bad magic");

    bad = valid;
    put16(bad, 4, 2);
    expectReject([&] { (void)parseGuestCommandStream(bad); }, "unknown version");

    bad = valid;
    put16(bad, 6, 15);
    expectReject([&] { (void)parseGuestCommandStream(bad); }, "bad header size");

    bad = valid;
    put32(bad, 12, 16);
    expectReject([&] { (void)parseGuestCommandStream(bad); }, "payload mismatch");

    bad = valid;
    put16(bad, first, 99);
    expectReject([&] { (void)parseGuestCommandStream(bad); }, "unknown opcode");

    bad = valid;
    put16(bad, first + 2, 1);
    expectReject([&] { (void)parseGuestCommandStream(bad); }, "unsupported flags");

    bad = valid;
    put32(bad, second + 4, 0);
    expectReject([&] { (void)parseGuestCommandStream(bad); }, "zero barrier resource");

    bad = valid;
    put32(bad, second + 12, 0);
    expectReject([&] { (void)parseGuestCommandStream(bad); }, "no-op barrier");

    bad = valid;
    bad.pop_back();
    expectReject([&] { (void)parseGuestCommandStream(bad); }, "truncated packet");

    bad = valid;
    bad.push_back(std::byte{0});
    expectReject([&] { (void)parseGuestCommandStream(bad); }, "trailing byte");

    std::cout << "NVC1 guest command stream parser tests passed\n";
    return 0;
}
