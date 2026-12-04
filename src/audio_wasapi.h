#pragma once

#include "ring_buffer.h"
#include <string>
#include <vector>
#include <thread>
#include <atomic>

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

    bool Start(const std::wstring& input_device_id = L"default");
    void Stop();

    void SetInputDevice(const std::wstring& device_id);
    void SetInputGain(float gain) { input_gain_.store(gain, std::memory_order_relaxed); }
    void SetMicMuted(bool muted) { mic_muted_.store(muted, std::memory_order_relaxed); }
    bool IsMicMuted() const { return mic_muted_.load(std::memory_order_relaxed); }

    float GetMicRmsLevel() const { return mic_rms_.load(std::memory_order_relaxed); }

    LockFreeRingBuffer<4096>& MicRingBuffer() { return mic_ring_buf_; }
    LockFreeRingBuffer<8192>& OutputRingBuffer() { return output_ring_buf_; }

    static std::vector<AudioDeviceInfo> EnumerateInputDevices();
    static std::vector<AudioDeviceInfo> EnumerateOutputDevices();

private:
    void CaptureThreadProc();

    std::atomic<bool> running_{false};
    std::atomic<bool> restart_capture_{false};
    std::atomic<bool> mic_muted_{false};
    std::atomic<float> input_gain_{1.0f};
    std::atomic<float> mic_rms_{0.0f};

    std::wstring target_input_id_ = L"default";
    std::thread capture_thread_;

    LockFreeRingBuffer<4096> mic_ring_buf_;
    LockFreeRingBuffer<8192> output_ring_buf_;
};

} // namespace os1e
