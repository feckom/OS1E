#include "log.h"
#include "audio_wasapi.h"
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>
#include <wrl/client.h>
#include <cmath>
#include <algorithm>

#pragma comment(lib, "ole32.lib")

namespace os1e {

static std::vector<AudioDeviceInfo> EnumerateDevicesByFlow(EDataFlow flow) {
    std::vector<AudioDeviceInfo> list;
    Microsoft::WRL::ComPtr<IMMDeviceEnumerator> enumerator;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator)))) {
        return list;
    }

    std::wstring default_id;
    Microsoft::WRL::ComPtr<IMMDevice> def_dev;
    if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(flow, eConsole, &def_dev))) {
        LPWSTR id_str = nullptr;
        if (SUCCEEDED(def_dev->GetId(&id_str))) {
            default_id = id_str;
            CoTaskMemFree(id_str);
        }
    }

    Microsoft::WRL::ComPtr<IMMDeviceCollection> collection;
    if (FAILED(enumerator->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &collection))) {
        return list;
    }

    UINT count = 0;
    collection->GetCount(&count);
    for (UINT i = 0; i < count; ++i) {
        Microsoft::WRL::ComPtr<IMMDevice> dev;
        if (FAILED(collection->Item(i, &dev))) continue;

        AudioDeviceInfo info;
        LPWSTR id_str = nullptr;
        if (SUCCEEDED(dev->GetId(&id_str))) {
            info.id = id_str;
            CoTaskMemFree(id_str);
        }
        info.is_default = (info.id == default_id);

        Microsoft::WRL::ComPtr<IPropertyStore> props;
        if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &props))) {
            PROPVARIANT var;
            PropVariantInit(&var);
            if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &var)) && var.vt == VT_LPWSTR) {
                info.name = var.pwszVal;
            }
            PropVariantClear(&var);
        }
        if (info.name.empty()) info.name = L"Audio Device";
        list.push_back(std::move(info));
    }
    return list;
}

std::vector<AudioDeviceInfo> WasapiAudioEngine::EnumerateInputDevices() {
    return EnumerateDevicesByFlow(eCapture);
}

std::vector<AudioDeviceInfo> WasapiAudioEngine::EnumerateOutputDevices() {
    return EnumerateDevicesByFlow(eRender);
}

WasapiAudioEngine::~WasapiAudioEngine() {
    Stop();
}

bool WasapiAudioEngine::Start(const std::wstring& input_device_id) {
    if (running_.load()) return true;
    {
        std::lock_guard<std::mutex> lock(device_mutex_);
        target_input_id_ = input_device_id;
    }
    running_.store(true);
    capture_thread_ = std::thread(&WasapiAudioEngine::CaptureThreadProc, this);
    return true;
}

void WasapiAudioEngine::Stop() {
    running_.store(false);
    if (capture_thread_.joinable()) {
        capture_thread_.join();
    }
    mic_rms_.store(0.0f);
}

void WasapiAudioEngine::SetInputDevice(const std::wstring& device_id) {
    {
        std::lock_guard<std::mutex> lock(device_mutex_);
        target_input_id_ = device_id;
    }
    restart_capture_.store(true);
}

void WasapiAudioEngine::SetOutputDevice(const std::wstring& device_id) {
    std::lock_guard<std::mutex> lock(device_mutex_);
    target_output_id_ = device_id;
}

