#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace nullvi {

// NULL-VI-owned command stream ABI. This is NOT an Xbox command-buffer format.
inline constexpr std::size_t GuestCommandStreamHeaderBytes = 16;
inline constexpr std::size_t GuestCommandPacketBytes = 16;
inline constexpr std::uint16_t GuestCommandStreamVersion = 1;
inline constexpr std::uint32_t GuestCommandStreamMaxCommands = 4096;

enum class GuestCommandOpcode : std::uint16_t {
    Nop = 0,
    BarrierAll = 1,
};

struct GuestCommand {
    GuestCommandOpcode opcode{};
    std::uint32_t resourceId{};
    std::uint32_t beforeState{};
    std::uint32_t afterState{};
};

// Parses a complete NVC1 little-endian byte stream. Rejects unknown opcodes,
// unsupported flags, malformed sizes, reserved fields, and invalid operands.
std::vector<GuestCommand> parseGuestCommandStream(
    std::span<const std::byte> bytes);

} // namespace nullvi
