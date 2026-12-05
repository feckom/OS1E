#include "diagnostics.h"
#include "capture.h"
#include "db.h"
#include "gpu_info.h"
#include "log.h"
#include "version.h"
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>
#include <dxgi.h>
#include <wrl/client.h>
#include <intrin.h>
#include <string>
#include <vector>

#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "dxgi.lib")

using Microsoft::WRL::ComPtr;

namespace os1e {

namespace {

std::string Utf8(const std::wstring& w) {
    std::string s(WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr), 0);
    if (!s.empty()) {
        WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), &s[0], static_cast<int>(s.size()),
            nullptr, nullptr);
    }
    return s;
}

void Machine() {
    RTL_OSVERSIONINFOW os{ sizeof(os) };
    using Version = LONG(WINAPI*)(PRTL_OSVERSIONINFOW);
    const auto version = reinterpret_cast<Version>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion"));
    if (version && !version(&os)) {
        Trace("SYS", "Windows " + std::to_string(os.dwMajorVersion) + "." + std::to_string(os.dwMinorVersion) +
            " build " + std::to_string(os.dwBuildNumber));
    }
    int regs[4]{};
    char brand[49]{};
    for (int i = 0; i < 3; ++i) {
        __cpuid(regs, 0x80000002 + i);
        memcpy(brand + 16 * i, regs, 16);
    }
    DWORD size = 0;
    GetLogicalProcessorInformation(nullptr, &size);
    std::vector<SYSTEM_LOGICAL_PROCESSOR_INFORMATION> info(size / sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION));
    int cores = 0;
    if (!info.empty() && GetLogicalProcessorInformation(info.data(), &size)) {
        for (const auto& i : info) cores += i.Relationship == RelationProcessorCore;
    }
    DWORD mhz = 0, bytes = sizeof(mhz);
    RegGetValueW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"~MHz", RRF_RT_REG_DWORD,
        nullptr, &mhz, &bytes);
    Trace("SYS", std::string("CPU ") + brand + ", cores " + std::to_string(cores) + ", threads " +
        std::to_string(GetActiveProcessorCount(ALL_PROCESSOR_GROUPS)) + ", base MHz " + std::to_string(mhz));
    MEMORYSTATUSEX memory{ sizeof(memory) };
    GlobalMemoryStatusEx(&memory);
    Trace("SYS", "RAM total " + std::to_string(memory.ullTotalPhys >> 20) + " MB, free " +
        std::to_string(memory.ullAvailPhys >> 20) + " MB");
    const GpuTelemetry gpu = QueryGpuTelemetry();
    std::string driver = "unknown";
    ComPtr<IDXGIFactory1> factory;
    ComPtr<IDXGIAdapter1> adapter;
    if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
        for (UINT i = 0; factory->EnumAdapters1(i, adapter.ReleaseAndGetAddressOf()) == S_OK; ++i) {
            DXGI_ADAPTER_DESC1 desc{};
            LARGE_INTEGER v{};
            if (FAILED(adapter->GetDesc1(&desc)) || gpu.adapter_name != desc.Description ||
                FAILED(adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &v))) continue;
            driver = std::to_string(HIWORD(v.HighPart)) + "." + std::to_string(LOWORD(v.HighPart)) + "." +
                std::to_string(HIWORD(v.LowPart)) + "." + std::to_string(LOWORD(v.LowPart));
            break;
        }
    }
    Trace("SYS", "GPU " + Utf8(gpu.adapter_name) + ", driver " + driver + ", VRAM total " +
        std::to_string(gpu.total_vram_mb) + " MB, free " + std::to_string(gpu.free_vram_mb) + " MB, CUDA capable " +
        (gpu.is_nvidia ? "yes" : "no"));
}

