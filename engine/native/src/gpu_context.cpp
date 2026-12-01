#include "nullvi/gpu_context.hpp"
#include <windows.h>
#include <d3d12sdklayers.h>
#include <stdexcept>
#include <vector>
#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace nullvi {
namespace {
[[noreturn]] void fail(const char* what, HRESULT hr) {
    throw std::runtime_error(std::string(what) + " failed (HRESULT " +
        std::to_string(static_cast<unsigned long>(hr)) + ")");
}
bool environmentFlag(const char* name) noexcept {
    const char* value = std::getenv(name);
    if (!value) return false;
    return std::strcmp(value, "1") == 0 ||
           std::strcmp(value, "true") == 0 ||
           std::strcmp(value, "TRUE") == 0 ||
           std::strcmp(value, "yes") == 0 ||
           std::strcmp(value, "YES") == 0;
}

}

std::string utf8(const std::wstring& value) {
    if (value.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, value.data(),
        static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
    if (size <= 0) return {};
    std::string out(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
        out.data(), size, nullptr, nullptr);
    return out;
}

void GpuContext::initialize() {
    const bool requestGpuValidation =
        environmentFlag("NULLVI_GPU_VALIDATION");
    const bool requestDebugLayer =
        environmentFlag("NULLVI_D3D12_DEBUG") || requestGpuValidation;

    UINT factoryFlags = 0;
    if (requestDebugLayer) {
        Microsoft::WRL::ComPtr<ID3D12Debug> debugController;
        HRESULT debugHr = D3D12GetDebugInterface(
            IID_PPV_ARGS(&debugController));
        if (FAILED(debugHr) || !debugController) {
            throw std::runtime_error(
                "D3D12 debug layer was requested but is unavailable. "
                "Install the Windows Graphics Tools optional feature "
                "or unset NULLVI_D3D12_DEBUG/NULLVI_GPU_VALIDATION.");
        }
        debugController->EnableDebugLayer();
        factoryFlags |= DXGI_CREATE_FACTORY_DEBUG;

        if (requestGpuValidation) {
            Microsoft::WRL::ComPtr<ID3D12Debug1> debugController1;
            debugHr = debugController.As(&debugController1);
            if (FAILED(debugHr) || !debugController1) {
                throw std::runtime_error(
                    "GPU-based validation was requested but ID3D12Debug1 "
                    "is unavailable on this D3D12 runtime.");
            }
            debugController1->SetEnableGPUBasedValidation(TRUE);
            debugController1->SetEnableSynchronizedCommandQueueValidation(TRUE);
        }
    }

    Microsoft::WRL::ComPtr<IDXGIFactory6> factory;
    HRESULT hr = CreateDXGIFactory2(factoryFlags, IID_PPV_ARGS(&factory));
    if (FAILED(hr)) fail("CreateDXGIFactory2", hr);

    Microsoft::WRL::ComPtr<IDXGIAdapter1> selected;
    SIZE_T largestDedicated = 0;
    for (UINT index = 0;; ++index) {
        Microsoft::WRL::ComPtr<IDXGIAdapter1> candidate;
        hr = factory->EnumAdapterByGpuPreference(index,
            DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&candidate));
        if (hr == DXGI_ERROR_NOT_FOUND) break;
        if (FAILED(hr)) continue;

        DXGI_ADAPTER_DESC1 desc{};
        if (FAILED(candidate->GetDesc1(&desc)) ||
            (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) continue;

        // Prefer NVIDIA on the target machine; otherwise choose the
        // discrete adapter with the largest dedicated-memory report.
        const bool nvidia = desc.VendorId == 0x10DE;
        const bool selectedNvidia = selected && [&] {
            DXGI_ADAPTER_DESC1 current{};
            return SUCCEEDED(selected->GetDesc1(&current)) &&
                   current.VendorId == 0x10DE;
        }();
        if (!selected || (nvidia && !selectedNvidia) ||
            (nvidia == selectedNvidia && desc.DedicatedVideoMemory > largestDedicated)) {
            selected = candidate;
            largestDedicated = desc.DedicatedVideoMemory;
        }
    }
    if (!selected) throw std::runtime_error("No hardware DXGI adapter found.");

    DXGI_ADAPTER_DESC1 desc{};
    hr = selected->GetDesc1(&desc);
    if (FAILED(hr)) fail("IDXGIAdapter1::GetDesc1", hr);
    adapterName_ = desc.Description;
    vendorId_ = desc.VendorId;

    hr = selected.As(&adapter_);
    if (FAILED(hr)) fail("QueryInterface IDXGIAdapter3", hr);
    featureLevel_ = D3D_FEATURE_LEVEL_12_0;
    hr = D3D12CreateDevice(adapter_.Get(), featureLevel_,
                           IID_PPV_ARGS(&device_));
    if (FAILED(hr)) {
        featureLevel_ = D3D_FEATURE_LEVEL_11_0;
        hr = D3D12CreateDevice(adapter_.Get(), featureLevel_,
                               IID_PPV_ARGS(&device_));
        if (FAILED(hr)) fail("D3D12CreateDevice (11_0 fallback)", hr);
    }

    // Vice-Tay documents a Shader Model 6.6 and mesh-shader capable D3D12
    // path. Query the actual selected adapter/driver instead of assuming it.
    D3D12_FEATURE_DATA_SHADER_MODEL shader{};
    shader.HighestShaderModel = D3D_SHADER_MODEL_6_6;
    hr = device_->CheckFeatureSupport(
        D3D12_FEATURE_SHADER_MODEL, &shader, sizeof(shader));
    shaderModel_ = SUCCEEDED(hr) ? shader.HighestShaderModel : D3D_SHADER_MODEL_6_0;

    D3D12_FEATURE_DATA_D3D12_OPTIONS7 options7{};
    hr = device_->CheckFeatureSupport(
        D3D12_FEATURE_D3D12_OPTIONS7, &options7, sizeof(options7));
    meshShaderTier_ = SUCCEEDED(hr)
        ? options7.MeshShaderTier
        : D3D12_MESH_SHADER_TIER_NOT_SUPPORTED;

    DXGI_QUERY_VIDEO_MEMORY_INFO local{};
    DXGI_QUERY_VIDEO_MEMORY_INFO shared{};
    hr = adapter_->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &local);
    if (FAILED(hr)) fail("QueryVideoMemoryInfo(local)", hr);
    hr = adapter_->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &shared);
    if (FAILED(hr)) fail("QueryVideoMemoryInfo(non-local)", hr);

    memory_.dedicatedBytes = desc.DedicatedVideoMemory;
    memory_.localBudgetBytes = local.Budget;
    memory_.localUsageBytes = local.CurrentUsage;
    memory_.sharedBudgetBytes = shared.Budget;
    memory_.sharedUsageBytes = shared.CurrentUsage;
    plan_ = makeMemoryPlan(memory_);

    debugLayerEnabled_ = requestDebugLayer;
    gpuValidationEnabled_ = requestGpuValidation;
    if (debugLayerEnabled_) {
        Microsoft::WRL::ComPtr<ID3D12InfoQueue> infoQueue;
        if (SUCCEEDED(device_.As(&infoQueue)) && infoQueue) {
            (void)infoQueue->SetBreakOnSeverity(
                D3D12_MESSAGE_SEVERITY_CORRUPTION, TRUE);
            (void)infoQueue->SetBreakOnSeverity(
                D3D12_MESSAGE_SEVERITY_ERROR, TRUE);
        }
    }
}
}
