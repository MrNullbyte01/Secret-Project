#include "nullvi/gpu_context.hpp"
#include "nullvi/gpu_command_context.hpp"
#include "nullvi/gpu_queue_probe.hpp"
#include "nullvi/guest_descriptor.hpp"
#include "nullvi/descriptor_heap.hpp"
#include "nullvi/gpu_va_space.hpp"
#include "nullvi/guest_command_processor.hpp"
#include "nullvi/pipeline.hpp"
#include "nullvi/placed_heap.hpp"
#include "nullvi/render_probe.hpp"
#include "nullvi/residency_manager.hpp"
#include "nullvi/resource_allocator.hpp"
#include "nullvi/shader_compiler.hpp"
#include "nullvi/tiled_resource_manager.hpp"
#include "nullvi/upload_ring.hpp"
#include "nullvi/upload_ring_probe.hpp"
#include "nullvi/texture_uav_probe.hpp"
#include "nullvi/texture_mip_probe.hpp"
#include "nullvi/texture_3d_probe.hpp"
#include "nullvi/buffer_uav_probe.hpp"
#include <algorithm>
#include <iostream>
#include <array>
#include <cstddef>
#include <cstring>
#include <iomanip>
#include <limits>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>
#include <utility>

namespace {
constexpr double MiB = 1024.0 * 1024.0;
void mib(const char* label, std::uint64_t bytes) {
    std::cout << std::left << std::setw(28) << label
              << std::right << std::fixed << std::setprecision(1)
              << (static_cast<double>(bytes) / MiB) << " MiB\n";
}
struct CpuFenceGateGuard {
    ID3D12Fence* fence{};
    std::uint64_t value{1};

    ~CpuFenceGateGuard() noexcept {
        if (!fence) return;
        const auto completed = fence->GetCompletedValue();
        if (completed != (std::numeric_limits<std::uint64_t>::max)() &&
            completed < value) {
            (void)fence->Signal(value);
        }
    }
};
void put16(std::array<std::byte, nullvi::GuestDescriptorBytes>& bytes,
           std::size_t offset, std::uint16_t value) {
    bytes[offset] = static_cast<std::byte>(value & 0xffu);
    bytes[offset + 1] = static_cast<std::byte>((value >> 8) & 0xffu);
}
void put32(std::array<std::byte, nullvi::GuestDescriptorBytes>& bytes,
           std::size_t offset, std::uint32_t value) {
    for (unsigned i = 0; i < 4; ++i)
        bytes[offset + i] = static_cast<std::byte>((value >> (i * 8)) & 0xffu);
}
std::array<std::byte, nullvi::GuestDescriptorBytes> makeGuestBufferDescriptor(
    nullvi::GuestDescriptorKind kind, std::uint32_t resourceId,
    std::uint32_t firstElement, std::uint32_t elementCount,
    std::uint32_t stride) {
    std::array<std::byte, nullvi::GuestDescriptorBytes> bytes{};
    put32(bytes, 0, nullvi::GuestDescriptorMagic);
    put16(bytes, 4, 1);
    bytes[6] = static_cast<std::byte>(static_cast<std::uint8_t>(kind));
    bytes[7] = static_cast<std::byte>(1); // buffer
    put32(bytes, 8, static_cast<std::uint32_t>(nullvi::GuestBufferFormat::Structured));
    put32(bytes, 12, resourceId);
    put32(bytes, 16, firstElement);
    put32(bytes, 20, elementCount);
    put32(bytes, 24, stride);
    return bytes;
}
std::array<std::byte, nullvi::GuestDescriptorBytes> makeGuestTexture2DDescriptor(
    nullvi::GuestDescriptorKind kind, std::uint32_t resourceId,
    DXGI_FORMAT format, std::uint32_t mostDetailedMip,
    std::uint32_t mipLevels) {
    std::array<std::byte, nullvi::GuestDescriptorBytes> bytes{};
    put32(bytes, 0, nullvi::GuestDescriptorMagic);
    put16(bytes, 4, 1);
    bytes[6] = static_cast<std::byte>(static_cast<std::uint8_t>(kind));
    bytes[7] = static_cast<std::byte>(2); // Texture2D
    put32(bytes, 8, static_cast<std::uint32_t>(format));
    put32(bytes, 12, resourceId);
    put32(bytes, 16, mostDetailedMip);
    put32(bytes, 20, mipLevels);
    put32(bytes, 24, 0); // Plane slice zero
    return bytes;
}
}

