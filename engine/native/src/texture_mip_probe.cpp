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

constexpr UINT BaseWidth = 64;
constexpr UINT BaseHeight = 64;
constexpr UINT MipCount = 4;
constexpr UINT ThreadGroupSize = 8;
constexpr std::uint32_t TextureResourceId = 0x4e5603f0u;
constexpr std::uint32_t FirstPipelineId = 0x4e560300u;

struct EventGuard {
    HANDLE value{};
    ~EventGuard() {
        if (value) CloseHandle(value);
    }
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

void write16(std::vector<std::byte>& bytes, std::size_t offset,
             std::uint16_t value) {
    bytes[offset] = static_cast<std::byte>(value & 0xffu);
    bytes[offset + 1] = static_cast<std::byte>((value >> 8) & 0xffu);
}

void write32(std::vector<std::byte>& bytes, std::size_t offset,
             std::uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) {
        bytes[offset + i] =
            static_cast<std::byte>((value >> (i * 8)) & 0xffu);
    }
}

std::vector<std::byte> makeStream(const std::vector<Nvc1Packet>& packets) {
    const auto payloadBytes = packets.size() * GuestCommandPacketBytes;
    std::vector<std::byte> bytes(GuestCommandStreamHeaderBytes + payloadBytes);
    bytes[0] = std::byte{'N'};
    bytes[1] = std::byte{'V'};
    bytes[2] = std::byte{'C'};
    bytes[3] = std::byte{'1'};
    write16(bytes, 4, GuestCommandStreamVersion);
    write16(bytes, 6, static_cast<std::uint16_t>(GuestCommandStreamHeaderBytes));
    write32(bytes, 8, static_cast<std::uint32_t>(packets.size()));
    write32(bytes, 12, static_cast<std::uint32_t>(payloadBytes));
    for (std::size_t i = 0; i < packets.size(); ++i) {
        const auto offset = GuestCommandStreamHeaderBytes +
            i * GuestCommandPacketBytes;
        write16(bytes, offset, static_cast<std::uint16_t>(packets[i].opcode));
        write16(bytes, offset + 2, 0);
        write32(bytes, offset + 4, packets[i].objectId);
        write32(bytes, offset + 8, packets[i].arg0);
        write32(bytes, offset + 12, packets[i].arg1);
        write32(bytes, offset + 16, packets[i].arg2);
        write32(bytes, offset + 20, packets[i].arg3);
    }
    return bytes;
}

void waitForFence(ID3D12Device* device, ID3D12Fence* fence,
                  UINT64 value, DWORD timeoutMs) {
    if (fence->GetCompletedValue() == UINT64_MAX) {
        fail("D3D12 device removed before mip readback",
             device->GetDeviceRemovedReason());
    }
    if (fence->GetCompletedValue() >= value) return;

    EventGuard event{CreateEventW(nullptr, FALSE, FALSE, nullptr)};
    if (!event.value)
        throw std::runtime_error("CreateEventW failed for mip smoke fence.");
    HRESULT hr = fence->SetEventOnCompletion(value, event.value);
    if (FAILED(hr)) fail("SetEventOnCompletion(mip smoke)", hr);
    const DWORD wait = WaitForSingleObject(event.value, timeoutMs);
    if (wait == WAIT_TIMEOUT) {
        const HRESULT removed = device->GetDeviceRemovedReason();
        if (FAILED(removed)) fail("D3D12 device removed during mip smoke", removed);
        throw std::runtime_error("Timed out waiting for Texture2D mip smoke fence.");
    }
    if (wait != WAIT_OBJECT_0)
        throw std::runtime_error("WaitForSingleObject failed for Texture2D mip smoke.");
    const auto completed = fence->GetCompletedValue();
    if (completed == UINT64_MAX)
        fail("D3D12 device removed after mip smoke", device->GetDeviceRemovedReason());
    if (completed < value)
        throw std::runtime_error("Texture2D mip smoke fence did not reach its target value.");
}

} // namespace

