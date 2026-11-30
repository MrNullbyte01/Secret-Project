#include "nullvi/gpu_context.hpp"
#include "nullvi/shader_compiler.hpp"
#include <iostream>
#include <iomanip>
#include <filesystem>
#include <stdexcept>
#include <string>

namespace {
constexpr double MiB = 1024.0 * 1024.0;
void mib(const char* label, std::uint64_t bytes) {
    std::cout << std::left << std::setw(28) << label
              << std::right << std::fixed << std::setprecision(1)
              << (static_cast<double>(bytes) / MiB) << " MiB\n";
}
}

int main(int argc, char** argv) {
    try {
        nullvi::GpuContext gpu;
        gpu.initialize();
        std::cout << "NULL-VI native D3D12 host 0.1.0\nAdapter: "
                  << nullvi::utf8(gpu.adapterName()) << "\n";
        std::cout << "Vendor ID: 0x" << std::hex << gpu.vendorId() << std::dec
                  << "\nD3D feature level: "
                  << std::hex << static_cast<unsigned>(gpu.featureLevel())
                  << std::dec << "\n";
        mib("Dedicated VRAM reported:", gpu.memory().dedicatedBytes);
        mib("DXGI local budget:", gpu.memory().localBudgetBytes);
        mib("Current local usage:", gpu.memory().localUsageBytes);
        mib("Shared memory usage:", gpu.memory().sharedUsageBytes);
        mib("NULL-VI usable budget:", gpu.plan().usableBytes);
        mib("Upload ceiling:", gpu.plan().uploadBytes);
        mib("Transient ceiling:", gpu.plan().transientBytes);
        mib("Uncommitted safety margin:", gpu.plan().safetyBytes);

        if (argc >= 3 && std::string(argv[1]) == "--compile") {
            const std::filesystem::path shader = argv[2];
            const std::wstring profile = argc >= 4
                ? std::wstring(argv[3], argv[3] + std::char_traits<char>::length(argv[3]))
                : L"ps_6_0";
            const std::wstring entry = argc >= 5
                ? std::wstring(argv[4], argv[4] + std::char_traits<char>::length(argv[4]))
                : L"ps_main";
            nullvi::ShaderCompiler compiler("shader-cache");
            const auto result = compiler.compile(shader, entry, profile);
            std::cout << "DXIL: " << result.bytecode.string()
                      << (result.cacheHit ? " (cache hit)\n" : " (compiled)\n");
        } else {
            std::cout << "GPU bootstrap and memory policy: OK\n"
                      << "Compile HLSL: nullvi-host.exe --compile <file.hlsl> [profile] [entry]\n";
        }
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "NULL-VI error: " << e.what() << '\n';
        return 1;
    }
}
