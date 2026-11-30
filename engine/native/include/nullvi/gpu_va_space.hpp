#pragma once

#include <d3d12.h>
#include <wrl/client.h>
#include <cstdint>
#include <cstddef>
#include <map>
#include <mutex>

namespace nullvi {

struct GpuVaTranslation {
    Microsoft::WRL::ComPtr<ID3D12Resource> resource;
    D3D12_GPU_VIRTUAL_ADDRESS hostAddress{};
    std::uint64_t resourceOffset{};
    std::uint64_t bytesRemaining{};
};

class GpuVirtualAddressSpace {
public:
    void mapBuffer(std::uint64_t guestBase, ID3D12Resource* resource,
                   std::uint64_t resourceOffset, std::uint64_t sizeBytes);
    bool unmap(std::uint64_t guestBase) noexcept;
    GpuVaTranslation resolve(std::uint64_t guestAddress,
                             std::uint64_t accessBytes) const;
    std::size_t mappingCount() const noexcept;

private:
    struct Mapping {
        Microsoft::WRL::ComPtr<ID3D12Resource> resource;
        std::uint64_t guestBase{};
        std::uint64_t resourceOffset{};
        std::uint64_t sizeBytes{};
    };

    mutable std::mutex mutex_;
    std::map<std::uint64_t, Mapping> mappings_;
};

} // namespace nullvi
