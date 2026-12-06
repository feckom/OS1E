#include "gpu_info.h"
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <cwchar>
#include <vector>

#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "pdh.lib")

namespace os1e {

namespace {

// Dedicated memory in use on the adapter by all processes. DXGI only reports the caller's own,
// which leaves out the model servers. False when Windows offers no GPU counters.
bool AdapterUsage(const LUID& luid, uint64_t& bytes) {
    PDH_HQUERY query = nullptr;
    PDH_HCOUNTER counter = nullptr;
    if (PdhOpenQueryW(nullptr, 0, &query) != ERROR_SUCCESS) return false;
    bool found = false;
    DWORD size = 0, count = 0;
    wchar_t wanted[64]{};
    swprintf_s(wanted, L"luid_0x%08X_0x%08X", static_cast<unsigned>(luid.HighPart), static_cast<unsigned>(luid.LowPart));
    if (PdhAddEnglishCounterW(query, L"\\GPU Adapter Memory(*)\\Dedicated Usage", 0, &counter) == ERROR_SUCCESS &&
        PdhCollectQueryData(query) == ERROR_SUCCESS &&
        PdhGetFormattedCounterArrayW(counter, PDH_FMT_LARGE, &size, &count, nullptr) == static_cast<PDH_STATUS>(PDH_MORE_DATA)) {
        std::vector<BYTE> buffer(size);
        auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buffer.data());
        if (PdhGetFormattedCounterArrayW(counter, PDH_FMT_LARGE, &size, &count, items) == ERROR_SUCCESS) {
            bytes = 0;
            for (DWORD i = 0; i < count; ++i) {
                if (_wcsnicmp(items[i].szName, wanted, wcslen(wanted)) != 0) continue;
                const auto& value = items[i].FmtValue;
                if ((value.CStatus != PDH_CSTATUS_VALID_DATA && value.CStatus != PDH_CSTATUS_NEW_DATA) || value.largeValue < 0) continue;
                bytes += static_cast<uint64_t>(items[i].FmtValue.largeValue);
                found = true;
            }
        }
    }
    PdhCloseQuery(query);
    return found;
}

} // namespace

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
    info.meets_min_vram = info.is_nvidia && (info.total_vram_mb + 512 >= min_vram_mb); // cards report a little under their nominal size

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

    uint64_t in_use = 0;
    if (AdapterUsage(best_desc.AdapterLuid, in_use)) {
        const uint64_t used_mb = in_use / (1024ULL * 1024ULL);
        info.free_vram_mb = info.total_vram_mb > used_mb ? info.total_vram_mb - used_mb : 0;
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
