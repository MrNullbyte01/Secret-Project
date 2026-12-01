#include "nullvi/texture_uav_probe.hpp"
#include "nullvi/descriptor_heap.hpp"
#include "nullvi/guest_descriptor.hpp"
#include "nullvi/guest_command_processor.hpp"
#include "nullvi/guest_command_stream.hpp"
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


std::vector<std::byte> makeNvc1DispatchStream(
    std::uint32_t pipelineId, std::uint32_t groupsX,
    std::uint32_t groupsY, std::uint32_t groupsZ) {
    std::vector<std::byte> bytes(
        GuestCommandStreamHeaderBytes + GuestCommandPacketBytes);
    auto write16 = [&](std::size_t offset, std::uint16_t value) {
        bytes[offset] = static_cast<std::byte>(value & 0xffu);
        bytes[offset + 1] = static_cast<std::byte>((value >> 8) & 0xffu);
    };
    auto write32 = [&](std::size_t offset, std::uint32_t value) {
        for (unsigned i = 0; i < 4; ++i)
            bytes[offset + i] = static_cast<std::byte>((value >> (i * 8)) & 0xffu);
    };
    bytes[0] = std::byte{'N'};
    bytes[1] = std::byte{'V'};
    bytes[2] = std::byte{'C'};
    bytes[3] = std::byte{'1'};
    write16(4, GuestCommandStreamVersion);
    write16(6, static_cast<std::uint16_t>(GuestCommandStreamHeaderBytes));
    write32(8, 1);
    write32(12, static_cast<std::uint32_t>(GuestCommandPacketBytes));
    const auto packet = GuestCommandStreamHeaderBytes;
    write16(packet, static_cast<std::uint16_t>(GuestCommandOpcode::Dispatch));
    write32(packet + 4, pipelineId);
    write32(packet + 8, groupsX);
    write32(packet + 12, groupsY);
    write32(packet + 16, groupsZ);
    return bytes;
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

std::array<std::byte, GuestDescriptorBytes> makeTextureSrvDescriptor(
    std::uint32_t resourceId) {
    std::array<std::byte, GuestDescriptorBytes> bytes{};
    put32(bytes, 0, GuestDescriptorMagic);
    put16(bytes, 4, 1);
    bytes[6] = static_cast<std::byte>(
        static_cast<std::uint8_t>(GuestDescriptorKind::SrvTexture2D));
    bytes[7] = static_cast<std::byte>(2); // Texture2D dimension
    put32(bytes, 8, static_cast<std::uint32_t>(DXGI_FORMAT_R8G8B8A8_UNORM));
    put32(bytes, 12, resourceId);
    put32(bytes, 16, 0); // Most detailed mip
    put32(bytes, 20, 1); // Mip count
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
        device, compiler, shaderSource, L"cs_main", L"cs_6_0", 2);
    const auto readWriteShader =
        shaderSource.parent_path() / "texture_srv_uav_copy.hlsl";
    const auto readWritePipeline = createTextureViewComputePipeline(
        device, compiler, readWriteShader, 1, 1);
    const auto sampleShader =
        shaderSource.parent_path() / "texture_srv_graphics_sample.hlsl";
    const auto samplePipeline = createTextureSampleGraphicsPipeline(
        device, compiler, sampleShader);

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
        fail("CreateCommittedResource(Texture2D UAV 0)", hr);
    }

    Microsoft::WRL::ComPtr<ID3D12Resource> target1;
    hr = device->CreateCommittedResource(
        &defaultHeap, D3D12_HEAP_FLAG_NONE, &textureDesc,
        D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&target1));
    if (FAILED(hr)) {
        fail("CreateCommittedResource(Texture2D UAV 1)", hr);
    }

    D3D12_RESOURCE_DESC renderTextureDesc = textureDesc;
    renderTextureDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
    D3D12_CLEAR_VALUE renderClear{};
    renderClear.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    renderClear.Color[3] = 1.0f;
    Microsoft::WRL::ComPtr<ID3D12Resource> sampledRenderTarget;
    hr = device->CreateCommittedResource(
        &defaultHeap, D3D12_HEAP_FLAG_NONE, &renderTextureDesc,
        D3D12_RESOURCE_STATE_RENDER_TARGET, &renderClear,
        IID_PPV_ARGS(&sampledRenderTarget));
    if (FAILED(hr)) {
        fail("CreateCommittedResource(Texture2D sampled render target)", hr);
    }

    DescriptorHeapArena descriptors(
        device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 4, true);

    // Deliberately fragment the heap: two free slots are separated by live owners.
    // A failed contiguous request must leave every free/live count unchanged.
    std::array<DescriptorAllocation, 4> heapOccupants;
    for (auto& occupant : heapOccupants) {
        occupant = descriptors.allocate();
    }
    heapOccupants[0].reset();
    heapOccupants[2].reset();
    bool fragmentedRangeRejected = false;
    try {
        (void)descriptors.allocateContiguous(2);
    } catch (const std::runtime_error&) {
        fragmentedRangeRejected = true;
    }
    if (!fragmentedRangeRejected || descriptors.freeCount() != 2 ||
        descriptors.liveCount() != 2) {
        throw std::runtime_error(
            "Fragmented contiguous allocation must reject atomically without changing heap counts.");
    }
    heapOccupants[1].reset();

    GuestDescriptorTable guestTable;
    constexpr std::uint32_t TextureResourceId0 = 0x4e560001u;
    constexpr std::uint32_t TextureResourceId1 = 0x4e560002u;
    guestTable.registerTexture2D(TextureResourceId0, target.Get());
    guestTable.registerTexture2D(TextureResourceId1, target1.Get());
    const std::array guestWires{
        makeTextureUavDescriptor(TextureResourceId0),
        makeTextureUavDescriptor(TextureResourceId1)
    };
    auto invalidGuestWires = guestWires;
    put32(invalidGuestWires[1], 12, 0xdeadbeefu);
    bool invalidBatchRejected = false;
    try {
        (void)guestTable.createTexture2DUavTable(
            invalidGuestWires, descriptors);
    } catch (const std::invalid_argument&) {
        invalidBatchRejected = true;
    }
    if (!invalidBatchRejected || descriptors.freeCount() != 3 ||
        descriptors.liveCount() != 1) {
        throw std::runtime_error(
            "Invalid guest UAV batch must be rejected before consuming descriptor slots.");
    }

    auto uavAllocations =
        guestTable.createTexture2DUavTable(guestWires, descriptors);
    if (uavAllocations.size() != 2 ||
        !uavAllocations[0].hasRetainedResource() ||
        !uavAllocations[1].hasRetainedResource() ||
        uavAllocations[1].handle().index !=
            uavAllocations[0].handle().index + 1) {
        throw std::runtime_error(
            "Translated Texture2D UAV batch must retain resources in one contiguous table.");
    }

    DescriptorHeapArena mixedViewHeap(
        device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 2, true);
    const std::array mixedViewWires{
        makeTextureSrvDescriptor(TextureResourceId0),
        makeTextureUavDescriptor(TextureResourceId1)
    };
    auto invalidMixedWires = mixedViewWires;
    put32(invalidMixedWires[1], 12, 0xdeadbeefu);
    bool invalidMixedBatchRejected = false;
    try {
        (void)guestTable.createTexture2DViewTable(
            invalidMixedWires, mixedViewHeap);
    } catch (const std::invalid_argument&) {
        invalidMixedBatchRejected = true;
    }
    if (!invalidMixedBatchRejected || mixedViewHeap.freeCount() != 2 ||
        mixedViewHeap.liveCount() != 0) {
        throw std::runtime_error(
            "Invalid mixed Texture2D view batch must not consume descriptor slots.");
    }
    auto mixedViewAllocations =
        guestTable.createTexture2DViewTable(mixedViewWires, mixedViewHeap);
    if (mixedViewAllocations.size() != 2 ||
        !mixedViewAllocations[0].hasRetainedResource() ||
        !mixedViewAllocations[1].hasRetainedResource() ||
        mixedViewAllocations[1].handle().index !=
            mixedViewAllocations[0].handle().index + 1) {
        throw std::runtime_error(
            "Mixed Texture2D SRV/UAV table must retain resources in one contiguous range.");
    }

    DescriptorHeapArena sampleHeap(
        device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 1, true);
    auto sampleAllocation = guestTable.createTexture2DSrv(
        makeTextureSrvDescriptor(TextureResourceId1), sampleHeap);
    DescriptorHeapArena sampledRtvHeap(
        device, D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1, false);
    auto sampledRtv = sampledRtvHeap.allocate();
    D3D12_RENDER_TARGET_VIEW_DESC sampledRtvDesc{};
    sampledRtvDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sampledRtvDesc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
    sampledRtvDesc.Texture2D.MipSlice = 0;
    sampledRtvHeap.writeRenderTargetView(
        sampledRtv, sampledRenderTarget.Get(), &sampledRtvDesc);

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
        fail("CreateCommittedResource(Texture2D readback 0)", hr);
    }
    Microsoft::WRL::ComPtr<ID3D12Resource> readback1;
    hr = device->CreateCommittedResource(
        &readbackHeap, D3D12_HEAP_FLAG_NONE, &readbackDesc,
        D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback1));
    if (FAILED(hr)) {
        fail("CreateCommittedResource(Texture2D readback 1)", hr);
    }

    Microsoft::WRL::ComPtr<ID3D12Resource> readback2;
    hr = device->CreateCommittedResource(
        &readbackHeap, D3D12_HEAP_FLAG_NONE, &readbackDesc,
        D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback2));
    if (FAILED(hr)) {
        fail("CreateCommittedResource(Texture2D readback 2)", hr);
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


    D3D12_RESOURCE_DESC multiMipDesc = textureDesc;
    multiMipDesc.MipLevels = 2;
    multiMipDesc.Flags = D3D12_RESOURCE_FLAG_NONE;
    Microsoft::WRL::ComPtr<ID3D12Resource> multiMipProbe;
    hr = device->CreateCommittedResource(
        &defaultHeap, D3D12_HEAP_FLAG_NONE, &multiMipDesc,
        D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&multiMipProbe));
    if (FAILED(hr)) {
        fail("CreateCommittedResource(multi-subresource state probe)", hr);
    }

    ResourceStateTracker stateTracker;
    stateTracker.registerResource(target.Get(), D3D12_RESOURCE_STATE_COMMON);
    stateTracker.registerResource(target1.Get(), D3D12_RESOURCE_STATE_COMMON);
    stateTracker.registerResource(
        sampledRenderTarget.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET);
    stateTracker.registerResource(
        multiMipProbe.Get(), D3D12_RESOURCE_STATE_COMMON);
    if (stateTracker.trackedResourceCount() != 4) {
        throw std::runtime_error(
            "ResourceStateTracker did not retain all four probe resources.");
    }

    bool invalidUavBarrierRejected = false;
    try {
        stateTracker.uavBarrier(commands.Get(), target.Get());
    } catch (const std::invalid_argument&) {
        invalidUavBarrierRejected = true;
    }
    if (!invalidUavBarrierRejected) {
        throw std::runtime_error(
            "Resource-specific UAV barrier must reject a resource outside UNORDERED_ACCESS state.");
    }

    // Force divergent mip states, then transition the whole resource. The tracker
    // must emit one barrier per subresource with the correct individual before-state.
    stateTracker.transitionSubresource(
        commands.Get(), multiMipProbe.Get(), 1,
        D3D12_RESOURCE_STATE_COPY_DEST);
    if (stateTracker.state(multiMipProbe.Get(), 0) !=
            D3D12_RESOURCE_STATE_COMMON ||
        stateTracker.state(multiMipProbe.Get(), 1) !=
            D3D12_RESOURCE_STATE_COPY_DEST) {
        throw std::runtime_error(
            "ResourceStateTracker did not preserve per-mip divergent states.");
    }
    stateTracker.transitionAll(
        commands.Get(), multiMipProbe.Get(),
        D3D12_RESOURCE_STATE_COPY_SOURCE);
    if (stateTracker.state(multiMipProbe.Get(), 0) !=
            D3D12_RESOURCE_STATE_COPY_SOURCE ||
        stateTracker.state(multiMipProbe.Get(), 1) !=
            D3D12_RESOURCE_STATE_COPY_SOURCE) {
        throw std::runtime_error(
            "ResourceStateTracker failed to normalize mixed mip states.");
    }

    stateTracker.transitionAll(
        commands.Get(), target.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    stateTracker.transitionAll(
        commands.Get(), target1.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    if (stateTracker.state(target.Get()) != D3D12_RESOURCE_STATE_UNORDERED_ACCESS ||
        stateTracker.state(target1.Get()) != D3D12_RESOURCE_STATE_UNORDERED_ACCESS) {
        throw std::runtime_error(
            "ResourceStateTracker failed to update UAV resource states.");
    }

    // First dispatch is issued through the internal NVC1 command processor.
    // The registered binding retains the PSO, root signature and descriptor heap.
    constexpr std::uint32_t Nvc1TextureFillPipelineId = 0x4e560101u;
    GuestCommandProcessor guestProcessor;
    guestProcessor.registerResource(TextureResourceId0, target.Get());
    guestProcessor.registerResource(TextureResourceId1, target1.Get());
    const auto firstUavIdentity = decodeGuestTexture2DDescriptor(guestWires[0]);
    const auto secondUavIdentity = decodeGuestTexture2DDescriptor(guestWires[1]);
    const std::array<GuestComputeResourceAccess, 2> fillAccesses{{
        {firstUavIdentity.resourceId, GuestComputeAccessKind::UnorderedWrite},
        {secondUavIdentity.resourceId, GuestComputeAccessKind::UnorderedWrite},
    }};
    const std::array<GuestComputeDescriptorBinding, 2> fillBindings{{
        {firstUavIdentity.resourceId, GuestComputeAccessKind::UnorderedWrite,
         0, 0, GuestComputeDescriptorDimension::Texture2D,
         static_cast<std::uint32_t>(firstUavIdentity.format), false,
         firstUavIdentity.mostDetailedMip, firstUavIdentity.mipLevels,
         firstUavIdentity.planeSlice},
        {secondUavIdentity.resourceId, GuestComputeAccessKind::UnorderedWrite,
         1, 0, GuestComputeDescriptorDimension::Texture2D,
         static_cast<std::uint32_t>(secondUavIdentity.format), false,
         secondUavIdentity.mostDetailedMip, secondUavIdentity.mipLevels,
         secondUavIdentity.planeSlice},
    }};
    guestProcessor.registerComputePipeline(
        Nvc1TextureFillPipelineId, pipeline.state.Get(),
        pipeline.rootSignature.Get(), descriptors.heap(),
        uavAllocations[0].handle().gpu, fillAccesses, fillBindings,
        pipeline.reflectedBindings);
    const auto dispatchStream = makeNvc1DispatchStream(
        Nvc1TextureFillPipelineId, TextureWidth / 8, TextureHeight / 8, 1);
    guestProcessor.record(dispatchStream, commands.Get(), stateTracker);

    // The second dispatch reads target as an SRV and rewrites target1 as a UAV.
    // The transition orders the first write before the SRV read; the UAV barrier
    // orders the first target1 write before the second target1 write.
    stateTracker.transitionAll(
        commands.Get(), target.Get(),
        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    stateTracker.uavBarrier(commands.Get(), target1.Get());

    // Exercise the mixed Texture2D SRV/UAV table through NVC1 registration.
    // This validates the actual DXGI format against DXC's reflected float texture
    // type before the command processor records the dispatch.
    constexpr std::uint32_t Nvc1TextureCopyPipelineId = 0x4e560102u;
    GuestCommandProcessor textureProcessor;
    textureProcessor.registerResource(TextureResourceId0, target.Get());
    textureProcessor.registerResource(TextureResourceId1, target1.Get());
    const std::array<GuestComputeResourceAccess, 2> textureAccesses{{
        {TextureResourceId0, GuestComputeAccessKind::ShaderRead},
        {TextureResourceId1, GuestComputeAccessKind::UnorderedWrite},
    }};
    const std::array<GuestComputeDescriptorBinding, 2> textureBindings{{
        {TextureResourceId0, GuestComputeAccessKind::ShaderRead, 0, 0,
            GuestComputeDescriptorDimension::Texture2D,
            static_cast<std::uint32_t>(DXGI_FORMAT_R8G8B8A8_UNORM), false},
        {TextureResourceId1, GuestComputeAccessKind::UnorderedWrite, 0, 0,
            GuestComputeDescriptorDimension::Texture2D,
            static_cast<std::uint32_t>(DXGI_FORMAT_R8G8B8A8_UNORM), false},
    }};
    auto mismatchedTextureReflection = readWritePipeline.reflectedBindings;
    const auto reflectedSrv = std::find_if(
        mismatchedTextureReflection.begin(), mismatchedTextureReflection.end(),
        [](const ShaderResourceBinding& binding) {
            return binding.registerClass == ShaderRegisterClass::ShaderResource &&
                   binding.shaderRegister == 0;
        });
    if (reflectedSrv == mismatchedTextureReflection.end()) {
        throw std::runtime_error(
            "Texture2D format smoke could not find the reflected t0 SRV binding.");
    }
    reflectedSrv->format = "u32";
    bool rejectedTextureNumericMismatch = false;
    try {
        textureProcessor.registerComputePipeline(
            Nvc1TextureCopyPipelineId + 1, readWritePipeline.state.Get(),
            readWritePipeline.rootSignature.Get(), mixedViewHeap.heap(),
            mixedViewAllocations[0].handle().gpu, textureAccesses,
            textureBindings, mismatchedTextureReflection);
    } catch (const std::invalid_argument&) {
        rejectedTextureNumericMismatch = true;
    }
    if (!rejectedTextureNumericMismatch ||
        textureProcessor.registeredComputePipelineCount() != 0) {
        throw std::runtime_error(
            "NVC1 registration accepted an integer DXC type for an UNORM float Texture2D SRV.");
    }
    textureProcessor.registerComputePipeline(
        Nvc1TextureCopyPipelineId, readWritePipeline.state.Get(),
        readWritePipeline.rootSignature.Get(), mixedViewHeap.heap(),
        mixedViewAllocations[0].handle().gpu, textureAccesses,
        textureBindings, readWritePipeline.reflectedBindings);
    const auto textureDispatchStream = makeNvc1DispatchStream(
        Nvc1TextureCopyPipelineId, TextureWidth / 8, TextureHeight / 8, 1);
    textureProcessor.record(textureDispatchStream, commands.Get(), stateTracker);

    stateTracker.uavBarrier(commands.Get(), target1.Get());
    stateTracker.transitionAll(
        commands.Get(), target.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE);
    stateTracker.transitionAll(
        commands.Get(), target1.Get(),
        D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    if (stateTracker.state(target.Get()) != D3D12_RESOURCE_STATE_COPY_SOURCE ||
        stateTracker.state(target1.Get()) !=
            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE) {
        throw new std::runtime_error(
            "ResourceStateTracker failed to prepare compute outputs for readback and pixel sampling.");
    }

    // Third pass: sample the compute-produced texture in a pixel shader and
    // draw it to an off-screen render target.
    ID3D12DescriptorHeap* sampleHeaps[] = {sampleHeap.heap()};
    commands->SetDescriptorHeaps(1, sampleHeaps);
    commands->SetGraphicsRootSignature(samplePipeline.rootSignature.Get());
    commands->SetPipelineState(samplePipeline.state.Get());
    commands->SetGraphicsRootDescriptorTable(
        0, sampleAllocation.handle().gpu);
    D3D12_VIEWPORT sampleViewport{};
    sampleViewport.Width = static_cast<float>(TextureWidth);
    sampleViewport.Height = static_cast<float>(TextureHeight);
    sampleViewport.MinDepth = 0.0f;
    sampleViewport.MaxDepth = 1.0f;
    const D3D12_RECT sampleScissor{
        0, 0, static_cast<LONG>(TextureWidth), static_cast<LONG>(TextureHeight)
    };
    commands->RSSetViewports(1, &sampleViewport);
    commands->RSSetScissorRects(1, &sampleScissor);
    const auto sampledRtvHandle = sampledRtv.handle().cpu;
    commands->OMSetRenderTargets(1, &sampledRtvHandle, FALSE, nullptr);
    commands->ClearRenderTargetView(
        sampledRtvHandle, renderClear.Color, 0, nullptr);
    commands->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    commands->DrawInstanced(3, 1, 0, 0);

    stateTracker.transitionAll(
        commands.Get(), target1.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE);
    stateTracker.transitionAll(
        commands.Get(), sampledRenderTarget.Get(),
        D3D12_RESOURCE_STATE_COPY_SOURCE);

    D3D12_TEXTURE_COPY_LOCATION destination{};
    destination.pResource = readback.Get();
    destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    destination.PlacedFootprint = footprint;
    D3D12_TEXTURE_COPY_LOCATION origin{};
    origin.pResource = target.Get();
    origin.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    origin.SubresourceIndex = 0;
    commands->CopyTextureRegion(&destination, 0, 0, 0, &origin, nullptr);

    D3D12_TEXTURE_COPY_LOCATION destination1{};
    destination1.pResource = readback1.Get();
    destination1.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    destination1.PlacedFootprint = footprint;
    D3D12_TEXTURE_COPY_LOCATION origin1{};
    origin1.pResource = target1.Get();
    origin1.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    origin1.SubresourceIndex = 0;
    commands->CopyTextureRegion(&destination1, 0, 0, 0, &origin1, nullptr);

    D3D12_TEXTURE_COPY_LOCATION destination2{};
    destination2.pResource = readback2.Get();
    destination2.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    destination2.PlacedFootprint = footprint;
    D3D12_TEXTURE_COPY_LOCATION origin2{};
    origin2.pResource = sampledRenderTarget.Get();
    origin2.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    origin2.SubresourceIndex = 0;
    commands->CopyTextureRegion(&destination2, 0, 0, 0, &origin2, nullptr);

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

    const auto* pixels0 = static_cast<const std::uint8_t*>(mapped);
    D3D12_RANGE readRange1{0, static_cast<SIZE_T>(totalBytes)};
    void* mapped1{};
    hr = readback1->Map(0, &readRange1, &mapped1);
    if (FAILED(hr)) {
        const D3D12_RANGE noWrites{0, 0};
        readback->Unmap(0, &noWrites);
        fail("Map Texture2D UAV readback 1", hr);
    }
    const auto* pixels1 = static_cast<const std::uint8_t*>(mapped1);
    D3D12_RANGE readRange2{0, static_cast<SIZE_T>(totalBytes)};
    void* mapped2{};
    hr = readback2->Map(0, &readRange2, &mapped2);
    if (FAILED(hr)) {
        const D3D12_RANGE noWrites{0, 0};
        readback->Unmap(0, &noWrites);
        readback1->Unmap(0, &noWrites);
        fail("Map Texture2D sampled render-target readback", hr);
    }
    const auto* pixels2 = static_cast<const std::uint8_t*>(mapped2);
    std::uint64_t verifiedPixels = 0;
    for (UINT y = 0; y < TextureHeight; ++y) {
        const auto* row0 = pixels0 +
            static_cast<SIZE_T>(y) * footprint.Footprint.RowPitch;
        const auto* row1 = pixels1 +
            static_cast<SIZE_T>(y) * footprint.Footprint.RowPitch;
        const auto* row2 = pixels2 +
            static_cast<SIZE_T>(y) * footprint.Footprint.RowPitch;
        for (UINT x = 0; x < TextureWidth; ++x) {
            const auto* pixel0 = row0 + static_cast<SIZE_T>(x) * BytesPerPixel;
            const auto* pixel1 = row1 + static_cast<SIZE_T>(x) * BytesPerPixel;
            const int expectedR = static_cast<int>(std::lround(
                (static_cast<double>(x) + 1.0) / TextureWidth * 255.0));
            const int expectedG = static_cast<int>(std::lround(
                (static_cast<double>(y) + 1.0) / TextureHeight * 255.0));
            const bool firstMatches =
                std::abs(static_cast<int>(pixel0[0]) - expectedR) <= 1 &&
                std::abs(static_cast<int>(pixel0[1]) - expectedG) <= 1 &&
                std::abs(static_cast<int>(pixel0[2]) - 64) <= 1 &&
                pixel0[3] == 255;
            const auto* pixel2 = row2 + static_cast<SIZE_T>(x) * BytesPerPixel;
            const bool secondMatches =
                std::abs(static_cast<int>(pixel1[0]) - expectedR) <= 1 &&
                std::abs(static_cast<int>(pixel1[1]) - expectedG) <= 1 &&
                std::abs(static_cast<int>(pixel1[2]) - 128) <= 1 &&
                pixel1[3] == 255;
            const bool sampledMatches =
                std::abs(static_cast<int>(pixel2[0]) - expectedR) <= 1 &&
                std::abs(static_cast<int>(pixel2[1]) - expectedG) <= 1 &&
                std::abs(static_cast<int>(pixel2[2]) - 128) <= 1 &&
                pixel2[3] == 255;
            if (!firstMatches || !secondMatches || !sampledMatches) {
                const D3D12_RANGE noWrites{0, 0};
                readback->Unmap(0, &noWrites);
                readback1->Unmap(0, &noWrites);
                readback2->Unmap(0, &noWrites);
                throw std::runtime_error(
                    "Multi-UAV Texture2D readback mismatch at pixel (" +
                    std::to_string(x) + ", " + std::to_string(y) + ").");
            }
            ++verifiedPixels;
        }
    }
    const D3D12_RANGE noWrites{0, 0};
    readback->Unmap(0, &noWrites);
    readback1->Unmap(0, &noWrites);
    readback2->Unmap(0, &noWrites);
    return verifiedPixels * 3;
}

} // namespace nullvi
