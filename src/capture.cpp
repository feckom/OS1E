#include "capture.h"
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
#include <algorithm>
#include <atomic>
#include <condition_variable>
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

std::atomic<int> cameras_open{ 0 };
std::atomic<bool> preview_reserved{ false };
std::mutex camera_mutex; // one user of the camera at a time

// The preview's latest frame.
struct Live {
    std::mutex mutex;
    std::condition_variable changed;
    std::wstring device; // empty: no preview is running
    std::vector<BYTE> pixels;
    int width = 0, height = 0;
    unsigned sequence = 0, count = 0; // count: frames since this preview opened
    bool closing = false;             // no more frames will come
} live;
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

bool OpenReader(IMFMediaSource* source, ComPtr<IMFSourceReader>& reader, UINT32& width, UINT32& height,
                int& stride) {
    ComPtr<IMFAttributes> attributes;
    ComPtr<IMFMediaType> wanted, actual;
    if (FAILED(MFCreateAttributes(&attributes, 1))) return false;
    attributes->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
    if (FAILED(MFCreateSourceReaderFromMediaSource(source, attributes.Get(), &reader)) ||
        FAILED(MFCreateMediaType(&wanted))) return false;
    wanted->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    wanted->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
    if (FAILED(reader->SetCurrentMediaType(kVideo, nullptr, wanted.Get())) ||
        FAILED(reader->GetCurrentMediaType(kVideo, &actual))) return false;
    UINT32 raw_stride = 0;
    if (FAILED(MFGetAttributeSize(actual.Get(), MF_MT_FRAME_SIZE, &width, &height)) || !width || !height) return false;
    stride = static_cast<int>(width) * 4;
    if (SUCCEEDED(actual->GetUINT32(MF_MT_DEFAULT_STRIDE, &raw_stride))) stride = static_cast<int>(raw_stride);
    return true;
}

bool CopyFrame(IMFSample* frame, UINT32 width, UINT32 height, int stride, std::vector<BYTE>& pixels) {
    ComPtr<IMFMediaBuffer> buffer;
    BYTE* data = nullptr;
    DWORD length = 0;
    if (!frame || FAILED(frame->ConvertToContiguousBuffer(&buffer)) || FAILED(buffer->Lock(&data, nullptr, &length))) {
        return false;
    }
    const size_t row = static_cast<size_t>(width) * 4, step = static_cast<size_t>(stride < 0 ? -stride : stride);
    pixels.resize(row * height);
    const bool ok = step >= row && length >= step * (height - 1) + row;
    for (UINT32 y = 0; ok && y < height; ++y) {
        const UINT32 from = stride < 0 ? height - 1 - y : y;
        memcpy(&pixels[y * row], data + from * step, row);
    }
    buffer->Unlock();
    return ok;
}

bool ReadFrame(IMFMediaSource* source, const std::wstring& bmp_path) {
    ComPtr<IMFSourceReader> reader;
    UINT32 width = 0, height = 0;
    int stride = 0;
    if (!OpenReader(source, reader, width, height, stride)) return false;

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
    std::vector<BYTE> pixels;
    return CopyFrame(frame.Get(), width, height, stride, pixels) && WriteBmp(bmp_path, pixels, width, height);
}

} // namespace

bool CameraBusy() { return cameras_open.load() > 0; }

std::vector<std::wstring> ListCameras() {
    MediaScope scope;
    std::vector<std::wstring> names;
    ForEachCamera([&](IMFActivate*, const std::wstring& name) { names.push_back(name); });
    return names;
}