std::uint64_t runTextureMipSubresourceSmoke(
    ID3D12Device* device, const std::filesystem::path& shaderSource) {
    if (!device)
        throw std::invalid_argument("Texture mip smoke requires a D3D12 device.");

    D3D12_RESOURCE_DESC textureDesc{};
    textureDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    textureDesc.Width = BaseWidth;
    textureDesc.Height = BaseHeight;
    textureDesc.DepthOrArraySize = 1;
    textureDesc.MipLevels = MipCount;
    textureDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    textureDesc.SampleDesc.Count = 1;
    textureDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    textureDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;

    const auto defaultHeap = heapProperties(D3D12_HEAP_TYPE_DEFAULT);
    Microsoft::WRL::ComPtr<ID3D12Resource> texture;
    HRESULT hr = device->CreateCommittedResource(
        &defaultHeap, D3D12_HEAP_FLAG_NONE, &textureDesc,
        D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&texture));
    if (FAILED(hr)) fail("CreateCommittedResource(4-mip texture)", hr);

    std::array<D3D12_PLACED_SUBRESOURCE_FOOTPRINT, MipCount> footprints{};
    std::array<UINT, MipCount> rowCounts{};
    std::array<UINT64, MipCount> rowSizes{};
    UINT64 totalBytes = 0;
    device->GetCopyableFootprints(
        &textureDesc, 0, MipCount, 0, footprints.data(),
        rowCounts.data(), rowSizes.data(), &totalBytes);
    if (totalBytes == 0)
        throw std::runtime_error("D3D12 returned an invalid mip readback footprint size.");

    D3D12_RESOURCE_DESC readbackDesc{};
    readbackDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    readbackDesc.Width = totalBytes;
    readbackDesc.Height = 1;
    readbackDesc.DepthOrArraySize = 1;
    readbackDesc.MipLevels = 1;
    readbackDesc.SampleDesc.Count = 1;
    readbackDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    const auto readbackHeap = heapProperties(D3D12_HEAP_TYPE_READBACK);
    Microsoft::WRL::ComPtr<ID3D12Resource> readback;
    hr = device->CreateCommittedResource(
        &readbackHeap, D3D12_HEAP_FLAG_NONE, &readbackDesc,
        D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback));
    if (FAILED(hr)) fail("CreateCommittedResource(mip readback)", hr);

    ShaderCompiler compiler("shader-cache");
    const auto mipShader = shaderSource.parent_path() / "texture_mip_fill.hlsl";
    const auto pipeline = createUavComputePipeline(
        device, compiler, mipShader, L"cs_main", L"cs_6_0", 1);

    DescriptorHeapArena shaderHeap(
        device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, MipCount, true);
    DescriptorHeapArena clearHeap(
        device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, MipCount, false);
    GuestDescriptorTable guestDescriptors;
    guestDescriptors.registerTexture2D(TextureResourceId, texture.Get());

    std::array<std::array<std::byte, GuestDescriptorBytes>, MipCount> wires{};
    auto putWire32 = [](auto& bytes, std::size_t offset, std::uint32_t value) {
        for (unsigned i = 0; i < 4; ++i)
            bytes[offset + i] =
                static_cast<std::byte>((value >> (i * 8)) & 0xffu);
    };
    for (UINT mip = 0; mip < MipCount; ++mip) {
        auto& wire = wires[mip];
        putWire32(wire, 0, GuestDescriptorMagic);
        wire[4] = std::byte{1};
        wire[5] = std::byte{0};
        wire[6] = static_cast<std::byte>(
            static_cast<std::uint8_t>(GuestDescriptorKind::UavTexture2D));
        wire[7] = std::byte{2};
        putWire32(wire, 8, static_cast<std::uint32_t>(DXGI_FORMAT_R8G8B8A8_UNORM));
        putWire32(wire, 12, TextureResourceId);
        putWire32(wire, 16, mip);
        putWire32(wire, 20, 1);
        putWire32(wire, 24, 0);
        putWire32(wire, 28, 0);
    }

    auto shaderViews = guestDescriptors.createTexture2DUavTable(wires, shaderHeap);

    // Confirm that an SRV can select a bounded multi-mip window independently
    // of the one-mip UAV descriptors used for dispatch.
    DescriptorHeapArena srvValidationHeap(
        device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 1, false);
    auto srvWindowWire = wires[0];
    srvWindowWire[6] = static_cast<std::byte>(
        static_cast<std::uint8_t>(GuestDescriptorKind::SrvTexture2D));
    putWire32(srvWindowWire, 16, 1);
    putWire32(srvWindowWire, 20, 3);
    auto srvWindow = guestDescriptors.createTexture2DSrv(
        srvWindowWire, srvValidationHeap);
    if (!srvWindow.hasRetainedResource()) {
        throw std::runtime_error(
            "Multi-mip Texture2D SRV descriptor did not retain its resource.");
    }
    auto invalidSrvWindowWire = srvWindowWire;
    putWire32(invalidSrvWindowWire, 16, 3);
    putWire32(invalidSrvWindowWire, 20, 2);
    bool rejectedOutOfRangeSrvWindow = false;
    try {
        (void)guestDescriptors.createTexture2DSrv(
            invalidSrvWindowWire, srvValidationHeap);
    } catch (const std::out_of_range&) {
        rejectedOutOfRangeSrvWindow = true;
    }
    if (!rejectedOutOfRangeSrvWindow || srvValidationHeap.liveCount() != 1) {
        throw std::runtime_error(
            "Texture2D SRV translator accepted an out-of-range mip window or consumed a slot.");
    }

    auto clearViews = clearHeap.allocateContiguous(MipCount);
    if (shaderViews.size() != MipCount || clearViews.size() != MipCount)
        throw std::runtime_error("Could not allocate one UAV view for each texture mip.");

    for (UINT mip = 0; mip < MipCount; ++mip) {
        D3D12_UNORDERED_ACCESS_VIEW_DESC view{};
        view.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        view.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
        view.Texture2D.MipSlice = mip;
        clearHeap.writeUnorderedAccessView(clearViews[mip], texture.Get(), &view);
    }

    GuestCommandProcessor processor;
    processor.registerResource(TextureResourceId, texture.Get());
    ResourceStateTracker states;
    states.registerResource(texture.Get(), D3D12_RESOURCE_STATE_COMMON);
    states.registerResource(readback.Get(), D3D12_RESOURCE_STATE_COPY_DEST);

    for (UINT mip = 0; mip < MipCount; ++mip) {
        const auto decoded = decodeGuestTexture2DDescriptor(wires[mip]);
        if (decoded.kind != GuestDescriptorKind::UavTexture2D ||
            decoded.resourceId != TextureResourceId) {
            throw std::runtime_error(
                "Decoded NVD1 mip descriptor identity does not match the smoke resource.");
        }
        const std::array<GuestComputeResourceAccess, 1> accesses{{
            {decoded.resourceId, GuestComputeAccessKind::UnorderedWrite},
        }};
        const std::array<GuestComputeDescriptorBinding, 1> bindings{{
            {decoded.resourceId, GuestComputeAccessKind::UnorderedWrite,
             0, 0, GuestComputeDescriptorDimension::Texture2D,
             static_cast<std::uint32_t>(decoded.format), false,
             decoded.mostDetailedMip, decoded.mipLevels, decoded.planeSlice},
        }};
        processor.registerComputePipeline(
            FirstPipelineId + mip, pipeline.state.Get(),
            pipeline.rootSignature.Get(), shaderHeap.heap(),
            shaderViews[mip].handle().gpu, accesses, bindings,
            pipeline.reflectedBindings);
    }

    {
        const std::array<GuestComputeResourceAccess, 1> accesses{{
            {TextureResourceId, GuestComputeAccessKind::UnorderedWrite},
        }};
        const std::array<GuestComputeDescriptorBinding, 1> invalidMipBinding{{
            {TextureResourceId, GuestComputeAccessKind::UnorderedWrite,
             0, 0, GuestComputeDescriptorDimension::Texture2D,
             static_cast<std::uint32_t>(DXGI_FORMAT_R8G8B8A8_UNORM), false,
             MipCount, 1, 0},
        }};
        bool rejectedOutOfRangeMip = false;
        try {
            processor.registerComputePipeline(
                FirstPipelineId + 100, pipeline.state.Get(),
                pipeline.rootSignature.Get(), shaderHeap.heap(),
                shaderViews[0].handle().gpu, accesses, invalidMipBinding,
                pipeline.reflectedBindings);
        } catch (const std::out_of_range&) {
            rejectedOutOfRangeMip = true;
        }
        if (!rejectedOutOfRangeMip ||
            processor.registeredComputePipelineCount() != MipCount) {
            throw std::runtime_error(
                "NVC1 accepted a Texture2D descriptor whose mip slice exceeds the resource.");
        }
    }

    D3D12_COMMAND_QUEUE_DESC queueDesc{};
    queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> queue;
    hr = device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&queue));
    if (FAILED(hr)) fail("CreateCommandQueue(mip smoke)", hr);

    Microsoft::WRL::ComPtr<ID3D12CommandAllocator> allocator;
    hr = device->CreateCommandAllocator(
        D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator));
    if (FAILED(hr)) fail("CreateCommandAllocator(mip smoke)", hr);
    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> commands;
    hr = device->CreateCommandList(
        0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(),
        nullptr, IID_PPV_ARGS(&commands));
    if (FAILED(hr)) fail("CreateCommandList(mip smoke)", hr);

    {
        const std::vector<Nvc1Packet> prematureDispatch{{
            GuestCommandOpcode::Dispatch, FirstPipelineId,
            BaseWidth / ThreadGroupSize, BaseHeight / ThreadGroupSize, 1, 0}};
        bool rejectedDispatchInCommonState = false;
        try {
            processor.record(makeStream(prematureDispatch), commands.Get(), states);
        } catch (const std::invalid_argument&) {
            rejectedDispatchInCommonState = true;
        }
        if (!rejectedDispatchInCommonState) {
            throw std::runtime_error(
                "NVC1 accepted a mip UAV dispatch before its mip entered UNORDERED_ACCESS.");
        }

        const std::vector<Nvc1Packet> invalidMipBarrier{{
            GuestCommandOpcode::BarrierSubresource, TextureResourceId,
            MipCount, D3D12_RESOURCE_STATE_COMMON,
            D3D12_RESOURCE_STATE_UNORDERED_ACCESS, 0}};
        bool rejectedOutOfRangeSubresource = false;
        try {
            processor.record(makeStream(invalidMipBarrier), commands.Get(), states);
        } catch (const std::out_of_range&) {
            rejectedOutOfRangeSubresource = true;
        }
        if (!rejectedOutOfRangeSubresource) {
            throw std::runtime_error(
                "NVC1 accepted a subresource barrier beyond the texture mip count.");
        }

        const std::vector<Nvc1Packet> invalidAfterValidBarrier{
            {GuestCommandOpcode::BarrierSubresource, TextureResourceId,
             0, D3D12_RESOURCE_STATE_COMMON,
             D3D12_RESOURCE_STATE_UNORDERED_ACCESS, 0},
            {GuestCommandOpcode::Dispatch, FirstPipelineId + 1,
             (BaseWidth / 2) / ThreadGroupSize,
             (BaseHeight / 2) / ThreadGroupSize, 1, 0}};
        bool rejectedWholeStream = false;
        try {
            processor.record(
                makeStream(invalidAfterValidBarrier), commands.Get(), states);
        } catch (const std::invalid_argument&) {
            rejectedWholeStream = true;
        }
        if (!rejectedWholeStream ||
            states.state(texture.Get(), 0) != D3D12_RESOURCE_STATE_COMMON ||
            states.state(texture.Get(), 1) != D3D12_RESOURCE_STATE_COMMON) {
            throw std::runtime_error(
                "NVC1 partially applied a valid mip barrier before rejecting a later invalid dispatch.");
        }
    }

    std::vector<Nvc1Packet> transitionToUav;
    transitionToUav.reserve(MipCount);
    for (UINT mip = 0; mip < MipCount; ++mip) {
        transitionToUav.push_back({
            GuestCommandOpcode::BarrierSubresource, TextureResourceId,
            mip, D3D12_RESOURCE_STATE_COMMON,
            D3D12_RESOURCE_STATE_UNORDERED_ACCESS, 0});
    }
    processor.record(makeStream(transitionToUav), commands.Get(), states);

    ID3D12DescriptorHeap* boundHeaps[] = {shaderHeap.heap()};
    commands->SetDescriptorHeaps(1, boundHeaps);
    const float clearValue[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    for (UINT mip = 0; mip < MipCount; ++mip) {
        commands->ClearUnorderedAccessViewFloat(
            shaderViews[mip].handle().gpu, clearViews[mip].handle().cpu,
            texture.Get(), clearValue, 0, nullptr);
    }
    // Order the four clears before the following compute UAV writes.
    states.uavBarrier(commands.Get(), texture.Get());

    std::vector<Nvc1Packet> dispatchAndCopyTransitions;
    dispatchAndCopyTransitions.reserve(MipCount * 2);
    for (UINT mip = 0; mip < MipCount; ++mip) {
        const UINT width = std::max(1u, BaseWidth >> mip);
        const UINT height = std::max(1u, BaseHeight >> mip);
        dispatchAndCopyTransitions.push_back({
            GuestCommandOpcode::Dispatch, FirstPipelineId + mip,
            (width + ThreadGroupSize - 1) / ThreadGroupSize,
            (height + ThreadGroupSize - 1) / ThreadGroupSize, 1, 0});
        dispatchAndCopyTransitions.push_back({
            GuestCommandOpcode::BarrierSubresource, TextureResourceId,
            mip, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
            D3D12_RESOURCE_STATE_COPY_SOURCE, 0});
    }
    processor.record(makeStream(dispatchAndCopyTransitions), commands.Get(), states);

    for (UINT mip = 0; mip < MipCount; ++mip) {
        if (states.state(texture.Get(), mip) != D3D12_RESOURCE_STATE_COPY_SOURCE) {
            throw std::runtime_error(
                "NVC1 did not transition every mip to COPY_SOURCE before readback.");
        }
        D3D12_TEXTURE_COPY_LOCATION destination{};
        destination.pResource = readback.Get();
        destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        destination.PlacedFootprint = footprints[mip];

        D3D12_TEXTURE_COPY_LOCATION source{};
        source.pResource = texture.Get();
        source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        source.SubresourceIndex = mip;
        commands->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
    }

    hr = commands->Close();
    if (FAILED(hr)) fail("Close(mip smoke command list)", hr);
    Microsoft::WRL::ComPtr<ID3D12Fence> fence;
    hr = device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence));
    if (FAILED(hr)) fail("CreateFence(mip smoke)", hr);
    ID3D12CommandList* submitted[] = {commands.Get()};
    queue->ExecuteCommandLists(1, submitted);
    constexpr UINT64 FenceValue = 1;
    hr = queue->Signal(fence.Get(), FenceValue);
    if (FAILED(hr)) fail("Signal(mip smoke)", hr);
    waitForFence(device, fence.Get(), FenceValue, 30000);

    D3D12_RANGE readRange{0, static_cast<SIZE_T>(totalBytes)};
    void* mapped = nullptr;
    hr = readback->Map(0, &readRange, &mapped);
    if (FAILED(hr)) fail("Map(mip smoke readback)", hr);
    const auto* data = static_cast<const std::uint8_t*>(mapped);
    std::uint64_t verifiedPixels = 0;
    for (UINT mip = 0; mip < MipCount; ++mip) {
        const UINT width = std::max(1u, BaseWidth >> mip);
        const UINT height = std::max(1u, BaseHeight >> mip);
        for (UINT y = 0; y < height; ++y) {
            const auto* row = data + footprints[mip].Offset +
                static_cast<SIZE_T>(y) * footprints[mip].Footprint.RowPitch;
            for (UINT x = 0; x < width; ++x) {
                const auto* pixel = row + static_cast<SIZE_T>(x) * 4;
                const int expectedR = 64 + static_cast<int>(x % 4) * 32;
                const int expectedG = 96 + static_cast<int>(y % 4) * 32;
                const bool matches =
                    std::abs(static_cast<int>(pixel[0]) - expectedR) <= 1 &&
                    std::abs(static_cast<int>(pixel[1]) - expectedG) <= 1 &&
                    std::abs(static_cast<int>(pixel[2]) - 192) <= 1 &&
                    pixel[3] == 255;
                if (!matches) {
                    const D3D12_RANGE noWrites{0, 0};
                    readback->Unmap(0, &noWrites);
                    throw std::runtime_error(
                        "Texture mip readback mismatch at mip " +
                        std::to_string(mip) + ", pixel (" +
                        std::to_string(x) + ", " + std::to_string(y) + ").");
                }
                ++verifiedPixels;
            }
        }
    }
    const D3D12_RANGE noWrites{0, 0};
    readback->Unmap(0, &noWrites);
    return verifiedPixels;
}

