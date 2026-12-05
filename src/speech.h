#pragma once

#include "ring_buffer.h"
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

class WasapiAudioEngine;

// English text -> eSpeak-NG IPA -> Kokoro ONNX -> 24 kHz mono float.
class KokoroTts {
public:
    static constexpr int kSampleRate = 24000;
    KokoroTts();
    ~KokoroTts();
    bool Load(std::string& error); // paths are relative to the working directory
    std::string Phonemize(const std::string& text, bool british);
    std::vector<float> Synthesize(const std::string& text, const std::string& voice, float speed);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Background synthesis and playback queue with immediate barge-in.
class SpeechEngine {
public:
    // output_probe replaces the output device lookup (tests).
    explicit SpeechEngine(WasapiAudioEngine& audio, std::function<bool()> output_probe = {});
    ~SpeechEngine();

    // If expected_generation != 0 and does not match Generation(), the text is discarded immediately.
    void Speak(const std::string& text, const std::string& voice, float speed, const std::wstring& device_id,
               unsigned expected_generation = 0);
    void Stop(); // drops queued text and silences playback
    unsigned Generation() const { return generation_.load(); }
    bool IsSpeaking() const { return busy_.load(); }
    std::string LastError();

    // Caption: the sentence being spoken, kept briefly afterwards.
    std::string Caption();
    // With volume 0, sentences are paced by reading time instead of played.
    void SetCaptions(bool on) { captions_.store(on); }
    bool IsSilentPacing() const; // sentences are shown, not played
    bool Silent() const;         // volume 0 or no output device
    // Without any output device captions are on, whatever the setting says.
    bool Captions() const { return captions_.load() || no_output_.load(); }
    static unsigned ReadingMs(size_t characters) {
        const size_t ms = characters * 60;
        return static_cast<unsigned>(ms > 2500 ? ms : 2500);
    }
    std::deque<std::string> RecentSpoken(); // last 3 texts queued, newest last
    int StreamOpens() const { return opens_.load(); } // output streams initialised so far

private:
    static constexpr size_t kMaxLookahead = 2;
    struct Job {
        std::string text, voice;
        float speed = 1.0f;
        std::wstring device;
    };
    struct PreparedJob {
        Job job;
        std::vector<float> pcm;
        bool silent = false;
        unsigned generation = 0;
    };
    bool OutputPresent() const; // asks Windows; the calling thread needs COM
    void MonitorProc();         // the only writer of no_output_
    const std::function<bool()> output_probe_;
    void* monitor_quit_ = nullptr;
    std::thread monitor_;
    void SynthProc();
    void WorkerProc();
    void Play(const std::vector<float>& pcm, const std::wstring& device, unsigned generation);
    // The output stream stays open between sentences; only the playback thread touches it.
    struct Output;
    bool OpenOutput(const std::wstring& device);
    void CloseOutput();
    void PauseOutput(); // stops it and discards what is still buffered
    std::unique_ptr<Output> output_;
    void* wake_ = nullptr; // set by Stop() so that playback reacts at once
    std::atomic<int> opens_{ 0 };

    WasapiAudioEngine& audio_;
    KokoroTts tts_;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<Job> jobs_;
    std::deque<PreparedJob> ready_;
    bool synth_active_ = false;
    std::string error_, caption_;
    unsigned long long caption_until_ = 0; // 0 while the sentence is still current
    std::atomic<bool> captions_{ false };
    std::atomic<bool> no_output_{ false };
    std::deque<std::string> spoken_;
    std::atomic<unsigned> generation_{ 1 }; // bumped by Stop(); starts at 1 so 0 means "unfiltered"
    std::atomic<bool> busy_{ false };
    std::atomic<bool> quit_{ false };
    std::thread synth_worker_;
    std::thread worker_;
};

} // namespace os1e
