#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace nullvi {

// NULL-VI-owned command stream ABI. This is NOT an Xbox command-buffer format.
inline constexpr std::size_t GuestCommandStreamHeaderBytes = 16;
inline constexpr std::size_t GuestCommandPacketBytes = 24;
inline constexpr std::uint16_t GuestCommandStreamVersion = 2;
inline constexpr std::uint32_t GuestCommandStreamMaxCommands = 4096;

enum class GuestCommandOpcode : std::uint16_t {
    Nop = 0,
    BarrierAll = 1,
    Dispatch = 2,
    CopyBuffer = 3,
    CopyBufferVa = 4,
    BarrierSubresource = 5,
};

struct GuestCommand {
    GuestCommandOpcode opcode{};
    std::uint32_t objectId{};
    std::uint32_t arg0{};
    std::uint32_t arg1{};
    std::uint32_t arg2{};
    std::uint32_t arg3{}; // Copy byte count; CopyBufferVa packs two 64-bit VAs across the first four operands.
};

// Parses a complete NVC1 little-endian byte stream. All packet records are
// fixed-size and 8-byte aligned. This ABI is owned by NULL-VI, not Xbox.
std::vector<GuestCommand> parseGuestCommandStream(
    std::span<const std::byte> bytes);

} // namespace nullvi
