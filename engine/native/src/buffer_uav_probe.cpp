#include "nullvi/buffer_uav_probe.hpp"
#include "nullvi/descriptor_heap.hpp"
#include "nullvi/guest_descriptor.hpp"
#include "nullvi/guest_command_processor.hpp"
#include "nullvi/guest_command_stream.hpp"
#include "nullvi/gpu_command_context.hpp"
#include "nullvi/pipeline.hpp"
#include "nullvi/shader_compiler.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>
#include <wrl/client.h>

namespace nullvi {
namespace {
constexpr std::uint32_t ElementCount = 1024;
constexpr std::uint32_t ElementBytes = sizeof(std::uint32_t);
constexpr std::uint32_t BufferBytes = ElementCount * ElementBytes;
constexpr std::uint32_t BufferResourceId = 0x4e560201u;
constexpr std::uint32_t ComputePipelineId = 0x4e560202u;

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

std::array<std::byte, GuestDescriptorBytes> makeStructuredUavWire() {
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
    b[6] = static_cast<std::byte>(static_cast<std::uint8_t>(GuestDescriptorKind::UavBuffer));
    b[7] = static_cast<std::byte>(1); // Buffer dimension
    write32(8, static_cast<std::uint32_t>(GuestBufferFormat::Structured));
    write32(12, BufferResourceId);
    write32(16, 0);
    write32(20, ElementCount);
    write32(24, ElementBytes);
    return b;
}

std::vector<std::byte> makeDispatchStream() {
    std::vector<std::byte> b(GuestCommandStreamHeaderBytes + GuestCommandPacketBytes);
    b[0] = std::byte{'N'}; b[1] = std::byte{'V'};
    b[2] = std::byte{'C'}; b[3] = std::byte{'1'};
    put16(b, 4, GuestCommandStreamVersion);
    put16(b, 6, static_cast<std::uint16_t>(GuestCommandStreamHeaderBytes));
    put32(b, 8, 1);
    put32(b, 12, static_cast<std::uint32_t>(GuestCommandPacketBytes));
    const auto p = GuestCommandStreamHeaderBytes;
    put16(b, p, static_cast<std::uint16_t>(GuestCommandOpcode::Dispatch));
    put32(b, p + 4, ComputePipelineId);
    put32(b, p + 8, ElementCount / 64);
    put32(b, p + 12, 1);
    put32(b, p + 16, 1);
    return b;
}
}

std::uint64_t runBufferUavComputeSmoke(
    ID3D12Device* device, const std::filesystem::path& shaderSource) {
    if (!device) throw std::invalid_argument("D3D12 device pointer is null.");

    ShaderCompiler compiler("shader-cache");
    const auto pipeline = createUavComputePipeline(
        device, compiler, shaderSource, L"cs_main", L"cs_6_0", 1);

    const auto defaultHeap = heapProperties(D3D12_HEAP_TYPE_DEFAULT);
    const auto readbackHeap = heapProperties(D3D12_HEAP_TYPE_READBACK);
    const auto desc = bufferDescription(
        BufferBytes, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
    Microsoft::WRL::ComPtr<ID3D12Resource> output;
    HRESULT hr = device->CreateCommittedResource(
        &defaultHeap, D3D12_HEAP_FLAG_NONE, &desc,
        D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&output));
    if (FAILED(hr)) throw std::runtime_error("Buffer UAV output allocation failed.");

    const auto readbackDesc = bufferDescription(BufferBytes, D3D12_RESOURCE_FLAG_NONE);
    Microsoft::WRL::ComPtr<ID3D12Resource> readback;
    hr = device->CreateCommittedResource(
        &readbackHeap, D3D12_HEAP_FLAG_NONE, &readbackDesc,
        D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback));
    if (FAILED(hr)) throw std::runtime_error("Buffer UAV readback allocation failed.");

