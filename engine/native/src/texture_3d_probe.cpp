#include "nullvi/texture_mip_probe.hpp"

#include "nullvi/descriptor_heap.hpp"
#include "nullvi/guest_command_processor.hpp"
#include "nullvi/guest_command_stream.hpp"
#include "nullvi/guest_descriptor.hpp"
#include "nullvi/pipeline.hpp"
#include "nullvi/resource_state_tracker.hpp"
#include "nullvi/shader_compiler.hpp"

#include <windows.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>
#include <wrl/client.h>

namespace nullvi {
namespace {

constexpr UINT VolumeWidth = 16;
constexpr UINT VolumeHeight = 16;
constexpr UINT VolumeDepth = 8;
constexpr UINT ThreadGroupSize = 4;
constexpr std::uint32_t SourceResourceId = 0x4e5603d0u;
constexpr std::uint32_t DestinationResourceId = 0x4e5603d1u;
constexpr std::uint32_t FillPipelineId = 0x4e5603d2u;
constexpr std::uint32_t CopyPipelineId = 0x4e5603d3u;

struct EventGuard {
    HANDLE value{};
    ~EventGuard() { if (value) CloseHandle(value); }
};

struct Nvc1Packet {
    GuestCommandOpcode opcode{};
    std::uint32_t objectId{};
    std::uint32_t arg0{};
    std::uint32_t arg1{};
    std::uint32_t arg2{};
    std::uint32_t arg3{};
};

D3D12_HEAP_PROPERTIES heapProperties(D3D12_HEAP_TYPE type) {
    D3D12_HEAP_PROPERTIES result{};
    result.Type = type;
    result.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
    result.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
    result.CreationNodeMask = 1;
    result.VisibleNodeMask = 1;
    return result;
}

[[noreturn]] void fail(const char* operation, HRESULT hr) {
    throw std::runtime_error(
        std::string(operation) + " failed (HRESULT " +
        std::to_string(static_cast<unsigned long>(hr)) + ")");
}

void write32(std::array<std::byte, GuestDescriptorBytes>& bytes,
             std::size_t offset, std::uint32_t value) {
    for (unsigned i = 0; i < 4; ++i)
        bytes[offset + i] =
            static_cast<std::byte>((value >> (i * 8)) & 0xffu);
}

std::array<std::byte, GuestDescriptorBytes> makeTexture3DWire(
    GuestDescriptorKind kind, std::uint32_t resourceId,
    std::uint32_t firstWSlice = 0, std::uint32_t wSize = 0) {
    std::array<std::byte, GuestDescriptorBytes> wire{};
    write32(wire, 0, GuestDescriptorMagic);
    wire[4] = std::byte{1};
    wire[5] = std::byte{0};
    wire[6] = static_cast<std::byte>(static_cast<std::uint8_t>(kind));
    wire[7] = static_cast<std::byte>(
        static_cast<std::uint8_t>(GuestTextureViewDimension::Texture3D));
    write32(wire, 8, static_cast<std::uint32_t>(DXGI_FORMAT_R8G8B8A8_UNORM));
    write32(wire, 12, resourceId);
    write32(wire, 16, 0);
    write32(wire, 20, 1);
    write32(wire, 24, firstWSlice);
    write32(wire, 28, wSize);
    return wire;
}

std::vector<std::byte> makeStream(const std::vector<Nvc1Packet>& packets) {
    const auto payloadBytes = packets.size() * GuestCommandPacketBytes;
    std::vector<std::byte> bytes(GuestCommandStreamHeaderBytes + payloadBytes);
    bytes[0] = std::byte{'N'};
    bytes[1] = std::byte{'V'};
    bytes[2] = std::byte{'C'};
    bytes[3] = std::byte{'1'};
    bytes[4] = std::byte{static_cast<std::uint8_t>(GuestCommandStreamVersion & 0xffu)};
    bytes[5] = std::byte{static_cast<std::uint8_t>((GuestCommandStreamVersion >> 8) & 0xffu)};
    bytes[6] = std::byte{static_cast<std::uint8_t>(GuestCommandStreamHeaderBytes & 0xffu)};
    bytes[7] = std::byte{static_cast<std::uint8_t>((GuestCommandStreamHeaderBytes >> 8) & 0xffu)};
    auto put = [&bytes](std::size_t offset, std::uint32_t value) {
        for (unsigned i = 0; i < 4; ++i)
            bytes[offset + i] =
                static_cast<std::byte>((value >> (i * 8)) & 0xffu);
    };
    put(8, static_cast<std::uint32_t>(packets.size()));
    put(12, static_cast<std::uint32_t>(payloadBytes));
    for (std::size_t i = 0; i < packets.size(); ++i) {
        const auto offset = GuestCommandStreamHeaderBytes +
            i * GuestCommandPacketBytes;
        bytes[offset] = static_cast<std::byte>(
            static_cast<std::uint8_t>(static_cast<std::uint16_t>(packets[i].opcode) & 0xffu));
        bytes[offset + 1] = static_cast<std::byte>(
            static_cast<std::uint8_t>((static_cast<std::uint16_t>(packets[i].opcode) >> 8) & 0xffu));
        bytes[offset + 2] = std::byte{0};
        bytes[offset + 3] = std::byte{0};
        put(offset + 4, packets[i].objectId);
        put(offset + 8, packets[i].arg0);
        put(offset + 12, packets[i].arg1);
        put(offset + 16, packets[i].arg2);
        put(offset + 20, packets[i].arg3);
    }
    return bytes;
}

void waitForFence(ID3D12Device* device, ID3D12Fence* fence,
                  UINT64 value, DWORD timeoutMs) {
    const auto completedBeforeWait = fence->GetCompletedValue();
    if (completedBeforeWait == UINT64_MAX)
        fail("D3D12 device removed before Texture3D readback",
             device->GetDeviceRemovedReason());
    if (completedBeforeWait >= value) return;

    EventGuard event{CreateEventW(nullptr, FALSE, FALSE, nullptr)};
    if (!event.value)
        throw std::runtime_error("CreateEventW failed for Texture3D smoke fence.");
    const HRESULT hr = fence->SetEventOnCompletion(value, event.value);
    if (FAILED(hr)) fail("SetEventOnCompletion(Texture3D smoke)", hr);
    const DWORD wait = WaitForSingleObject(event.value, timeoutMs);
    if (wait == WAIT_TIMEOUT) {
        const HRESULT removed = device->GetDeviceRemovedReason();
        if (FAILED(removed)) fail("D3D12 device removed during Texture3D smoke", removed);
        throw std::runtime_error("Timed out waiting for Texture3D smoke fence.");
    }
    if (wait != WAIT_OBJECT_0)
        throw std::runtime_error("WaitForSingleObject failed for Texture3D smoke.");
    const auto completed = fence->GetCompletedValue();
    if (completed == UINT64_MAX)
        fail("D3D12 device removed after Texture3D smoke",
             device->GetDeviceRemovedReason());
    if (completed < value)
        throw std::runtime_error("Texture3D smoke fence did not reach its target value.");
}

Microsoft::WRL::ComPtr<ID3D12Resource> createVolume(
    ID3D12Device* device, const char* name) {
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE3D;
    desc.Width = VolumeWidth;
    desc.Height = VolumeHeight;
    desc.DepthOrArraySize = static_cast<UINT16>(VolumeDepth);
    desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;

    Microsoft::WRL::ComPtr<ID3D12Resource> resource;
    const auto heap = heapProperties(D3D12_HEAP_TYPE_DEFAULT);
    const HRESULT hr = device->CreateCommittedResource(
        &heap, D3D12_HEAP_FLAG_NONE, &desc,
        D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&resource));
    if (FAILED(hr)) fail(name, hr);
    return resource;
}

} // namespace

