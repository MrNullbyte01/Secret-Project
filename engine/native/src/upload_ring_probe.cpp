#include "nullvi/upload_ring_probe.hpp"

#include "nullvi/gpu_command_context.hpp"
#include "nullvi/guest_command_processor.hpp"
#include "nullvi/guest_command_stream.hpp"
#include "nullvi/resource_allocator.hpp"
#include "nullvi/upload_ring.hpp"

#include <array>
#include <cstddef>
#include <cstring>
#include <stdexcept>
#include <vector>
#include <wrl/client.h>

namespace nullvi {

std::uint64_t runNvc1UploadRingSmoke(
    ID3D12Device* device, IDXGIAdapter3* adapter,
    const MemoryPlan& memoryPlan) {
    if (!device || !adapter) {
        throw std::invalid_argument(
            "NVC1 upload-ring smoke requires a D3D12 device and adapter.");
    }

    constexpr std::uint32_t CopyBytes = 4096;
    constexpr std::uint64_t RingBytes = 64ull * 1024ull;
    constexpr std::uint32_t SourceId = 9201;
    constexpr std::uint32_t DestinationId = 9202;
    constexpr std::uint64_t SourceGuestBase = 0x0000005600000000ull;
    constexpr std::uint64_t DestinationGuestBase = 0x0000007800000000ull;

    GpuCommandContext context;
    context.initialize(device, D3D12_COMMAND_LIST_TYPE_DIRECT);

    ResourceAllocator resources(device, adapter, memoryPlan);
    UploadRing uploadRing(resources, context.queue(), RingBytes);
    const auto slice = uploadRing.allocate(
        CopyBytes, D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);

    std::array<std::byte, CopyBytes> expected{};
    for (std::uint32_t i = 0; i < CopyBytes; ++i) {
        expected[i] = static_cast<std::byte>((i * 53u + 19u) & 0xffu);
    }
    std::memcpy(slice.cpuAddress, expected.data(), expected.size());

    auto destination = resources.allocateBuffer(
        CopyBytes, ResourceClass::Default,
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
    HRESULT hr = device->CreateCommittedResource(
        &readbackHeap, D3D12_HEAP_FLAG_NONE, &readbackDesc,
        D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
        IID_PPV_ARGS(&readback));
    if (FAILED(hr)) {
        throw std::runtime_error(
            "NVC1 upload-ring smoke failed to create the readback buffer.");
    }

    auto& states = context.states();
    states.registerResource(
        uploadRing.resource(), D3D12_RESOURCE_STATE_GENERIC_READ);
    states.registerResource(
        destination.get(), D3D12_RESOURCE_STATE_COPY_DEST);
    states.registerResource(
        readback.Get(), D3D12_RESOURCE_STATE_COPY_DEST);

    GuestCommandProcessor processor;
    processor.registerResource(SourceId, uploadRing.resource());
    processor.registerResource(DestinationId, destination.get());
    processor.mapGuestBufferAddress(
        SourceId, SourceGuestBase, 0, uploadRing.capacityBytes());
    processor.mapGuestBufferAddress(
        DestinationId, DestinationGuestBase, 0, CopyBytes);

    const std::uint64_t sourceGuestAddress =
        SourceGuestBase + slice.offsetBytes;

    std::vector<std::byte> stream(
        GuestCommandStreamHeaderBytes + GuestCommandPacketBytes);
    const auto write16 = [&](std::size_t offset, std::uint16_t value) {
        stream[offset] = static_cast<std::byte>(value & 0xffu);
        stream[offset + 1] =
            static_cast<std::byte>((value >> 8) & 0xffu);
    };
    const auto write32 = [&](std::size_t offset, std::uint32_t value) {
        for (unsigned i = 0; i < 4; ++i) {
            stream[offset + i] =
                static_cast<std::byte>((value >> (i * 8)) & 0xffu);
        }
    };

    stream[0] = std::byte{'N'};
    stream[1] = std::byte{'V'};
    stream[2] = std::byte{'C'};
    stream[3] = std::byte{'1'};
    write16(4, GuestCommandStreamVersion);
    write16(6, static_cast<std::uint16_t>(GuestCommandStreamHeaderBytes));
    write32(8, 1);
    write32(12, static_cast<std::uint32_t>(GuestCommandPacketBytes));

    const std::size_t packet = GuestCommandStreamHeaderBytes;
    write16(packet, static_cast<std::uint16_t>(GuestCommandOpcode::CopyBufferVa));
    write32(packet + 4, static_cast<std::uint32_t>(sourceGuestAddress));
    write32(packet + 8, static_cast<std::uint32_t>(sourceGuestAddress >> 32));
    write32(packet + 12, static_cast<std::uint32_t>(DestinationGuestBase));
    write32(packet + 16, static_cast<std::uint32_t>(DestinationGuestBase >> 32));
    write32(packet + 20, CopyBytes);

    Microsoft::WRL::ComPtr<ID3D12CommandAllocator> commandAllocator;
    hr = device->CreateCommandAllocator(
        D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&commandAllocator));
    if (FAILED(hr)) {
        throw std::runtime_error(
            "NVC1 upload-ring smoke failed to create a command allocator.");
    }

    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> commandList;
    hr = device->CreateCommandList(
        0, D3D12_COMMAND_LIST_TYPE_DIRECT, commandAllocator.Get(), nullptr,
        IID_PPV_ARGS(&commandList));
    if (FAILED(hr)) {
        throw std::runtime_error(
            "NVC1 upload-ring smoke failed to create a command list.");
    }

    // The source mapping spans the whole ring, but the destination mapping is
    // exactly one copy. The processor must reject a crossing access before it
    // emits any native command for the stream.
    write32(packet + 12,
            static_cast<std::uint32_t>(DestinationGuestBase + CopyBytes - 1));
    write32(packet + 16,
            static_cast<std::uint32_t>(
                (DestinationGuestBase + CopyBytes - 1) >> 32));
    write32(packet + 20, 2);

    bool destinationBoundaryRejected = false;
    try {
        processor.record(stream, commandList.Get(), states);
    } catch (const std::out_of_range&) {
        destinationBoundaryRejected = true;
    }
    if (!destinationBoundaryRejected) {
        throw std::runtime_error(
            "NVC1 upload-ring VA copy accepted a destination range crossing its guest mapping.");
    }

    write32(packet + 12, static_cast<std::uint32_t>(DestinationGuestBase));
    write32(packet + 16,
            static_cast<std::uint32_t>(DestinationGuestBase >> 32));
    write32(packet + 20, CopyBytes);
    processor.record(stream, commandList.Get(), states);

    states.transitionAll(
        commandList.Get(), destination.get(),
        D3D12_RESOURCE_STATE_COPY_SOURCE);
    commandList->CopyBufferRegion(
        readback.Get(), 0, destination.get(), 0, CopyBytes);

    hr = commandList->Close();
    if (FAILED(hr)) {
        throw std::runtime_error(
            "NVC1 upload-ring smoke failed to close its command list.");
    }

    ID3D12CommandList* lists[] = {commandList.Get()};
    const auto fenceValue = context.submit(lists, 1);
    uploadRing.retire(slice, fenceValue);
    context.wait(fenceValue);

    void* readbackMemory = nullptr;
    const D3D12_RANGE readRange{0, CopyBytes};
    hr = readback->Map(0, &readRange, &readbackMemory);
    if (FAILED(hr) || !readbackMemory) {
        throw std::runtime_error(
            "NVC1 upload-ring smoke failed to map the readback buffer.");
    }
    const bool matches =
        std::memcmp(readbackMemory, expected.data(), expected.size()) == 0;
    const D3D12_RANGE noCpuWrite{0, 0};
    readback->Unmap(0, &noCpuWrite);

    (void)uploadRing.collectCompleted();
    const auto ringStats = uploadRing.stats();
    if (!matches) {
        throw std::runtime_error(
            "NVC1 upload-ring CopyBufferVa GPU readback did not match the source bytes.");
    }
    if (ringStats.activeReservations != 0 ||
        ringStats.occupiedBytes != 0 ||
        ringStats.availableBytes != uploadRing.capacityBytes()) {
        throw std::runtime_error(
            "NVC1 upload-ring slice was not reclaimed after its queue fence completed.");
    }

    return CopyBytes;
}

} // namespace nullvi
