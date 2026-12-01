#include "nullvi/buffer_uav_probe.hpp"
#include "nullvi/descriptor_heap.hpp"
#include "nullvi/guest_descriptor.hpp"
#include "nullvi/guest_command_processor.hpp"
#include "nullvi/guest_command_stream.hpp"
#include "nullvi/gpu_command_context.hpp"
#include "nullvi/gpu_va_space.hpp"
#include "nullvi/pipeline.hpp"
#include "nullvi/shader_compiler.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>
#include <utility>
#include <wrl/client.h>

namespace nullvi {
namespace {
constexpr std::uint32_t ElementCount = 1024;
constexpr std::uint32_t ElementBytes = sizeof(std::uint32_t);
constexpr std::uint32_t BufferBytes = ElementCount * ElementBytes;
constexpr std::uint32_t InputId = 0x4e560204u;
constexpr std::uint32_t OutputAId = 0x4e560201u;
constexpr std::uint32_t OutputBId = 0x4e560203u;
constexpr std::uint32_t DeniedSrvId = 0x4e560205u;
constexpr std::uint32_t ComputePipelineId = 0x4e560202u;
constexpr std::uint32_t SecondComputePipelineId = 0x4e560206u;
constexpr std::uint64_t GuestOutputABase = 0x400000000ull;

D3D12_HEAP_PROPERTIES heapProperties(D3D12_HEAP_TYPE type) {
    D3D12_HEAP_PROPERTIES p{};
    p.Type = type;
    p.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
    p.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
    p.CreationNodeMask = 1;
    p.VisibleNodeMask = 1;
    return p;
}
D3D12_RESOURCE_DESC bufferDescription(std::uint64_t bytes, D3D12_RESOURCE_FLAGS flags) {
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    d.Width = bytes;
    d.Height = 1;
    d.DepthOrArraySize = 1;
    d.MipLevels = 1;
    d.SampleDesc.Count = 1;
    d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    d.Flags = flags;
    return d;
}
void put16(std::vector<std::byte>& b, std::size_t o, std::uint16_t v) {
    b[o] = static_cast<std::byte>(v & 0xffu);
    b[o + 1] = static_cast<std::byte>((v >> 8) & 0xffu);
}
void put32(std::vector<std::byte>& b, std::size_t o, std::uint32_t v) {
    for (unsigned i = 0; i < 4; ++i)
        b[o + i] = static_cast<std::byte>((v >> (i * 8)) & 0xffu);
}
std::array<std::byte, GuestDescriptorBytes> makeStructuredBufferWire(
    GuestDescriptorKind kind, std::uint32_t resourceId,
    std::uint32_t firstElement = 0,
    GuestBufferFormat format = GuestBufferFormat::Structured) {
    std::array<std::byte, GuestDescriptorBytes> b{};
    auto write16 = [&](std::size_t o, std::uint16_t v) {
        b[o] = static_cast<std::byte>(v & 0xffu);
        b[o + 1] = static_cast<std::byte>((v >> 8) & 0xffu);
    };
    auto write32 = [&](std::size_t o, std::uint32_t v) {
        for (unsigned i = 0; i < 4; ++i)
            b[o + i] = static_cast<std::byte>((v >> (i * 8)) & 0xffu);
    };
    write32(0, GuestDescriptorMagic);
    write16(4, 1);
    b[6] = static_cast<std::byte>(static_cast<std::uint8_t>(kind));
    b[7] = static_cast<std::byte>(1);
    write32(8, static_cast<std::uint32_t>(format));
    write32(12, resourceId);
    write32(16, firstElement);
    write32(20, ElementCount);
    write32(24, format == GuestBufferFormat::Structured ? ElementBytes : 0u);
    return b;
}
std::vector<std::byte> makeDispatchStream(std::uint32_t pipelineId) {
    std::vector<std::byte> b(GuestCommandStreamHeaderBytes + GuestCommandPacketBytes);
    b[0] = std::byte{'N'}; b[1] = std::byte{'V'};
    b[2] = std::byte{'C'}; b[3] = std::byte{'1'};
    put16(b, 4, GuestCommandStreamVersion);
    put16(b, 6, static_cast<std::uint16_t>(GuestCommandStreamHeaderBytes));
    put32(b, 8, 1);
    put32(b, 12, static_cast<std::uint32_t>(GuestCommandPacketBytes));
    const auto p = GuestCommandStreamHeaderBytes;
    put16(b, p, static_cast<std::uint16_t>(GuestCommandOpcode::Dispatch));
    put32(b, p + 4, pipelineId);
    put32(b, p + 8, ElementCount / 64);
    put32(b, p + 12, 1);
    put32(b, p + 16, 1);
    return b;
}
Microsoft::WRL::ComPtr<ID3D12Resource> createBuffer(
    ID3D12Device* device, D3D12_HEAP_TYPE heapType,
    D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES initialState) {
    Microsoft::WRL::ComPtr<ID3D12Resource> resource;
    const auto heap = heapProperties(heapType);
    const auto desc = bufferDescription(BufferBytes, flags);
    const HRESULT hr = device->CreateCommittedResource(
        &heap, D3D12_HEAP_FLAG_NONE, &desc, initialState, nullptr,
        IID_PPV_ARGS(&resource));
    if (FAILED(hr))
        throw std::runtime_error("D3D12 buffer allocation failed (HRESULT " +
            std::to_string(static_cast<unsigned long>(hr)) + ").");
    return resource;
}
void verifyReadback(ID3D12Resource* readback, std::uint32_t salt) {
    void* mapped = nullptr;
    D3D12_RANGE readRange{0, BufferBytes};
    const HRESULT hr = readback->Map(0, &readRange, &mapped);
    if (FAILED(hr) || !mapped)
        throw std::runtime_error("Buffer UAV readback map failed.");
    bool matches = true;
    const auto* values = static_cast<const std::uint32_t*>(mapped);
    for (std::uint32_t i = 0; i < ElementCount; ++i) {
        const std::uint32_t expected = (i + 3u) * 1664525u + 1013904223u + salt;
        if (values[i] != expected) { matches = false; break; }
    }
    D3D12_RANGE noWrite{0, 0};
    readback->Unmap(0, &noWrite);
    if (!matches) throw std::runtime_error("Multi-UAV compute output mismatch.");
}
}

std::uint64_t runBufferUavComputeSmoke(
    ID3D12Device* device, const std::filesystem::path& shaderSource) {
    if (!device) throw std::invalid_argument("D3D12 device pointer is null.");
    ShaderCompiler compiler("shader-cache");
    const auto pipeline = createTextureViewComputePipeline(
        device, compiler, shaderSource, 1, 1, L"cs_main", L"cs_6_0");
    const auto secondShader = shaderSource.parent_path() / "buffer_uav_second_pass.hlsl";
    const auto secondPipeline = createTextureViewComputePipeline(
        device, compiler, secondShader, 1, 1, L"cs_main", L"cs_6_0");

    auto input = createBuffer(device, D3D12_HEAP_TYPE_UPLOAD,
        D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ);
    void* inputMapped = nullptr;
    D3D12_RANGE noInputRead{0, 0};
    HRESULT inputMapHr = input->Map(0, &noInputRead, &inputMapped);
    if (FAILED(inputMapHr) || !inputMapped)
        throw std::runtime_error("Input structured buffer map failed.");
    auto* inputValues = static_cast<std::uint32_t*>(inputMapped);
    for (std::uint32_t i = 0; i < ElementCount; ++i)
        inputValues[i] = i + 3u;
    D3D12_RANGE inputWritten{0, BufferBytes};
    input->Unmap(0, &inputWritten);

    auto outputA = createBuffer(device, D3D12_HEAP_TYPE_DEFAULT,
        D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COMMON);
    auto outputB = createBuffer(device, D3D12_HEAP_TYPE_DEFAULT,
        D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COMMON);
    auto readbackA = createBuffer(device, D3D12_HEAP_TYPE_READBACK,
        D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST);
    auto readbackB = createBuffer(device, D3D12_HEAP_TYPE_READBACK,
        D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST);
    auto deniedSrvBuffer = createBuffer(device, D3D12_HEAP_TYPE_DEFAULT,
        D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COMMON);

    GuestDescriptorTable guestDescriptors;
    guestDescriptors.registerBuffer(InputId, input.Get());
    guestDescriptors.registerBuffer(OutputAId, outputA.Get());
    guestDescriptors.registerBuffer(OutputBId, outputB.Get());
    guestDescriptors.registerBuffer(DeniedSrvId, deniedSrvBuffer.Get());

    DescriptorHeapArena vaHeap(device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 1, true);
    GpuVirtualAddressSpace guestAddressSpace;
    guestAddressSpace.mapBuffer(GuestOutputABase, outputA.Get(), 0, BufferBytes);
    const auto wireInput = makeStructuredBufferWire(
        GuestDescriptorKind::SrvBuffer, InputId);
    const auto wireA = makeStructuredBufferWire(
        GuestDescriptorKind::UavBuffer, OutputAId);
    const auto freeBeforeBoundaryCheck = vaHeap.freeCount();
    bool rejectedGuestVaOverrun = false;
    try {
        (void)guestDescriptors.createBufferViewFromGuestAddress(
            wireA, vaHeap, guestAddressSpace,
            GuestOutputABase + BufferBytes - ElementBytes);
    } catch (const std::out_of_range&) { rejectedGuestVaOverrun = true; }
    if (!rejectedGuestVaOverrun || vaHeap.freeCount() != freeBeforeBoundaryCheck)
        throw std::runtime_error("Guest VA boundary check failed or consumed a descriptor slot.");
    auto vaView = guestDescriptors.createBufferViewFromGuestAddress(
        wireA, vaHeap, guestAddressSpace, GuestOutputABase);
    if (!vaView.hasRetainedResource() || vaView.handle().gpu.ptr == 0)
        throw std::runtime_error("Guest VA buffer view translation failed.");

    DescriptorHeapArena tableHeap(device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 6, true);
    const auto deniedSrv = makeStructuredBufferWire(
        GuestDescriptorKind::SrvBuffer, DeniedSrvId);
    const std::array<std::array<std::byte, GuestDescriptorBytes>, 1> deniedSrvTable{
        deniedSrv};
    const auto freeBeforeDeniedSrv = tableHeap.freeCount();
    bool rejectedDeniedSrv = false;
    try {
        (void)guestDescriptors.createBufferViewTable(deniedSrvTable, tableHeap);
    } catch (const std::invalid_argument&) {
        rejectedDeniedSrv = true;
    }
    if (!rejectedDeniedSrv || tableHeap.freeCount() != freeBeforeDeniedSrv) {
        throw std::runtime_error(
            "DENY_SHADER_RESOURCE buffer was not rejected before descriptor allocation.");
    }

    std::array<std::array<std::byte, GuestDescriptorBytes>, 3> invalidTable{
        wireInput, wireA, makeStructuredBufferWire(
            GuestDescriptorKind::UavBuffer, OutputBId, ElementCount)};
    const auto freeBeforeTableValidation = tableHeap.freeCount();
    bool rejectedInvalidTable = false;
    try { (void)guestDescriptors.createBufferViewTable(invalidTable, tableHeap); }
    catch (const std::out_of_range&) { rejectedInvalidTable = true; }
    if (!rejectedInvalidTable || tableHeap.freeCount() != freeBeforeTableValidation)
        throw std::runtime_error("Invalid buffer descriptor table was not rejected atomically.");

    const std::array<std::array<std::byte, GuestDescriptorBytes>, 2> firstTableWire{
        wireInput, wireA};
    const auto wireAAsSrv = makeStructuredBufferWire(
        GuestDescriptorKind::SrvBuffer, OutputAId);
    const std::array<std::array<std::byte, GuestDescriptorBytes>, 2> secondTableWire{
        wireAAsSrv, makeStructuredBufferWire(GuestDescriptorKind::UavBuffer, OutputBId)};
    auto firstTable = guestDescriptors.createBufferViewTable(firstTableWire, tableHeap);
    auto secondTable = guestDescriptors.createBufferViewTable(secondTableWire, tableHeap);
    const auto typedShader = shaderSource.parent_path() / "typed_buffer_uav.hlsl";
    const auto typedPipeline = createTextureViewComputePipeline(
        device, compiler, typedShader, 1, 1, L"cs_main", L"cs_6_0");
    const std::array<std::array<std::byte, GuestDescriptorBytes>, 2> typedTableWire{{
        makeStructuredBufferWire(GuestDescriptorKind::SrvBuffer, InputId, 0,
            GuestBufferFormat::R32Uint),
        makeStructuredBufferWire(GuestDescriptorKind::UavBuffer, OutputBId, 0,
            GuestBufferFormat::R32Uint),
    }};
    auto typedTable = guestDescriptors.createBufferViewTable(typedTableWire, tableHeap);
    if (firstTable.size() != 2 || secondTable.size() != 2 || typedTable.size() != 2 ||
        !firstTable[0].hasRetainedResource() || !firstTable[1].hasRetainedResource() ||
        !secondTable[0].hasRetainedResource() || !secondTable[1].hasRetainedResource() ||
        !typedTable[0].hasRetainedResource() || !typedTable[1].hasRetainedResource() ||
        firstTable[0].handle().gpu.ptr == 0 || firstTable[1].handle().gpu.ptr == 0 ||
        secondTable[0].handle().gpu.ptr == 0 || secondTable[1].handle().gpu.ptr == 0 ||
        typedTable[0].handle().gpu.ptr == 0 || typedTable[1].handle().gpu.ptr == 0)
        throw std::runtime_error("Two-pass SRV/UAV descriptor tables were not created.");
    const auto increment = device->GetDescriptorHandleIncrementSize(
        D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    if (firstTable[1].handle().gpu.ptr != firstTable[0].handle().gpu.ptr + increment ||
        secondTable[1].handle().gpu.ptr != secondTable[0].handle().gpu.ptr + increment ||
        secondTable[0].handle().gpu.ptr != firstTable[1].handle().gpu.ptr + increment ||
        typedTable[1].handle().gpu.ptr != typedTable[0].handle().gpu.ptr + increment ||
        typedTable[0].handle().gpu.ptr != secondTable[1].handle().gpu.ptr + increment)
        throw std::runtime_error("Structured and typed descriptor ranges are not physically contiguous.");

    GuestCommandProcessor processor;
    processor.registerResource(InputId, input.Get());
    processor.registerResource(OutputAId, outputA.Get());
    processor.registerResource(OutputBId, outputB.Get());
    const std::array<GuestComputeResourceAccess, 2> firstPassAccesses{{
        {InputId, GuestComputeAccessKind::ShaderRead},
        {OutputAId, GuestComputeAccessKind::UnorderedWrite},
    }};
    const std::array<GuestComputeResourceAccess, 2> secondPassAccesses{{
        {OutputAId, GuestComputeAccessKind::ShaderRead},
        {OutputBId, GuestComputeAccessKind::UnorderedWrite},
    }};
    const auto firstSrvIdentity = decodeGuestBufferDescriptor(wireInput);
    const auto firstUavIdentity = decodeGuestBufferDescriptor(wireA);
    const auto secondSrvIdentity = decodeGuestBufferDescriptor(wireAAsSrv);
    const auto secondUavIdentity = decodeGuestBufferDescriptor(secondTableWire[1]);
    const std::array<GuestComputeDescriptorBinding, 2> firstPassDescriptors{{
        {firstSrvIdentity.resourceId, GuestComputeAccessKind::ShaderRead,
            0, 0, GuestComputeDescriptorDimension::Buffer,
            static_cast<std::uint32_t>(firstSrvIdentity.format),
            firstSrvIdentity.format != GuestBufferFormat::Structured},
        {firstUavIdentity.resourceId, GuestComputeAccessKind::UnorderedWrite,
            0, 0, GuestComputeDescriptorDimension::Buffer,
            static_cast<std::uint32_t>(firstUavIdentity.format),
            firstUavIdentity.format != GuestBufferFormat::Structured},
    }};
    const std::array<GuestComputeDescriptorBinding, 2> secondPassDescriptors{{
        {secondSrvIdentity.resourceId, GuestComputeAccessKind::ShaderRead,
            0, 0, GuestComputeDescriptorDimension::Buffer,
            static_cast<std::uint32_t>(secondSrvIdentity.format),
            secondSrvIdentity.format != GuestBufferFormat::Structured},
        {secondUavIdentity.resourceId, GuestComputeAccessKind::UnorderedWrite,
            0, 0, GuestComputeDescriptorDimension::Buffer,
            static_cast<std::uint32_t>(secondUavIdentity.format),
            secondUavIdentity.format != GuestBufferFormat::Structured},
    }};
    const std::array<GuestComputeDescriptorBinding, 2> mismatchedDescriptors{{
        {OutputAId, GuestComputeAccessKind::ShaderRead},
        {OutputBId, GuestComputeAccessKind::UnorderedWrite},
    }};
    bool rejectedDescriptorResourceMismatch = false;
    try {
        processor.registerComputePipeline(0x4e560207u, pipeline.state.Get(),
            pipeline.rootSignature.Get(), tableHeap.heap(), firstTable[0].handle().gpu,
            firstPassAccesses, mismatchedDescriptors, pipeline.reflectedBindings);
    } catch (const std::invalid_argument&) {
        rejectedDescriptorResourceMismatch = true;
    }
    if (!rejectedDescriptorResourceMismatch ||
        processor.registeredComputePipelineCount() != 0) {
        throw std::runtime_error(
            "Compute pipeline accepted descriptor metadata that disagrees with its resource accesses.");
    }
    auto wrongDescriptorDimension = firstPassDescriptors;
    wrongDescriptorDimension[0].dimension =
        GuestComputeDescriptorDimension::Texture2D;
    bool rejectedWrongDescriptorDimension = false;
    try {
        processor.registerComputePipeline(0x4e56020bu, pipeline.state.Get(),
            pipeline.rootSignature.Get(), tableHeap.heap(), firstTable[0].handle().gpu,
            firstPassAccesses, wrongDescriptorDimension, pipeline.reflectedBindings);
    } catch (const std::invalid_argument&) {
        rejectedWrongDescriptorDimension = true;
    }
    if (!rejectedWrongDescriptorDimension ||
        processor.registeredComputePipelineCount() != 0) {
        throw std::runtime_error(
            "NVC1 registration accepted a Texture2D descriptor for a reflected buffer resource.");
    }
    // Make reflection and descriptor metadata agree on Texture2D while the
    // registered host object remains a buffer. This isolates the host-object
    // dimension check from the shader/table reflection check above.
    auto textureMetadataForBuffer = firstPassDescriptors;
    for (auto& descriptor : textureMetadataForBuffer)
        descriptor.dimension = GuestComputeDescriptorDimension::Texture2D;
    auto textureReflectionForBuffer = pipeline.reflectedBindings;
    for (auto& reflected : textureReflectionForBuffer)
        reflected.dimension = "texture2d";
    bool rejectedHostResourceDimensionMismatch = false;
    try {
        processor.registerComputePipeline(0x4e56020du, pipeline.state.Get(),
            pipeline.rootSignature.Get(), tableHeap.heap(), firstTable[0].handle().gpu,
            firstPassAccesses, textureMetadataForBuffer, textureReflectionForBuffer);
    } catch (const std::invalid_argument&) {
        rejectedHostResourceDimensionMismatch = true;
    }
    if (!rejectedHostResourceDimensionMismatch ||
        processor.registeredComputePipelineCount() != 0) {
        throw std::runtime_error(
            "NVC1 registration accepted Texture2D metadata for a registered D3D12 buffer.");
    }
    auto wrongTypedBufferFormat = firstPassDescriptors;
    wrongTypedBufferFormat[0].typedBufferFormat = true;
    wrongTypedBufferFormat[0].wireFormat =
        static_cast<std::uint32_t>(GuestBufferFormat::R32Sint);
    bool rejectedTypedFormatMismatch = false;
    try {
        processor.registerComputePipeline(0x4e56020cu, pipeline.state.Get(),
            pipeline.rootSignature.Get(), tableHeap.heap(), firstTable[0].handle().gpu,
            firstPassAccesses, wrongTypedBufferFormat, pipeline.reflectedBindings);
    } catch (const std::invalid_argument&) {
        rejectedTypedFormatMismatch = true;
    }
    if (!rejectedTypedFormatMismatch ||
        processor.registeredComputePipelineCount() != 0) {
        throw std::runtime_error(
            "NVC1 registration accepted an incompatible typed-buffer scalar format.");
    }
    auto invalidRegisterLayout = firstPassDescriptors;
    invalidRegisterLayout[0].shaderRegister = 1; // First SRV must be t0.
    bool rejectedWrongShaderRegister = false;
    try {
        processor.registerComputePipeline(0x4e560209u, pipeline.state.Get(),
            pipeline.rootSignature.Get(), tableHeap.heap(), firstTable[0].handle().gpu,
            firstPassAccesses, invalidRegisterLayout, pipeline.reflectedBindings);
    } catch (const std::invalid_argument&) {
        rejectedWrongShaderRegister = true;
    }
    if (!rejectedWrongShaderRegister ||
        processor.registeredComputePipelineCount() != 0) {
        throw std::runtime_error(
            "Compute pipeline accepted an SRV descriptor mapped to the wrong shader register.");
    }
    auto wrongShaderReflection = pipeline.reflectedBindings;
    bool changedReflectedSrv = false;
    for (auto& reflected : wrongShaderReflection) {
        if (reflected.registerClass == ShaderRegisterClass::ShaderResource) {
            reflected.shaderRegister = 1; // Actual DXIL expects t0.
            changedReflectedSrv = true;
            break;
        }
    }
    bool rejectedReflectionDescriptorMismatch = false;
    try {
        processor.registerComputePipeline(0x4e56020au, pipeline.state.Get(),
            pipeline.rootSignature.Get(), tableHeap.heap(), firstTable[0].handle().gpu,
            firstPassAccesses, firstPassDescriptors, wrongShaderReflection);
    } catch (const std::invalid_argument&) {
        rejectedReflectionDescriptorMismatch = true;
    }
    if (!changedReflectedSrv || !rejectedReflectionDescriptorMismatch ||
        processor.registeredComputePipelineCount() != 0) {
        throw std::runtime_error(
            "NVC1 registration accepted DXC reflection that disagrees with the descriptor table.");
    }
    D3D12_GPU_DESCRIPTOR_HANDLE outsideHeapTable{};
    outsideHeapTable.ptr =
        tableHeap.heap()->GetGPUDescriptorHandleForHeapStart().ptr +
        static_cast<std::uint64_t>(tableHeap.capacity()) * increment;
    bool rejectedDescriptorTableOutsideHeap = false;
    try {
        processor.registerComputePipeline(0x4e560208u, pipeline.state.Get(),
            pipeline.rootSignature.Get(), tableHeap.heap(), outsideHeapTable,
            firstPassAccesses, firstPassDescriptors, pipeline.reflectedBindings);
    } catch (const std::out_of_range&) {
        rejectedDescriptorTableOutsideHeap = true;
    }
    if (!rejectedDescriptorTableOutsideHeap ||
        processor.registeredComputePipelineCount() != 0) {
        throw std::runtime_error(
            "Compute pipeline accepted a descriptor table handle outside its heap.");
    }
    processor.registerComputePipeline(ComputePipelineId, pipeline.state.Get(),
        pipeline.rootSignature.Get(), tableHeap.heap(), firstTable[0].handle().gpu,
        firstPassAccesses, firstPassDescriptors, pipeline.reflectedBindings);
    processor.registerComputePipeline(SecondComputePipelineId, secondPipeline.state.Get(),
        secondPipeline.rootSignature.Get(), tableHeap.heap(), secondTable[0].handle().gpu,
        secondPassAccesses, secondPassDescriptors, secondPipeline.reflectedBindings);
    const auto typedSrv = decodeGuestBufferDescriptor(typedTableWire[0]);
    const auto typedUav = decodeGuestBufferDescriptor(typedTableWire[1]);
    const std::array<GuestComputeResourceAccess, 2> typedAccesses{{
        {typedSrv.resourceId, GuestComputeAccessKind::ShaderRead},
        {typedUav.resourceId, GuestComputeAccessKind::UnorderedWrite},
    }};
    const std::array<GuestComputeDescriptorBinding, 2> typedBindings{{
        {typedSrv.resourceId, GuestComputeAccessKind::ShaderRead, 0, 0,
            GuestComputeDescriptorDimension::Buffer,
            static_cast<std::uint32_t>(typedSrv.format), true},
        {typedUav.resourceId, GuestComputeAccessKind::UnorderedWrite, 0, 0,
            GuestComputeDescriptorDimension::Buffer,
            static_cast<std::uint32_t>(typedUav.format), true},
    }};
    processor.registerComputePipeline(0x4e56020eu, typedPipeline.state.Get(),
        typedPipeline.rootSignature.Get(), tableHeap.heap(), typedTable[0].handle().gpu,
        typedAccesses, typedBindings, typedPipeline.reflectedBindings);
    GpuCommandContext context;
    context.initialize(device, D3D12_COMMAND_LIST_TYPE_DIRECT);
    context.states().registerResource(input.Get(), D3D12_RESOURCE_STATE_GENERIC_READ);
    context.states().registerResource(outputA.Get(), D3D12_RESOURCE_STATE_COMMON);
    context.states().registerResource(outputB.Get(), D3D12_RESOURCE_STATE_COMMON);
    context.states().registerResource(readbackA.Get(), D3D12_RESOURCE_STATE_COPY_DEST);
    context.states().registerResource(readbackB.Get(), D3D12_RESOURCE_STATE_COPY_DEST);

    Microsoft::WRL::ComPtr<ID3D12CommandAllocator> allocator;
    HRESULT hr = device->CreateCommandAllocator(
        D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator));
    if (FAILED(hr)) throw std::runtime_error("Multi-UAV command allocator creation failed.");
    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> commands;
    hr = device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
        allocator.Get(), nullptr, IID_PPV_ARGS(&commands));
    if (FAILED(hr)) throw std::runtime_error("Multi-UAV command-list creation failed.");

