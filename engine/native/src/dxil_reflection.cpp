#include "nullvi/dxil_reflection.hpp"

#include <charconv>
#include <algorithm>
#include <cctype>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace nullvi {
namespace {
std::string lower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return value;
}

bool parseUnsigned(const std::string& text, std::uint32_t& value) {
    const auto* first = text.data();
    const auto* last = first + text.size();
    const auto result = std::from_chars(first, last, value);
    return result.ec == std::errc{} && result.ptr == last;
}

bool parseRegister(const std::string& token, ShaderResourceBinding& binding) {
    static const std::regex pattern(R"(^([tubs])([0-9]+)(?:,space([0-9]+))?$)",
                                    std::regex::ECMAScript | std::regex::icase);
    std::smatch match;
    if (!std::regex_match(token, match, pattern)) return false;

    const char kind = static_cast<char>(std::tolower(match[1].str()[0]));
    std::uint32_t index{}, space{};
    if (!parseUnsigned(match[2].str(), index)) return false;
    if (match[3].matched && !parseUnsigned(match[3].str(), space)) return false;

    switch (kind) {
    case 'b': binding.registerClass = ShaderRegisterClass::ConstantBuffer; break;
    case 't': binding.registerClass = ShaderRegisterClass::ShaderResource; break;
    case 'u': binding.registerClass = ShaderRegisterClass::UnorderedAccess; break;
    case 's': binding.registerClass = ShaderRegisterClass::Sampler; break;
    default: return false;
    }
    binding.shaderRegister = index;
    binding.registerSpace = space;
    return true;
}
}

std::vector<ShaderResourceBinding> parseDxcResourceBindings(std::string_view listing) {
    std::istringstream input{std::string(listing)};
    std::string line;
    bool inSection = false;
    bool sawHeader = false;
    bool hasIdColumn = false;
    std::vector<ShaderResourceBinding> result;

    while (std::getline(input, line)) {
        if (!inSection) {
            if (lower(line).find("resource bindings:") != std::string::npos)
                inSection = true;
            continue;
        }

        if (!sawHeader) {
            if (line.find("HLSL Bind") != std::string::npos &&
                line.find("Count") != std::string::npos) {
                sawHeader = true;
                hasIdColumn = line.find("ID") != std::string::npos;
            }
            continue;
        }

        if (lower(line).find("resource ") != std::string::npos &&
            lower(line).find("bindings:") != std::string::npos) break;

        std::string rowText = line;
        const auto first = rowText.find_first_not_of(" \t");
        if (first == std::string::npos) continue;
        rowText.erase(0, first);
        if (rowText.rfind(";", 0) == 0) rowText.erase(0, 1);
        else if (rowText.rfind("//", 0) == 0) rowText.erase(0, 2);

        std::istringstream row(rowText);
        std::vector<std::string> fields;
        for (std::string field; row >> field;) fields.push_back(std::move(field));
        if (fields.empty()) {
            if (!result.empty()) break;
            continue;
        }
        if (fields.front().rfind("//", 0) == 0) continue;

        // DXC prints a ruler row whose token count can exactly match the
        // table width. Ignore rows made entirely of separator characters
        // before attempting to parse an HLSL register from a column.
        const auto isSeparatorToken = [](const std::string& field) {
            return !field.empty() &&
                std::all_of(field.begin(), field.end(), [](unsigned char ch) {
                    return ch == '-' || ch == '=' || ch == '_';
                });
        };
        if (std::all_of(fields.begin(), fields.end(), isSeparatorToken))
            continue;

        // DXC's ID column is not the HLSL register binding. Select the
        // documented HLSL Bind column explicitly: index 5 with ID, 4 without.
        const std::size_t bindingIndex = hasIdColumn ? 5u : 4u;
        if (fields.size() != (hasIdColumn ? 7u : 6u)) {
            if (fields.size() >= 5 && fields.front().find_first_of("-=") == std::string::npos)
                throw std::runtime_error("Unexpected DXC resource binding column count: " + line);
            continue;
        }
        ShaderResourceBinding binding;
        if (!parseRegister(fields[bindingIndex], binding))
            throw std::runtime_error("Invalid HLSL register in DXC resource binding row: " + line);

        std::uint32_t count{};
        if (!parseUnsigned(fields.back(), count) || count == 0)
            throw std::runtime_error("Invalid DXC resource binding count: " + line);

        binding.name = fields[0];
        binding.resourceType = fields[1];
        binding.format = fields[2];
        binding.dimension = fields[3];
        binding.count = count;
        result.push_back(std::move(binding));
    }

    if (!inSection || !sawHeader)
        throw std::runtime_error("DXC assembly listing has no Resource Bindings table");
    return result;
}
}
