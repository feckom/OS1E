#include "gpu_info.h"
#include <dxgi1_4.h>
#include <wrl/client.h>

#pragma comment(lib, "dxgi.lib")

namespace os1e {

GpuTelemetry QueryGpuTelemetry(uint64_t min_vram_mb) {
    GpuTelemetry info;
    Microsoft::WRL::ComPtr<IDXGIFactory4> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
        info.status_message = L"Failed to create DXGI factory.";
        return info;
    }

    Microsoft::WRL::ComPtr<IDXGIAdapter1> best_adapter;
    DXGI_ADAPTER_DESC1 best_desc{};
    uint64_t best_vram = 0;

    for (UINT i = 0;; ++i) {
        Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
        if (FAILED(factory->EnumAdapters1(i, &adapter))) { // DXGI_ERROR_NOT_FOUND ends the list
            break;
        }
        DXGI_ADAPTER_DESC1 desc{};
        if (FAILED(adapter->GetDesc1(&desc))) continue;
        if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;

        uint64_t vram_mb = static_cast<uint64_t>(desc.DedicatedVideoMemory) / (1024ULL * 1024ULL);
        // Prefer NVIDIA discrete GPU, otherwise highest dedicated VRAM
        bool is_nv = (desc.VendorId == 0x10DE);
        if (!best_adapter || (is_nv && best_desc.VendorId != 0x10DE) ||
            (is_nv == (best_desc.VendorId == 0x10DE) && vram_mb > best_vram)) {
            best_adapter = adapter;
            best_desc = desc;
            best_vram = vram_mb;
        }
    }

    if (!best_adapter) {
        info.status_message = L"No hardware GPU adapter found.";
        return info;
    }

    info.adapter_name = best_desc.Description;
    info.vendor_id = best_desc.VendorId;
    info.total_vram_mb = best_vram;
    info.is_nvidia = (best_desc.VendorId == 0x10DE);
    info.meets_min_vram = info.is_nvidia && (info.total_vram_mb >= min_vram_mb);

    info.free_vram_mb = info.total_vram_mb; // unless the driver can say better
    Microsoft::WRL::ComPtr<IDXGIAdapter3> adapter3;
    if (SUCCEEDED(best_adapter.As(&adapter3))) {
        DXGI_QUERY_VIDEO_MEMORY_INFO mem_info{};
        if (SUCCEEDED(adapter3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &mem_info))) {
            uint64_t budget_mb = mem_info.Budget / (1024ULL * 1024ULL);
            uint64_t usage_mb = mem_info.CurrentUsage / (1024ULL * 1024ULL);
            info.free_vram_mb = (budget_mb > usage_mb) ? (budget_mb - usage_mb) : 0;
        }
    }

    if (!info.is_nvidia) {
        info.status_message = L"WARNING: Non-NVIDIA GPU detected. CUDA acceleration requires NVIDIA >= 8 GB VRAM.";
    } else if (!info.meets_min_vram) {
        info.status_message = L"WARNING: NVIDIA GPU has < 8 GB VRAM (" + std::to_wstring(info.total_vram_mb) + L" MB).";
    } else {
        info.status_message = L"OK: NVIDIA CUDA-capable GPU (" + std::to_wstring(info.total_vram_mb) + L" MB VRAM).";
    }

    return info;
}

} // namespace os1e
