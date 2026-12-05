#pragma once

#include "server_process.h"
#include <algorithm>
#include <atomic>
#include <cctype>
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

// False for a transcript that is only punctuation or hesitation ("uh..."), which must not start or
// continue a request.
inline bool HasWords(const std::string& text) {
    bool filler_only = true;
    std::string word;
    for (size_t i = 0; i <= text.size(); ++i) {
        const char c = i < text.size() ? text[i] : ' ';
        if (std::isalnum(static_cast<unsigned char>(c)) || static_cast<unsigned char>(c) >= 128) {
            word += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        } else if (!word.empty()) {
            filler_only = filler_only && (word == "uh" || word == "um" || word == "uhm" || word == "umm" || word == "hmm" ||
                word == "hm" || word == "mm" || word == "mmm" || word == "ah" || word == "er" || word == "eh");
            word.clear();
        }
    }
    if (filler_only) return false;
    for (unsigned char c : text) {
        if (c >= 128 || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) return true;
    }
    return false;
}

// True when two lower-case words differ by at most one letter.
inline bool NearWord(const std::string& a, const std::string& b) {
    const size_t la = a.size(), lb = b.size();
    if (la > lb + 1 || lb > la + 1) return false;
    size_t i = 0;
    while (i < la && i < lb && a[i] == b[i]) ++i;
    const size_t skip_a = la >= lb ? 1 : 0, skip_b = lb >= la ? 1 : 0;
    return a == b || a.compare((std::min)(la, i + skip_a), std::string::npos, b, (std::min)(lb, i + skip_b), std::string::npos) == 0;
}

// "Hey Sky, what time is it?" -> true, rest "what time is it?". A bare "Hey Sky" gives an empty rest.
// After a greeting the name may be one letter off ("Hey Ski") and may follow other words, such as
// sung ones. Without a greeting it must be exact and set off by punctuation: "Sky, ..." or "..., Sky".
inline bool StripWakeWord(const std::string& heard, const std::string& name, std::string& rest) {
    struct Word { std::string text; size_t from, to; };
    auto split = [](const std::string& s) {
        std::vector<Word> words;
        auto letter = [](unsigned char c) {
            return c >= 128 || (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '\'';
        };
        for (size_t i = 0; i < s.size();) {
            if (!letter(s[i])) { ++i; continue; }
            Word w{ "", i, i };
            for (; i < s.size() && letter(s[i]); ++i) w.text += s[i] >= 'A' && s[i] <= 'Z' ? static_cast<char>(s[i] + 32) : s[i];
            w.to = i;
            words.push_back(w);
        }
        return words;
    };
    const std::vector<Word> said = split(heard), wanted = split(name);
    const size_t n = wanted.size();
    if (!n || said.size() < n) return false;
    auto matches = [&](size_t at, bool near_enough) {
        if (at + n > said.size()) return false;
        for (size_t i = 0; i < n; ++i) {
            const std::string& a = said[at + i].text;
            const std::string& b = wanted[i].text;
            if (a != b && a != b + "e" && !(near_enough && b.size() >= 3 && NearWord(a, b))) return false;
        }
        return true;
    };
    auto after = [&](size_t at) {
        size_t from = said[at + n - 1].to;
        while (from < heard.size() && std::string(" ,.!?;:-").find(heard[from]) != std::string::npos) ++from;
        rest = heard.substr(from);
        return true;
    };
    for (size_t i = 0; i + 1 < said.size(); ++i) {
        const std::string& g = said[i].text;
        if ((g == "hey" || g == "hi" || g == "ok" || g == "okay" || g == "hello") && matches(i + 1, true)) return after(i + 1);
    }
    if (matches(0, false)) { // "Sky is blue" is not a call
        const size_t end = said[n - 1].to;
        if (end >= heard.size() || std::string(",.!?;:").find(heard[end]) != std::string::npos) return after(0);
    }
    const size_t last = said.size() - n;
    if (last && matches(last, false)) { // "What time is it, Sky?"
        const size_t comma = heard.rfind(',', said[last].from);
        if (comma != std::string::npos && comma >= said[last - 1].to) {
            rest = heard.substr(0, comma);
            return true;
        }
    }
    return false;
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
