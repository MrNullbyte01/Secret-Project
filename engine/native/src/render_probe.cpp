#include "nullvi/render_probe.hpp"
#include "nullvi/pipeline.hpp"
#include "nullvi/shader_compiler.hpp"
#include <windows.h>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>

namespace nullvi {
namespace {
constexpr UINT kWidth = 128;
constexpr UINT kHeight = 128;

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

D3D12_HEAP_PROPERTIES heapProperties(D3D12_HEAP_TYPE type) {
    D3D12_HEAP_PROPERTIES properties{};
    properties.Type = type;
    properties.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
    properties.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
    properties.CreationNodeMask = 1;
    properties.VisibleNodeMask = 1;
    return properties;
}
}

std::uint64_t renderDiagnosticTriangle(
    ID3D12Device* device,
    const std::filesystem::path& source) {
    if (!device) {
        throw std::invalid_argument("D3D12 device pointer is null");
    }

    ShaderCompiler compiler("shader-cache");
    const auto pipeline = createDiagnosticPipeline(device, compiler, source);

    D3D12_RESOURCE_DESC textureDesc{};
    textureDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    textureDesc.Width = kWidth;
    textureDesc.Height = kHeight;
    textureDesc.DepthOrArraySize = 1;
    textureDesc.MipLevels = 1;
    textureDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    textureDesc.SampleDesc.Count = 1;
    textureDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    textureDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;

    D3D12_CLEAR_VALUE clearValue{};
    clearValue.Format = textureDesc.Format;
    clearValue.Color[0] = 0.0f;
    clearValue.Color[1] = 0.0f;
    clearValue.Color[2] = 0.0f;
    clearValue.Color[3] = 1.0f;

    const auto defaultHeap = heapProperties(D3D12_HEAP_TYPE_DEFAULT);
    Microsoft::WRL::ComPtr<ID3D12Resource> target;
    HRESULT hr = device->CreateCommittedResource(
        &defaultHeap,
        D3D12_HEAP_FLAG_NONE,
        &textureDesc,
        D3D12_RESOURCE_STATE_RENDER_TARGET,
        &clearValue,
        IID_PPV_ARGS(&target));
    if (FAILED(hr)) {
        fail("CreateCommittedResource(render target)", hr);
    }

    D3D12_DESCRIPTOR_HEAP_DESC rtvDesc{};
    rtvDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    rtvDesc.NumDescriptors = 1;
    rtvDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> rtvHeap;
    hr = device->CreateDescriptorHeap(&rtvDesc, IID_PPV_ARGS(&rtvHeap));
    if (FAILED(hr)) {
        fail("CreateDescriptorHeap(RTV)", hr);
    }
    const auto rtv = rtvHeap->GetCPUDescriptorHandleForHeapStart();
    device->CreateRenderTargetView(target.Get(), nullptr, rtv);

    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
    UINT rows{};
    UINT64 rowBytes{};
    UINT64 totalBytes{};
    device->GetCopyableFootprints(
        &textureDesc, 0, 1, 0, &footprint, &rows, &rowBytes, &totalBytes);
    if (rows != kHeight || rowBytes < static_cast<UINT64>(kWidth) * 4) {
        throw std::runtime_error("Unexpected D3D12 texture readback footprint");
    }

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
        &readbackHeap,
        D3D12_HEAP_FLAG_NONE,
        &readbackDesc,
        D3D12_RESOURCE_STATE_COPY_DEST,
        nullptr,
        IID_PPV_ARGS(&readback));
    if (FAILED(hr)) {
        fail("CreateCommittedResource(readback)", hr);
    }

