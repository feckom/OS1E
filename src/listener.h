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

// A short utterance (under 1.5 s, not counting the closing pause) needs 420 ms of voice; clicks,
// coughs and leftovers of echo do not reach Whisper.
inline bool KeepSegment(int voiced_ms, int span_ms) { return voiced_ms >= (span_ms < 1500 ? 420 : 200); }

// False for a transcript that is only punctuation, which must not start or continue a request.
inline bool HasWords(const std::string& text) {
    for (unsigned char c : text) {
        if (c >= 128 || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) return true;
    }
    return false;
}

// "Hey Sky, what time is it?" -> true, rest "what time is it?". A bare "Hey Sky" gives an empty rest.
// The name alone at the start ("Sky, ...") counts too.
inline bool StripWakeWord(const std::string& heard, const std::string& name, std::string& rest) {
    size_t at = 0;
    auto word = [&](const std::string& text, size_t& from) { // next word, lower case
        auto letter = [](unsigned char c) {
            return c >= 128 || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '\'';
        };
        while (from < text.size() && !letter(text[from])) ++from;
        std::string out;
        for (; from < text.size() && letter(text[from]); ++from) {
            const char c = text[from];
            out += c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c;
        }
        return out;
    };
    size_t next = at;
    const std::string first = word(heard, next);
    if (first == "hey" || first == "hi" || first == "ok" || first == "okay" || first == "hello") at = next;
    size_t in_name = 0;
    int words = 0;
    for (std::string part = word(name, in_name); !part.empty(); part = word(name, in_name), ++words) {
        if (word(heard, at) != part) return false;
    }
    if (!words) return false;
    while (at < heard.size() && std::string(" ,.!?;:-").find(heard[at]) != std::string::npos) ++at;
    rest = heard.substr(at);
    return true;
}

// Microphone -> Silero VAD segmentation -> whisper-server (CUDA) transcript.
// The one speech-to-text model, for listening and for lyrics.
constexpr const wchar_t* kWhisperModel = L"models\\whisper\\ggml-large-v3-turbo-q5_0.bin";
constexpr const wchar_t* kWhisperArgs = L"-m models\\whisper\\ggml-large-v3-turbo-q5_0.bin -l en";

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
    void SetBargeIn(bool on, int cooldown_ms = 150);
    // 16 kHz mono; called on the capture thread.
    void Feed(const float* samples, size_t count);
    Status GetStatus();
    bool UserActive(); // speaking, or the utterance is still being transcribed

private:
    struct Vad;
    void ProcessFrame();
    void ForgetSpeech(); // capture thread: VAD state, pre-roll and the utterance in progress
    void WorkerProc();
    bool FetchModel(); // downloads kWhisperModel when it is missing
    void SetState(const char* state);
    void Log(const std::string& line);

    Hooks hooks_;
    std::unique_ptr<Vad> vad_;
    std::atomic<float> threshold_{ 0.5f };
    std::atomic<int> silence_ms_{ 900 };
    std::atomic<bool> barge_in_{ true };
    std::atomic<int> cooldown_ms_{ 150 };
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
