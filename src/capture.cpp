#include "capture.h"
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <fstream>
#include <mutex>

#pragma comment(lib, "mf.lib")
#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "ole32.lib")

using Microsoft::WRL::ComPtr;

namespace os1e {

namespace {

std::atomic<bool> camera_busy{ false };
std::mutex camera_mutex; // one user of the camera at a time
constexpr DWORD kVideo = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);

struct MediaScope {
    bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
    bool mf = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE));
    ~MediaScope() {
        if (mf) MFShutdown();
        if (com) CoUninitialize();
    }
};

// Calls visit(activate, name) for every video capture device.
template <class F> void ForEachCamera(F visit) {
    ComPtr<IMFAttributes> attributes;
    if (FAILED(MFCreateAttributes(&attributes, 1))) return;
    attributes->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    IMFActivate** devices = nullptr;
    UINT32 count = 0;
    if (FAILED(MFEnumDeviceSources(attributes.Get(), &devices, &count))) return;
    for (UINT32 i = 0; i < count; ++i) {
        WCHAR* name = nullptr;
        UINT32 length = 0;
        if (SUCCEEDED(devices[i]->GetAllocatedString(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, &name, &length))) {
            visit(devices[i], std::wstring(name));
            CoTaskMemFree(name);
        }
        devices[i]->Release();
    }
    CoTaskMemFree(devices);
}

// pixels: BGRA, top row first.
bool WriteBmp(const std::wstring& path, const std::vector<BYTE>& pixels, int width, int height) {
    BITMAPFILEHEADER file{};
    BITMAPINFOHEADER info{};
    file.bfType = 0x4D42;
    file.bfOffBits = sizeof(file) + sizeof(info);
    file.bfSize = file.bfOffBits + static_cast<DWORD>(pixels.size());
    info.biSize = sizeof(info);
    info.biWidth = width;
    info.biHeight = -height;
    info.biPlanes = 1;
    info.biBitCount = 32;
    std::ofstream out(path.c_str(), std::ios::binary);
    out.write(reinterpret_cast<const char*>(&file), sizeof(file));
    out.write(reinterpret_cast<const char*>(&info), sizeof(info));
    out.write(reinterpret_cast<const char*>(pixels.data()), pixels.size());
    return out.good();
}

bool ReadFrame(IMFMediaSource* source, const std::wstring& bmp_path) {
    ComPtr<IMFAttributes> attributes;
    ComPtr<IMFSourceReader> reader;
    ComPtr<IMFMediaType> wanted, actual;
    if (FAILED(MFCreateAttributes(&attributes, 1))) return false;
    attributes->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
    if (FAILED(MFCreateSourceReaderFromMediaSource(source, attributes.Get(), &reader)) ||
        FAILED(MFCreateMediaType(&wanted))) return false;
    wanted->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    wanted->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
    if (FAILED(reader->SetCurrentMediaType(kVideo, nullptr, wanted.Get())) ||
        FAILED(reader->GetCurrentMediaType(kVideo, &actual))) return false;
    UINT32 width = 0, height = 0, raw_stride = 0;
    if (FAILED(MFGetAttributeSize(actual.Get(), MF_MT_FRAME_SIZE, &width, &height)) || !width || !height) return false;
    int stride = static_cast<int>(width) * 4;
    if (SUCCEEDED(actual->GetUINT32(MF_MT_DEFAULT_STRIDE, &raw_stride))) stride = static_cast<int>(raw_stride);

    // Keep reading for ~400 ms after the first frame so auto-exposure can settle.
    ComPtr<IMFSample> frame;
    const ULONGLONG start = GetTickCount64();
    ULONGLONG first = 0;
    while (GetTickCount64() - start < 6000 && (!first || GetTickCount64() - first < 400)) {
        DWORD flags = 0;
        ComPtr<IMFSample> sample;
        if (FAILED(reader->ReadSample(kVideo, 0, nullptr, &flags, nullptr, &sample)) ||
            (flags & MF_SOURCE_READERF_ERROR)) break;
        if (!sample) continue;
        frame = sample;
        if (!first) first = GetTickCount64();
    }
    ComPtr<IMFMediaBuffer> buffer;
    BYTE* data = nullptr;
    DWORD length = 0;
    if (!frame || FAILED(frame->ConvertToContiguousBuffer(&buffer)) || FAILED(buffer->Lock(&data, nullptr, &length))) {
        return false;
    }
    const size_t row = static_cast<size_t>(width) * 4, step = static_cast<size_t>(stride < 0 ? -stride : stride);
    std::vector<BYTE> pixels(row * height);
    bool ok = step >= row && length >= step * (height - 1) + row;
    for (UINT32 y = 0; ok && y < height; ++y) {
        const UINT32 from = stride < 0 ? height - 1 - y : y;
        memcpy(&pixels[y * row], data + from * step, row);
    }
    buffer->Unlock();
    return ok && WriteBmp(bmp_path, pixels, width, height);
}

} // namespace

