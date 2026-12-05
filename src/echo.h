#pragma once

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct SpeexEchoState_;
struct SpeexPreprocessState_;

namespace os1e {

// SpeexDSP echo canceller plus residual suppression, 16 kHz mono, 10 ms frames.
class EchoCore {
public:
    static constexpr int kFrame = 160, kTail = 3200; // 200 ms echo tail
    EchoCore();
    ~EchoCore();
    void Reset();
    void Process(const float* mic, const float* reference, float* out); // kFrame samples each

private:
    SpeexEchoState_* echo_ = nullptr;
    SpeexPreprocessState_* preprocess_ = nullptr;
    float hp_mic_x_ = 0.0f, hp_mic_y_ = 0.0f;
    float hp_ref_x_ = 0.0f, hp_ref_y_ = 0.0f;
};

// Cancels what the speakers play (speech, music, anything else) from the microphone.
// The reference is a WASAPI loopback of the output device, aligned by QPC timestamps.
class EchoCanceller {
public:
    ~EchoCanceller() { Stop(); }
    void Start(const std::wstring& output_device = L"default");
    void SetOutputDevice(const std::wstring& device); // cheap; reopens only on change
    void Stop();
    void SetEnabled(bool on); // off: the microphone passes through untouched
    // Tests only: supplies the reference that the loopback thread would capture.
    void FeedReference(const float* samples, size_t count, long long at) {
        WriteReference(samples, count, at);
        referencing_.store(true);
    }
    void Restart() { restart_.store(true); } // after device changes or sleep
    bool Active() const { return enabled_.load() && referencing_.load(); }

    // Microphone block captured at qpc (100 ns units). Replaces it with the processed
    // audio, which comes out in whole frames.
    void Process(std::vector<float>& block, unsigned long long qpc);

private:
    static constexpr int kRing = 1 << 16; // ~4 s
    void ThreadProc();
    void WriteReference(const float* samples, size_t count, long long at);

    std::wstring Device();
    std::wstring device_;
    std::mutex device_mutex_;
    unsigned long long last_mic_qpc_ = 0, last_ref_qpc_ = 0;
    std::thread thread_;
    std::atomic<bool> quit_{ false }, restart_{ false }, enabled_{ false }, referencing_{ false };

    std::mutex mutex_;
    std::vector<float> ring_ = std::vector<float>(kRing, 0.0f);
    long long written_ = 0; // end of the reference timeline, in samples

    // Capture-thread state
    EchoCore core_;
    std::vector<float> pending_;
    long long read_ = 0; // timeline position of pending_[0]
    bool was_active_ = false;
    double pre_ = 0.0, post_ = 0.0; // energy while something was playing, for the debug log
    int measured_ = 0;              // frames in those sums
    int underruns_ = 0;             // frames where loopback reference had not arrived yet
};

} // namespace os1e