    D3D12_COMMAND_QUEUE_DESC queueDesc{};
    queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    queueDesc.Priority = D3D12_COMMAND_QUEUE_PRIORITY_NORMAL;
    queueDesc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> queue;
    hr = device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&queue));
    if (FAILED(hr)) {
        fail("CreateCommandQueue", hr);
    }

    Microsoft::WRL::ComPtr<ID3D12CommandAllocator> allocator;
    hr = device->CreateCommandAllocator(
        D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator));
    if (FAILED(hr)) {
        fail("CreateCommandAllocator", hr);
    }

    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> commands;
    hr = device->CreateCommandList(
        0,
        D3D12_COMMAND_LIST_TYPE_DIRECT,
        allocator.Get(),
        pipeline.state.Get(),
        IID_PPV_ARGS(&commands));
    if (FAILED(hr)) {
        fail("CreateCommandList", hr);
    }

    D3D12_VIEWPORT viewport{};
    viewport.Width = static_cast<float>(kWidth);
    viewport.Height = static_cast<float>(kHeight);
    viewport.MinDepth = 0.0f;
    viewport.MaxDepth = 1.0f;
    const D3D12_RECT scissor{
        0, 0, static_cast<LONG>(kWidth), static_cast<LONG>(kHeight)
    };

    commands->RSSetViewports(1, &viewport);
    commands->RSSetScissorRects(1, &scissor);
    commands->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    commands->ClearRenderTargetView(rtv, clearValue.Color, 0, nullptr);
    commands->SetGraphicsRootSignature(pipeline.rootSignature.Get());
    commands->SetPipelineState(pipeline.state.Get());
    commands->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    commands->DrawInstanced(3, 1, 0, 0);

    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = target.Get();
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
    barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
    commands->ResourceBarrier(1, &barrier);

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
        fail("Close command list", hr);
    }

    Microsoft::WRL::ComPtr<ID3D12Fence> fence;
    hr = device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence));
    if (FAILED(hr)) {
        fail("CreateFence", hr);
    }

    ID3D12CommandList* submitted[] = {commands.Get()};
    queue->ExecuteCommandLists(1, submitted);
    constexpr UINT64 fenceValue = 1;
    hr = queue->Signal(fence.Get(), fenceValue);
    if (FAILED(hr)) {
        fail("ID3D12CommandQueue::Signal", hr);
    }

    EventGuard event{CreateEventW(nullptr, FALSE, FALSE, nullptr)};
    if (!event.value) {
        throw std::runtime_error("CreateEventW failed while waiting for GPU");
    }
    const UINT64 completedBeforeWait = fence->GetCompletedValue();
    if (completedBeforeWait == UINT64_MAX) {
        fail("D3D12 device removed before fence completion",
             device->GetDeviceRemovedReason());
    }
    if (completedBeforeWait < fenceValue) {
        hr = fence->SetEventOnCompletion(fenceValue, event.value);
        if (FAILED(hr)) {
            fail("ID3D12Fence::SetEventOnCompletion", hr);
        }
        // Never leave a diagnostic run blocked forever if the driver hangs.
        constexpr DWORD kGpuWaitTimeoutMs = 30000;
        const DWORD wait = WaitForSingleObject(event.value, kGpuWaitTimeoutMs);
        if (wait == WAIT_TIMEOUT) {
            const HRESULT removed = device->GetDeviceRemovedReason();
            if (FAILED(removed)) {
                fail("D3D12 device removed while waiting for GPU", removed);
            }
            throw std::runtime_error(
                "Timed out after 30 seconds waiting for the D3D12 render fence");
        }
        if (wait != WAIT_OBJECT_0) {
            throw std::runtime_error(
                "WaitForSingleObject failed while waiting for D3D12 GPU fence");
        }
    }
    if (fence->GetCompletedValue() < fenceValue) {
        fail("D3D12 fence did not complete",
             device->GetDeviceRemovedReason());
    }

    D3D12_RANGE readRange{0, static_cast<SIZE_T>(totalBytes)};
    void* mapped{};
    hr = readback->Map(0, &readRange, &mapped);
    if (FAILED(hr)) {
        fail("Map readback buffer", hr);
    }

    const auto* pixels = static_cast<const std::uint8_t*>(mapped);
    std::uint64_t coloredPixels{};
    for (UINT y = 0; y < kHeight; ++y) {
        const auto* row = pixels +
            static_cast<SIZE_T>(y) * footprint.Footprint.RowPitch;
        for (UINT x = 0; x < kWidth; ++x) {
            const auto* pixel = row + static_cast<SIZE_T>(x) * 4;
            if (pixel[0] != 0 || pixel[1] != 0 || pixel[2] != 0) {
                ++coloredPixels;
            }
        }
    }
    const D3D12_RANGE noWrites{0, 0};
    readback->Unmap(0, &noWrites);

    if (coloredPixels == 0) {
        throw std::runtime_error(
            "GPU completed the commands but readback contained no shaded pixels");
    }
    return coloredPixels;
}
}