std::uint64_t runTexture2DArraySubresourceSmoke(
    ID3D12Device* device, const std::filesystem::path& shaderSource) {
    if (!device)
        throw std::invalid_argument("Texture2DArray smoke requires a D3D12 device.");

    constexpr UINT ArrayWidth = 32;
    constexpr UINT ArrayHeight = 32;
    constexpr UINT ArrayMipCount = 3;
    constexpr UINT ArraySliceCount = 2;
    constexpr UINT SubresourceCount = ArrayMipCount * ArraySliceCount;
    constexpr std::uint32_t ArrayResourceId = 0x4e5603e0u;
    constexpr std::uint32_t ArrayPipelineBase = 0x4e560380u;

    D3D12_RESOURCE_DESC textureDesc{};
    textureDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    textureDesc.Width = ArrayWidth;
    textureDesc.Height = ArrayHeight;
    textureDesc.DepthOrArraySize = static_cast<UINT16>(ArraySliceCount);
    textureDesc.MipLevels = static_cast<UINT16>(ArrayMipCount);
    textureDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    textureDesc.SampleDesc.Count = 1;
    textureDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    textureDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;

    const auto defaultHeap = heapProperties(D3D12_HEAP_TYPE_DEFAULT);
    Microsoft::WRL::ComPtr<ID3D12Resource> texture;
    HRESULT hr = device->CreateCommittedResource(
        &defaultHeap, D3D12_HEAP_FLAG_NONE, &textureDesc,
        D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&texture));
    if (FAILED(hr)) fail("CreateCommittedResource(Texture2DArray)", hr);

    std::array<D3D12_PLACED_SUBRESOURCE_FOOTPRINT, SubresourceCount> footprints{};
    std::array<UINT, SubresourceCount> rowCounts{};
    std::array<UINT64, SubresourceCount> rowSizes{};
    UINT64 totalBytes = 0;
    device->GetCopyableFootprints(
        &textureDesc, 0, SubresourceCount, 0, footprints.data(),
        rowCounts.data(), rowSizes.data(), &totalBytes);
    if (totalBytes == 0)
        throw std::runtime_error("D3D12 returned invalid Texture2DArray readback footprints.");

    D3D12_RESOURCE_DESC readbackDesc{};
    readbackDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    readbackDesc.Width = totalBytes;
    readbackDesc.Height = 1;
    readbackDesc.DepthOrArraySize = 1;
    readbackDesc.MipLevels = 1;
    readbackDesc.SampleDesc.Count = 1;
    readbackDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    const auto readbackHeap = heapProperties(D3D12_HEAP_TYPE_READBACK);
    Microsoft::WRL::ComPtr<ID3D12Resource> readback;
    hr = device->CreateCommittedResource(
        &readbackHeap, D3D12_HEAP_FLAG_NONE, &readbackDesc,
        D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback));
    if (FAILED(hr)) fail("CreateCommittedResource(Texture2DArray readback)", hr);

    ShaderCompiler compiler("shader-cache");
    const auto arrayShader = shaderSource.parent_path() / "texture_array_fill.hlsl";
    const auto pipeline = createUavComputePipeline(
        device, compiler, arrayShader, L"cs_main", L"cs_6_0", 1);

    GuestDescriptorTable guestDescriptors;
    guestDescriptors.registerTexture2D(ArrayResourceId, texture.Get());
    std::array<std::array<std::byte, GuestDescriptorBytes>, SubresourceCount> wires{};
    const auto writeWire32 = [](auto& bytes, std::size_t offset, std::uint32_t value) {
        for (unsigned byte = 0; byte < 4; ++byte)
            bytes[offset + byte] =
                static_cast<std::byte>((value >> (byte * 8)) & 0xffu);
    };
    for (UINT slice = 0; slice < ArraySliceCount; ++slice) {
        for (UINT mip = 0; mip < ArrayMipCount; ++mip) {
            const UINT index = slice * ArrayMipCount + mip;
            auto& wire = wires[index];
            writeWire32(wire, 0, GuestDescriptorMagic);
            wire[4] = std::byte{1};
            wire[5] = std::byte{0};
            wire[6] = static_cast<std::byte>(
                static_cast<std::uint8_t>(GuestDescriptorKind::UavTexture2D));
            wire[7] = static_cast<std::byte>(
                static_cast<std::uint8_t>(GuestTextureViewDimension::Texture2DArray));
            writeWire32(wire, 8, static_cast<std::uint32_t>(DXGI_FORMAT_R8G8B8A8_UNORM));
            writeWire32(wire, 12, ArrayResourceId);
            writeWire32(wire, 16, mip);
            writeWire32(wire, 20, 1);
            writeWire32(wire, 24, slice);
            writeWire32(wire, 28, 1);
        }
    }

    DescriptorHeapArena shaderHeap(
        device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, SubresourceCount, true);
    DescriptorHeapArena clearHeap(
        device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, SubresourceCount, false);
    auto invalidArrayWires = wires;
    writeWire32(invalidArrayWires[0], 24, ArraySliceCount);
    bool rejectedArrayUavRange = false;
    try {
        (void)guestDescriptors.createTexture2DUavTable(
            invalidArrayWires, shaderHeap);
    } catch (const std::out_of_range&) {
        rejectedArrayUavRange = true;
    }
    if (!rejectedArrayUavRange || shaderHeap.liveCount() != 0 ||
        shaderHeap.freeCount() != SubresourceCount) {
        throw std::runtime_error(
            "Texture2DArray UAV table accepted an out-of-range slice or consumed descriptors.");
    }

    auto shaderViews = guestDescriptors.createTexture2DUavTable(wires, shaderHeap);
    auto clearViews = clearHeap.allocateContiguous(SubresourceCount);
    if (shaderViews.size() != SubresourceCount ||
        clearViews.size() != SubresourceCount) {
        throw std::runtime_error("Could not allocate Texture2DArray per-slice/per-mip UAV views.");
    }

    for (UINT slice = 0; slice < ArraySliceCount; ++slice) {
        for (UINT mip = 0; mip < ArrayMipCount; ++mip) {
            const UINT index = slice * ArrayMipCount + mip;
            const auto decoded = decodeGuestTexture2DDescriptor(wires[index]);
            if (decoded.dimension != GuestTextureViewDimension::Texture2DArray ||
                decoded.resourceId != ArrayResourceId ||
                decoded.firstArraySlice != slice || decoded.arraySize != 1 ||
                decoded.mostDetailedMip != mip || decoded.mipLevels != 1) {
                throw std::runtime_error(
                    "Decoded NVD1 Texture2DArray descriptor identity or range mismatch.");
            }
            D3D12_UNORDERED_ACCESS_VIEW_DESC clearView{};
            clearView.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            clearView.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2DARRAY;
            clearView.Texture2DArray.MipSlice = mip;
            clearView.Texture2DArray.FirstArraySlice = slice;
            clearView.Texture2DArray.ArraySize = 1;
            clearView.Texture2DArray.PlaneSlice = 0;
            clearHeap.writeUnorderedAccessView(
                clearViews[index], texture.Get(), &clearView);
        }
    }

    // Also create an SRV selecting only array slice 1 and a bounded mip window.
    DescriptorHeapArena srvHeap(
        device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 1, false);
    auto srvWire = wires[ArrayMipCount];
    srvWire[6] = static_cast<std::byte>(
        static_cast<std::uint8_t>(GuestDescriptorKind::SrvTexture2D));
    writeWire32(srvWire, 16, 0);
    writeWire32(srvWire, 20, 2);
    writeWire32(srvWire, 24, 1);
    writeWire32(srvWire, 28, 1);
    auto arraySrv = guestDescriptors.createTexture2DSrv(srvWire, srvHeap);
    if (!arraySrv.hasRetainedResource()) {
        throw std::runtime_error("Texture2DArray SRV did not retain its backing resource.");
    }
    auto invalidArraySrvWire = srvWire;
    writeWire32(invalidArraySrvWire, 24, ArraySliceCount - 1);
    writeWire32(invalidArraySrvWire, 28, 2);
    bool rejectedArraySrvRange = false;
    try {
        (void)guestDescriptors.createTexture2DSrv(invalidArraySrvWire, srvHeap);
    } catch (const std::out_of_range&) {
        rejectedArraySrvRange = true;
    }
    if (!rejectedArraySrvRange || srvHeap.liveCount() != 1) {
        throw std::runtime_error(
            "Texture2DArray SRV accepted an out-of-range slice range or consumed a slot.");
    }

    // Exercise the mixed table path with a Texture2DArray SRV followed by
    // a Texture2DArray UAV. Both entries must be translated atomically.
    auto mixedArrayWires = std::array{
        srvWire,
        wires[0],
    };
    DescriptorHeapArena mixedArrayHeap(
        device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 2, true);
    auto invalidMixedArrayWires = mixedArrayWires;
    writeWire32(invalidMixedArrayWires[1], 24, ArraySliceCount);
    bool rejectedMixedArrayRange = false;
    try {
        (void)guestDescriptors.createTexture2DViewTable(
            invalidMixedArrayWires, mixedArrayHeap);
    } catch (const std::out_of_range&) {
        rejectedMixedArrayRange = true;
    }
    if (!rejectedMixedArrayRange || mixedArrayHeap.liveCount() != 0 ||
        mixedArrayHeap.freeCount() != 2) {
        throw std::runtime_error(
            "Mixed Texture2DArray view table accepted an invalid slice or consumed descriptors.");
    }
    auto mixedArrayViews = guestDescriptors.createTexture2DViewTable(
        mixedArrayWires, mixedArrayHeap);
    if (mixedArrayViews.size() != 2 ||
        !mixedArrayViews[0].hasRetainedResource() ||
        !mixedArrayViews[1].hasRetainedResource() ||
        mixedArrayViews[1].handle().index != mixedArrayViews[0].handle().index + 1) {
        throw std::runtime_error(
            "Mixed Texture2DArray SRV/UAV table did not create two retained contiguous views.");
    }

    GuestCommandProcessor processor;
    processor.registerResource(ArrayResourceId, texture.Get());
    ResourceStateTracker states;
    states.registerResource(texture.Get(), D3D12_RESOURCE_STATE_COMMON);
    states.registerResource(readback.Get(), D3D12_RESOURCE_STATE_COPY_DEST);

    for (UINT slice = 0; slice < ArraySliceCount; ++slice) {
        for (UINT mip = 0; mip < ArrayMipCount; ++mip) {
            const UINT index = slice * ArrayMipCount + mip;
            const auto decoded = decodeGuestTexture2DDescriptor(wires[index]);
            const std::array<GuestComputeResourceAccess, 1> accesses{{
                {decoded.resourceId, GuestComputeAccessKind::UnorderedWrite},
            }};
            const std::array<GuestComputeDescriptorBinding, 1> bindings{{
                {decoded.resourceId, GuestComputeAccessKind::UnorderedWrite,
                 0, 0, GuestComputeDescriptorDimension::Texture2DArray,
                 static_cast<std::uint32_t>(decoded.format), false,
                 decoded.mostDetailedMip, decoded.mipLevels, decoded.planeSlice,
                 decoded.firstArraySlice, decoded.arraySize},
            }};
            processor.registerComputePipeline(
                ArrayPipelineBase + index, pipeline.state.Get(),
                pipeline.rootSignature.Get(), shaderHeap.heap(),
                shaderViews[index].handle().gpu, accesses, bindings,
                pipeline.reflectedBindings);
        }
    }

    {
        const std::array<GuestComputeResourceAccess, 1> accesses{{
            {ArrayResourceId, GuestComputeAccessKind::UnorderedWrite},
        }};
        const std::array<GuestComputeDescriptorBinding, 1> invalidBindings{{
            {ArrayResourceId, GuestComputeAccessKind::UnorderedWrite,
             0, 0, GuestComputeDescriptorDimension::Texture2DArray,
             static_cast<std::uint32_t>(DXGI_FORMAT_R8G8B8A8_UNORM), false,
             0, 1, 0, ArraySliceCount, 1},
        }};
        bool rejectedPipelineSliceRange = false;
        try {
            processor.registerComputePipeline(
                ArrayPipelineBase + 100, pipeline.state.Get(),
                pipeline.rootSignature.Get(), shaderHeap.heap(),
                shaderViews[0].handle().gpu, accesses, invalidBindings,
                pipeline.reflectedBindings);
        } catch (const std::out_of_range&) {
            rejectedPipelineSliceRange = true;
        }
        if (!rejectedPipelineSliceRange ||
            processor.registeredComputePipelineCount() != SubresourceCount) {
            throw std::runtime_error(
                "NVC1 accepted an out-of-range Texture2DArray binding.");
        }
    }

    D3D12_COMMAND_QUEUE_DESC queueDesc{};
    queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> queue;
    hr = device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&queue));
    if (FAILED(hr)) fail("CreateCommandQueue(Texture2DArray)", hr);

    Microsoft::WRL::ComPtr<ID3D12CommandAllocator> allocator;
    hr = device->CreateCommandAllocator(
        D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator));
    if (FAILED(hr)) fail("CreateCommandAllocator(Texture2DArray)", hr);
    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> commands;
    hr = device->CreateCommandList(
        0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(),
        nullptr, IID_PPV_ARGS(&commands));
    if (FAILED(hr)) fail("CreateCommandList(Texture2DArray)", hr);

    {
        const std::vector<Nvc1Packet> prematureDispatch{{
            GuestCommandOpcode::Dispatch, ArrayPipelineBase,
            ArrayWidth / ThreadGroupSize, ArrayHeight / ThreadGroupSize, 1, 0}};
        bool rejectedDispatchBeforeArrayBarrier = false;
        try {
            processor.record(makeStream(prematureDispatch), commands.Get(), states);
        } catch (const std::invalid_argument&) {
            rejectedDispatchBeforeArrayBarrier = true;
        }
        if (!rejectedDispatchBeforeArrayBarrier) {
            throw std::runtime_error(
                "NVC1 accepted a Texture2DArray UAV dispatch while its slice/mip was COMMON.");
        }
    }

    std::vector<Nvc1Packet> toUav;
    toUav.reserve(SubresourceCount);
    for (UINT subresource = 0; subresource < SubresourceCount; ++subresource) {
        toUav.push_back({
            GuestCommandOpcode::BarrierSubresource, ArrayResourceId,
            subresource, D3D12_RESOURCE_STATE_COMMON,
            D3D12_RESOURCE_STATE_UNORDERED_ACCESS, 0});
    }
    processor.record(makeStream(toUav), commands.Get(), states);

    ID3D12DescriptorHeap* heaps[] = {shaderHeap.heap()};
    commands->SetDescriptorHeaps(1, heaps);
    const float clearValue[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    for (UINT index = 0; index < SubresourceCount; ++index) {
        commands->ClearUnorderedAccessViewFloat(
            shaderViews[index].handle().gpu, clearViews[index].handle().cpu,
            texture.Get(), clearValue, 0, nullptr);
    }
    states.uavBarrier(commands.Get(), texture.Get());

    std::vector<Nvc1Packet> dispatchAndToCopy;
    dispatchAndToCopy.reserve(SubresourceCount * 2);
    for (UINT slice = 0; slice < ArraySliceCount; ++slice) {
        for (UINT mip = 0; mip < ArrayMipCount; ++mip) {
            const UINT index = slice * ArrayMipCount + mip;
            const UINT width = std::max(1u, ArrayWidth >> mip);
            const UINT height = std::max(1u, ArrayHeight >> mip);
            dispatchAndToCopy.push_back({
                GuestCommandOpcode::Dispatch, ArrayPipelineBase + index,
                (width + ThreadGroupSize - 1) / ThreadGroupSize,
                (height + ThreadGroupSize - 1) / ThreadGroupSize, 1, 0});
            dispatchAndToCopy.push_back({
                GuestCommandOpcode::BarrierSubresource, ArrayResourceId,
                index, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                D3D12_RESOURCE_STATE_COPY_SOURCE, 0});
        }
    }
    processor.record(makeStream(dispatchAndToCopy), commands.Get(), states);

    for (UINT subresource = 0; subresource < SubresourceCount; ++subresource) {
        if (states.state(texture.Get(), subresource) !=
            D3D12_RESOURCE_STATE_COPY_SOURCE) {
            throw std::runtime_error(
                "NVC1 did not transition every Texture2DArray subresource to COPY_SOURCE.");
        }
        D3D12_TEXTURE_COPY_LOCATION destination{};
        destination.pResource = readback.Get();
        destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        destination.PlacedFootprint = footprints[subresource];

        D3D12_TEXTURE_COPY_LOCATION source{};
        source.pResource = texture.Get();
        source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        source.SubresourceIndex = subresource;
        commands->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
    }

    hr = commands->Close();
    if (FAILED(hr)) fail("Close(Texture2DArray)", hr);
    Microsoft::WRL::ComPtr<ID3D12Fence> fence;
    hr = device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence));
    if (FAILED(hr)) fail("CreateFence(Texture2DArray)", hr);
    ID3D12CommandList* submitted[] = {commands.Get()};
    queue->ExecuteCommandLists(1, submitted);
    constexpr UINT64 FenceValue = 1;
    hr = queue->Signal(fence.Get(), FenceValue);
    if (FAILED(hr)) fail("Signal(Texture2DArray)", hr);
    waitForFence(device, fence.Get(), FenceValue, 30000);

    D3D12_RANGE readRange{0, static_cast<SIZE_T>(totalBytes)};
    void* mapped = nullptr;
    hr = readback->Map(0, &readRange, &mapped);
    if (FAILED(hr)) fail("Map(Texture2DArray readback)", hr);
    const auto* data = static_cast<const std::uint8_t*>(mapped);
    std::uint64_t verifiedPixels = 0;
    for (UINT slice = 0; slice < ArraySliceCount; ++slice) {
        for (UINT mip = 0; mip < ArrayMipCount; ++mip) {
            const UINT subresource = slice * ArrayMipCount + mip;
            const UINT width = std::max(1u, ArrayWidth >> mip);
            const UINT height = std::max(1u, ArrayHeight >> mip);
            for (UINT y = 0; y < height; ++y) {
                const auto* row = data + footprints[subresource].Offset +
                    static_cast<SIZE_T>(y) * footprints[subresource].Footprint.RowPitch;
                for (UINT x = 0; x < width; ++x) {
                    const auto* pixel = row + static_cast<SIZE_T>(x) * 4;
                    const int expectedR = 48 + static_cast<int>(x % 5) * 40;
                    const int expectedG = 32 + static_cast<int>(y % 7) * 32;
                    const bool matches =
                        std::abs(static_cast<int>(pixel[0]) - expectedR) <= 1 &&
                        std::abs(static_cast<int>(pixel[1]) - expectedG) <= 1 &&
                        std::abs(static_cast<int>(pixel[2]) - 191) <= 1 &&
                        pixel[3] == 255;
                    if (!matches) {
                        const D3D12_RANGE noWrites{0, 0};
                        readback->Unmap(0, &noWrites);
                        throw std::runtime_error(
                            "Texture2DArray readback mismatch at slice " +
                            std::to_string(slice) + ", mip " +
                            std::to_string(mip) + ", pixel (" +
                            std::to_string(x) + ", " + std::to_string(y) + ").");
                    }
                    ++verifiedPixels;
                }
            }
        }
    }
    const D3D12_RANGE noWrites{0, 0};
    readback->Unmap(0, &noWrites);

    // Second pass: sample the generated array through a Texture2DArray SRV
    // and write a channel-swizzled result to another Texture2DArray UAV.
    constexpr std::uint32_t ArrayDestinationId = 0x4e5603e1u;
    constexpr std::uint32_t ArrayCopyPipelineId = 0x4e5603f0u;
    D3D12_RESOURCE_DESC destinationDesc = textureDesc;
    destinationDesc.MipLevels = 1;
    Microsoft::WRL::ComPtr<ID3D12Resource> destinationTexture;
    hr = device->CreateCommittedResource(
        &defaultHeap, D3D12_HEAP_FLAG_NONE, &destinationDesc,
        D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&destinationTexture));
    if (FAILED(hr)) fail("CreateCommittedResource(Texture2DArray copy destination)", hr);

    std::array<D3D12_PLACED_SUBRESOURCE_FOOTPRINT, ArraySliceCount> copyFootprints{};
    std::array<UINT, ArraySliceCount> copyRowCounts{};
    std::array<UINT64, ArraySliceCount> copyRowSizes{};
    UINT64 copyTotalBytes = 0;
    device->GetCopyableFootprints(
        &destinationDesc, 0, ArraySliceCount, 0, copyFootprints.data(),
        copyRowCounts.data(), copyRowSizes.data(), &copyTotalBytes);
    if (copyTotalBytes == 0)
        throw std::runtime_error("D3D12 returned invalid Texture2DArray copy footprints.");

    D3D12_RESOURCE_DESC copyReadbackDesc{};
    copyReadbackDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    copyReadbackDesc.Width = copyTotalBytes;
    copyReadbackDesc.Height = 1;
    copyReadbackDesc.DepthOrArraySize = 1;
    copyReadbackDesc.MipLevels = 1;
    copyReadbackDesc.SampleDesc.Count = 1;
    copyReadbackDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    Microsoft::WRL::ComPtr<ID3D12Resource> copyReadback;
    hr = device->CreateCommittedResource(
        &readbackHeap, D3D12_HEAP_FLAG_NONE, &copyReadbackDesc,
        D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&copyReadback));
    if (FAILED(hr)) fail("CreateCommittedResource(Texture2DArray copy readback)", hr);

    guestDescriptors.registerTexture2D(ArrayDestinationId, destinationTexture.Get());
    processor.registerResource(ArrayDestinationId, destinationTexture.Get());
    states.registerResource(destinationTexture.Get(), D3D12_RESOURCE_STATE_COMMON);

    auto copySrvWire = srvWire;
    copySrvWire[6] = static_cast<std::byte>(
        static_cast<std::uint8_t>(GuestDescriptorKind::SrvTexture2D));
    writeWire32(copySrvWire, 12, ArrayResourceId);
    writeWire32(copySrvWire, 16, 0);
    writeWire32(copySrvWire, 20, 1);
    writeWire32(copySrvWire, 24, 0);
    writeWire32(copySrvWire, 28, ArraySliceCount);

    auto copyUavWire = wires[0];
    writeWire32(copyUavWire, 12, ArrayDestinationId);
    writeWire32(copyUavWire, 16, 0);
    writeWire32(copyUavWire, 20, 1);
    writeWire32(copyUavWire, 24, 0);
    writeWire32(copyUavWire, 28, ArraySliceCount);
    const std::array copyWires{copySrvWire, copyUavWire};
    DescriptorHeapArena copyDescriptorHeap(
        device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 2, true);
    auto copyDescriptors = guestDescriptors.createTexture2DViewTable(
        copyWires, copyDescriptorHeap);
    if (copyDescriptors.size() != 2 ||
        !copyDescriptors[0].hasRetainedResource() ||
        !copyDescriptors[1].hasRetainedResource() ||
        copyDescriptors[1].handle().index != copyDescriptors[0].handle().index + 1) {
        throw std::runtime_error(
            "Texture2DArray SRV/UAV copy table did not create contiguous retained descriptors.");
    }

    const auto copyShader =
        shaderSource.parent_path() / "texture_array_copy.hlsl";
    const auto copyPipeline = createTextureViewComputePipeline(
        device, compiler, copyShader, 1, 1);
    const std::array<GuestComputeResourceAccess, 2> copyAccesses{{
        {ArrayResourceId, GuestComputeAccessKind::ShaderRead},
        {ArrayDestinationId, GuestComputeAccessKind::UnorderedWrite},
    }};
    const std::array<GuestComputeDescriptorBinding, 2> copyBindings{{
        {ArrayResourceId, GuestComputeAccessKind::ShaderRead,
         0, 0, GuestComputeDescriptorDimension::Texture2DArray,
         static_cast<std::uint32_t>(DXGI_FORMAT_R8G8B8A8_UNORM), false,
         0, 1, 0, 0, ArraySliceCount},
        {ArrayDestinationId, GuestComputeAccessKind::UnorderedWrite,
         0, 0, GuestComputeDescriptorDimension::Texture2DArray,
         static_cast<std::uint32_t>(DXGI_FORMAT_R8G8B8A8_UNORM), false,
         0, 1, 0, 0, ArraySliceCount},
    }};
    processor.registerComputePipeline(
        ArrayCopyPipelineId, copyPipeline.state.Get(),
        copyPipeline.rootSignature.Get(), copyDescriptorHeap.heap(),
        copyDescriptors[0].handle().gpu, copyAccesses, copyBindings,
        copyPipeline.reflectedBindings);

    Microsoft::WRL::ComPtr<ID3D12CommandAllocator> copyAllocator;
    hr = device->CreateCommandAllocator(
        D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&copyAllocator));
    if (FAILED(hr)) fail("CreateCommandAllocator(Texture2DArray copy)", hr);
    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> copyCommands;
    hr = device->CreateCommandList(
        0, D3D12_COMMAND_LIST_TYPE_DIRECT, copyAllocator.Get(),
        nullptr, IID_PPV_ARGS(&copyCommands));
    if (FAILED(hr)) fail("CreateCommandList(Texture2DArray copy)", hr);

    const std::vector<Nvc1Packet> copyTransitions{
        {GuestCommandOpcode::BarrierSubresource, ArrayResourceId,
         0, D3D12_RESOURCE_STATE_COPY_SOURCE,
         D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, 0},
        {GuestCommandOpcode::BarrierSubresource, ArrayResourceId,
         ArrayMipCount, D3D12_RESOURCE_STATE_COPY_SOURCE,
         D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, 0},
        {GuestCommandOpcode::BarrierSubresource, ArrayDestinationId,
         0, D3D12_RESOURCE_STATE_COMMON,
         D3D12_RESOURCE_STATE_UNORDERED_ACCESS, 0},
        {GuestCommandOpcode::BarrierSubresource, ArrayDestinationId,
         1, D3D12_RESOURCE_STATE_COMMON,
         D3D12_RESOURCE_STATE_UNORDERED_ACCESS, 0},
        {GuestCommandOpcode::Dispatch, ArrayCopyPipelineId,
         ArrayWidth / ThreadGroupSize, ArrayHeight / ThreadGroupSize,
         ArraySliceCount, 0},
    };
    processor.record(makeStream(copyTransitions), copyCommands.Get(), states);
    states.uavBarrier(copyCommands.Get(), destinationTexture.Get());

    const std::vector<Nvc1Packet> copyToReadbackTransitions{
        {GuestCommandOpcode::BarrierSubresource, ArrayDestinationId,
         0, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
         D3D12_RESOURCE_STATE_COPY_SOURCE, 0},
        {GuestCommandOpcode::BarrierSubresource, ArrayDestinationId,
         1, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
         D3D12_RESOURCE_STATE_COPY_SOURCE, 0},
    };
    processor.record(
        makeStream(copyToReadbackTransitions), copyCommands.Get(), states);

    for (UINT slice = 0; slice < ArraySliceCount; ++slice) {
        D3D12_TEXTURE_COPY_LOCATION destination{};
        destination.pResource = copyReadback.Get();
        destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        destination.PlacedFootprint = copyFootprints[slice];

        D3D12_TEXTURE_COPY_LOCATION source{};
        source.pResource = destinationTexture.Get();
        source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        source.SubresourceIndex = slice;
        copyCommands->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
    }

    hr = copyCommands->Close();
    if (FAILED(hr)) fail("Close(Texture2DArray copy)", hr);
    ID3D12CommandList* copySubmitted[] = {copyCommands.Get()};
    queue->ExecuteCommandLists(1, copySubmitted);
    constexpr UINT64 CopyFenceValue = 2;
    hr = queue->Signal(fence.Get(), CopyFenceValue);
    if (FAILED(hr)) fail("Signal(Texture2DArray copy)", hr);
    waitForFence(device, fence.Get(), CopyFenceValue, 30000);

    D3D12_RANGE copyReadRange{0, static_cast<SIZE_T>(copyTotalBytes)};
    void* copyMapped = nullptr;
    hr = copyReadback->Map(0, &copyReadRange, &copyMapped);
    if (FAILED(hr)) fail("Map(Texture2DArray copy readback)", hr);
    const auto* copyData = static_cast<const std::uint8_t*>(copyMapped);
    std::uint64_t copyVerifiedPixels = 0;
    for (UINT slice = 0; slice < ArraySliceCount; ++slice) {
        for (UINT y = 0; y < ArrayHeight; ++y) {
            const auto* row = copyData + copyFootprints[slice].Offset +
                static_cast<SIZE_T>(y) * copyFootprints[slice].Footprint.RowPitch;
            for (UINT x = 0; x < ArrayWidth; ++x) {
                const auto* pixel = row + static_cast<SIZE_T>(x) * 4;
                const int originalR = 48 + static_cast<int>(x % 5) * 40;
                const int expectedG = 32 + static_cast<int>(y % 7) * 32;
                const bool matches =
                    std::abs(static_cast<int>(pixel[0]) - 191) <= 1 &&
                    std::abs(static_cast<int>(pixel[1]) - expectedG) <= 1 &&
                    std::abs(static_cast<int>(pixel[2]) - originalR) <= 1 &&
                    pixel[3] == 255;
                if (!matches) {
                    const D3D12_RANGE noWrites{0, 0};
                    copyReadback->Unmap(0, &noWrites);
                    throw std::runtime_error(
                        "Texture2DArray SRV-to-UAV readback mismatch at slice " +
                        std::to_string(slice) + ", pixel (" +
                        std::to_string(x) + ", " + std::to_string(y) + ").");
                }
                ++copyVerifiedPixels;
            }
        }
    }
    const D3D12_RANGE noCopyWrites{0, 0};
    copyReadback->Unmap(0, &noCopyWrites);
    return verifiedPixels + copyVerifiedPixels;
}

} // namespace nullvi
