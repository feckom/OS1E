#include "echo.h"
#include <windows.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>
#include "modules/audio_processing/include/audio_processing.h"
#include "log.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>

using Microsoft::WRL::ComPtr;

namespace os1e {

struct EchoCore::Impl {
    rtc::scoped_refptr<webrtc::AudioProcessing> apm;
};

EchoCore::EchoCore() : impl_(std::make_unique<Impl>()) { Reset(); }

EchoCore::~EchoCore() = default;

void EchoCore::Reset() {
    impl_->apm = webrtc::AudioProcessingBuilder().Create();
    if (!impl_->apm) return;
    webrtc::AudioProcessing::Config config;
    config.echo_canceller.enabled = true;
    config.echo_canceller.mobile_mode = false;
    config.high_pass_filter.enabled = true;
    config.noise_suppression.enabled = false; // keep speech intact for VAD/STT
    config.gain_controller1.enabled = false;
    config.gain_controller2.enabled = false;
    impl_->apm->ApplyConfig(config);
}

void EchoCore::Process(const float* mic, const float* reference, float* out) {
    if (!impl_->apm) {
        std::copy(mic, mic + kFrame, out);
        return;
    }
    const webrtc::StreamConfig cfg(16000, 1);
    float ref_out[kFrame];
    const float* ref_in_ptr = reference;
    float* ref_out_ptr = ref_out;
    impl_->apm->ProcessReverseStream(&ref_in_ptr, cfg, cfg, &ref_out_ptr);

    const float* mic_in_ptr = mic;
    float* mic_out_ptr = out;
    impl_->apm->ProcessStream(&mic_in_ptr, cfg, cfg, &mic_out_ptr);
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
        underruns_ = 0;
        Trace("AEC", "WebRTC AEC3 active, filter reset: 16000 Hz, frame " + std::to_string(EchoCore::kFrame));
    }
    // Follow the timestamps, gently nudging for clock drift and resetting only on real discontinuities.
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
        } else if (std::llabs(gap) > 48) {
            // Gentle 1-sample nudge to absorb USB mic / speaker DAC clock drift without a sudden jump.
            read_ += (gap > 0) ? 1 : -1;
        }
    }
    pending_.insert(pending_.end(), block.begin(), block.end());
    block.clear();
    const size_t frames_to_run = pending_.size() / EchoCore::kFrame;
    if (frames_to_run == 0) return;

    // Copy all needed reference samples under a single lock instead of locking per frame.
    constexpr long long kLookback = 320; // 20 ms back, so loopback data has reliably arrived
    const size_t total_samples = frames_to_run * EchoCore::kFrame;
    std::vector<float> ref_block(total_samples, 0.0f);
    size_t missing_frames = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (size_t f = 0; f < frames_to_run; ++f) {
            bool frame_missing = false;
            const long long base = read_ + static_cast<long long>(f * EchoCore::kFrame) - kLookback;
            for (int i = 0; i < EchoCore::kFrame; ++i) {
                const long long n = base + i;
                if (n >= 0 && n < written_ && n >= written_ - kRing) {
                    ref_block[f * EchoCore::kFrame + i] = ring_[n % kRing];
                } else if (n >= written_ && n < written_ + 16000) { // longer: nothing is playing
                    frame_missing = true;
                }
            }
            if (frame_missing) ++missing_frames;
        }
    }
    underruns_ += static_cast<int>(missing_frames);

    block.reserve(total_samples);
    size_t used = 0;
    for (size_t f = 0; f < frames_to_run; ++f) {
        const float* reference = &ref_block[used];
        float out[EchoCore::kFrame];
        core_.Process(&pending_[used], reference, out);
        if (Tracing()) {
            float played = 0.0f;
            for (int i = 0; i < EchoCore::kFrame; ++i) played += reference[i] * reference[i];
            if (played > 1e-5f * EchoCore::kFrame) {
                for (int i = 0; i < EchoCore::kFrame; ++i) {
                    pre_ += pending_[used + i] * pending_[used + i];
                    post_ += out[i] * out[i];
                }
                if (++measured_ == 100) { // once per second of playback
                    const double n = 100.0 * EchoCore::kFrame;
                    const double erle_db = (post_ > 1e-12 && pre_ > 1e-12) ? 10.0 * std::log10(pre_ / post_) : 0.0;
                    Trace("AEC", "during playback: mic rms " + std::to_string(std::sqrt(pre_ / n)) +
                        " before, " + std::to_string(std::sqrt(post_ / n)) + " after, ERLE " +
                        std::to_string(erle_db) + " dB, ref underruns " + std::to_string(underruns_));
                    pre_ = post_ = 0.0;
                    measured_ = 0;
                    underruns_ = 0;
                }
            }
        }
        block.insert(block.end(), out, out + EchoCore::kFrame);
        used += EchoCore::kFrame;
        read_ += EchoCore::kFrame;
    }
    if (used == pending_.size()) pending_.clear();
    else pending_.erase(pending_.begin(), pending_.begin() + used);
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
        HANDLE ready = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        bool event_driven = false;
        const DWORD base_flags = AUDCLNT_STREAMFLAGS_LOOPBACK |
            AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
        open = open && SUCCEEDED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client));
        if (open) {
            if (ready && SUCCEEDED(client->Initialize(AUDCLNT_SHAREMODE_SHARED,
                base_flags | AUDCLNT_STREAMFLAGS_EVENTCALLBACK, 500000, 0, &format, nullptr)) &&
                SUCCEEDED(client->SetEventHandle(ready))) {
                event_driven = true;
            } else {
                client.Reset();
                open = SUCCEEDED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client)) &&
                    SUCCEEDED(client->Initialize(AUDCLNT_SHAREMODE_SHARED, base_flags, 500000, 0, &format, nullptr));
            }
        }
        open = open && SUCCEEDED(client->GetService(IID_PPV_ARGS(&capture))) && SUCCEEDED(client->Start());
        if (!open) {
            if (ready) CloseHandle(ready);
            Sleep(500);
            continue;
        }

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
            if (event_driven) WaitForSingleObject(ready, 20);
            else Sleep(5);
        }
        referencing_.store(false);
        client->Stop();
        if (ready) CloseHandle(ready);
    }
    CoUninitialize();
}

} // namespace os1e
