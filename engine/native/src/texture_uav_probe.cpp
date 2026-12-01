#include "nullvi/texture_uav_probe.hpp"
#include "nullvi/descriptor_heap.hpp"
#include "nullvi/guest_descriptor.hpp"
#include "nullvi/pipeline.hpp"
#include "nullvi/shader_compiler.hpp"
#include <windows.h>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <wrl/client.h>

namespace nullvi {
namespace {
constexpr UINT TextureWidth = 128;
constexpr UINT TextureHeight = 128;
constexpr UINT BytesPerPixel = 4;

[[noreturn]] void fail(const char* what, HRESULT hr) {
    throw std::runtime_error(std::string(what) + " failed (HRESULT " +
        std::to_string(static_cast<unsigned long>(hr)) + ")");
}

struct EventGuard {
    HANDLE value{};
    ~EventGuard() {
        if (value) CloseHandle(value);
    }
};

D3D12_HEAP_PROPERTIES makeHeapProperties(D3D12_HEAP_TYPE type) {
    D3D12_HEAP_PROPERTIES properties{};
    properties.Type = type;
    properties.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
    properties.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
    properties.CreationNodeMask = 1;
    properties.VisibleNodeMask = 1;
    return properties;
}

void put16(std::array<std::byte, GuestDescriptorBytes>& bytes,
           std::size_t offset, std::uint16_t value) {
    bytes[offset] = static_cast<std::byte>(value & 0xffu);
    bytes[offset + 1] = static_cast<std::byte>((value >> 8) & 0xffu);
}

void put32(std::array<std::byte, GuestDescriptorBytes>& bytes,
           std::size_t offset, std::uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) {
        bytes[offset + i] =
            static_cast<std::byte>((value >> (i * 8)) & 0xffu);
    }
}

std::array<std::byte, GuestDescriptorBytes> makeTextureUavDescriptor(
    std::uint32_t resourceId) {
    std::array<std::byte, GuestDescriptorBytes> bytes{};
    put32(bytes, 0, GuestDescriptorMagic);
    put16(bytes, 4, 1);
    bytes[6] = static_cast<std::byte>(
        static_cast<std::uint8_t>(GuestDescriptorKind::UavTexture2D));
    bytes[7] = static_cast<std::byte>(2); // Texture2D dimension
    put32(bytes, 8, static_cast<std::uint32_t>(DXGI_FORMAT_R8G8B8A8_UNORM));
    put32(bytes, 12, resourceId);
    put32(bytes, 16, 0); // UAV mip slice
    put32(bytes, 20, 1); // Texture2D UAV selects one mip
    put32(bytes, 24, 0); // Plane slice
    return bytes;
}
}