void AudioDevices(EDataFlow flow, const std::string& selected) {
    const std::string kind = flow == eCapture ? "capture" : "render";
    ComPtr<IMMDeviceEnumerator> enumerator;
    ComPtr<IMMDeviceCollection> devices;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator))) ||
        FAILED(enumerator->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &devices))) {
        Trace("AUDIO", kind + " devices could not be listed");
        return;
    }
    auto id_of = [](IMMDevice* device) {
        LPWSTR id = nullptr;
        if (!device || FAILED(device->GetId(&id))) return std::string();
        const std::string out = Utf8(id);
        CoTaskMemFree(id);
        return out;
    };
    ComPtr<IMMDevice> standard;
    enumerator->GetDefaultAudioEndpoint(flow, eConsole, &standard);
    const std::string default_id = id_of(standard.Get());
    UINT count = 0;
    devices->GetCount(&count);
    bool found = false;
    for (UINT i = 0; i < count; ++i) {
        ComPtr<IMMDevice> device;
        if (FAILED(devices->Item(i, &device))) continue;
        const std::string id = id_of(device.Get());
        found = found || id == selected;
        std::string name = "?", format = "unavailable";
        ComPtr<IPropertyStore> properties;
        PROPVARIANT value;
        PropVariantInit(&value);
        if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &properties)) &&
            SUCCEEDED(properties->GetValue(PKEY_Device_FriendlyName, &value)) && value.vt == VT_LPWSTR) {
            name = Utf8(value.pwszVal);
        }
        PropVariantClear(&value);
        ComPtr<IAudioClient> client;
        WAVEFORMATEX* mix = nullptr;
        if (SUCCEEDED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client)) &&
            SUCCEEDED(client->GetMixFormat(&mix))) {
            format = std::to_string(mix->nSamplesPerSec) + " Hz, " + std::to_string(mix->nChannels) + " ch, " +
                std::to_string(mix->wBitsPerSample) + " bit";
            CoTaskMemFree(mix);
        }
        Trace("AUDIO", kind + " device \"" + name + "\" id " + id + ", mix " + format + ", opened shared mode" +
            (id == default_id ? ", default" : "") + (id == selected ? ", selected" : ""));
    }
    const bool fallback = selected != "default" && selected != "none" && !found;
    Trace("AUDIO", kind + " selection \"" + selected + "\"" + (fallback ? " is missing, falling back to default " : ", default ") +
        default_id);
}

} // namespace

void LogStartupSnapshot(Database& db) {
    if (!Tracing()) return;
    wchar_t folder[MAX_PATH]{};
    GetCurrentDirectoryW(MAX_PATH, folder);
    Trace("SYS", "OS1E " + Utf8(OS1E_VERSION) + " commit " + OS1E_COMMIT + ", built " __DATE__ " " __TIME__);
    Trace("SYS", "command line: " + Utf8(GetCommandLineW()));
    Trace("SYS", "working directory: " + Utf8(folder));
    Machine();
    for (const auto& row : db.Query("SELECT setting_key, setting_value FROM settings ORDER BY setting_key;")) {
        Trace("CONFIG", row[0] + "=" + TraceFile::Redact(row[0] + "=" + row[1]).substr(row[0].size() + 1));
    }
    const int aec = db.GetSettingInt("audio.aec_enabled", 1);
    Trace("AUDIO", "echo_cancellation=" + std::to_string(aec) + " barge_in=" + std::to_string(aec && db.GetSettingInt("audio.barge_in", 1)) +
        " vad_threshold=" + db.GetSetting("vad.threshold", "0.5") + " pause_before_reply_ms=" +
        db.GetSetting("vad.trailing_silence_ms", "600") + " mic_gain=" + db.GetSetting("audio.input_gain", "1.0") +
        " output_volume=" + db.GetSetting("audio.output_volume", "0.85") + " audio_cues=" +
        db.GetSetting("audio.cues", "0"));
    AudioDevices(eCapture, db.GetSetting("audio.input_device_id", "default"));
    AudioDevices(eRender, db.GetSetting("audio.output_device_id", "default"));
    const std::vector<std::wstring> cameras = ListCameras();
    Trace("VISION", "cameras found: " + std::to_string(cameras.size()));
    for (const std::wstring& camera : cameras) Trace("VISION", "camera \"" + Utf8(camera) + "\"");
    for (const char* pattern : { "llm", "whisper", "vad", "tts", "visual" }) {
        WIN32_FIND_DATAA found{};
        const std::string dir = std::string("models\\") + pattern + "\\";
        HANDLE search = FindFirstFileA((dir + "*").c_str(), &found);
        if (search == INVALID_HANDLE_VALUE) {
            Trace("SYS", dir + " is missing");
            continue;
        }
        do {
            if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
                const unsigned long long size = (static_cast<unsigned long long>(found.nFileSizeHigh) << 32) | found.nFileSizeLow;
                Trace("SYS", "model file " + dir + found.cFileName + ", " + std::to_string(size) + " bytes");
            }
        } while (FindNextFileA(search, &found));
        FindClose(search);
    }
}

} // namespace os1e
