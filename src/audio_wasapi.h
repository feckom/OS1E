#pragma once

#include "ring_buffer.h"
#include <string>
#include <vector>
#include <thread>
#include <atomic>
#include <mutex>
#include <functional>

namespace os1e {

struct AudioDeviceInfo {
    std::wstring id;
    std::wstring name;
    bool is_default = false;
};

class WasapiAudioEngine {
public:
    WasapiAudioEngine() = default;
    ~WasapiAudioEngine();

    // Receives 16 kHz mono capture. Set before Start().
    void SetCaptureSink(std::function<void(const float*, size_t)> sink) { sink_ = std::move(sink); }

    // Rewrites captured blocks (echo cancellation) before anything sees them. Set before Start().
    void SetProcessor(std::function<void(std::vector<float>&, unsigned long long qpc)> p) { processor_ = std::move(p); }
    void Restart() { restart_capture_.store(true); } // reopen after sleep or device changes

    bool Start(const std::wstring& input_device_id = L"default");
    void Stop();

    void SetInputDevice(const std::wstring& device_id);
    void SetOutputDevice(const std::wstring& device_id);
    void SetInputGain(float gain) { input_gain_.store(gain, std::memory_order_relaxed); }
    void SetOutputVolume(float vol) { output_volume_.store(vol, std::memory_order_relaxed); }
    float GetOutputVolume() const { return output_volume_.load(std::memory_order_relaxed); }
    void SetMicMuted(bool muted) { mic_muted_.store(muted, std::memory_order_relaxed); }
    bool IsMicMuted() const { return mic_muted_.load(std::memory_order_relaxed); }

    void TriggerBargeIn() {
        barge_in_.store(true, std::memory_order_release);
        output_ring_buf_.clear();
    }
    void ClearBargeIn() { barge_in_.store(false, std::memory_order_release); }
    bool IsBargeIn() const { return barge_in_.load(std::memory_order_acquire); }

    float GetMicRmsLevel() const { return mic_rms_.load(std::memory_order_relaxed); }

    SampleWindow<4096>& MicRingBuffer() { return mic_ring_buf_; }
    SampleWindow<8192>& OutputRingBuffer() { return output_ring_buf_; }

    static std::vector<AudioDeviceInfo> EnumerateInputDevices();
    static std::vector<AudioDeviceInfo> EnumerateOutputDevices();

private:
    void CaptureThreadProc();

    std::atomic<bool> running_{false};
    std::atomic<bool> restart_capture_{false};
    std::atomic<bool> mic_muted_{false};
    std::atomic<bool> barge_in_{false};
    std::atomic<float> input_gain_{1.0f};
    std::atomic<float> output_volume_{0.85f};
    std::atomic<float> mic_rms_{0.0f};

    std::wstring target_input_id_ = L"default";
    std::wstring target_output_id_ = L"default";
    std::thread capture_thread_;
    std::function<void(const float*, size_t)> sink_;
    std::function<void(std::vector<float>&, unsigned long long)> processor_;

    SampleWindow<4096> mic_ring_buf_;
    SampleWindow<8192> output_ring_buf_;
    std::mutex device_mutex_; // the device ids, shared with the capture thread
};

} // namespace os1e