bool CaptureCamera(const std::wstring& device, const std::wstring& bmp_path, std::string& error) {
    std::lock_guard<std::mutex> lock(camera_mutex);
    {
        std::unique_lock<std::mutex> frames(live.mutex);
        if (!live.device.empty() && (device.empty() || device == live.device)) {
            // A few frames in, so that auto-exposure has settled.
            live.changed.wait_for(frames, std::chrono::seconds(4), [] { return live.count >= 10 || live.closing; });
            if (live.count >= 10) {
                if (WriteBmp(bmp_path, live.pixels, live.width, live.height)) return true;
            }
            error = "The camera preview delivered no picture.";
            return false;
        }
    }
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
        explicit Session(IMFActivate* a) : activate(a) { ++cameras_open; }
        ~Session() {
            if (source) source->Shutdown();
            source.Reset();
            activate->ShutdownObject();
            --cameras_open;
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

CameraPreview::~CameraPreview() {
    Stop();
    if (thread_.joinable()) thread_.join();
}

void CameraPreview::Start(const std::wstring& device) {
    if (thread_.joinable() && !stop_.load() && device == device_) return;
    Stop();
    if (thread_.joinable()) thread_.join();
    device_ = device;
    stop_.store(false);
    failed_.store(false);
    thread_ = std::thread(&CameraPreview::Run, this, device);
}

void CameraPreview::Stop() { stop_.store(true); }

void CameraPreview::Reserve(bool on) { preview_reserved.store(on); }
bool CameraPreview::Reserved() { return preview_reserved.load(); }

unsigned CameraPreview::Frames() const {
    std::lock_guard<std::mutex> frames(live.mutex);
    return live.device.empty() ? 0 : live.count;
}

bool CameraPreview::Latest(std::vector<unsigned char>& pixels, int& width, int& height, unsigned& seen) const {
    std::lock_guard<std::mutex> frames(live.mutex);
    if (live.device.empty() || !live.count || live.sequence == seen) return false;
    pixels = live.pixels;
    width = live.width;
    height = live.height;
    seen = live.sequence;
    return true;
}

void CameraPreview::Run(std::wstring device) {
    MediaScope scope;
    ComPtr<IMFActivate> chosen;
    ComPtr<IMFMediaSource> source;
    ComPtr<IMFSourceReader> reader;
    UINT32 width = 0, height = 0;
    int stride = 0;
    bool open = false;
    while (!stop_.load()) { // another preview may still be closing
        {
            std::lock_guard<std::mutex> frames(live.mutex);
            if (live.device.empty()) break;
        }
        Sleep(10);
    }
    {
        std::lock_guard<std::mutex> lock(camera_mutex); // not while a single capture holds it
        ForEachCamera([&](IMFActivate* activate, const std::wstring& name) {
            if (!chosen && name == device) chosen = activate;
        });
        open = !stop_.load() && chosen && SUCCEEDED(chosen->ActivateObject(IID_PPV_ARGS(&source))) &&
               OpenReader(source.Get(), reader, width, height, stride);
        if (open) {
            std::lock_guard<std::mutex> frames(live.mutex);
            live.device = device;
            live.count = 0;
            live.closing = false;
        }
        if (open) ++cameras_open;
    }
    const bool published = open; // live.device is this preview's to clear
    std::vector<BYTE> pixels;
    try {
        while (open && !stop_.load()) {
            DWORD flags = 0;
            ComPtr<IMFSample> sample;
            if (FAILED(reader->ReadSample(kVideo, 0, nullptr, &flags, nullptr, &sample)) ||
                (flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_ENDOFSTREAM))) {
                open = false;
            } else if (sample && CopyFrame(sample.Get(), width, height, stride, pixels)) {
                std::lock_guard<std::mutex> frames(live.mutex);
                live.pixels.swap(pixels);
                live.width = static_cast<int>(width);
                live.height = static_cast<int>(height);
                ++live.sequence;
                ++live.count;
                live.changed.notify_all();
            }
        }
    } catch (const std::exception&) {
        open = false; // out of memory on a huge frame
    }
    if (!open && !stop_.load()) failed_.store(true);
    // Wake a waiting capture first: it holds camera_mutex.
    if (published) {
        std::lock_guard<std::mutex> frames(live.mutex);
        live.closing = true;
        live.changed.notify_all();
    }
    std::lock_guard<std::mutex> lock(camera_mutex);
    if (published) {
        std::lock_guard<std::mutex> frames(live.mutex);
        live.device.clear();
        live.pixels.clear();
        live.count = 0;
    }
    reader.Reset();
    if (source) source->Shutdown();
    if (chosen) chosen->ShutdownObject();
    if (published) --cameras_open;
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
