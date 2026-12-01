#include "nullvi/upload_ring_probe.hpp"

#include "nullvi/gpu_command_context.hpp"
#include "nullvi/guest_command_processor.hpp"
#include "nullvi/guest_command_stream.hpp"
#include "nullvi/resource_allocator.hpp"
#include "nullvi/upload_ring.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <limits>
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
    constexpr std::uint32_t SliceCount = 3;
    constexpr std::uint32_t TotalBytes = CopyBytes * SliceCount;
    constexpr std::uint64_t RingBytes = 64ull * 1024ull;
    constexpr std::uint32_t SourceId = 9201;
    constexpr std::uint32_t DestinationId = 9202;
    constexpr std::uint32_t ReadbackId = 9203;
    constexpr std::uint64_t SourceGuestBase = 0x0000005600000000ull;
    constexpr std::uint64_t DestinationGuestBase = 0x0000007800000000ull;

    GpuCommandContext context;
    context.initialize(device, D3D12_COMMAND_LIST_TYPE_DIRECT);

    ResourceAllocator resources(device, adapter, memoryPlan);
    UploadRing uploadRing(resources, context.queue(), RingBytes);

    std::array<UploadRingSlice, SliceCount> slices{};
    std::array<std::array<std::byte, CopyBytes>, SliceCount> expected{};
    for (std::uint32_t sliceIndex = 0; sliceIndex < SliceCount; ++sliceIndex) {
        slices[sliceIndex] = uploadRing.allocate(
            CopyBytes, D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);
        for (std::uint32_t byteIndex = 0; byteIndex < CopyBytes; ++byteIndex) {
            expected[sliceIndex][byteIndex] = static_cast<std::byte>(
                (byteIndex * (53u + sliceIndex * 18u) +
                 19u + sliceIndex * 47u) & 0xffu);
        }
        std::memcpy(slices[sliceIndex].cpuAddress,
                    expected[sliceIndex].data(), CopyBytes);
    }

    auto destination = resources.allocateBuffer(
        TotalBytes, ResourceClass::Default,
        D3D12_RESOURCE_STATE_COPY_DEST);

    D3D12_HEAP_PROPERTIES readbackHeap{};
    readbackHeap.Type = D3D12_HEAP_TYPE_READBACK;
    readbackHeap.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
    readbackHeap.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
    readbackHeap.CreationNodeMask = 1;
    readbackHeap.VisibleNodeMask = 1;

    D3D12_RESOURCE_DESC readbackDesc{};
    readbackDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    readbackDesc.Width = TotalBytes;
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
    processor.registerResource(ReadbackId, readback.Get());
    processor.mapGuestBufferAddress(
        SourceId, SourceGuestBase, 0, uploadRing.capacityBytes());
    processor.mapGuestBufferAddress(
        DestinationId, DestinationGuestBase, 0, TotalBytes);

    std::vector<std::byte> stream(
        GuestCommandStreamHeaderBytes +
        static_cast<std::size_t>(SliceCount) * GuestCommandPacketBytes);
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
    const auto packetOffset = [](std::uint32_t index) {
        return GuestCommandStreamHeaderBytes +
            static_cast<std::size_t>(index) * GuestCommandPacketBytes;
    };
    const auto writeCopyPacket = [&](std::uint32_t index,
                                     std::uint64_t sourceAddress,
                                     std::uint64_t destinationAddress,
                                     std::uint32_t byteCount) {
        const std::size_t packet = packetOffset(index);
        write16(packet,
                static_cast<std::uint16_t>(GuestCommandOpcode::CopyBufferVa));
        write32(packet + 4, static_cast<std::uint32_t>(sourceAddress));
        write32(packet + 8, static_cast<std::uint32_t>(sourceAddress >> 32));
        write32(packet + 12, static_cast<std::uint32_t>(destinationAddress));
        write32(packet + 16, static_cast<std::uint32_t>(destinationAddress >> 32));
        write32(packet + 20, byteCount);
    };

    stream[0] = std::byte{'N'};
    stream[1] = std::byte{'V'};
    stream[2] = std::byte{'C'};
    stream[3] = std::byte{'1'};
    write16(4, GuestCommandStreamVersion);
    write16(6, static_cast<std::uint16_t>(GuestCommandStreamHeaderBytes));
    write32(8, SliceCount);
    write32(12, SliceCount * static_cast<std::uint32_t>(GuestCommandPacketBytes));

    for (std::uint32_t sliceIndex = 0; sliceIndex < SliceCount; ++sliceIndex) {
        const auto sourceAddress =
            SourceGuestBase + slices[sliceIndex].offsetBytes;
        const auto destinationAddress =
            DestinationGuestBase +
            static_cast<std::uint64_t>(sliceIndex) * CopyBytes;
        writeCopyPacket(sliceIndex, sourceAddress, destinationAddress, CopyBytes);
    }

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

    // Put a valid state transition before an invalid final copy. Full NVC1
    // preflight must reject the entire stream without recording that barrier.
    std::vector<std::byte> invalidStream(
        GuestCommandStreamHeaderBytes +
        static_cast<std::size_t>(SliceCount + 1u) * GuestCommandPacketBytes);
    invalidStream[0] = std::byte{'N'};
    invalidStream[1] = std::byte{'V'};
    invalidStream[2] = std::byte{'C'};
    invalidStream[3] = std::byte{'1'};
    const auto invalidWrite16 = [&](std::size_t offset, std::uint16_t value) {
        invalidStream[offset] = static_cast<std::byte>(value & 0xffu);
        invalidStream[offset + 1] =
            static_cast<std::byte>((value >> 8) & 0xffu);
    };
    const auto invalidWrite32 = [&](std::size_t offset, std::uint32_t value) {
        for (unsigned i = 0; i < 4; ++i) {
            invalidStream[offset + i] =
                static_cast<std::byte>((value >> (i * 8)) & 0xffu);
        }
    };
    invalidWrite16(4, GuestCommandStreamVersion);
    invalidWrite16(6, static_cast<std::uint16_t>(GuestCommandStreamHeaderBytes));
    invalidWrite32(8, SliceCount + 1u);
    invalidWrite32(12,
        (SliceCount + 1u) * static_cast<std::uint32_t>(GuestCommandPacketBytes));

    const auto barrierPacket = GuestCommandStreamHeaderBytes;
    invalidWrite16(
        barrierPacket,
        static_cast<std::uint16_t>(GuestCommandOpcode::BarrierAll));
    invalidWrite32(barrierPacket + 4, ReadbackId);
    invalidWrite32(barrierPacket + 8, D3D12_RESOURCE_STATE_COPY_DEST);
    invalidWrite32(barrierPacket + 12, D3D12_RESOURCE_STATE_COPY_SOURCE);

    std::copy(stream.begin() + static_cast<std::ptrdiff_t>(GuestCommandStreamHeaderBytes),
              stream.end(),
              invalidStream.begin() + static_cast<std::ptrdiff_t>(
                  GuestCommandStreamHeaderBytes + GuestCommandPacketBytes));
    const std::size_t invalidLastPacket =
        GuestCommandStreamHeaderBytes +
        static_cast<std::size_t>(SliceCount) * GuestCommandPacketBytes;
    const auto invalidDestinationAddress =
        DestinationGuestBase + TotalBytes - 1u;
    invalidWrite16(
        invalidLastPacket,
        static_cast<std::uint16_t>(GuestCommandOpcode::CopyBufferVa));
    invalidWrite32(invalidLastPacket + 4,
                   static_cast<std::uint32_t>(
                       SourceGuestBase + slices[SliceCount - 1u].offsetBytes));
    invalidWrite32(invalidLastPacket + 8,
                   static_cast<std::uint32_t>(
                       (SourceGuestBase +
                        slices[SliceCount - 1u].offsetBytes) >> 32));
    invalidWrite32(invalidLastPacket + 12,
                   static_cast<std::uint32_t>(invalidDestinationAddress));
    invalidWrite32(invalidLastPacket + 16,
                   static_cast<std::uint32_t>(invalidDestinationAddress >> 32));
    invalidWrite32(invalidLastPacket + 20, 2);

    bool fullStreamRejected = false;
    try {
        processor.record(invalidStream, commandList.Get(), states);
    } catch (const std::out_of_range&) {
        fullStreamRejected = true;
    }
    if (!fullStreamRejected ||
        states.state(readback.Get()) != D3D12_RESOURCE_STATE_COPY_DEST ||
        states.state(destination.get()) != D3D12_RESOURCE_STATE_COPY_DEST) {
        throw std::runtime_error(
            "NVC1 upload-ring batch preflight recorded a partial stream before rejecting the final packet.");
    }

    processor.record(stream, commandList.Get(), states);
    states.transitionAll(
        commandList.Get(), destination.get(),
        D3D12_RESOURCE_STATE_COPY_SOURCE);
    commandList->CopyBufferRegion(
        readback.Get(), 0, destination.get(), 0, TotalBytes);

    hr = commandList->Close();
    if (FAILED(hr)) {
        throw std::runtime_error(
            "NVC1 upload-ring smoke failed to close its command list.");
    }

    // Hold the queue behind a CPU gate so the upload reservations remain
    // genuinely in flight while we test fence retirement and collection.
    Microsoft::WRL::ComPtr<ID3D12Fence> queueGate;
    hr = device->CreateFence(0, D3D12_FENCE_FLAG_NONE,
                             IID_PPV_ARGS(&queueGate));
    if (FAILED(hr)) {
        throw std::runtime_error(
            "NVC1 upload-ring smoke failed to create its queue gate fence.");
    }
    hr = context.queue().queue()->Wait(queueGate.Get(), 1);
    if (FAILED(hr)) {
        throw std::runtime_error(
            "NVC1 upload-ring smoke failed to gate its DIRECT queue.");
    }
    struct CpuFenceGateGuard {
        ID3D12Fence* fence{};
        ~CpuFenceGateGuard() noexcept {
            if (!fence) return;
            const auto completed = fence->GetCompletedValue();
            if (completed != (std::numeric_limits<std::uint64_t>::max)() &&
                completed < 1) {
                (void)fence->Signal(1);
            }
        }
    };
    [[maybe_unused]] CpuFenceGateGuard queueGateGuard{queueGate.Get()};

    // A fence submitted before these copies must not be accepted as their
    // retirement point, even though it belongs to the same queue timeline.
    const auto staleFenceValue = context.queue().signal();
    ID3D12CommandList* lists[] = {commandList.Get()};
    const auto fenceValue = context.submit(lists, 1);
    if (context.queue().lastSubmittedValue() != fenceValue) {
        throw std::runtime_error(
            "GpuQueue did not report the latest upload-ring copy submission fence.");
    }

    bool staleFenceRejected = false;
    try {
        uploadRing.retire(slices.front(), staleFenceValue);
    } catch (const std::invalid_argument&) {
        staleFenceRejected = true;
    }
    if (!staleFenceRejected) {
        throw std::runtime_error(
            "Upload ring accepted an earlier queue fence that did not cover its copy submission.");
    }

    uploadRing.retireBatch(slices, fenceValue);
    if (uploadRing.collectCompleted() != 0 ||
        uploadRing.stats().activeReservations != SliceCount ||
        uploadRing.stats().retiredReservations != SliceCount) {
        throw std::runtime_error(
            "NVC1 upload-ring slices were reclaimed before their gated queue fence completed.");
    }

    hr = queueGate->Signal(1);
    if (FAILED(hr)) {
        throw std::runtime_error(
            "NVC1 upload-ring smoke failed to release its DIRECT queue gate.");
    }
    context.wait(fenceValue);

    void* readbackMemory = nullptr;
    const D3D12_RANGE readRange{0, TotalBytes};
    hr = readback->Map(0, &readRange, &readbackMemory);
    if (FAILED(hr) || !readbackMemory) {
        throw std::runtime_error(
            "NVC1 upload-ring smoke failed to map the readback buffer.");
    }

    bool matches = true;
    const auto* actualBytes = static_cast<const std::byte*>(readbackMemory);
    for (std::uint32_t sliceIndex = 0; sliceIndex < SliceCount; ++sliceIndex) {
        if (std::memcmp(
                actualBytes + static_cast<std::size_t>(sliceIndex) * CopyBytes,
                expected[sliceIndex].data(), CopyBytes) != 0) {
            matches = false;
            break;
        }
    }
    const D3D12_RANGE noCpuWrite{0, 0};
    readback->Unmap(0, &noCpuWrite);

    (void)uploadRing.collectCompleted();
    const auto ringStats = uploadRing.stats();
    if (!matches) {
        throw std::runtime_error(
            "NVC1 batched upload-ring CopyBufferVa readback did not match all source slices.");
    }
    if (ringStats.activeReservations != 0 ||
        ringStats.occupiedBytes != 0 ||
        ringStats.availableBytes != uploadRing.capacityBytes()) {
        throw std::runtime_error(
            "NVC1 upload-ring batch slices were not all reclaimed after the shared queue fence completed.");
    }

    return TotalBytes;
}

} // namespace nullvi