    DescriptorHeapArena descriptorHeap(
        device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 1, true);
    GuestDescriptorTable guestDescriptors;
    guestDescriptors.registerBuffer(BufferResourceId, output.Get());
    constexpr std::uint64_t GuestOutputBase = 0x400000000ull;
    GpuVirtualAddressSpace guestAddressSpace;
    guestAddressSpace.mapBuffer(
        GuestOutputBase, output.Get(), 0, BufferBytes);
    const auto wire = makeStructuredUavWire();
    const auto freeBeforeBoundaryCheck = descriptorHeap.freeCount();
    bool rejectedGuestVaOverrun = false;
    try {
        (void)guestDescriptors.createBufferViewFromGuestAddress(
            wire, descriptorHeap, guestAddressSpace,
            GuestOutputBase + BufferBytes - ElementBytes);
    } catch (const std::out_of_range&) {
        rejectedGuestVaOverrun = true;
    }
    if (!rejectedGuestVaOverrun ||
        descriptorHeap.freeCount() != freeBeforeBoundaryCheck) {
        throw std::runtime_error(
            "Guest VA descriptor boundary check failed or consumed a descriptor slot.");
    }
    auto uav = guestDescriptors.createBufferViewFromGuestAddress(
        wire, descriptorHeap, guestAddressSpace, GuestOutputBase);
    if (!uav.hasRetainedResource() || !uav.handle().shaderVisible ||
        uav.handle().gpu.ptr == 0)
        throw std::runtime_error("Structured-buffer UAV translation did not retain its resource or GPU handle.");

    GuestCommandProcessor processor;
    processor.registerComputePipeline(
        ComputePipelineId, pipeline.state.Get(), pipeline.rootSignature.Get(),
        descriptorHeap.heap(), uav.handle().gpu);

    GpuCommandContext context;
    context.initialize(device, D3D12_COMMAND_LIST_TYPE_DIRECT);
    context.states().registerResource(output.Get(), D3D12_RESOURCE_STATE_COMMON);
    context.states().registerResource(readback.Get(), D3D12_RESOURCE_STATE_COPY_DEST);

    Microsoft::WRL::ComPtr<ID3D12CommandAllocator> allocator;
    hr = device->CreateCommandAllocator(
        D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator));
    if (FAILED(hr)) throw std::runtime_error("Buffer UAV command allocator creation failed.");
    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> commands;
    hr = device->CreateCommandList(
        0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr,
        IID_PPV_ARGS(&commands));
    if (FAILED(hr)) throw std::runtime_error("Buffer UAV command-list creation failed.");

    context.states().transitionAll(
        commands.Get(), output.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    const auto stream = makeDispatchStream();
    processor.record(stream, commands.Get(), context.states());
    context.states().uavBarrier(commands.Get(), output.Get());
    context.states().transitionAll(
        commands.Get(), output.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE);
    commands->CopyBufferRegion(readback.Get(), 0, output.Get(), 0, BufferBytes);
    hr = commands->Close();
    if (FAILED(hr)) throw std::runtime_error("Buffer UAV command-list close failed.");

    ID3D12CommandList* lists[] = {commands.Get()};
    const auto fence = context.submit(lists, 1);
    context.wait(fence);

    void* mapped = nullptr;
    D3D12_RANGE readRange{0, BufferBytes};
    hr = readback->Map(0, &readRange, &mapped);
    if (FAILED(hr) || !mapped) throw std::runtime_error("Buffer UAV readback map failed.");
    bool matches = true;
    const auto* values = static_cast<const std::uint32_t*>(mapped);
    for (std::uint32_t i = 0; i < ElementCount; ++i) {
        const std::uint32_t expected = i * 1664525u + 1013904223u;
        if (values[i] != expected) { matches = false; break; }
    }
    D3D12_RANGE noWrite{0, 0};
    readback->Unmap(0, &noWrite);
    if (!matches) throw std::runtime_error("NVC1 buffer UAV compute output did not match the expected pattern.");

    return ElementCount;
}

} // namespace nullvi
