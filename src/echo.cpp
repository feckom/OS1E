#include "echo.h"
#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>
#include <speex/speex_echo.h>
#include <speex/speex_preprocess.h>
#include "log.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>

using Microsoft::WRL::ComPtr;

namespace os1e {

EchoCore::EchoCore() { Reset(); }

EchoCore::~EchoCore() {
    if (preprocess_) speex_preprocess_state_destroy(preprocess_);
    if (echo_) speex_echo_state_destroy(echo_);
}

void EchoCore::Reset() {
    if (preprocess_) speex_preprocess_state_destroy(preprocess_);
    if (echo_) speex_echo_state_destroy(echo_);
    int rate = 16000, off = 0;
    echo_ = speex_echo_state_init(kFrame, kTail);
    speex_echo_ctl(echo_, SPEEX_ECHO_SET_SAMPLING_RATE, &rate);
    preprocess_ = speex_preprocess_state_init(kFrame, rate);
    speex_preprocess_ctl(preprocess_, SPEEX_PREPROCESS_SET_ECHO_STATE, echo_); // residual echo
    speex_preprocess_ctl(preprocess_, SPEEX_PREPROCESS_SET_DENOISE, &off);     // keep speech intact for VAD/STT
}

void EchoCore::Process(const float* mic, const float* reference, float* out) {
    spx_int16_t m[kFrame], r[kFrame], o[kFrame];
    auto pcm = [](float v) { return static_cast<spx_int16_t>((std::max)(-1.0f, (std::min)(1.0f, v)) * 32767.0f); };
    for (int i = 0; i < kFrame; ++i) { m[i] = pcm(mic[i]); r[i] = pcm(reference[i]); }
    speex_echo_cancellation(echo_, m, r, o);
    speex_preprocess_run(preprocess_, o);
    for (int i = 0; i < kFrame; ++i) out[i] = o[i] / 32767.0f;
}

void EchoCanceller::SetEnabled(bool on) {
    if (enabled_.exchange(on) != on) Trace("AEC", std::string("audio.aec_enabled=") + (on ? "1" : "0"));
}

void EchoCanceller::SetOutputDevice(const std::wstring& device) {
    std::lock_guard<std::mutex> lock(device_mutex_);
    device_ = device;
}

std::wstring EchoCanceller::Device() {
    std::lock_guard<std::mutex> lock(device_mutex_);
    return device_;
}

void EchoCanceller::Start(const std::wstring& output_device) {
    SetOutputDevice(output_device);
    if (thread_.joinable()) return;
    quit_.store(false);
    thread_ = std::thread(&EchoCanceller::ThreadProc, this);
}

void EchoCanceller::Stop() {
    quit_.store(true);
    if (thread_.joinable()) thread_.join();
}

void EchoCanceller::Process(std::vector<float>& block, unsigned long long qpc) {
    if (!Active()) {
        if (was_active_) Trace("AEC", "bypassed");
        was_active_ = false;
        pending_.clear();
        return; // pass through
    }
    if (!was_active_) {
        core_.Reset();
        was_active_ = true;
        pre_ = post_ = 0.0;
        measured_ = 0;
        Trace("AEC", "SpeexDSP active, filter reset: 16000 Hz, frame " + std::to_string(EchoCore::kFrame) +
            ", tail " + std::to_string(EchoCore::kTail) + " samples");
    }
    // Follow the timestamps, but ignore their jitter so the filter sees a steady delay.
    // Missing or backwards timestamps leave the cursor running on sample count.
    if (qpc && qpc >= last_mic_qpc_) {
        last_mic_qpc_ = qpc;
        const long long now = static_cast<long long>(qpc * 16 / 10000);
        const long long expected = read_ + static_cast<long long>(pending_.size());
        const long long gap = now - expected;
        if (std::llabs(gap) > 320) {
            // A jump (mute, device change, sleep): buffered samples are stale.
            if (gap > 16000) {
                core_.Reset();
                Trace("AEC", "filter reset after a gap in the microphone stream");
            }
            pending_.clear();
            read_ = now;
        }
    }
    pending_.insert(pending_.end(), block.begin(), block.end());
    block.clear();
    size_t used = 0;
    while (pending_.size() - used >= EchoCore::kFrame) {
        float reference[EchoCore::kFrame], out[EchoCore::kFrame];
        {
            std::lock_guard<std::mutex> lock(mutex_);
            for (int i = 0; i < EchoCore::kFrame; ++i) {
                const long long n = read_ - 160 + i; // 10 ms back, so the loopback data has arrived
                reference[i] = n >= 0 && n < written_ && n >= written_ - kRing ? ring_[n % kRing] : 0.0f;
            }
        }
        core_.Process(&pending_[used], reference, out);
        if (Tracing()) {
            float played = 0.0f;
            for (float v : reference) played += v * v;
            if (played > 1e-5f * EchoCore::kFrame) {
                for (int i = 0; i < EchoCore::kFrame; ++i) {
                    pre_ += pending_[used + i] * pending_[used + i];
                    post_ += out[i] * out[i];
                }
                if (++measured_ == 100) { // once per second of playback
                    const double n = 100.0 * EchoCore::kFrame;
                    Trace("AEC", "during playback: mic rms " + std::to_string(std::sqrt(pre_ / n)) +
                        " before, " + std::to_string(std::sqrt(post_ / n)) + " after");
                    pre_ = post_ = 0.0;
                    measured_ = 0;
                }
            }
        }
        block.insert(block.end(), out, out + EchoCore::kFrame);
        used += EchoCore::kFrame;
        read_ += EchoCore::kFrame;
    }
    pending_.erase(pending_.begin(), pending_.begin() + used);
}

void EchoCanceller::WriteReference(const float* samples, size_t count, long long at) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (at < 0 || std::llabs(at - written_) <= 320) at = written_;
    // Loopback delivers nothing during silence: zero the gap.
    for (long long n = (std::max)(written_, at - kRing); n < at; ++n) ring_[n % kRing] = 0.0f;
    for (size_t i = 0; i < count; ++i) ring_[(at + i) % kRing] = samples ? samples[i] : 0.0f;
    written_ = at + static_cast<long long>(count);
}