bool CameraBusy() { return camera_busy.load(); }

std::vector<std::wstring> ListCameras() {
    MediaScope scope;
    std::vector<std::wstring> names;
    ForEachCamera([&](IMFActivate*, const std::wstring& name) { names.push_back(name); });
    return names;
}

bool CaptureCamera(const std::wstring& device, const std::wstring& bmp_path, std::string& error) {
    std::lock_guard<std::mutex> lock(camera_mutex);
    MediaScope scope;
    ComPtr<IMFActivate> chosen;
    ForEachCamera([&](IMFActivate* activate, const std::wstring& name) {
        if (!chosen && (device.empty() || name == device)) chosen = activate;
    });
    if (!chosen) {
        error = "No camera is available.";
        return false;
    }
    // Releases the device on every path, which also turns its light off.
    struct Session {
        IMFActivate* activate;
        ComPtr<IMFMediaSource> source;
        explicit Session(IMFActivate* a) : activate(a) { camera_busy.store(true); }
        ~Session() {
            if (source) source->Shutdown();
            source.Reset();
            activate->ShutdownObject();
            camera_busy.store(false);
        }
    } session(chosen.Get());
    bool ok = false;
    try {
        ok = SUCCEEDED(chosen->ActivateObject(IID_PPV_ARGS(&session.source))) &&
             ReadFrame(session.source.Get(), bmp_path);
    } catch (const std::exception&) {
        ok = false; // out of memory on a huge frame
    }
    if (!ok) error = "The camera could not be read. It may be in use or blocked in Windows privacy settings.";
    return ok;
}

bool CaptureScreen(const std::wstring& bmp_path, std::string& error) {
    const int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    const int w = (std::min)(sw, 1280), h = sw ? MulDiv(sh, w, sw) : 0;
    HDC screen = GetDC(nullptr), memory = screen ? CreateCompatibleDC(screen) : nullptr;
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = w;
    info.bmiHeader.biHeight = -h;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HBITMAP bitmap = memory && h ? CreateDIBSection(memory, &info, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
    bool ok = false;
    if (bitmap) {
        HGDIOBJ old = SelectObject(memory, bitmap);
        SetStretchBltMode(memory, HALFTONE);
        if (StretchBlt(memory, 0, 0, w, h, screen, 0, 0, sw, sh, SRCCOPY | CAPTUREBLT)) {
            GdiFlush();
            const BYTE* p = static_cast<const BYTE*>(bits);
            ok = WriteBmp(bmp_path, std::vector<BYTE>(p, p + static_cast<size_t>(w) * h * 4), w, h);
        }
        SelectObject(memory, old);
        DeleteObject(bitmap);
    }
    if (memory) DeleteDC(memory);
    if (screen) ReleaseDC(nullptr, screen);
    if (!ok) error = "The screen could not be captured.";
    return ok;
}

} // namespace os1e