std::uint64_t runTexture3DSmoke(
    ID3D12Device* device, const std::filesystem::path& shaderSource) {
    if (!device)
        throw std::invalid_argument("Texture3D smoke requires a D3D12 device.");

    auto source = createVolume(device, "CreateCommittedResource(Texture3D source)");
    auto destination = createVolume(
        device, "CreateCommittedResource(Texture3D destination)");

    D3D12_RESOURCE_DESC readbackDesc{};
    readbackDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    readbackDesc.Width = 2ull * 1024ull * 1024ull;
    readbackDesc.Height = 1;
    readbackDesc.DepthOrArraySize = 1;
    readbackDesc.MipLevels = 1;
    readbackDesc.SampleDesc.Count = 1;
    readbackDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    Microsoft::WRL::ComPtr<ID3D12Resource> readback;
    const auto readbackHeap = heapProperties(D3D12_HEAP_TYPE_READBACK);
    HRESULT hr = device->CreateCommittedResource(
        &readbackHeap, D3D12_HEAP_FLAG_NONE, &readbackDesc,
        D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback));
    if (FAILED(hr)) fail("CreateCommittedResource(Texture3D readback)", hr);

    D3D12_RESOURCE_DESC volumeDesc = source->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
    UINT rowCount = 0;
    UINT64 rowSize = 0;
    UINT64 totalBytes = 0;
    device->GetCopyableFootprints(
        &volumeDesc, 0, 1, 0, &footprint, &rowCount, &rowSize, &totalBytes);
    if (totalBytes == 0 || totalBytes > readbackDesc.Width ||
        footprint.Footprint.Depth != VolumeDepth ||
        rowCount != VolumeHeight || rowSize < VolumeWidth * 4ull)
        throw std::runtime_error("D3D12 returned invalid Texture3D readback footprints.");

    ShaderCompiler compiler("shader-cache");
    const auto fillShader = shaderSource.parent_path() / "texture_3d_fill.hlsl";
    const auto copyShader = shaderSource.parent_path() / "texture_3d_copy.hlsl";
    const auto fillPipeline = createUavComputePipeline(
        device, compiler, fillShader, L"cs_main", L"cs_6_0", 1);
    const auto copyPipeline = createTextureViewComputePipeline(
        device, compiler, copyShader, 1, 1);

    GuestDescriptorTable descriptors;
    descriptors.registerTexture3D(SourceResourceId, source.Get());
    descriptors.registerTexture3D(DestinationResourceId, destination.Get());

    const auto sourceUavWire = makeTexture3DWire(
        GuestDescriptorKind::UavTexture3D, SourceResourceId, 0, VolumeDepth);
    const auto sourceSrvWire = makeTexture3DWire(
        GuestDescriptorKind::SrvTexture3D, SourceResourceId);
    const auto destinationUavWire = makeTexture3DWire(
        GuestDescriptorKind::UavTexture3D, DestinationResourceId, 0, VolumeDepth);

    DescriptorHeapArena fillHeap(
        device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 1, true);
    auto fillView = descriptors.createTexture3DUav(sourceUavWire, fillHeap);
    if (!fillView.hasRetainedResource())
        throw std::runtime_error("Texture3D fill UAV did not retain its backing resource.");

    // Prove an invalid W interval is rejected before a descriptor slot is consumed.
    auto invalidUavWire = makeTexture3DWire(
        GuestDescriptorKind::UavTexture3D, SourceResourceId, 0, VolumeDepth + 1);
    bool rejectedBadWRange = false;
    try {
        (void)descriptors.createTexture3DUav(invalidUavWire, fillHeap);
    } catch (const std::out_of_range&) {
        rejectedBadWRange = true;
    }
    if (!rejectedBadWRange || fillHeap.liveCount() != 1 ||
        fillHeap.freeCount() != 0)
        throw std::runtime_error(
            "Texture3D UAV translator accepted an invalid W range or consumed a descriptor.");

    const std::array<GuestComputeResourceAccess, 1> fillAccesses{{
        {SourceResourceId, GuestComputeAccessKind::UnorderedWrite},
    }};
    const std::array<GuestComputeDescriptorBinding, 1> fillBindings{{
        {SourceResourceId, GuestComputeAccessKind::UnorderedWrite,
         0, 0, GuestComputeDescriptorDimension::Texture3D,
         static_cast<std::uint32_t>(DXGI_FORMAT_R8G8B8A8_UNORM), false,
         0, 1, 0, 0, 1, 0, VolumeDepth},
    }};

    GuestCommandProcessor processor;
    processor.registerResource(SourceResourceId, source.Get());
    processor.registerResource(DestinationResourceId, destination.Get());
    processor.registerComputePipeline(
        FillPipelineId, fillPipeline.state.Get(),
        fillPipeline.rootSignature.Get(), fillHeap.heap(),
        fillView.handle().gpu, fillAccesses, fillBindings,
        fillPipeline.reflectedBindings);

    // A valid descriptor identity with an excessive W range must be rejected
    // by NVC1 too, before the pipeline can enter its registry.
    auto invalidFillBinding = fillBindings;
    invalidFillBinding[0].wSize = VolumeDepth + 1;
    bool rejectedBadPipelineWRange = false;
    try {
        processor.registerComputePipeline(
            FillPipelineId + 100, fillPipeline.state.Get(),
            fillPipeline.rootSignature.Get(), fillHeap.heap(),
            fillView.handle().gpu, fillAccesses, invalidFillBinding,
            fillPipeline.reflectedBindings);
    } catch (const std::out_of_range&) {
        rejectedBadPipelineWRange = true;
    }
    if (!rejectedBadPipelineWRange ||
        processor.registeredComputePipelineCount() != 1)
        throw std::runtime_error(
            "NVC1 accepted a Texture3D UAV binding with an excessive W range.");

    DescriptorHeapArena copyHeap(
        device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 2, true);
    const std::array copyWires{sourceSrvWire, destinationUavWire};
    auto invalidCopyWires = copyWires;
    write32(invalidCopyWires[1], 28, VolumeDepth + 1);
    bool rejectedInvalidTableWRange = false;
    try {
        (void)descriptors.createTexture3DViewTable(
            invalidCopyWires, copyHeap);
    } catch (const std::out_of_range&) {
        rejectedInvalidTableWRange = true;
    }
    if (!rejectedInvalidTableWRange || copyHeap.liveCount() != 0 ||
        copyHeap.freeCount() != 2) {
        throw std::runtime_error(
            "Texture3D SRV/UAV table accepted an invalid W range or consumed descriptors.");
    }
    auto copyViews = descriptors.createTexture3DViewTable(copyWires, copyHeap);
    if (copyViews.size() != 2 ||
        !copyViews[0].hasRetainedResource() ||
        !copyViews[1].hasRetainedResource() ||
        copyViews[1].handle().index != copyViews[0].handle().index + 1)
        throw std::runtime_error(
            "Texture3D SRV/UAV table did not create contiguous retained descriptors.");

    const std::array<GuestComputeResourceAccess, 2> copyAccesses{{
        {SourceResourceId, GuestComputeAccessKind::ShaderRead},
        {DestinationResourceId, GuestComputeAccessKind::UnorderedWrite},
    }};
    const std::array<GuestComputeDescriptorBinding, 2> copyBindings{{
        {SourceResourceId, GuestComputeAccessKind::ShaderRead,
         0, 0, GuestComputeDescriptorDimension::Texture3D,
         static_cast<std::uint32_t>(DXGI_FORMAT_R8G8B8A8_UNORM), false,
         0, 1, 0, 0, 1, 0, 0},
        {DestinationResourceId, GuestComputeAccessKind::UnorderedWrite,
         0, 0, GuestComputeDescriptorDimension::Texture3D,
         static_cast<std::uint32_t>(DXGI_FORMAT_R8G8B8A8_UNORM), false,
         0, 1, 0, 0, 1, 0, VolumeDepth},
    }};
    processor.registerComputePipeline(
        CopyPipelineId, copyPipeline.state.Get(),
        copyPipeline.rootSignature.Get(), copyHeap.heap(),
        copyViews[0].handle().gpu, copyAccesses, copyBindings,
        copyPipeline.reflectedBindings);

    ResourceStateTracker states;
    states.registerResource(source.Get(), D3D12_RESOURCE_STATE_COMMON);
    states.registerResource(destination.Get(), D3D12_RESOURCE_STATE_COMMON);
    states.registerResource(readback.Get(), D3D12_RESOURCE_STATE_COPY_DEST);

    D3D12_COMMAND_QUEUE_DESC queueDesc{};
    queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> queue;
    hr = device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&queue));
    if (FAILED(hr)) fail("CreateCommandQueue(Texture3D smoke)", hr);
    Microsoft::WRL::ComPtr<ID3D12CommandAllocator> allocator;
    hr = device->CreateCommandAllocator(
        D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator));
    if (FAILED(hr)) fail("CreateCommandAllocator(Texture3D smoke)", hr);
    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> commands;
    hr = device->CreateCommandList(
        0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(),
        nullptr, IID_PPV_ARGS(&commands));
    if (FAILED(hr)) fail("CreateCommandList(Texture3D smoke)", hr);

    const std::vector<Nvc1Packet> prematureDispatch{{
        GuestCommandOpcode::Dispatch, FillPipelineId,
        VolumeWidth / ThreadGroupSize,
        VolumeHeight / ThreadGroupSize,
        VolumeDepth / ThreadGroupSize, 0}};
    bool rejectedDispatchBeforeUavBarrier = false;
    try {
        processor.record(makeStream(prematureDispatch), commands.Get(), states);
    } catch (const std::invalid_argument&) {
        rejectedDispatchBeforeUavBarrier = true;
    }
    if (!rejectedDispatchBeforeUavBarrier)
        throw std::runtime_error(
            "NVC1 accepted a Texture3D UAV dispatch while its mip was COMMON.");

    const std::vector<Nvc1Packet> fillCommands{
        {GuestCommandOpcode::BarrierSubresource, SourceResourceId,
         0, D3D12_RESOURCE_STATE_COMMON,
         D3D12_RESOURCE_STATE_UNORDERED_ACCESS, 0},
        {GuestCommandOpcode::Dispatch, FillPipelineId,
         VolumeWidth / ThreadGroupSize,
         VolumeHeight / ThreadGroupSize,
         VolumeDepth / ThreadGroupSize, 0},
        {GuestCommandOpcode::BarrierSubresource, SourceResourceId,
         0, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
         D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, 0},
        {GuestCommandOpcode::BarrierSubresource, DestinationResourceId,
         0, D3D12_RESOURCE_STATE_COMMON,
         D3D12_RESOURCE_STATE_UNORDERED_ACCESS, 0},
        {GuestCommandOpcode::Dispatch, CopyPipelineId,
         VolumeWidth / ThreadGroupSize,
         VolumeHeight / ThreadGroupSize,
         VolumeDepth / ThreadGroupSize, 0},
        {GuestCommandOpcode::BarrierSubresource, DestinationResourceId,
         0, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
         D3D12_RESOURCE_STATE_COPY_SOURCE, 0},
    };
    processor.record(makeStream(fillCommands), commands.Get(), states);

    D3D12_TEXTURE_COPY_LOCATION sourceLocation{};
    sourceLocation.pResource = destination.Get();
    sourceLocation.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    sourceLocation.SubresourceIndex = 0;
    D3D12_TEXTURE_COPY_LOCATION readbackLocation{};
    readbackLocation.pResource = readback.Get();
    readbackLocation.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    readbackLocation.PlacedFootprint = footprint;
    commands->CopyTextureRegion(
        &readbackLocation, 0, 0, 0, &sourceLocation, nullptr);

    hr = commands->Close();
    if (FAILED(hr)) fail("Close(Texture3D smoke)", hr);
    Microsoft::WRL::ComPtr<ID3D12Fence> fence;
    hr = device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence));
    if (FAILED(hr)) fail("CreateFence(Texture3D smoke)", hr);
    ID3D12CommandList* submitted[] = {commands.Get()};
    queue->ExecuteCommandLists(1, submitted);
    constexpr UINT64 FenceValue = 1;
    hr = queue->Signal(fence.Get(), FenceValue);
    if (FAILED(hr)) fail("Signal(Texture3D smoke)", hr);
    waitForFence(device, fence.Get(), FenceValue, 30000);

    D3D12_RANGE readRange{0, static_cast<SIZE_T>(totalBytes)};
    void* mapped = nullptr;
    hr = readback->Map(0, &readRange, &mapped);
    if (FAILED(hr)) fail("Map(Texture3D readback)", hr);
    const auto* data = static_cast<const std::uint8_t*>(mapped);
    std::uint64_t verifiedVoxels = 0;
    for (UINT z = 0; z < VolumeDepth; ++z) {
        for (UINT y = 0; y < VolumeHeight; ++y) {
            const auto* row = data + footprint.Offset +
                static_cast<SIZE_T>(z) * footprint.Footprint.RowPitch *
                    footprint.Footprint.Height +
                static_cast<SIZE_T>(y) * footprint.Footprint.RowPitch;
            for (UINT x = 0; x < VolumeWidth; ++x) {
                const auto* pixel = row + static_cast<SIZE_T>(x) * 4;
                const int sourceRed = 24 + static_cast<int>(x % 7) * 28;
                const int sourceGreen = 16 + static_cast<int>(y % 9) * 24;
                const int sourceBlue = 32 + static_cast<int>(z % 5) * 40;
                const bool matches =
                    std::abs(static_cast<int>(pixel[0]) - sourceBlue) <= 1 &&
                    std::abs(static_cast<int>(pixel[1]) - sourceGreen) <= 1 &&
                    std::abs(static_cast<int>(pixel[2]) - sourceRed) <= 1 &&
                    pixel[3] == 255;
                if (!matches) {
                    const D3D12_RANGE noWrites{0, 0};
                    readback->Unmap(0, &noWrites);
                    throw std::runtime_error(
                        "Texture3D SRV-to-UAV readback mismatch at voxel (" +
                        std::to_string(x) + ", " + std::to_string(y) + ", " +
                        std::to_string(z) + ").");
                }
                ++verifiedVoxels;
            }
        }
    }
    const D3D12_RANGE noWrites{0, 0};
    readback->Unmap(0, &noWrites);
    return verifiedVoxels;
}

} // namespace nullvi