    const auto firstStream = makeDispatchStream(ComputePipelineId);
    bool rejectedWrongInitialUavState = false;
    try {
        processor.record(firstStream, commands.Get(), context.states());
    } catch (const std::invalid_argument&) {
        rejectedWrongInitialUavState = true;
    }
    if (!rejectedWrongInitialUavState) {
        throw std::runtime_error(
            "NVC1 dispatch did not reject an output buffer outside UNORDERED_ACCESS state.");
    }
    context.states().transitionAll(commands.Get(), outputA.Get(),
        D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    processor.record(firstStream, commands.Get(), context.states());
    context.states().uavBarrier(commands.Get(), outputA.Get());
    context.states().transitionAll(commands.Get(), outputA.Get(),
        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    const auto secondStream = makeDispatchStream(SecondComputePipelineId);
    bool rejectedWrongSecondPassUavState = false;
    try {
        processor.record(secondStream, commands.Get(), context.states());
    } catch (const std::invalid_argument&) {
        rejectedWrongSecondPassUavState = true;
    }
    if (!rejectedWrongSecondPassUavState) {
        throw std::runtime_error(
            "NVC1 second dispatch did not reject its output outside UNORDERED_ACCESS state.");
    }
    context.states().transitionAll(commands.Get(), outputB.Get(),
        D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    processor.record(secondStream, commands.Get(), context.states());
    context.states().uavBarrier(commands.Get(), outputB.Get());
    context.states().transitionAll(commands.Get(), outputA.Get(),
        D3D12_RESOURCE_STATE_COPY_SOURCE);
    context.states().transitionAll(commands.Get(), outputB.Get(),
        D3D12_RESOURCE_STATE_COPY_SOURCE);
    commands->CopyBufferRegion(readbackA.Get(), 0, outputA.Get(), 0, BufferBytes);
    commands->CopyBufferRegion(readbackB.Get(), 0, outputB.Get(), 0, BufferBytes);
    hr = commands->Close();
    if (FAILED(hr)) throw std::runtime_error("Multi-UAV command-list close failed.");
    ID3D12CommandList* lists[] = {commands.Get()};
    const auto fence = context.submit(lists, 1);
    context.wait(fence);
    verifyReadback(readbackA.Get(), 0);
    verifyReadback(readbackB.Get(), 17);

    // Run the same workload through real typed R32_UINT buffer views. This
    // exercises NVD1 decoding, DXGI typed descriptors, DXC reflection and NVC1
    // registration together rather than mutating metadata for a negative test.
    Microsoft::WRL::ComPtr<ID3D12CommandAllocator> typedAllocator;
    hr = device->CreateCommandAllocator(
        D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&typedAllocator));
    if (FAILED(hr)) throw std::runtime_error("Typed-buffer command allocator creation failed.");
    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> typedCommands;
    hr = device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
        typedAllocator.Get(), nullptr, IID_PPV_ARGS(&typedCommands));
    if (FAILED(hr)) throw std::runtime_error("Typed-buffer command-list creation failed.");
    context.states().transitionAll(typedCommands.Get(), outputB.Get(),
        D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    const auto typedStream = makeDispatchStream(0x4e56020eu);
    processor.record(typedStream, typedCommands.Get(), context.states());
    context.states().uavBarrier(typedCommands.Get(), outputB.Get());
    context.states().transitionAll(typedCommands.Get(), outputB.Get(),
        D3D12_RESOURCE_STATE_COPY_SOURCE);
    typedCommands->CopyBufferRegion(readbackB.Get(), 0, outputB.Get(), 0, BufferBytes);
    hr = typedCommands->Close();
    if (FAILED(hr)) throw std::runtime_error("Typed-buffer command-list close failed.");
    ID3D12CommandList* typedLists[] = {typedCommands.Get()};
    const auto typedFence = context.submit(typedLists, 1);
    context.wait(typedFence);
    verifyReadback(readbackB.Get(), 29);

    // Descriptor slots and their retained resources are released only after
    // the command context confirms completion of the final submission.
    context.retireDescriptor(std::move(vaView), fence);
    for (auto& allocation : firstTable) {
        context.retireDescriptor(std::move(allocation), typedFence);
    }
    for (auto& allocation : secondTable) {
        context.retireDescriptor(std::move(allocation), typedFence);
    }
    for (auto& allocation : typedTable) {
        context.retireDescriptor(std::move(allocation), typedFence);
    }
    if (vaHeap.pendingReleaseCount() != 1 ||
        tableHeap.pendingReleaseCount() != firstTableWire.size() + secondTableWire.size() + typedTableWire.size() ||
        vaHeap.liveCount() != 1 ||
        tableHeap.liveCount() != firstTableWire.size() + secondTableWire.size() + typedTableWire.size()) {
        throw std::runtime_error(
            "Descriptor retirement did not preserve in-flight allocations.");
    }
    if (vaHeap.collectCompleted() != 1 ||
        tableHeap.collectCompleted() != firstTableWire.size() + secondTableWire.size() + typedTableWire.size() ||
        vaHeap.liveCount() != 0 || tableHeap.liveCount() != 0 ||
        vaHeap.freeCount() != vaHeap.capacity() ||
        tableHeap.freeCount() != tableHeap.capacity()) {
        throw std::runtime_error(
            "Completed GPU descriptor allocations were not fully reclaimed.");
    }
    return static_cast<std::uint64_t>(ElementCount) * 3;
}
} // namespace nullvi
