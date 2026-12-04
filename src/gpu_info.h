#pragma once

#include <string>
#include <cstdint>

namespace os1e {

struct GpuTelemetry {
    std::wstring adapter_name = L"Unknown GPU";
    uint32_t vendor_id = 0;
    uint64_t total_vram_mb = 0;
    uint64_t free_vram_mb = 0;
    bool is_nvidia = false;
    bool meets_min_vram = false;
    std::wstring status_message;
};

GpuTelemetry QueryGpuTelemetry(uint64_t min_vram_mb = 8192);

} // namespace os1e
