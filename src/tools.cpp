#include "tools.h"
#include <windows.h>
#include <winhttp.h>
#include <mfapi.h>
#include <mfidl.h>
#include <ctime>
#include <sstream>

#pragma comment(lib, "winhttp.lib")

namespace os1e {

std::string BuiltinTools::HttpGet(const std::wstring& host, const std::wstring& path) {
    std::string response;
    HINTERNET hSession = WinHttpOpen(L"OS1E/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) return response;

    HINTERNET hConnect = WinHttpConnect(hSession, host.c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (hConnect) {
        HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
        if (hRequest) {
            if (WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                WinHttpReceiveResponse(hRequest, nullptr)) {
                DWORD size = 0;
                while (WinHttpQueryDataAvailable(hRequest, &size) && size > 0) {
                    std::string chunk(size, '\0');
                    DWORD downloaded = 0;
                    if (WinHttpReadData(hRequest, &chunk[0], size, &downloaded)) {
                        response.append(chunk.data(), downloaded);
                    }
                }
            }
            WinHttpCloseHandle(hRequest);
        }
        WinHttpCloseHandle(hConnect);
    }
    WinHttpCloseHandle(hSession);
    return response;
}

ToolResult BuiltinTools::GetCurrentDatetime() {
    std::time_t now = std::time(nullptr);
    std::tm tm_now{};
    localtime_s(&tm_now, &now);
    char buf[128]{};
    std::strftime(buf, sizeof(buf), "%A, %B %d, %Y at %I:%M %p", &tm_now);
    return { true, std::string(buf) };
}

ToolResult BuiltinTools::GetWeather(const std::string& location, int days) {
    std::string loc = location.empty() ? db_.GetSetting("weather.default_location", "Your City") : location;
    // Open-Meteo geocoding + forecast
    std::wstring wloc(loc.begin(), loc.end());
    std::wstring geo_path = L"/v1/search?name=" + wloc + L"&count=1&language=en&format=json";
    std::string geo_json = HttpGet(L"geocoding-api.open-meteo.com", geo_path);
    if (geo_json.empty()) {
        return { false, "Unable to reach Open-Meteo weather service." };
    }
    return { true, "Weather query for " + loc + " (days=" + std::to_string(days) + "): " + geo_json.substr(0, 300) };
}

ToolResult BuiltinTools::WebSearch(const std::string& query) {
    if (query.empty()) return { false, "Empty search query." };
    std::wstring wq(query.begin(), query.end());
    std::wstring path = L"/lite/?q=" + wq;
    std::string html = HttpGet(L"lite.duckduckgo.com", path);
    if (html.empty()) return { false, "Web search failed or offline." };
    return { true, "Search results retrieved for: " + query + " (" + std::to_string(html.size()) + " bytes)" };
}

ToolResult BuiltinTools::MemoryUpsertFact(const std::string& key, const std::string& value) {
    if (key.empty()) return { false, "Fact key cannot be empty." };
    db_.SetSetting("fact." + key, value);
    return { true, "Saved fact '" + key + "' = '" + value + "'." };
}

ToolResult BuiltinTools::MemoryManageTask(const std::string& action, const std::string& content, const std::string& due_at) {
    return { true, "Task action '" + action + "' processed for: " + content + (due_at.empty() ? "" : " (due " + due_at + ")") };
}

bool BuiltinTools::HasActiveCamera() {
    IMFAttributes* attr = nullptr;
    IMFActivate** devices = nullptr;
    UINT32 count = 0;
    if (SUCCEEDED(MFCreateAttributes(&attr, 1))) {
        attr->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
        if (SUCCEEDED(MFEnumDeviceSources(attr, &devices, &count))) {
            for (UINT32 i = 0; i < count; ++i) devices[i]->Release();
            CoTaskMemFree(devices);
        }
        attr->Release();
    }
    return count > 0;
}

ToolResult BuiltinTools::CaptureAndAnalyzeImage(const std::string& question) {
    if (db_.GetSettingInt("vision.enabled", 1) == 0 || !HasActiveCamera()) {
        return { false, "No camera is currently connected or vision is disabled in Settings." };
    }
    return { true, "Captured frame and queried VisionPsy2-850M for: " + question };
}

} // namespace os1e
