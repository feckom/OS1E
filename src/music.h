#pragma once

#include "beat.h"
#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace os1e {

// Plays the files in music/ on its own WASAPI stream (decoded by Media Foundation),
// ducking smoothly while the user or the assistant is talking.
class MusicPlayer {
public:
    static constexpr float kDuckGain = 0.15f, kSoftDuckGain = 0.5f;
    static constexpr int kFadeDownMs = 180, kFadeUpMs = 700;
    static constexpr int kHoldMs = 400; // bridges transcript -> reply, so volume does not pump

    ~MusicPlayer() { Shutdown(); }

    // should_duck and volume are polled on the playback thread.
    void Start(std::function<bool()> should_duck, std::function<float()> volume, std::wstring folder = L"music");
    // Speech that may not be meant for OS1E only lowers the music halfway. Set before Start().
    void SoftDuckWhen(std::function<bool()> soft) { soft_duck_ = std::move(soft); }
    void SetOutputDevice(const std::wstring& device) { // cheap; reopens only on change
        std::lock_guard<std::mutex> lock(device_mutex_);
        device_ = device;
    }
    void Shutdown();
    void Restart() { reopen_.store(true); } // reopen the output after sleep

    // action: play | next | pause | resume | stop | status | previous | restart | shuffle_on/off | repeat_on/off. Returns false with a reason in out.
    bool Control(const std::string& action, const std::string& query, std::string& out);
    // Moves within the current track, clamped to it. False when nothing can be sought.
    bool Seek(double seconds, double& position, double& duration);
    // File and position of the playing track; false when nothing plays.
    bool Current(std::wstring& path, double& position) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!playing_ || paused_) return false;
        path = playlist_[index_].path;
        position = position_;
        return true;
    }
    void SetModes(bool shuffle, bool repeat) { // the stored choice, set before anything plays
        shuffle_.store(shuffle);
        repeat_.store(repeat);
    }
    bool ShuffleOn() const { return shuffle_.load(); }
    bool RepeatOn() const { return repeat_.load(); }
    float OutputRms() const { return rms_.load(); } // level being played, after gain
    BeatLevels Beats() { // of the music itself, whatever the volume
        std::lock_guard<std::mutex> lock(mutex_);
        return playing_ && !paused_ ? beats_ : BeatLevels{};
    }
    std::string StatusText();
    bool IsPlaying() {
        std::lock_guard<std::mutex> lock(mutex_);
        return playing_ && !paused_;
    }
    float Gain() const { return gain_.load(); } // 1 = full volume, kDuckGain = ducked

private:
    struct Track { std::wstring path; std::string name; };
    std::vector<Track> Scan();
    void ThreadProc();

    std::function<bool()> should_duck_, soft_duck_;
    std::function<float()> volume_;
    std::mutex device_mutex_;
    std::wstring device_ = L"default";
    std::wstring folder_;

    std::mutex mutex_; // playlist, index, state
    std::vector<Track> playlist_;
    BeatLevels beats_;
    void Reorder(); // mutex_ held; keeps the current track
    size_t index_ = 0;
    double position_ = 0.0, duration_ = 0.0, seek_to_ = -1.0; // seconds in the current track
    bool playing_ = false, paused_ = false;
    std::atomic<bool> shuffle_{ true }, repeat_{ true }; // both cover the whole folder
    std::atomic<unsigned> change_{ 0 }; // bumped when the current track must be reopened
    std::atomic<bool> quit_{ false }, reopen_{ false };
    std::atomic<float> rms_{ 0.0f }, gain_{ 1.0f };
    std::thread thread_;
};

} // namespace os1e
