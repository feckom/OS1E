#pragma once

// Plays a short 22050 Hz mono 16-bit WAV (as built in ambient.h) on a chosen output device.

#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

namespace os1e {

class CuePlayer {
public:
    ~CuePlayer() { Stop(); }

    // `device` is an endpoint ID, or "default". A cue still sounding is cut off.
    void Play(std::vector<uint8_t> wav, const std::wstring& device) {
        Stop();
        cancel_.store(false);
        thread_ = std::thread([this, wav = std::move(wav), device] { played_.store(Render(wav, device)); });
    }
    // Waits for the cue to end; true if all of it was handed to the device.
    bool Wait() {
        if (thread_.joinable()) thread_.join();
        return played_.load();
    }

private:
    void Stop() {
        cancel_.store(true);
        if (thread_.joinable()) thread_.join();
    }

    bool Render(const std::vector<uint8_t>& wav, const std::wstring& id) {
        if (wav.size() <= 44) return false;
        const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        bool done = false;
        {
            using Microsoft::WRL::ComPtr;
            ComPtr<IMMDeviceEnumerator> devices;
            ComPtr<IMMDevice> device;
            ComPtr<IAudioClient> client;
            ComPtr<IAudioRenderClient> render;
            WAVEFORMATEX format{ WAVE_FORMAT_PCM, 1, 22050, 44100, 2, 16, 0 };
            if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&devices))) &&
                ((id != L"default" && !id.empty() && SUCCEEDED(devices->GetDevice(id.c_str(), &device))) ||
                    SUCCEEDED(devices->GetDefaultAudioEndpoint(eRender, eConsole, &device))) &&
                SUCCEEDED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client)) &&
                SUCCEEDED(client->Initialize(AUDCLNT_SHAREMODE_SHARED,
                    AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY, 1000000, 0, &format,
                    nullptr)) &&
                SUCCEEDED(client->GetService(IID_PPV_ARGS(&render))) && SUCCEEDED(client->Start())) {
                UINT32 size = 0, padding = 0;
                if (FAILED(client->GetBufferSize(&size))) size = 0;
                const size_t total = (wav.size() - 44) / 2;
                size_t sent = 0;
                const ULONGLONG deadline = GetTickCount64() + 3000; // a stalled device must not hang exit
                while (size && !cancel_.load() && GetTickCount64() < deadline && SUCCEEDED(client->GetCurrentPadding(&padding))) {
                    if (sent == total && padding == 0) {
                        done = true;
                        break;
                    }
                    const UINT32 frames = static_cast<UINT32>((std::min<size_t>)(size - padding, total - sent));
                    BYTE* data = nullptr;
                    if (frames && SUCCEEDED(render->GetBuffer(frames, &data))) {
                        std::memcpy(data, wav.data() + 44 + sent * 2, frames * 2);
                        render->ReleaseBuffer(frames, 0);
                        sent += frames;
                    }
                    Sleep(5);
                }
                client->Stop();
            }
        }
        if (SUCCEEDED(com)) CoUninitialize();
        return done;
    }

    std::thread thread_;
    std::atomic<bool> cancel_{ false }, played_{ false };
};

} // namespace os1e