int main(int argc, char** argv) {
    try {
        nullvi::GpuContext gpu;
        gpu.initialize();
        std::cout << "NULL-VI native D3D12 host 0.4.0\nAdapter: "
                  << nullvi::utf8(gpu.adapterName()) << "\n";
        std::cout << "Vendor ID: 0x" << std::hex << gpu.vendorId() << std::dec
                  << "\nD3D feature level: "
                  << std::hex << static_cast<unsigned>(gpu.featureLevel())
                  << std::dec << "\n";
        const auto shaderModel = static_cast<unsigned>(gpu.shaderModel());
        std::cout << "Shader Model: " << (shaderModel >> 4)
                  << "." << (shaderModel & 0x0f) << "\n";
        std::cout << "Mesh Shader tier: "
                  << static_cast<unsigned>(gpu.meshShaderTier()) << "\n";
        mib("Dedicated VRAM reported:", gpu.memory().dedicatedBytes);
        mib("DXGI local budget:", gpu.memory().localBudgetBytes);
        mib("Current local usage:", gpu.memory().localUsageBytes);
        mib("Shared memory usage:", gpu.memory().sharedUsageBytes);
        mib("NULL-VI usable budget:", gpu.plan().usableBytes);
        mib("Upload ceiling:", gpu.plan().uploadBytes);
        mib("Transient ceiling:", gpu.plan().transientBytes);
        mib("Uncommitted safety margin:", gpu.plan().safetyBytes);
        if (gpu.debugLayerEnabled()) {
            std::cout << "D3D12 debug layer: enabled\n";
        }
        if (gpu.gpuValidationEnabled()) {
            std::cout << "GPU-based validation: enabled (high overhead)\n";
        }

        const bool queueSmokeMode =
            argc >= 2 && std::string(argv[1]) == "--queue-smoke";
        const bool compileMode =
            argc >= 3 && std::string(argv[1]) == "--compile";
        const bool pipelineMode =
            argc >= 3 && std::string(argv[1]) == "--pipeline-smoke";
        const bool renderMode =
            argc >= 3 && std::string(argv[1]) == "--render-smoke";
        const bool resourceMode =
            argc >= 2 && std::string(argv[1]) == "--resource-smoke";
        const bool heapMode =
            argc >= 2 && std::string(argv[1]) == "--heap-smoke";
        const bool vaMode =
            argc >= 2 && std::string(argv[1]) == "--va-smoke";
        const bool nvc1VaMode =
            argc >= 2 && std::string(argv[1]) == "--nvc1-va-smoke";
        const bool nvc1CopyMode =
            argc >= 2 && std::string(argv[1]) == "--nvc1-copy-smoke";
        const bool nvc1UploadRingMode =
            argc >= 2 && std::string(argv[1]) == "--nvc1-upload-ring-smoke";
        const bool vaDeferredMode =
            argc >= 2 && std::string(argv[1]) == "--va-deferred-release-smoke";
        const bool residencyMode =
            argc >= 2 && std::string(argv[1]) == "--residency-smoke";
        const bool tiledResourceMode =
            argc >= 2 && std::string(argv[1]) == "--tiled-resource-smoke";
        const bool tiledVolumeLayoutMode =
            argc >= 2 && std::string(argv[1]) == "--tiled-volume-layout-smoke";
        const bool descriptorMode =
            argc >= 2 && std::string(argv[1]) == "--descriptor-smoke";
        const bool guestDescriptorMode =
            argc >= 2 && std::string(argv[1]) == "--guest-descriptor-smoke";
        const bool deferredReleaseMode =
            argc >= 2 && std::string(argv[1]) == "--deferred-release-smoke";
        const bool descriptorDeferredMode =
            argc >= 2 && std::string(argv[1]) == "--descriptor-deferred-smoke";
        const bool textureUavComputeMode =
            argc >= 2 && std::string(argv[1]) == "--texture-uav-compute-smoke";
        const bool textureMipSubresourceMode =
            argc >= 2 && std::string(argv[1]) == "--texture-mip-subresource-smoke";
        const bool texture2DArraySubresourceMode =
            argc >= 2 && std::string(argv[1]) == "--texture-array-subresource-smoke";
        const bool texture3DMode =
            argc >= 2 && std::string(argv[1]) == "--texture-3d-smoke";
        const bool texture3DMipMode =
            argc >= 2 && std::string(argv[1]) == "--texture-3d-mip-smoke";
        const bool bufferUavComputeMode =
            argc >= 2 && std::string(argv[1]) == "--buffer-uav-compute-smoke";
        const bool uploadRingMode =
            argc >= 2 && std::string(argv[1]) == "--upload-ring-smoke";
        if (queueSmokeMode) {
            const auto fenceValue = nullvi::runGpuQueueSmoke(gpu.device());
            std::cout << "D3D12 DIRECT queue submit + fence wait: OK (fence "
                      << fenceValue << ")\n";
        } else if (compileMode) {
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
        } else if (pipelineMode) {
            const std::filesystem::path shader = argv[2];
            nullvi::ShaderCompiler compiler("shader-cache");
            const auto pipeline =
                nullvi::createDiagnosticPipeline(gpu.device(), compiler, shader);
            std::cout << "Vertex + pixel DXIL compiled; D3D12 graphics PSO creation: OK\n";
        } else if (renderMode) {
            const std::filesystem::path shader = argv[2];
            const auto colored =
                nullvi::renderDiagnosticTriangle(gpu.device(), shader);
            std::cout << "D3D12 off-screen draw + fence + readback: OK\n"
                      << "Non-clear pixels: " << colored << "\n";
        } else if (textureUavComputeMode) {
            const std::filesystem::path shader = argc >= 3
                ? std::filesystem::path(argv[2])
                : std::filesystem::path("engine/native/shaders/texture_uav_fill.hlsl");
            const auto verifiedPixels = nullvi::runTextureUavComputeSmoke(
                gpu.device(), shader);
            std::cout << "D3D12 multi-pass compute + pixel-shader sampling + readback: "
                      << verifiedPixels << " verified pixels across three outputs\n";
        } else if (textureMipSubresourceMode) {
            const std::filesystem::path shader = argc >= 3
                ? std::filesystem::path(argv[2])
                : std::filesystem::path("engine/native/shaders/texture_uav_fill.hlsl");
            const auto verifiedPixels = nullvi::runTextureMipSubresourceSmoke(
                gpu.device(), shader);
            std::cout << "NVC1 four-mip Texture2D UAV dispatch + per-mip barriers + readback: "
                      << verifiedPixels << " verified texels across four mip levels\n";
        } else if (texture2DArraySubresourceMode) {
            const std::filesystem::path shader = argc >= 3
                ? std::filesystem::path(argv[2])
                : std::filesystem::path("engine/native/shaders/texture_uav_fill.hlsl");
            const auto verifiedPixels = nullvi::runTexture2DArraySubresourceSmoke(
                gpu.device(), shader);
            std::cout << "NVC1 Texture2DArray UAV fill + SRV-to-UAV copy + readback: "
                      << verifiedPixels << " verified texels across both compute passes\n";
        } else if (texture3DMode) {
            const std::filesystem::path shader = argc >= 3
                ? std::filesystem::path(argv[2])
                : std::filesystem::path("engine/native/shaders/texture_3d_fill.hlsl");
            const auto verifiedVoxels = nullvi::runTexture3DSmoke(
                gpu.device(), shader);
            std::cout << "NVC1 Texture3D UAV fill + SRV-to-UAV copy + readback: "
                      << verifiedVoxels << " verified voxels across the full volume\n";
        } else if (texture3DMipMode) {
            const std::filesystem::path shader = argc >= 3
                ? std::filesystem::path(argv[2])
                : std::filesystem::path("engine/native/shaders/texture_3d_fill.hlsl");
            const auto verifiedVoxels = nullvi::runTexture3DMipSmoke(
                gpu.device(), shader);
            std::cout << "NVC1 Texture3D five-mip fill + SRV-to-UAV copy + readback: "
                      << verifiedVoxels << " verified voxels across five mip levels\n";
        } else if (bufferUavComputeMode) {
            const std::filesystem::path shader = argc >= 3
                ? std::filesystem::path(argv[2])
                : std::filesystem::path("engine/native/shaders/buffer_uav_fill.hlsl");
            const auto verifiedElements = nullvi::runBufferUavComputeSmoke(
                gpu.device(), shader);
            std::cout << "NVC1 two-pass SRV -> UAV compute -> readback: "
                      << verifiedElements << " verified uint32 elements\n";
        } else if (uploadRingMode) {
            nullvi::GpuQueue queue;
            queue.initialize(gpu.device());
            nullvi::ResourceAllocator allocator(gpu.device(), gpu.adapter(), gpu.plan());
            nullvi::UploadRing ring(
                allocator, queue, 64ull * 1024ull);

            constexpr std::size_t CopyBytes = 4096;
            std::array<std::byte, CopyBytes> expected{};
            for (std::size_t i = 0; i < expected.size(); ++i) {
                expected[i] = static_cast<std::byte>((i * 37u + 11u) & 0xffu);
            }

            const auto slice = ring.allocate(
                CopyBytes, D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);
            std::memcpy(slice.cpuAddress, expected.data(), expected.size());

            bool unsubmittedFenceRejected = false;
            try {
                ring.retire(
                    slice, (std::numeric_limits<std::uint64_t>::max)());
            } catch (const std::invalid_argument&) {
                unsubmittedFenceRejected = true;
            }
            if (!unsubmittedFenceRejected) {
                throw std::runtime_error(
                    "Upload ring accepted a fence value not submitted by its queue.");
            }

            auto destination = allocator.allocateBuffer(
                CopyBytes, nullvi::ResourceClass::Default,
                D3D12_RESOURCE_STATE_COPY_DEST);

            D3D12_HEAP_PROPERTIES readbackHeap{};
            readbackHeap.Type = D3D12_HEAP_TYPE_READBACK;
            readbackHeap.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
            readbackHeap.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
            readbackHeap.CreationNodeMask = 1;
            readbackHeap.VisibleNodeMask = 1;

            D3D12_RESOURCE_DESC readbackDesc{};
            readbackDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            readbackDesc.Width = CopyBytes;
            readbackDesc.Height = 1;
            readbackDesc.DepthOrArraySize = 1;
            readbackDesc.MipLevels = 1;
            readbackDesc.Format = DXGI_FORMAT_UNKNOWN;
            readbackDesc.SampleDesc.Count = 1;
            readbackDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

            Microsoft::WRL::ComPtr<ID3D12Resource> readback;
            HRESULT hr = gpu.device()->CreateCommittedResource(
                &readbackHeap, D3D12_HEAP_FLAG_NONE, &readbackDesc,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                IID_PPV_ARGS(&readback));
            if (FAILED(hr)) {
                throw std::runtime_error(
                    "Failed to create upload-ring readback buffer.");
            }

            Microsoft::WRL::ComPtr<ID3D12CommandAllocator> commandAllocator;
            hr = gpu.device()->CreateCommandAllocator(
                D3D12_COMMAND_LIST_TYPE_DIRECT,
                IID_PPV_ARGS(&commandAllocator));
            if (FAILED(hr)) {
                throw std::runtime_error(
                    "Failed to create upload-ring command allocator.");
            }
            Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> commandList;
            hr = gpu.device()->CreateCommandList(
                0, D3D12_COMMAND_LIST_TYPE_DIRECT,
                commandAllocator.Get(), nullptr,
                IID_PPV_ARGS(&commandList));
            if (FAILED(hr)) {
                throw std::runtime_error(
                    "Failed to create upload-ring command list.");
            }

            commandList->CopyBufferRegion(
                destination.get(), 0, ring.resource(),
                slice.offsetBytes, CopyBytes);
            D3D12_RESOURCE_BARRIER barrier{};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Transition.pResource = destination.get();
            barrier.Transition.Subresource =
                D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
            barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
            commandList->ResourceBarrier(1, &barrier);
            commandList->CopyBufferRegion(
                readback.Get(), 0, destination.get(), 0, CopyBytes);

            hr = commandList->Close();
            if (FAILED(hr)) {
                throw std::runtime_error(
                    "Failed to close upload-ring command list.");
            }
            ID3D12CommandList* commandLists[] = {commandList.Get()};
            const auto fenceValue = queue.submit(commandLists, 1);
            ring.retire(slice, fenceValue);
            queue.wait(fenceValue);
            (void)ring.collectCompleted();

            void* readbackMemory = nullptr;
            const D3D12_RANGE readRange{0, CopyBytes};
            hr = readback->Map(0, &readRange, &readbackMemory);
            if (FAILED(hr) || !readbackMemory) {
                throw std::runtime_error(
                    "Failed to map upload-ring readback buffer.");
            }
            const bool dataMatches =
                std::memcmp(readbackMemory, expected.data(), expected.size()) == 0;
            const D3D12_RANGE noReadbackWrite{0, 0};
            readback->Unmap(0, &noReadbackWrite);

            const auto ringStats = ring.stats();
            if (!dataMatches || ringStats.activeReservations != 0 ||
                ringStats.occupiedBytes != 0 ||
                ringStats.availableBytes != ring.capacityBytes()) {
                throw std::runtime_error(
                    "Upload ring GPU round trip or fence reclamation validation failed.");
            }
            std::cout << "D3D12 upload ring GPU copy + fence retirement: OK\n"
                      << "Verified bytes: " << CopyBytes << "\n"
                      << "Ring capacity: " << ring.capacityBytes() << " bytes\n";
        } else if (resourceMode) {
            nullvi::ResourceAllocator allocator(gpu.device(), gpu.adapter(), gpu.plan());
            {
                auto defaultBuffer = allocator.allocateBuffer(
                    16ull * 1024ull * 1024ull, nullvi::ResourceClass::Default,
                    D3D12_RESOURCE_STATE_COMMON);
                auto uploadBuffer = allocator.allocateBuffer(
                    1ull * 1024ull * 1024ull, nullvi::ResourceClass::Upload,
                    D3D12_RESOURCE_STATE_GENERIC_READ);
                auto transientBuffer = allocator.allocateBuffer(
                    4ull * 1024ull * 1024ull, nullvi::ResourceClass::Transient,
                    D3D12_RESOURCE_STATE_COMMON);
                auto arrayTexture = allocator.allocateTexture2DArray(
                    32, 32, 4, 3, DXGI_FORMAT_R8G8B8A8_UNORM,
                    nullvi::ResourceClass::Transient,
                    D3D12_RESOURCE_STATE_COMMON);
                auto volumeTexture = allocator.allocateTexture3D(
                    16, 16, 8, 5, DXGI_FORMAT_R8G8B8A8_UNORM,
                    nullvi::ResourceClass::Default,
                    D3D12_RESOURCE_STATE_COMMON);
                if (!defaultBuffer || !uploadBuffer || !transientBuffer ||
                    !arrayTexture || !volumeTexture) {
                    throw std::runtime_error("D3D12 resource allocation smoke test returned an empty resource.");
                }

                bool rejectedZeroTexture = false;
                try {
                    (void)allocator.allocateTexture3D(
                        0, 16, 8, 1, DXGI_FORMAT_R8G8B8A8_UNORM,
                        nullvi::ResourceClass::Default,
                        D3D12_RESOURCE_STATE_COMMON);
                } catch (const std::invalid_argument&) {
                    rejectedZeroTexture = true;
                }
                bool rejectedUploadTexture = false;
                try {
                    (void)allocator.allocateTexture2DArray(
                        16, 16, 2, 1, DXGI_FORMAT_R8G8B8A8_UNORM,
                        nullvi::ResourceClass::Upload,
                        D3D12_RESOURCE_STATE_GENERIC_READ);
                } catch (const std::invalid_argument&) {
                    rejectedUploadTexture = true;
                }
                if (!rejectedZeroTexture || !rejectedUploadTexture) {
                    throw std::runtime_error(
                        "Texture allocator accepted invalid dimensions or an upload-heap texture.");
                }

                auto live = allocator.stats();
                const auto expectedDefaultBytes =
                    defaultBuffer.sizeBytes() + volumeTexture.sizeBytes();
                const auto expectedTransientBytes =
                    transientBuffer.sizeBytes() + arrayTexture.sizeBytes();
                if (live.defaultBytes != expectedDefaultBytes ||
                    live.uploadBytes != uploadBuffer.sizeBytes() ||
                    live.transientBytes != expectedTransientBytes ||
                    live.totalTrackedBytes != live.defaultBytes +
                        live.uploadBytes + live.transientBytes ||
                    live.currentPlan.usableBytes == 0) {
                    throw std::runtime_error(
                        "Resource allocator telemetry did not match buffer and texture allocation sizes.");
                }
                mib("Live default allocations:", live.defaultBytes);
                mib("Live upload allocations:", live.uploadBytes);
                mib("Live transient allocations:", live.transientBytes);
                mib("Combined tracked resources:", live.totalTrackedBytes);
                mib("Current usable local headroom:", live.currentPlan.usableBytes);

                // Moving an allocation transfers its ledger ownership exactly
                // once; releasing the moved-from object must not decrement it.
                auto movedUpload = std::move(uploadBuffer);
                if (uploadBuffer || !movedUpload ||
                    allocator.liveBytes(nullvi::ResourceClass::Upload) !=
                        movedUpload.sizeBytes()) {
                    throw std::runtime_error(
                        "GpuAllocation move corrupted upload-ledger ownership.");
                }
                movedUpload.reset();
                if (allocator.liveBytes(nullvi::ResourceClass::Upload) != 0) {
                    throw std::runtime_error(
                        "Moved upload allocation did not release its ledger bytes.");
                }
            }
            const auto empty = allocator.stats();
            if (empty.defaultBytes != 0 || empty.uploadBytes != 0 ||
                empty.transientBytes != 0 || empty.totalTrackedBytes != 0 ||
                allocator.liveBytes(nullvi::ResourceClass::Default) != 0 ||
                allocator.liveBytes(nullvi::ResourceClass::Upload) != 0 ||
                allocator.liveBytes(nullvi::ResourceClass::Transient) != 0) {
                throw std::runtime_error(
                    "Resource allocation ledger did not return to zero after RAII release.");
            }
            std::cout << "Budget-aware D3D12 allocation + aggregate telemetry + move-safe RAII release: OK\n";
        } else if (heapMode) {
            nullvi::PlacedHeapArena arena(gpu.device(), gpu.adapter());
            {
                auto vertexBuffer = arena.allocateBuffer(
                    4ull * 1024ull * 1024ull, D3D12_RESOURCE_STATE_COMMON);
                auto indexBuffer = arena.allocateBuffer(
                    2ull * 1024ull * 1024ull, D3D12_RESOURCE_STATE_COMMON);
                auto texture = arena.allocateTexture2D(
                    512, 512, DXGI_FORMAT_R8G8B8A8_UNORM,
                    D3D12_RESOURCE_STATE_COMMON);
                auto arrayTexture = arena.allocateTexture2DArray(
                    128, 128, 4, 3, DXGI_FORMAT_R8G8B8A8_UNORM,
                    D3D12_RESOURCE_STATE_COMMON);
                auto volumeTexture = arena.allocateTexture3D(
                    64, 64, 16, 4, DXGI_FORMAT_R8G8B8A8_UNORM,
                    D3D12_RESOURCE_STATE_COMMON);
                if (!vertexBuffer || !indexBuffer || !texture ||
                    !arrayTexture || !volumeTexture) {
                    throw std::runtime_error("Placed heap smoke test returned an empty resource.");
                }
                const auto textureDesc = texture.get()->GetDesc();
                const auto arrayDesc = arrayTexture.get()->GetDesc();
                const auto volumeDesc = volumeTexture.get()->GetDesc();
                if (textureDesc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D ||
                    arrayDesc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D ||
                    arrayDesc.DepthOrArraySize != 4 || arrayDesc.MipLevels != 3 ||
                    volumeDesc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE3D ||
                    volumeDesc.DepthOrArraySize != 16 || volumeDesc.MipLevels != 4) {
                    throw std::runtime_error(
                        "Placed heap returned incorrect array/volume resource descriptors.");
                }
                mib("Placed heap capacity:", arena.capacityBytes());
                mib("Placed heap live bytes:", arena.liveBytes());
                mib("Placed heap free bytes:", arena.freeBytes());
                std::array<std::pair<std::uint64_t, std::uint64_t>, 5> ranges{{
                    {vertexBuffer.offsetBytes(), vertexBuffer.sizeBytes()},
                    {indexBuffer.offsetBytes(), indexBuffer.sizeBytes()},
                    {texture.offsetBytes(), texture.sizeBytes()},
                    {arrayTexture.offsetBytes(), arrayTexture.sizeBytes()},
                    {volumeTexture.offsetBytes(), volumeTexture.sizeBytes()}
                }};
                std::sort(ranges.begin(), ranges.end(),
                    [](const auto& left, const auto& right) {
                        return left.first < right.first;
                    });
                for (std::size_t i = 1; i < ranges.size(); ++i) {
                    const auto previousEnd =
                        ranges[i - 1].first + ranges[i - 1].second;
                    if (previousEnd > ranges[i].first) {
                        throw std::runtime_error(
                            "Placed heap returned intersecting resource byte ranges.");
                    }
                }
            }
            if (arena.liveBytes() != 0 || arena.freeBytes() != arena.capacityBytes()) {
                throw std::runtime_error("Placed heap free-list did not fully coalesce after RAII release.");
            }
            std::cout << "D3D12 shared heap + placed resources + free-list coalescing: OK\n";
        } else if (vaMode) {
            nullvi::PlacedHeapArena arena(gpu.device(), gpu.adapter());
            auto backingBuffer = arena.allocateBuffer(
                4ull * 1024ull * 1024ull, D3D12_RESOURCE_STATE_COMMON);
            nullvi::GpuVirtualAddressSpace addressSpace;
            constexpr std::uint64_t GuestBase = 0x100000000ull;
            constexpr std::uint64_t MappingBytes = 1ull * 1024ull * 1024ull;
            constexpr std::uint64_t ResourceOffset = 256;
            addressSpace.mapBuffer(GuestBase, backingBuffer.get(),
                                   ResourceOffset, MappingBytes);
            const auto translated = addressSpace.resolve(GuestBase + 128, 64);
            const auto expectedHostAddress =
                backingBuffer.get()->GetGPUVirtualAddress() + ResourceOffset + 128;
            if (translated.hostAddress != expectedHostAddress ||
                translated.resourceOffset != ResourceOffset + 128 ||
                translated.bytesRemaining != MappingBytes - 128 ||
                addressSpace.mappingCount() != 1) {
                throw std::runtime_error("Guest GPU VA translation returned an incorrect host mapping.");
            }

            bool overlapRejected = false;
            try {
                addressSpace.mapBuffer(GuestBase + 512, backingBuffer.get(), 0, 1024);
            } catch (const std::exception&) {
                overlapRejected = true;
            }
            if (!overlapRejected) {
                throw std::runtime_error("Guest GPU VA map accepted an overlapping range.");
            }

            bool boundaryRejected = false;
            try {
                (void)addressSpace.resolve(GuestBase + MappingBytes - 8, 16);
            } catch (const std::exception&) {
                boundaryRejected = true;
            }
            if (!boundaryRejected) {
                throw std::runtime_error("Guest GPU VA resolver accepted an out-of-range access.");
            }

            if (!addressSpace.unmap(GuestBase) || addressSpace.mappingCount() != 0) {
                throw std::runtime_error("Guest GPU VA unmap did not remove the mapping.");
            }
            bool unmappedRejected = false;
            try {
                (void)addressSpace.resolve(GuestBase, 4);
            } catch (const std::exception&) {
                unmappedRejected = true;
            }
            if (!unmappedRejected) {
                throw std::runtime_error("Guest GPU VA resolver accepted an unmapped address.");
            }
            std::cout << "Guest GPU VA -> host D3D12 buffer mapping, bounds and overlap checks: OK\n";
        } else if (nvc1VaMode) {
            nullvi::PlacedHeapArena arena(gpu.device(), gpu.adapter());
            auto backingBuffer = arena.allocateBuffer(
                2ull * 1024ull * 1024ull, D3D12_RESOURCE_STATE_COMMON);
            nullvi::GuestCommandProcessor processor;
            constexpr std::uint32_t ResourceId = 7001;
            constexpr std::uint64_t GuestBase = 0x200000000ull;
            constexpr std::uint64_t ResourceOffset = 512;
            constexpr std::uint64_t MappingBytes = 256ull * 1024ull;
            processor.registerResource(ResourceId, backingBuffer.get());
            processor.mapGuestBufferAddress(
                ResourceId, GuestBase, ResourceOffset, MappingBytes);

            const auto translated = processor.resolveGuestAddress(GuestBase + 64, 128);
            const auto expected = backingBuffer.get()->GetGPUVirtualAddress()
                + ResourceOffset + 64;
            if (translated.hostAddress != expected ||
                translated.resourceOffset != ResourceOffset + 64 ||
                translated.bytesRemaining != MappingBytes - 64 ||
                processor.guestAddressMappingCount() != 1) {
                throw std::runtime_error("NVC1 guest resource registry returned an invalid GPU VA translation.");
            }

            if (processor.unregisterResource(ResourceId)) {
                throw std::runtime_error("NVC1 processor unregistered a resource with a live guest VA mapping.");
            }

            bool boundaryRejected = false;
            try {
                (void)processor.resolveGuestAddress(GuestBase + MappingBytes - 4, 8);
            } catch (const std::exception&) {
                boundaryRejected = true;
            }
            if (!boundaryRejected) {
                throw std::runtime_error("NVC1 guest GPU VA resolver accepted an out-of-range access.");
            }

            nullvi::GpuCommandContext retirementContext;
            retirementContext.initialize(gpu.device(), D3D12_COMMAND_LIST_TYPE_DIRECT);

            bool unsubmittedFenceRejected = false;
            try {
                processor.unmapGuestBufferAddressAndRetire(
                    GuestBase, backingBuffer, retirementContext.queue(), 1);
            } catch (const std::invalid_argument&) {
                unsubmittedFenceRejected = true;
            }
            if (!unsubmittedFenceRejected ||
                processor.guestAddressMappingCount() != 1 || !backingBuffer) {
                throw std::runtime_error("NVC1 guest VA retirement accepted an unsubmitted fence or consumed the allocation.");
            }

            Microsoft::WRL::ComPtr<ID3D12CommandAllocator> allocator;
            HRESULT hr = gpu.device()->CreateCommandAllocator(
                D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator));
            if (FAILED(hr)) throw std::runtime_error("NVC1 VA smoke command allocator creation failed.");
            Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> commandList;
            hr = gpu.device()->CreateCommandList(
                0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr,
                IID_PPV_ARGS(&commandList));
            if (FAILED(hr)) throw std::runtime_error("NVC1 VA smoke command list creation failed.");
            hr = commandList->Close();
            if (FAILED(hr)) throw std::runtime_error("NVC1 VA smoke command list close failed.");
            ID3D12CommandList* lists[] = {commandList.Get()};
            const auto retireFence = retirementContext.submit(lists, 1);

            processor.unmapGuestBufferAddressAndRetire(
                GuestBase, backingBuffer, retirementContext.queue(), retireFence);
            if (processor.guestAddressMappingCount() != 0 || backingBuffer ||
                arena.pendingReleaseCount() != 1 || arena.liveBytes() == 0) {
                throw std::runtime_error("NVC1 guest VA fence-deferred retirement did not preserve the placed heap range.");
            }
            if (!processor.unregisterResource(ResourceId)) {
                throw std::runtime_error("NVC1 resource remained registered after its guest VA was unmapped.");
            }

            retirementContext.wait(retireFence);
            if (arena.collectCompleted() != 1 || arena.pendingReleaseCount() != 0 ||
                arena.liveBytes() != 0 || arena.freeBytes() != arena.capacityBytes()) {
                throw std::runtime_error("NVC1 guest VA placed allocation was not reclaimed after its queue fence.");
            }
            std::cout << "NVC1 resource ID -> guest GPU VA translation, lifetime guard and fence-deferred release: OK\n";
        } else if (nvc1UploadRingMode) {
            const auto verifiedBytes = nullvi::runNvc1UploadRingSmoke(
                gpu.device(), gpu.adapter(), gpu.plan());
            std::cout << "NVC1 guest VA -> upload ring -> D3D12 CopyBufferVa -> readback: "
                      << verifiedBytes << " bytes verified\n";
        } else if (nvc1CopyMode) {
            constexpr std::uint32_t CopyBytes = 4096;
            constexpr std::uint32_t SourceId = 8101;
            constexpr std::uint32_t DestinationId = 8102;
            constexpr std::uint64_t SourceGuestVa = 0x0000001200000000ull;
            constexpr std::uint64_t DestinationGuestVa = 0x0000003400000000ull;

            auto createBuffer = [&](D3D12_HEAP_TYPE heapType,
                                    D3D12_RESOURCE_STATES initialState) {
                D3D12_HEAP_PROPERTIES heap{};
                heap.Type = heapType;
                heap.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
                heap.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
                heap.CreationNodeMask = 1;
                heap.VisibleNodeMask = 1;
                D3D12_RESOURCE_DESC desc{};
                desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
                desc.Width = CopyBytes;
                desc.Height = 1;
                desc.DepthOrArraySize = 1;
                desc.MipLevels = 1;
                desc.SampleDesc.Count = 1;
                desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
                Microsoft::WRL::ComPtr<ID3D12Resource> resource;
                const HRESULT createHr = gpu.device()->CreateCommittedResource(
                    &heap, D3D12_HEAP_FLAG_NONE, &desc, initialState, nullptr,
                    IID_PPV_ARGS(&resource));
                if (FAILED(createHr))
                    throw std::runtime_error("NVC1 CopyBuffer smoke resource allocation failed.");
                return resource;
            };

            auto upload = createBuffer(D3D12_HEAP_TYPE_UPLOAD,
                                       D3D12_RESOURCE_STATE_GENERIC_READ);
            auto source = createBuffer(D3D12_HEAP_TYPE_DEFAULT,
                                       D3D12_RESOURCE_STATE_COPY_DEST);
            auto destination = createBuffer(D3D12_HEAP_TYPE_DEFAULT,
                                            D3D12_RESOURCE_STATE_COPY_DEST);
            auto readback = createBuffer(D3D12_HEAP_TYPE_READBACK,
                                         D3D12_RESOURCE_STATE_COPY_DEST);

            std::array<std::byte, CopyBytes> expected{};
            for (std::uint32_t i = 0; i < CopyBytes; ++i)
                expected[i] = static_cast<std::byte>((i * 37u + 11u) & 0xffu);
            void* uploadData = nullptr;
            D3D12_RANGE noRead{0, 0};
            HRESULT hr = upload->Map(0, &noRead, &uploadData);
            if (FAILED(hr) || !uploadData)
                throw std::runtime_error("NVC1 CopyBuffer smoke upload map failed.");
            std::memcpy(uploadData, expected.data(), expected.size());
            D3D12_RANGE uploadWritten{0, CopyBytes};
            upload->Unmap(0, &uploadWritten);

            nullvi::GpuCommandContext context;
            context.initialize(gpu.device(), D3D12_COMMAND_LIST_TYPE_DIRECT);
            nullvi::ResourceStateTracker& states = context.states();
            states.registerResource(source.Get(), D3D12_RESOURCE_STATE_COPY_DEST);
            states.registerResource(destination.Get(), D3D12_RESOURCE_STATE_COPY_DEST);
            states.registerResource(readback.Get(), D3D12_RESOURCE_STATE_COPY_DEST);

            nullvi::GuestCommandProcessor processor;
            processor.registerResource(SourceId, source.Get());
            processor.registerResource(DestinationId, destination.Get());
            processor.mapGuestBufferAddress(SourceId, SourceGuestVa, 0, CopyBytes);
            processor.mapGuestBufferAddress(DestinationId, DestinationGuestVa, 0, CopyBytes);

            std::vector<std::byte> stream(
                nullvi::GuestCommandStreamHeaderBytes + nullvi::GuestCommandPacketBytes);
            auto write16 = [&](std::size_t offset, std::uint16_t value) {
                stream[offset] = static_cast<std::byte>(value & 0xffu);
                stream[offset + 1] = static_cast<std::byte>((value >> 8) & 0xffu);
            };
            auto write32 = [&](std::size_t offset, std::uint32_t value) {
                for (unsigned i = 0; i < 4; ++i)
                    stream[offset + i] = static_cast<std::byte>((value >> (i * 8)) & 0xffu);
            };
            stream[0] = std::byte{'N'};
            stream[1] = std::byte{'V'};
            stream[2] = std::byte{'C'};
            stream[3] = std::byte{'1'};
            write16(4, nullvi::GuestCommandStreamVersion);
            write16(6, static_cast<std::uint16_t>(nullvi::GuestCommandStreamHeaderBytes));
            write32(8, 1);
            write32(12, static_cast<std::uint32_t>(nullvi::GuestCommandPacketBytes));
            const auto packet = nullvi::GuestCommandStreamHeaderBytes;
            write16(packet, static_cast<std::uint16_t>(nullvi::GuestCommandOpcode::CopyBufferVa));
            write32(packet + 4, static_cast<std::uint32_t>(SourceGuestVa));
            write32(packet + 8, static_cast<std::uint32_t>(SourceGuestVa >> 32));
            write32(packet + 12, static_cast<std::uint32_t>(DestinationGuestVa));
            write32(packet + 16, static_cast<std::uint32_t>(DestinationGuestVa >> 32));
            write32(packet + 20, CopyBytes);

            Microsoft::WRL::ComPtr<ID3D12CommandAllocator> allocator;
            hr = gpu.device()->CreateCommandAllocator(
                D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator));
            if (FAILED(hr)) throw std::runtime_error("NVC1 CopyBuffer smoke allocator creation failed.");
            Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> commandList;
            hr = gpu.device()->CreateCommandList(
                0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr,
                IID_PPV_ARGS(&commandList));
            if (FAILED(hr)) throw std::runtime_error("NVC1 CopyBuffer smoke command-list creation failed.");

            commandList->CopyBufferRegion(source.Get(), 0, upload.Get(), 0, CopyBytes);
            states.transitionAll(commandList.Get(), source.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE);

            // Prove that a range crossing the destination mapping is rejected
            // before any NVC1 command is recorded.
            write32(packet + 12, static_cast<std::uint32_t>(DestinationGuestVa + CopyBytes - 1));
            write32(packet + 16, static_cast<std::uint32_t>((DestinationGuestVa + CopyBytes - 1) >> 32));
            write32(packet + 20, 2);
            bool mappingBoundaryRejected = false;
            try {
                processor.record(stream, commandList.Get(), states);
            } catch (const std::out_of_range&) {
                mappingBoundaryRejected = true;
            }
            if (!mappingBoundaryRejected)
                throw std::runtime_error("NVC1 VA-copy accepted an access crossing the guest mapping boundary.");

            write32(packet + 12, static_cast<std::uint32_t>(DestinationGuestVa));
            write32(packet + 16, static_cast<std::uint32_t>(DestinationGuestVa >> 32));
            write32(packet + 20, CopyBytes);
            processor.record(stream, commandList.Get(), states);
            states.transitionAll(commandList.Get(), destination.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE);
            commandList->CopyBufferRegion(readback.Get(), 0, destination.Get(), 0, CopyBytes);
            hr = commandList->Close();
            if (FAILED(hr)) throw std::runtime_error("NVC1 CopyBuffer smoke command-list close failed.");

            ID3D12CommandList* lists[] = {commandList.Get()};
            const auto fence = context.submit(lists, 1);
            context.wait(fence);

            void* readbackData = nullptr;
            D3D12_RANGE readRange{0, CopyBytes};
            hr = readback->Map(0, &readRange, &readbackData);
            if (FAILED(hr) || !readbackData)
                throw std::runtime_error("NVC1 CopyBuffer smoke readback map failed.");
            const bool matches = std::memcmp(readbackData, expected.data(), expected.size()) == 0;
            D3D12_RANGE noWrite{0, 0};
            readback->Unmap(0, &noWrite);
            if (!matches)
                throw std::runtime_error("NVC1 CopyBuffer GPU readback did not match the uploaded source bytes.");

            std::cout << "NVC1 64-bit guest VA copy -> D3D12 CopyBufferRegion -> GPU readback: "
                      << CopyBytes << " bytes verified\n";
        } else if (tiledVolumeLayoutMode) {
            HRESULT hr = S_OK;
            nullvi::GpuCommandContext tiledContext;
            tiledContext.initialize(gpu.device(), D3D12_COMMAND_LIST_TYPE_DIRECT);
            Microsoft::WRL::ComPtr<ID3D12CommandQueue> queue =
                tiledContext.queue().queue();

            constexpr std::uint32_t TileCapacity = 8;
            nullvi::TiledResourceManager tiled(
                gpu.device(), gpu.adapter(), queue.Get(), TileCapacity,
                &tiledContext.queue());
            constexpr std::uint64_t TextureId = 2001;
            constexpr std::uint32_t Width = 128;
            constexpr std::uint32_t Height = 128;
            constexpr std::uint32_t Depth = 64;
            const auto info = tiled.createTexture3D(
                TextureId, Width, Height, Depth,
                DXGI_FORMAT_R8G8B8A8_UNORM);
            const std::uint64_t gridTiles =
                static_cast<std::uint64_t>(info.tilesWide) *
                info.tilesHigh * info.tilesDeep;
            if (info.dimension != nullvi::TiledTextureDimension::Texture3D ||
                info.width != Width || info.height != Height ||
                info.depth != Depth || info.tileWidthTexels == 0 ||
                info.tileHeightTexels == 0 || info.tileDepthTexels == 0 ||
                info.tilesWide == 0 || info.tilesHigh == 0 ||
                info.tilesDeep == 0 || gridTiles != info.totalTiles) {
                throw std::runtime_error(
                    "D3D12 returned inconsistent volume tiled-resource layout metadata.");
            }

            const auto volume = tiled.texture(TextureId);
            const auto volumeDesc = volume->GetDesc();
            if (volumeDesc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE3D ||
                volumeDesc.Width != Width || volumeDesc.Height != Height ||
                volumeDesc.DepthOrArraySize != Depth ||
                volumeDesc.MipLevels != 1 ||
                volumeDesc.Layout != D3D12_TEXTURE_LAYOUT_64KB_UNDEFINED_SWIZZLE) {
                throw std::runtime_error(
                    "Reserved Texture3D resource descriptor differs from the requested volume.");
            }

            // The legacy 2D entry point must reject a volume instead of
            // silently aliasing every Z slice onto the same XY plane.
            bool twoDimensionalMappingRejected = false;
            try {
                (void)tiled.mapTile(TextureId, 0, 0);
            } catch (const std::invalid_argument&) {
                twoDimensionalMappingRejected = true;
            }
            if (!twoDimensionalMappingRejected || tiled.stats().mappedTiles != 0 ||
                tiled.stats().freeTiles != TileCapacity) {
                throw std::runtime_error(
                    "The 2D tile mapping API accepted a Texture3D resource or changed pool accounting.");
            }

            const std::uint32_t testTileZ = info.tilesDeep > 1 ? 1u : 0u;
            bool invalidZRejected = false;
            try {
                (void)tiled.mapTile3D(
                    TextureId, 0, 0, info.tilesDeep);
            } catch (const std::out_of_range&) {
                invalidZRejected = true;
            }
            if (!invalidZRejected || tiled.stats().mappedTiles != 0 ||
                tiled.stats().freeTiles != TileCapacity) {
                throw std::runtime_error(
                    "Texture3D mapping accepted an out-of-range Z tile or changed pool accounting.");
            }

            // Map the same XY address in Z=0 and (when available) Z=1.
            // Both must remain independent logical tiles with distinct slots.
            const auto mappedBaseZ = tiled.mapTile3D(TextureId, 0, 0, 0);
            const auto mapped3D = testTileZ == 0
                ? mappedBaseZ
                : tiled.mapTile3D(TextureId, 0, 0, testTileZ);
            const std::uint32_t expectedMappedTiles =
                testTileZ == 0 ? 1u : 2u;
            auto mappedStats = tiled.stats();
            if (mappedStats.mappedTiles != expectedMappedTiles ||
                mappedStats.mappedTexture3DTiles != expectedMappedTiles ||
                mappedStats.mappedTexture2DTiles != 0 ||
                mappedStats.liveTexture3D != 1 ||
                mappedStats.liveTexture2D != 0 ||
                mappedStats.freeTiles != TileCapacity - expectedMappedTiles ||
                mapped3D.physicalTile >= TileCapacity ||
                (testTileZ != 0 &&
                 mapped3D.physicalTile == mappedBaseZ.physicalTile)) {
                throw std::runtime_error(
                    "Texture3D XYZ mapping aliased different Z coordinates or corrupted tile-pool accounting.");
            }
            tiled.setTile3DPriority(TextureId, 0, 0, 0, 3);
            tiled.setTile3DPriority(TextureId, 0, 0, testTileZ, 3);
            if (!tiled.waitForFence(mapped3D.mappingFenceValue, 30000)) {
                throw std::runtime_error(
                    "Timed out waiting for the Texture3D XYZ tile mapping update.");
            }

            constexpr UINT64 VolumeTileBytes =
                D3D12_TILED_RESOURCE_TILE_SIZE_IN_BYTES;
            auto createVolumeTileBuffer = [&](D3D12_HEAP_TYPE heapType,
                                               D3D12_RESOURCE_STATES initialState) {
                D3D12_HEAP_PROPERTIES heap{};
                heap.Type = heapType;
                heap.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
                heap.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
                heap.CreationNodeMask = 1;
                heap.VisibleNodeMask = 1;

                D3D12_RESOURCE_DESC desc{};
                desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
                desc.Width = VolumeTileBytes;
                desc.Height = 1;
                desc.DepthOrArraySize = 1;
                desc.MipLevels = 1;
                desc.Format = DXGI_FORMAT_UNKNOWN;
                desc.SampleDesc.Count = 1;
                desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

                Microsoft::WRL::ComPtr<ID3D12Resource> buffer;
                const HRESULT createHr = gpu.device()->CreateCommittedResource(
                    &heap, D3D12_HEAP_FLAG_NONE, &desc, initialState, nullptr,
                    IID_PPV_ARGS(&buffer));
                if (FAILED(createHr)) {
                    throw std::runtime_error(
                        "Failed to allocate a linear buffer for Texture3D CopyTiles.");
                }
                return buffer;
            };

            auto volumeUpload = createVolumeTileBuffer(
                D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
            auto volumeReadback = createVolumeTileBuffer(
                D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
            std::vector<std::uint8_t> expectedVolumeTile(
                static_cast<std::size_t>(VolumeTileBytes));
            for (std::size_t i = 0; i < expectedVolumeTile.size(); ++i) {
                expectedVolumeTile[i] =
                    static_cast<std::uint8_t>((i * 29u + 7u) & 0xffu);
            }

            void* volumeUploadMemory = nullptr;
            const D3D12_RANGE noVolumeUploadRead{0, 0};
            hr = volumeUpload->Map(
                0, &noVolumeUploadRead, &volumeUploadMemory);
            if (FAILED(hr) || !volumeUploadMemory) {
                throw std::runtime_error(
                    "Failed to map the Texture3D CopyTiles upload buffer.");
            }
            std::memcpy(
                volumeUploadMemory, expectedVolumeTile.data(),
                expectedVolumeTile.size());
            const D3D12_RANGE volumeUploadWritten{
                0, static_cast<SIZE_T>(VolumeTileBytes)};
            volumeUpload->Unmap(0, &volumeUploadWritten);

            Microsoft::WRL::ComPtr<ID3D12CommandAllocator> volumeCopyAllocator;
            hr = gpu.device()->CreateCommandAllocator(
                D3D12_COMMAND_LIST_TYPE_DIRECT,
                IID_PPV_ARGS(&volumeCopyAllocator));
            if (FAILED(hr)) {
                throw std::runtime_error(
                    "Failed to create the Texture3D CopyTiles command allocator.");
            }
            Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> volumeCopyList;
            hr = gpu.device()->CreateCommandList(
                0, D3D12_COMMAND_LIST_TYPE_DIRECT,
                volumeCopyAllocator.Get(), nullptr,
                IID_PPV_ARGS(&volumeCopyList));
            if (FAILED(hr)) {
                throw std::runtime_error(
                    "Failed to create the Texture3D CopyTiles command list.");
            }

            D3D12_RESOURCE_BARRIER volumeBarrier{};
            volumeBarrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            volumeBarrier.Transition.pResource = volume.Get();
            volumeBarrier.Transition.Subresource =
                D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            volumeBarrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON;
            volumeBarrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
            volumeCopyList->ResourceBarrier(1, &volumeBarrier);
            tiled.copyTile3DFromBuffer(
                volumeCopyList.Get(), TextureId, 0, 0, testTileZ,
                volumeUpload.Get(), 0);

            volumeBarrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
            volumeBarrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
            volumeCopyList->ResourceBarrier(1, &volumeBarrier);
            tiled.copyTile3DToBuffer(
                volumeCopyList.Get(), TextureId, 0, 0, testTileZ,
                volumeReadback.Get(), 0);

            hr = volumeCopyList->Close();
            if (FAILED(hr)) {
                throw std::runtime_error(
                    "Failed to close the Texture3D CopyTiles command list.");
            }
            ID3D12CommandList* volumeCopyLists[] = {volumeCopyList.Get()};
            const auto submittedVolumeCopy =
                tiledContext.submit(volumeCopyLists, 1);
            if (!tiledContext.queue().isSubmitted(submittedVolumeCopy)) {
                throw std::runtime_error(
                    "Texture3D CopyTiles command list was not submitted on the manager queue.");
            }
            const auto volumeCopyFence = tiled.signalQueueWork();
            if (!tiled.waitForFence(volumeCopyFence, 30000)) {
                throw std::runtime_error(
                    "Timed out waiting for the Texture3D CopyTiles round trip.");
            }

            void* volumeReadbackMemory = nullptr;
            const D3D12_RANGE volumeReadbackRange{
                0, static_cast<SIZE_T>(VolumeTileBytes)};
            hr = volumeReadback->Map(
                0, &volumeReadbackRange, &volumeReadbackMemory);
            if (FAILED(hr) || !volumeReadbackMemory) {
                throw std::runtime_error(
                    "Failed to map the Texture3D CopyTiles readback buffer.");
            }
            const bool volumeTileMatches =
                std::memcmp(volumeReadbackMemory, expectedVolumeTile.data(),
                            expectedVolumeTile.size()) == 0;
            const D3D12_RANGE noVolumeReadbackWrite{0, 0};
            volumeReadback->Unmap(0, &noVolumeReadbackWrite);
            if (!volumeTileMatches) {
                throw std::runtime_error(
                    "Texture3D CopyTiles upload/readback data did not match.");
            }
            if (testTileZ != 0) {
                // Make Z=0 the older eligible mapping, then make Z=1 newer.
                // Local LRU eviction must unmap only the older Z coordinate.
                tiled.markTile3DUsed(
                    TextureId, 0, 0, 0, volumeCopyFence);
                tiled.markTile3DUsed(
                    TextureId, 0, 0, testTileZ, volumeCopyFence);
                const auto eviction =
                    tiled.evictLeastRecentlyUsed(TextureId, 1, 3);
                if (eviction.tilesEvicted != 1 ||
                    !tiled.waitForFence(eviction.mappingFenceValue, 30000)) {
                    throw std::runtime_error(
                        "Texture3D LRU eviction did not retire one eligible XYZ tile.");
                }
                (void)tiled.collectCompleted();
                const auto evictionStats = tiled.stats();
                if (evictionStats.mappedTiles != 1 ||
                    evictionStats.freeTiles != TileCapacity - 1 ||
                    evictionStats.pendingTileReleases != 0) {
                    throw std::runtime_error(
                        "Texture3D LRU eviction corrupted tile-pool accounting.");
                }

                bool olderZWasEvicted = false;
                try {
                    tiled.setTile3DPriority(TextureId, 0, 0, 0, 3);
                } catch (const std::out_of_range&) {
                    olderZWasEvicted = true;
                }
                if (!olderZWasEvicted) {
                    throw std::runtime_error(
                        "Texture3D LRU eviction removed the wrong Z coordinate.");
                }
                tiled.setTile3DPriority(
                    TextureId, 0, 0, testTileZ, 3);
            } else {
                tiled.markTile3DUsed(
                    TextureId, 0, 0, testTileZ, volumeCopyFence);
            }

            const auto unmapFence = tiled.unmapTile3D(
                TextureId, 0, 0, testTileZ);
            if (!tiled.waitForFence(unmapFence, 30000)) {
                throw std::runtime_error(
                    "Timed out waiting for the Texture3D XYZ tile unmap update.");
            }
            (void)tiled.collectCompleted();

            if (info.tilesDeep > 1) {
                // Exercise the global eviction path with two logical tiles
                // that share XY but occupy different Z coordinates.
                const auto globalZ0 =
                    tiled.mapTile3D(TextureId, 0, 0, 0);
                const auto globalZ1 =
                    tiled.mapTile3D(TextureId, 0, 0, 1);
                if (globalZ0.physicalTile == globalZ1.physicalTile) {
                    throw std::runtime_error(
                        "Global LRU test mapped two Z coordinates to the same physical tile.");
                }
                tiled.setTile3DPriority(TextureId, 0, 0, 0, 2);
                tiled.setTile3DPriority(TextureId, 0, 0, 1, 2);
                if (!tiled.waitForFence(globalZ1.mappingFenceValue, 30000)) {
                    throw std::runtime_error(
                        "Timed out waiting for Texture3D global LRU test mappings.");
                }
                tiled.markTile3DUsed(
                    TextureId, 0, 0, 0, globalZ1.mappingFenceValue);
                tiled.markTile3DUsed(
                    TextureId, 0, 0, 1, globalZ1.mappingFenceValue);
                const auto globalEviction =
                    tiled.evictLeastRecentlyUsed(1, 2);
                if (globalEviction.tilesEvicted != 1 ||
                    !tiled.waitForFence(
                        globalEviction.mappingFenceValue, 30000)) {
                    throw std::runtime_error(
                        "Global Texture3D LRU eviction did not retire exactly one XYZ tile.");
                }
                (void)tiled.collectCompleted();

                bool globalZ0WasEvicted = false;
                try {
                    tiled.setTile3DPriority(TextureId, 0, 0, 0, 2);
                } catch (const std::out_of_range&) {
                    globalZ0WasEvicted = true;
                }
                if (!globalZ0WasEvicted) {
                    throw std::runtime_error(
                        "Global Texture3D LRU eviction removed the wrong Z coordinate.");
                }
                tiled.setTile3DPriority(TextureId, 0, 0, 1, 2);
                const auto globalZ1Unmap =
                    tiled.unmapTile3D(TextureId, 0, 0, 1);
                if (!tiled.waitForFence(globalZ1Unmap, 30000)) {
                    throw std::runtime_error(
                        "Timed out unmapping the retained global-LRU Z tile.");
                }
                (void)tiled.collectCompleted();
            }

            const std::uint32_t boxWidth =
                std::min<std::uint32_t>(2, info.tilesWide);
            const std::uint32_t boxHeight =
                std::min<std::uint32_t>(2, info.tilesHigh);
            const std::uint32_t boxDepth =
                std::min<std::uint32_t>(2, info.tilesDeep);
            const std::uint32_t boxTileCount =
                boxWidth * boxHeight * boxDepth;
            bool invalidBoxZRejected = false;
            try {
                (void)tiled.mapTileBox3D(
                    TextureId, 0, 0, info.tilesDeep, 1, 1, 1);
            } catch (const std::out_of_range&) {
                invalidBoxZRejected = true;
            }
            const auto beforeBoxMapStats = tiled.stats();
            if (!invalidBoxZRejected ||
                beforeBoxMapStats.mappedTiles != 0 ||
                beforeBoxMapStats.freeTiles != TileCapacity) {
                throw std::runtime_error(
                    "Texture3D box mapping accepted an out-of-range Z region or changed pool accounting.");
            }

            const std::uint32_t capacityTestDepth =
                std::min<std::uint32_t>(3, info.tilesDeep);
            const std::uint64_t capacityTestTiles =
                static_cast<std::uint64_t>(boxWidth) *
                boxHeight * capacityTestDepth;
            if (capacityTestDepth != 0 &&
                capacityTestTiles > TileCapacity) {
                bool insufficientPoolRejected = false;
                try {
                    (void)tiled.mapTileBox3D(
                        TextureId, 0, 0, 0,
                        boxWidth, boxHeight, capacityTestDepth);
                } catch (const std::runtime_error&) {
                    insufficientPoolRejected = true;
                }
                const auto afterCapacityRejection = tiled.stats();
                if (!insufficientPoolRejected ||
                    afterCapacityRejection.mappedTiles != 0 ||
                    afterCapacityRejection.freeTiles != TileCapacity) {
                    throw std::runtime_error(
                        "Texture3D box mapping partially allocated tiles when the physical pool was insufficient.");
                }
            }

            const auto boxMap = tiled.mapTileBox3D(
                TextureId, 0, 0, 0, boxWidth, boxHeight, boxDepth);
            if (boxMap.physicalTiles.size() != boxTileCount) {
                throw std::runtime_error(
                    "Texture3D box mapping returned the wrong number of physical tile slots.");
            }
            for (std::size_t i = 0; i < boxMap.physicalTiles.size(); ++i) {
                for (std::size_t j = i + 1;
                     j < boxMap.physicalTiles.size(); ++j) {
                    if (boxMap.physicalTiles[i] == boxMap.physicalTiles[j]) {
                        throw std::runtime_error(
                            "Texture3D box mapping assigned one physical slot to multiple logical tiles.");
                    }
                }
            }
            const auto boxStats = tiled.stats();
            if (boxStats.mappedTiles != boxTileCount ||
                boxStats.mappedTexture3DTiles != boxTileCount ||
                boxStats.mappedTexture2DTiles != 0 ||
                boxStats.freeTiles != TileCapacity - boxTileCount) {
                throw std::runtime_error(
                    "Texture3D box mapping corrupted tile-pool accounting.");
            }

            bool duplicateBoxRejected = false;
            try {
                (void)tiled.mapTileBox3D(
                    TextureId, 0, 0, 0, boxWidth, boxHeight, boxDepth);
            } catch (const std::exception&) {
                duplicateBoxRejected = true;
            }
            const auto afterDuplicateBoxStats = tiled.stats();
            if (!duplicateBoxRejected ||
                afterDuplicateBoxStats.mappedTiles != boxTileCount ||
                afterDuplicateBoxStats.freeTiles != TileCapacity - boxTileCount) {
                throw std::runtime_error(
                    "Overlapping Texture3D box mapping changed allocator state.");
            }

            bool boxOverlapRejected = false;
            try {
                (void)tiled.mapTile3D(TextureId, 0, 0, 0);
            } catch (const std::exception&) {
                boxOverlapRejected = true;
            }
            if (!boxOverlapRejected ||
                tiled.stats().mappedTiles != boxTileCount ||
                tiled.stats().freeTiles != TileCapacity - boxTileCount) {
                throw std::runtime_error(
                    "Texture3D individual mapping accepted a tile already owned by a mapped box.");
            }

            if (!tiled.waitForFence(boxMap.mappingFenceValue, 30000)) {
                throw std::runtime_error(
                    "Timed out waiting for the Texture3D box mapping update.");
            }
            const std::uint64_t boxBufferBytes =
                static_cast<std::uint64_t>(boxTileCount) * VolumeTileBytes;
            auto createVolumeBoxBuffer = [&](D3D12_HEAP_TYPE heapType,
                                              D3D12_RESOURCE_STATES initialState) {
                D3D12_HEAP_PROPERTIES heap{};
                heap.Type = heapType;
                heap.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
                heap.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
                heap.CreationNodeMask = 1;
                heap.VisibleNodeMask = 1;

                D3D12_RESOURCE_DESC desc{};
                desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
                desc.Width = boxBufferBytes;
                desc.Height = 1;
                desc.DepthOrArraySize = 1;
                desc.MipLevels = 1;
                desc.Format = DXGI_FORMAT_UNKNOWN;
                desc.SampleDesc.Count = 1;
                desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

                Microsoft::WRL::ComPtr<ID3D12Resource> buffer;
                const HRESULT createHr = gpu.device()->CreateCommittedResource(
                    &heap, D3D12_HEAP_FLAG_NONE, &desc, initialState, nullptr,
                    IID_PPV_ARGS(&buffer));
                if (FAILED(createHr)) {
                    throw std::runtime_error(
                        "Failed to allocate a linear buffer for Texture3D box CopyTiles.");
                }
                return buffer;
            };

            auto volumeBoxUpload = createVolumeBoxBuffer(
                D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
            auto volumeBoxReadback = createVolumeBoxBuffer(
                D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
            std::vector<std::uint8_t> expectedVolumeBox(
                static_cast<std::size_t>(boxBufferBytes));
            for (std::size_t i = 0; i < expectedVolumeBox.size(); ++i) {
                expectedVolumeBox[i] =
                    static_cast<std::uint8_t>((i * 13u + 0x5bu) & 0xffu);
            }

            void* volumeBoxUploadMemory = nullptr;
            const D3D12_RANGE noVolumeBoxUploadRead{0, 0};
            hr = volumeBoxUpload->Map(
                0, &noVolumeBoxUploadRead, &volumeBoxUploadMemory);
            if (FAILED(hr) || !volumeBoxUploadMemory) {
                throw std::runtime_error(
                    "Failed to map the Texture3D box CopyTiles upload buffer.");
            }
            std::memcpy(
                volumeBoxUploadMemory, expectedVolumeBox.data(),
                expectedVolumeBox.size());
            const D3D12_RANGE volumeBoxUploadWritten{
                0, static_cast<SIZE_T>(boxBufferBytes)};
            volumeBoxUpload->Unmap(0, &volumeBoxUploadWritten);

            Microsoft::WRL::ComPtr<ID3D12CommandAllocator> volumeBoxAllocator;
            hr = gpu.device()->CreateCommandAllocator(
                D3D12_COMMAND_LIST_TYPE_DIRECT,
                IID_PPV_ARGS(&volumeBoxAllocator));
            if (FAILED(hr)) {
                throw std::runtime_error(
                    "Failed to create the Texture3D box CopyTiles command allocator.");
            }
            Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> volumeBoxList;
            hr = gpu.device()->CreateCommandList(
                0, D3D12_COMMAND_LIST_TYPE_DIRECT,
                volumeBoxAllocator.Get(), nullptr,
                IID_PPV_ARGS(&volumeBoxList));
            if (FAILED(hr)) {
                throw std::runtime_error(
                    "Failed to create the Texture3D box CopyTiles command list.");
            }

            if (boxTileCount > 1) {
                bool undersizedBoxBufferRejected = false;
                try {
                    tiled.copyTileBox3DFromBuffer(
                        volumeBoxList.Get(), TextureId, 0, 0, 0,
                        boxWidth, boxHeight, boxDepth, volumeUpload.Get(), 0);
                } catch (const std::out_of_range&) {
                    undersizedBoxBufferRejected = true;
                }
                if (!undersizedBoxBufferRejected) {
                    throw std::runtime_error(
                        "Texture3D box CopyTiles accepted a buffer smaller than the requested tile region.");
                }
            }

            volumeBarrier.Transition.StateBefore =
                D3D12_RESOURCE_STATE_COPY_SOURCE;
            volumeBarrier.Transition.StateAfter =
                D3D12_RESOURCE_STATE_COPY_DEST;
            volumeBoxList->ResourceBarrier(1, &volumeBarrier);
            tiled.copyTileBox3DFromBuffer(
                volumeBoxList.Get(), TextureId, 0, 0, 0,
                boxWidth, boxHeight, boxDepth, volumeBoxUpload.Get(), 0);

            volumeBarrier.Transition.StateBefore =
                D3D12_RESOURCE_STATE_COPY_DEST;
            volumeBarrier.Transition.StateAfter =
                D3D12_RESOURCE_STATE_COPY_SOURCE;
            volumeBoxList->ResourceBarrier(1, &volumeBarrier);
            tiled.copyTileBox3DToBuffer(
                volumeBoxList.Get(), TextureId, 0, 0, 0,
                boxWidth, boxHeight, boxDepth, volumeBoxReadback.Get(), 0);

            hr = volumeBoxList->Close();
            if (FAILED(hr)) {
                throw std::runtime_error(
                    "Failed to close the Texture3D box CopyTiles command list.");
            }
            ID3D12CommandList* volumeBoxLists[] = {volumeBoxList.Get()};
            const auto submittedVolumeBox =
                tiledContext.submit(volumeBoxLists, 1);
            if (!tiledContext.queue().isSubmitted(submittedVolumeBox)) {
                throw std::runtime_error(
                    "Texture3D box CopyTiles command list was not submitted on the manager queue.");
            }
            const auto volumeBoxFence = tiled.signalQueueWork();
            if (!tiled.waitForFence(volumeBoxFence, 30000)) {
                throw std::runtime_error(
                    "Timed out waiting for the Texture3D box CopyTiles round trip.");
            }

            void* volumeBoxReadbackMemory = nullptr;
            const D3D12_RANGE volumeBoxReadbackRange{
                0, static_cast<SIZE_T>(boxBufferBytes)};
            hr = volumeBoxReadback->Map(
                0, &volumeBoxReadbackRange, &volumeBoxReadbackMemory);
            if (FAILED(hr) || !volumeBoxReadbackMemory) {
                throw std::runtime_error(
                    "Failed to map the Texture3D box CopyTiles readback buffer.");
            }
            const bool volumeBoxMatches =
                std::memcmp(volumeBoxReadbackMemory, expectedVolumeBox.data(),
                            expectedVolumeBox.size()) == 0;
            const D3D12_RANGE noVolumeBoxReadbackWrite{0, 0};
            volumeBoxReadback->Unmap(0, &noVolumeBoxReadbackWrite);
            if (!volumeBoxMatches) {
                throw std::runtime_error(
                    "Texture3D box CopyTiles upload/readback data did not match.");
            }

            const auto unmapBoxFence = tiled.unmapTileBox3D(
                TextureId, 0, 0, 0, boxWidth, boxHeight, boxDepth);
            if (!tiled.waitForFence(unmapBoxFence, 30000)) {
                throw std::runtime_error(
                    "Timed out waiting for the Texture3D box unmap update.");
            }
            (void)tiled.collectCompleted();
            const auto postBoxStats = tiled.stats();
            if (postBoxStats.mappedTiles != 0 ||
                postBoxStats.mappedTexture3DTiles != 0 ||
                postBoxStats.mappedTexture2DTiles != 0 ||
                postBoxStats.freeTiles != TileCapacity ||
                postBoxStats.pendingTileReleases != 0) {
                throw std::runtime_error(
                    "Texture3D box unmap did not restore the physical tile pool.");
            }

            // Leave one non-zero-Z tile mapped so destroyTexture itself
            // must issue the final XYZ NULL mapping and defer its slot release.
            const std::uint32_t destroyTileZ = info.tilesDeep - 1;
            const auto destroyMapping = tiled.mapTile3D(
                TextureId, 0, 0, destroyTileZ);
            if (!tiled.waitForFence(
                    destroyMapping.mappingFenceValue, 30000)) {
                throw std::runtime_error(
                    "Timed out waiting for the Texture3D destroy-cleanup test mapping.");
            }

            const auto destroyFence = tiled.destroyTexture(TextureId);
            if (!tiled.waitForFence(destroyFence, 30000)) {
                throw std::runtime_error(
                    "Timed out retiring the reserved Texture3D layout probe.");
            }
            (void)tiled.collectCompleted();
            const auto finalStats = tiled.stats();
            if (finalStats.liveTextures != 0 ||
                finalStats.liveTexture2D != 0 ||
                finalStats.liveTexture3D != 0 ||
                finalStats.mappedTiles != 0 ||
                finalStats.mappedTexture2DTiles != 0 ||
                finalStats.mappedTexture3DTiles != 0 ||
                finalStats.pendingTileReleases != 0 ||
                finalStats.freeTiles != TileCapacity) {
                throw std::runtime_error(
                    "Texture3D layout probe did not return the tile manager to its initial state.");
            }

            std::cout << "D3D12 Tier 3 volume tiled-resource layout: "
                      << Width << "x" << Height << "x" << Depth
                      << "; tile shape " << info.tileWidthTexels << "x"
                      << info.tileHeightTexels << "x" << info.tileDepthTexels
                      << "; tile grid " << info.tilesWide << "x"
                      << info.tilesHigh << "x" << info.tilesDeep
                      << "; " << info.totalTiles
                      << " logical tiles; XYZ map/copy, local+global LRU, and batched boxes: OK\n";
        } else if (tiledResourceMode) {
            HRESULT hr = S_OK;
            nullvi::GpuCommandContext tiledContext;
            tiledContext.initialize(gpu.device(), D3D12_COMMAND_LIST_TYPE_DIRECT);
            Microsoft::WRL::ComPtr<ID3D12CommandQueue> queue =
                tiledContext.queue().queue();

            constexpr std::uint32_t TileCapacity = 8;
            nullvi::TiledResourceManager tiled(
                gpu.device(), gpu.adapter(), queue.Get(), TileCapacity,
                &tiledContext.queue());
            const auto info = tiled.createTexture2D(
                1001, 512, 512, DXGI_FORMAT_R8G8B8A8_UNORM);
            {
                nullvi::GuestDescriptorTable guestTextureDescriptors;
                auto reservedTexture = tiled.texture(1001);
                guestTextureDescriptors.registerTexture2D(1002, reservedTexture.Get());
                nullvi::DescriptorHeapArena textureSrvHeap(
                    gpu.device(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 4, false);

                std::array<std::byte, nullvi::GuestDescriptorBytes> textureSrvWire{};
                put32(textureSrvWire, 0, nullvi::GuestDescriptorMagic);
                put16(textureSrvWire, 4, 1);
                textureSrvWire[6] = static_cast<std::byte>(
                    static_cast<std::uint8_t>(nullvi::GuestDescriptorKind::SrvTexture2D));
                textureSrvWire[7] = static_cast<std::byte>(2);
                put32(textureSrvWire, 8, static_cast<std::uint32_t>(DXGI_FORMAT_R8G8B8A8_UNORM));
                put32(textureSrvWire, 12, 1002);
                put32(textureSrvWire, 16, 0);
                put32(textureSrvWire, 20, 1);
                put32(textureSrvWire, 24, 0);

                auto textureSrv = guestTextureDescriptors.createTexture2DSrv(
                    textureSrvWire, textureSrvHeap);
                if (!textureSrv || textureSrvHeap.liveCount() != 1) {
                    throw std::runtime_error("Guest texture descriptor did not create a host D3D12 SRV.");
                }

                auto wrongFormat = textureSrvWire;
                put32(wrongFormat, 8, static_cast<std::uint32_t>(DXGI_FORMAT_B8G8R8A8_UNORM));
                bool formatMismatchRejected = false;
                try {
                    (void)guestTextureDescriptors.createTexture2DSrv(
                        wrongFormat, textureSrvHeap);
                } catch (const std::exception&) {
                    formatMismatchRejected = true;
                }
                if (!formatMismatchRejected || textureSrvHeap.liveCount() != 1) {
                    throw std::runtime_error("Guest texture descriptor accepted a mismatched resource format.");
                }

                auto badMipRange = textureSrvWire;
                put32(badMipRange, 16, 1);
                bool mipRangeRejected = false;
                try {
                    (void)guestTextureDescriptors.createTexture2DSrv(
                        badMipRange, textureSrvHeap);
                } catch (const std::exception&) {
                    mipRangeRejected = true;
                }
                if (!mipRangeRejected || textureSrvHeap.liveCount() != 1) {
                    throw std::runtime_error("Guest texture descriptor accepted an out-of-range mip selection.");
                }

                if (!guestTextureDescriptors.unregisterResource(1002) ||
                    guestTextureDescriptors.resourceCount() != 0) {
                    throw std::runtime_error("Guest tiled texture descriptor resource was not unregistered cleanly.");
                }
            }
            nullvi::ResidencyManager tileResidency(
                gpu.device(), gpu.adapter(), 75);
            const auto tileHeapBytes = tiled.stats().heapBytes;
            tileResidency.registerPageable(
                9001, tiled.pageableHeap(), tileHeapBytes, 10, true);
            if (info.totalTiles == 0 || info.tilesWide < 3 ||
                info.tilesHigh == 0 || info.tileWidthTexels == 0 ||
                info.tileHeightTexels == 0) {
                throw std::runtime_error("Tiled texture returned invalid tile-grid metadata.");
            }

            const auto batchMap = tiled.mapTileRect(1001, 0, 0, 2, 1);
            if (batchMap.physicalTiles.size() != 2 ||
                batchMap.physicalTiles[0] == batchMap.physicalTiles[1]) {
                throw std::runtime_error("Tile rectangle mapping did not return two unique physical slots.");
            }
            tileResidency.markUsed(9001, tiled.mappingFence(), batchMap.mappingFenceValue);
            bool overlappingBatchRejected = false;
            try {
                (void)tiled.mapTileRect(1001, 1, 0, 2, 1);
            } catch (const std::exception&) {
                overlappingBatchRejected = true;
            }
            const auto afterOverlapCheck = tiled.stats();
            if (!overlappingBatchRejected ||
                afterOverlapCheck.freeTiles != TileCapacity - 2 ||
                afterOverlapCheck.mappedTiles != 2 ||
                afterOverlapCheck.liveTexture2D != 1 ||
                afterOverlapCheck.liveTexture3D != 0 ||
                afterOverlapCheck.mappedTexture2DTiles != 2 ||
                afterOverlapCheck.mappedTexture3DTiles != 0) {
                throw std::runtime_error("Overlapping batch tile mapping changed allocator state.");
            }
            bool oversizedMapHeightRejected = false;
            try {
                (void)tiled.mapTileRect(1001, 0, 0, 1, 65536);
            } catch (const std::exception&) {
                oversizedMapHeightRejected = true;
            }
            if (!oversizedMapHeightRejected ||
                tiled.stats().mappedTiles != 2 ||
                tiled.stats().freeTiles != TileCapacity - 2) {
                throw std::runtime_error("Oversized batch-map height changed tile allocator state.");
            }

            constexpr UINT64 TileBytes = D3D12_TILED_RESOURCE_TILE_SIZE_IN_BYTES;
            constexpr UINT64 TileRegionBytes = TileBytes * 2;
            D3D12_RESOURCE_DESC tileBufferDesc{};
            tileBufferDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            tileBufferDesc.Width = TileRegionBytes;
            tileBufferDesc.Height = 1;
            tileBufferDesc.DepthOrArraySize = 1;
            tileBufferDesc.MipLevels = 1;
            tileBufferDesc.Format = DXGI_FORMAT_UNKNOWN;
            tileBufferDesc.SampleDesc.Count = 1;
            tileBufferDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

            D3D12_HEAP_PROPERTIES uploadProperties{};
            uploadProperties.Type = D3D12_HEAP_TYPE_UPLOAD;
            uploadProperties.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
            uploadProperties.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
            uploadProperties.CreationNodeMask = 1;
            uploadProperties.VisibleNodeMask = 1;
            Microsoft::WRL::ComPtr<ID3D12Resource> uploadBuffer;
            hr = gpu.device()->CreateCommittedResource(
                &uploadProperties, D3D12_HEAP_FLAG_NONE, &tileBufferDesc,
                D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                IID_PPV_ARGS(&uploadBuffer));
            if (FAILED(hr)) {
                throw std::runtime_error("CreateCommittedResource failed for tile upload buffer.");
            }

            D3D12_HEAP_PROPERTIES readbackProperties{};
            readbackProperties.Type = D3D12_HEAP_TYPE_READBACK;
            readbackProperties.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
            readbackProperties.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
            readbackProperties.CreationNodeMask = 1;
            readbackProperties.VisibleNodeMask = 1;
            Microsoft::WRL::ComPtr<ID3D12Resource> readbackBuffer;
            hr = gpu.device()->CreateCommittedResource(
                &readbackProperties, D3D12_HEAP_FLAG_NONE, &tileBufferDesc,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                IID_PPV_ARGS(&readbackBuffer));
            if (FAILED(hr)) {
                throw std::runtime_error("CreateCommittedResource failed for tile readback buffer.");
            }

            void* uploadMemory = nullptr;
            const D3D12_RANGE noUploadRead{0, 0};
            hr = uploadBuffer->Map(0, &noUploadRead, &uploadMemory);
            if (FAILED(hr) || !uploadMemory) {
                throw std::runtime_error("Map failed for tile upload buffer.");
            }
            auto* uploadBytes = static_cast<std::uint8_t*>(uploadMemory);
            for (UINT64 i = 0; i < TileRegionBytes; ++i) {
                uploadBytes[i] = static_cast<std::uint8_t>((i * 37u + 11u) & 0xffu);
            }
            const D3D12_RANGE uploadWritten{0, static_cast<SIZE_T>(TileRegionBytes)};
            uploadBuffer->Unmap(0, &uploadWritten);

            Microsoft::WRL::ComPtr<ID3D12CommandAllocator> tileAllocator;
            hr = gpu.device()->CreateCommandAllocator(
                D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&tileAllocator));
            if (FAILED(hr)) {
                throw std::runtime_error("CreateCommandAllocator failed for tiled-resource copy test.");
            }
            Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> tileCommandList;
            hr = gpu.device()->CreateCommandList(
                0, D3D12_COMMAND_LIST_TYPE_DIRECT, tileAllocator.Get(), nullptr,
                IID_PPV_ARGS(&tileCommandList));
            if (FAILED(hr)) {
                throw std::runtime_error("CreateCommandList failed for tiled-resource copy test.");
            }

            auto tiledTexture = tiled.texture(1001);
            bool oversizedCopyHeightRejected = false;
            try {
                tiled.copyTileRectFromBuffer(
                    tileCommandList.Get(), 1001, 0, 0, 1, 65536,
                    uploadBuffer.Get(), 0);
            } catch (const std::exception&) {
                oversizedCopyHeightRejected = true;
            }
            if (!oversizedCopyHeightRejected) {
                throw std::runtime_error("CopyTiles rectangle accepted a height beyond D3D12 tile-region limits.");
            }
            D3D12_RESOURCE_BARRIER textureBarrier{};
            textureBarrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            textureBarrier.Transition.pResource = tiledTexture.Get();
            textureBarrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            textureBarrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON;
            textureBarrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
            tileCommandList->ResourceBarrier(1, &textureBarrier);
            tiled.copyTileFromBuffer(
                tileCommandList.Get(), 1001, 0, 0, uploadBuffer.Get(), 0);
            tiled.copyTileRectFromBuffer(
                tileCommandList.Get(), 1001, 0, 0, 2, 1,
                uploadBuffer.Get(), 0);

            textureBarrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
            textureBarrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
            tileCommandList->ResourceBarrier(1, &textureBarrier);
            tiled.copyTileToBuffer(
                tileCommandList.Get(), 1001, 0, 0, readbackBuffer.Get(), 0);
            tiled.copyTileRectToBuffer(
                tileCommandList.Get(), 1001, 0, 0, 2, 1,
                readbackBuffer.Get(), 0);

            hr = tileCommandList->Close();
            if (FAILED(hr)) {
                throw std::runtime_error("Close failed for tiled-resource copy command list.");
            }
            ID3D12CommandList* tileLists[] = {tileCommandList.Get()};
            const auto submittedCopyFence = tiledContext.submit(tileLists, 1);
            if (!tiledContext.queue().isSubmitted(submittedCopyFence)) {
                throw std::runtime_error("Tiled copy submission was not recorded on the shared context queue.");
            }
            const auto copyFence = tiled.signalQueueWork();
            tiledContext.markResidencyUse(tileResidency, 9001, copyFence);
            if (!tiled.waitForFence(copyFence, 30000)) {
                throw std::runtime_error("Timed out waiting for CopyTiles upload/readback work.");
            }

            void* readbackMemory = nullptr;
            const D3D12_RANGE readbackRange{0, static_cast<SIZE_T>(TileRegionBytes)};
            hr = readbackBuffer->Map(0, &readbackRange, &readbackMemory);
            if (FAILED(hr) || !readbackMemory) {
                throw std::runtime_error("Map failed for tile readback buffer.");
            }
            const auto* readbackBytes = static_cast<const std::uint8_t*>(readbackMemory);
            for (UINT64 i = 0; i < TileRegionBytes; ++i) {
                const auto expected = static_cast<std::uint8_t>((i * 37u + 11u) & 0xffu);
                if (readbackBytes[i] != expected) {
                    const D3D12_RANGE noReadbackWrite{0, 0};
                    readbackBuffer->Unmap(0, &noReadbackWrite);
                    throw std::runtime_error("CopyTiles round-trip data mismatch.");
                }
            }
            const D3D12_RANGE noReadbackWrite{0, 0};
            readbackBuffer->Unmap(0, &noReadbackWrite);

            // Mark tile (0,0) as completed, then deliberately stall the DIRECT
            // queue before tile (1,0)'s last-use fence to test safe LRU eviction.
            tiled.setTilePriority(1001, 0, 0, 0);
            tiled.setTilePriority(1001, 1, 0, 5);
            tiledContext.markTileUse(tiled, 1001, 0, 0, copyFence);

            Microsoft::WRL::ComPtr<ID3D12Fence> residencyGate;
            hr = gpu.device()->CreateFence(
                0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&residencyGate));
            if (FAILED(hr)) {
                throw std::runtime_error("CreateFence failed for deterministic tile LRU test.");
            }
            hr = queue->Wait(residencyGate.Get(), 1);
            if (FAILED(hr)) {
                throw std::runtime_error("DIRECT queue Wait failed for deterministic tile LRU test.");
            }
            const auto blockedTileFence = tiled.signalQueueWork();
            tiledContext.markResidencyUse(tileResidency, 9001, blockedTileFence);
            tiledContext.markTileUse(tiled, 1001, 1, 0, blockedTileFence);

            const auto fenceProtectedEviction =
                tiled.evictLeastRecentlyUsed(1001, 2, 10);
            const auto afterFenceProtectedEviction = tiled.stats();
            if (fenceProtectedEviction.tilesEvicted != 1 ||
                fenceProtectedEviction.mappingFenceValue <= blockedTileFence ||
                afterFenceProtectedEviction.mappedTiles != 1 ||
                afterFenceProtectedEviction.pendingTileReleases != 1 ||
                afterFenceProtectedEviction.freeTiles != TileCapacity - 2) {
                throw std::runtime_error("Tile LRU eviction failed to protect the tile whose last-use fence is pending.");
            }

            hr = residencyGate->Signal(1);
            if (FAILED(hr)) {
                throw std::runtime_error("CPU fence signal failed for deterministic tile LRU test.");
            }
            if (!tiled.waitForFence(fenceProtectedEviction.mappingFenceValue, 30000) ||
                tiled.collectCompleted() != 1) {
                throw std::runtime_error("Fence-protected LRU tile was not reclaimed after the queue wait completed.");
            }

            const auto reused = tiled.mapTile(1001, 2, 0);
            tileResidency.markUsed(9001, tiled.mappingFence(), reused.mappingFenceValue);
            if (reused.physicalTile != batchMap.physicalTiles[0]) {
                throw std::runtime_error("LRU-evicted tile slot was not reused after fence completion.");
            }
            tiled.setTilePriority(1001, 1, 0, 100);
            tiled.setTilePriority(1001, 2, 0, 0);
            tiledContext.markTileUse(tiled, 1001, 2, 0, reused.mappingFenceValue);
            if (!tiled.waitForFence(reused.mappingFenceValue, 30000)) {
                throw std::runtime_error("Timed out waiting for the remapped tile before priority eviction.");
            }

            const auto priorityEviction =
                tiled.evictLeastRecentlyUsed(1001, 1, 0);
            if (priorityEviction.tilesEvicted != 1) {
                throw std::runtime_error("Tile eviction did not reclaim the eligible low-priority tile.");
            }
            tileResidency.markUsed(9001, tiled.mappingFence(), priorityEviction.mappingFenceValue);
            if (!tiled.waitForFence(priorityEviction.mappingFenceValue, 30000) ||
                tiled.collectCompleted() != 1) {
                throw std::runtime_error("Low-priority tile was not reclaimed after its eviction fence.");
            }

            const auto reusedAfterPriority = tiled.mapTile(1001, 2, 0);
            tileResidency.markUsed(9001, tiled.mappingFence(),
                                   reusedAfterPriority.mappingFenceValue);
            if (reusedAfterPriority.physicalTile != reused.physicalTile) {
                throw std::runtime_error("Priority-evicted physical tile slot was not reused.");
            }

            const auto singleUnmapFence = tiled.unmapTile(1001, 2, 0);
            tiledContext.markResidencyUse(tileResidency, 9001, singleUnmapFence);
            const auto afterSingleUnmap = tiled.stats();
            if (afterSingleUnmap.mappedTiles != 1 ||
                afterSingleUnmap.pendingTileReleases != 1 ||
                afterSingleUnmap.freeTiles != TileCapacity - 2) {
                throw std::runtime_error("Single-tile unmap did not defer the physical tile slot.");
            }
            if (!tiled.waitForFence(singleUnmapFence, 30000) ||
                tiled.collectCompleted() != 1) {
                throw std::runtime_error("Single-unmapped tile was not reclaimed after its fence.");
            }

            const auto remappedForBatch = tiled.mapTile(1001, 2, 0);
            tileResidency.markUsed(9001, tiled.mappingFence(),
                                   remappedForBatch.mappingFenceValue);
            if (remappedForBatch.physicalTile != reusedAfterPriority.physicalTile) {
                throw std::runtime_error("Single-unmapped physical tile slot was not reused.");
            }

            bool duplicateRejected = false;
            try {
                (void)tiled.mapTile(1001, 1, 0);
            } catch (const std::exception&) {
                duplicateRejected = true;
            }
            if (!duplicateRejected) {
                throw std::runtime_error("Tiled texture manager accepted a duplicate logical tile mapping.");
            }

            bool oversizedUnmapHeightRejected = false;
            try {
                (void)tiled.unmapTileRect(1001, 1, 0, 1, 65536);
            } catch (const std::exception&) {
                oversizedUnmapHeightRejected = true;
            }
            if (!oversizedUnmapHeightRejected || tiled.stats().mappedTiles != 2) {
                throw std::runtime_error("Oversized batch-unmap height changed tile allocator state.");
            }

            bool partialBatchUnmapRejected = false;
            try {
                // Tile (0,0) was evicted; (1,0) is still mapped.
                // The batch must reject the region without unmapping (1,0).
                (void)tiled.unmapTileRect(1001, 0, 0, 2, 1);
            } catch (const std::exception&) {
                partialBatchUnmapRejected = true;
            }
            const auto afterPartialUnmapCheck = tiled.stats();
            if (!partialBatchUnmapRejected ||
                afterPartialUnmapCheck.mappedTiles != 2 ||
                afterPartialUnmapCheck.pendingTileReleases != 0) {
                throw std::runtime_error("Incomplete batch tile unmap changed allocator state.");
            }

            const auto batchUnmapFence = tiled.unmapTileRect(1001, 1, 0, 2, 1);
            tiledContext.markResidencyUse(tileResidency, 9001, batchUnmapFence);
            const auto beforeBatchUnmapCollect = tiled.stats();
            if (beforeBatchUnmapCollect.freeTiles != TileCapacity - 2 ||
                beforeBatchUnmapCollect.pendingTileReleases != 2 ||
                beforeBatchUnmapCollect.mappedTiles != 0) {
                throw std::runtime_error("Batch-unmapped tile slots were not held until fence completion.");
            }
            if (!tiled.waitForFence(batchUnmapFence, 30000) ||
                tiled.collectCompleted() != 2) {
                throw std::runtime_error("Batch-unmapped tile slots were not reclaimed after fence completion.");
            }

            if (info.tilesHigh < 2) {
                throw std::runtime_error("Tiled smoke texture does not expose a second tile row.");
            }
            const auto finalMapping = tiled.mapTile(1001, 0, 1);
            tileResidency.markUsed(9001, tiled.mappingFence(), finalMapping.mappingFenceValue);
            const auto destroyFence = tiled.destroyTexture(1001);
            tiledContext.markResidencyUse(tileResidency, 9001, destroyFence);
            auto beforeDestroyCollect = tiled.stats();
            if (beforeDestroyCollect.liveTextures != 0 ||
                beforeDestroyCollect.mappedTiles != 0 ||
                beforeDestroyCollect.pendingTileReleases != 1 ||
                beforeDestroyCollect.freeTiles != TileCapacity - 1) {
                throw std::runtime_error("Tiled texture destruction did not defer its final physical tile slot.");
            }
            if (!tiled.waitForFence(destroyFence, 30000)) {
                throw std::runtime_error("Timed out waiting for tiled texture destruction fence.");
            }
            if (tiled.collectCompleted() != 1) {
                throw std::runtime_error("Tiled texture destruction did not reclaim its final physical tile slot.");
            }

            const auto finalStats = tiled.stats();
            if (finalStats.freeTiles != TileCapacity ||
                finalStats.pendingTileReleases != 0 ||
                finalStats.liveTextures != 0 ||
                finalStats.poisoned) {
                throw std::runtime_error("Tiled resource pool did not return to its initial state.");
            }

            // Global LRU pressure test: one low-priority tile from each of two
            // textures is evicted in one global selection; a high-priority tile
            // in the first texture must remain mapped.
            tiled.createTexture2D(1003, 512, 512, DXGI_FORMAT_R8G8B8A8_UNORM);
            tiled.createTexture2D(1004, 512, 512, DXGI_FORMAT_R8G8B8A8_UNORM);
            const auto lowPriorityA = tiled.mapTile(1003, 0, 0);
            const auto highPriorityA = tiled.mapTile(1003, 1, 0);
            const auto lowPriorityB = tiled.mapTile(1004, 0, 0);
            tileResidency.markUsed(9001, tiled.mappingFence(), lowPriorityB.mappingFenceValue);
            tiled.setTilePriority(1003, 0, 0, 0);
            tiled.setTilePriority(1003, 1, 0, 100);
            tiled.setTilePriority(1004, 0, 0, 0);
            tiledContext.markTileUse(tiled, 1003, 0, 0, lowPriorityA.mappingFenceValue);
            tiledContext.markTileUse(tiled, 1003, 1, 0, highPriorityA.mappingFenceValue);
            tiledContext.markTileUse(tiled, 1004, 0, 0, lowPriorityB.mappingFenceValue);
            if (!tiled.waitForFence(lowPriorityB.mappingFenceValue, 30000)) {
                throw std::runtime_error("Timed out waiting for cross-texture tile mappings.");
            }

            const auto globalEviction = tiled.evictLeastRecentlyUsed(2, 0);
            tileResidency.markUsed(9001, tiled.mappingFence(), globalEviction.mappingFenceValue);
            const auto afterGlobalEviction = tiled.stats();
            if (globalEviction.tilesEvicted != 2 ||
                afterGlobalEviction.mappedTiles != 1 ||
                afterGlobalEviction.pendingTileReleases != 2 ||
                afterGlobalEviction.freeTiles != TileCapacity - 3) {
                throw std::runtime_error("Global tile LRU did not evict two low-priority tiles across separate textures.");
            }
            if (!tiled.waitForFence(globalEviction.mappingFenceValue, 30000) ||
                tiled.collectCompleted() != 2) {
                throw std::runtime_error("Global cross-texture tile eviction did not reclaim both slots after its fence.");
            }

            const auto destroyTextureAFence = tiled.destroyTexture(1003);
            tiledContext.markResidencyUse(tileResidency, 9001, destroyTextureAFence);
            if (tiled.stats().pendingTileReleases != 1 ||
                tiled.stats().mappedTiles != 0) {
                throw std::runtime_error("Global priority filter failed to preserve the high-priority tile until texture destruction.");
            }
            const auto destroyTextureBFence = tiled.destroyTexture(1004);
            tiledContext.markResidencyUse(tileResidency, 9001, destroyTextureBFence);
            if (!tiled.waitForFence(destroyTextureBFence, 30000) ||
                tiled.collectCompleted() != 1) {
                throw std::runtime_error("Cross-texture test cleanup did not reclaim the final high-priority tile.");
            }
            const auto afterGlobalCleanup = tiled.stats();
            if (afterGlobalCleanup.freeTiles != TileCapacity ||
                afterGlobalCleanup.pendingTileReleases != 0 ||
                afterGlobalCleanup.liveTextures != 0 ||
                afterGlobalCleanup.mappedTiles != 0) {
                throw std::runtime_error("Global tile LRU test did not return the physical pool to its initial state.");
            }

            if (!tileResidency.evict(9001) || tileResidency.isResident(9001) ||
                !tileResidency.makeResident(9001) || !tileResidency.isResident(9001)) {
                throw std::runtime_error("Tiled-resource heap could not be evicted and made resident again.");
            }
            tileResidency.unregisterPageable(9001);
            std::cout << "D3D12 reserved 2D texture, batched 64 KiB mapping, CopyTiles round-trip, per-texture and global fence-safe priority/LRU eviction, deferred unmap and tile-slot reuse: OK\n";
        } else if (residencyMode) {
            constexpr std::uint64_t MiBBytes = 1024ull * 1024ull;
            constexpr std::uint64_t HeapBytes = 8ull * MiBBytes;
            nullvi::PlacedHeapArena arena(gpu.device(), gpu.adapter(), HeapBytes);
            auto backingBuffer = arena.allocateBuffer(
                1ull * MiBBytes, D3D12_RESOURCE_STATE_COMMON);
            ID3D12Heap* pageableHeap = arena.pageableHeap();
            if (!backingBuffer || !pageableHeap) {
                throw std::runtime_error("Placed heap did not expose a valid pageable residency object.");
            }

            nullvi::ResidencyManager residency(gpu.device(), gpu.adapter(), 75);
            residency.registerPageable(
                1, pageableHeap, arena.capacityBytes(), 1, true);
            nullvi::GpuQueue directQueue;
            nullvi::GpuQueue computeQueue;
            directQueue.initialize(gpu.device(), D3D12_COMMAND_LIST_TYPE_DIRECT);
            computeQueue.initialize(gpu.device(), D3D12_COMMAND_LIST_TYPE_COMPUTE);

            Microsoft::WRL::ComPtr<ID3D12Fence> directGate;
            Microsoft::WRL::ComPtr<ID3D12Fence> computeGate;
            HRESULT hr = gpu.device()->CreateFence(
                0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&directGate));
            if (FAILED(hr)) {
                throw std::runtime_error("CreateFence failed for DIRECT queue residency gate.");
            }
            hr = gpu.device()->CreateFence(
                0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&computeGate));
            if (FAILED(hr)) {
                throw std::runtime_error("CreateFence failed for COMPUTE queue residency gate.");
            }
            hr = directQueue.queue()->Wait(directGate.Get(), 1);
            if (FAILED(hr)) {
                throw std::runtime_error("DIRECT queue gate wait failed in residency smoke.");
            }
            [[maybe_unused]] CpuFenceGateGuard directGateGuard{directGate.Get(), 1};
            hr = computeQueue.queue()->Wait(computeGate.Get(), 1);
            if (FAILED(hr)) {
                throw std::runtime_error("COMPUTE queue gate wait failed in residency smoke.");
            }
            [[maybe_unused]] CpuFenceGateGuard computeGateGuard{computeGate.Get(), 1};
            const auto directFenceValue = directQueue.signal();
            const auto computeFenceValue = computeQueue.signal();

            residency.markUsed(1, directQueue.fence(), directFenceValue);
            residency.markUsed(1, computeQueue.fence(), computeFenceValue);
            bool backwardsFenceRejected = false;
            try {
                residency.markUsed(
                    1, directQueue.fence(), directFenceValue - 1u);
            } catch (const std::invalid_argument&) {
                backwardsFenceRejected = true;
            }
            if (!backwardsFenceRejected) {
                throw std::runtime_error(
                    "Residency manager accepted a backwards fence value on one queue.");
            }
            if (residency.evict(1) || !residency.isResident(1)) {
                throw std::runtime_error(
                    "Residency manager evicted a pageable while both queue fences were in flight.");
            }

            hr = directGate->Signal(1);
            if (FAILED(hr)) {
                throw std::runtime_error("DIRECT queue CPU gate signal failed.");
            }
            directQueue.wait(directFenceValue);
            if (residency.evict(1) || !residency.isResident(1)) {
                throw std::runtime_error(
                    "Residency manager ignored an unfinished COMPUTE queue fence.");
            }

            hr = computeGate->Signal(1);
            if (FAILED(hr)) {
                throw std::runtime_error("COMPUTE queue CPU gate signal failed.");
            }
            computeQueue.wait(computeFenceValue);

            // A third queue arrives after DIRECT and COMPUTE have completed.
            // The old fence references must be pruned, but this new in-flight
            // COPY queue must still prevent eviction.
            nullvi::GpuQueue copyQueue;
            copyQueue.initialize(gpu.device(), D3D12_COMMAND_LIST_TYPE_COPY);
            Microsoft::WRL::ComPtr<ID3D12Fence> copyGate;
            hr = gpu.device()->CreateFence(
                0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&copyGate));
            if (FAILED(hr)) {
                throw std::runtime_error("CreateFence failed for COPY queue residency gate.");
            }
            hr = copyQueue.queue()->Wait(copyGate.Get(), 1);
            if (FAILED(hr)) {
                throw std::runtime_error("COPY queue gate wait failed in residency smoke.");
            }
            [[maybe_unused]] CpuFenceGateGuard copyGateGuard{copyGate.Get(), 1};
            const auto copyFenceValue = copyQueue.signal();
            residency.markUsed(1, copyQueue.fence(), copyFenceValue);

            const auto copyStats = residency.stats();
            if (copyStats.trackedQueueFenceCount != 1) {
                throw std::runtime_error(
                    "Residency manager did not prune completed DIRECT/COMPUTE fence references.");
            }
            if (residency.evict(1) || !residency.isResident(1)) {
                throw std::runtime_error(
                    "Residency manager evicted a pageable while the new COPY queue fence was in flight.");
            }

            hr = copyGate->Signal(1);
            if (FAILED(hr)) {
                throw std::runtime_error("COPY queue CPU gate signal failed.");
            }
            copyQueue.wait(copyFenceValue);
            if (!residency.evict(1) || residency.isResident(1)) {
                throw std::runtime_error(
                    "Residency manager did not evict after the latest COPY queue fence completed.");
            }
            if (!residency.makeResident(1) || !residency.isResident(1)) {
                throw std::runtime_error("Residency manager could not make the placed heap resident again.");
            }

            const auto stats = residency.stats();
            if (stats.pageableCount != 1 || stats.residentCount != 1 ||
                stats.trackedBytes != HeapBytes ||
                stats.residentBytes != HeapBytes ||
                stats.safeBudgetBytes == 0) {
                throw std::runtime_error("Residency manager accounting returned inconsistent values.");
            }
            if (!residency.evict(1)) {
                throw std::runtime_error("Residency manager failed final completed-fence heap eviction.");
            }
            residency.unregisterPageable(1);
            std::cout << "D3D12 placed-heap residency + multi-queue fence-safe LRU tracking: OK\n";
        } else if (vaDeferredMode) {
            nullvi::PlacedHeapArena arena(gpu.device(), gpu.adapter());
            auto allocation = arena.allocateBuffer(
                2ull * 1024ull * 1024ull, D3D12_RESOURCE_STATE_COMMON);
            nullvi::GpuVirtualAddressSpace addressSpace;
            constexpr std::uint64_t GuestBase = 0x200000000ull;
            addressSpace.mapBuffer(GuestBase, allocation.get(), 0, 1024ull * 1024ull);
            (void)addressSpace.resolve(GuestBase + 64, 16);

            nullvi::GpuCommandContext context;
            context.initialize(gpu.device(), D3D12_COMMAND_LIST_TYPE_DIRECT);
            Microsoft::WRL::ComPtr<ID3D12Fence> gate;
            HRESULT hr = gpu.device()->CreateFence(
                0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&gate));
            if (FAILED(hr)) {
                throw std::runtime_error("CreateFence failed in GPU VA deferred-release smoke test.");
            }
            hr = context.queue().queue()->Wait(gate.Get(), 1);
            if (FAILED(hr)) {
                throw std::runtime_error("Queue Wait failed in GPU VA deferred-release smoke test.");
            }
            [[maybe_unused]] CpuFenceGateGuard gateGuard{gate.Get(), 1};
            const auto staleFenceValue = context.queue().signal();
            const auto fenceValue = context.queue().signal();

            const auto capacity = arena.capacityBytes();
            const auto allocated = arena.liveBytes();
            bool staleFenceRejected = false;
            try {
                context.unmapGpuVaAndRetire(
                    addressSpace, GuestBase, allocation, staleFenceValue);
            } catch (const std::invalid_argument&) {
                staleFenceRejected = true;
            }
            if (!staleFenceRejected || addressSpace.mappingCount() != 1 ||
                arena.pendingReleaseCount() != 0 ||
                arena.liveBytes() != allocated) {
                throw std::runtime_error(
                    "Guest GPU VA retirement accepted a stale submitted fence.");
            }

            context.unmapGpuVaAndRetire(
                addressSpace, GuestBase, allocation, fenceValue);
            if (addressSpace.mappingCount() != 0 ||
                arena.pendingReleaseCount() != 1 ||
                arena.liveBytes() != allocated ||
                arena.collectCompleted() != 0) {
                throw std::runtime_error("GPU VA mapping or placed range was released before queue-fence completion.");
            }

            bool unmappedRejected = false;
            try {
                (void)addressSpace.resolve(GuestBase, 4);
            } catch (const std::exception&) {
                unmappedRejected = true;
            }
            if (!unmappedRejected) {
                throw std::runtime_error("GPU VA resolver accepted an address after deferred unmap.");
            }

            hr = gate->Signal(1);
            if (FAILED(hr)) {
                throw std::runtime_error("CPU gate signal failed in GPU VA deferred-release smoke test.");
            }
            context.wait(fenceValue);
            if (arena.collectCompleted() != 1 ||
                arena.pendingReleaseCount() != 0 ||
                arena.liveBytes() != 0 ||
                arena.freeBytes() != capacity) {
                throw std::runtime_error("GPU VA placed allocation was not reclaimed after queue-fence completion.");
            }
            std::cout << "Queue-fenced guest GPU VA unmap + deferred placed-resource release: OK\n";
        } else if (descriptorDeferredMode) {
            nullvi::DescriptorHeapArena heap(
                gpu.device(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 4, true);
            auto allocation = heap.allocate();
            const auto originalIndex = allocation.handle().index;
            const auto originalGeneration = allocation.handle().generation;

            D3D12_HEAP_PROPERTIES heapProperties{};
            heapProperties.Type = D3D12_HEAP_TYPE_DEFAULT;
            heapProperties.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
            heapProperties.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
            heapProperties.CreationNodeMask = 1;
            heapProperties.VisibleNodeMask = 1;
            D3D12_RESOURCE_DESC bufferDesc{};
            bufferDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            bufferDesc.Width = 64ull * 1024ull;
            bufferDesc.Height = 1;
            bufferDesc.DepthOrArraySize = 1;
            bufferDesc.MipLevels = 1;
            bufferDesc.SampleDesc.Count = 1;
            bufferDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            Microsoft::WRL::ComPtr<ID3D12Resource> deferredResource;
            HRESULT hr = gpu.device()->CreateCommittedResource(
                &heapProperties, D3D12_HEAP_FLAG_NONE, &bufferDesc,
                D3D12_RESOURCE_STATE_COMMON, nullptr,
                IID_PPV_ARGS(&deferredResource));
            if (FAILED(hr)) {
                throw std::runtime_error("CreateCommittedResource failed in descriptor resource-retention smoke test.");
            }
            ID3D12Resource* retainedRaw = deferredResource.Get();
            D3D12_SHADER_RESOURCE_VIEW_DESC resourceSrv{};
            resourceSrv.Shader4ComponentMapping =
                D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            resourceSrv.Format = DXGI_FORMAT_R32_FLOAT;
            resourceSrv.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
            resourceSrv.Buffer.FirstElement = 0;
            resourceSrv.Buffer.NumElements = 16384;
            heap.writeShaderResourceView(allocation, retainedRaw, &resourceSrv);
            if (!allocation.hasRetainedResource()) {
                throw std::runtime_error("SRV descriptor allocation did not retain its backing resource.");
            }
            deferredResource.Reset();
            if (retainedRaw->GetDesc().Width != bufferDesc.Width) {
                throw std::runtime_error("Backing resource did not survive release of the original resource reference.");
            }

            Microsoft::WRL::ComPtr<ID3D12Fence> fence;
            hr = gpu.device()->CreateFence(
                0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence));
            if (FAILED(hr)) {
                throw std::runtime_error("CreateFence failed in descriptor deferred-release smoke test.");
            }

            allocation.retireAfter(fence.Get(), 9);
            if (allocation.hasRetainedResource()) {
                throw std::runtime_error("Descriptor allocation did not transfer its backing resource to pending fence retirement.");
            }
            if (retainedRaw->GetDesc().Width != bufferDesc.Width) {
                throw std::runtime_error("Backing resource was released before descriptor fence completion.");
            }
            if (heap.pendingReleaseCount() != 1 || heap.liveCount() != 1 ||
                heap.freeCount() != heap.capacity() - 1 ||
                heap.collectCompleted() != 0) {
                throw std::runtime_error("Descriptor slot was reused before its fence completed.");
            }

            hr = fence->Signal(9);
            if (FAILED(hr)) {
                throw std::runtime_error("ID3D12Fence::Signal failed in descriptor deferred-release smoke test.");
            }
            if (heap.collectCompleted() != 1 || heap.pendingReleaseCount() != 0 ||
                heap.liveCount() != 0 || heap.freeCount() != heap.capacity()) {
                throw std::runtime_error("Completed descriptor release was not reclaimed correctly.");
            }

            auto reused = heap.allocate();
            if (reused.handle().index != originalIndex ||
                reused.handle().generation == originalGeneration) {
                throw std::runtime_error("Reclaimed descriptor slot did not advance its generation.");
            }
            std::cout << "Fence-deferred descriptor slot + backing-resource retention and generation safety: OK\n";
        } else if (deferredReleaseMode) {
            nullvi::PlacedHeapArena arena(gpu.device(), gpu.adapter());
            auto allocation = arena.allocateBuffer(
                2ull * 1024ull * 1024ull, D3D12_RESOURCE_STATE_COMMON);
            nullvi::GpuCommandContext context;
            context.initialize(gpu.device(), D3D12_COMMAND_LIST_TYPE_DIRECT);

            // Gate the queue so the retirement fence cannot complete until
            // after the deferred-release assertions have been checked.
            Microsoft::WRL::ComPtr<ID3D12Fence> gate;
            HRESULT hr = gpu.device()->CreateFence(
                0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&gate));
            if (FAILED(hr)) {
                throw std::runtime_error("CreateFence failed in deferred-release smoke test.");
            }
            hr = context.queue().queue()->Wait(gate.Get(), 1);
            if (FAILED(hr)) {
                throw std::runtime_error("Queue Wait failed in deferred-release smoke test.");
            }
            [[maybe_unused]] CpuFenceGateGuard gateGuard{gate.Get(), 1};
            const auto staleFenceValue = context.queue().signal();
            const auto fenceValue = context.queue().signal();
            const auto capacity = arena.capacityBytes();
            const auto allocated = arena.liveBytes();
            bool staleFenceRejected = false;
            try {
                context.retirePlacedAllocation(
                    std::move(allocation), staleFenceValue);
            } catch (const std::invalid_argument&) {
                staleFenceRejected = true;
            }
            if (!staleFenceRejected || !allocation ||
                arena.pendingReleaseCount() != 0 ||
                arena.liveBytes() != allocated) {
                throw std::runtime_error(
                    "Placed allocation retirement accepted a stale submitted fence.");
            }
            context.retirePlacedAllocation(std::move(allocation), fenceValue);
            if (arena.pendingReleaseCount() != 1 ||
                arena.liveBytes() != allocated ||
                arena.collectCompleted() != 0) {
                throw std::runtime_error("Deferred allocation was reclaimed before its queue fence completed.");
            }

            hr = gate->Signal(1);
            if (FAILED(hr)) {
                throw std::runtime_error("CPU fence signal failed in deferred-release smoke test.");
            }
            context.wait(fenceValue);
            if (arena.collectCompleted() != 1 ||
                arena.pendingReleaseCount() != 0 ||
                arena.liveBytes() != 0 ||
                arena.freeBytes() != capacity) {
                throw std::runtime_error("Completed deferred allocation was not reclaimed correctly.");
            }
            std::cout << "Queue-fence-deferred placed-resource release and range reclamation: OK\n";
        } else if (guestDescriptorMode) {
            nullvi::PlacedHeapArena resourceArena(gpu.device(), gpu.adapter());
            auto backing = resourceArena.allocateBuffer(
                1ull * 1024ull * 1024ull, D3D12_RESOURCE_STATE_COMMON,
                D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
            auto readOnlyBacking = resourceArena.allocateBuffer(
                1ull * 1024ull * 1024ull, D3D12_RESOURCE_STATE_COMMON);
            auto writableTexture = resourceArena.allocateTexture2D(
                128, 128, DXGI_FORMAT_R8G8B8A8_UNORM,
                D3D12_RESOURCE_STATE_COMMON,
                D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
            auto readOnlyTexture = resourceArena.allocateTexture2D(
                128, 128, DXGI_FORMAT_R8G8B8A8_UNORM,
                D3D12_RESOURCE_STATE_COMMON);
            nullvi::DescriptorHeapArena destination(
                gpu.device(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 16, true);
            nullvi::GuestDescriptorTable guestTable;
            guestTable.registerBuffer(77, backing.get());
            guestTable.registerBuffer(78, readOnlyBacking.get());
            guestTable.registerTexture2D(79, writableTexture.get());
            guestTable.registerTexture2D(80, readOnlyTexture.get());
            bool duplicateIdRejected = false;
            try { guestTable.registerBuffer(77, backing.get()); }
            catch (const std::exception&) { duplicateIdRejected = true; }
            if (!duplicateIdRejected) {
                throw std::runtime_error("Guest descriptor table accepted a duplicate resource ID.");
            }

            const auto srvWire = makeGuestBufferDescriptor(
                nullvi::GuestDescriptorKind::SrvBuffer, 77, 4, 64, 16);
            const auto uavWire = makeGuestBufferDescriptor(
                nullvi::GuestDescriptorKind::UavBuffer, 77, 128, 32, 16);
            auto srvAllocation = guestTable.createBufferView(srvWire, destination);
            auto uavAllocation = guestTable.createBufferView(uavWire, destination);
            const auto textureSrvWire = makeGuestTexture2DDescriptor(
                nullvi::GuestDescriptorKind::SrvTexture2D, 79,
                DXGI_FORMAT_R8G8B8A8_UNORM, 0, 1);
            const auto textureUavWire = makeGuestTexture2DDescriptor(
                nullvi::GuestDescriptorKind::UavTexture2D, 79,
                DXGI_FORMAT_R8G8B8A8_UNORM, 0, 1);
            auto textureSrvAllocation =
                guestTable.createTexture2DSrv(textureSrvWire, destination);
            auto textureUavAllocation =
                guestTable.createTexture2DUav(textureUavWire, destination);
            if (destination.liveCount() != 4 || guestTable.resourceCount() != 4 ||
                !srvAllocation.hasRetainedResource() ||
                !uavAllocation.hasRetainedResource() ||
                !textureSrvAllocation.hasRetainedResource() ||
                !textureUavAllocation.hasRetainedResource()) {
                throw std::runtime_error("Guest descriptor translation failed to retain a buffer or Texture2D backing resource.");
            }

            auto outOfBounds = makeGuestBufferDescriptor(
                nullvi::GuestDescriptorKind::SrvBuffer, 77, 65530, 64, 16);
            bool boundsRejected = false;
            try { (void)guestTable.createBufferView(outOfBounds, destination); }
            catch (const std::exception&) { boundsRejected = true; }
            if (!boundsRejected) {
                throw std::runtime_error("Guest descriptor translator accepted an out-of-bounds buffer view.");
            }

            auto unknownResource = makeGuestBufferDescriptor(
                nullvi::GuestDescriptorKind::SrvBuffer, 999, 0, 4, 16);
            bool unknownRejected = false;
            try { (void)guestTable.createBufferView(unknownResource, destination); }
            catch (const std::exception&) { unknownRejected = true; }
            if (!unknownRejected) {
                throw std::runtime_error("Guest descriptor translator accepted an unknown resource ID.");
            }

            auto invalidUav = makeGuestBufferDescriptor(
                nullvi::GuestDescriptorKind::UavBuffer, 78, 0, 4, 16);
            bool unsupportedUavRejected = false;
            try { (void)guestTable.createBufferView(invalidUav, destination); }
            catch (const std::exception&) { unsupportedUavRejected = true; }
            if (!unsupportedUavRejected) {
                throw std::runtime_error("Guest descriptor translator accepted UAV on a non-UAV resource.");
            }

            const auto invalidTextureUavWire = makeGuestTexture2DDescriptor(
                nullvi::GuestDescriptorKind::UavTexture2D, 80,
                DXGI_FORMAT_R8G8B8A8_UNORM, 0, 1);
            bool unsupportedTextureUavRejected = false;
            try {
                (void)guestTable.createTexture2DUav(
                    invalidTextureUavWire, destination);
            } catch (const std::exception&) {
                unsupportedTextureUavRejected = true;
            }
            if (!unsupportedTextureUavRejected) {
                throw std::runtime_error("Guest descriptor translator accepted texture UAV on a resource without ALLOW_UNORDERED_ACCESS.");
            }

            const auto outOfRangeTextureUavWire = makeGuestTexture2DDescriptor(
                nullvi::GuestDescriptorKind::UavTexture2D, 79,
                DXGI_FORMAT_R8G8B8A8_UNORM, 1, 1);
            bool textureUavMipRejected = false;
            try {
                (void)guestTable.createTexture2DUav(
                    outOfRangeTextureUavWire, destination);
            } catch (const std::exception&) {
                textureUavMipRejected = true;
            }
            if (!textureUavMipRejected) {
                throw std::runtime_error("Guest descriptor translator accepted a texture UAV mip slice outside the resource.");
            }

            srvAllocation.reset();
            uavAllocation.reset();
            textureSrvAllocation.reset();
            textureUavAllocation.reset();
            if (destination.liveCount() != 0 || destination.freeCount() != destination.capacity()) {
                throw std::runtime_error("Guest descriptor host allocations did not release cleanly.");
            }
            if (!guestTable.unregisterResource(77) ||
                !guestTable.unregisterResource(78) ||
                !guestTable.unregisterResource(79) ||
                !guestTable.unregisterResource(80) ||
                guestTable.resourceCount() != 0) {
                throw std::runtime_error("Guest descriptor resource unregister failed.");
            }
            std::cout << "NULL-VI guest wire descriptor -> D3D12 buffer and Texture2D SRV/UAV translation, format/mip/flag checks: OK\n";
        } else if (descriptorMode) {
            constexpr std::uint32_t DescriptorCount = 64;
            nullvi::DescriptorHeapArena descriptors(
                gpu.device(), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,
                DescriptorCount, true);
            nullvi::PlacedHeapArena resourceArena(gpu.device(), gpu.adapter());
            auto structuredBuffer = resourceArena.allocateBuffer(
                4ull * 1024ull * 1024ull, D3D12_RESOURCE_STATE_COMMON);
            auto writableBuffer = resourceArena.allocateBuffer(
                1ull * 1024ull * 1024ull, D3D12_RESOURCE_STATE_COMMON,
                D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
            auto renderTarget = resourceArena.allocateTexture2D(
                256, 256, DXGI_FORMAT_R8G8B8A8_UNORM,
                D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET);
            auto depthTarget = resourceArena.allocateTexture2D(
                256, 256, DXGI_FORMAT_D32_FLOAT,
                D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL);
            nullvi::DescriptorHeapArena rtvHeap(
                gpu.device(), D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 8, false);
            nullvi::DescriptorHeapArena dsvHeap(
                gpu.device(), D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 8, false);
            auto rtvAllocation = rtvHeap.allocate();
            auto dsvAllocation = dsvHeap.allocate();
            nullvi::DescriptorHeapArena samplerHeap(
                gpu.device(), D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER, 8, true);
            auto samplerAllocation = samplerHeap.allocate();
            {
                std::vector<nullvi::DescriptorAllocation> allocations;
                allocations.reserve(DescriptorCount);
                std::vector<bool> seen(DescriptorCount, false);
                for (std::uint32_t i = 0; i < DescriptorCount; ++i) {
                    auto allocation = descriptors.allocate();
                    const auto& handle = allocation.handle();
                    if (!handle.shaderVisible || handle.cpu.ptr == 0 ||
                        handle.gpu.ptr == 0 || handle.index >= DescriptorCount ||
                        seen[handle.index]) {
                        throw std::runtime_error("Descriptor heap returned an invalid or duplicate handle.");
                    }
                    seen[handle.index] = true;
                    allocations.push_back(std::move(allocation));
                }
                if (descriptors.liveCount() != DescriptorCount ||
                    descriptors.freeCount() != 0) {
                    throw std::runtime_error("Descriptor heap live/free accounting is inconsistent.");
                }

                D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
                srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                srv.Format = DXGI_FORMAT_UNKNOWN;
                srv.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
                srv.Buffer.FirstElement = 0;
                srv.Buffer.NumElements = 256u * 1024u;
                srv.Buffer.StructureByteStride = 16;
                srv.Buffer.Flags = D3D12_BUFFER_SRV_FLAG_NONE;
                descriptors.writeShaderResourceView(
                    allocations[0], structuredBuffer.get(), &srv);

                D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};
                uav.Format = DXGI_FORMAT_UNKNOWN;
                uav.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
                uav.Buffer.FirstElement = 0;
                uav.Buffer.NumElements = 65536;
                uav.Buffer.StructureByteStride = 16;
                uav.Buffer.CounterOffsetInBytes = 0;
                uav.Buffer.Flags = D3D12_BUFFER_UAV_FLAG_NONE;
                descriptors.writeUnorderedAccessView(
                    allocations[1], writableBuffer.get(), &uav);

                D3D12_CONSTANT_BUFFER_VIEW_DESC cbv{};
                cbv.BufferLocation = structuredBuffer.get()->GetGPUVirtualAddress();
                cbv.SizeInBytes = 256;
                descriptors.writeConstantBufferView(
                    allocations[2], structuredBuffer.get(), cbv);
                if (!allocations[2].hasRetainedResource()) {
                    throw std::runtime_error("Resource-aware CBV did not retain its backing buffer.");
                }

                D3D12_CONSTANT_BUFFER_VIEW_DESC outOfBoundsCbv = cbv;
                outOfBoundsCbv.BufferLocation =
                    structuredBuffer.get()->GetGPUVirtualAddress() +
                    structuredBuffer.get()->GetDesc().Width - 256;
                outOfBoundsCbv.SizeInBytes = 512;
                bool cbvBoundsRejected = false;
                try {
                    descriptors.writeConstantBufferView(
                        allocations[3], structuredBuffer.get(), outOfBoundsCbv);
                } catch (const std::exception&) {
                    cbvBoundsRejected = true;
                }
                if (!cbvBoundsRejected ||
                    allocations[3].hasRetainedResource()) {
                    throw std::runtime_error("Resource-aware CBV accepted an out-of-bounds range or retained a failed view.");
                }

                D3D12_SAMPLER_DESC sampler{};
                sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
                sampler.AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
                sampler.AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
                sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
                sampler.MaxLOD = D3D12_FLOAT32_MAX;
                sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
                sampler.MaxAnisotropy = 1;
                samplerHeap.writeSampler(samplerAllocation, sampler);

                D3D12_RENDER_TARGET_VIEW_DESC rtv{};
                rtv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
                rtv.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
                rtv.Texture2D.MipSlice = 0;
                rtvHeap.writeRenderTargetView(rtvAllocation, renderTarget.get(), &rtv);

                D3D12_DEPTH_STENCIL_VIEW_DESC dsv{};
                dsv.Format = DXGI_FORMAT_D32_FLOAT;
                dsv.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
                dsv.Flags = D3D12_DSV_FLAG_NONE;
                dsv.Texture2D.MipSlice = 0;
                dsvHeap.writeDepthStencilView(dsvAllocation, depthTarget.get(), &dsv);

                if (rtvAllocation.handle().shaderVisible ||
                    dsvAllocation.handle().shaderVisible ||
                    rtvAllocation.handle().gpu.ptr != 0 ||
                    dsvAllocation.handle().gpu.ptr != 0) {
                    throw std::runtime_error("RTV/DSV heaps must be CPU-only.");
                }

                bool wrongHeapRejected = false;
                try {
                    descriptors.writeShaderResourceView(
                        samplerAllocation, structuredBuffer.get(), &srv);
                } catch (const std::exception&) {
                    wrongHeapRejected = true;
                }
                if (!wrongHeapRejected) {
                    throw std::runtime_error("Descriptor writer accepted an allocation from a different heap.");
                }

                bool invalidCbvRejected = false;
                try {
                    auto invalidCbv = cbv;
                    invalidCbv.BufferLocation += 1;
                    descriptors.writeConstantBufferView(allocations[3], invalidCbv);
                } catch (const std::exception&) {
                    invalidCbvRejected = true;
                }
                if (!invalidCbvRejected) {
                    throw std::runtime_error("Descriptor writer accepted a misaligned CBV.");
                }

                bool exhaustionRejected = false;
                try {
                    (void)descriptors.allocate();
                } catch (const std::exception&) {
                    exhaustionRejected = true;
                }
                if (!exhaustionRejected) {
                    throw std::runtime_error("Descriptor heap did not reject an allocation after exhaustion.");
                }
            }
            samplerAllocation.reset();
            rtvAllocation.reset();
            dsvAllocation.reset();
            if (rtvHeap.liveCount() != 0 || rtvHeap.freeCount() != rtvHeap.capacity() ||
                dsvHeap.liveCount() != 0 || dsvHeap.freeCount() != dsvHeap.capacity()) {
                throw std::runtime_error("RTV/DSV descriptor RAII release did not restore all slots.");
            }
            if (samplerHeap.liveCount() != 0 || samplerHeap.freeCount() != samplerHeap.capacity()) {
                throw std::runtime_error("Sampler descriptor RAII release did not restore its slot.");
            }
            if (descriptors.liveCount() != 0 ||
                descriptors.freeCount() != descriptors.capacity()) {
                throw std::runtime_error("Descriptor RAII release did not restore all heap slots.");
            }
            std::cout << "D3D12 SRV/UAV/CBV/Sampler/RTV/DSV writes, heap-type checks, CBV alignment, exhaustion and RAII release: OK\n";
        } else {
            if (!gpu.supportsViceTayRequirements()) {
                std::cerr
                    << "Unsupported D3D12 adapter: Vice-Tay needs Shader Model 6.6 "
                    << "and Mesh Shader Tier 1. This GPU/driver did not report both.\n";
                return 2;
            }
            std::cout << "D3D12, Shader Model 6.6 and Mesh Shader preflight: OK\n";
        }
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "NULL-VI error: " << e.what() << '\n';
        return 1;
    }
}