void EchoCanceller::ThreadProc() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    while (!quit_.load()) {
        restart_.store(false);
        if (!enabled_.load()) { Sleep(100); continue; }

        const std::wstring id = Device();
        last_ref_qpc_ = 0;
        ComPtr<IMMDeviceEnumerator> devices;
        ComPtr<IMMDevice> device;
        ComPtr<IAudioClient> client;
        ComPtr<IAudioCaptureClient> capture;
        WAVEFORMATEX format{ WAVE_FORMAT_IEEE_FLOAT, 1, 16000, 16000 * 4, 4, 32, 0 };
        bool open = SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&devices)));
        if (open && (id.empty() || id == L"default" || FAILED(devices->GetDevice(id.c_str(), &device)))) {
            open = SUCCEEDED(devices->GetDefaultAudioEndpoint(eRender, eConsole, &device));
        }
        open = open && SUCCEEDED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client)) &&
            SUCCEEDED(client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK |
                AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY, 2000000, 0, &format, nullptr)) &&
            SUCCEEDED(client->GetService(IID_PPV_ARGS(&capture))) && SUCCEEDED(client->Start());
        if (!open) { Sleep(500); continue; }

        referencing_.store(true);
        while (!quit_.load() && !restart_.load() && enabled_.load() && Device() == id) {
            UINT32 packet = 0;
            HRESULT hr = capture->GetNextPacketSize(&packet);
            while (SUCCEEDED(hr) && packet) {
                BYTE* data = nullptr;
                UINT32 frames = 0;
                DWORD flags = 0;
                UINT64 qpc = 0;
                hr = capture->GetBuffer(&data, &frames, &flags, nullptr, &qpc);
                if (FAILED(hr)) break;
                // Untrustworthy timestamps continue the timeline instead of corrupting it.
                long long at = -1;
                if (!(flags & AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR) && qpc >= last_ref_qpc_) {
                    last_ref_qpc_ = qpc;
                    at = static_cast<long long>(qpc * 16 / 10000);
                }
                WriteReference((flags & AUDCLNT_BUFFERFLAGS_SILENT) ? nullptr : reinterpret_cast<const float*>(data),
                    frames, at);
                capture->ReleaseBuffer(frames);
                hr = capture->GetNextPacketSize(&packet);
            }
            if (FAILED(hr)) break; // device lost: reopen
            Sleep(5);
        }
        referencing_.store(false);
        client->Stop();
    }
    CoUninitialize();
}

} // namespace os1e
