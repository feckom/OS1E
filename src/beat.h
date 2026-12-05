#pragma once

// Bass, voice and treble levels, beats and tempo of the playing music, for the visualizer.

#include <algorithm>
#include <cmath>
#include <vector>

namespace os1e {

struct BeatLevels {
    float bass = 0.0f, voice = 0.0f, high = 0.0f; // 0..1, relative to the track's own recent peaks
    float pulse = 0.0f; // 1 on a beat, then fading
    float bpm = 0.0f;   // 0 until enough beats were heard
};

class BeatAnalyzer {
public:
    // One mono sample at 48 kHz. True when a block of 10 ms is complete and Levels() is new.
    bool Add(float s) {
        low1_ += 0.0195f * (s - low1_);  // ~150 Hz, twice
        low2_ += 0.0195f * (low1_ - low2_);
        floor_ += 0.0385f * (s - floor_); // ~300 Hz
        top_ += 0.33f * (s - top_);       // ~3 kHz
        edge_ += 0.41f * (s - edge_);     // ~4 kHz
        const float voice = top_ - floor_, high = s - edge_;
        sum_[0] += low2_ * low2_;
        sum_[1] += voice * voice;
        sum_[2] += high * high;
        if (++count_ < kBlock) return false;
        float rms[3];
        for (int i = 0; i < 3; ++i) {
            rms[i] = std::sqrt(sum_[i] / kBlock);
            sum_[i] = 0.0f;
            peak_[i] = (std::max)({ rms[i], peak_[i] * 0.998f, 0.02f });
        }
        count_ = 0;
        levels_.bass = rms[0] / peak_[0];
        levels_.voice = rms[1] / peak_[1];
        levels_.high = rms[2] / peak_[2];
        // A beat: the bass jumps well above its average of the last second.
        ++since_;
        levels_.pulse *= 0.92f;
        if (since_ >= 25 && rms[0] > 0.02f && rms[0] > average_ * 1.4f && rms[0] > last_) {
            Beat(since_ * 0.01f);
            since_ = 0;
            levels_.pulse = 1.0f;
        }
        if (since_ > 300) levels_.bpm = 0.0f, gaps_.clear();
        average_ += 0.02f * (rms[0] - average_);
        last_ = rms[0];
        return true;
    }
    const BeatLevels& Levels() const { return levels_; }
    void Reset() { *this = BeatAnalyzer(); }

private:
    static constexpr int kBlock = 480;

    // Tempo: the median of the recent gaps between beats, folded into 70..170 BPM.
    void Beat(float seconds) {
        if (seconds > 2.0f) return;
        float bpm = 60.0f / seconds;
        while (bpm < 70.0f) bpm *= 2.0f;
        while (bpm > 170.0f) bpm /= 2.0f;
        gaps_.push_back(bpm);
        if (gaps_.size() > 12) gaps_.erase(gaps_.begin());
        if (gaps_.size() < 4) return;
        std::vector<float> sorted = gaps_;
        std::sort(sorted.begin(), sorted.end());
        levels_.bpm = sorted[sorted.size() / 2];
    }

    BeatLevels levels_;
    std::vector<float> gaps_;
    float low1_ = 0.0f, low2_ = 0.0f, floor_ = 0.0f, top_ = 0.0f, edge_ = 0.0f;
    float sum_[3] = {}, peak_[3] = {}, average_ = 0.0f, last_ = 0.0f;
    int count_ = 0, since_ = 0;
};

} // namespace os1e
