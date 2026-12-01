// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <filesystem>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace nullvi::pe {
class ParseError final : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};
struct Section {
    std::string name;
    std::uint32_t virtualSize{}, virtualAddress{}, rawSize{}, rawOffset{}, characteristics{};
    [[nodiscard]] bool executable() const noexcept;
    [[nodiscard]] bool readable() const noexcept;
    [[nodiscard]] bool writable() const noexcept;
};
struct ImportSymbol {
    bool byOrdinal{};
    std::uint16_t ordinal{};
    std::string name;
};
struct ImportLibrary {
    std::string name;
    bool symbolsResolved{true};
    std::vector<ImportSymbol> symbols;
};
struct DataDirectory {
    std::string name;
    // Most directories use an RVA; IMAGE_DIRECTORY_ENTRY_SECURITY uses a file offset.
    std::uint32_t address{}, size{};
    bool fileOffset{};
};
struct ExportSymbol {
    std::uint32_t ordinal{}, rva{};
    std::string name;
    std::string forwarder;
};
struct RelocationEntry {
    std::uint32_t pageRva{}, targetRva{};
    std::uint16_t type{};
};
struct ImageInfo {
    bool pe32Plus{}, isDll{}, isExecutable{};
    std::uint16_t machine{}, subsystem{}, fileCharacteristics{}, dllCharacteristics{}, sectionCount{};
    std::uint64_t imageBase{};
    std::uint32_t entryPointRva{}, sectionAlignment{}, fileAlignment{}, imageSize{}, headersSize{};
    std::vector<DataDirectory> directories;
    std::vector<RelocationEntry> relocations;\n    std::vector<ExportSymbol> exports;
    std::vector<Section> sections;
    std::vector<ImportLibrary> imports;
    std::vector<std::string> warnings;
};
[[nodiscard]] ImageInfo inspect(std::span<const std::uint8_t> bytes);
[[nodiscard]] ImageInfo inspect_file(const std::filesystem::path& path);
[[nodiscard]] std::string architecture_name(std::uint16_t machine);
[[nodiscard]] std::string subsystem_name(std::uint16_t subsystem);
[[nodiscard]] std::string to_json(const ImageInfo& image);
} // namespace nullvi::pe