std::uint64_t runTextureUavComputeSmoke(
    ID3D12Device* device,
    const std::filesystem::path& shaderSource) {
    if (!device) {
        throw std::invalid_argument("D3D12 device pointer is null");
    }

    ShaderCompiler compiler("shader-cache");
    const auto pipeline = createUavComputePipeline(
        device, compiler, shaderSource);

    D3D12_RESOURCE_DESC textureDesc{};
    textureDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    textureDesc.Width = TextureWidth;
    textureDesc.Height = TextureHeight;
    textureDesc.DepthOrArraySize = 1;
    textureDesc.MipLevels = 1;
    textureDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    textureDesc.SampleDesc.Count = 1;
    textureDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    textureDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;

    const auto defaultHeap = makeHeapProperties(D3D12_HEAP_TYPE_DEFAULT);
    Microsoft::WRL::ComPtr<ID3D12Resource> target;
    HRESULT hr = device->CreateCommittedResource(
        &defaultHeap, D3D12_HEAP_FLAG_NONE, &textureDesc,
        D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&target));
    if (FAILED(hr)) {
        fail("CreateCommittedResource(Texture2D UAV)", hr);
    }

    DescriptorHeapArena descriptors(
        device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 1, true);
    GuestDescriptorTable guestTable;
    constexpr std::uint32_t TextureResourceId = 0x4e560001u;
    guestTable.registerTexture2D(TextureResourceId, target.Get());
    const auto guestWire = makeTextureUavDescriptor(TextureResourceId);
    auto uavAllocation = guestTable.createTexture2DUav(guestWire, descriptors);
    if (!uavAllocation.hasRetainedResource()) {
        throw std::runtime_error(
            "Translated Texture2D UAV did not retain its backing resource.");
    }

    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
    UINT rowCount{};
    UINT64 rowBytes{};
    UINT64 totalBytes{};
    device->GetCopyableFootprints(
        &textureDesc, 0, 1, 0, &footprint, &rowCount, &rowBytes, &totalBytes);
    if (rowCount != TextureHeight ||
        rowBytes < static_cast<UINT64>(TextureWidth) * BytesPerPixel ||
        totalBytes == 0) {
        throw std::runtime_error("Unexpected Texture2D UAV readback footprint.");
    }

    D3D12_RESOURCE_DESC readbackDesc{};
    readbackDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    readbackDesc.Width = totalBytes;
    readbackDesc.Height = 1;
    readbackDesc.DepthOrArraySize = 1;
    readbackDesc.MipLevels = 1;
    readbackDesc.SampleDesc.Count = 1;
    readbackDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

    const auto readbackHeap = makeHeapProperties(D3D12_HEAP_TYPE_READBACK);
    Microsoft::WRL::ComPtr<ID3D12Resource> readback;
    hr = device->CreateCommittedResource(
        &readbackHeap, D3D12_HEAP_FLAG_NONE, &readbackDesc,
        D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback));
    if (FAILED(hr)) {
        fail("CreateCommittedResource(Texture2D readback)", hr);
    }

    D3D12_COMMAND_QUEUE_DESC queueDesc{};
    queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    queueDesc.Priority = D3D12_COMMAND_QUEUE_PRIORITY_NORMAL;
    queueDesc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> queue;
    hr = device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&queue));
    if (FAILED(hr)) {
        fail("CreateCommandQueue(Texture2D UAV)", hr);
    }

    Microsoft::WRL::ComPtr<ID3D12CommandAllocator> allocator;
    hr = device->CreateCommandAllocator(
        D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator));
    if (FAILED(hr)) {
        fail("CreateCommandAllocator(Texture2D UAV)", hr);
    }

    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> commands;
    hr = device->CreateCommandList(
        0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(),
        pipeline.state.Get(), IID_PPV_ARGS(&commands));
    if (FAILED(hr)) {
        fail("CreateCommandList(Texture2D UAV)", hr);
    }

    ID3D12DescriptorHeap* heaps[] = {descriptors.heap()};
    commands->SetDescriptorHeaps(1, heaps);
    commands->SetComputeRootSignature(pipeline.rootSignature.Get());
    commands->SetPipelineState(pipeline.state.Get());
    commands->SetComputeRootDescriptorTable(0, uavAllocation.handle().gpu);

    D3D12_RESOURCE_BARRIER toUav{};
    toUav.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    toUav.Transition.pResource = target.Get();
    toUav.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    toUav.Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON;
    toUav.Transition.StateAfter = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    commands->ResourceBarrier(1, &toUav);

    commands->Dispatch(TextureWidth / 8, TextureHeight / 8, 1);

    D3D12_RESOURCE_BARRIER uavBarrier{};
    uavBarrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    uavBarrier.UAV.pResource = target.Get();
    commands->ResourceBarrier(1, &uavBarrier);

    D3D12_RESOURCE_BARRIER toCopySource{};
    toCopySource.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    toCopySource.Transition.pResource = target.Get();
    toCopySource.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    toCopySource.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
    toCopySource.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
    commands->ResourceBarrier(1, &toCopySource);

    D3D12_TEXTURE_COPY_LOCATION destination{};
    destination.pResource = readback.Get();
    destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    destination.PlacedFootprint = footprint;
    D3D12_TEXTURE_COPY_LOCATION origin{};
    origin.pResource = target.Get();
    origin.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    origin.SubresourceIndex = 0;
    commands->CopyTextureRegion(&destination, 0, 0, 0, &origin, nullptr);

    hr = commands->Close();
    if (FAILED(hr)) {
        fail("Close Texture2D UAV command list", hr);
    }

    Microsoft::WRL::ComPtr<ID3D12Fence> fence;
    hr = device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence));
    if (FAILED(hr)) {
        fail("CreateFence(Texture2D UAV)", hr);
    }

    ID3D12CommandList* submitted[] = {commands.Get()};
    queue->ExecuteCommandLists(1, submitted);
    constexpr UINT64 fenceValue = 1;
    hr = queue->Signal(fence.Get(), fenceValue);
    if (FAILED(hr)) {
        fail("Signal Texture2D UAV fence", hr);
    }

    EventGuard event{CreateEventW(nullptr, FALSE, FALSE, nullptr)};
    if (!event.value) {
        throw std::runtime_error("CreateEventW failed while waiting for Texture2D UAV compute.");
    }
    const UINT64 completed = fence->GetCompletedValue();
    if (completed == UINT64_MAX) {
        fail("D3D12 device removed during Texture2D UAV compute",
             device->GetDeviceRemovedReason());
    }
    if (completed < fenceValue) {
        hr = fence->SetEventOnCompletion(fenceValue, event.value);
        if (FAILED(hr)) {
            fail("SetEventOnCompletion(Texture2D UAV)", hr);
        }
        constexpr DWORD WaitTimeoutMs = 30000;
        const DWORD wait = WaitForSingleObject(event.value, WaitTimeoutMs);
        if (wait == WAIT_TIMEOUT) {
            const HRESULT removed = device->GetDeviceRemovedReason();
            if (FAILED(removed)) {
                fail("D3D12 device removed while waiting for Texture2D UAV", removed);
            }
            throw std::runtime_error(
                "Timed out after 30 seconds waiting for Texture2D UAV compute.");
        }
        if (wait != WAIT_OBJECT_0) {
            throw std::runtime_error(
                "WaitForSingleObject failed for Texture2D UAV compute fence.");
        }
    }
    const UINT64 completedAfterWait = fence->GetCompletedValue();
    if (completedAfterWait == UINT64_MAX) {
        fail("D3D12 device removed after Texture2D UAV compute",
             device->GetDeviceRemovedReason());
    }
    if (completedAfterWait < fenceValue) {
        fail("Texture2D UAV compute fence did not complete",
             device->GetDeviceRemovedReason());
    }

    D3D12_RANGE readRange{0, static_cast<SIZE_T>(totalBytes)};
    void* mapped{};
    hr = readback->Map(0, &readRange, &mapped);
    if (FAILED(hr)) {
        fail("Map Texture2D UAV readback", hr);
    }

    const auto* pixels = static_cast<const std::uint8_t*>(mapped);
    std::uint64_t verifiedPixels = 0;
    for (UINT y = 0; y < TextureHeight; ++y) {
        const auto* row = pixels +
            static_cast<SIZE_T>(y) * footprint.Footprint.RowPitch;
        for (UINT x = 0; x < TextureWidth; ++x) {
            const auto* pixel = row + static_cast<SIZE_T>(x) * BytesPerPixel;
            const int expectedR = static_cast<int>(std::lround(
                (static_cast<double>(x) + 1.0) / TextureWidth * 255.0));
            const int expectedG = static_cast<int>(std::lround(
                (static_cast<double>(y) + 1.0) / TextureHeight * 255.0));
            if (std::abs(static_cast<int>(pixel[0]) - expectedR) > 1 ||
                std::abs(static_cast<int>(pixel[1]) - expectedG) > 1 ||
                std::abs(static_cast<int>(pixel[2]) - 64) > 1 ||
                pixel[3] != 255) {
                const D3D12_RANGE noWrites{0, 0};
                readback->Unmap(0, &noWrites);
                throw std::runtime_error(
                    "Texture2D UAV compute readback mismatch at pixel (" +
                    std::to_string(x) + ", " + std::to_string(y) + ").");
            }
            ++verifiedPixels;
        }
    }
    const D3D12_RANGE noWrites{0, 0};
    readback->Unmap(0, &noWrites);
    return verifiedPixels;
}

} // namespace nullvi
