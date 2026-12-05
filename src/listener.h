#pragma once

#include "server_process.h"
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace os1e {

// Microphone -> Silero VAD segmentation -> whisper-server (CUDA) transcript.
class Listener {
public:
    struct Hooks {
        std::function<bool()> is_speaking;       // assistant is synthesizing or playing
        std::function<float()> output_rms;       // level currently being played
        std::function<void()> barge_in;          // user talked over the assistant
        std::function<void(const std::string&)> heard; // finished transcript
        std::function<float()> music_rms;        // level of the music stream
        std::function<bool()> echo_cancelled;
        std::function<void(const std::string&)> sound; // cough, sneeze, laughter, sigh, gasp
    };
    struct Status {
        std::string state = "starting";
        std::string transcript;
        std::deque<std::string> recent; // last 3 transcripts, newest last
        float probability = 0.0f;
        int segments = 0, barge_ins = 0;
        long long stt_ms = 0;
    };

    Listener();
    ~Listener();
    void Start(Hooks hooks, float threshold, int trailing_silence_ms);
    void Stop();
    void Configure(float threshold, int trailing_silence_ms);
    // Off: the microphone is ignored while the assistant is audibly speaking and cooldown_ms after.
    void SetBargeIn(bool on, int cooldown_ms = 400);
    // 16 kHz mono; called on the capture thread.
    void Feed(const float* samples, size_t count);
    Status GetStatus();
    bool UserActive(); // speaking, or the utterance is still being transcribed

private:
    struct Vad;
    void ProcessFrame();
    void ForgetSpeech(); // capture thread: VAD state, pre-roll and the utterance in progress
    void WorkerProc();
    void SetState(const char* state);
    void Log(const std::string& line);

    Hooks hooks_;
    std::unique_ptr<Vad> vad_;
    std::atomic<float> threshold_{ 0.5f };
    std::atomic<int> silence_ms_{ 900 };
    std::atomic<bool> barge_in_{ true };
    std::atomic<int> cooldown_ms_{ 400 };
    bool deaf_ = false;      // capture thread: dropping frames
    int cooldown_left_ = 0;  // frames

    // Capture-thread state
    std::vector<float> frame_, segment_;
    std::deque<float> preroll_;
    bool in_speech_ = false;
    int voiced_run_ = 0, silent_frames_ = 0, voiced_frames_ = 0, playback_tail_ = 0;
    float coupling_ = 0.0f, echo_rms_ = 0.0f; // speaker-to-microphone leakage estimate

    std::mutex feed_mutex_; // Feed() on the capture thread against Start()/Stop()
    std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<std::vector<float>> queue_;
    Status status_;
    std::atomic<bool> running_{ false };
    ServerProcess whisper_;
    std::thread worker_;
};

} // namespace os1e
