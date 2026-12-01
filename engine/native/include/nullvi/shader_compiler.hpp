#pragma once
#include "nullvi/dxil_reflection.hpp"
#include <filesystem>
#include <string>
#include <vector>

namespace nullvi {
struct ShaderCompileResult {
    std::filesystem::path bytecode;
    bool cacheHit{};
    std::vector<ShaderResourceBinding> resources;
};

// Uses Microsoft's DXC command-line compiler (DXIL). No shader translation is
// implied: this compiles HLSL source supplied by the caller.
class ShaderCompiler {
public:
    explicit ShaderCompiler(std::filesystem::path cacheDirectory);
    ShaderCompileResult compile(const std::filesystem::path& source,
                                const std::wstring& entryPoint,
                                const std::wstring& targetProfile) const;
private:
    std::filesystem::path cacheDirectory_;
};
}
