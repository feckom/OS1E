#include "model_usage.h"
#include "server_process.h"
#include <windows.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <psapi.h>
#include <cwchar>
#include <map>
#include <string>
#include <vector>

#pragma comment(lib, "pdh.lib")

namespace os1e {

namespace {

// Dedicated GPU memory by process id, from the counters Task Manager also shows.
bool GpuMemory(std::map<DWORD, unsigned long long>& by_pid) {
    PDH_HQUERY query = nullptr;
    PDH_HCOUNTER counter = nullptr;
    if (PdhOpenQueryW(nullptr, 0, &query) != ERROR_SUCCESS) return false;
    bool ok = false;
    DWORD size = 0, count = 0;
    if (PdhAddEnglishCounterW(query, L"\\GPU Process Memory(*)\\Dedicated Usage", 0, &counter) == ERROR_SUCCESS &&
        PdhCollectQueryData(query) == ERROR_SUCCESS &&
        PdhGetFormattedCounterArrayW(counter, PDH_FMT_LARGE, &size, &count, nullptr) == PDH_MORE_DATA) {
        std::vector<unsigned char> buffer(size);
        auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buffer.data());
        if (PdhGetFormattedCounterArrayW(counter, PDH_FMT_LARGE, &size, &count, items) == ERROR_SUCCESS) {
            ok = true;
            for (DWORD i = 0; i < count; ++i) { // "pid_1234_luid_..._phys_0", one per adapter
                if (wcsncmp(items[i].szName, L"pid_", 4) != 0) continue;
                const auto& value = items[i].FmtValue;
                if ((value.CStatus != PDH_CSTATUS_VALID_DATA && value.CStatus != PDH_CSTATUS_NEW_DATA) || value.largeValue < 0) continue;
                by_pid[wcstoul(items[i].szName + 4, nullptr, 10)] += items[i].FmtValue.largeValue;
            }
        }
    }
    PdhCloseQuery(query);
    return ok;
}

} // namespace

ModelUsage SampleModelUsage() {
    ModelUsage usage;
    std::map<DWORD, unsigned long long> gpu;
    usage.vram_known = GpuMemory(gpu);
    auto add = [&](ModelHost host, DWORD pid) {
        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!process) return;
        DWORD code = 0;
        PROCESS_MEMORY_COUNTERS memory{ sizeof(memory) };
        if (GetExitCodeProcess(process, &code) && code == STILL_ACTIVE &&
            GetProcessMemoryInfo(process, &memory, sizeof(memory))) {
            HostUsage& to = usage.host[host];
            to.loaded = true;
            to.ram += memory.WorkingSetSize;
            to.vram += gpu[pid];
        }
        CloseHandle(process);
    };
    for (const auto& child : ServerProcess::Children()) {
        const std::wstring& command = child.second;
        if (command.find(L"whisper-server") != std::wstring::npos) add(kWhisperHost, child.first);
        else if (command.find(L"models\\visual") != std::wstring::npos) add(kVisionHost, child.first);
        else if (command.find(L"models\\llm") != std::wstring::npos) add(kQwenHost, child.first);
    }
    add(kAppHost, GetCurrentProcessId());
    return usage;
}

} // namespace os1e
