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
    target_input_id_ = input_device_id;
    running_.store(true);
    capture_thread_ = std::thread(&WasapiAudioEngine::CaptureThreadProc, this);
    return true;
}

void WasapiAudioEngine::Stop() {
    running_.store(false);
    if (capture_thread_.joinable()) {
        capture_thread_.join();
    }
}

void WasapiAudioEngine::SetInputDevice(const std::wstring& device_id) {
    target_input_id_ = device_id;
    restart_capture_.store(true);
}

void WasapiAudioEngine::SetOutputDevice(const std::wstring& device_id) {
    target_output_id_ = device_id;
}

void WasapiAudioEngine::CaptureThreadProc() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    while (running_.load()) {
        restart_capture_.store(false);

        Microsoft::WRL::ComPtr<IMMDeviceEnumerator> enumerator;
        if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator)))) {
            Sleep(250);
            continue;
        }

        Microsoft::WRL::ComPtr<IMMDevice> device;
        HRESULT hr = E_FAIL;
        if (target_input_id_.empty() || target_input_id_ == L"default") {
            hr = enumerator->GetDefaultAudioEndpoint(eCapture, eConsole, &device);
        } else {
            hr = enumerator->GetDevice(target_input_id_.c_str(), &device);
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

        WAVEFORMATEX* pwfx = nullptr;
        if (FAILED(audio_client->GetMixFormat(&pwfx)) || !pwfx) {
            Sleep(500);
            continue;
        }

        const REFERENCE_TIME hns_requested = 200000; // 20 ms
        hr = audio_client->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, hns_requested, 0, pwfx, nullptr);
        if (FAILED(hr)) {
            CoTaskMemFree(pwfx);
            Sleep(500);
            continue;
        }

        Microsoft::WRL::ComPtr<IAudioCaptureClient> capture_client;
        if (FAILED(audio_client->GetService(IID_PPV_ARGS(&capture_client)))) {
            CoTaskMemFree(pwfx);
            Sleep(500);
            continue;
        }

        bool is_float = (pwfx->wFormatTag == WAVE_FORMAT_IEEE_FLOAT);
        if (pwfx->wFormatTag == WAVE_FORMAT_EXTENSIBLE) {
            auto* ext = reinterpret_cast<WAVEFORMATEXTENSIBLE*>(pwfx);
            is_float = (ext->SubFormat == KSDATAFORMAT_SUBTYPE_IEEE_FLOAT);
        }
        const WORD channels = pwfx->nChannels;
        const WORD bits = pwfx->wBitsPerSample;
        CoTaskMemFree(pwfx);

        audio_client->Start();

        std::vector<float> mono_buf;
        while (running_.load() && !restart_capture_.load()) {
            Sleep(10);
            UINT32 packet_len = 0;
            if (FAILED(capture_client->GetNextPacketSize(&packet_len))) break;

            while (packet_len > 0) {
                BYTE* data = nullptr;
                UINT32 num_frames = 0;
                DWORD flags = 0;
                if (FAILED(capture_client->GetBuffer(&data, &num_frames, &flags, nullptr, nullptr))) {
                    break;
                }

                mono_buf.resize(num_frames);
                const bool muted = mic_muted_.load(std::memory_order_relaxed) || (flags & AUDCLNT_BUFFERFLAGS_SILENT);
                const float gain = input_gain_.load(std::memory_order_relaxed);
                double sum_sq = 0.0;

                if (muted || !data) {
                    std::fill(mono_buf.begin(), mono_buf.end(), 0.0f);
                } else if (is_float && bits == 32) {
                    const float* fdata = reinterpret_cast<const float*>(data);
                    for (UINT32 i = 0; i < num_frames; ++i) {
                        float s = fdata[i * channels] * gain;
                        mono_buf[i] = (std::max)(-1.0f, (std::min)(1.0f, s));
                        sum_sq += static_cast<double>(mono_buf[i]) * mono_buf[i];
                    }
                } else if (bits == 16) {
                    const int16_t* sdata = reinterpret_cast<const int16_t*>(data);
                    for (UINT32 i = 0; i < num_frames; ++i) {
                        float s = (static_cast<float>(sdata[i * channels]) / 32768.0f) * gain;
                        mono_buf[i] = (std::max)(-1.0f, (std::min)(1.0f, s));
                        sum_sq += static_cast<double>(mono_buf[i]) * mono_buf[i];
                    }
                } else {
                    std::fill(mono_buf.begin(), mono_buf.end(), 0.0f);
                }

                if (num_frames > 0) {
                    mic_ring_buf_.write(mono_buf.data(), num_frames);
                    float rms = static_cast<float>(std::sqrt(sum_sq / num_frames));
                    mic_rms_.store(rms, std::memory_order_relaxed);
                }

                capture_client->ReleaseBuffer(num_frames);
                if (FAILED(capture_client->GetNextPacketSize(&packet_len))) {
                    packet_len = 0;
                    break;
                }
            }
        }

        audio_client->Stop();
    }

    CoUninitialize();
}

} // namespace os1e
