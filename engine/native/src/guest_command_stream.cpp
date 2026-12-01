#include "nullvi/guest_command_stream.hpp"

#include <limits>
#include <stdexcept>

namespace nullvi {
namespace {

std::uint16_t read16(std::span<const std::byte> bytes, std::size_t offset) {
    return static_cast<std::uint16_t>(
        std::to_integer<std::uint8_t>(bytes[offset]) |
        (static_cast<std::uint16_t>(
             std::to_integer<std::uint8_t>(bytes[offset + 1])) << 8));
}

std::uint32_t read32(std::span<const std::byte> bytes, std::size_t offset) {
    std::uint32_t value = 0;
    for (unsigned i = 0; i < 4; ++i) {
        value |= static_cast<std::uint32_t>(
            std::to_integer<std::uint8_t>(bytes[offset + i])) << (i * 8);
    }
    return value;
}

} // namespace

std::vector<GuestCommand> parseGuestCommandStream(
    std::span<const std::byte> bytes) {
    if (bytes.size() < GuestCommandStreamHeaderBytes) {
        throw std::invalid_argument("NVC1 stream is shorter than its header");
    }
    if (bytes[0] != std::byte{'N'} || bytes[1] != std::byte{'V'} ||
        bytes[2] != std::byte{'C'} || bytes[3] != std::byte{'1'}) {
        throw std::invalid_argument("NVC1 stream has an invalid magic value");
    }

    const auto version = read16(bytes, 4);
    const auto headerBytes = read16(bytes, 6);
    const auto commandCount = read32(bytes, 8);
    const auto payloadBytes = read32(bytes, 12);

    if (version != GuestCommandStreamVersion)
        throw std::invalid_argument("Unsupported NVC1 stream version");
    if (headerBytes != GuestCommandStreamHeaderBytes)
        throw std::invalid_argument("Invalid NVC1 header size");
    if (commandCount > GuestCommandStreamMaxCommands)
        throw std::invalid_argument("NVC1 command count exceeds the safety limit");
    if (commandCount > std::numeric_limits<std::uint32_t>::max() /
                           GuestCommandPacketBytes ||
        payloadBytes != commandCount * GuestCommandPacketBytes)
        throw std::invalid_argument("NVC1 payload size does not match command count");
    if (bytes.size() != GuestCommandStreamHeaderBytes +
                            static_cast<std::size_t>(payloadBytes))
        throw std::invalid_argument("NVC1 stream has truncated or trailing data");

    std::vector<GuestCommand> commands;
    commands.reserve(commandCount);
    for (std::uint32_t i = 0; i < commandCount; ++i) {
        const std::size_t offset = GuestCommandStreamHeaderBytes +
            static_cast<std::size_t>(i) * GuestCommandPacketBytes;
        const auto opcode = read16(bytes, offset);
        const auto flags = read16(bytes, offset + 2);
        const auto objectId = read32(bytes, offset + 4);
        const auto arg0 = read32(bytes, offset + 8);
        const auto arg1 = read32(bytes, offset + 12);
        const auto arg2 = read32(bytes, offset + 16);
        const auto arg3 = read32(bytes, offset + 20);

        if (flags != 0)
            throw std::invalid_argument("NVC1 packet uses unsupported flags");

        switch (static_cast<GuestCommandOpcode>(opcode)) {
        case GuestCommandOpcode::Nop:
            if (objectId || arg0 || arg1 || arg2 || arg3)
                throw std::invalid_argument("NVC1 NOP packet has nonzero operands");
            commands.push_back({GuestCommandOpcode::Nop, 0, 0, 0, 0});
            break;
        case GuestCommandOpcode::BarrierAll:
            if (objectId == 0 || arg0 == arg1 || arg2 != 0 || arg3 != 0)
                throw std::invalid_argument("NVC1 barrier packet has invalid operands");
            commands.push_back({GuestCommandOpcode::BarrierAll,
                                objectId, arg0, arg1, 0});
            break;
        case GuestCommandOpcode::BarrierSubresource:
            if (objectId == 0 || arg1 == arg2 || arg3 != 0)
                throw std::invalid_argument(
                    "NVC1 subresource barrier packet has invalid operands");
            commands.push_back({GuestCommandOpcode::BarrierSubresource,
                                objectId, arg0, arg1, arg2, 0});
            break;
        case GuestCommandOpcode::Dispatch:
            if (objectId == 0 || arg0 == 0 || arg1 == 0 || arg2 == 0 ||
                arg0 > 65535 || arg1 > 65535 || arg2 > 65535 || arg3 != 0)
                throw std::invalid_argument("NVC1 dispatch packet has invalid pipeline or group counts");
            commands.push_back({GuestCommandOpcode::Dispatch,
                                objectId, arg0, arg1, arg2, 0});
            break;
        case GuestCommandOpcode::CopyBuffer:
            if (objectId == 0 || arg0 == 0 || objectId == arg0 || arg3 == 0)
                throw std::invalid_argument("NVC1 buffer-copy packet has invalid resource IDs or byte count");
            if (arg1 > std::numeric_limits<std::uint32_t>::max() - arg3 ||
                arg2 > std::numeric_limits<std::uint32_t>::max() - arg3)
                throw std::invalid_argument("NVC1 buffer-copy range overflows 32-bit packet offsets");
            commands.push_back({GuestCommandOpcode::CopyBuffer,
                                objectId, arg0, arg1, arg2, arg3});
            break;
        case GuestCommandOpcode::CopyBufferVa: {
            const auto sourceVa = (static_cast<std::uint64_t>(arg0) << 32) | objectId;
            const auto destinationVa = (static_cast<std::uint64_t>(arg2) << 32) | arg1;
            if (sourceVa == 0 || destinationVa == 0 || arg3 == 0)
                throw std::invalid_argument("NVC1 VA-copy packet has a zero address or byte count");
            if (sourceVa > std::numeric_limits<std::uint64_t>::max() - arg3 ||
                destinationVa > std::numeric_limits<std::uint64_t>::max() - arg3)
                throw std::invalid_argument("NVC1 VA-copy range overflows the 64-bit guest address space");
            commands.push_back({GuestCommandOpcode::CopyBufferVa,
                                objectId, arg0, arg1, arg2, arg3});
            break;
        }
        default:
            throw std::invalid_argument("NVC1 packet uses an unknown opcode");
        }
    }
    return commands;
}

} // namespace nullvi
