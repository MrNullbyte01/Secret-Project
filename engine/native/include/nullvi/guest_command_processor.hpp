#pragma once

#include "nullvi/guest_command_stream.hpp"
#include "nullvi/dxil_reflection.hpp"
#include "nullvi/gpu_va_space.hpp"
#include "nullvi/gpu_queue.hpp"
#include "nullvi/resource_state_tracker.hpp"

#include <cstdint>
#include <mutex>
#include <span>
#include <unordered_map>
#include <vector>
#include <wrl/client.h>

namespace nullvi {

enum class GuestComputeAccessKind : std::uint8_t {
    ShaderRead,
    UnorderedWrite,
};

enum class GuestComputeDescriptorDimension : std::uint8_t {
    Buffer,
    Texture2D,
    Texture2DArray,
    Texture3D,
};

struct GuestComputeResourceAccess {
    std::uint32_t resourceId{};
    GuestComputeAccessKind kind{GuestComputeAccessKind::ShaderRead};
};

// Host-decoded identity of each descriptor in the bound table, in slot order.
// This is metadata from the NVD1 input used to create the native descriptors;
// D3D12 does not expose a general API to read descriptor contents back.
struct GuestComputeDescriptorBinding {
    std::uint32_t resourceId{};
    GuestComputeAccessKind kind{GuestComputeAccessKind::ShaderRead};
    std::uint32_t shaderRegister{};
    std::uint32_t registerSpace{};
    GuestComputeDescriptorDimension dimension{GuestComputeDescriptorDimension::Buffer};
    std::uint32_t wireFormat{};
    bool typedBufferFormat{};
    // Texture view range. Buffers use canonical mip/slice values.
    std::uint32_t mostDetailedMip{};
    std::uint32_t mipLevels{1};
    std::uint32_t planeSlice{};
    std::uint32_t firstArraySlice{};
    std::uint32_t arraySize{1};
    // Texture3D UAV W-range. SRVs and non-3D descriptors keep both zero.
    std::uint32_t firstWSlice{};
    std::uint32_t wSize{};
};

struct GuestComputePipelineBinding {
    Microsoft::WRL::ComPtr<ID3D12PipelineState> pipeline;
    Microsoft::WRL::ComPtr<ID3D12RootSignature> rootSignature;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> descriptorHeap;
    D3D12_GPU_DESCRIPTOR_HANDLE descriptorTable{};
    std::vector<GuestComputeResourceAccess> resourceAccesses;
    std::vector<GuestComputeDescriptorBinding> descriptorBindings;
    std::vector<ShaderResourceBinding> reflectedBindings;
    std::vector<Microsoft::WRL::ComPtr<ID3D12Resource>> retainedResources;
};

// Maps NULL-VI NVC1 IDs to host objects. This is not an Xbox packet decoder.
class GuestCommandProcessor {
public:
    void registerResource(std::uint32_t guestResourceId,
                          ID3D12Resource* hostResource);
    bool unregisterResource(std::uint32_t guestResourceId) noexcept;

    // Guest buffer address ranges are explicitly mapped to registered host buffers.
    // A resource cannot be unregistered while any guest VA mapping still references it.
    void mapGuestBufferAddress(std::uint32_t guestResourceId,
                               std::uint64_t guestBase,
                               std::uint64_t resourceOffset,
                               std::uint64_t sizeBytes);
    bool unmapGuestBufferAddress(std::uint64_t guestBase) noexcept;
    void unmapGuestBufferAddressAndRetire(std::uint64_t guestBase,
                                          PlacedAllocation& allocation,
                                          const GpuQueue& queue,
                                          std::uint64_t fenceValue);
    GpuVaTranslation resolveGuestAddress(std::uint64_t guestAddress,
                                         std::uint64_t accessBytes) const;
    std::size_t guestAddressMappingCount() const noexcept;

    // NVC1 dispatch assumes root parameter 0 is one descriptor table.
    // The shader-visible CBV/SRV/UAV heap and descriptor table are retained.
    void registerComputePipeline(std::uint32_t pipelineId,
                                 ID3D12PipelineState* pipeline,
                                 ID3D12RootSignature* rootSignature,
                                 ID3D12DescriptorHeap* descriptorHeap,
                                 D3D12_GPU_DESCRIPTOR_HANDLE descriptorTable,
                                 std::span<const GuestComputeResourceAccess> resourceAccesses,
                                 std::span<const GuestComputeDescriptorBinding> descriptorBindings,
                                 std::span<const ShaderResourceBinding> reflectedBindings);
    bool unregisterComputePipeline(std::uint32_t pipelineId) noexcept;

    // Preflights all packet IDs and barrier before-states before recording.
    // Queue submission, heap/descriptor content lifetime and command-list
    // synchronization remain the caller's responsibility.
    void record(std::span<const std::byte> stream,
                ID3D12GraphicsCommandList* commandList,
                ResourceStateTracker& states) const;

    std::size_t registeredResourceCount() const noexcept;
    std::size_t registeredComputePipelineCount() const noexcept;

private:
    mutable std::mutex mutex_;
    std::unordered_map<std::uint32_t,
                       Microsoft::WRL::ComPtr<ID3D12Resource>> resources_;
    std::unordered_map<std::uint32_t, GuestComputePipelineBinding> pipelines_;
    GpuVirtualAddressSpace guestAddressSpace_;
};

} // namespace nullvi