void WasapiAudioEngine::CaptureThreadProc() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    while (running_.load()) {
        restart_capture_.store(false);
        if (mic_muted_.load()) { // muted means closed: the device is not opened at all
            mic_rms_.store(0.0f);
            Sleep(50);
            continue;
        }
        std::wstring wanted;
        {
            std::lock_guard<std::mutex> lock(device_mutex_);
            wanted = target_input_id_;
        }

        Microsoft::WRL::ComPtr<IMMDeviceEnumerator> enumerator;
        if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator)))) {
            Sleep(250);
            continue;
        }

        Microsoft::WRL::ComPtr<IMMDevice> device;
        HRESULT hr = E_FAIL;
        if (wanted.empty() || wanted == L"default") {
            hr = enumerator->GetDefaultAudioEndpoint(eCapture, eConsole, &device);
        } else {
            hr = enumerator->GetDevice(wanted.c_str(), &device);
            if (FAILED(hr)) {
                hr = enumerator->GetDefaultAudioEndpoint(eCapture, eConsole, &device);
            }
        }
        if (FAILED(hr) || !device) {
            mic_rms_.store(0.0f);
            Sleep(500);
            continue;
        }

        Microsoft::WRL::ComPtr<IAudioClient> audio_client;
        if (FAILED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &audio_client))) {
            Sleep(500);
            continue;
        }

        // Let Windows convert whatever the device delivers to 16 kHz mono float.
        WAVEFORMATEX format{};
        format.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
        format.nChannels = 1;
        format.nSamplesPerSec = 16000;
        format.wBitsPerSample = 32;
        format.nBlockAlign = 4;
        format.nAvgBytesPerSec = 16000 * 4;
        const REFERENCE_TIME hns_requested = 500000; // 50 ms
        const DWORD base_flags = AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
        HANDLE ready = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        bool event_driven = false;
        if (ready && SUCCEEDED(audio_client->Initialize(AUDCLNT_SHAREMODE_SHARED,
            base_flags | AUDCLNT_STREAMFLAGS_EVENTCALLBACK, hns_requested, 0, &format, nullptr)) &&
            SUCCEEDED(audio_client->SetEventHandle(ready))) {
            event_driven = true;
            hr = S_OK;
        } else {
            audio_client.Reset();
            hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &audio_client);
            if (SUCCEEDED(hr)) {
                hr = audio_client->Initialize(AUDCLNT_SHAREMODE_SHARED, base_flags, hns_requested, 0, &format, nullptr);
            }
        }
        if (FAILED(hr)) {
            if (ready) CloseHandle(ready);
            Sleep(500);
            continue;
        }

        Microsoft::WRL::ComPtr<IAudioCaptureClient> capture_client;
        if (FAILED(audio_client->GetService(IID_PPV_ARGS(&capture_client)))) {
            if (ready) CloseHandle(ready);
            Sleep(500);
            continue;
        }

        if (FAILED(audio_client->Start())) {
            if (ready) CloseHandle(ready);
            Sleep(500);
            continue;
        }
        Debug("AUDIO", "microphone capture started");
        bool failed = false; // reopen the device instead of polling a broken stream

        std::vector<float> mono_buf;
        while (running_.load() && !restart_capture_.load() && !failed && !mic_muted_.load()) {
            if (event_driven) WaitForSingleObject(ready, 20);
            else Sleep(10);
            UINT32 packet_len = 0;
            if (FAILED(capture_client->GetNextPacketSize(&packet_len))) {
                failed = true;
                break;
            }

            while (packet_len > 0) {
                BYTE* data = nullptr;
                UINT32 num_frames = 0;
                DWORD flags = 0;
                UINT64 qpc = 0;
                if (FAILED(capture_client->GetBuffer(&data, &num_frames, &flags, nullptr, &qpc))) {
                    failed = true;
                    break;
                }

                mono_buf.resize(num_frames);
                const bool muted = mic_muted_.load(std::memory_order_relaxed) || (flags & AUDCLNT_BUFFERFLAGS_SILENT);
                const float gain = input_gain_.load(std::memory_order_relaxed);

                if (muted || !data) {
                    std::fill(mono_buf.begin(), mono_buf.end(), 0.0f);
                } else {
                    const float* fdata = reinterpret_cast<const float*>(data);
                    for (UINT32 i = 0; i < num_frames; ++i) {
                        float s = fdata[i] * gain;
                        mono_buf[i] = (std::max)(-1.0f, (std::min)(1.0f, s));
                    }
                }

                // 0 tells the processor that this timestamp cannot be trusted.
                if (flags & AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR) qpc = 0;
                if (!muted && processor_) processor_(mono_buf, qpc);
                if (!mono_buf.empty()) {
                    mic_ring_buf_.write(mono_buf.data(), mono_buf.size());
                    if (sink_) sink_(mono_buf.data(), mono_buf.size());
                    double sum_sq = 0.0; // after gain and echo cancellation
                    for (float s : mono_buf) sum_sq += static_cast<double>(s) * s;
                    float rms = static_cast<float>(std::sqrt(sum_sq / mono_buf.size()));
                    mic_rms_.store(rms, std::memory_order_relaxed);
                }

                capture_client->ReleaseBuffer(num_frames);
                if (FAILED(capture_client->GetNextPacketSize(&packet_len))) {
                    failed = true;
                    break;
                }
            }
        }

        audio_client->Stop();
        if (ready) CloseHandle(ready);
        Debug("AUDIO", mic_muted_.load() ? "microphone closed (muted)" : failed ? "microphone capture failed" : "microphone capture stopped");
        if (mic_muted_.load()) {
            mic_ring_buf_.clear();
            if (sink_) sink_(nullptr, 0); // drop any half-heard utterance
        }
        if (failed) Sleep(250);
    }

    CoUninitialize();
}

} // namespace os1e
