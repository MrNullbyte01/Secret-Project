#include "nullvi/gpu_context.hpp"
#include <windows.h>
#include <stdexcept>
#include <vector>
#include <algorithm>

namespace nullvi {
namespace {
[[noreturn]] void fail(const char* what, HRESULT hr) {
    throw std::runtime_error(std::string(what) + " failed (HRESULT " +
        std::to_string(static_cast<unsigned long>(hr)) + ")");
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
    Microsoft::WRL::ComPtr<IDXGIFactory6> factory;
    HRESULT hr = CreateDXGIFactory2(0, IID_PPV_ARGS(&factory));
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

        // Prefer NVIDIA on the user's target machine; otherwise choose the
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
}
}
