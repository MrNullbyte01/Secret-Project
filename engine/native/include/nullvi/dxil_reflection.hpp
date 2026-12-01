#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace nullvi {
enum class ShaderRegisterClass : std::uint8_t { ConstantBuffer, ShaderResource, UnorderedAccess, Sampler };

struct ShaderResourceBinding {
    std::string name;
    std::string resourceType;
    std::string format;
    std::string dimension;
    ShaderRegisterClass registerClass{};
    std::uint32_t shaderRegister{};
    std::uint32_t registerSpace{};
    std::uint32_t count{};
};

// Parses the Resource Bindings table emitted by DXC's -Fc assembly listing.
// This is DXC compiler reflection output, not a parser for Xbox shader metadata.
std::vector<ShaderResourceBinding> parseDxcResourceBindings(std::string_view listing);
}
