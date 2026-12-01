#include "nullvi/shader_compiler.hpp"
#include "nullvi/dxil_reflection.hpp"
#include <windows.h>
#include <bcrypt.h>
#include <fstream>
#include <vector>
#include <stdexcept>
#include <sstream>
#include <iterator>

#pragma comment(lib, "bcrypt.lib")

namespace nullvi {
namespace {
std::wstring quote(const std::wstring& s) {
    std::wstring out = L"\"";
    for (wchar_t c : s) {
        if (c == L'\"') out += L'\\';
        out += c;
    }
    return out + L"\"";
}

std::wstring dxcPath() {
    wchar_t buffer[32768]{};
    DWORD n = GetEnvironmentVariableW(L"NULLVI_DXC_PATH", buffer,
                                      static_cast<DWORD>(std::size(buffer)));
    if (n && n < std::size(buffer)) return buffer;
    return L"dxc.exe";
}

std::wstring digest(const std::string& bytes) {
    BCRYPT_ALG_HANDLE algorithm{};
    BCRYPT_HASH_HANDLE hash{};
    DWORD objectSize{}, hashSize{}, copied{};
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0)
        throw std::runtime_error("BCryptOpenAlgorithmProvider(SHA-256) failed");
    auto closeAlgorithm = [&] {
        if (algorithm) BCryptCloseAlgorithmProvider(algorithm, 0);
    };
    if (BCryptGetProperty(algorithm, BCRYPT_OBJECT_LENGTH,
        reinterpret_cast<PUCHAR>(&objectSize), sizeof(objectSize), &copied, 0) < 0 ||
        BCryptGetProperty(algorithm, BCRYPT_HASH_LENGTH,
        reinterpret_cast<PUCHAR>(&hashSize), sizeof(hashSize), &copied, 0) < 0) {
        closeAlgorithm();
        throw std::runtime_error("BCryptGetProperty failed");
    }
    std::vector<UCHAR> object(objectSize), output(hashSize);
    if (BCryptCreateHash(algorithm, &hash, object.data(), objectSize, nullptr, 0, 0) < 0) {
        closeAlgorithm();
        throw std::runtime_error("BCryptCreateHash failed");
    }
    const auto cleanup = [&] {
        if (hash) BCryptDestroyHash(hash);
        closeAlgorithm();
    };
    if (BCryptHashData(hash, reinterpret_cast<PUCHAR>(const_cast<char*>(bytes.data())),
        static_cast<ULONG>(bytes.size()), 0) < 0 ||
        BCryptFinishHash(hash, output.data(), hashSize, 0) < 0) {
        cleanup();
        throw std::runtime_error("BCrypt SHA-256 failed");
    }
    cleanup();
    static constexpr wchar_t hex[] = L"0123456789abcdef";
    std::wstring result;
    for (UCHAR b : output) {
        result += hex[b >> 4];
        result += hex[b & 15];
    }
    return result;
}

std::string readFile(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    if (!in) throw std::runtime_error("Cannot read shader source: " + p.string());
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}
}

ShaderCompiler::ShaderCompiler(std::filesystem::path cacheDirectory)
    : cacheDirectory_(std::move(cacheDirectory)) {
    std::filesystem::create_directories(cacheDirectory_);
}

ShaderCompileResult ShaderCompiler::compile(const std::filesystem::path& source,
    const std::wstring& entryPoint, const std::wstring& targetProfile) const {
    const auto absolute = std::filesystem::absolute(source);
    const auto input = readFile(absolute);
    const auto key = digest(input + "\n" +
        std::string(entryPoint.begin(), entryPoint.end()) + "\n" +
        std::string(targetProfile.begin(), targetProfile.end()) + "\nNULLVI_DXC_V2_REFLECTION");
    const auto stem = cacheDirectory_ / std::filesystem::path(key);
    const std::filesystem::path output = stem.wstring() + L".dxil";
    const std::filesystem::path assembly = stem.wstring() + L".asm";
    if (std::filesystem::is_regular_file(output) &&
        std::filesystem::file_size(output) > 0 &&
        std::filesystem::is_regular_file(assembly) &&
        std::filesystem::file_size(assembly) > 0) {
        return {output, true, parseDxcResourceBindings(readFile(assembly))};
    }

    const std::wstring command = quote(dxcPath()) + L" -Ges -T " + targetProfile +
        L" -E " + entryPoint + L" -Fc " + quote(assembly.wstring()) +
        L" -Fo " + quote(output.wstring()) + L" " + quote(absolute.wstring());
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    std::vector<wchar_t> mutableCommand(command.begin(), command.end());
    mutableCommand.push_back(L'\0');
    if (!CreateProcessW(nullptr, mutableCommand.data(), nullptr, nullptr, FALSE,
        CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process)) {
        throw std::runtime_error("Could not start dxc.exe. Install DXC or set NULLVI_DXC_PATH.");
    }
    WaitForSingleObject(process.hProcess, INFINITE);
    DWORD exitCode{};
    GetExitCodeProcess(process.hProcess, &exitCode);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    if (exitCode != 0 || !std::filesystem::is_regular_file(output) ||
        std::filesystem::file_size(output) == 0) {
        std::error_code ignored;
        std::filesystem::remove(output, ignored);
        std::filesystem::remove(assembly, ignored);
        throw std::runtime_error("DXC shader compilation failed with exit code " +
                                 std::to_string(exitCode));
    }
    if (!std::filesystem::is_regular_file(assembly) ||
        std::filesystem::file_size(assembly) == 0) {
        std::error_code ignored;
        std::filesystem::remove(output, ignored);
        throw std::runtime_error("DXC did not produce the requested -Fc assembly listing");
    }\n    return {output, false, parseDxcResourceBindings(readFile(assembly))};
}
}
